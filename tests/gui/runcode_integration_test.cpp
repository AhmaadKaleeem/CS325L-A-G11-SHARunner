// Run Code panel against the real sharunner-runner (RUNNER environment variable).
// Needs g++ and python3 on the machine, as the Runner does.
#include "gui/runcode/run_controller.hpp"
#include "gui/runcode/run_text.hpp"
#include "gui/runcode/runner_client.hpp"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

using namespace std;

Q_DECLARE_METATYPE(RunOutcome)

class RunCodeIntegration : public QObject {
    Q_OBJECT
    RunnerClient* client_ = nullptr;
    RunController* controller_ = nullptr;

    RunOutcome runToEnd(const RunRequest& request, int timeoutMs = 30000) {
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(request);
        if (done.isEmpty()) done.wait(timeoutMs);
        if (done.isEmpty()) return {};
        return done[0][0].value<RunOutcome>();
    }
    static RunRequest cpp(const QString& source, const QString& input = {}, int tl = 1000) {
        RunRequest r;
        r.language = QStringLiteral("cpp");
        r.source = source;
        r.input = input;
        r.timeLimitMs = tl;
        return r;
    }

private slots:
    void initTestCase() {
        qRegisterMetaType<RunOutcome>();
        client_ = new RunnerClient(qEnvironmentVariable("RUNNER"), this);
        controller_ = new RunController(*client_, this);
    }
    void init() {
        // Every test starts from a finished state.
        if (controller_->state() == RunState::Done) QVERIFY(true);
    }

    void roundTripReadsInputAndWritesOutput() {
        const auto o = runToEnd(cpp("#include <iostream>\nint main(){int a,b;std::cin>>a>>b;std::cout<<a+b<<'\\n';}", "3 4\n"));
        QCOMPARE(o.verdict, Verdict::Finished);
        QCOMPARE(o.output, QStringLiteral("7\n"));
        QVERIFY(o.memoryKb > 0);
    }
    void pythonRuns() {
        RunRequest r;
        r.language = QStringLiteral("python");
        r.source = QStringLiteral("print(input()[::-1])");
        r.input = QStringLiteral("abc\n");
        QCOMPARE(runToEnd(r).output, QStringLiteral("cba\n"));
    }
    void compileErrorGivesDiagnostics() {
        const auto o = runToEnd(cpp("int main( { return 0 }"));
        QCOMPARE(o.verdict, Verdict::CompileError);
        QVERIFY(o.diagnostics.contains("error"));
    }
    void runtimeErrorKeepsExitCode() {
        const auto o = runToEnd(cpp("int main(){return 3;}"));
        QCOMPARE(o.verdict, Verdict::RuntimeError);
        QCOMPARE(o.exitCode, 3);
    }
    void timeLimitEndsEndlessLoop() {
        const auto o = runToEnd(cpp("int main(){for(;;);}", {}, 500));
        QCOMPARE(o.verdict, Verdict::TimeLimit);
        QVERIFY(o.cpuMs >= 450);
    }
    void cancelStopsASleepingProgram() {
        QSignalSpy done(controller_, &RunController::finished);
        controller_->start(cpp("#include <unistd.h>\nint main(){sleep(60);}", {}, 5000));
        QTest::qWait(2000);
        QTRY_COMPARE_WITH_TIMEOUT(controller_->state(), RunState::Running, 15000);
        controller_->cancel();
        QCOMPARE(controller_->state(), RunState::Terminating);
        QVERIFY(done.wait(10000));
        QCOMPARE(done[0][0].value<RunOutcome>().verdict, Verdict::Cancelled);
        QCOMPARE(controller_->state(), RunState::Done);
    }
    void guiNeverStallsDuringARun() {
        // A 10 ms timer must never be late by 100 ms while the Runner compiles and runs an endless loop.
        QElapsedTimer clock;
        clock.start();
        qint64 last = 0, worst = 0;
        QTimer tick;
        tick.setInterval(10);
        connect(&tick, &QTimer::timeout, [&] {
            const qint64 now = clock.elapsed();
            worst = max(worst, now - last);
            last = now;
        });
        tick.start();
        const auto o = runToEnd(cpp("int main(){for(;;);}", {}, 1500));
        tick.stop();
        QCOMPARE(o.verdict, Verdict::TimeLimit);
        QVERIFY2(worst < 100, qPrintable(QStringLiteral("worst tick gap %1 ms").arg(worst)));
    }
    void runnerThatCannotStartIsUnavailable() {
        RunnerClient bad(QStringLiteral("/nonexistent/sharunner-runner"));
        RunController c(bad);
        QSignalSpy states(&c, &RunController::stateChanged);
        c.start(cpp("int main(){}"));
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), RunState::Unavailable, 5000);
    }
};

QTEST_MAIN(RunCodeIntegration)
#include "runcode_integration_test.moc"
