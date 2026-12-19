# Run Code panel design (M7)

**Status:** Built. Sherbaz (Qt shell) and Haris (Checker) agreed on the open protocol items. Ahmad owns the panel. Three reviewers wrote this: a visual director, a Qt engineer and a UX reviewer.

The panel runs one custom program and shows the result. It uses the Runner pipe frames `CUSTOM`, `CANCEL`, `CUSTOM_RESULT`, `CUSTOM_CE` and `CLEANUP`. See the [IPC protocol](ipc-protocol.md). It never sees the judged-path frames `SUB`, `RUN`, `COMPILED` or `RES`.

## Acceptance (R7)

- The panel shows language, source, input, compile errors, output, CPU time, peak memory, status and cancel.
- The GUI never blocks during a run.
- Cancel works in every state, including compile.

## Layout

The window is 1100×700. The editor takes 62% of the width. Input and Output share the right column.

```
+--------------------------------------------------------------+
| [C++17 v] [> Run  Ctrl+Enter] [x Cancel]                     |
+------------------------------------+-------------------------+
| main.cpp                           | Input                   |
|  1 #include <iostream>             | 3 4                     |
|  2 int main() {                    +-------------------------+
|  3   ...                           | Output [*Running]       |
|                                    | CPU time 412 ms         |
+------------------------------------+ Peak memory 2,048 KB    |
| Compile errors  2                  | 7                       |
| main.cpp:4:5 expected ';'          |                         |
+------------------------------------+-------------------------+
```

- The compile-error strip opens under the editor after a compile error. A click on a message moves the caret to that line.
- At 700 px wide, the editor takes the full width. Input and Output sit side by side below it. The status pill moves to the toolbar.
- Languages: C, C++ and Python only. The Runner accepts only `c`, `cpp` and `python`.

## Colour

The base is #C8F752 (HSB 77/67/97). Golden-ratio math makes the four core colours.

| Role | Value | Rule |
|---|---|---|
| Main | #C8F752 | Hue 77, base |
| Accent | #F150F2 | Hue (77 − 137.5 + 360) mod 360 = 299.5, brightness 95 |
| Light | #C0CF9A, #E5F7B8 | Saturation × 0.382 |
| Dark | #4D5E1F | Brightness × 0.382 |

Contrast limits of the core colours: Accent on Dark is 2.43. Accent on #E5F7B8 is 2.57. Main on #E5F7B8 is 1.09. So:

- **Accent is a fill, never text.** Use it for the running dot, the dark Running pill, focus rings, text selection and the hover underline on a compile message.
- **Main is a fill in light theme.** The Run button uses a #4D5E1F border there.
- **Derived values.** Neutrals keep hue 77 and step by 0.382 or 0.618 on saturation and brightness. The light focus ring is #953196, which is accent brightness × 0.618.

### Tokens

| Token | Light | Dark |
|---|---|---|
| `bg` (window) | #F0F7DF | #151611 |
| `surface` (toolbar, headers) | #E5F7B8 | #22241B |
| `editor_bg` | #FAFCF3 | #0D0E0A |
| `text` | #1D240C | #F0F7DF |
| `text_muted` | #4D5E1F | #8E9972 |
| `border` (controls) | #6C7557 | #6C7557 |
| `divider` (decoration) | #C0CF9A | #363A2B |
| `focus_ring` (2 px) | #953196 | #F150F2 |
| `selection` | #F7B8F7 | #5E1F5E |
| `primary` (Run) | fill #C8F752, ink #1D240C | fill #C8F752, ink #1D240C |
| `danger` (Cancel) | fill #5E1F3D, label #FAFCF3 | fill #F7529F, ink #240C17 |

Text on its surface is at least 4.5:1 in both themes. The measured text pairs run from 5.2 to 17.6. Control borders are 3:1 or better in light and 3.2 or better in dark.

### Status pills

Each pill has a label and an icon. No state uses colour alone.

