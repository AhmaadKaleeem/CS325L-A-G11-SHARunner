// Stand-alone Run Code panel. The Qt shell (Sherbaz) embeds RunCodePanel in the same way.
#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/runner_client.hpp"
#include "gui/runcode/theme.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QEventLoop>
#include <QMessageBox>
#include <QTimer>
#include <QVBoxLayout>

using namespace std;

namespace {

class Window : public QWidget {
public:
    Window(RunController& controller, RunCodePanel& panel) : controller_(controller) {
        setWindowTitle(QStringLiteral("SHA Runner: Run Code"));
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(&panel);
        resize(1100, 700);
    }

protected:
    void closeEvent(QCloseEvent* event) override {
        if (controller_.busy()) {
            const auto answer = QMessageBox::question(this, windowTitle(), QStringLiteral("Stop the run and close?"));
            if (answer != QMessageBox::Yes) {
                event->ignore();
                return;
            }
            // Wait for the Runner to report cleanup, at most three seconds.
            QEventLoop wait;
            QTimer::singleShot(3000, &wait, &QEventLoop::quit);
            connect(&controller_, &RunController::stateChanged, &wait, [&](RunState s) {
                if (s == RunState::Done) wait.quit();
            });
            controller_.shutdown();
            wait.exec();
        }
        event->accept();
    }

private:
    RunController& controller_;
};

}  // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("sharunner-runcode"));
    const QString runner = argc > 1 ? QString::fromLocal8Bit(argv[1])
                                    : QApplication::applicationDirPath() + "/sharunner-runner";
    Theme theme(app);
    RunnerClient client(runner);
    RunController controller(client);
    RunCodePanel panel(controller);
    QObject::connect(&theme, &Theme::changed, &panel, &RunCodePanel::setDark);
    panel.setDark(theme.dark());
    Window window(controller, panel);
    window.show();
    return app.exec();
}
