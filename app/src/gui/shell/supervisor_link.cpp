#include "gui/shell/supervisor_link.hpp"

#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>

#include <cerrno>
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>

using namespace std;

namespace {

constexpr const char* kFifos[] = {
    "contest_to_runner.fifo",
    "runner_to_checker.fifo",
    "checker_to_runner.fifo",
    "checker_to_contest.fifo",
};

QString mintToken32() {
    QString out;
    out.reserve(32);
    auto* rng = QRandomGenerator::global();
    for (int i = 0; i < 4; ++i) {
        out += QStringLiteral("%1").arg(rng->generate(), 8, 16, QLatin1Char('0'));
    }
    return out;
}

}  // namespace

ProcessSupervisor::ProcessSupervisor(Binaries bins, QObject* parent)
    : SupervisorLink(parent), bins_(std::move(bins)) {}

ProcessSupervisor::~ProcessSupervisor() {
    if (!shuttingDown_) {
        for (auto& sp : procs_) {
            if (sp.proc && sp.proc->state() != QProcess::NotRunning) {
                const qint64 pid = sp.proc->processId();
                if (pid > 0) ::kill(static_cast<pid_t>(pid), SIGKILL);
                sp.proc->waitForFinished(500);
            }
        }
        removeFifosAndRoot();
    }
}

const char* ProcessSupervisor::roleName(ServiceRole role) {
    switch (role) {
    case ServiceRole::Runner: return "runner";
    case ServiceRole::Checker: return "checker";
    case ServiceRole::Contest: return "contest";
    }
    return "unknown";
}

bool ProcessSupervisor::createSessionRootAndFifos(const QString& root) {
    const QByteArray rootBytes = root.toUtf8();
    // Claim the root atomically. An existing path can belong to a live session.
    if (::mkdir(rootBytes.constData(), 0700) != 0) return false;
    ownsRoot_ = true;

    const QByteArray inbox = (root + QStringLiteral("/inbox")).toUtf8();
    if (::mkdir(inbox.constData(), 0700) != 0) return false;

    for (const char* name : kFifos) {
        const QByteArray path = (root + QLatin1Char('/') + QLatin1String(name)).toUtf8();
        if (::mkfifo(path.constData(), 0600) != 0) return false;
    }
    return true;
}

void ProcessSupervisor::removeFifosAndRoot() {
    if (!ownsRoot_) return;
    for (const char* name : kFifos) {
        const QByteArray path = (root_ + QLatin1Char('/') + QLatin1String(name)).toUtf8();
        ::unlink(path.constData());
    }
    if (!QDir(root_).removeRecursively()) cleanupIncomplete_ = true;
    ownsRoot_ = false;
}

bool ProcessSupervisor::startSession(const QString& sessionRoot, const QString& problemsDir) {
    if (ownsRoot_) return false;
    root_ = sessionRoot;
    session_ = mintToken32();
    allReadyEmitted_ = false;
    shuttingDown_ = false;
    cleanupIncomplete_ = false;
    shutdownFinishedEmitted_ = false;

    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dataDir.isEmpty() || !QDir().mkpath(dataDir)) return false;
    const QString standings = QDir(dataDir).filePath(QStringLiteral("standings-%1.txt").arg(session_));

    if (!createSessionRootAndFifos(root_)) {
        removeFifosAndRoot();
        return false;
    }

    startOne(ServiceRole::Runner, bins_.runner, {root_, session_});
    startOne(ServiceRole::Checker, bins_.checker, {session_, problemsDir, bins_.compare});
    startOne(ServiceRole::Contest, bins_.contest,
             {session_, bins_.score, QStringLiteral("--duration-ms"),
              QString::number(bins_.durationMs), QStringLiteral("--save-path"), standings});
    return true;
}

void ProcessSupervisor::startOne(ServiceRole role, const QString& program, const QStringList& args) {
    const int idx = static_cast<int>(role);
    auto& sp = procs_[idx];
    sp.ready = false;
    sp.stopped = false;
    sp.downReported = false;
    sp.exited = false;
    sp.proc = std::make_unique<QProcess>(this);
    sp.proc->setProcessChannelMode(QProcess::SeparateChannels);

    connect(sp.proc.get(), &QProcess::readyReadStandardOutput, this,
            [this, role]() { onStdout(role); });
    connect(sp.proc.get(), qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, role](int, QProcess::ExitStatus) { onExited(role); });
    connect(sp.proc.get(), &QProcess::errorOccurred, this,
            [this, role](QProcess::ProcessError err) { onError(role, err); });

    sp.proc->start(program, args);
}

void ProcessSupervisor::sendTo(ServiceRole role, const QString& frame) {
    auto& sp = procs_[static_cast<int>(role)];
    if (!sp.proc || sp.proc->state() != QProcess::Running) return;
    QByteArray bytes = frame.toUtf8();
    if (!bytes.endsWith('\n')) bytes.append('\n');
    sp.proc->write(bytes);
}

