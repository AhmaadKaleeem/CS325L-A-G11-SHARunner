#!/usr/bin/env bash
# Quality gate for the Runner. Run in WSL or Linux before a merge.
#   scripts/quality-gate.sh            plain build, sanitizer builds and a short soak
#   SOAK_RUNS=100 scripts/quality-gate.sh   longer soak
# Each stage builds in its own folder under $GATE_DIR (default ~/sha-gate).
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
gate=${GATE_DIR:-$HOME/sha-gate}
soak_runs=${SOAK_RUNS:-20}
ulimit -n 1024

stage() {  # name, cmake flags...
    local name=$1; shift
    cmake -S "$root" -B "$gate/$name" "$@" >/dev/null
    cmake --build "$gate/$name" -j"$(nproc)" 2>&1 | grep -E "error|warning" || true
}

echo "== plain build, all fast tests"
stage plain -DCMAKE_BUILD_TYPE=Debug
(cd "$gate/plain" && ctest -LE slow --output-on-failure)

echo "== AddressSanitizer + UndefinedBehaviorSanitizer (also finds leaks)"
stage asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined"
# Leak detection forks at exit. A jailed helper cannot fork after its jail init has exited,
# so leaks are checked on the unit tests only. The soak stage checks process and fd leaks.
(cd "$gate/asan" && ASAN_OPTIONS=detect_leaks=1 ctest -R "^(execute|prepare|signals|resource_monitor)$" --output-on-failure)
(cd "$gate/asan" && ASAN_OPTIONS=detect_leaks=0 ctest -R "^runner_" -LE slow --output-on-failure)

echo "== ThreadSanitizer"
stage tsan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=thread -fno-omit-frame-pointer"
(cd "$gate/tsan" && ctest -R "runner_slots|runner_ipc|runner_custom|resource_monitor" --output-on-failure)

echo "== slow tests (1100-frame burst)"
(cd "$gate/plain" && ctest -L slow --output-on-failure)

echo "== soak: $soak_runs runs of the process and slot tests, fail on any flake or leftover"
for run in $(seq "$soak_runs"); do
    (cd "$gate/plain" && ctest -R "runner_slots|runner_ipc|runner_custom|runner_isolation|runner_limits" --output-on-failure >/dev/null) \
        || { echo "soak run $run failed"; exit 1; }
    if pgrep -f sharunner-runner >/dev/null; then echo "soak run $run left a Runner process"; exit 1; fi
done
echo "GATE PASSED"
