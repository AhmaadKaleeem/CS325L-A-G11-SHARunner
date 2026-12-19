#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/theme.hpp"
#include "gui/shell/contest_controller.hpp"
#include "gui/shell/contest_charts.hpp"
#include "gui/shell/contest_panel.hpp"
#include "gui/shell/main_window.hpp"
#include "gui/shell/problem_store.hpp"
#include "gui/shell/supervised_runner_link.hpp"
#include "gui/shell/supervisor_link.hpp"
#include "panel.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <csignal>
#include <unistd.h>

using namespace std;

namespace {

class FakeSupervisorLink : public SupervisorLink {
public:
    explicit FakeSupervisorLink(QString root, QObject* parent = nullptr)
        : SupervisorLink(parent), root_(std::move(root)) {}

    bool startSession(const QString&, const QString&) override { return true; }
    void sendTo(ServiceRole role, const QString& frame) override {
        sent.append({role, frame});
    }
    void shutdown() override {
        shuttingDown_ = true;
        emit shutdownFinished(true);
    }
    bool isShuttingDown() const override { return shuttingDown_; }
    bool cleanupIncomplete() const override { return false; }
    QString sessionToken() const override { return QString(32, QLatin1Char('a')); }
    QString sessionRoot() const override { return root_; }

    struct Sent {
        ServiceRole role;
        QString frame;
    };
    QList<Sent> sent;
    QString root_;
    bool shuttingDown_ = false;
};

}  // namespace

class ShellTest : public QObject {
    Q_OBJECT
private slots:
    void scoreboardAndHistoryUpdate();
    void problemStore();
    void durationPopup();
    void submitStartsEmpty();
    void updatesOnlyTheChangedSubmission();
    void chartsUseContestResults();
    void contestPalette();
    void cancelRelaysToCheckerAndRunner();
    void checkerFeedLineBeforeRelease();
    void checkerCrashMarksInterrupted();
    void windowCloseTriggersShutdown();
    void refusesExistingSessionRoot();
    void livePeerFailure_data();
    void livePeerFailure();
};

void ShellTest::refusesExistingSessionRoot() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString marker = tmp.filePath(QStringLiteral("keep"));
    QFile file(marker);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("existing session") > 0);
    file.close();
    {
        ProcessSupervisor supervisor({});
        QVERIFY(!supervisor.startSession(tmp.path(), QStringLiteral(TEST_PROBLEMS_DIR)));
    }
    QVERIFY(QFile::exists(marker));
}

void ShellTest::livePeerFailure_data() {
    QTest::addColumn<QString>("binary");
    QTest::addColumn<QString>("state");
    QTest::addColumn<QString>("verdict");
    QTest::newRow("runner") << QStringLiteral("sharunner-runner") << QStringLiteral("Judged")
                             << QStringLiteral("IE (0/3)");
    QTest::newRow("checker") << QStringLiteral("sharunner-checker") << QStringLiteral("Interrupted")
                              << QStringLiteral("-");
}

