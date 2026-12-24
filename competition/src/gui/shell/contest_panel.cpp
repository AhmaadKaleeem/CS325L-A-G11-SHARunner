#include "gui/shell/contest_panel.hpp"

#include "gui/runcode/code_editor.hpp"
#include "gui/runcode/syntax_highlighter.hpp"
#include "gui/runcode/theme.hpp"
#include "gui/shell/contest_charts.hpp"
#include "gui/shell/contest_controller.hpp"
#include "problem_text.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPalette>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSizePolicy>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTextCursor>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

using namespace std;

namespace {

constexpr qint64 minuteMs = 60000;
constexpr qint64 sourceLimit = 1024 * 1024;

void setTone(QWidget* widget, const char* name, const QVariant& value) {
    if (widget->property(name) == value) return;
    widget->setProperty(name, value);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

QFrame* card(QWidget* parent) {
    auto* frame = new QFrame(parent);
    frame->setObjectName("contestCard");
    return frame;
}

QLabel* label(QWidget* parent, const QString& text, const char* name = nullptr) {
    auto* result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    if (name) result->setObjectName(QLatin1String(name));
    return result;
}

using Segment = pair<const char*, const char*>;

QHBoxLayout* segments(QWidget* parent, QButtonGroup* group, initializer_list<Segment> choices) {
    auto* layout = new QHBoxLayout;
    layout->setSpacing(4);
    int index = 0;
    for (const auto& choice : choices) {
        auto* button = new QPushButton(QLatin1String(choice.first), parent);
        button->setCheckable(true);
        button->setProperty("segment", true);
        if (choice.second) button->setObjectName(QLatin1String(choice.second));
        group->addButton(button, index++);
        button->setChecked(index == 1);
        layout->addWidget(button);
    }
    return layout;
}

QTableWidget* table(QWidget* parent, const QStringList& headings, const QString& name) {
    auto* result = new QTableWidget(0, headings.size(), parent);
    result->setHorizontalHeaderLabels(headings);
    result->setAccessibleName(name);
    result->setEditTriggers(QAbstractItemView::NoEditTriggers);
    result->setSelectionBehavior(QAbstractItemView::SelectRows);
    result->setSelectionMode(QAbstractItemView::SingleSelection);
    result->setAlternatingRowColors(true);
    result->verticalHeader()->hide();
    result->verticalHeader()->setDefaultSectionSize(30);
    result->horizontalHeader()->setDefaultSectionSize(80);
    result->horizontalHeader()->setMinimumSectionSize(42);
    return result;
}

class PillDelegate final : public QStyledItemDelegate {
public:
    PillDelegate(const bool& dark, QObject* parent) : QStyledItemDelegate(parent), dark_(dark) {}

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QString tone = index.data(Qt::UserRole).toString();
        if (tone.isEmpty()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        QStyleOptionViewItem background(option);
        initStyleOption(&background, index);
        const auto* style = option.widget->style();
        background.text.clear();
        style->drawControl(QStyle::CE_ItemViewItem, &background, painter, background.widget);
        const QString text = option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight,
                                                           max(0, option.rect.width() - 18));
        const int width = option.fontMetrics.horizontalAdvance(text) + 14;
        const QRect chip(option.rect.center().x() - width / 2, option.rect.center().y() - 10, width, 21);
        QColor bg, fg;
        theme::pill(dark_, tone, &bg, &fg);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(bg);
        painter->drawRoundedRect(chip, 7, 7);
        painter->setPen(fg);
        painter->drawText(chip, Qt::AlignCenter, text);
        painter->restore();
    }

private:
    const bool& dark_;
};

void cell(QTableWidget* target, int row, int col, const QString& text, const QString& tone = {}) {
    if (auto* item = target->item(row, col)) {
        item->setText(text);
        const QVariant marker = tone.isEmpty() ? QVariant{} : QVariant(tone);
        if (item->data(Qt::UserRole) != marker) item->setData(Qt::UserRole, marker);
        item->setToolTip(text);
        return;
    }
    auto* item = new QTableWidgetItem(text);
    if (!tone.isEmpty()) item->setData(Qt::UserRole, tone);
    item->setToolTip(text);
    target->setItem(row, col, item);
}

QString formatTime(qint64 ms) {
    const qint64 seconds = (ms + 999) / 1000;
    return QStringLiteral("%1:%2").arg(seconds / 60, 2, 10, QLatin1Char('0'))
                                  .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QString teamName(const QComboBox* team) {
    return team->currentText().trimmed();
}

}

ContestPanel::ContestPanel(ContestController& controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);
    root->addWidget(buildClock());

