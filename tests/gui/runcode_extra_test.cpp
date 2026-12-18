// Extra tests of the Run Code panel: hostile sizes and bytes, stale frames, crashes, double clicks,
// stage and run directory leaks, and all three languages against the real Runner.
// The fake-link tests need no Runner. The real-Runner tests need the RUNNER environment variable.
#include "gui/runcode/code_editor.hpp"
#include "gui/runcode/frame_splitter.hpp"
#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/run_text.hpp"
#include "gui/runcode/runner_client.hpp"

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <csignal>
#include <string>

#include <sys/types.h>

using namespace std;

Q_DECLARE_METATYPE(RunOutcome)

namespace {

constexpr int kRunTimeoutMs = 40000;
constexpr int kHugeOutputBytes = 3 * 1024 * 1024;
constexpr int kOverFileLimitKb = 40 * 1024;
constexpr int kFrameLimitBytes = 4096;

class FakeLink : public RunnerLink {
public:
    bool ensureStarted() override { ++starts; up = startable; return startable; }
    bool isUp() const override { return up; }
    QString sessionRoot() const override { return rootOverride.isEmpty() ? dir.path() : rootOverride; }
    void send(const QString& frame) override { sent << frame; }
    void reply(const QString& line) { emit this->frame(line.split('|')); }
    void crash() { up = false; emit down(); }
    QString firstId() const { return sent.first().split('|')[1]; }
    QString lastId() const { return sent.last().split('|')[1]; }

    QTemporaryDir dir;
    QString rootOverride;
    QStringList sent;
    int starts = 0;
    bool up = false;
    bool startable = true;
};

RunRequest request(const QString& source = QStringLiteral("int main(){}"), const QString& lang = QStringLiteral("cpp"),
                   const QString& input = {}) {
    RunRequest r;
    r.language = lang;
    r.source = source;
    r.input = input;
    return r;
}

QString writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) qFatal("cannot write test file");
    file.write(bytes);
    return path;
}

int entries(const QString& dir) { return QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(); }

QString withId(QString frame, const QString& id) { return frame.replace(QLatin1String("%1"), id); }

// Process ids whose command line holds the text. The test process is not counted.
QList<pid_t> processesWith(const QString& text, const QString& without = {}) {
    QList<pid_t> found;
    for (const QString& name : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool number = false;
        const pid_t pid = name.toInt(&number);
        if (!number) continue;
        QFile cmd(QStringLiteral("/proc/%1/cmdline").arg(name));
        if (!cmd.open(QIODevice::ReadOnly)) continue;
        const QByteArray bytes = cmd.readAll();
        if (bytes.contains(text.toUtf8()) && (without.isEmpty() || !bytes.contains(without.toUtf8()))) found << pid;
    }
    return found;
}

}  // namespace

class RunCodeExtra : public QObject {
    Q_OBJECT

    RunnerClient* client_ = nullptr;
    RunController* controller_ = nullptr;

    RunOutcome runToEnd(const RunRequest& r, int timeoutMs = kRunTimeoutMs) {
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(r);
        if (done.isEmpty()) done.wait(timeoutMs);
        if (done.isEmpty()) return {};
        return done[0][0].value<RunOutcome>();
    }
    static RunRequest with(const QString& lang, const QString& source, int tl = 1000, int ml = 262144,
                           const QString& in = {}) {
        RunRequest r = request(source, lang, in);
        r.timeLimitMs = tl;
        r.memoryLimitKb = ml;
        return r;
    }
    static QString writeProgram(int kib) {
        return QStringLiteral("#include <unistd.h>\nint main(){static char b[1024];for(int i=0;i<1024;i++)b[i]='a';"
                              "for(int n=0;n<%1;n++)write(1,b,1024);}").arg(kib);
    }

private slots:
    void initTestCase() {
        qRegisterMetaType<RunOutcome>();
        if (!qEnvironmentVariableIsEmpty("RUNNER")) {
            client_ = new RunnerClient(qEnvironmentVariable("RUNNER"), this);
            controller_ = new RunController(*client_, this);
        }
    }
    void cleanupTestCase() {
        delete controller_;
        delete client_;
    }

