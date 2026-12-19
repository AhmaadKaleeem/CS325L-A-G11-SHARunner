#include "gui/runcode/run_controller.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>

using namespace std;

namespace {

QString newId() {
    auto* random = QRandomGenerator::system();
    return QStringLiteral("%1%2").arg(random->generate64(), 16, 16, QLatin1Char('0'))
                                 .arg(random->generate64(), 16, 16, QLatin1Char('0'));
}

// Remove the Runner run directory after the output is read. Only a directory named for the run id goes.
void removeRunDir(const QString& path, const QString& id) {
    if (path == QLatin1String("-")) return;
    QDir dir = QFileInfo(path).dir();
    if (dir.dirName() == id) dir.removeRecursively();
}

// Read at most kOutputCapBytes. A cut inside a UTF-8 sequence drops the partial character.
QString readCapped(const QString& path, qint64* total, bool* truncated) {
    QFile file(path);
    if (path == QLatin1String("-") || !file.open(QIODevice::ReadOnly)) return {};
    *total = file.size();
    QByteArray bytes = file.read(kOutputCapBytes);
    *truncated = *total > bytes.size();
    if (*truncated) {
        int cut = bytes.size();
        while (cut > 0 && (static_cast<uchar>(bytes[cut - 1]) & 0xC0) == 0x80) --cut;
        if (cut > 0 && static_cast<uchar>(bytes[cut - 1]) >= 0xC0) --cut;
        bytes.truncate(cut);
    }
    return QString::fromUtf8(bytes);
}

bool writeFile(const QString& path, const QString& text) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const QByteArray bytes = text.toUtf8();
    return file.write(bytes) == bytes.size();
}

}  // namespace

RunController::RunController(RunnerLink& link, QObject* parent) : QObject(parent), link_(link) {
    connect(&link_, &RunnerLink::frame, this, &RunController::onFrame);
    connect(&link_, &RunnerLink::down, this, &RunController::onDown);
}

void RunController::setState(RunState state) {
    if (state_ == state) return;
    state_ = state;
    emit stateChanged(state);
}