    root->addWidget(buildWorkspace(), 1);

    connect(&controller_, &ContestController::readyChanged, this, &ContestPanel::updateClock);
    connect(&controller_, &ContestController::timerChanged, this, &ContestPanel::updateClock);
    connect(&controller_, &ContestController::problemsChanged, this, &ContestPanel::refreshProblems);
    connect(&controller_, &ContestController::standingsChanged, this, &ContestPanel::refreshStandings);
    connect(&controller_, &ContestController::submissionsChanged, this, &ContestPanel::refreshHistory);
    connect(&controller_, &ContestController::statusMessage, this, [this](const QString& message) {
        status_->setText(message);
    });
    refreshProblems();
    refreshHistory();
    updateClock();
}

QWidget* ContestPanel::buildClock() {
    auto* frame = card(this);
    auto* layout = new QHBoxLayout(frame);
    layout->setContentsMargins(14, 8, 14, 8);
    layout->setSpacing(14);

    auto* reading = new QVBoxLayout;
    reading->setSpacing(0);
    reading->addWidget(label(frame, QStringLiteral("Time Remaining")));
    timer_ = label(frame, QStringLiteral("--:--"), "contestClock");
    timer_->setAccessibleName(QStringLiteral("Contest time remaining"));
    reading->addWidget(timer_);
    layout->addLayout(reading);

    auto* session = new QVBoxLayout;
    session->setSpacing(6);
    auto* toolbar = new QHBoxLayout;
    state_ = label(frame, QStringLiteral("Waiting"), "statusPill");
    status_ = label(frame, QString{});
    toolbar->addWidget(state_, 0, Qt::AlignVCenter);
    toolbar->addWidget(status_, 1);
    session->addLayout(toolbar);
    progress_ = new QProgressBar(frame);
    progress_->setObjectName("contestProgress");
    progress_->setAccessibleName(QStringLiteral("Elapsed contest time"));
    progress_->setRange(0, 1000);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(8);
    session->addWidget(progress_);
    layout->addLayout(session, 1);

    lengthBtn_ = new QPushButton(QStringLiteral("Contest Length"), frame);
    lengthBtn_->setObjectName("contestLengthButton");
    layout->addWidget(lengthBtn_);
    connect(lengthBtn_, &QPushButton::clicked, this, &ContestPanel::editDuration);
    return frame;
}

QWidget* ContestPanel::buildProblemStatement() {
    auto* frame = new QWidget;
    frame->setMinimumWidth(250);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(0, 0, 4, 0);
    layout->setSpacing(6);
    problem_ = new QComboBox(frame);
    problem_->setObjectName("contestProblem");
    auto* problemLabel = label(frame, QStringLiteral("&Problem"), "heading");
    problemLabel->setBuddy(problem_);
    layout->addWidget(problemLabel);
    layout->addWidget(problem_);

    preview_ = new QPlainTextEdit(frame);
    preview_->setObjectName("contestStatement");
    preview_->setReadOnly(true);
    preview_->setAccessibleName(QStringLiteral("Problem Statement"));
    preview_->setPlaceholderText(QStringLiteral("Select a problem."));
    preview_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    layout->addWidget(preview_, 1);
    connect(problem_, &QComboBox::currentIndexChanged, this, [this] {
        const QString key = problem_->currentData().toString();
        preview_->clear();
        for (const auto& problem : controller_.problems()) {
            if (problem.key != key) continue;
            showProblemText(*preview_, problem.statement);
            break;
        }
        updateSubmit();
    });
    return frame;
}

