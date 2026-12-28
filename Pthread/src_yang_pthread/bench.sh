#!/bin/bash
# Benchmark the pthread router against the original src_origin router.
# Run on a compute node from the Pthread/ folder, e.g.
#   module load pp
#   run -c 12 -- bash src_yang_pthread/bench.sh public4 "-t 1" "-t 2" "-t 4" "-t 8" "-t 12"
# Each configuration is run REPEAT times; the median of each metric is printed.
# The special configuration "orig" runs the original sequential ../bin/serial.
set -u
CASE=$1
shift
REPEAT=${REPEAT:-3}
IN=../testcase/$CASE.txt
REF=output/orig_$CASE.out
# Outputs go to node-local storage (the home quota is small); only compared.
OUTDIR=$(mktemp -d "${TMPDIR:-/tmp}/zbench.XXXXXX")
trap 'rm -rf "$OUTDIR"' EXIT

median() { sort -g | awk '{a[NR]=$1} END{print (NR%2)? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}'; }
metric() { # file label -> value in ms
    grep -F "$2" "$1" | head -1 | sed -E 's/.*: ([0-9.]+) ms.*/\1/'
}

printf "%-40s %10s %10s %10s %10s %10s  %s\n" "config($CASE)" "Zeval" "initialZ" "Zreroute" "routing" "total" "output"
for cfg in "$@"; do
    zs=(); is=(); rs=(); ts=(); to=(); same=identical
    for ((r = 0; r < REPEAT; r++)); do
        log=$OUTDIR/log
        out=$OUTDIR/$CASE.out
        if [ "$cfg" = orig ]; then
            ../bin/serial "$IN" "$out" > "$log"
            zs+=(NA)
        else
            # shellcheck disable=SC2086
            ./bin/hw4_pthread "$IN" "$out" $cfg > "$log"
            zs+=("$(grep -F '[Z-eval] nets' "$log" | sed -E 's/.*time=([0-9.]+) ms.*/\1/')")
        fi
        is+=("$(metric "$log" 'Initial Z-shape routing')")
        rs+=("$(metric "$log" 'Z-shape routing total')")
        ts+=("$(metric "$log" 'Routing total')")
        to+=("$(metric "$log" 'Total execution')")
        if [ -f "$REF" ] && ! cmp -s "$REF" "$out"; then same=DIFFERENT; fi
        rm -f "$log" "$out"
    done
    z=NA
    [ "${zs[0]}" != NA ] && z=$(printf "%s\n" "${zs[@]}" | median)
    printf "%-40s %10s %10s %10s %10s %10s  %s\n" "$cfg" "$z" \
        "$(printf "%s\n" "${is[@]}" | median)" "$(printf "%s\n" "${rs[@]}" | median)" \
        "$(printf "%s\n" "${ts[@]}" | median)" "$(printf "%s\n" "${to[@]}" | median)" "$same"
done
