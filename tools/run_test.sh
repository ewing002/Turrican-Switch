#!/bin/bash
# Build, then run the game for a few seconds with a scratch data folder (work/run) and show the log's tail.
# Usage: tools/run_test.sh [seconds] [tail lines]   (env passes through: LARECOMP_* debug switches)
set -u
cd "$(dirname "$0")/.."
export PATH="/c/msys64/clang64/bin:/c/msys64/usr/bin:$PATH"
secs=${1:-20}
lines=${2:-60}
[ -n "$LARECOMP_NO_BUILD" ] || make -j"$(nproc)" > work/build.log 2>&1 || { grep -E 'error|Error' work/build.log | head -30; exit 1; }
mkdir -p work/run
export LARECOMP_DATA_ROOT="$(cygpath -m "$PWD/work/run")"
[ -n "${LARECOMP_GAME_LIB:-}" ] && export LARECOMP_GAME_LIB  # (else the exe picks build/turgame_<build id>.dll itself)
export LARECOMP_HIDDEN="${LARECOMP_HIDDEN:-1}"  # (no window on the user's screen; LARECOMP_HIDDEN= to show it)
[ -z "$LARECOMP_HIDDEN" ] && unset LARECOMP_HIDDEN
./build/turrican.exe "$(cygpath -m "${LARECOMP_GAME_ROOT:-$PWD}")" > work/run/stdout.log 2>&1 &
pid=$!
for _ in $(seq "$secs"); do
    kill -0 "$pid" 2>/dev/null || break
    sleep 1
done
if kill -0 "$pid" 2>/dev/null; then
    winpid=$(ps -p "$pid" -o winpid= 2>/dev/null | tr -d ' ')
    [ -n "$winpid" ] && taskkill //F //PID "$winpid" > /dev/null 2>&1
    kill "$pid" 2>/dev/null
    echo "[run_test] stopped after ${secs}s"
else
    echo "[run_test] exited by itself"
fi
tail -n "$lines" work/run/stdout.log
