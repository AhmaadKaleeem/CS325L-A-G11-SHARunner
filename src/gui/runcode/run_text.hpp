#pragma once
#include "gui/runcode/run_types.hpp"

#include <QString>

// All user-visible words of the Run Code panel live in run_text.cpp.
QString statusText(RunState state, Verdict verdict);
// One or two sentences that say what happened and what to do next. Empty when nothing needs saying.
QString verdictMessage(const RunOutcome& outcome);
// A short word for the status pill colour: ready, running, finished, compile_error, runtime_error, limit, outline.
QString statusTone(RunState state, Verdict verdict);
// 1234567 becomes "1,234,567". A negative value becomes "-".
QString withThousands(qint64 value);
QString signalName(int signal);
