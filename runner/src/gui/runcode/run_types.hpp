#pragma once
#include <QString>

// What the panel knows about a custom run. See docs/run-code-panel.md.
enum class RunState { Idle, Compiling, Running, Terminating, Done, Unavailable };

enum class Verdict {
    None, Finished, TimeLimit, MemoryLimit, RuntimeError, CompileError, InternalError,
    Cancelled, CleanupFailed, RunnerStopped, InputTooLarge, OutputLimit
};

struct RunRequest {
    QString language;  // c, cpp or python
    QString source;
    QString input;
    int timeLimitMs = 1000;
    int memoryLimitKb = 262144;
};

struct RunOutcome {
    Verdict verdict = Verdict::None;
    QString output;       // program output, capped
    QString diagnostics;  // compiler messages, capped
    qint64 outputBytes = 0;
    bool truncated = false;
    int cpuMs = -1;       // -1: no value
    qint64 memoryKb = -1;
    int exitCode = 0;
    int signal = 0;
    int reaped = 0;
    int limitMs = 0;
    qint64 limitKb = 0;
};

constexpr qint64 kOutputCapBytes = 256 * 1024;
constexpr qint64 kInputCapBytes = 1024 * 1024;
