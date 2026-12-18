#include "gui/shell/contest_panel.hpp"

#include "gui/shell/contest_controller.hpp"

#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace std;

namespace {

QString formatMmSs(qulonglong ms) {
    const qulonglong secs = ms / 1000ULL;
    const qulonglong mins = secs / 60ULL;
    const qulonglong rem = secs % 60ULL;
    return QStringLiteral("%1:%2")
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(rem, 2, 10, QLatin1Char('0'));
}

}  // namespace

ContestPanel::ContestPanel(ContestController& controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    buildUi();
    connect(&controller_, &ContestController::readyChanged, this, [this](bool ready) {
        submitBtn_->setEnabled(ready);
        status_->setProperty("tone", ready ? QStringLiteral("finished") : QStringLiteral("ready"));
        status_->style()->unpolish(status_);
        status_->style()->polish(status_);
    });
    connect(&controller_, &ContestController::standingsChanged, this,
            &ContestPanel::refreshStandings);
    connect(&controller_, &ContestController::submissionsChanged, this,
            &ContestPanel::refreshHistory);
    connect(&controller_, &ContestController::timerChanged, this,
            [this](qulonglong elapsed, qulonglong duration) {
                timer_->setText(QStringLiteral("%1 / %2")
                                    .arg(formatMmSs(elapsed), formatMmSs(duration)));
            });
    connect(&controller_, &ContestController::statusMessage, this,
            [this](const QString& msg) {
                status_->setText(msg);
                const QString tone = msg.contains(QLatin1String("down"))
                                         ? QStringLiteral("runtime_error")
                                         : (controller_.isReady() ? QStringLiteral("finished")
                                                                  : QStringLiteral("outline"));
                status_->setProperty("tone", tone);
                status_->style()->unpolish(status_);
                status_->style()->polish(status_);
            });
}

void ContestPanel::setProblems(const QStringList& keys) {
    problem_->clear();
    problem_->addItems(keys);
}

void ContestPanel::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(8);

    // Header bar: contest timer, status pill, submission inputs (44 px toolbar, 28 px controls).
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("toolbar"));
    bar->setMinimumHeight(44);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(12, 8, 12, 8);
    barLayout->setSpacing(8);

    timer_ = new QLabel(QStringLiteral("00:00 / 60:00"), bar);
    timer_->setObjectName(QStringLiteral("metricValue"));
    timer_->setAccessibleName(QStringLiteral("Contest timer"));
    status_ = new QLabel(QStringLiteral("Starting…"), bar);
    status_->setObjectName(QStringLiteral("statusPill"));
    status_->setProperty("tone", QStringLiteral("ready"));
    status_->setAccessibleName(QStringLiteral("Contest status"));

    team_ = new QLineEdit(QStringLiteral("team-1"), bar);
    team_->setAccessibleName(QStringLiteral("Team"));
    team_->setPlaceholderText(QStringLiteral("Team"));
    team_->setMaximumWidth(140);
    team_->setMinimumHeight(28);

    problem_ = new QComboBox(bar);
    problem_->setAccessibleName(QStringLiteral("Problem"));
    problem_->setEditable(true);
    problem_->addItem(QStringLiteral("sum-01"));
    problem_->setMinimumHeight(28);

    lang_ = new QComboBox(bar);
    lang_->setAccessibleName(QStringLiteral("Language"));
    lang_->addItem(QStringLiteral("C++"), QStringLiteral("cpp"));
    lang_->addItem(QStringLiteral("C"), QStringLiteral("c"));
    lang_->addItem(QStringLiteral("Python"), QStringLiteral("python"));
    lang_->setMinimumHeight(28);

    browseBtn_ = new QPushButton(QStringLiteral("Submit file…"), bar);
    browseBtn_->setAccessibleName(QStringLiteral("Submit file"));
    browseBtn_->setMinimumHeight(28);
    submitBtn_ = new QPushButton(QStringLiteral("Submit code"), bar);
    submitBtn_->setObjectName(QStringLiteral("run"));
    submitBtn_->setAccessibleName(QStringLiteral("Submit code"));
    submitBtn_->setMinimumHeight(28);
    submitBtn_->setEnabled(controller_.isReady());

    cancelBtn_ = new QPushButton(QStringLiteral("Cancel selected"), bar);
    cancelBtn_->setObjectName(QStringLiteral("cancel"));
    cancelBtn_->setAccessibleName(QStringLiteral("Cancel selected"));
    cancelBtn_->setMinimumHeight(28);
    cancelBtn_->setEnabled(false);

    auto* teamLbl = new QLabel(QStringLiteral("Team"), bar);
    teamLbl->setObjectName(QStringLiteral("caption"));
    auto* probLbl = new QLabel(QStringLiteral("Problem"), bar);
    probLbl->setObjectName(QStringLiteral("caption"));

    barLayout->addWidget(timer_);
    barLayout->addWidget(status_);
    barLayout->addStretch(1);
    barLayout->addWidget(teamLbl);
    barLayout->addWidget(team_);
    barLayout->addWidget(probLbl);
    barLayout->addWidget(problem_);
    barLayout->addWidget(lang_);
    barLayout->addWidget(browseBtn_);
    barLayout->addWidget(submitBtn_);
    barLayout->addWidget(cancelBtn_);
    root->addWidget(bar);

    auto* split = new QSplitter(Qt::Horizontal, this);

    // Left: Scoreboard + compact source box below it.
    auto* leftBox = new QWidget(split);
    auto* leftLayout = new QVBoxLayout(leftBox);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    auto* scoreHeading = new QLabel(QStringLiteral("Scoreboard"), leftBox);
    scoreHeading->setObjectName(QStringLiteral("heading"));
    scoreboard_ = new QTableWidget(0, 5, leftBox);
    scoreboard_->setAlternatingRowColors(true);
    scoreboard_->verticalHeader()->setVisible(false);
    scoreboard_->setAccessibleName(QStringLiteral("Scoreboard"));
    scoreboard_->setHorizontalHeaderLabels(
        {QStringLiteral("Rank"), QStringLiteral("Team"), QStringLiteral("Solved"),
         QStringLiteral("Penalty"), QStringLiteral("Problems")});
    scoreboard_->horizontalHeader()->setStretchLastSection(true);
    scoreboard_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    scoreboard_->setSelectionBehavior(QAbstractItemView::SelectRows);

    auto* srcHeading = new QLabel(QStringLiteral("Quick submission source"), leftBox);
    srcHeading->setObjectName(QStringLiteral("heading"));
    source_ = new QPlainTextEdit(leftBox);
    source_->setAccessibleName(QStringLiteral("Submission source"));
    source_->setPlaceholderText(QStringLiteral("Paste solution source here or click Submit file…"));
    source_->setMaximumHeight(160);

    leftLayout->addWidget(scoreHeading);
    leftLayout->addWidget(scoreboard_, 1);
    leftLayout->addWidget(srcHeading);
    leftLayout->addWidget(source_);

    // Right: Submission history.
    auto* rightBox = new QWidget(split);
    auto* rightLayout = new QVBoxLayout(rightBox);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(6);

    auto* histHeading = new QLabel(QStringLiteral("Submission history"), rightBox);
    histHeading->setObjectName(QStringLiteral("heading"));
    history_ = new QTableWidget(0, 7, rightBox);
    history_->setAlternatingRowColors(true);
    history_->verticalHeader()->setVisible(false);
    history_->setAccessibleName(QStringLiteral("Submission history"));
    history_->setHorizontalHeaderLabels(
        {QStringLiteral("ID"), QStringLiteral("Team"), QStringLiteral("Problem"),
         QStringLiteral("Lang"), QStringLiteral("State"), QStringLiteral("Verdict"),
         QStringLiteral("Cleanup")});
    history_->horizontalHeader()->setStretchLastSection(true);
    history_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    history_->setSelectionBehavior(QAbstractItemView::SelectRows);
    history_->setSelectionMode(QAbstractItemView::SingleSelection);

    rightLayout->addWidget(histHeading);
    rightLayout->addWidget(history_, 1);

    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    root->addWidget(split, 1);

    connect(submitBtn_, &QPushButton::clicked, this, &ContestPanel::onSubmit);
    connect(browseBtn_, &QPushButton::clicked, this, &ContestPanel::onBrowseFile);
    connect(cancelBtn_, &QPushButton::clicked, this, &ContestPanel::onCancelSelected);
    connect(history_, &QTableWidget::itemSelectionChanged, this,
            &ContestPanel::updateCancelEnabled);
}