| Status | Light (fill, label #FAFCF3) | Dark (fill / ink) |
|---|---|---|
| Ready, Compiling | #5C5E55 and #271F5E | #C9CFBA / #1D240C and #A499F7 / #0F0C24 |
| Running | #5E1F5E | #F150F2 / #240C24 |
| Finished | #4D5E1F | #C8F752 / #1D240C |
| Compile error | #5E391F | #F79552 / #24160C |
| Runtime error, Internal error | #5E1F3D | #F7529F / #240C17 |
| Time limit, Memory limit | #1F4F5E | #52CFF7 / #0C1E24 |
| Terminating, Cancelled | Outline: border #6C7557, label #4D5E1F | Outline: border #6C7557, label #8E9972 |

Decisions this document adds: Internal error shares the Runtime error colour. Terminating shares the Cancelled outline.

## Type and spacing

- UI font: the system font. Sizes: 12 px (labels, line numbers), 13 px (body, controls), 15 px semibold (headings).
- Code font: the system fixed font at 13 px, 20 px line height. Use it for the editor, input, output, compiler messages and the time and memory values.
- Spacing steps: 4, 8, 12, 20 and 32 px. Toolbar height is 44 px. Control height is 28 px. Control radius is 4 px.

## Motion

Two cues only. Both turn off when the OS asks for reduced motion.

1. The Running dot pulses between 100% and 38.2% opacity every 1000 ms.
2. On cancel, the button label changes to "Stopping…" at once. Its fill crossfades over 150 ms.

## Metrics and text

- Time is **CPU time** in ms. The Runner decides time-limit verdicts from CPU time, so "Time" alone reads as wall time. See [process management](process-management.md).
- Memory is peak memory in KB with thousands separators.
- Before and during a run, both show "-". The panel shows final values only.
- A time-limit result reads "1,003 ms of 1,000 ms limit". A memory-limit result reads "65,700 KB of 65,536 KB limit".
- Output is not streamed. The status shows "Compiling…", then "Running…" after `CUSTOM_COMPILED`, until the result arrives.

### States

| State | Status text | Enabled controls | Output area |
|---|---|---|---|
| Idle | Ready | Language, source, input, Run (off when source is empty) | "No output yet. Run your code to see the result here." |
| Compiling | Compiling… | Cancel | Empty |
| Running | Running… | Cancel | Empty |
| Terminating | Stopping… | None (Cancel shows "Stopping…") | Empty |
| Finished (exit 0) | Finished | Run | Output and metrics |
| Time limit exceeded | Time limit exceeded | Run | Output and metrics |
| Memory limit exceeded | Memory limit exceeded | Run | Output and metrics |
| Output limit exceeded | Output limit exceeded | Run | First part of the output and metrics |
| Runtime error | Runtime error | Run | Output and metrics |
| Compile error | Compile error | Run | Errors in the strip. Metrics "-" |
| Cancelled | Cancelled | Run | Metrics "-" |
| Internal error | Internal error | Run | Empty |
| Runner unavailable | SHA Runner is not available. | Source only | Empty |

Custom runs have no Accepted or Wrong Answer verdict. The status "Finished" replaces "Accepted".

### Strings

- Buttons: "Run code", "Cancel run", "Stopping…".
- Labels: "Language", "Source code", "Input", "Compile errors", "Program output", "CPU time (ms)", "Peak memory (KB)", "Status".
- Placeholders: "Type your program here." and "Type what your program reads. Leave empty if none."
- Compile error: "Compile error. Fix the lines below, then run again."
- Time limit: "Time limit exceeded. Your program ran longer than {limit} ms. Check for loops that never end."
- Memory limit: "Memory limit exceeded. Your program used more than {limit} KB. Use less memory, then run again."
- Runtime error: "Runtime error. The program crashed with signal {n} ({NAME}). Check array positions and pointers." For a non-zero exit: "Runtime error. The program ended with error code {n}. Check your code, then run again."
- Internal error: "Internal error. The system could not run your program. Run again. If it repeats, tell your instructor."
- Runner stopped: "SHA Runner stopped. Restart the app, then try again."
- Cancelled: "Run cancelled. Stopped {reaped} processes."
- Cleanup failed: "Could not confirm the program stopped. Restart SHA Runner."
- Cancel with nothing running: "This run already ended."
- Output cut: "Output stopped at {n} KB. Print less output, then run again."
- Output limit: "Output limit exceeded. Your program wrote more than 8 MiB, so it was stopped. The first part of the output is shown. Print less output, then run again."

## Qt structure

One `.hpp` and one `.cpp` per class, in `src/gui/runcode/`. Use `std::` in headers.

| Class | Job |
|---|---|
| `RunCodePanel` | The view. It emits `runRequested` and `cancelRequested`. |
| `RunController` | The state machine. It keeps one run id and drops events with other ids. The first terminal event for an id wins. |
| `RunnerClient` | Wraps `QProcess`. It splits frames on LF with a 4096-byte limit. |
| `RunnerLink` | One interface. `RunnerClient` and the test `FakeLink` implement it. |
| `CodeEditor`, `SyntaxHighlighter` | `QPlainTextEdit` with line numbers. Rules for C, C++ and Python. |
| `Theme` | One QSS template. Tokens above fill it. |

- **No worker thread.** `QProcess` signals carry the control frames. Output is a file. The panel reads at most 256 KiB after `CUSTOM_RESULT`.
- **Cancel.** Send `CANCEL`. Show Stopping. Stay there until `CLEANUP` reports Cleaned or Failed.
- **Runner crash.** Show the Runner-stopped message. Start the Runner again on the next Run.
- **Shutdown.** The shell calls `RunController::shutdown()`. Never call `waitForFinished` on the GUI thread.
- **Theme.** Follow `QStyleHints::colorScheme()`. Keep a manual Auto, Light, Dark choice in `QSettings`. Qt 6.10.2 is installed in WSL, so no version guard is needed. Set a matching `QPalette` for native dialogs.
- **Keyboard.** Ctrl+Enter or F5 runs. Esc cancels when focus is outside the editor. Tab order: language, editor, input, Run, Cancel, output. The Tab key inserts four spaces inside the editor. Every control has an accessible name. The status text always says the state word.

## Tests

- **Unit, headless** (`QT_QPA_PLATFORM=offscreen`, with `FakeRunner`): every event order, stale ids, the frame splitter, the output cap, the highlighter, token substitution with no `{{` left, and the enabled state of every control.
- **Integration, real `sharunner-runner`:** echo round trip, compile error, TLE then cleanup, cancel of a fork tree with the reaped count, and Runner kill.
- **No-block test:** run an endless loop. A 10 ms timer must never be late by 100 ms or more.

## Agreed with the owners

Ahmad reports that Sherbaz and Haris agreed on 18 December 2026 to these items. Record the written confirmation in the decision register.

1. A `CUSTOM_COMPILED` event from the Runner, so the panel can show Compiling and Running as separate states.
2. The output cap of 256 KiB and the input cap of 1 MiB.

The Runner sends `CUSTOM_COMPILED` and the panel uses it. See "Custom run status" in `docs/ipc-protocol.md`.

## Open items for the owners

1. The panel treats "Finished" as the custom-run success. No Accepted verdict exists for custom runs.
2. Window close during a run asks "Stop the run and close?". Sherbaz owns coordinated shutdown. See DEC-14.
3. Run enables only after the Runner reports READY after a restart.

## Built state

- Code: `src/gui/runcode/`. Targets: `runcode` (library), `sharunner-runcode` (stand-alone window), `runcode_test` and `runcode_integration_test`. CMake builds them only when Qt 6 Widgets is found.
- **Compiling and Running.** The panel shows "Compiling…" from the click. It shows "Running…" when `CUSTOM_COMPILED` arrives. A compile error ends the run from Compiling with `CUSTOM_CE`. Cancel works in both states.
- The Runner now implements `CUSTOM`. The panel removes `stage/<id>/` and `run/<id>/` after it reads the result.
- **Output limit.** The panel shows the first 256 KiB of the output. The Runner stops a custom program that writes more than 8 MiB and reports `OLE`. The panel then shows "Output limit exceeded" and the first 256 KiB of the output.
- Reduced motion: set `SHARUNNER_REDUCED_MOTION=1` to stop the running-dot pulse.
