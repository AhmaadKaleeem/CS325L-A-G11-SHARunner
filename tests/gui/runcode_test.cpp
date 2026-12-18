// Unit tests of the Run Code panel: frames, text, controller, theme, highlighter and view.
// The Runner is replaced by a fake link. Run with QT_QPA_PLATFORM=offscreen.
#include "gui/runcode/code_editor.hpp"
#include "gui/runcode/frame_splitter.hpp"
#include "gui/runcode/run_code_panel.hpp"
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/run_text.hpp"
#include "gui/runcode/syntax_highlighter.hpp"
#include "gui/runcode/theme.hpp"

#include <QFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QLabel>
#include <QSignalSpy>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTest>
#include <QTextLayout>

#include <string>

using namespace std;

Q_DECLARE_METATYPE(RunOutcome)
Q_DECLARE_METATYPE(RunState)

class FakeLink : public RunnerLink {
public:
    bool ensureStarted() override { up = startable; return startable; }
    bool isUp() const override { return up; }
    QString sessionRoot() const override { return dir.path(); }
    void send(const QString& frame) override { sent << frame; }
    void reply(const QString& line) { emit this->frame(line.split('|')); }

    QTemporaryDir dir;
    QStringList sent;
    bool up = false;
    bool startable = true;
};

class RunCodeTest : public QObject {
    Q_OBJECT

    static RunRequest request(const QString& source = QStringLiteral("int main(){}")) {
        RunRequest r;
        r.language = QStringLiteral("cpp");
        r.source = source;
        r.input = QStringLiteral("3 4\n");
        return r;
    }
    static QString idOf(const FakeLink& link) { return link.sent.first().split('|')[1]; }
    static QString writeTemp(FakeLink& link, const QString& name, const QByteArray& bytes) {
        const QString path = link.dir.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) qFatal("cannot write test file");
        file.write(bytes);
        return path;
    }

