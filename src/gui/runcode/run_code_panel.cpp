#include "gui/runcode/run_code_panel.hpp"

#include "gui/runcode/code_editor.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/run_text.hpp"
#include "gui/runcode/syntax_highlighter.hpp"

#include <QAccessible>
#include <QComboBox>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QStyle>
#include <QVBoxLayout>
#include <QVariantAnimation>

using namespace std;

namespace {

QLabel* caption(const QString& text, const char* name = "caption") {
    auto* label = new QLabel(text);
    label->setObjectName(QLatin1String(name));
    return label;
}

// A titled box: a header label above a widget.
QWidget* titled(const QString& title, QWidget* body) {
    auto* box = new QWidget;
    auto* layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(caption(title, "heading"));
    layout->addWidget(body, 1);
    return box;
}

bool reducedMotion() { return qEnvironmentVariableIntValue("SHARUNNER_REDUCED_MOTION") != 0; }

}  // namespace

RunCodePanel::RunCodePanel(RunController& controller, QWidget* parent) : QWidget(parent), controller_(controller) {
    buildUi();
    connect(&controller_, &RunController::stateChanged, this, &RunCodePanel::onState);
    connect(&controller_, &RunController::finished, this, &RunCodePanel::onFinished);
    connect(&controller_, &RunController::notice, this, [this](const QString& text) { notice_->setText(text); });
    showStatus(RunState::Idle, Verdict::None);
}