QWidget* ContestPanel::buildSubmission() {
    auto* frame = new QWidget;
    frame->setMinimumWidth(340);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(4, 0, 0, 0);
    layout->setSpacing(6);
    layout->addWidget(label(frame, QStringLiteral("Source Code"), "heading"));

    team_ = new QComboBox(frame);
    team_->setObjectName("contestTeam");
    team_->setEditable(true);
    team_->setInsertPolicy(QComboBox::NoInsert);
    team_->lineEdit()->setPlaceholderText(QStringLiteral("Team name"));
    team_->addItems(QSettings().value("contest/teams").toStringList());
    team_->setCurrentIndex(-1);
    team_->clearEditText();
    auto* teamForm = new QFormLayout;
    teamForm->addRow(QStringLiteral("&Team"), team_);
    layout->addLayout(teamForm);

    auto* languages = new QButtonGroup(frame);
    auto* languageRow = segments(frame, languages, {{"C", "contestC"}, {"C++", "contestCpp"},
                                                   {"Python", "contestPython"}});
    languageRow->insertWidget(0, label(frame, QStringLiteral("Language")));
    for (auto* button : languages->buttons()) button->setMinimumWidth(68);
    languageRow->addStretch(1);
    layout->addLayout(languageRow);
    source_ = new CodeEditor(frame);
    source_->setObjectName("contestSource");
    source_->setAccessibleName(QStringLiteral("Source Code"));
    layout->addWidget(source_, 1);
    highlighter_ = new SyntaxHighlighter(source_->document());
    highlighter_->setLanguage(language_);

    auto* actions = new QHBoxLayout;
    auto* open = new QPushButton(QStringLiteral("Open File"), frame);
    submitBtn_ = new QPushButton(QStringLiteral("Submit"), frame);
    submitBtn_->setObjectName("run");
    actions->addWidget(open);
    actions->addStretch(1);
    actions->addWidget(submitBtn_);
    layout->addLayout(actions);
    hint_ = label(frame, QString{}, "contestHint");
    hint_->setWordWrap(true);
    layout->addWidget(hint_);

    connect(team_, &QComboBox::editTextChanged, this, &ContestPanel::updateSubmit);
    connect(source_, &QPlainTextEdit::textChanged, this, &ContestPanel::updateSubmit);
    connect(languages, &QButtonGroup::idClicked, this, [this](int id) {
        const QStringList keys = {QStringLiteral("c"), QStringLiteral("cpp"), QStringLiteral("python")};
        language_ = keys.at(id);
        highlighter_->setLanguage(language_);
    });
    connect(open, &QPushButton::clicked, this, &ContestPanel::onBrowseFile);
    connect(submitBtn_, &QPushButton::clicked, this, &ContestPanel::onSubmit);
    return frame;
}