void ShellTest::livePeerFailure() {
    QFETCH(QString, binary);
    QFETCH(QString, state);
    QFETCH(QString, verdict);
    const QString root = QStringLiteral("/tmp/sharunner");
    QVERIFY2(!QFileInfo::exists(root), "Stop the existing judge session first");
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QFile source(tmp.filePath(QStringLiteral("active.c")));
    QVERIFY(source.open(QIODevice::WriteOnly));
    QVERIFY(source.write("#include <unistd.h>\nint main(void){write(1,\"active\",6);sleep(20);}") > 0);
    source.close();

    const auto sibling = [](const QString& name) { return QCoreApplication::applicationDirPath() + '/' + name; };
    ProcessSupervisor supervisor({sibling(QStringLiteral("sharunner-runner")),
                                  sibling(QStringLiteral("sharunner-checker")),
                                  sibling(QStringLiteral("sha-compare")),
                                  sibling(QStringLiteral("sharunner-contest")),
                                  sibling(QStringLiteral("sha-score"))});
    ContestController controller(supervisor);
    ContestPanel panel(controller);
    QSignalSpy ready(&supervisor, &SupervisorLink::allReady);
    QSignalSpy stopped(&supervisor, &SupervisorLink::shutdownFinished);
    const QByteArray priorDataDir = qgetenv("XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", tmp.filePath(QStringLiteral("data")).toUtf8());
    const bool started = supervisor.startSession(root, QStringLiteral(TEST_PROBLEMS_DIR));
    if (priorDataDir.isNull()) qunsetenv("XDG_DATA_HOME");
    else qputenv("XDG_DATA_HOME", priorDataDir);
    QVERIFY(started);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 10000);
    QVERIFY(controller.submitFile(QStringLiteral("tester"), QStringLiteral("sum-01"),
                                 QStringLiteral("c"), source.fileName()));
    const auto history = panel.historyTable();
    QTRY_COMPARE_WITH_TIMEOUT(history->rowCount(), 1, 5000);
    const auto executing = [&] {
        const QDir run(root + QStringLiteral("/run"));
        for (const QString& id : run.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile output(run.filePath(id + QStringLiteral("/output-1")));
            if (output.open(QIODevice::ReadOnly) && output.readAll() == "active") return true;
        }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(executing(), 5000);

    QProcess* target = nullptr;
    for (QProcess* service : supervisor.findChildren<QProcess*>()) {
        if (QFileInfo(service->program()).fileName() == binary) target = service;
    }
    QVERIFY(target && target->state() == QProcess::Running);
    target->kill();
    QTRY_COMPARE_WITH_TIMEOUT(history->item(0, 4)->text(), state, 8000);
    QCOMPARE(history->item(0, 5)->text(), verdict);
    QVERIFY(!panel.submitButton()->isEnabled());
    QVERIFY(!controller.submitFile(QStringLiteral("tester"), QStringLiteral("sum-01"),
                                  QStringLiteral("c"), source.fileName()));
    supervisor.shutdown();
    QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 8000);
    QVERIFY(!QFileInfo::exists(root));
}

void ShellTest::scoreboardAndHistoryUpdate() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController ctrl(sup);
    ContestPanel panel(ctrl);

    QVERIFY(!panel.submitButton()->isEnabled());
    emit sup.allReady();
    QVERIFY(!panel.submitButton()->isEnabled());

    QVERIFY(ctrl.submitCode(QStringLiteral("alice"), QStringLiteral("sum-01"),
                            QStringLiteral("cpp"), QStringLiteral("int main(){return 0;}\n")));
    QCOMPARE(sup.sent.size(), 1);
    QCOMPARE(sup.sent[0].role, ServiceRole::Contest);
    QVERIFY(sup.sent[0].frame.startsWith(QLatin1String("SUBMIT|alice|sum-01|cpp|")));

    const QString id(32, QLatin1Char('1'));
    emit sup.serviceLine(ServiceRole::Contest,
                         QStringLiteral("SUB_STATUS|%1|alice|sum-01|cpp|Judged|AC|3/3").arg(id).toUtf8());
    emit sup.serviceLine(ServiceRole::Contest,
                         QByteArrayLiteral("SCORE_ROW|1|alice|1|12|720000|sum-01:AC:0:12"));
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("SCORE_END|1"));

    QCOMPARE(panel.historyTable()->rowCount(), 1);
    QCOMPARE(panel.historyTable()->item(0, 1)->text(), QStringLiteral("alice"));
    QCOMPARE(panel.historyTable()->item(0, 2)->text(), QStringLiteral("Sum 01"));
    QCOMPARE(panel.historyTable()->item(0, 3)->text(), QStringLiteral("C++"));
    QCOMPARE(panel.historyTable()->item(0, 4)->text(), QStringLiteral("Judged"));
    QCOMPARE(panel.historyTable()->item(0, 5)->text(), QStringLiteral("AC (3/3)"));

    QCOMPARE(panel.scoreboardTable()->rowCount(), 1);
    QCOMPARE(panel.scoreboardTable()->item(0, 0)->text(), QStringLiteral("1"));
    QCOMPARE(panel.scoreboardTable()->item(0, 1)->text(), QStringLiteral("alice"));
    QCOMPARE(panel.scoreboardTable()->item(0, 2)->text(), QStringLiteral("1"));
    QCOMPARE(panel.scoreboardTable()->item(0, 3)->text(), QStringLiteral("12"));
    QCOMPARE(panel.scoreboardTable()->horizontalHeaderItem(4)->text(), QStringLiteral("Sum 01"));
    QCOMPARE(panel.scoreboardTable()->item(0, 4)->text(), QStringLiteral("12 minutes"));

    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral(
        "SCORE_ROW|1|alice|1|12|720000|fresh-task:WA:2:0,sum-01:AC:0:12"));
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("SCORE_END|1"));
    QCOMPARE(panel.scoreboardTable()->horizontalHeaderItem(4)->text(), QStringLiteral("Sum 01"));
    QCOMPARE(panel.scoreboardTable()->horizontalHeaderItem(5)->text(), QStringLiteral("Fresh Task"));
    QCOMPARE(panel.scoreboardTable()->item(0, 5)->text(), QStringLiteral("2 tries"));
}