void ContestPanel::onSubmit() {
    const QString text = source_->toPlainText();
    if (text.trimmed().isEmpty()) {
        status_->setText(QStringLiteral("Enter source code or select a file"));
        return;
    }
    controller_.submitCode(team_->text().trimmed(), problem_->currentText().trimmed(),
                           lang_->currentData().toString(), text);
}

void ContestPanel::onBrowseFile() {
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select solution file"));
    if (path.isEmpty()) return;
    controller_.submitFile(team_->text().trimmed(), problem_->currentText().trimmed(),
                           lang_->currentData().toString(), path);
}

void ContestPanel::onCancelSelected() {
    const int row = history_->currentRow();
    const auto& subs = controller_.submissions();
    if (row < 0 || row >= subs.size()) return;
    controller_.cancelSubmission(subs[row].id);
}

void ContestPanel::refreshStandings() {
    const auto& rows = controller_.standings();
    scoreboard_->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        scoreboard_->setItem(i, 0, new QTableWidgetItem(QString::number(r.rank)));
        scoreboard_->setItem(i, 1, new QTableWidgetItem(r.team));
        scoreboard_->setItem(i, 2, new QTableWidgetItem(QString::number(r.solved)));
        scoreboard_->setItem(i, 3, new QTableWidgetItem(QString::number(r.penaltyMin)));
        scoreboard_->setItem(i, 4, new QTableWidgetItem(r.problemsSummary));
    }
}

void ContestPanel::refreshHistory() {
    const auto& subs = controller_.submissions();
    history_->setRowCount(subs.size());
    for (int i = 0; i < subs.size(); ++i) {
        const auto& s = subs[i];
        history_->setItem(i, 0, new QTableWidgetItem(s.id.left(8)));
        history_->setItem(i, 1, new QTableWidgetItem(s.team));
        history_->setItem(i, 2, new QTableWidgetItem(s.problem));
        history_->setItem(i, 3, new QTableWidgetItem(s.lang));
        history_->setItem(i, 4, new QTableWidgetItem(s.state));
        const QString vtext = s.ratio.isEmpty() || s.verdict == QLatin1String("-")
                                  ? s.verdict
                                  : QStringLiteral("%1 (%2)").arg(s.verdict, s.ratio);
        history_->setItem(i, 5, new QTableWidgetItem(vtext));
        history_->setItem(i, 6, new QTableWidgetItem(s.cleanup));
    }
    updateCancelEnabled();
}

void ContestPanel::updateCancelEnabled() {
    const int row = history_->currentRow();
    const auto& subs = controller_.submissions();
    if (row < 0 || row >= subs.size()) {
        cancelBtn_->setEnabled(false);
        return;
    }
    const QString& st = subs[row].state;
    cancelBtn_->setEnabled(st == QLatin1String("Queued") || st == QLatin1String("Running"));
}