void RunCodePanel::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Toolbar: language, run, cancel, status.
    auto* toolbar = new QWidget;
    toolbar->setObjectName("toolbar");
    toolbar->setFixedHeight(44);
    auto* bar = new QHBoxLayout(toolbar);
    bar->setContentsMargins(12, 8, 12, 8);
    bar->setSpacing(8);
    language_ = new QComboBox;
    language_->addItem(QStringLiteral("C++"), QStringLiteral("cpp"));
    language_->addItem(QStringLiteral("C"), QStringLiteral("c"));
    language_->addItem(QStringLiteral("Python"), QStringLiteral("python"));
    language_->setAccessibleName(QStringLiteral("Language"));
    run_ = new QPushButton(QStringLiteral("Run code"));
    run_->setObjectName("run");
    run_->setToolTip(QStringLiteral("Run code (Ctrl+Enter)"));
    run_->setAccessibleName(QStringLiteral("Run code"));
    cancel_ = new QPushButton(QStringLiteral("Cancel run"));
    cancel_->setObjectName("cancel");
    cancel_->setToolTip(QStringLiteral("Cancel run (Esc)"));
    cancel_->setAccessibleName(QStringLiteral("Cancel run"));
    cancel_->hide();
    dot_ = new QLabel;
    dot_->setFixedSize(8, 8);
    dot_->setStyleSheet(QStringLiteral("background: #F150F2; border-radius: 4px;"));
    dot_->hide();
    pill_ = new QLabel;
    pill_->setObjectName("statusPill");
    pill_->setAccessibleName(QStringLiteral("Status"));
    notice_ = new QLabel;
    notice_->setObjectName("notice");
    bar->addWidget(language_);
    bar->addWidget(run_);
    bar->addWidget(cancel_);
    bar->addSpacing(12);
    bar->addWidget(dot_);
    bar->addWidget(pill_);
    bar->addWidget(notice_, 1);
    root->addWidget(toolbar);

    editor_ = new CodeEditor;
    highlighter_ = new SyntaxHighlighter(editor_->document());
    errors_ = new QPlainTextEdit;
    errors_->setReadOnly(true);
    errors_->setAccessibleName(QStringLiteral("Compile errors"));
    errors_->setPlaceholderText(QStringLiteral("No compile errors."));
    errorsBox_ = titled(QStringLiteral("Compile errors"), errors_);
    errorsBox_->hide();

    auto* left = new QSplitter(Qt::Vertical);
    left->addWidget(titled(QStringLiteral("Source code"), editor_));
    left->addWidget(errorsBox_);
    left->setStretchFactor(0, 3);

    input_ = new QPlainTextEdit;
    input_->setAccessibleName(QStringLiteral("Custom input"));
    input_->setPlaceholderText(QStringLiteral("Type what your program reads. Leave empty if none."));
    output_ = new QPlainTextEdit;
    output_->setReadOnly(true);
    output_->setAccessibleName(QStringLiteral("Program output"));
    output_->setPlaceholderText(QStringLiteral("No output yet. Run your code to see the result here."));
    message_ = new QLabel;
    message_->setWordWrap(true);
    message_->setAccessibleName(QStringLiteral("Result message"));
    cpu_ = new QLabel;
    cpu_->setObjectName("metricValue");
    cpu_->setAccessibleName(QStringLiteral("CPU time in milliseconds"));
    memory_ = new QLabel;
    memory_->setObjectName("metricValue");
    memory_->setAccessibleName(QStringLiteral("Peak memory in kilobytes"));

    auto* outputBody = new QWidget;
    auto* outputLayout = new QVBoxLayout(outputBody);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    outputLayout->setSpacing(4);
    outputLayout->addWidget(output_, 1);
    outputLayout->addWidget(message_);
    auto* metrics = new QHBoxLayout;
    metrics->setSpacing(8);
    metrics->addWidget(caption(QStringLiteral("CPU time (ms)"), "metricName"));
    metrics->addWidget(cpu_);
    metrics->addSpacing(20);
    metrics->addWidget(caption(QStringLiteral("Peak memory (KB)"), "metricName"));
    metrics->addWidget(memory_);
    metrics->addStretch(1);
    outputLayout->addLayout(metrics);

    right_ = new QSplitter(Qt::Vertical);
    right_->addWidget(titled(QStringLiteral("Input"), input_));
    right_->addWidget(titled(QStringLiteral("Program output"), outputBody));
    right_->setStretchFactor(0, 38);
    right_->setStretchFactor(1, 62);

    outer_ = new QSplitter(Qt::Horizontal);
    outer_->addWidget(left);
    outer_->addWidget(right_);
    outer_->setStretchFactor(0, 62);
    outer_->setStretchFactor(1, 38);
    outer_->setContentsMargins(12, 12, 12, 12);
    root->addWidget(outer_, 1);

    pulse_ = new QVariantAnimation(this);
    auto* effect = new QGraphicsOpacityEffect(dot_);
    dot_->setGraphicsEffect(effect);
    pulse_->setStartValue(1.0);
    pulse_->setKeyValueAt(0.5, 0.382);
    pulse_->setEndValue(1.0);
    pulse_->setDuration(1000);
    pulse_->setLoopCount(-1);
    connect(pulse_, &QVariantAnimation::valueChanged, this, [effect](const QVariant& v) { effect->setOpacity(v.toDouble()); });

    connect(run_, &QPushButton::clicked, this, &RunCodePanel::requestRun);
    connect(cancel_, &QPushButton::clicked, &controller_, &RunController::cancel);
    connect(editor_, &QPlainTextEdit::textChanged, this, &RunCodePanel::updateRunEnabled);
    connect(language_, &QComboBox::currentIndexChanged, this, [this] {
        highlighter_->setLanguage(language_->currentData().toString());
    });
    connect(errors_, &QPlainTextEdit::cursorPositionChanged, this, &RunCodePanel::jumpToError);

    for (const char* key : {"Ctrl+Return", "Ctrl+Enter", "F5"}) {
        auto* shortcut = new QShortcut(QKeySequence(QString::fromLatin1(key)), this);
        connect(shortcut, &QShortcut::activated, this, &RunCodePanel::requestRun);
    }
    // Esc inside the editor belongs to the editor. Elsewhere it cancels.
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escape, &QShortcut::activated, this, [this] { if (!editor_->hasFocus()) controller_.cancel(); });
    auto* hard = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")), this);
    connect(hard, &QShortcut::activated, &controller_, &RunController::cancel);

    setTabOrder(language_, editor_);
    setTabOrder(editor_, input_);
    setTabOrder(input_, run_);
    setTabOrder(run_, cancel_);
    setTabOrder(cancel_, output_);
    updateRunEnabled();
}

void RunCodePanel::setDark(bool dark) { editor_->setDark(dark); highlighter_->setDark(dark); }

