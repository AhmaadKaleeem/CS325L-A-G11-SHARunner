#include "gui/shell/supervised_runner_link.hpp"

using namespace std;

SupervisedRunnerLink::SupervisedRunnerLink(SupervisorLink& supervisor, QObject* parent)
    : RunnerLink(parent), supervisor_(supervisor) {
    connect(&supervisor_, &SupervisorLink::allReady, this, [this]() { up_ = true; });
    connect(&supervisor_, &SupervisorLink::serviceDown, this,
            [this](ServiceRole role, const QString&) {
                if (role == ServiceRole::Runner) {
                    up_ = false;
                    emit down();
                }
            });
    connect(&supervisor_, &SupervisorLink::serviceLine, this,
            [this](ServiceRole role, const QByteArray& line) {
                if (role != ServiceRole::Runner) return;
                const QString text = QString::fromUtf8(line);
                if (text.startsWith(QLatin1String("CUSTOM_")) ||
                    text.startsWith(QLatin1String("LIMIT|")) ||
                    text.startsWith(QLatin1String("CLEANUP|")) ||
                    text.startsWith(QLatin1String("CANCEL_ACK|"))) {
                    emit frame(text.split(QLatin1Char('|')));
                }
            });
}

bool SupervisedRunnerLink::ensureStarted() {
    return up_ && !supervisor_.isShuttingDown();
}

bool SupervisedRunnerLink::isUp() const {
    return up_ && !supervisor_.isShuttingDown();
}

QString SupervisedRunnerLink::sessionRoot() const {
    return supervisor_.sessionRoot();
}

void SupervisedRunnerLink::send(const QString& frame) {
    supervisor_.sendTo(ServiceRole::Runner, frame);
}
