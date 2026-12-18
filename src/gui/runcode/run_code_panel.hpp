#pragma once
#include "gui/runcode/run_types.hpp"

#include <QWidget>

class CodeEditor;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPropertyAnimation;
class QPushButton;
class QSplitter;
class QVariantAnimation;
class RunController;
class SyntaxHighlighter;

// The view of the Run Code panel. It shows the controller's state and sends run and cancel requests.
class RunCodePanel : public QWidget {
    Q_OBJECT
public:
    explicit RunCodePanel(RunController& controller, QWidget* parent = nullptr);

    void setDark(bool dark);
    void setLimits(int timeLimitMs, int memoryLimitKb);
    // Test access.
    CodeEditor* editor() const { return editor_; }

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void buildUi();
    void onState(RunState state);
    void onFinished(const RunOutcome& outcome);
    void showStatus(RunState state, Verdict verdict);
    void requestRun();
    void jumpToError();
    void setMetrics(const QString& cpu, const QString& memory);
    void updateRunEnabled();

    RunController& controller_;
    CodeEditor* editor_ = nullptr;
    SyntaxHighlighter* highlighter_ = nullptr;
    QPlainTextEdit* input_ = nullptr;
    QPlainTextEdit* output_ = nullptr;
    QPlainTextEdit* errors_ = nullptr;
    QWidget* errorsBox_ = nullptr;
    QComboBox* language_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QLabel* pill_ = nullptr;
    QLabel* dot_ = nullptr;
    QLabel* message_ = nullptr;
    QLabel* notice_ = nullptr;
    QLabel* cpu_ = nullptr;
    QLabel* memory_ = nullptr;
    QSplitter* outer_ = nullptr;
    QSplitter* right_ = nullptr;
    QVariantAnimation* pulse_ = nullptr;
    int timeLimitMs_ = 1000;
    int memoryLimitKb_ = 262144;
    RunState state_ = RunState::Idle;
};
