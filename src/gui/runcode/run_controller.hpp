#pragma once
#include "gui/runcode/run_types.hpp"
#include "gui/runcode/runner_link.hpp"

#include <QObject>

// The state machine of one custom run. It keeps one run id and drops frames with another id.
// The first terminal event of a run wins. Later frames for the same id change nothing.
class RunController : public QObject {
    Q_OBJECT
public:
    RunController(RunnerLink& link, QObject* parent = nullptr);

    RunState state() const { return state_; }
    bool busy() const {
        return state_ == RunState::Compiling || state_ == RunState::Running || state_ == RunState::Terminating;
    }

public slots:
    void start(const RunRequest& request);
    void cancel();
    // Ask a running program to stop. The shell calls this before it closes the window.
    void shutdown() { cancel(); }

signals:
    void stateChanged(RunState state);
    void finished(const RunOutcome& outcome);
    void notice(const QString& text);

private:
    void onFrame(const QStringList& fields);
    void onDown();
    void finish(RunOutcome outcome);
    void setState(RunState state);
    bool stage(const RunRequest& request, QString& source, QString& input);

    RunnerLink& link_;
    RunState state_ = RunState::Idle;
    QString id_;
    QString stageDir_;
    int timeLimitMs_ = 0;
    qint64 memoryLimitKb_ = 0;
    bool cancelRequested_ = false;
    Verdict limitHit_ = Verdict::None;
};
