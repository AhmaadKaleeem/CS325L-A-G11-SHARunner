#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>

#include <array>
#include <memory>

#include "gui/runcode/frame_splitter.hpp"

enum class ServiceRole { Runner = 0, Checker = 1, Contest = 2 };

// Seam between the GUI shell/controller and the three supervised services.
class SupervisorLink : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    virtual bool startSession(const QString& sessionRoot, const QString& problemsDir) = 0;
    virtual void sendTo(ServiceRole role, const QString& frame) = 0;
    virtual void shutdown() = 0;
    virtual bool isShuttingDown() const = 0;
    virtual bool cleanupIncomplete() const = 0;
    virtual QString sessionToken() const = 0;
    virtual QString sessionRoot() const = 0;

signals:
    void serviceLine(ServiceRole role, const QByteArray& line);
    void serviceDown(ServiceRole role, const QString& reason);
    void allReady();
    void shutdownFinished(bool clean);
};

// Real QProcess supervisor owning /tmp/sharunner, its four FIFOs, and coordinated shutdown.
class ProcessSupervisor : public SupervisorLink {
    Q_OBJECT
public:
    struct Binaries {
        QString runner;
        QString checker;
        QString compare;
        QString contest;
        QString score;
        qint64 durationMs = 3600000;
    };

    explicit ProcessSupervisor(Binaries bins, QObject* parent = nullptr);
    ~ProcessSupervisor() override;

    bool startSession(const QString& sessionRoot, const QString& problemsDir) override;
    void sendTo(ServiceRole role, const QString& frame) override;
    void shutdown() override;
    bool isShuttingDown() const override { return shuttingDown_; }
    bool cleanupIncomplete() const override { return cleanupIncomplete_; }
    QString sessionToken() const override { return session_; }
    QString sessionRoot() const override { return root_; }

private:
    struct ServiceProc {
        std::unique_ptr<QProcess> proc;
        FrameSplitter splitter;
        bool ready = false;
        bool stopped = false;
        bool downReported = false;
        bool exited = false;
    };

    bool createSessionRootAndFifos(const QString& root);
    void removeFifosAndRoot();
    void startOne(ServiceRole role, const QString& program, const QStringList& args);
    void onStdout(ServiceRole role);
    void onExited(ServiceRole role);
    void onError(ServiceRole role, QProcess::ProcessError err);
    void checkAllReady();
    void checkShutdownDone();
    void escalateTerm();
    void escalateKill();
    static const char* roleName(ServiceRole role);

    Binaries bins_;
    QString root_;
    QString session_;
    bool ownsRoot_ = false;
    std::array<ServiceProc, 3> procs_;
    bool allReadyEmitted_ = false;
    bool shuttingDown_ = false;
    bool cleanupIncomplete_ = false;
    bool shutdownFinishedEmitted_ = false;
};