QWidget* ContestPanel::buildWorkspace() {
    auto* frame = card(this);
    frame->setMinimumWidth(380);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(12, 10, 12, 10);
    auto* views = new QButtonGroup(frame);
    layout->addLayout(segments(frame, views, {{"Code", "contestCode"}, {"Standings", "contestStandings"},
                                            {"Submissions", "contestSubmissions"},
                                            {"Problems", "contestProblems"}, {"Charts", "contestChartsTab"}}));
    auto* pages = new QStackedWidget(frame);
    pages->setObjectName("contestPages");
    layout->addWidget(pages, 1);

    auto* workArea = new QSplitter(Qt::Horizontal);
    workArea->setChildrenCollapsible(false);
    workArea->setHandleWidth(7);
    workArea->addWidget(buildProblemStatement());
    workArea->addWidget(buildSubmission());
    workArea->setSizes({390, 610});
    pages->addWidget(workArea);

    auto* boardPage = new QWidget;
    auto* boardLayout = new QVBoxLayout(boardPage);
    boardLayout->setContentsMargins(0, 0, 0, 0);
    standingsEmpty_ = label(boardPage, QStringLiteral("No standings yet."), "contestHint");
    standingsEmpty_->setWordWrap(true);
    boardLayout->addWidget(standingsEmpty_);
    scoreboard_ = table(boardPage, {"Rank", "Team", "Solved", "Penalty"}, QStringLiteral("Standings"));
    scoreboard_->setItemDelegate(new PillDelegate(dark_, scoreboard_));
    scoreboard_->setColumnWidth(0, 54);
    scoreboard_->setColumnWidth(1, 110);
    scoreboard_->setColumnWidth(2, 62);
    scoreboard_->setColumnWidth(3, 72);
    boardLayout->addWidget(scoreboard_, 1);
    pages->addWidget(boardPage);

    auto* historyPage = new QWidget;
    auto* historyLayout = new QVBoxLayout(historyPage);
    historyLayout->setContentsMargins(0, 0, 0, 0);
    historyEmpty_ = label(historyPage, QStringLiteral("No submissions yet."), "contestHint");
    historyEmpty_->setWordWrap(true);
    historyLayout->addWidget(historyEmpty_);
    auto* verdictKey = label(historyPage, QStringLiteral("Verdict Key\n") + contestVerdictKey(), "contestVerdictKey");
    verdictKey->setAccessibleName(QStringLiteral("Verdict Key"));
    verdictKey->setWordWrap(true);
    historyLayout->addWidget(verdictKey);
    history_ = table(historyPage, {"ID", "Team", "Problem", "Language", "State", "Verdict", "Cleanup"},
                     QStringLiteral("Submission history"));
    history_->setItemDelegateForColumn(5, new PillDelegate(dark_, history_));
    history_->setColumnWidth(2, 175);
    history_->setColumnWidth(5, 109);
    historyLayout->addWidget(history_, 1);
    cancelBtn_ = new QPushButton(QStringLiteral("Cancel Submission"), historyPage);
    cancelBtn_->setObjectName("cancel");
    historyLayout->addWidget(cancelBtn_, 0, Qt::AlignRight);
    pages->addWidget(historyPage);
    connect(history_, &QTableWidget::itemSelectionChanged, this, &ContestPanel::updateCancelEnabled);
    connect(cancelBtn_, &QPushButton::clicked, this, [this] {
        const int row = history_->currentRow();
        if (cancelBtn_->isEnabled()) controller_.cancelSubmission(controller_.submissions().at(row).id);
    });

    pages->addWidget(buildProblems());
    charts_ = new ContestCharts(controller_);
    pages->addWidget(charts_);
    connect(views, &QButtonGroup::idClicked, pages, &QStackedWidget::setCurrentIndex);
    connect(this, &ContestPanel::solutionSent, views->button(2), &QAbstractButton::click);
    return frame;
}

QWidget* ContestPanel::buildProblems() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    problemsEmpty_ = label(page, QString{}, "contestHint");
    problemsEmpty_->setWordWrap(true);
    layout->addWidget(problemsEmpty_);
    problemList_ = new QListWidget(page);
    problemList_->setAccessibleName(QStringLiteral("Problems and test counts"));
    layout->addWidget(problemList_, 2);
    statement_ = new QPlainTextEdit(page);
    statement_->setObjectName("contestStatement");
    statement_->setReadOnly(true);
    statement_->setAccessibleName(QStringLiteral("Problem statement"));
    layout->addWidget(statement_, 3);
    auto* add = new QPushButton(QStringLiteral("New Problem"), page);
    add->setEnabled(!controller_.problemsDir().isEmpty());
    layout->addWidget(add, 0, Qt::AlignRight);
    connect(add, &QPushButton::clicked, this, &ContestPanel::editProblem);
    connect(problemList_, &QListWidget::currentRowChanged, this, [this](int row) {
        const auto& list = controller_.problems();
        showProblemText(*statement_, row >= 0 && row < list.size() ? list.at(row).statement : QString{});
    });
    return page;
}

void ContestPanel::setDark(bool dark) {
    dark_ = dark;
    charts_->setDark(dark);
    source_->setDark(dark);
    highlighter_->setDark(dark);
    QPalette palette = team_->lineEdit()->palette();
    palette.setColor(QPalette::PlaceholderText, theme::color(dark, "text_muted"));
    team_->lineEdit()->setPalette(palette);
    scoreboard_->viewport()->update();
    history_->viewport()->update();
}

