#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/theme.hpp"
#include "gui/shell/contest_controller.hpp"
#include "gui/shell/contest_panel.hpp"
#include "gui/shell/main_window.hpp"
#include "gui/shell/supervised_runner_link.hpp"
#include "gui/shell/supervisor_link.hpp"
#include "panel.hpp"

#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QSocketNotifier>

#include <csignal>
#include <cerrno>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

using namespace std;

namespace {

int sigPair[2] = {-1, -1};

void onSigInt(int) {
    const int saved = errno;
    char b = 1;
    ssize_t ignored = ::write(sigPair[0], &b, 1);
    (void)ignored;
    errno = saved;
}

}  // namespace

int main(int argc, char* argv[]) {
    // Install the handler before creating FIFOs or starting any service.
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sigPair) != 0) {
        std::perror("SHA Runner: shutdown socket");
        return 1;
    }
    struct sigaction action{};
    action.sa_handler = onSigInt;
    sigemptyset(&action.sa_mask);
    if (::sigaction(SIGINT, &action, nullptr) != 0 || ::sigaction(SIGTERM, &action, nullptr) != 0) {
        std::perror("SHA Runner: shutdown handler");
        return 1;
    }

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("sharunner-gui"));

    const QString appDir = QApplication::applicationDirPath();
    ProcessSupervisor::Binaries bins;
    bins.runner = qEnvironmentVariable("SHARUNNER_RUNNER", appDir + QStringLiteral("/sharunner-runner"));
    bins.checker = qEnvironmentVariable("SHARUNNER_CHECKER", appDir + QStringLiteral("/sharunner-checker"));
    bins.compare = qEnvironmentVariable("SHARUNNER_COMPARE", appDir + QStringLiteral("/sha-compare"));
    bins.contest = qEnvironmentVariable("SHARUNNER_CONTEST", appDir + QStringLiteral("/sharunner-contest"));
    bins.score = qEnvironmentVariable("SHARUNNER_SCORE", appDir + QStringLiteral("/sha-score"));
    if (qEnvironmentVariableIsSet("SHARUNNER_DURATION_MS")) {
        bins.durationMs = qEnvironmentVariableIntValue("SHARUNNER_DURATION_MS");
    }

    const QString problemsDir = argc > 1 ? QString::fromLocal8Bit(argv[1])
                                         : QDir::currentPath() + QStringLiteral("/module2-242790/checker/problems");
    const QString sessionRoot = QStringLiteral("/tmp/sharunner");

    Theme theme(app);
    ProcessSupervisor supervisor(bins);
    if (!supervisor.startSession(sessionRoot, problemsDir)) {
        QMessageBox::critical(nullptr, QStringLiteral("SHA Runner"),
                              QStringLiteral("Could not create session root %1.").arg(sessionRoot));
        return 1;
    }

    ContestController contestController(supervisor, problemsDir, bins.durationMs);
    auto* contestPanel = new ContestPanel(contestController);
    QObject::connect(&theme, &Theme::changed, contestPanel, &ContestPanel::setDark);
    contestPanel->setDark(theme.dark());
    auto* problemsPanel = new ProblemsPanel(problemsDir);
    QObject::connect(&contestController, &ContestController::problemsChanged, problemsPanel, [&contestController, problemsPanel] {
        problemsPanel->appendProblems(contestController.problems());
    });

    SupervisedRunnerLink runnerLink(supervisor);
    RunController runController(runnerLink);
    auto* runCodePanel = new RunCodePanel(runController);
    QObject::connect(&theme, &Theme::changed, runCodePanel, &RunCodePanel::setDark);
    runCodePanel->setDark(theme.dark());

    MainWindow window(supervisor, contestController, contestPanel, problemsPanel, runCodePanel,
                      &theme);

    auto* notifier = new QSocketNotifier(sigPair[1], QSocketNotifier::Read, &window);
    QObject::connect(notifier, &QSocketNotifier::activated, &window, [&window, notifier]() {
        notifier->setEnabled(false);
        char tmp[16];
        ssize_t ignored = ::read(sigPair[1], tmp, sizeof(tmp));
        (void)ignored;
        window.close();
    });

    window.show();
    return app.exec();
}
