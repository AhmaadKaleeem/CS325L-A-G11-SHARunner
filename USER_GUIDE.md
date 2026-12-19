# SHA Runner user guide

This guide shows how to build SHA Runner, start it, and use each tab. SHA Runner runs on Linux. On Windows, use WSL with Ubuntu and a graphical session (WSLg).

## 1. Install the tools

Install these packages on Ubuntu:

```sh
sudo apt install build-essential cmake python3 qt6-base-dev
```

## 2. Build

Run the commands from the repository root.

```sh
cmake -S . -B build
cmake --build build -j4
```

The build makes these programs in `build/`:

| Program | Use |
|---|---|
| `sharunner-gui` | The desktop app. It starts the three services. |
| `sharunner-runner` | Compiler and Runner service |
| `sharunner-checker` | Checker and Test Manager service |
| `sharunner-contest` | Contest and Scoreboard service |
| `sharunner-runcode` | The Run Code panel as a stand-alone window |

Qt Creator users can open `app/sharunner-gui.pro` to build the desktop app alone. Build the services with CMake first.

## 3. Start the app

```sh
./build/sharunner-gui ./module2-242790/checker/problems
```

The argument is a folder of problems. The folder must be writable. The app starts the three services and shows their state. Close the window to stop all services.

Do not start two copies of the app at the same time. Both copies use `/tmp/sharunner/`.

## 4. The tabs

The window has three tabs: **Contest**, **Problems & Tests** and **Run Code**. The **Theme** box at the top right sets Auto, Light or Dark.

### Run Code

Use this tab to try a program without a contest.

1. Select C, C++ or Python.
2. Type or paste the source code in the editor.
3. Type the program input in **Input**.
4. Select **Run** or press Ctrl+Enter.
5. Read the result in **Output**. The panel shows the status, CPU time in ms and peak memory in KB.
6. A compile error appears under the editor. Select a message to move the cursor to that line.
7. Select **Cancel** to stop a compile or a run. Cancel works in every state.

The window stays responsive while the program runs.

### Problems & Tests

Use this tab to read and edit problems.

1. Select a problem on the left to read its statement, constraints and examples.
2. Select **New Problem** to add one. Enter a key, a title and a statement. Use letters, digits, dots, underscores or hyphens in the key.
3. Open **Tests**. Add the input and the expected output of each test. Put the sample tests first.
4. Open **Solution** to add an optional guide.
5. Select **Save**. The Checker loads the problem on its first submission.

### Contest

Use this tab to run a contest.

**Set the length.** Wait for the clock to show **Running**. Select **Contest Length**. Enter minutes, or add 5, 15 or 30 minutes. Select **Apply**.

**Submit a solution.**

1. Open **Code** and select a problem.
2. Enter a team name. Use at most 64 letters, digits, dots, underscores or hyphens.
3. Select C, C++ or Python.
4. Type the solution, or select **Open File**.
5. Select **Submit**.
6. Open **Submissions** to see the verdict.

**Cancel a submission.** Select a queued or running row in **Submissions**. Select **Cancel Submission**. The Runner stops the program and every process it started. The row shows Cancelled and the number of cleaned processes. A cancelled submission never scores.

**Read the standings.** Open **Standings**. Teams rank by problems solved, then by penalty time. A green cell shows the solve time in minutes. A red cell shows wrong attempts.

**Read the charts.** Open **Charts** for verdict counts and solves over time.

## 5. Verdicts

| Verdict | Meaning |
|---|---|
| AC | The output matches the expected output. |
| WA | The output differs from the expected output. |
| TLE | The program used more time than the limit. |
| MLE | The program used more memory than the limit. |
| RE | The program crashed or returned a nonzero exit code. |
| CE | The program did not compile. |
| IE | The judge failed. This is not a program error and does not score. |

Late, Cancelled and Interrupted submissions show their own state and never score.

## 6. Run the tests

```sh
ctest --test-dir build --output-on-failure
```

Stop any running app first. Some tests use `/tmp/sharunner/`.

## 7. Run the experiments

Each folder has its own `README.md` with the exact commands.

| Folder | Experiment |
|---|---|
| `graphs/exp01` | Two-slot scheduling in the Runner |
| `graphs/exp02` | FIFO against LRU replacement in the test-data cache |
| `graphs/exp03` | Contest priority with aging against shortest job first |
| `extra-feature/exp04` | Cleanup time of Cancel and Clean Kill |

## 8. xv6

The folder `xv6/` holds xv6-riscv with three new system calls. The folder `patches/` holds one patch for each member and a combined patch. See [xv6/README.md](xv6/README.md) for the build and test steps.

## 9. Fix common problems

| Problem | Fix |
|---|---|
| The window does not open on WSL | Run `wsl --update` in Windows. The app needs WSLg. |
| A service stops and the app shows an error | Close the app. Delete `/tmp/sharunner/`. Start the app again. |
| Tests fail with a busy FIFO | Close all copies of the app, then run the tests again. |
| `cmake` cannot find Qt | Install `qt6-base-dev`. Builds without Qt make the services only. |