void ContestPanel::updateClock() {
    const bool haveTime = controller_.hasTime();
    const bool ended = controller_.ended();
    timer_->setText(haveTime ? formatTime(max<qint64>(0, controller_.durationMs() - controller_.elapsedMs()))
                            : QStringLiteral("--:--"));
    state_->setText(!haveTime ? QStringLiteral("Waiting")
                             : ended ? QStringLiteral("Ended") : QStringLiteral("Running"));
    setTone(state_, "tone", !haveTime ? QStringLiteral("ready")
                                    : ended ? QStringLiteral("limit") : QStringLiteral("finished"));
    progress_->setValue(haveTime ? int(1000 * min(controller_.elapsedMs(), controller_.durationMs()) /
                                    controller_.durationMs()) : 0);
    lengthBtn_->setEnabled(controller_.isReady());
    updateSubmit();
    updateCancelEnabled();
}

void ContestPanel::updateSubmit() {
    const QString name = teamName(team_);
    const bool invalid = !name.isEmpty() && !ContestController::validTeam(name);
    setTone(team_->lineEdit(), "invalid", invalid);
    setTone(hint_, "invalid", invalid);
    QString reason;
    if (invalid) reason = QStringLiteral("Use up to 64 letters, digits, dots, underscores or hyphens.");
    else if (!controller_.isReady()) reason = QStringLiteral("Judging services are unavailable.");
    else if (controller_.ended()) reason = QStringLiteral("The contest has ended. Extend the time to submit.");
    else if (!controller_.hasTime()) reason = QStringLiteral("Wait for the contest to start.");
    else if (problem_->currentIndex() < 0) reason = QStringLiteral("Select a problem.");
    else if (name.isEmpty()) reason = QStringLiteral("Enter a team name.");
    else if (source_->toPlainText().trimmed().isEmpty()) reason = QStringLiteral("Enter source code or open a file.");
    hint_->setText(reason);
    submitBtn_->setEnabled(reason.isEmpty());
}

void ContestPanel::onSubmit() {
    const QString name = teamName(team_);
    if (!controller_.submitCode(name, problem_->currentData().toString(), language_, source_->toPlainText())) {
        hint_->setText(QStringLiteral("Cannot submit this solution. Check the input and session."));
        return;
    }
    QSettings settings;
    QStringList teams = settings.value("contest/teams").toStringList();
    if (!teams.contains(name)) {
        teams.append(name);
        settings.setValue("contest/teams", teams);
    }
    if (team_->findText(name) < 0) team_->addItem(name);
    hint_->setText(QStringLiteral("Solution sent."));
    emit solutionSent();
}

void ContestPanel::onBrowseFile() {
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open solution file"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        hint_->setText(QStringLiteral("Cannot open the source file."));
        return;
    }
    const auto bytes = file.read(sourceLimit + 1);
    if (file.error() != QFile::NoError || bytes.size() > sourceLimit) {
        hint_->setText(QStringLiteral("Cannot read the source file. Use a file up to 1 MiB."));
        return;
    }
    source_->setPlainText(QString::fromUtf8(bytes));
}

void ContestPanel::refreshProblems() {
    const QString key = problem_->currentData().toString();
    const int oldRow = problemList_->currentRow();
    problem_->clear();
    problemList_->clear();
    const auto& problems = controller_.problems();
    for (const auto& problem : problems) {
        problem_->addItem(problemLabel(problem.key), problem.key);
        if (!problemColumns_.contains(problem.key)) problemColumns_.append(problem.key);
        const QString title = problem.statement.section('\n', 0, 0).trimmed();
        const QString tests = (problem.tests == 1 ? tr("%1 test") : tr("%1 tests")).arg(problem.tests);
        const QString samples = (problem.samples == 1 ? tr("%1 sample") : tr("%1 samples")).arg(problem.samples);
        problemList_->addItem(QStringLiteral("%1 (%2, %3)")
                                  .arg(title.isEmpty() ? problemLabel(problem.key) : title, tests, samples));
    }
    if (const int index = problem_->findData(key); index >= 0) problem_->setCurrentIndex(index);
    if (!problems.isEmpty()) problemList_->setCurrentRow(int(clamp<qsizetype>(oldRow, 0, problems.size() - 1)));
    problemsEmpty_->setText(QStringLiteral("No problems in %1. Use New problem.").arg(controller_.problemsDir()));
    problemsEmpty_->setVisible(problems.isEmpty());
    refreshStandings();
    updateSubmit();
}

