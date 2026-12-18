#pragma once

#include <QMainWindow>

class ContestController;
class ContestPanel;
class ProblemsPanel;
class QCloseEvent;
class QTabWidget;
class RunCodePanel;
class SupervisorLink;
class Theme;

// Main window hosting Contest & Scoreboard, Problems & Tests, and Run Code panels.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(SupervisorLink& supervisor, ContestController& contestController,
               ContestPanel* contestPanel, ProblemsPanel* problemsPanel,
               RunCodePanel* runCodePanel, Theme* theme = nullptr, QWidget* parent = nullptr);

    QTabWidget* tabs() const { return tabs_; }

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    SupervisorLink& supervisor_;
    ContestController& contestController_;
    QTabWidget* tabs_ = nullptr;
};
