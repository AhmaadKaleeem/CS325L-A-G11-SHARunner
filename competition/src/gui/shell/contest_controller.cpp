#include "gui/shell/contest_controller.hpp"

#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringList>

#include "sharunner/ipc.h"

#include <limits>

using namespace std;

namespace {

QString mintReq32() {
    QString out;
    out.reserve(32);
    auto* rng = QRandomGenerator::global();
    for (int i = 0; i < 4; ++i) {
        out += QStringLiteral("%1").arg(rng->generate(), 8, 16, QLatin1Char('0'));
    }
    return out;
}

}  // namespace

ContestController::ContestController(SupervisorLink& supervisor, QString problemsDir,
                                     qint64 durationMs, QObject* parent)
    : QObject(parent), supervisor_(supervisor), durationMs_(durationMs),
      problemsDir_(std::move(problemsDir)) {
    reloadProblems();
    connect(&supervisor_, &SupervisorLink::allReady, this, [this]() {
        ready_ = true;
        emit readyChanged(true);
    });
    connect(&supervisor_, &SupervisorLink::serviceLine, this, &ContestController::onServiceLine);
    connect(&supervisor_, &SupervisorLink::serviceDown, this, &ContestController::onServiceDown);
    connect(&supervisor_, &SupervisorLink::shutdownFinished, this, [this](bool clean) {
        ready_ = false;
        emit readyChanged(false);
        emit statusMessage(clean ? QStringLiteral("Stopped cleanly")
                                 : QStringLiteral("Stopped (incomplete cleanup)"));
    });
}

bool ContestController::submitCode(const QString& team, const QString& problem,
                                   const QString& lang, const QString& sourceText) {
    if (!ready_ || ended() || supervisor_.isShuttingDown() || !validTeam(team) ||
        !problem_store::validKey(problem) || sourceText.trimmed().isEmpty())
        return false;
    const QString root = supervisor_.sessionRoot();
    if (root.isEmpty() || !QDir().mkpath(root + QStringLiteral("/inbox"))) return false;
    const QString path = QStringLiteral("%1/inbox/sub_%2.src").arg(root).arg(nextFileSeq_++);
    QSaveFile file(path);
    const QByteArray bytes = sourceText.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return false;
    if (submitFile(team, problem, lang, path)) return true;
    QFile::remove(path);
    return false;
}

bool ContestController::submitFile(const QString& team, const QString& problem,
                                   const QString& lang, const QString& filePath) {
    if (!ready_ || ended() || supervisor_.isShuttingDown()) return false;
    const QString frame = QStringLiteral("SUBMIT|%1|%2|%3|%4").arg(team, problem, lang, filePath);
    const QByteArray bytes = frame.toUtf8();
    ipc_msg message{};
    if (ipc_parse(IPC_GUI_TO_CONTEST, bytes.constData(), bytes.size(), &message) != IPC_OK)
        return false;
    supervisor_.sendTo(ServiceRole::Contest, frame);
    return true;
}

bool ContestController::validTeam(const QString& name) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9._-]{1,64}\\z"));
    return pattern.match(name).hasMatch();
}

bool ContestController::setDurationMs(qint64 ms) {
    if (!ready_ || supervisor_.isShuttingDown() || ms <= 0 || ms > numeric_limits<uint32_t>::max())
        return false;
    supervisor_.sendTo(ServiceRole::Contest,
                       QStringLiteral("DURATION|%1|%2").arg(supervisor_.sessionToken()).arg(ms));
    return true;
}

void ContestController::reloadProblems() {
    if (problemsDir_.isEmpty()) return;
    const auto current = loadProblems(problemsDir_);
    QSet<QString> shown;
    for (const auto& problem : problems_) shown.insert(problem.key);
    for (const auto& problem : current) {
        if (shown.contains(problem.key) || !problem_store::validKey(problem.key) || problem.tests == 0)
            continue;
        problems_.append(problem);
    }
    emit problemsChanged();
}

QString ContestController::createProblem(const problem_store::Draft& draft) {
    const QString error = problem_store::create(problemsDir_, draft);
    if (error.isEmpty()) reloadProblems();
    return error;
}

void ContestController::cancelSubmission(const QString& id) {
    if (id.isEmpty() || supervisor_.isShuttingDown()) return;
    const QString req = mintReq32();
    supervisor_.sendTo(ServiceRole::Contest, QStringLiteral("CANCEL|%1|%2").arg(id, req));
}

int ContestController::submissionRow(const QString& id) const {
    for (int row = 0; row < submissions_.size(); ++row) {
        if (submissions_[row].id == id) return row;
    }
    return -1;
}

void ContestController::onServiceLine(ServiceRole role, const QByteArray& line) {
    switch (role) {
    case ServiceRole::Contest:
        handleContestLine(QString::fromUtf8(line));
        break;
    case ServiceRole::Checker:
        handleCheckerLine(line);
        break;
    case ServiceRole::Runner:
        handleRunnerLine(QString::fromUtf8(line));
        break;
    }
}

void ContestController::handleCheckerLine(const QByteArray& line) {
    // Contract: ProblemsPanel::feedLine must return before relaying RELEASE to Runner.
    if (checkerSink_) {
        checkerSink_(line);
    }
    const QString text = QString::fromUtf8(line);
    if (line.startsWith("EVAL|") && ready_) {
        ipc_msg event{};
        if (ipc_parse(IPC_CHECKER_TO_GUI, line.constData(), line.size(), &event) != IPC_OK || event.total == 0)
            return;
        const QString id = QString::fromLatin1(event.id);
        const int row = submissionRow(id);
        if (row < 0) earlyEvaluations_.insert(id);
        else if (submissions_[row].state == QLatin1String("Queued")) {
            submissions_[row].state = QStringLiteral("Running");
            emit submissionsChanged(row);
        }
        return;
    }
    if (text.startsWith(QLatin1String("RELEASE|"))) {
        const QString id = text.mid(8);
        if (!id.isEmpty()) {
            supervisor_.sendTo(ServiceRole::Runner, QStringLiteral("RELEASE|%1").arg(id));
        }
    }
}