void ContestPanel::refreshStandings() {
    const auto& rows = controller_.standings();
    for (const auto& row : rows) {
        for (const auto& entry : row.problemsSummary.split(',')) {
            const auto fields = entry.split(':');
            if (fields.size() == 4 && !problemColumns_.contains(fields[0]))
                problemColumns_.append(fields[0]);
        }
        if (team_->findText(row.team) < 0) {
            const QString edited = team_->currentText();
            const int index = team_->currentIndex();
            team_->addItem(row.team);
            team_->setCurrentIndex(index);
            team_->setEditText(edited);
        }
    }
    QStringList headings = {"Rank", "Team", "Solved", "Penalty"};
    for (const auto& key : problemColumns_) headings.append(problemLabel(key));
    scoreboard_->clearContents();
    scoreboard_->setColumnCount(headings.size());
    scoreboard_->setHorizontalHeaderLabels(headings);
    for (int col = 4; col < headings.size(); ++col)
        scoreboard_->horizontalHeader()->setSectionResizeMode(col, QHeaderView::ResizeToContents);
    scoreboard_->setRowCount(rows.size());
    standingsEmpty_->setVisible(rows.isEmpty());
    for (int i = 0; i < rows.size(); ++i) {
        const auto& row = rows.at(i);
        cell(scoreboard_, i, 0, QString::number(row.rank));
        cell(scoreboard_, i, 1, row.team);
        cell(scoreboard_, i, 2, QString::number(row.solved));
        cell(scoreboard_, i, 3, QString::number(row.penaltyMin));
        for (const auto& entry : row.problemsSummary.split(',')) {
            const auto fields = entry.split(':');
            if (fields.size() != 4) continue;
            const int column = 4 + problemColumns_.indexOf(fields[0]);
            if (fields[1] == QLatin1String("AC")) {
                const QString unit = fields[3] == QLatin1String("1") ? QStringLiteral(" minute") : QStringLiteral(" minutes");
                cell(scoreboard_, i, column, fields[3] + unit, QStringLiteral("finished"));
            } else if (fields[1] == QLatin1String("WA") && fields[2].toInt() > 0) {
                const QString unit = fields[2] == QLatin1String("1") ? QStringLiteral(" try") : QStringLiteral(" tries");
                cell(scoreboard_, i, column, fields[2] + unit, QStringLiteral("runtime_error"));
            }
        }
    }
    updateSubmit();
}

void ContestPanel::refreshHistory(int row) {
    const int count = int(controller_.submissions().size());
    if (row < 0) {
        history_->setRowCount(count);
        for (int index = 0; index < count; ++index) updateHistoryRow(index);
    } else {
        if (history_->rowCount() < count) history_->insertRow(row);
        updateHistoryRow(row);
    }
    historyEmpty_->setVisible(count == 0);
    updateCancelEnabled();
}

void ContestPanel::updateHistoryRow(int row) {
    const auto& submission = controller_.submissions().at(row);
    if (!history_->item(row, 0)) {
        auto* id = new QTableWidgetItem(submission.id.right(8));
        id->setData(Qt::UserRole, submission.id);
        id->setToolTip(submission.id);
        history_->setItem(row, 0, id);
    }
    cell(history_, row, 1, submission.team);
    cell(history_, row, 2, problemLabel(submission.problem));
    const QString language = submission.lang == QLatin1String("cpp") ? QStringLiteral("C++")
        : submission.lang == QLatin1String("c") ? QStringLiteral("C")
        : submission.lang == QLatin1String("python") ? QStringLiteral("Python") : submission.lang;
    cell(history_, row, 3, language);
    cell(history_, row, 4, submission.state);
    const bool hasVerdict = !submission.verdict.isEmpty() && submission.verdict != QLatin1String("-");
    const QString verdict = hasVerdict && !submission.ratio.isEmpty()
        ? QStringLiteral("%1 (%2)").arg(submission.verdict, submission.ratio) : submission.verdict;
    const QString tone = !hasVerdict ? QString{} : submission.verdict == QLatin1String("AC")
        ? QStringLiteral("finished") : QStringLiteral("runtime_error");
    cell(history_, row, 5, verdict, tone);
    cell(history_, row, 6, submission.cleanup);
}

