#include "gui/shell/main_window.hpp"

#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/theme.hpp"
#include "gui/shell/contest_controller.hpp"
#include "gui/shell/contest_panel.hpp"
#include "gui/shell/supervisor_link.hpp"
#include "panel.hpp"

#include <QCloseEvent>
#include <QComboBox>
#include <QEventLoop>
#include <QHBoxLayout>
#include <QLabel>
#include <QTabWidget>
#include <QTimer>

using namespace std;

MainWindow::MainWindow(SupervisorLink& supervisor, ContestController& contestController,
                       ContestPanel* contestPanel, ProblemsPanel* problemsPanel,
                       RunCodePanel* runCodePanel, Theme* theme, QWidget* parent)
    : QMainWindow(parent), supervisor_(supervisor), contestController_(contestController) {
    setWindowTitle(QStringLiteral("SHA Runner — Online Judge"));
    resize(1200, 760);

    tabs_ = new QTabWidget(this);
    tabs_->addTab(contestPanel, QStringLiteral("Contest && Scoreboard"));
    tabs_->addTab(problemsPanel, QStringLiteral("Problems && Tests"));
    tabs_->addTab(runCodePanel, QStringLiteral("Run Code"));

    if (theme) {
        auto* corner = new QWidget(tabs_);
        auto* cornerLayout = new QHBoxLayout(corner);
        cornerLayout->setContentsMargins(0, 2, 8, 2);
        cornerLayout->setSpacing(6);
        auto* lbl = new QLabel(QStringLiteral("Theme"), corner);
        lbl->setObjectName(QStringLiteral("caption"));
        auto* picker = new QComboBox(corner);
        picker->setAccessibleName(QStringLiteral("Theme"));
        picker->addItem(QStringLiteral("Auto"), static_cast<int>(Theme::Mode::Auto));
        picker->addItem(QStringLiteral("Light"), static_cast<int>(Theme::Mode::Light));
        picker->addItem(QStringLiteral("Dark"), static_cast<int>(Theme::Mode::Dark));
        picker->setCurrentIndex(static_cast<int>(theme->mode()));
        connect(picker, &QComboBox::currentIndexChanged, this, [theme, picker](int) {
            theme->setMode(static_cast<Theme::Mode>(picker->currentData().toInt()));
        });
        cornerLayout->addWidget(lbl);
        cornerLayout->addWidget(picker);
        tabs_->setCornerWidget(corner, Qt::TopRightCorner);
    }

    setCentralWidget(tabs_);

    // Contract: ProblemsPanel::feedLine returns before ContestController relays RELEASE.
    contestController_.setCheckerSink([problemsPanel](const QByteArray& line) {
        if (problemsPanel) problemsPanel->feedLine(line);
    });
    connect(&supervisor_, &SupervisorLink::serviceDown, this,
            [problemsPanel](ServiceRole role, const QString& reason) {
                if (role == ServiceRole::Checker && problemsPanel) {
                    problemsPanel->serviceError(
                        QStringLiteral("Checker stopped (%1). Active work interrupted.").arg(reason));
                }
            });
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!supervisor_.isShuttingDown()) {
        QEventLoop wait;
        QTimer::singleShot(4500, &wait, &QEventLoop::quit);
        connect(&supervisor_, &SupervisorLink::shutdownFinished, &wait, &QEventLoop::quit);
        supervisor_.shutdown();
        if (!supervisor_.isShuttingDown()) {
            event->accept();
            return;
        }
        wait.exec();
    }
    event->accept();
}