void RunCodePanel::setLimits(int timeLimitMs, int memoryLimitKb) {
    timeLimitMs_ = timeLimitMs;
    memoryLimitKb_ = memoryLimitKb;
}

void RunCodePanel::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    // Narrow window: editor on top, input and output side by side below.
    const bool narrow = width() < 800;
    outer_->setOrientation(narrow ? Qt::Vertical : Qt::Horizontal);
    right_->setOrientation(narrow ? Qt::Horizontal : Qt::Vertical);
}

void RunCodePanel::updateRunEnabled() {
    run_->setEnabled(!controller_.busy() && !editor_->toPlainText().trimmed().isEmpty());
}

void RunCodePanel::requestRun() {
    if (!run_->isEnabled()) return;
    RunRequest request;
    request.language = language_->currentData().toString();
    request.source = editor_->toPlainText();
    request.input = input_->toPlainText();
    request.timeLimitMs = timeLimitMs_;
    request.memoryLimitKb = memoryLimitKb_;
    controller_.start(request);
}

void RunCodePanel::setMetrics(const QString& cpu, const QString& memory) {
    cpu_->setText(cpu);
    memory_->setText(memory);
}

void RunCodePanel::showStatus(RunState state, Verdict verdict) {
    const QString text = statusText(state, verdict);
    pill_->setText(text);
    pill_->setProperty("tone", statusTone(state, verdict));
    pill_->style()->unpolish(pill_);
    pill_->style()->polish(pill_);
    pill_->setAccessibleDescription(text);
    QAccessibleEvent event(pill_, QAccessible::NameChanged);
    QAccessible::updateAccessibility(&event);
}

void RunCodePanel::onState(RunState state) {
    state_ = state;
    const bool working = state == RunState::Compiling || state == RunState::Running;
    const bool busy = working || state == RunState::Terminating;
    language_->setEnabled(!busy);
    editor_->setReadOnly(busy);
    input_->setReadOnly(busy);
    cancel_->setEnabled(working);
    cancel_->setText(state == RunState::Terminating ? QStringLiteral("Stopping…") : QStringLiteral("Cancel run"));
    cancel_->setVisible(busy);
    updateRunEnabled();
    dot_->setVisible(working);
    if (working && !reducedMotion()) pulse_->start();
    else pulse_->stop();
    // Clear the old result when the run starts. The move from Compiling to Running keeps the empty panel.
    if (state == RunState::Compiling) {
        output_->clear();
        errors_->clear();
        errorsBox_->hide();
        message_->clear();
        notice_->clear();
        setMetrics(QStringLiteral("-"), QStringLiteral("-"));
    }
    if (state != RunState::Done) showStatus(state, Verdict::None);
}

void RunCodePanel::onFinished(const RunOutcome& o) {
    state_ = RunState::Done;
    showStatus(RunState::Done, o.verdict);
    message_->setText(verdictMessage(o));
    output_->setPlainText(o.output);
    errors_->setPlainText(o.diagnostics);
    errorsBox_->setVisible(o.verdict == Verdict::CompileError);
    QString cpu = o.cpuMs < 0 ? QStringLiteral("-") : withThousands(o.cpuMs);
    QString memory = o.memoryKb < 0 ? QStringLiteral("-") : withThousands(o.memoryKb);
    if (o.verdict == Verdict::TimeLimit && o.cpuMs >= 0)
        cpu = QStringLiteral("%1 ms of %2 ms limit").arg(cpu, withThousands(o.limitMs));
    if (o.verdict == Verdict::MemoryLimit && o.memoryKb >= 0)
        memory = QStringLiteral("%1 KB of %2 KB limit").arg(memory, withThousands(o.limitKb));
    setMetrics(cpu, memory);
    // The state signal that follows enables the controls.
}

void RunCodePanel::jumpToError() {
    if (!errors_->hasFocus()) return;
    static const QRegularExpression where(QStringLiteral(":(\\d+):(\\d+)?"));
    const auto match = where.match(errors_->textCursor().block().text());
    if (!match.hasMatch()) return;
    const int line = match.captured(1).toInt();
    QTextCursor cursor(editor_->document()->findBlockByNumber(line - 1));
    editor_->setTextCursor(cursor);
    editor_->setFocus();
}
