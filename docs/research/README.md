# Can a few reruns make time-limit verdicts fairer?

SHA Runner measures CPU time. Waiting for a turn on the CPU does not use CPU time. First test whether sharing hardware changes measured CPU time enough to flip a verdict. Track wall-clock timeouts separately.

**Our proposed contribution** is a way to choose which runs deserve a second look. Combine how close a run came to the limit with signs of interference, such as competing jobs and resource pressure. Give priority to runs where another measurement is most likely to correct a verdict.

## How we could test it

Suppose we can afford 10 extra runs per 100 submissions. Would our picks correct more mistakes than spending those same 10 runs on random submissions, timeouts alone or the closest finishes?

Use repeated runs on a quiet machine as a reference. Report unstable reference cases separately. Count both false timeouts and missed timeouts before and after rejudging, and report the extra CPU time. A useful result would be fewer total disagreements than the strongest equal-budget alternative.

This is an optional hypothesis. Novelty and performance remain unverified. The required [roadmap](../roadmap.md) includes the separate cancellation experiment (EXP-04).

## Other comparisons and research notes

- Additional comparisons include a single run, repeating every run, rerunning alone and instruction counting. Report their costs separately.
- Compare process-tree cleanup reliability across ordinary process groups and additional Linux mechanisms, subject to separate approval. Keep this separate from the required group experiment.
- For an optional benchmark, record execution identity, toolchain and program revision, queue/dispatch/start/end times, CPU and wall duration, max RSS, exit and termination reason, context switches, concurrent jobs and resource pressure, plus workload settings and machine revision. Keep this instrumentation outside the functional judge path.
- Reading leads from the scope notes: Mareš (2011), Merry (2010), Mareš and Blackham (2012), Watanobe (2022), a cloud-native online-judge article (2022), Dietrich and Kostka (2025), Lukachik (2026), Reliable Benchmarking and Linux cgroup v2 documentation. Bibliographic details require verification before citation.