void ShellTest::problemStore() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto draft = [](const QString& key) {
        return problem_store::Draft{key, QStringLiteral("Square a number"), QStringLiteral("Print x squared."),
                                    {{"7\n", "49\n"}, {"8\n", "64\n"}}, 1,
                                    QStringLiteral("0 <= x <= 100."), QStringLiteral("Multiply x by itself.")};
    };
    QVERIFY(problem_store::create(tmp.path(), draft("z-last")).isEmpty());
    QVERIFY(problem_store::create(tmp.path(), draft("b-start")).isEmpty());
    QVERIFY(!problem_store::create(tmp.path(), draft("z-last")).isEmpty());
    QVERIFY(!problem_store::create(tmp.path(), draft("../bad")).isEmpty());
    QFile answer(tmp.filePath("z-last/1.out"));
    QVERIFY(answer.open(QIODevice::ReadOnly));
    QCOMPARE(answer.readAll(), QByteArray("49\n"));
    QFile statement(tmp.filePath("z-last/statement.txt"));
    QVERIFY(statement.open(QIODevice::ReadOnly));
    const auto content = statement.readAll();
    QVERIFY(content.contains("**Constraints**\n0 <= x <= 100."));
    QVERIFY(content.contains("**Example 1**\nInput\n7"));
    QVERIFY(!content.contains("64"));
    QFile guide(tmp.filePath("z-last/solution.txt"));
    QVERIFY(guide.open(QIODevice::ReadOnly));
    QCOMPARE(guide.readAll(), QByteArray("Multiply x by itself.\n"));
    FakeSupervisorLink sup(tmp.path());
    ContestController controller(sup, tmp.path());
    QCOMPARE(controller.problems().at(0).key, QStringLiteral("b-start"));
    QCOMPARE(controller.problems().at(1).key, QStringLiteral("z-last"));
    QSignalSpy changed(&controller, &ContestController::problemsChanged);
    QVERIFY(controller.createProblem(draft("a-new")).isEmpty());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(controller.problems().last().key, QStringLiteral("a-new"));
}

void ShellTest::durationPopup() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController controller(sup);
    ContestPanel panel(controller);
    QCOMPARE(panel.timerLabel()->text(), QStringLiteral("--:--"));
    emit sup.allReady();
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("CONTEST_TIME|120000|3600000"));
    QCOMPARE(panel.timerLabel()->text(), QStringLiteral("58:00"));
    QTimer::singleShot(0, &panel, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        dialog->findChild<QDoubleSpinBox*>("durationMinutes")->setValue(1);
        QVERIFY(dialog->findChild<QLabel*>("contestHint")->text().contains("Contest ends now"));
        dialog->findChild<QPushButton*>("durationApply")->click();
    });
    panel.findChild<QPushButton*>("contestLengthButton")->click();
    QCOMPARE(sup.sent.size(), 1);
    QCOMPARE(sup.sent[0].frame, QStringLiteral("DURATION|%1|60000").arg(sup.sessionToken()));
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("CONTEST_TIME|120000|60000"));
    QCOMPARE(panel.timerLabel()->text(), QStringLiteral("00:00"));
    QVERIFY(panel.statusLabel()->text().isEmpty());
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("CONTEST_TIME|120000|1860000"));
    QCOMPARE(panel.timerLabel()->text(), QStringLiteral("29:00"));
    QVERIFY(panel.statusLabel()->text().isEmpty());

    emit sup.serviceDown(ServiceRole::Checker, QStringLiteral("test shutdown"));
    QVERIFY(panel.statusLabel()->text().contains(QStringLiteral("Checker down")));
}

