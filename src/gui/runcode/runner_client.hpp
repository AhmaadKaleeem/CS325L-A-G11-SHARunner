#pragma once
#include "gui/runcode/frame_splitter.hpp"
#include "gui/runcode/runner_link.hpp"

#include <QProcess>
#include <QTemporaryDir>

#include <memory>

// Starts sharunner-runner as a QProcess child on a private session root and speaks the stdin/stdout frames.
// Nothing here blocks: QProcess signals carry all input and output.
class RunnerClient : public RunnerLink {
    Q_OBJECT
public:
    explicit RunnerClient(QString runnerPath, QObject* parent = nullptr);
    ~RunnerClient() override;

    bool ensureStarted() override;
    bool isUp() const override { return process_.state() != QProcess::NotRunning; }
    QString sessionRoot() const override { return root_ ? root_->path() : QString(); }
    void send(const QString& frame) override;

private:
    void readOutput();
    bool makeSession();

    QString runnerPath_;
    QProcess process_;
    std::unique_ptr<QTemporaryDir> root_;
    FrameSplitter splitter_;
};
