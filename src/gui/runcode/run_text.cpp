#include "gui/runcode/run_text.hpp"

#include <QLocale>

#include <cstring>
#include <signal.h>

QString withThousands(qint64 value) {
    if (value < 0) return QStringLiteral("-");
    return QLocale(QLocale::English).toString(value);
}

QString signalName(int signal) {
    const char* name = sigabbrev_np(signal);
    return name ? QStringLiteral("SIG") + QString::fromLatin1(name) : QStringLiteral("signal %1").arg(signal);
}

QString statusText(RunState state, Verdict verdict) {
    switch (state) {
    case RunState::Idle: return QStringLiteral("Ready");
    case RunState::Compiling: return QStringLiteral("Compiling…");
    case RunState::Running: return QStringLiteral("Running…");
    case RunState::Terminating: return QStringLiteral("Stopping…");
    case RunState::Unavailable: return QStringLiteral("SHA Runner is not available.");
    case RunState::Done: break;
    }
    switch (verdict) {
    case Verdict::Finished: return QStringLiteral("Finished");
    case Verdict::TimeLimit: return QStringLiteral("Time limit exceeded");
    case Verdict::MemoryLimit: return QStringLiteral("Memory limit exceeded");
    case Verdict::OutputLimit: return QStringLiteral("Output limit exceeded");
    case Verdict::RuntimeError: return QStringLiteral("Runtime error");
    case Verdict::CompileError: return QStringLiteral("Compile error");
    case Verdict::Cancelled: return QStringLiteral("Cancelled");
    case Verdict::CleanupFailed: return QStringLiteral("Cleanup failed");
    case Verdict::RunnerStopped: return QStringLiteral("SHA Runner stopped");
    case Verdict::InputTooLarge: return QStringLiteral("Input too large");
    case Verdict::InternalError: return QStringLiteral("Internal error");
    case Verdict::None: return QStringLiteral("Ready");
    }
    return {};
}

QString statusTone(RunState state, Verdict verdict) {
    if (state == RunState::Idle) return QStringLiteral("ready");
    if (state == RunState::Compiling || state == RunState::Running) return QStringLiteral("running");
    if (state == RunState::Terminating) return QStringLiteral("outline");
    if (state == RunState::Unavailable) return QStringLiteral("runtime_error");
    switch (verdict) {
    case Verdict::Finished: return QStringLiteral("finished");
    case Verdict::CompileError: return QStringLiteral("compile_error");
    case Verdict::TimeLimit:
    case Verdict::OutputLimit:
    case Verdict::MemoryLimit: return QStringLiteral("limit");
    case Verdict::Cancelled: return QStringLiteral("outline");
    case Verdict::None: return QStringLiteral("ready");
    default: return QStringLiteral("runtime_error");
    }
}

QString verdictMessage(const RunOutcome& o) {
    switch (o.verdict) {
    case Verdict::CompileError:
        return QStringLiteral("Compile error. Fix the lines below, then run again.");
    case Verdict::TimeLimit:
        return QStringLiteral("Time limit exceeded. Your program ran longer than %1 ms. "
                              "Check for loops that never end.").arg(withThousands(o.limitMs));
    case Verdict::MemoryLimit:
        return QStringLiteral("Memory limit exceeded. Your program used more than %1 KB. "
                              "Use less memory, then run again.").arg(withThousands(o.limitKb));
    case Verdict::OutputLimit:
        return QStringLiteral("Output limit exceeded. Your program wrote more than 8 MiB, so it was stopped. "
                              "The first part of the output is shown. Print less output, then run again.");
    case Verdict::RuntimeError:
        if (o.signal > 0)
            return QStringLiteral("Runtime error. The program crashed with signal %1 (%2). "
                                  "Check array positions and pointers.").arg(o.signal).arg(signalName(o.signal));
        return QStringLiteral("Runtime error. The program ended with error code %1. "
                              "Check your code, then run again.").arg(o.exitCode);
    case Verdict::InternalError:
        return QStringLiteral("Internal error. The system could not run your program. "
                              "Run again. If it repeats, tell your instructor.");
    case Verdict::RunnerStopped:
        return QStringLiteral("SHA Runner stopped. Restart the app, then try again.");
    case Verdict::Cancelled:
        return QStringLiteral("Run cancelled. Stopped %1 processes.").arg(o.reaped);
    case Verdict::CleanupFailed:
        return QStringLiteral("Could not confirm the program stopped. Restart SHA Runner.");
    case Verdict::InputTooLarge:
        return QStringLiteral("Input is larger than 1 MiB. Use a smaller input.");
    default:
        break;
    }
    if (o.truncated)
        return QStringLiteral("Output stopped at %1 KB. Print less output, then run again.")
            .arg(withThousands(kOutputCapBytes / 1024));
    return {};
}
