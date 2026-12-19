# Use the Contest tab

Start `sharunner-gui` with the path to a writable problems directory. The bundled directory is `checker/problems`.

## Set the contest time

Wait for the clock to show **Running**. Select **Contest length**. Enter minutes or add 5, 15 or 30 minutes.
Select **Apply**. If the new length is at or below elapsed time, the contest ends.
Extend the length beyond elapsed time to reopen submissions. Existing submissions keep their original time.

## Submit a solution

1. Select a problem. Read its statement in the preview.
2. Enter a team name or select a previous team. Use at most 64 letters, digits, dots, underscores or hyphens.
3. Select C, C++ or Python. Enter source code or select **Open file…** to load it.
4. Select **Submit**. Check **Submissions** for the verdict and cleanup status.
5. Select a queued or running row, then select **Cancel selected** to stop it.

Open **Standings** to view each team's rank, solved count and penalty. Green cells show solve time in minutes.
Red cells show wrong attempts. New problem columns appear at the end.

## Read the charts

Open **Charts** to see verdict counts and cumulative solves for the current contest.
Verdict counts include each judged submission. Queued, late, cancelled and interrupted entries stay outside the counts.
Solves over time uses the contest minute recorded by the scorer. Each solved team and problem pair contributes once.

## Add a problem

Open **Problems** and select **New problem…**. Enter a unique key, title and statement.
Use letters, digits, dots, underscores or hyphens in the key. Start with a character other than a dot.

Add each test's input and expected output. Set the number of sample tests.
The first tests, in order, are the samples. Select **Save**.
The app publishes the complete problem folder in one operation. Checker loads it on its first submission.
