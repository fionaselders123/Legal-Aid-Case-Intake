#!/usr/bin/env bash
# experiments/run_variants.sh - compare the production query loop with two experiments.
#
#   production  branching loop over four columns            (optimized.c as shipped)
#   branchless  no branch, every record updates the counters (-DQUERY_VARIANT=1)
#   cluster     rows grouped by country after loading        (-DCLUSTER_BY_COUNTRY=1)
#
# Usage:  experiments/run_variants.sh [COUNTRY] [RUNS]
# Environment: SIZE (default 4000000), REPEATS (default 5), THRESHOLDS (default "30000 200000")
# A threshold of 200000 is above every income, so every record of the country matches
# (a heavily taken branch); 30000 matches about 22% of that country's records.
# Results are also written to results/variants.csv.
set -euo pipefail
cd "$(dirname "$0")/.."

COUNTRY="${1:-Mexico}"
RUNS="${2:-11}"
SIZE="${SIZE:-4000000}"
REPEATS="${REPEATS:-5}"
THRESHOLDS="${THRESHOLDS:-30000 200000}"

mkdir -p build data results
gcc -Wall -O2 gen_data.c -o build/gen_data
csv="data/cases_${SIZE}.csv"
[ -f "$csv" ] || ./build/gen_data "$SIZE" 42 > "$csv"

gcc -Wall -O2 optimized.c -o build/v_production
gcc -Wall -O2 -DQUERY_VARIANT=1 optimized.c -o build/v_branchless
gcc -Wall -O2 -DCLUSTER_BY_COUNTRY=1 optimized.c -o build/v_cluster
gcc -Wall -O2 baseline.c -o build/v_baseline

median() { sort -n | awk '{ v[NR] = $1 } END { if (NR % 2) print v[(NR + 1) / 2]; else print (v[NR / 2] + v[NR / 2 + 1]) / 2 }'; }
metric() { # PROGRAM THRESHOLD KEY
    for _ in $(seq "$REPEATS"); do
        "./build/$1" "$csv" "$COUNTRY" "$2" "$RUNS" 2>&1 > /dev/null | sed -n "s/^$3=//p"
    done | median
}

echo "threshold,variant,query_ms,load_ms,speedup_vs_baseline,output" > results/variants.csv
printf "%-10s %-11s %-10s %-10s %-10s %s\n" threshold variant query_ms load_ms "vs base" output
for thr in $THRESHOLDS; do
    ref=$(mktemp)
    ./build/v_baseline "$csv" "$COUNTRY" "$thr" 1 > "$ref" 2> /dev/null
    base=$(metric v_baseline "$thr" query_median_ms)
    for v in baseline production branchless cluster; do
        q=$(metric "v_$v" "$thr" query_median_ms)
        l=$(metric "v_$v" "$thr" load_ms)
        out=$(mktemp)
        "./build/v_$v" "$csv" "$COUNTRY" "$thr" 1 > "$out" 2> /dev/null
        if cmp -s "$ref" "$out"; then verdict=MATCH; else verdict=MISMATCH; fi
        rm -f "$out"
        sp=$(awk -v b="$base" -v q="$q" 'BEGIN { printf "%.1f", (q > 0) ? b / q : 0 }')
        printf "%-10s %-11s %-10s %-10s %-10s %s\n" "$thr" "$v" "$q" "$l" "${sp}x" "$verdict"
        echo "$thr,$v,$q,$l,$sp,$verdict" >> results/variants.csv
    done
    rm -f "$ref"
done
echo "Wrote results/variants.csv"