bool RunController::stage(const RunRequest& request, QString& source, QString& input) {
    stageDir_ = link_.sessionRoot() + "/stage/" + id_;
    if (!QDir().mkpath(stageDir_)) return false;
    QFile::setPermissions(stageDir_, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    source = stageDir_ + "/main";
    input = stageDir_ + "/input";
    return writeFile(source, request.source) && writeFile(input, request.input);
}

void RunController::start(const RunRequest& request) {
    // A second click while a run is active does nothing.
    if (busy() || request.source.trimmed().isEmpty()) return;
    if (request.input.toUtf8().size() > kInputCapBytes) {
        RunOutcome outcome;
        outcome.verdict = Verdict::InputTooLarge;
        emit finished(outcome);
        setState(RunState::Done);
        return;
    }
    if (!link_.ensureStarted()) {
        setState(RunState::Unavailable);
        return;
    }
    id_ = newId();
    cancelRequested_ = false;
    limitHit_ = Verdict::None;
    timeLimitMs_ = request.timeLimitMs;
    memoryLimitKb_ = request.memoryLimitKb;
    QString source, input;
    if (!stage(request, source, input) || source.contains(QLatin1Char('|')) || input.contains(QLatin1Char('|'))) {
        RunOutcome outcome;
        outcome.verdict = Verdict::InternalError;
        id_.clear();
        finish(outcome);
        return;
    }
    setState(RunState::Compiling);
    link_.send(QStringLiteral("CUSTOM|%1|%2|%3|%4|%5|%6")
                   .arg(id_, request.language, source, input).arg(request.timeLimitMs).arg(request.memoryLimitKb));
}

void RunController::cancel() {
    if ((state_ != RunState::Compiling && state_ != RunState::Running) || id_.isEmpty()) return;
    cancelRequested_ = true;
    setState(RunState::Terminating);
    link_.send(QStringLiteral("CANCEL|%1|%2").arg(id_, newId()));
}

void RunController::finish(RunOutcome outcome) {
    if (!stageDir_.isEmpty()) QDir(stageDir_).removeRecursively();
    stageDir_.clear();
    id_.clear();
    emit finished(outcome);
    setState(RunState::Done);
}

void RunController::onDown() {
    if (id_.isEmpty()) {
        setState(RunState::Unavailable);
        return;
    }
    RunOutcome outcome;
    outcome.verdict = Verdict::RunnerStopped;
    finish(outcome);
    setState(RunState::Unavailable);
}

void RunController::onFrame(const QStringList& f) {
    if (id_.isEmpty() || f.size() < 2 || f[1] != id_) return;  // stale or foreign frame

    if (f[0] == QLatin1String("CUSTOM_COMPILED") && f.size() == 2) {
        // Only the first frame after a compile moves the run on. A cancel or a repeat changes nothing.
        if (state_ == RunState::Compiling) setState(RunState::Running);
    } else if (f[0] == QLatin1String("LIMIT") && f.size() == 4) {
        limitHit_ = f[3] == QLatin1String("TLE") ? Verdict::TimeLimit : Verdict::MemoryLimit;
        if (state_ == RunState::Compiling || state_ == RunState::Running) setState(RunState::Terminating);
    } else if (f[0] == QLatin1String("CUSTOM_CE") && f.size() == 3) {
        RunOutcome outcome;
        outcome.verdict = Verdict::CompileError;
        qint64 total = 0;
        outcome.diagnostics = readCapped(f[2], &total, &outcome.truncated);
        removeRunDir(f[2], id_);
        finish(outcome);
    } else if (f[0] == QLatin1String("CUSTOM_RESULT") && f.size() == 6) {
        RunOutcome outcome;
        const QString& code = f[2];
        outcome.cpuMs = f[3].toInt();
        outcome.memoryKb = f[4].toLongLong();
        outcome.output = readCapped(f[5], &outcome.outputBytes, &outcome.truncated);
        removeRunDir(f[5], id_);
        outcome.limitMs = timeLimitMs_;
        outcome.limitKb = memoryLimitKb_;
        bool numeric = false;
        if (code == QLatin1String("EXIT:0")) outcome.verdict = Verdict::Finished;
        else if (code.startsWith(QLatin1String("EXIT:"))) {
            outcome.exitCode = code.mid(5).toInt(&numeric);
            outcome.verdict = numeric && outcome.exitCode > 0 ? Verdict::RuntimeError : Verdict::InternalError;
        } else if (code.startsWith(QLatin1String("SIG:"))) {
            outcome.signal = code.mid(4).toInt(&numeric);
            outcome.verdict = numeric && outcome.signal > 0 ? Verdict::RuntimeError : Verdict::InternalError;
        } else if (code == QLatin1String("TLE")) outcome.verdict = Verdict::TimeLimit;
        else if (code == QLatin1String("MLE")) outcome.verdict = Verdict::MemoryLimit;
        else if (code == QLatin1String("OLE")) outcome.verdict = Verdict::OutputLimit;
        else outcome.verdict = Verdict::InternalError;
        finish(outcome);
    } else if (f[0] == QLatin1String("CLEANUP") && f.size() == 6) {
        // Only a cancel makes cleanup the end of a run. A limit stop ends with CUSTOM_RESULT.
        if (!cancelRequested_) return;
        if (f[3] == QLatin1String("CLEANED") || f[3] == QLatin1String("FAILED")) {
            RunOutcome outcome;
            outcome.verdict = f[3] == QLatin1String("CLEANED") ? Verdict::Cancelled : Verdict::CleanupFailed;
            outcome.reaped = f[4].toInt();
            finish(outcome);
        }
    } else if (f[0] == QLatin1String("CANCEL_ACK") && f.size() == 4 && f[3] == QLatin1String("UNKNOWN")) {
        emit notice(QStringLiteral("This run already ended."));
    }
}