void ShellTest::submitStartsEmpty() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController controller(sup, QStringLiteral(TEST_PROBLEMS_DIR));
    ContestPanel panel(controller);
    auto* team = panel.findChild<QComboBox*>("contestTeam");
    QVERIFY(team);
    QVERIFY(team->currentText().isEmpty());
    emit sup.allReady();
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("CONTEST_TIME|1000|3600000"));
    auto* source = panel.findChild<QPlainTextEdit*>("contestSource");
    QVERIFY(source);
    source->setPlainText(QStringLiteral("int main(void) { return 0; }"));
    QVERIFY(!panel.submitButton()->isEnabled());
    team->setEditText(QStringLiteral("Invalid team"));
    QVERIFY(!panel.submitButton()->isEnabled());
    team->setEditText(QStringLiteral("Team.one_2"));
    QVERIFY(panel.submitButton()->isEnabled());
    auto* problem = panel.findChild<QComboBox*>("contestProblem");
    QVERIFY(problem);
    const int sumIndex = problem->findData(QStringLiteral("sum-01"));
    QVERIFY(sumIndex >= 0);
    problem->setCurrentIndex(sumIndex);
    QCOMPARE(problem->currentText(), QStringLiteral("Sum 01"));
    auto* statement = panel.findChild<QPlainTextEdit*>("contestStatement");
    QVERIFY(statement);
    QVERIFY(statement->toPlainText().contains(QStringLiteral("Constraints")));
    QVERIFY(statement->toPlainText().contains(QStringLiteral("Example 3")));
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("CONTEST_TIME|3600000|3600000"));
    QVERIFY(!panel.submitButton()->isEnabled());
    emit sup.serviceLine(ServiceRole::Contest, QByteArrayLiteral("CONTEST_TIME|3600000|3900000"));
    QVERIFY(panel.submitButton()->isEnabled());
    panel.submitButton()->click();
    QCOMPARE(sup.sent.size(), 1);
    QVERIFY(sup.sent.front().frame.startsWith(QLatin1String("SUBMIT|Team.one_2|sum-01|")));
    QVERIFY(panel.findChild<QPushButton*>("contestSubmissions")->isChecked());
}

void ShellTest::updatesOnlyTheChangedSubmission() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController controller(sup);
    ContestPanel panel(controller);
    auto* history = panel.historyTable();
    const auto update = [&](int number, const QString& state, const QString& verdict) {
        const QString id = QString::number(number, 16).rightJustified(32, QLatin1Char('0'));
        emit sup.serviceLine(ServiceRole::Contest,
            QStringLiteral("SUB_STATUS|%1|team|sum-01|cpp|%2|%3|1/1").arg(id, state, verdict).toUtf8());
    };
    for (int i = 0; i < 250; ++i) update(i, QStringLiteral("Queued"), QStringLiteral("-"));
    QCOMPARE(history->rowCount(), 250);
    history->selectRow(12);
    const QVariant selected = history->item(12, 0)->data(Qt::UserRole);
    const QTableWidgetItem* untouched = history->item(12, 1);
    QSignalSpy changed(history->model(), &QAbstractItemModel::dataChanged);
    update(0, QStringLiteral("Judged"), QStringLiteral("AC"));
    QCOMPARE(history->item(249, 5)->text(), QStringLiteral("AC (1/1)"));
    QVERIFY(changed.count() > 0);
    QVERIFY2(changed.count() <= 7, qPrintable(QString::number(changed.count())));
    QCOMPARE(history->item(12, 1), untouched);
    update(250, QStringLiteral("Queued"), QStringLiteral("-"));
    QCOMPARE(history->currentRow(), 13);
    QCOMPARE(history->item(13, 0)->data(Qt::UserRole), selected);
}

