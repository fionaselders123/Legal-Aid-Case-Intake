#!/usr/bin/env bash
# run_bench.sh - benchmark baseline vs optimized across input sizes.
#
# Usage:  ./run_bench.sh [COUNTRY] [INCOME_THRESHOLD] [RUNS]
#   COUNTRY            default Mexico
#   INCOME_THRESHOLD   default 30000
#   RUNS               timed query runs inside each program, default 11
# Environment:
#   SIZES     record counts to test     (default "100000 500000 1000000 2000000 4000000")
#   REPEATS   whole-program repeats     (default 3)
#   SEED      data generator seed       (default 42)
#   CFLAGS    compiler flags            (default "-Wall -O2")
#
# For every size each program is run REPEATS times; each run reports the median of
# RUNS timed queries (after one discarded warm-up). The table shows the median of
# those REPEATS medians. Query time is measured separately from file loading.
# Results are also written to results/benchmark_thr<THRESHOLD>.csv.
set -euo pipefail
cd "$(dirname "$0")"

COUNTRY="${1:-Mexico}"
THRESHOLD="${2:-30000}"
RUNS="${3:-11}"
SIZES="${SIZES:-100000 500000 1000000 2000000 4000000}"
REPEATS="${REPEATS:-3}"
SEED="${SEED:-42}"
CFLAGS="${CFLAGS:--Wall -O2}"

mkdir -p build data results
gcc $CFLAGS gen_data.c -o build/gen_data
gcc $CFLAGS baseline.c -o build/baseline
gcc $CFLAGS optimized.c -o build/optimized

# median of the numbers on stdin
median() { sort -n | awk '{ v[NR] = $1 } END { if (NR % 2) print v[(NR + 1) / 2]; else print (v[NR / 2] + v[NR / 2 + 1]) / 2 }'; }

# metric PROGRAM FILE KEY: runs the program REPEATS times, prints the median of KEY
metric() {
    local prog=$1 file=$2 key=$3
    for _ in $(seq "$REPEATS"); do
        "./build/$prog" "$file" "$COUNTRY" "$THRESHOLD" "$RUNS" 2>&1 > /dev/null | sed -n "s/^$key=//p"
    done | median
}

OUT="results/benchmark_thr${THRESHOLD}.csv"
echo "records,baseline_ms,optimized_ms,speedup,baseline_min_ms,optimized_min_ms,baseline_load_ms,optimized_load_ms,baseline_allocs,optimized_allocs,output" > "$OUT"
printf "%-10s %-13s %-13s %-9s %-12s %-12s %s\n" records baseline_ms optimized_ms speedup allocs_base allocs_opt output

for n in $SIZES; do
    csv="data/cases_${n}.csv"
    [ -f "$csv" ] || ./build/gen_data "$n" "$SEED" > "$csv"

    ./build/baseline  "$csv" "$COUNTRY" "$THRESHOLD" 1 > results/.out_base.txt 2> /dev/null
    ./build/optimized "$csv" "$COUNTRY" "$THRESHOLD" 1 > results/.out_opt.txt  2> /dev/null
    if cmp -s results/.out_base.txt results/.out_opt.txt; then verdict=MATCH; else verdict=MISMATCH; fi
    rm -f results/.out_base.txt results/.out_opt.txt

    b=$(metric baseline "$csv" query_median_ms);   o=$(metric optimized "$csv" query_median_ms)
    bmin=$(metric baseline "$csv" query_min_ms);   omin=$(metric optimized "$csv" query_min_ms)
    bl=$(metric baseline "$csv" load_ms);          ol=$(metric optimized "$csv" load_ms)
    ab=$(metric baseline "$csv" heap_allocations_during_load)
    ao=$(metric optimized "$csv" heap_allocations_during_load)
    speed=$(awk -v b="$b" -v o="$o" 'BEGIN { printf "%.1f", (o > 0) ? b / o : 0 }')

    printf "%-10s %-13s %-13s %-9s %-12s %-12s %s\n" "$n" "$b" "$o" "${speed}x" "$ab" "$ao" "$verdict"
    echo "$n,$b,$o,$speed,$bmin,$omin,$bl,$ol,$ab,$ao,$verdict" >> "$OUT"
done
echo "Wrote $OUT"
