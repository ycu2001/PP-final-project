#!/bin/bash
# Correctness suite: the pthread router must produce byte-identical output to
# the original sequential router (src_origin) under every configuration, and the
# per-net --check (re-evaluation with the original algorithm) must report 0
# mismatches.  Run from the Pthread/ folder on a compute node:
#   module load pp
#   run -c 12 -- bash tests/run_tests.sh
set -u
ROOT=$(pwd)          # Pthread/
REPO=$(cd .. && pwd)  # repository root (src_origin, testcase)
ORIG=$REPO/bin/serial
PAR=$ROOT/bin/hw4_pthread
GEN=$ROOT/tools/gen_synth.py
for f in "$ORIG" "$PAR" "$GEN"; do
    [ -e "$f" ] || { echo "missing $f (run make in src_origin and src_yang_pthread)"; exit 1; }
done
WORK=$(mktemp -d "${TMPDIR:-/tmp}/zroute_tests.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

echo "host: $(hostname)  cpus: $(nproc)"

# Synthetic cases (name: generator arguments).
declare -A SYN=(
    [syn_congested]="--grid 64 64 --nets 5000 --len 1 30 --dist powerlaw --straight 0.2 --density 0.9 --seed 11"
    [syn_uniform]="--grid 128 128 --nets 20000 --len 1 60 --density 0.5 --seed 12"
    [syn_rect_overflow]="--grid 200 100 --nets 10000 --len 1 80 --dist powerlaw --density 1.2 --seed 13"
    [syn_tiny]="--grid 32 32 --nets 3000 --len 1 3 --straight 0.1 --density 1.0 --seed 14"
    [syn_long]="--grid 200 200 --nets 600 --len 60 150 --density 0.4 --seed 15"
)
CASES=()
for i in 1 2 3 4; do CASES+=("$REPO/testcase/public$i.txt"); done
for name in syn_congested syn_uniform syn_rect_overflow syn_tiny syn_long; do
    # shellcheck disable=SC2086
    python3 "$GEN" ${SYN[$name]} -o "$WORK/$name.txt" 2>/dev/null || { echo "generator failed: $name"; exit 1; }
    CASES+=("$WORK/$name.txt")
done

CONFIGS=(
    "--seq"
    "-t 1"
    "-t 2"
    "-t 6"
    "-t 12"
    "-t 6 --batch 0 --grain 64 --sched static"
    "-t 6 --batch 0 --grain 64 --sched cyclic"
    "-t 6 --batch 0 --grain 64 --sched dynamic --chunk 1"
    "-t 5 --sync barrier --grain 64"
    "-t 6 --batch 4 --grain 64"
    "-t 6 --batch 256"
    "-t 3 --pin"
)

pass=0
fail=0
for input in "${CASES[@]}"; do
    name=$(basename "$input" .txt)
    "$ORIG" "$input" "$WORK/ref.out" > /dev/null || { echo "FAIL $name: original router failed"; fail=$((fail + 1)); continue; }
    for cfg in "${CONFIGS[@]}"; do
        # shellcheck disable=SC2086
        if "$PAR" "$input" "$WORK/par.out" $cfg > /dev/null && cmp -s "$WORK/ref.out" "$WORK/par.out"; then
            pass=$((pass + 1))
        else
            echo "FAIL $name [$cfg]: output differs from src_origin"
            fail=$((fail + 1))
        fi
    done
    # Per-net check with the parallel paths forced on (small grain and window).
    for cfg in "-t 12 --grain 64 --batch 16" "-t 6 --grain 64 --batch 0 --sched dynamic"; do
        # shellcheck disable=SC2086
        line=$("$PAR" "$input" "$WORK/par.out" $cfg --check | grep -F "mismatches")
        if [ "${line##*: }" = "0" ] && cmp -s "$WORK/ref.out" "$WORK/par.out"; then
            pass=$((pass + 1))
        else
            echo "FAIL $name [--check $cfg]: $line"
            fail=$((fail + 1))
        fi
    done
    echo "done $name"
done
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