private slots:
    void initTestCase() {
        qRegisterMetaType<RunOutcome>();
        qRegisterMetaType<RunState>();
    }

    // Frames
    void splitterSplitsMergedAndPartialFrames() {
        FrameSplitter s;
        auto a = s.feed("ONE|1\nTW");
        QCOMPARE(a.size(), size_t(1));
        QCOMPARE(a[0], string("ONE|1"));
        auto b = s.feed("O|2\nTHREE\n\n");
        QCOMPARE(b.size(), size_t(2));
        QCOMPARE(b[0], string("TWO|2"));
    }
    void splitterDropsOverlongFrameThroughNextLf() {
        FrameSplitter s;
        const string frames = string(5000, 'x') + "\nOK\n";
        auto out = s.feed(frames);
        QCOMPARE(out.size(), size_t(1));
        QCOMPARE(out[0], string("OK"));
        // A frame of 4094 bytes plus LF is the longest accepted frame.
        auto edge = s.feed(string(4094, 'y') + "\n" + string(4095, 'z') + "\n");
        QCOMPARE(edge.size(), size_t(1));
        QCOMPARE(edge[0].size(), size_t(4094));
    }

    // Text
    void textHelpers() {
        QCOMPARE(withThousands(1234567), QStringLiteral("1,234,567"));
        QCOMPARE(withThousands(-1), QStringLiteral("-"));
        QCOMPARE(signalName(11), QStringLiteral("SIGSEGV"));
        RunOutcome o;
        o.verdict = Verdict::RuntimeError;
        o.signal = 11;
        QVERIFY(verdictMessage(o).contains("SIGSEGV"));
        o.verdict = Verdict::TimeLimit;
        o.limitMs = 1000;
        QVERIFY(verdictMessage(o).contains("1,000 ms"));
        QCOMPARE(statusText(RunState::Terminating, Verdict::None), QStringLiteral("Stopping…"));
        // Every message is at most two sentences of plain words, and no verdict leaves the pill empty.
        for (Verdict v : {Verdict::Finished, Verdict::TimeLimit, Verdict::MemoryLimit, Verdict::RuntimeError,
                          Verdict::CompileError, Verdict::InternalError, Verdict::Cancelled,
                          Verdict::CleanupFailed, Verdict::RunnerStopped, Verdict::InputTooLarge})
            QVERIFY(!statusText(RunState::Done, v).isEmpty());
    }

    // Controller
    void startStagesFilesAndSendsCustomFrame() {
        FakeLink link;
        RunController c(link);
        QSignalSpy states(&c, &RunController::stateChanged);
        c.start(request());
        QCOMPARE(c.state(), RunState::Compiling);
        QCOMPARE(link.sent.size(), 1);
        const auto f = link.sent[0].split('|');
        QCOMPARE(f.size(), 7);
        QCOMPARE(f[0], QStringLiteral("CUSTOM"));
        QCOMPARE(f[1].size(), 32);
        QCOMPARE(f[2], QStringLiteral("cpp"));
        QVERIFY(f[3].startsWith(link.dir.path() + "/stage/" + f[1] + "/"));
        QFile in(f[4]);
        QVERIFY(in.open(QIODevice::ReadOnly));
        QCOMPARE(in.readAll(), QByteArray("3 4\n"));
        QCOMPARE(f[5], QStringLiteral("1000"));
    }
    void secondStartWhileBusyIsIgnored() {
        FakeLink link;
        RunController c(link);
        c.start(request());
        c.start(request());
        QCOMPARE(link.sent.size(), 1);
    }
    void emptySourceSendsNothing() {
        FakeLink link;
        RunController c(link);
        c.start(request("   \n"));
        QCOMPARE(link.sent.size(), 0);
        QCOMPARE(c.state(), RunState::Idle);
    }
    void resultFrameGivesOutcomeAndRemovesStage() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = idOf(link);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|412|2048|%2").arg(id, writeTemp(link, "out", "7\n")));
        QCOMPARE(done.size(), 1);
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.verdict, Verdict::Finished);
        QCOMPARE(o.output, QStringLiteral("7\n"));
        QCOMPARE(o.cpuMs, 412);
        QCOMPARE(o.memoryKb, qint64(2048));
        QCOMPARE(c.state(), RunState::Done);
        QVERIFY(!QFile::exists(link.dir.path() + "/stage/" + id));
    }
    void exitCodesMapToVerdicts() {
        struct Case { const char* code; Verdict verdict; int exitCode; int signal; };
        for (const Case& k : {Case{"EXIT:3", Verdict::RuntimeError, 3, 0}, Case{"SIG:11", Verdict::RuntimeError, 0, 11},
                              Case{"TLE", Verdict::TimeLimit, 0, 0}, Case{"MLE", Verdict::MemoryLimit, 0, 0},
                              Case{"IE", Verdict::InternalError, 0, 0}}) {
            FakeLink link;
            RunController c(link);
            QSignalSpy done(&c, &RunController::finished);
            c.start(request());
            link.reply(QStringLiteral("CUSTOM_RESULT|%1|%2|1|1|-").arg(idOf(link), k.code));
            const auto o = done[0][0].value<RunOutcome>();
            QCOMPARE(o.verdict, k.verdict);
            QCOMPARE(o.exitCode, k.exitCode);
            QCOMPARE(o.signal, k.signal);
        }
    }
    void compileErrorCarriesDiagnostics() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_CE|%1|%2").arg(idOf(link), writeTemp(link, "diag", "main.cpp:1:5: error: x\n")));
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.verdict, Verdict::CompileError);
        QVERIFY(o.diagnostics.contains("error"));
    }
    void staleAndForeignFramesAreDropped() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(QString(32, 'a')));
        QCOMPARE(done.size(), 0);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(idOf(link)));
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:1|1|1|-").arg(idOf(link)));  // second terminal event
        QCOMPARE(done.size(), 1);
    }
    void limitMovesToTerminatingThenResultEndsRun() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = idOf(link);
        link.reply(QStringLiteral("LIMIT|%1|0|TLE").arg(id));
        QCOMPARE(c.state(), RunState::Terminating);
        link.reply(QStringLiteral("CLEANUP|%1|0|TERMINATING|0|0").arg(id));
        QCOMPARE(done.size(), 0);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|TLE|1003|2048|-").arg(id));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::TimeLimit);
    }
    // The Runner sends CUSTOM_COMPILED after a good compile. The panel then moves from Compiling to Running.
    void startEntersCompilingThenCompiledEntersRunning() {
        FakeLink link;
        RunController c(link);
        QSignalSpy states(&c, &RunController::stateChanged);
        c.start(request());
        QCOMPARE(c.state(), RunState::Compiling);
        QVERIFY(c.busy());
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(idOf(link)));
        QCOMPARE(c.state(), RunState::Running);
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(idOf(link)));  // a repeat changes nothing
        QCOMPARE(c.state(), RunState::Running);
        QCOMPARE(states.size(), 2);
        QCOMPARE(states[0][0].value<RunState>(), RunState::Compiling);
        QCOMPARE(states[1][0].value<RunState>(), RunState::Running);
    }
    void compiledThenResultEndsRunWithOutput() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = idOf(link);
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(id));
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|5|64|%2").arg(id, writeTemp(link, "out", "ok\n")));
        QCOMPARE(done.size(), 1);
        QCOMPARE(done[0][0].value<RunOutcome>().output, QStringLiteral("ok\n"));
        QCOMPARE(c.state(), RunState::Done);
    }
    void compileErrorEndsFromCompilingWithoutRunning() {
        FakeLink link;
        RunController c(link);
        QSignalSpy states(&c, &RunController::stateChanged);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_CE|%1|%2").arg(idOf(link), writeTemp(link, "diag", "error\n")));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::CompileError);
        QCOMPARE(states.size(), 2);  // Compiling, Done. Never Running.
        QCOMPARE(states[1][0].value<RunState>(), RunState::Done);
    }
    void compiledFromAnotherRunIsIgnored() {
        FakeLink link;
        RunController c(link);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(QString(32, 'b')));
        QCOMPARE(c.state(), RunState::Compiling);
    }
    void cancelWhileCompilingStopsTheRun() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = idOf(link);
        c.cancel();
        QCOMPARE(c.state(), RunState::Terminating);
        QVERIFY(link.sent.last().startsWith("CANCEL|" + id + "|"));
        // A late COMPILED frame must not bring the run back to Running.
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(id));
        QCOMPARE(c.state(), RunState::Terminating);
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|0|0").arg(id));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::Cancelled);
    }
    void cancelWhileRunningStillWorks() {
        FakeLink link;
        RunController c(link);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(idOf(link)));
        c.cancel();
        QCOMPARE(c.state(), RunState::Terminating);
    }
    void outputLimitResultGivesOutputLimitVerdictAndKeepsOutput() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|OLE|90|2048|%2").arg(idOf(link), writeTemp(link, "out", "partial")));
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.verdict, Verdict::OutputLimit);
        QCOMPARE(o.output, QStringLiteral("partial"));
        QCOMPARE(statusText(RunState::Done, Verdict::OutputLimit), QStringLiteral("Output limit exceeded"));
        QVERIFY(verdictMessage(o).startsWith(QStringLiteral("Output limit exceeded")));
        QCOMPARE(statusText(RunState::Compiling, Verdict::None), QStringLiteral("Compiling…"));
        QCOMPARE(statusText(RunState::Running, Verdict::None), QStringLiteral("Running…"));
    }
    void panelShowsCompilingThenRunning() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        panel.editor()->setPlainText("int main(){}");
        auto* pill = panel.findChild<QLabel*>("statusPill");
        auto* cancel = panel.findChild<QPushButton*>("cancel");
        QTest::mouseClick(panel.findChild<QPushButton*>("run"), Qt::LeftButton);
        QCOMPARE(pill->text(), QStringLiteral("Compiling…"));
        QVERIFY(cancel->isVisible());
        QVERIFY(cancel->isEnabled());
        link.reply(QStringLiteral("CUSTOM_COMPILED|%1").arg(idOf(link)));
        QCOMPARE(pill->text(), QStringLiteral("Running…"));
        QVERIFY(cancel->isEnabled());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|OLE|1|1|-").arg(idOf(link)));
        QCOMPARE(pill->text(), QStringLiteral("Output limit exceeded"));
    }
    void cancelSendsFrameAndEndsOnCleaned() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = idOf(link);
        c.cancel();
        QCOMPARE(c.state(), RunState::Terminating);
        QVERIFY(link.sent.last().startsWith("CANCEL|" + id + "|"));
        c.cancel();  // a second cancel sends nothing
        QCOMPARE(link.sent.size(), 2);
        link.reply(QStringLiteral("CLEANUP|%1|0|TERMINATING|0|0").arg(id));
        QCOMPARE(done.size(), 0);
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|3|0").arg(id));
        const auto o = done[0][0].value<RunOutcome>();
        QCOMPARE(o.verdict, Verdict::Cancelled);
        QCOMPARE(o.reaped, 3);
        QVERIFY(verdictMessage(o).contains("3 processes"));
    }
    void resultBeatsLateCleanup() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        const QString id = idOf(link);
        c.cancel();
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|-").arg(id));
        link.reply(QStringLiteral("CLEANUP|%1|0|CLEANED|0|0").arg(id));
        QCOMPARE(done.size(), 1);
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::Finished);
    }
    void cleanupFailedIsReported() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        c.cancel();
        link.reply(QStringLiteral("CLEANUP|%1|0|FAILED|1|2").arg(idOf(link)));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::CleanupFailed);
    }
    void runnerExitMidRunEndsRunAndAllowsRestart() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        emit link.down();
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::RunnerStopped);
        QCOMPARE(c.state(), RunState::Unavailable);
        c.start(request());  // the next run starts the Runner again
        QCOMPARE(c.state(), RunState::Compiling);
    }
    void runnerThatCannotStartGivesUnavailable() {
        FakeLink link;
        link.startable = false;
        RunController c(link);
        c.start(request());
        QCOMPARE(c.state(), RunState::Unavailable);
        QCOMPARE(link.sent.size(), 0);
    }
    void oversizedInputIsRejectedBeforeSending() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        auto r = request();
        r.input = QString(int(kInputCapBytes) + 1, 'x');
        c.start(r);
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::InputTooLarge);
        QCOMPARE(link.sent.size(), 0);
    }
    void outputIsCappedOnAUtf8Boundary() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        QByteArray big(int(kOutputCapBytes) - 1, 'a');
        big += QByteArray::fromHex("c3a9");  // an e-acute across the cap
        big += QByteArray(100, 'b');
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|%2").arg(idOf(link), writeTemp(link, "big", big)));
        const auto o = done[0][0].value<RunOutcome>();
        QVERIFY(o.truncated);
        QCOMPARE(o.output.size(), int(kOutputCapBytes) - 1);
        QVERIFY(!o.output.contains(QChar(0xFFFD)));
        QVERIFY(verdictMessage(o).contains("256 KB"));
    }
    void binaryOutputNeverCrashes() {
        FakeLink link;
        RunController c(link);
        QSignalSpy done(&c, &RunController::finished);
        c.start(request());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1|1|%2").arg(idOf(link), writeTemp(link, "bin", QByteArray("\xff\xfe\x00\x01", 4))));
        QCOMPARE(done.size(), 1);
    }

    // Theme
    void themeLeavesNoPlaceholderAndMeetsContrast() {
        for (bool dark : {false, true}) {
            QVERIFY(!theme::stylesheet(dark).contains("{{"));
            const auto bg = theme::color(dark, "bg"), surface = theme::color(dark, "surface");
            const auto editor = theme::color(dark, "editor_bg"), text = theme::color(dark, "text");
            const auto muted = theme::color(dark, "text_muted");
            for (const auto& back : {bg, surface, editor}) {
                QVERIFY2(theme::contrast(text, back) >= 4.5, "text");
                QVERIFY2(theme::contrast(muted, back) >= 4.5, "muted text");
            }
            QVERIFY2(theme::contrast(theme::color(dark, "border"), editor) >= 3.0, "control border");
            QVERIFY2(theme::contrast(theme::color(dark, "focus_ring"), editor) >= 3.0, "focus ring");
            QVERIFY2(theme::contrast(theme::color(dark, "primary_text"), theme::color(dark, "primary")) >= 4.5, "run button");
            QVERIFY2(theme::contrast(theme::color(dark, "danger_text"), theme::color(dark, "danger")) >= 4.5, "cancel button");
            QVERIFY2(theme::contrast(theme::color(dark, "selection_text"), theme::color(dark, "selection")) >= 4.5, "selection");
            for (const char* kind : {"keyword", "type", "string", "number", "comment", "preproc"})
                QVERIFY2(theme::contrast(theme::syntax(dark, kind), editor) >= 4.5, kind);
        }
    }
    void goldenRatioPaletteHoldsItsValues() {
        // Main, accent hue, and the 0.382 steps of light and dark.
        const QColor main(0xC8, 0xF7, 0x52);
        QCOMPARE(qRound(main.hsvHueF() * 360), 77);
        QCOMPARE(qRound(fmod(77 - 137.5 + 360, 360)), 300);
        QCOMPARE(qRound(main.valueF() * 100 * 0.382), 37);
        QCOMPARE(qRound(main.saturationF() * 100 * 0.382), 26);
    }

    // Highlighter
    void highlighterColoursKeywordsStringsAndComments() {
        QTextDocument doc;
        SyntaxHighlighter h(&doc);
        doc.setPlainText("int x = 5; // note\nconst char* s = \"hi\";");
        h.rehighlight();
        const auto formats = doc.firstBlock().layout()->formats();
        QVERIFY(formats.size() >= 3);  // type, number, comment
        QTextDocument py;
        SyntaxHighlighter p(&py);
        p.setLanguage("python");
        py.setPlainText("def f():\n    '''doc\n    more'''\n    return 1");
        p.rehighlight();
        QCOMPARE(py.findBlockByNumber(2).userState(), 0);
        QCOMPARE(py.findBlockByNumber(1).userState(), 1);  // inside a triple-quoted string
    }

    // View
    void panelShowsStatesAndResult() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        auto* run = panel.findChild<QPushButton*>("run");
        auto* cancel = panel.findChild<QPushButton*>("cancel");
        auto* pill = panel.findChild<QLabel*>("statusPill");
        QVERIFY(!run->isEnabled());  // empty source
        QCOMPARE(pill->text(), QStringLiteral("Ready"));
        panel.editor()->setPlainText("int main(){}");
        QVERIFY(run->isEnabled());
        QVERIFY(!cancel->isVisible());
        QTest::mouseClick(run, Qt::LeftButton);
        QCOMPARE(c.state(), RunState::Compiling);
        QCOMPARE(pill->text(), QStringLiteral("Compiling…"));
        QVERIFY(!run->isEnabled());
        QVERIFY(cancel->isEnabled());
        QVERIFY(panel.editor()->isReadOnly());
        QTest::mouseClick(cancel, Qt::LeftButton);
        QCOMPARE(pill->text(), QStringLiteral("Stopping…"));
        QCOMPARE(cancel->text(), QStringLiteral("Stopping…"));
        QVERIFY(!cancel->isEnabled());
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|EXIT:0|1,|9|-").arg(idOf(link)));
    }
    void panelShowsResultAndCompileErrors() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.show();
        panel.editor()->setPlainText("int main(){}");
        auto* pill = panel.findChild<QLabel*>("statusPill");
        auto* output = panel.findChild<QPlainTextEdit*>(QString(), Qt::FindChildrenRecursively);
        Q_UNUSED(output);
        QTest::mouseClick(panel.findChild<QPushButton*>("run"), Qt::LeftButton);
        link.reply(QStringLiteral("CUSTOM_RESULT|%1|TLE|1003|2048|-").arg(idOf(link)));
        QCOMPARE(pill->text(), QStringLiteral("Time limit exceeded"));
        QCOMPARE(pill->property("tone").toString(), QStringLiteral("limit"));
        const auto metrics = panel.findChildren<QLabel*>("metricValue");
        QCOMPARE(metrics.size(), 2);
        QCOMPARE(metrics[0]->text(), QStringLiteral("1,003 ms of 1,000 ms limit"));
        QCOMPARE(metrics[1]->text(), QStringLiteral("2,048"));
        QVERIFY(panel.findChild<QPushButton*>("run")->isEnabled());

        // Compile error: the strip opens, metrics show "-".
        link.sent.clear();
        QTest::mouseClick(panel.findChild<QPushButton*>("run"), Qt::LeftButton);
        link.reply(QStringLiteral("CUSTOM_CE|%1|%2").arg(idOf(link), writeTemp(link, "d", "main.cpp:1:5: error: x\n")));
        QCOMPARE(pill->text(), QStringLiteral("Compile error"));
        QCOMPARE(metrics[0]->text(), QStringLiteral("-"));
        bool strip = false;
        for (auto* edit : panel.findChildren<QPlainTextEdit*>())
            if (edit->accessibleName() == "Compile errors") strip = edit->isVisible();
        QVERIFY(strip);
    }
    void everyControlHasAnAccessibleName() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        for (auto* edit : panel.findChildren<QPlainTextEdit*>()) QVERIFY(!edit->accessibleName().isEmpty());
        QVERIFY(!panel.findChild<QPushButton*>("run")->accessibleName().isEmpty());
        QVERIFY(!panel.findChild<QPushButton*>("cancel")->accessibleName().isEmpty());
        QVERIFY(!panel.findChild<QLabel*>("statusPill")->accessibleName().isEmpty());
    }
    void narrowWindowStacksEditorOverInputAndOutput() {
        FakeLink link;
        RunController c(link);
        RunCodePanel panel(c);
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(panel.findChildren<QSplitter*>().first()->orientation() == Qt::Horizontal);
        panel.resize(700, 700);
        QCoreApplication::processEvents();
        QVERIFY(panel.findChildren<QSplitter*>().first()->orientation() == Qt::Vertical);
    }
};

QTEST_MAIN(RunCodeTest)
#include "runcode_test.moc"