void ContestPanel::updateCancelEnabled() {
    const int row = history_->currentRow();
    const auto& subs = controller_.submissions();
    cancelBtn_->setEnabled(controller_.isReady() && row >= 0 && row < subs.size() &&
                          (subs[row].state == QLatin1String("Queued") ||
                           subs[row].state == QLatin1String("Running")));
}

void ContestPanel::editDuration() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Contest Length"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    auto* minutes = new QDoubleSpinBox(&dialog);
    minutes->setObjectName("durationMinutes");
    minutes->setDecimals(3);
    minutes->setRange(0.001, 71582.788);
    minutes->setValue(double(controller_.durationMs()) / minuteMs);
    form->addRow(QStringLiteral("&Minutes"), minutes);
    layout->addLayout(form);
    auto* shortcuts = new QHBoxLayout;
    for (const int extra : {5, 15, 30}) {
        auto* button = new QPushButton(QStringLiteral("+%1 minutes").arg(extra), &dialog);
        shortcuts->addWidget(button);
        connect(button, &QPushButton::clicked, minutes, [minutes, extra] {
            minutes->setValue(minutes->value() + extra);
        });
    }
    layout->addLayout(shortcuts);
    auto* warning = label(&dialog, QString{}, "contestHint");
    layout->addWidget(warning);
    const auto proposed = [minutes] { return qRound64(minutes->value() * minuteMs); };
    const auto refreshWarning = [&] {
        warning->setText(proposed() <= controller_.elapsedMs() ? QStringLiteral("Contest ends now") : QString{});
    };
    connect(minutes, &QDoubleSpinBox::valueChanged, &dialog, refreshWarning);
    connect(&controller_, &ContestController::timerChanged, &dialog, refreshWarning);
    refreshWarning();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel, &dialog);
    auto* apply = buttons->button(QDialogButtonBox::Apply);
    apply->setObjectName("durationApply");
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(apply, &QPushButton::clicked, &dialog, [&] {
        if (controller_.setDurationMs(proposed())) dialog.accept();
        else warning->setText(QStringLiteral("Cannot update the contest length."));
    });
    minutes->selectAll();
    dialog.exec();
}

