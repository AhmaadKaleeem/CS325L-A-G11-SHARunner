#pragma once

#include <QWidget>

class ContestController;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

// Contest and Scoreboard panel (G11-S-M7).
class ContestPanel : public QWidget {
    Q_OBJECT
public:
    explicit ContestPanel(ContestController& controller, QWidget* parent = nullptr);

    void setProblems(const QStringList& keys);

    // Test accessors.
    QTableWidget* scoreboardTable() const { return scoreboard_; }
    QTableWidget* historyTable() const { return history_; }
    QPushButton* cancelButton() const { return cancelBtn_; }
    QPushButton* submitButton() const { return submitBtn_; }
    QLabel* timerLabel() const { return timer_; }
    QLabel* statusLabel() const { return status_; }

private:
    void buildUi();
    void refreshStandings();
    void refreshHistory();
    void updateCancelEnabled();
    void onSubmit();
    void onBrowseFile();
    void onCancelSelected();

    ContestController& controller_;
    QLabel* timer_ = nullptr;
    QLabel* status_ = nullptr;
    QLineEdit* team_ = nullptr;
    QComboBox* problem_ = nullptr;
    QComboBox* lang_ = nullptr;
    QPlainTextEdit* source_ = nullptr;
    QPushButton* browseBtn_ = nullptr;
    QPushButton* submitBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QTableWidget* scoreboard_ = nullptr;
    QTableWidget* history_ = nullptr;
};
