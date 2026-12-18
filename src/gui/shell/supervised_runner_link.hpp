#pragma once

#include "gui/runcode/runner_link.hpp"
#include "gui/shell/supervisor_link.hpp"

// Adapts SupervisorLink's Runner channel to RunCodePanel's RunnerLink interface.
class SupervisedRunnerLink : public RunnerLink {
    Q_OBJECT
public:
    explicit SupervisedRunnerLink(SupervisorLink& supervisor, QObject* parent = nullptr);

    bool ensureStarted() override;
    bool isUp() const override;
    QString sessionRoot() const override;
    void send(const QString& frame) override;

private:
    SupervisorLink& supervisor_;
    bool up_ = false;
};