void ShellTest::chartsUseContestResults() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController controller(sup);
    ContestPanel panel(controller);
    panel.resize(900, 600);
    panel.show();
    const auto send = [&](const QByteArray& frame) {
        emit sup.serviceLine(ServiceRole::Contest, frame);
    };
    auto* charts = panel.findChild<QWidget*>("contestCharts");
    QVERIFY(charts);
    panel.findChild<QPushButton*>("contestChartsTab")->click();
    QVERIFY(charts->isVisible());
    QTRY_COMPARE(charts->accessibleDescription(), QStringLiteral("No contest results yet."));

    const QByteArray first(32, 'a'), second(32, 'b'), third(32, 'c'), fourth(32, 'd');
    send("SUB_STATUS|" + first + "|alice|sum-01|c|Judged|AC|1/1");
    send("SUB_STATUS|" + first + "|alice|sum-01|c|Judged|AC|1/1");
    send("SUB_STATUS|" + second + "|alice|sum-01|c|Judged|AC|1/1");
    send("SUB_STATUS|" + third + "|bob|sum-01|c|Judged|WA|0/1");
    send("SUB_STATUS|" + fourth + "|bob|sum-01|c|Cancelled|-|0/0");
    send("SUB_STATUS|" + QByteArray(32, 'e') + "|alice|other|c|Judged|AC|1/1");
    send("SUB_STATUS|" + QByteArray(32, 'f') + "|bob|other|c|Judged|AC|1/1");
    send("SCORE_ROW|1|alice|2|7|420000|sum-01:AC:0:0,other:AC:0:7");
    send("SCORE_ROW|2|bob|1|20|70000|other:AC:0:1,sum-01:WA:1:0");
    send("SCORE_END|2");

    const auto data = collectContestChartData(controller.submissions(), controller.standings());
    QCOMPARE(data.judged, 5);
    QCOMPARE(data.verdictCounts.value("AC"), 4);
    QCOMPARE(data.verdictCounts.value("WA"), 1);
    QCOMPARE(data.solves, 3);
    const QMap<qulonglong, int> expectedSolves{{0, 1}, {1, 1}, {7, 1}};
    QCOMPARE(data.solvesByMinute, expectedSolves);
    QTRY_COMPARE(charts->accessibleDescription(), QStringLiteral(
        "Accepted (AC), 4. Wrong Answer (WA), 1. 1 solve at minute 0. 2 solves at minute 1. 3 solves at minute 7"));
    panel.findChild<QPushButton*>("contestSubmissions")->click();
    auto* verdictKey = panel.findChild<QLabel*>("contestVerdictKey");
    QVERIFY(verdictKey && verdictKey->isVisible());
    QVERIFY(verdictKey->text().contains(QStringLiteral("Time Limit Exceeded (TLE)")));
    QVERIFY(verdictKey->text().contains(QStringLiteral("Memory Limit Exceeded (MLE)")));
}

void ShellTest::contestPalette() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController controller(sup, QStringLiteral(TEST_PROBLEMS_DIR));
    ContestPanel panel(controller);
    const QString output = qEnvironmentVariable("SHARUNNER_SCREENSHOTS");
    for (const bool dark : {false, true}) {
        for (const QString& tone : {QStringLiteral("ready"), QStringLiteral("finished"),
                                    QStringLiteral("runtime_error"), QStringLiteral("limit")}) {
            QColor bg, fg;
            theme::pill(dark, tone, &bg, &fg);
            QVERIFY(theme::contrast(bg, fg) >= 4.5);
        }
        QVERIFY(theme::contrast(theme::color(dark, "text_muted"), theme::color(dark, "surface")) >= 4.5);
        if (output.isEmpty()) continue;
        qApp->setStyleSheet(theme::stylesheet(dark));
        panel.setDark(dark);
        for (const QSize size : {QSize(1200, 760), QSize(900, 600)}) {
            panel.resize(size);
            panel.show();
            QApplication::processEvents();
            QCOMPARE(panel.size(), size);
            const QString filename = QStringLiteral("%1/contest-%2-%3x%4.png")
                .arg(output, dark ? QStringLiteral("dark") : QStringLiteral("light"))
                .arg(size.width()).arg(size.height());
            QVERIFY(panel.grab().save(filename));
        }
    }
    if (!output.isEmpty()) qApp->setStyleSheet({});
}

