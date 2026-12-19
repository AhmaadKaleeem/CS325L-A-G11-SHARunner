#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/shell/contest_controller.hpp"
#include "gui/shell/contest_panel.hpp"
#include "gui/shell/main_window.hpp"
#include "gui/shell/supervised_runner_link.hpp"
#include "gui/shell/supervisor_link.hpp"
#include "panel.hpp"

#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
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
    QCOMPARE(panel.historyTable()->item(0, 4)->text(), QStringLiteral("Judged"));
    QCOMPARE(panel.historyTable()->item(0, 5)->text(), QStringLiteral("AC (3/3)"));

    QCOMPARE(panel.scoreboardTable()->rowCount(), 1);
    QCOMPARE(panel.scoreboardTable()->item(0, 0)->text(), QStringLiteral("1"));
    QCOMPARE(panel.scoreboardTable()->item(0, 1)->text(), QStringLiteral("alice"));
    QCOMPARE(panel.scoreboardTable()->item(0, 2)->text(), QStringLiteral("1"));
    QCOMPARE(panel.scoreboardTable()->item(0, 3)->text(), QStringLiteral("12"));
}

void ShellTest::cancelRelaysToCheckerAndRunner() {
    QTemporaryDir tmp;
    FakeSupervisorLink sup(tmp.path());
    ContestController ctrl(sup);
    ContestPanel panel(ctrl);
    emit sup.allReady();

    const QString id(32, QLatin1Char('2'));
    emit sup.serviceLine(ServiceRole::Contest,
                         QStringLiteral("SUB_STATUS|%1|bob|sum-01|cpp|Queued|-|0/0").arg(id).toUtf8());
    QCOMPARE(panel.historyTable()->rowCount(), 1);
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
