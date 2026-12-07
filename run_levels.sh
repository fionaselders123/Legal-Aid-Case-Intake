#!/usr/bin/env bash
# run_levels.sh - compare compiler optimization levels (-O0, -O2, -O3).
#
# Usage:  ./run_levels.sh [COUNTRY] [INCOME_THRESHOLD] [RUNS]
# Environment:  SIZE (default 4000000), REPEATS (default 5), SEED (default 42)
#
# Builds optimized.c and baseline.c at each level (build/optimized_O0, _O2, _O3 ...),
# runs each REPEATS times on the same data, and prints the median query time.
# Results are also written to results/opt_levels.csv.
set -euo pipefail
cd "$(dirname "$0")"

COUNTRY="${1:-Mexico}"
THRESHOLD="${2:-30000}"
RUNS="${3:-11}"
SIZE="${SIZE:-4000000}"
REPEATS="${REPEATS:-5}"
SEED="${SEED:-42}"
LEVELS="${LEVELS:-O0 O2 O3}"

mkdir -p build data results
gcc -Wall -O2 gen_data.c -o build/gen_data
csv="data/cases_${SIZE}.csv"
[ -f "$csv" ] || ./build/gen_data "$SIZE" "$SEED" > "$csv"

median() { sort -n | awk '{ v[NR] = $1 } END { if (NR % 2) print v[(NR + 1) / 2]; else print (v[NR / 2] + v[NR / 2 + 1]) / 2 }'; }

metric() {
    local prog=$1
    for _ in $(seq "$REPEATS"); do
        "./build/$prog" "$csv" "$COUNTRY" "$THRESHOLD" "$RUNS" 2>&1 > /dev/null | sed -n 's/^query_median_ms=//p'
    done | median
}

echo "level,baseline_ms,optimized_ms,speedup,optimized_vs_O0" > results/opt_levels.csv
printf "%-6s %-13s %-13s %-9s %s\n" level baseline_ms optimized_ms speedup "optimized vs its -O0"
o0=""
for lvl in $LEVELS; do
    gcc -Wall -$lvl baseline.c -o "build/baseline_$lvl"
    gcc -Wall -$lvl optimized.c -o "build/optimized_$lvl"
    b=$(metric "baseline_$lvl")
    o=$(metric "optimized_$lvl")
    [ -n "$o0" ] || o0=$o
    speed=$(awk -v b="$b" -v o="$o" 'BEGIN { printf "%.1f", (o > 0) ? b / o : 0 }')
    rel=$(awk -v a="$o0" -v o="$o" 'BEGIN { printf "%.2f", (o > 0) ? a / o : 0 }')
    printf "%-6s %-13s %-13s %-9s %sx\n" "-$lvl" "$b" "$o" "${speed}x" "$rel"
    echo "-$lvl,$b,$o,$speed,$rel" >> results/opt_levels.csv
done
echo "Wrote results/opt_levels.csv"
