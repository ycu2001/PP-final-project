#!/bin/bash
# Exploratory run on the ISPD08-derived cases: timings, correctness, memory.
cd "$(dirname "$0")/../.." || exit 1
B=bin; T=../testcase; W=${TMPDIR:-/tmp}/ispd08_$$; mkdir -p $W
echo "host=$(hostname) $(date)"; free -g | head -2
run() { # label, timeout, cmd...
  local lab=$1 to=$2; shift 2
  echo "### $lab"
  timeout $to python3 results/ispd08/timeit.py "$@" 2>&1 \
    | grep -E "Pre-routing|Checksum|Check\]|Z-eval\] nets|Speculative|overflow|Total|time\]|rror|Killed" | grep -v cumulative
  echo "exit=${PIPESTATUS[0]}"
}
for c in ispd08_newblue5_z16 ispd08_newblue7_z16 ispd08_newblue5 ispd08_newblue7; do
  in=$T/$c.txt
  run "$c pre t1(--seq)" 600 $B/hw4_pthread $in /dev/null --seq --pre-only --no-output
  run "$c pre t6"        600 $B/hw4_pthread $in /dev/null -t 6 --pre-only --no-output
  run "$c pre t12"       600 $B/hw4_pthread $in /dev/null -t 12 --pre-only --no-output
  run "$c pre t6 --check" 600 $B/hw4_pthread $in /dev/null -t 6 --pre-only --no-output --check
done
# Full flow (original vs pthread) only on the small cases first; byte compare outputs.
for c in ispd08_newblue5_z16 ispd08_newblue7_z16; do
  in=$T/$c.txt
  run "$c FULL original" 400 ../bin/serial $in $W/$c.orig
  run "$c FULL pthread t6" 400 $B/hw4_pthread $in $W/$c.pt -t 6
  cmp $W/$c.orig $W/$c.pt && echo "[cmp] $c IDENTICAL" || echo "[cmp] $c DIFFER"
  ls -la $W/$c.orig $W/$c.pt; rm -f $W/$c.orig $W/$c.pt
done
rm -rf $W; echo "done $(date)"
