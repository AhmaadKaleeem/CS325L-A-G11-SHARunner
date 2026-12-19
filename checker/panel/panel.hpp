// Problems and Tests panel (G11-H-M7). The main window embeds it and hands it the Checker's output.
//
// Contract for the supervisor: call feedLine for every Checker stdout line, from the GUI thread, as
// a direct call, and return from it before relaying a RELEASE to the Runner: the output of a sample
// test is read inside that call. Keep reading stdout; a full pipe stops the Checker.
#pragma once

#include <QHash>
#include <QWidget>

#include "files.hpp"

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QTableWidget;

class ProblemsPanel : public QWidget {
    Q_OBJECT

public:
    explicit ProblemsPanel(const QString &problemsDir, QWidget *parent = nullptr);
    void appendProblems(const QList<Problem>& inventory);

public slots:
    void feedLine(const QByteArray &line);       // without the LF; unknown lines are ignored
    void serviceError(const QString &message);  // shown until the next evaluation starts

private:
    struct Test {
        int verdict = -1;  // IPC_AC.., or -1 while there is no result
        quint32 line = 0;  // first differing line
        Window actual;     // copied when the event arrived; samples only
    };
    struct Submission {
        QString problem;
        QList<Test> tests;
        int verdict = -1;
        int passed = 0;
        bool cancelled = false;
    };

    void showProblem(int pick);  // the test to select, or -1 to keep the selection
    void showStatement();
    int firstFailure() const;
    void showTest();
    const Problem *current() const;
    const Submission *shown() const;

    QString dir;
    QList<Problem> problems;
    // shortcut: every submission of the session is kept; a contest has few.
    QHash<QString, Submission> submissions;
    QHash<QString, QString> latest;  // problem -> id of its newest submission

    QListWidget *list;
    QPlainTextEdit *statement, *solution, *input, *expected, *actual;
    QLabel *error, *status, *detail;
    QTableWidget *table;
};
