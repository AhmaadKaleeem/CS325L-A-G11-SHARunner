#include "gui/runcode/runner_client.hpp"

#include <QDir>
#include <QFile>

#include <sys/stat.h>

using namespace std;

RunnerClient::RunnerClient(QString runnerPath, QObject* parent)
    : RunnerLink(parent), runnerPath_(move(runnerPath)) {
    connect(&process_, &QProcess::readyReadStandardOutput, this, &RunnerClient::readOutput);
    // The Runner writes logs to stderr. Read them so the pipe never fills.
    connect(&process_, &QProcess::readyReadStandardError, this, [this] { process_.readAllStandardError(); });
    connect(&process_, &QProcess::finished, this, [this] { emit down(); });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) emit down();
    });
}

RunnerClient::~RunnerClient() {
    if (process_.state() == QProcess::NotRunning) return;
    process_.disconnect(this);
    process_.terminate();
    if (!process_.waitForFinished(1500)) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

bool RunnerClient::makeSession() {
    // The Runner accepts only a private directory (mode 0700) and three FIFOs in it.
    root_ = make_unique<QTemporaryDir>(QStringLiteral("/tmp/sharunner-gui-XXXXXX"));
    if (!root_->isValid()) return false;
    for (const char* name : {"contest_to_runner", "checker_to_runner", "runner_to_checker"}) {
        const QByteArray path = QFile::encodeName(root_->filePath(QString::fromLatin1(name) + ".fifo"));
        if (mkfifo(path.constData(), 0600) != 0) return false;
    }
    return QDir().mkpath(root_->filePath(QStringLiteral("stage")));
}

bool RunnerClient::ensureStarted() {
    if (isUp()) return true;
    splitter_ = FrameSplitter();
    if (!makeSession()) return false;
    process_.start(runnerPath_, {root_->path()});
    return process_.state() != QProcess::NotRunning;
}

void RunnerClient::send(const QString& frame) {
    if (isUp()) process_.write(frame.toUtf8() + '\n');
}

void RunnerClient::readOutput() {
    const QByteArray bytes = process_.readAllStandardOutput();
    for (const string& line : splitter_.feed(string_view(bytes.constData(), static_cast<size_t>(bytes.size()))))
        emit frame(QString::fromUtf8(line.data(), static_cast<qsizetype>(line.size())).split('|'));
}