void ShellTest::cancelRelaysToCheckerAndRunner() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController ctrl(sup);
    ContestPanel panel(ctrl);
    emit sup.allReady();

    const QString id(32, QLatin1Char('2'));
    emit sup.serviceLine(ServiceRole::Checker, QStringLiteral("EVAL|%1|sum-01|3").arg(id).toUtf8());
    emit sup.serviceLine(ServiceRole::Contest,
                         QStringLiteral("SUB_STATUS|%1|bob|sum-01|cpp|Queued|-|0/0").arg(id).toUtf8());
    QCOMPARE(panel.historyTable()->rowCount(), 1);
    QCOMPARE(panel.historyTable()->item(0, 4)->text(), QStringLiteral("Running"));
    panel.historyTable()->selectRow(0);
    QVERIFY(panel.cancelButton()->isEnabled());

    panel.cancelButton()->click();
    QCOMPARE(sup.sent.size(), 1);
    QCOMPARE(sup.sent[0].role, ServiceRole::Contest);
    const QStringList cancelParts = sup.sent[0].frame.split(QLatin1Char('|'));
    QCOMPARE(cancelParts[0], QStringLiteral("CANCEL"));
    QCOMPARE(cancelParts[1], id);
    const QString req = cancelParts[2];

    emit sup.serviceLine(ServiceRole::Contest,
                         QStringLiteral("CANCEL_ACK|%1|%2|ACCEPTED").arg(id, req).toUtf8());
    QCOMPARE(sup.sent.size(), 3);
    QCOMPARE(sup.sent[1].role, ServiceRole::Checker);
    QCOMPARE(sup.sent[2].role, ServiceRole::Runner);

    emit sup.serviceLine(ServiceRole::Runner,
                         QStringLiteral("CLEANUP|%1|0|CLEANED|2|0").arg(id).toUtf8());
    QCOMPARE(panel.historyTable()->item(0, 6)->text(), QStringLiteral("Cleaned (2 reaped)"));
}

void ShellTest::checkerFeedLineBeforeRelease() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController ctrl(sup);
    bool fedBeforeRelease = false;
    ctrl.setCheckerSink([&](const QByteArray& line) {
        if (line.startsWith("RELEASE|")) {
            QVERIFY(sup.sent.isEmpty());
            fedBeforeRelease = true;
        }
    });

    const QString id(32, QLatin1Char('3'));
    emit sup.serviceLine(ServiceRole::Checker, QStringLiteral("RELEASE|%1").arg(id).toUtf8());
    QVERIFY(fedBeforeRelease);
    QCOMPARE(sup.sent.size(), 1);
    QCOMPARE(sup.sent[0].role, ServiceRole::Runner);
    QCOMPARE(sup.sent[0].frame, QStringLiteral("RELEASE|%1").arg(id));
}

void ShellTest::checkerCrashMarksInterrupted() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController ctrl(sup);
    ContestPanel panel(ctrl);
    emit sup.allReady();

    const QString id(32, QLatin1Char('4'));
    emit sup.serviceLine(ServiceRole::Contest,
                         QStringLiteral("SUB_STATUS|%1|carol|sum-01|cpp|Queued|-|0/0").arg(id).toUtf8());
    emit sup.serviceDown(ServiceRole::Checker, QStringLiteral("exit"));
    QCOMPARE(panel.historyTable()->item(0, 4)->text(), QStringLiteral("Interrupted"));
}

void ShellTest::windowCloseTriggersShutdown() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController ctrl(sup);
    auto* contestPanel = new ContestPanel(ctrl);
    auto* problemsPanel = new ProblemsPanel(QStringLiteral(TEST_PROBLEMS_DIR));
    SupervisedRunnerLink rlink(sup);
    RunController rctrl(rlink);
    auto* runPanel = new RunCodePanel(rctrl);

    MainWindow win(sup, ctrl, contestPanel, problemsPanel, runPanel);
    QCOMPARE(win.tabs()->count(), 3);
    win.close();
    QVERIFY(sup.isShuttingDown());
}

QTEST_MAIN(ShellTest)
#include "shell_test.moc"