    // ---- Frame splitter ----
    void splitterBoundaryAndRecovery() {
        FrameSplitter s;
        // 4094 characters and the LF are the longest frame kept.
        QCOMPARE(s.feed(string(kFrameLimitBytes - 2, 'a') + "\n").size(), size_t(1));
        QCOMPARE(s.feed(string(kFrameLimitBytes - 1, 'a') + "\nok\n").size(), size_t(1));
        const auto out = s.feed(string(100000, 'z') + "\nA|B\n");
        QCOMPARE(out.size(), size_t(1));
        QCOMPARE(out[0], string("A|B"));
    }
    void splitterNulAndChunks() {
        FrameSplitter s;
        QCOMPARE(s.feed(string("a\0b\n", 4)).size(), size_t(1));
        QCOMPARE(s.feed("\n\n\n").size(), size_t(0));
        QCOMPARE(s.feed("par").size(), size_t(0));
        const auto out = s.feed("tial|1\nnext\n");
        QCOMPARE(out.size(), size_t(2));
        QCOMPARE(out[0], string("partial|1"));
        FrameSplitter t;
        QCOMPARE(t.feed(string(5000, 'x')).size(), size_t(0));
        QCOMPARE(t.feed("tail\nfine\n").size(), size_t(1));
    }

    // ---- Controller: sizes ----
    void outputOverCapIsTruncatedOnACharacterBoundary() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        QByteArray big;
        while (big.size() < 1024 * 1024) big += QByteArray("\xE2\x82\xAC");  // 3-byte characters
        const QString path = writeFile(link.dir.filePath("o"), big);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|5|100|%2").arg(link.lastId(), path));
        QCOMPARE(done.count(), 1);
        const auto o = done[0][0].value<RunOutcome>();
        QVERIFY(o.truncated);
        QCOMPARE(o.outputBytes, qint64(big.size()));
        QVERIFY(!o.output.contains(QChar::ReplacementCharacter));
        QVERIFY(o.output.toUtf8().size() <= kOutputCapBytes);
        QVERIFY(verdictMessage(o).startsWith(QStringLiteral("Output stopped at 256 KB")));
    }
    void binaryAndInvalidUtf8OutputDoesNotCrashThePanel() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        panel.editor()->setPlainText("int main(){}");
        QTest::mouseClick(panel.findChild<QPushButton*>("run"), Qt::LeftButton);
        QByteArray bytes;
        for (int i = 0; i < 256; ++i) bytes.append(char(i));
        bytes += QByteArray("\xff\xc3\x00\xed\xa0\x80\xf4\x90\x80\x80", 10);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|%2").arg(link.lastId(), writeFile(link.dir.filePath("bin"), bytes)));
        QCOMPARE(c.state(), RunState::Done);
    }
    void inputLimitCountsBytesNotCharacters() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request(QStringLiteral("int main(){}"), QStringLiteral("cpp"), QString(int(kInputCapBytes), QLatin1Char('a'))));
        QCOMPARE(link.sent.size(), 1);  // exactly 1 MiB is allowed
        c.cancel();
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|0|0").arg(link.firstId()));
        link.sent.clear();
        c.start(request(QStringLiteral("int main(){}"), QStringLiteral("cpp"), QString(int(kInputCapBytes) + 1, QLatin1Char('a'))));
        QVERIFY(link.sent.isEmpty());
        QCOMPARE(done.last()[0].value<RunOutcome>().verdict, Verdict::InputTooLarge);
        QCOMPARE(c.state(), RunState::Done);
        // 600k two-byte characters are 1.2 MB. The character count alone would pass.
        c.start(request(QStringLiteral("int main(){}"), QStringLiteral("cpp"), QString(600000, QChar(0x00e9))));
        QVERIFY(link.sent.isEmpty());
        QCOMPARE(done.last()[0].value<RunOutcome>().verdict, Verdict::InputTooLarge);
        QCOMPARE(entries(link.dir.filePath("stage")), 0);
    }
    void largeSourceIsStagedWithoutCap() {
        FakeLink link;
        RunController c(link);
        c.start(request(QString(8 * 1024 * 1024, QLatin1Char('x'))));
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(QFile(link.sent.first().split('|')[3]).size(), qint64(8 * 1024 * 1024));
    }

    // ---- Controller: order and stale frames ----
    void doubleStartSendsOneCustom() {
        FakeLink link;
        RunController c(link);
        c.start(request());
        c.start(request());
        c.start(request());
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.starts, 1);
    }
    void doubleRunClickSendsOneCustom() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        panel.editor()->setPlainText("int main(){}");
        auto* run = panel.findChild<QPushButton*>("run");
        QTest::mouseClick(run, Qt::LeftButton);
        QTest::mouseClick(run, Qt::LeftButton);
        QTest::keyClick(&panel, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(&panel, Qt::Key_F5);
        QCOMPARE(link.sent.size(), 1);
    }
    void cancelInEveryState() {
        FakeLink link;
        RunController c(link);
        c.cancel();  // idle
        QVERIFY(link.sent.isEmpty());
        c.start(request());
        const QString id = link.firstId();
        c.cancel();
        c.cancel();
        c.shutdown();
        QCOMPARE(link.sent.size(), 2);  // CUSTOM and one CANCEL
        QCOMPARE(c.state(), RunState::Terminating);
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|3|0").arg(id));
        QCOMPARE(c.state(), RunState::Done);
        c.cancel();  // done
        QCOMPARE(link.sent.size(), 2);
    }
    void cancelFailedCleanupShowsCleanupFailed() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = link.lastId();
        c.cancel();
        link.reply(QStringLiteral("CLEANUP|%1|0|FAILED|1|2").arg(id));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::CleanupFailed);
    }
    void resultBeatsCancelWhenItArrivesFirst() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = link.lastId();
        c.cancel();
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(id));
        QCOMPARE(done.count(), 1);
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|0|0").arg(id));
        QCOMPARE(done.count(), 1);
        QCOMPARE(c.state(), RunState::Done);
    }
    void staleAndForeignFramesAreIgnored() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        const QString other(32, QLatin1Char('b'));
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(QString(32, QLatin1Char('a'))));  // idle
        QCOMPARE(done.count(), 0);
        c.start(request());
        const QString first = link.lastId();
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(other));
        link.reply(QStringLiteral("CUSTOM_CE|%1|/x").arg(other));
        link.reply(QStringLiteral("LIMIT|%1|0|TLE").arg(other));
        QCOMPARE(c.state(), RunState::Compiling);
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|0|0").arg(first));  // no cancel asked: ignored
        QCOMPARE(c.state(), RunState::Compiling);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(first));
        QCOMPARE(done.count(), 1);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|TLE|1|1|-").arg(first));  // duplicate
        link.reply(QStringLiteral("CUSTOM_CE|%1|/x").arg(first));
        QCOMPARE(done.count(), 1);
        c.start(request());
        const QString second = link.lastId();
        QVERIFY(first != second);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|SIG:11|1|1|-").arg(first));  // old id, new run
        QCOMPARE(c.state(), RunState::Compiling);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(second));
        QCOMPARE(done.count(), 2);
    }
    void malformedFramesChangeNothing() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = link.lastId();
        for (const char* tail : {"CUSTOM_RESULT", "CUSTOM_RESULT|%1", "CUSTOM_RESULT|%1|EXIT:0", "CUSTOM_RESULT|%1|EXIT:0|1|2",
                                 "CUSTOM_RESULT|%1|EXIT:0|1|2|-|extra", "CUSTOM_CE|%1", "LIMIT|%1|0", "CLEANUP|%1|0|CLEANED",
                                 "CANCEL_ACK|%1|x"})
            link.reply(withId(QString::fromLatin1(tail), id));
        link.reply(QString());
        QCOMPARE(done.count(), 0);
        QCOMPARE(c.state(), RunState::Compiling);
    }
    void garbageNumbersAndMissingOutputFileGiveAVerdict() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:abc|xx|-5|/nonexistent/path").arg(link.lastId()));
        QCOMPARE(done.count(), 1);
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.output, QString());
        QVERIFY2(o.verdict != Verdict::Finished, "EXIT:abc must not be Finished");
        QVERIFY(o.verdict == Verdict::InternalError);
    }
    void signalZeroGivesNoErrorCodeZeroMessage() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|SIG:0|1|1|-").arg(link.lastId()));
        const auto o = done[0][0].value<RunOutcome>();
        QVERIFY(!verdictMessage(o).contains(QStringLiteral("error code 0")));
    }
    void ceWithHugeAndMissingDiagnostics() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString path = writeFile(link.dir.filePath("d"), QByteArray(2 * 1024 * 1024, 'e'));
        link.reply(QStringLiteral("CUSTOM_CE|%1|%2").arg(link.lastId(), path));
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.verdict, Verdict::CompileError);
        QVERIFY(o.truncated);
        QVERIFY(o.diagnostics.toUtf8().size() <= kOutputCapBytes);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_CE|%1|/nonexistent").arg(link.lastId()));
        QCOMPARE(done.last()[0].value<RunOutcome>().verdict, Verdict::CompileError);
    }
    void limitThenCancelStaysTerminatingUntilResult() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = link.lastId();
        link.reply(QStringLiteral("LIMIT|%1|0|MLE").arg(id));
        QCOMPARE(c.state(), RunState::Terminating);
        c.cancel();
        QCOMPARE(link.sent.size(), 1);  // no CANCEL in Terminating
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|MLE|10|70000|-").arg(id));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::MemoryLimit);
    }

    // ---- Controller: Runner crash and stage cleanup ----
    void runnerCrashMidRunThenRestart() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString stageDir = link.dir.filePath("stage");
        const QString id = link.firstId();
        QCOMPARE(entries(stageDir), 1);
        link.crash();
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::RunnerStopped);
        QCOMPARE(c.state(), RunState::Unavailable);
        QCOMPARE(entries(stageDir), 0);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(id));  // late frame
        QCOMPARE(done.count(), 1);
        link.sent.clear();
        c.start(request());  // restarts the Runner
        QCOMPARE(link.starts, 2);
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(c.state(), RunState::Compiling);
    }
    void runnerCrashWhileTerminating() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        c.cancel();
        link.crash();
        QCOMPARE(done.count(), 1);
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::RunnerStopped);
        QCOMPARE(c.state(), RunState::Unavailable);
    }
    void runnerThatNeverStartsKeepsUnavailableAndRetries() {
        FakeLink link;
        link.startable = false;
        RunController c(link);
        c.start(request());
        QCOMPARE(c.state(), RunState::Unavailable);
        link.startable = true;
        c.start(request());
        QCOMPARE(c.state(), RunState::Compiling);
        QCOMPARE(entries(link.dir.filePath("stage")), 1);
    }
    void stageDirIsRemovedOnEveryTerminalEvent() {
        FakeLink link;
        RunController c(link);
        const QString stageDir = link.dir.filePath("stage");
        for (const char* ending : {"CUSTOM_RESULT|%1|EXIT:0|1|1|-", "CUSTOM_RESULT|%1|SIG:11|1|1|-",
                                   "CUSTOM_RESULT|%1|IE|0|0|-", "CUSTOM_CE|%1|/x"}) {
            c.start(request());
            QCOMPARE(entries(stageDir), 1);
            link.reply(withId(QString::fromLatin1(ending), link.lastId()));
            QCOMPARE(entries(stageDir), 0);
        }
        c.start(request());
        c.cancel();
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|1|0").arg(link.lastId()));
        QCOMPARE(entries(stageDir), 0);
    }
    void stageFilesArePrivate() {
        FakeLink link;
        RunController c(link);
        c.start(request());
        const QString src = link.sent.first().split('|')[3];
        const auto others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                            QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QVERIFY(!(QFile::permissions(src) & others));
        QVERIFY(!(QFile::permissions(QFileInfo(src).absolutePath()) & others));
    }
    void sessionRootWithSpaceAndUnicodeStagesAndSends() {
        QTemporaryDir odd(QDir::tempPath() + QString::fromUtf8("/sha runner \xc3\xbc\xe4\xb8\x96 XXXXXX"));
        QVERIFY(odd.isValid());
        FakeLink link;
        link.rootOverride = odd.path();
        RunController c(link);
        c.start(request());
        QCOMPARE(link.sent.size(), 1);
        QVERIFY(QFile::exists(link.sent.first().split('|')[3]));
    }
    void sessionRootWithPipeIsRefusedNotSentBroken() {
        QTemporaryDir odd(QDir::tempPath() + QStringLiteral("/sha|pipe XXXXXX"));
        QVERIFY(odd.isValid());
        FakeLink link;
        link.rootOverride = odd.path();
        RunController c(link);
        c.start(request());
        // A bare '|' in a path gives too many fields. The Runner drops the frame and the run never ends.
        QVERIFY(link.sent.isEmpty() || link.sent.first().split('|').size() == 7);
        QVERIFY(!c.busy());
    }
    void noWatchdogForALostReply() {
        // Gap: nothing times out a lost reply. The panel waits for the Runner for ever.
        FakeLink link;
        RunController c(link);
        c.start(request());
        QTest::qWait(300);
        QCOMPARE(c.state(), RunState::Compiling);
        c.cancel();
        QTest::qWait(300);
        QCOMPARE(c.state(), RunState::Terminating);
    }

    // ---- Panel ----
    void languageIsLockedDuringRunAndSentLanguageIsTheClickedOne() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        auto* language = panel.findChild<QComboBox*>();
        QVERIFY(language);
        language->setCurrentIndex(language->findData(QStringLiteral("python")));
        panel.editor()->setPlainText("print(1)");
        QTest::mouseClick(panel.findChild<QPushButton*>("run"), Qt::LeftButton);
        QVERIFY(!language->isEnabled());
        QVERIFY(panel.editor()->isReadOnly());
        language->setCurrentIndex(language->findData(QStringLiteral("c")));
        QCOMPARE(link.sent.first().split('|')[2], QStringLiteral("python"));
        c.cancel();
        QVERIFY(!language->isEnabled());  // Terminating
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|1|0").arg(link.lastId()));
        QVERIFY(language->isEnabled());
        QVERIFY(!panel.editor()->isReadOnly());
    }
    void runButtonStaysOffForEmptyAndBlankSource() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        auto* run = panel.findChild<QPushButton*>("run");
        for (const QString& blank : {QString(), QStringLiteral("   "), QStringLiteral("\n\n\t \n")}) {
            panel.editor()->setPlainText(blank);
            QVERIFY(!run->isEnabled());
            QTest::keyClick(&panel, Qt::Key_F5);
        }
        QVERIFY(link.sent.isEmpty());
    }
    void panelShowsUnavailableAndRecovers() {
        FakeLink link;
        link.startable = false;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        panel.editor()->setPlainText("int main(){}");
        QTest::mouseClick(panel.findChild<QPushButton*>("run"), Qt::LeftButton);
        QCOMPARE(panel.findChild<QLabel*>("statusPill")->text(), QStringLiteral("SHA Runner is not available."));
        QVERIFY(panel.findChild<QPushButton*>("run")->isEnabled());
        QVERIFY(!panel.editor()->isReadOnly());
    }
    void newRunClearsOldOutputAndMetrics() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        panel.editor()->setPlainText("int main(){}");
        auto* run = panel.findChild<QPushButton*>("run");
        QTest::mouseClick(run, Qt::LeftButton);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|7|9|%2").arg(link.lastId(), writeFile(link.dir.filePath("o"), "hello\n")));
        QPlainTextEdit* output = nullptr;
        for (auto* edit : panel.findChildren<QPlainTextEdit*>())
            if (edit->accessibleName() == "Program output") output = edit;
        QVERIFY(output);
        QCOMPARE(output->toPlainText(), QStringLiteral("hello\n"));
        QTest::mouseClick(run, Qt::LeftButton);
        QVERIFY(output->toPlainText().isEmpty());
        const auto metrics = panel.findChildren<QLabel*>("metricValue");
        QCOMPARE(metrics[0]->text(), QStringLiteral("-"));
        QCOMPARE(metrics[1]->text(), QStringLiteral("-"));
    }

    // ---- Real Runner ----
    void realAllLanguages_data() {
        QTest::addColumn<QString>("lang");
        QTest::addColumn<QString>("broken");
        QTest::addColumn<QString>("segv");
        QTest::addColumn<QString>("loop");
        QTest::addColumn<QString>("eat");
        QTest::addColumn<QString>("hello");
        QTest::newRow("c") << "c" << "int main( {"
                           << "#include <signal.h>\nint main(){raise(SIGSEGV);}"
                           << "int main(){for(;;);}"
                           << "#include <stdlib.h>\n#include <string.h>\nint main(){for(;;){char*p=malloc(1<<20);if(!p)return 9;memset(p,1,1<<20);}}"
                           << "#include <stdio.h>\nint main(){puts(\"hi\");}";
        QTest::newRow("cpp") << "cpp" << "int main( {"
                             << "int main(){volatile int*p=nullptr;*p=1;}"
                             << "int main(){for(;;);}"
                             << "#include <cstdlib>\n#include <cstring>\nint main(){for(;;){char*p=(char*)malloc(1<<20);if(!p)return 9;memset(p,1,1<<20);}}"
                             << "#include <iostream>\nint main(){std::cout<<\"hi\\n\";}";
        QTest::newRow("python") << "python" << "def f(:\n"
                                << "import os,signal\nos.kill(os.getpid(), signal.SIGSEGV)"
                                << "while True: pass"
                                << "x=[]\nwhile True: x.append(bytearray(1<<20))"
                                << "print('hi')";
    }
    void realAllLanguages() {
        if (!controller_) QSKIP("RUNNER is not set");
        QFETCH(QString, lang);
        QFETCH(QString, broken);
        QFETCH(QString, segv);
        QFETCH(QString, loop);
        QFETCH(QString, eat);
        QFETCH(QString, hello);
        auto o = runToEnd(with(lang, hello));
        QCOMPARE(o.verdict, Verdict::Finished);
        QCOMPARE(o.output, QStringLiteral("hi\n"));
        o = runToEnd(with(lang, broken));
        QCOMPARE(o.verdict, Verdict::CompileError);
        QVERIFY(!o.diagnostics.trimmed().isEmpty());
        o = runToEnd(with(lang, segv));
        QCOMPARE(o.verdict, Verdict::RuntimeError);
        QCOMPARE(o.signal, int(SIGSEGV));
        QVERIFY(verdictMessage(o).contains(QStringLiteral("SEGV")));
        o = runToEnd(with(lang, loop, 500));
        QCOMPARE(o.verdict, Verdict::TimeLimit);
        QVERIFY(o.cpuMs >= 400);
        o = runToEnd(with(lang, eat, 5000, 65536));
        QCOMPARE(o.verdict, Verdict::MemoryLimit);
        QVERIFY(verdictMessage(o).contains(QStringLiteral("65,536 KB")));
        QCOMPARE(entries(client_->sessionRoot() + "/stage"), 0);
    }
    void realOutputOverCapIsTruncated() {
        if (!controller_) QSKIP("RUNNER is not set");
        const auto o = runToEnd(with("c", writeProgram(kHugeOutputBytes / 1024), 10000));
        QCOMPARE(o.verdict, Verdict::Finished);
        QVERIFY(o.truncated);
        QCOMPARE(o.outputBytes, qint64(kHugeOutputBytes));
        QCOMPARE(o.output.toUtf8().size(), int(kOutputCapBytes));
    }
    void realOutputOverRunnerLimitGivesOutputLimitExceeded() {
        if (!controller_) QSKIP("RUNNER is not set");
        // The Runner stops a custom program at 8 MiB and answers OLE. The panel keeps the first part.
        const auto o = runToEnd(with("c", writeProgram(kOverFileLimitKb), 20000));
        QCOMPARE(o.verdict, Verdict::OutputLimit);
        QVERIFY(o.truncated);
        QVERIFY(!o.output.isEmpty());
        QVERIFY(verdictMessage(o).startsWith(QStringLiteral("Output limit exceeded")));
    }
    void realBinaryUnicodeAndCrlf() {
        if (!controller_) QSKIP("RUNNER is not set");
        auto o = runToEnd(with("c", "#include <stdio.h>\nint main(){for(int i=0;i<256;i++)putchar(i);putchar(0xff);}"));
        QCOMPARE(o.verdict, Verdict::Finished);
        QVERIFY(o.output.size() > 200);
        o = runToEnd(with("python", "import sys\nprint(sys.stdin.read().upper())", 2000, 262144,
                          QString::fromUtf8("h\xc3\xa9llo \xe4\xb8\x96\xe7\x95\x8c")));
        QCOMPARE(o.verdict, Verdict::Finished);
        QVERIFY(o.output.contains(QString::fromUtf8("H\xc3\x89LLO \xe4\xb8\x96")));
        o = runToEnd(with("cpp", QString::fromUtf8("#include <cstdio>\r\n// caf\xc3\xa9\r\nint main(){puts(\"\xe4\xb8\x96\");}\r\n")));
        QCOMPARE(o.verdict, Verdict::Finished);
        QCOMPARE(o.output, QString::fromUtf8("\xe4\xb8\x96\n"));
    }
    void realOneMiBInputRoundTrip() {
        if (!controller_) QSKIP("RUNNER is not set");
        const auto o = runToEnd(with("python", "import sys\nprint(len(sys.stdin.read()))", 5000, 262144,
                                     QString(int(kInputCapBytes), QLatin1Char('x'))));
        QCOMPARE(o.verdict, Verdict::Finished);
        QCOMPARE(o.output.trimmed(), QString::number(kInputCapBytes));
    }
    void realCancelDuringCompile() {
        if (!controller_) QSKIP("RUNNER is not set");
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(with("cpp", "constexpr long f(long n){long a=0;for(long i=0;i<n;i++)a+=i%7;return a;}\n"
                                       "static_assert(f(30000000)>0);\nint main(){}", 5000));
        QTest::qWait(400);
        QCOMPARE(controller_->state(), RunState::Compiling);
        controller_->cancel();
        QVERIFY(done.wait(30000));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::Cancelled);
        QTRY_VERIFY_WITH_TIMEOUT(processesWith(client_->sessionRoot(), "sharunner-runner").isEmpty(), 5000);
    }
    void realCancelThenImmediateRun() {
        if (!controller_) QSKIP("RUNNER is not set");
        for (int i = 0; i < 3; ++i) {
            QSignalSpy done(controller_, &RunController::finished);
            controller_->start(with("c", "#include <unistd.h>\nint main(){sleep(30);}", 5000));
            controller_->cancel();
            QVERIFY(done.wait(30000));
            QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::Cancelled);
        }
        QCOMPARE(runToEnd(with("c", "int main(){return 0;}")).verdict, Verdict::Finished);
    }
    void realForkTreeCancelReapsAll() {
        if (!controller_) QSKIP("RUNNER is not set");
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(with("c", "#include <unistd.h>\nint main(){for(int i=0;i<4;i++)if(fork()==0)for(;;)sleep(1);for(;;)sleep(1);}", 8000));
        QTest::qWait(1500);
        controller_->cancel();
        QVERIFY(done.wait(30000));
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.verdict, Verdict::Cancelled);
        QVERIFY2(o.reaped >= 5, qPrintable(QString::number(o.reaped)));
    }
    void realRunDirectoryLeak() {
        if (!controller_) QSKIP("RUNNER is not set");
        const QString runDir = client_->sessionRoot() + "/run";
        const int before = entries(runDir);
        for (int i = 0; i < 3; ++i) runToEnd(with("c", "int main(){return 0;}"));
        QCOMPARE(entries(runDir) - before, 0);
    }
    void realDoubleStartRunsOnce() {
        if (!controller_) QSKIP("RUNNER is not set");
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(with("c", "#include <stdio.h>\nint main(){puts(\"x\");}"));
        controller_->start(with("c", "int main(){return 5;}"));
        QVERIFY(done.wait(30000));
        QTest::qWait(500);
        QCOMPARE(done.count(), 1);
        QCOMPARE(done[0][0].value<RunOutcome>().output, QStringLiteral("x\n"));
    }
    void realCommentOnlySourcePerLanguage() {
        if (!controller_) QSKIP("RUNNER is not set");
        QCOMPARE(runToEnd(with("python", "# nothing\n")).verdict, Verdict::Finished);
        QCOMPARE(runToEnd(with("c", "// nothing\n")).verdict, Verdict::CompileError);
    }
    // Keep this test last: it kills the Runner.
    void realRunnerKilledMidRunThenRestart() {
        if (!controller_) QSKIP("RUNNER is not set");
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(with("c", "#include <unistd.h>\nint main(){for(;;)sleep(1);}", 60000));
        QTest::qWait(1500);
        const QString root = client_->sessionRoot();
        QList<pid_t> runners = processesWith(root, "--execution-host");
        pid_t runner = 0;
        for (const pid_t pid : runners) {
            QFile cmd(QStringLiteral("/proc/%1/cmdline").arg(pid));
            if (cmd.open(QIODevice::ReadOnly) && cmd.readAll().contains("sharunner-runner")) runner = pid;
        }
        QVERIFY2(runner > 0, "Runner process not found");
        ::kill(runner, SIGKILL);
        QVERIFY(done.wait(15000));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::RunnerStopped);
        QCOMPARE(controller_->state(), RunState::Unavailable);
        QTRY_VERIFY_WITH_TIMEOUT(processesWith(root, "sharunner-runner").isEmpty(), 15000);
        // The next Run starts a new Runner and works.
        QCOMPARE(runToEnd(with("c", "#include <stdio.h>\nint main(){puts(\"again\");}")).output, QStringLiteral("again\n"));
    }
};

QTEST_MAIN(RunCodeExtra)
#include "runcode_extra_test.moc"