void ProcessSupervisor::onStdout(ServiceRole role) {
    auto& sp = procs_[static_cast<int>(role)];
    if (!sp.proc) return;
    const QByteArray chunk = sp.proc->readAllStandardOutput();
    const auto lines = sp.splitter.feed(std::string_view(chunk.constData(), static_cast<size_t>(chunk.size())));
    for (const auto& line : lines) {
        const QByteArray qline(line.data(), static_cast<qsizetype>(line.size()));
        if (qline == ("READY|" + session_.toUtf8())) {
            sp.ready = true;
            checkAllReady();
        } else if (qline == ("STOPPED|" + session_.toUtf8())) {
            sp.stopped = true;
        }
        emit serviceLine(role, qline);
    }
}

void ProcessSupervisor::checkAllReady() {
    if (allReadyEmitted_ || shuttingDown_) return;
    for (const auto& service : procs_) {
        if (!service.ready || service.downReported || service.exited) return;
    }
    allReadyEmitted_ = true;
    sendTo(ServiceRole::Contest, QStringLiteral("START|%1").arg(session_));
    emit allReady();
}

void ProcessSupervisor::onExited(ServiceRole role) {
    auto& sp = procs_[static_cast<int>(role)];
    onStdout(role);
    sp.exited = true;

    if (shuttingDown_) {
        if (!sp.stopped || sp.proc->exitStatus() != QProcess::NormalExit || sp.proc->exitCode() != 0)
            cleanupIncomplete_ = true;
        checkShutdownDone();
        return;
    }

    if (!sp.downReported) {
        sp.downReported = true;
        const QString msg = QStringLiteral("SERVICE_DOWN|%1|%2|exit")
                                .arg(session_, QLatin1String(roleName(role)));
        for (int i = 0; i < 3; ++i) {
            if (i != static_cast<int>(role)) sendTo(static_cast<ServiceRole>(i), msg);
        }
        emit serviceDown(role, QStringLiteral("exit"));
    }
}

void ProcessSupervisor::onError(ServiceRole role, QProcess::ProcessError err) {
    if (err != QProcess::FailedToStart) return;
    auto& sp = procs_[static_cast<int>(role)];
    sp.exited = true;
    if (shuttingDown_) {
        cleanupIncomplete_ = true;
        checkShutdownDone();
        return;
    }
    if (!sp.downReported) {
        sp.downReported = true;
        const QString msg = QStringLiteral("SERVICE_DOWN|%1|%2|start")
                                .arg(session_, QLatin1String(roleName(role)));
        for (int i = 0; i < 3; ++i) {
            if (i != static_cast<int>(role)) sendTo(static_cast<ServiceRole>(i), msg);
        }
        emit serviceDown(role, QStringLiteral("start"));
    }
}

void ProcessSupervisor::shutdown() {
    if (shuttingDown_) return;
    shuttingDown_ = true;

    for (auto& sp : procs_) {
        if (!sp.proc || sp.proc->state() == QProcess::NotRunning) {
            sp.exited = true;
            continue;
        }
        const qint64 pid = sp.proc->processId();
        if (pid > 0) ::kill(static_cast<pid_t>(pid), SIGINT);
    }

    checkShutdownDone();
    if (!shutdownFinishedEmitted_) {
        QTimer::singleShot(2000, this, &ProcessSupervisor::escalateTerm);
    }
}

void ProcessSupervisor::escalateTerm() {
    if (shutdownFinishedEmitted_) return;
    bool anyAlive = false;
    for (auto& sp : procs_) {
        if (sp.proc && sp.proc->state() != QProcess::NotRunning) {
            anyAlive = true;
            const qint64 pid = sp.proc->processId();
            if (pid > 0) ::kill(static_cast<pid_t>(pid), SIGTERM);
        }
    }
    if (anyAlive) {
        cleanupIncomplete_ = true;
        QTimer::singleShot(1000, this, &ProcessSupervisor::escalateKill);
    } else {
        checkShutdownDone();
    }
}

void ProcessSupervisor::escalateKill() {
    if (shutdownFinishedEmitted_) return;
    for (auto& sp : procs_) {
        if (sp.proc && sp.proc->state() != QProcess::NotRunning) {
            cleanupIncomplete_ = true;
            const qint64 pid = sp.proc->processId();
            if (pid > 0) ::kill(static_cast<pid_t>(pid), SIGKILL);
        }
    }
}

void ProcessSupervisor::checkShutdownDone() {
    if (shutdownFinishedEmitted_) return;
    for (const auto& sp : procs_) {
        if (sp.proc && sp.proc->state() != QProcess::NotRunning) return;
    }
    shutdownFinishedEmitted_ = true;
    removeFifosAndRoot();
    emit shutdownFinished(!cleanupIncomplete_);
}