void ContestController::handleRunnerLine(const QString& text) {
    if (!text.startsWith(QLatin1String("CLEANUP|"))) return;
    const QStringList parts = text.split(QLatin1Char('|'));
    if (parts.size() < 6) return;
    const int row = submissionRow(parts[1]);
    if (row < 0) return;
    auto& submission = submissions_[row];
    const QString& phase = parts[3];
    if (phase == QLatin1String("TERMINATING")) {
        submission.cleanup = QStringLiteral("Terminating");
    } else if (phase == QLatin1String("CLEANED")) {
        submission.cleanup = QStringLiteral("Cleaned (%1 reaped)").arg(parts[4]);
    } else if (phase == QLatin1String("FAILED")) {
        submission.cleanup = QStringLiteral("Cleanup failed (%1 left)").arg(parts[5]);
    }
    emit submissionsChanged(row);
}

void ContestController::handleContestLine(const QString& text) {
    const QStringList parts = text.split(QLatin1Char('|'));
    if (parts.isEmpty()) return;
    const QString& op = parts[0];

    if (op == QLatin1String("SUB_STATUS") && parts.size() >= 8) {
        const int row = submissionRow(parts[1]);
        const bool started = earlyEvaluations_.remove(parts[1]) ||
                             (row >= 0 && submissions_[row].state == QLatin1String("Running"));
        const QString state = started && parts[5] == QLatin1String("Queued")
            ? QStringLiteral("Running") : parts[5];
        if (row >= 0) {
            auto& existing = submissions_[row];
            existing.state = state;
            existing.verdict = parts[6];
            existing.ratio = parts[7];
        } else {
            SubmissionEntry entry;
            entry.id = parts[1];
            entry.team = parts[2];
            entry.problem = parts[3];
            entry.lang = parts[4];
            entry.state = state;
            entry.verdict = parts[6];
            entry.ratio = parts[7];
            submissions_.prepend(std::move(entry));
        }
        emit submissionsChanged(row >= 0 ? row : 0);
        return;
    }

    if (op == QLatin1String("CANCEL_ACK") && parts.size() >= 4) {
        const QString& id = parts[1];
        const QString& req = parts[2];
        const QString& ack = parts[3];
        if (ack == QLatin1String("ACCEPTED")) {
            supervisor_.sendTo(ServiceRole::Checker, QStringLiteral("CANCEL|%1|%2").arg(id, req));
            supervisor_.sendTo(ServiceRole::Runner, QStringLiteral("CANCEL|%1|%2").arg(id, req));
            const int row = submissionRow(id);
            if (row >= 0) {
                submissions_[row].cleanup = QStringLiteral("Terminating");
                emit submissionsChanged(row);
            }
        } else if (ack == QLatin1String("TOO_LATE")) {
            emit statusMessage(QStringLiteral("Cancel %1: too late").arg(id.left(8)));
        } else if (ack == QLatin1String("UNKNOWN")) {
            emit statusMessage(QStringLiteral("Cancel %1: unknown id").arg(id.left(8)));
        }
        return;
    }

    if (op == QLatin1String("SCORE_ROW") && parts.size() >= 7) {
        StandingsRow row;
        row.rank = parts[1].toInt();
        row.team = parts[2];
        row.solved = parts[3].toInt();
        row.penaltyMin = parts[4].toULongLong();
        row.lastAcMs = parts[5].toULongLong();
        row.problemsSummary = parts[6];
        pendingStandings_.append(std::move(row));
        return;
    }

    if (op == QLatin1String("SCORE_END")) {
        standings_ = std::move(pendingStandings_);
        pendingStandings_.clear();
        emit standingsChanged();
        return;
    }

    if (op == QLatin1String("CONTEST_TIME") && parts.size() >= 3) {
        bool elapsedOk = false;
        bool durationOk = false;
        const qint64 elapsed = parts[1].toLongLong(&elapsedOk);
        const qint64 duration = parts[2].toLongLong(&durationOk);
        if (!elapsedOk || !durationOk || elapsed < 0 || duration <= 0) return;
        hasTime_ = true;
        elapsedMs_ = elapsed;
        durationMs_ = duration;
        emit timerChanged(elapsedMs_, durationMs_);
    }
}

void ContestController::onServiceDown(ServiceRole role, const QString& reason) {
    ready_ = false;
    earlyEvaluations_.clear();
    emit readyChanged(false);
    QString who;
    switch (role) {
    case ServiceRole::Runner:
        who = QStringLiteral("Runner");
        break;
    case ServiceRole::Checker:
        who = QStringLiteral("Checker");
        for (auto& s : submissions_) {
            if (s.state == QLatin1String("Queued") || s.state == QLatin1String("Running")) {
                s.state = QLatin1String("Interrupted");
            }
        }
        emit submissionsChanged();
        break;
    case ServiceRole::Contest:
        who = QStringLiteral("Contest");
        for (auto& s : submissions_) {
            if (s.state == QLatin1String("Queued") || s.state == QLatin1String("Running")) {
                s.state = QLatin1String("Interrupted");
            }
        }
        emit submissionsChanged();
        break;
    }
    emit statusMessage(QStringLiteral("%1 down (%2)").arg(who, reason));
}