void ContestPanel::editProblem() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("New Problem"));
    dialog.resize(680, 530);
    auto* layout = new QVBoxLayout(&dialog);
    auto* tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs, 1);
    auto* statementPage = new QWidget;
    auto* form = new QFormLayout(statementPage);
    auto* key = new QLineEdit(statementPage);
    key->setObjectName("newProblemKey");
    key->setMaxLength(64);
    auto* title = new QLineEdit(statementPage);
    title->setObjectName("newProblemTitle");
    auto* prompt = new QPlainTextEdit(statementPage);
    prompt->setObjectName("newProblemStatement");
    auto* constraints = new QPlainTextEdit(statementPage);
    constraints->setObjectName("newProblemConstraints");
    constraints->setMaximumHeight(100);
    auto* bold = new QPushButton(QStringLiteral("Bold"), statementPage);
    bold->setObjectName("newProblemBold");
    bold->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    bold->setToolTip(QStringLiteral("Select statement text, then choose Bold."));
    bold->setEnabled(false);
    connect(prompt, &QPlainTextEdit::copyAvailable, bold, &QPushButton::setEnabled);
    connect(bold, &QPushButton::clicked, prompt, [prompt] {
        QTextCursor cursor = prompt->textCursor();
        auto lines = cursor.selectedText().split(QChar::ParagraphSeparator);
        for (auto& line : lines) {
            if (!line.trimmed().isEmpty()) line = QStringLiteral("**%1**").arg(line);
        }
        cursor.insertText(lines.join(u'\n'));
        prompt->setFocus();
    });
    form->addRow(QStringLiteral("&Key"), key);
    form->addRow(QStringLiteral("&Title"), title);
    form->addRow(QString{}, bold);
    form->addRow(QStringLiteral("S&tatement"), prompt);
    form->addRow(QStringLiteral("&Constraints"), constraints);
    tabs->addTab(statementPage, QStringLiteral("Statement"));

    auto* testsPage = new QWidget;
    auto* testsLayout = new QVBoxLayout(testsPage);
    auto* split = new QSplitter(Qt::Horizontal, testsPage);
    auto* tests = new QListWidget(split);
    tests->setAccessibleName(QStringLiteral("Test list"));
    tests->setMaximumWidth(130);
    auto* pages = new QStackedWidget(split);
    split->setSizes({125, 485});
    testsLayout->addWidget(split, 1);

    auto* controls = new QHBoxLayout;
    auto* add = new QPushButton(QStringLiteral("Add Test"), testsPage);
    auto* remove = new QPushButton(QStringLiteral("Remove Test"), testsPage);
    auto* samples = new QSpinBox(testsPage);
    samples->setAccessibleName(QStringLiteral("Sample tests"));
    controls->addWidget(add);
    controls->addWidget(remove);
    controls->addStretch(1);
    controls->addWidget(label(testsPage, QStringLiteral("Sample Tests")));
    controls->addWidget(samples);
    testsLayout->addLayout(controls);
    tabs->addTab(testsPage, QStringLiteral("Tests"));

    auto* guide = new QPlainTextEdit;
    guide->setPlaceholderText(QStringLiteral("Optional solution guide"));
    guide->setAccessibleName(QStringLiteral("Solution Guide"));
    tabs->addTab(guide, QStringLiteral("Solution"));

    using Editors = pair<QPlainTextEdit*, QPlainTextEdit*>;
    QList<Editors> editors;
    const auto updateTests = [&] {
        samples->setRange(0, tests->count());
        remove->setEnabled(tests->count() > 1);
        for (int i = 0; i < tests->count(); ++i)
            tests->item(i)->setText(QStringLiteral("Test %1").arg(i + 1));
    };
    const auto addTest = [&] {
        auto* page = new QWidget(pages);
        auto* fields = new QFormLayout(page);
        fields->setRowWrapPolicy(QFormLayout::WrapAllRows);
        auto* input = new QPlainTextEdit(page);
        auto* output = new QPlainTextEdit(page);
        fields->addRow(QStringLiteral("&Input"), input);
        fields->addRow(QStringLiteral("&Expected Output"), output);
        editors.append(Editors{input, output});
        pages->addWidget(page);
        tests->addItem(QString{});
        tests->setCurrentRow(tests->count() - 1);
        updateTests();
    };
    connect(tests, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);
    connect(add, &QPushButton::clicked, &dialog, addTest);
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        const int row = tests->currentRow();
        if (row < 0 || tests->count() <= 1) return;
        delete pages->widget(row);
        editors.removeAt(row);
        delete tests->takeItem(row);
        updateTests();
    });
    addTest();
    samples->setValue(1);

    auto* error = label(&dialog, QString{}, "contestHint");
    error->setProperty("invalid", true);
    error->setWordWrap(true);
    layout->addWidget(error);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setIcon(QIcon{});
    buttons->button(QDialogButtonBox::Cancel)->setIcon(QIcon{});
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        problem_store::Draft draft{key->text().trimmed(), title->text(), prompt->toPlainText(), {}, samples->value(),
                                   constraints->toPlainText(), guide->toPlainText()};
        for (const auto& pair : editors)
            draft.tests.append({pair.first->toPlainText().toUtf8(), pair.second->toPlainText().toUtf8()});
        const QString failure = controller_.createProblem(draft);
        if (failure.isEmpty()) {
            problemList_->setCurrentRow(problemList_->count() - 1);
            dialog.accept();
        } else {
            error->setText(failure);
        }
    });
    key->setFocus();
    dialog.exec();
}
