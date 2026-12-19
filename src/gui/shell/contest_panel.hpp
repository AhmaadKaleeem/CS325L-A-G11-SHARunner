#pragma once

#include <QStringList>
#include <QWidget>

class CodeEditor;
class ContestCharts;
class ContestController;
class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class SyntaxHighlighter;

class ContestPanel : public QWidget {
    Q_OBJECT
public:
    explicit ContestPanel(ContestController& controller, QWidget* parent = nullptr);

    void setDark(bool dark);

    QTableWidget* scoreboardTable() const { return scoreboard_; }
    QTableWidget* historyTable() const { return history_; }
    QPushButton* cancelButton() const { return cancelBtn_; }
    QPushButton* submitButton() const { return submitBtn_; }
    QLabel* timerLabel() const { return timer_; }
    QLabel* statusLabel() const { return status_; }

signals:
    void solutionSent();

private:
    QWidget* buildClock();
    QWidget* buildProblemStatement();
    QWidget* buildSubmission();
    QWidget* buildWorkspace();
    QWidget* buildProblems();
    void updateClock();
    void updateSubmit();
    void updateCancelEnabled();
    void refreshProblems();
    void refreshStandings();
    void refreshHistory(int row = -1);
    void updateHistoryRow(int row);
    void editDuration();
    void editProblem();
    void onSubmit();
    void onBrowseFile();

    ContestController& controller_;
    ContestCharts* charts_;
    bool dark_ = false;
    QString language_ = QStringLiteral("c");
    QStringList problemColumns_;
    QLabel* timer_;
    QLabel* state_;
    QLabel* status_;
    QProgressBar* progress_;
    QPushButton* lengthBtn_;
    QComboBox* team_;
    QComboBox* problem_;
    QPlainTextEdit* preview_;
    CodeEditor* source_;
    SyntaxHighlighter* highlighter_;
    QLabel* hint_;
    QPushButton* submitBtn_;
    QPushButton* cancelBtn_;
    QTableWidget* scoreboard_;
    QTableWidget* history_;
    QLabel* standingsEmpty_;
    QLabel* historyEmpty_;
    QListWidget* problemList_;
    QLabel* problemsEmpty_;
    QPlainTextEdit* statement_;
};
