#!/usr/bin/env bash
# tests/run_tests.sh - correctness and edge-case tests for baseline and optimized.
#
# Usage (from the repo root):  ./tests/run_tests.sh
# Builds both programs, then checks that
#   1. a small hand-checked file gives the exact expected answer,
#   2. bad input (empty file, missing file, bad arguments, malformed rows, CRLF,
#      huge or negative thresholds, too many categories) is handled the same way,
#   3. both programs agree on randomly generated data,
#   4. valgrind (if installed) finds no leaks or errors, including on error paths.
set -uo pipefail
cd "$(dirname "$0")/.."

mkdir -p build
gcc -Wall -Wextra -O2 baseline.c -o build/baseline || exit 1
gcc -Wall -Wextra -O2 optimized.c -o build/optimized || exit 1
gcc -Wall -Wextra -O2 gen_data.c -o build/gen_data || exit 1

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
pass=0
fail=0

ok()  { pass=$((pass + 1)); printf "  PASS  %s\n" "$1"; }
bad() { fail=$((fail + 1)); printf "  FAIL  %s\n" "$1"; }

HDR="case_id,client_name,country,case_type,status,notes,days_open,household_size,income"

# run_both NAME FILE COUNTRY THRESHOLD: runs both programs, requires the same exit
# code, the same stdout and the same skipped_rows; leaves results in $TMP/NAME.*
run_both() {
    local name=$1 file=$2 country=$3 thr=$4
    ./build/baseline  "$file" "$country" "$thr" 2 > "$TMP/$name.b.out" 2> "$TMP/$name.b.err"; B_RC=$?
    ./build/optimized "$file" "$country" "$thr" 2 > "$TMP/$name.o.out" 2> "$TMP/$name.o.err"; O_RC=$?
}

same_result() {
    local name=$1
    [ "$B_RC" = "$O_RC" ] &&
        cmp -s "$TMP/$name.b.out" "$TMP/$name.o.out" &&
        [ "$(grep '^skipped_rows=' "$TMP/$name.b.err")" = "$(grep '^skipped_rows=' "$TMP/$name.o.err")" ]
}

check_same() { # NAME FILE COUNTRY THRESHOLD
    run_both "$1" "$2" "$3" "$4"
    if same_result "$1"; then ok "$1"; else bad "$1 (baseline rc=$B_RC, optimized rc=$O_RC; outputs differ)"; fi
}

echo "== Hand-checked answer =="
cat > "$TMP/small.csv" <<EOF
$HDR
C1,A,Mexico,Housing,Open,n,10,2,20000.00
C2,B,Mexico,Housing,Closed,n,30,3,25000.50
C3,C,Mexico,Benefits,Open,n,50,1,29999.99
C4,D,Mexico,Benefits,Open,n,70,4,30000.00
C5,E,USA,Housing,Open,n,100,2,10000
C6,F,Mexico,Tax,Open,n,5,1,0.5
EOF
# Mexico, income < 30000: Housing = C1,C2 (avg 20 days); Benefits = C3 only (C4 is not
# strictly below 30000, avg 50); Tax = C6 (5 days). Total 4.
cat > "$TMP/expected_small.txt" <<EOF
Country: Mexico  Income < 30000.00  Matching cases: 4
case_type           count   avg_days
Benefits                1      50.00
Housing                 2      20.00
Tax                     1       5.00
EOF
run_both small "$TMP/small.csv" Mexico 30000
if cmp -s "$TMP/small.b.out" "$TMP/expected_small.txt"; then ok "baseline matches hand-checked answer"; else bad "baseline differs from hand-checked answer"; fi
if cmp -s "$TMP/small.o.out" "$TMP/expected_small.txt"; then ok "optimized matches hand-checked answer"; else bad "optimized differs from hand-checked answer"; fi

echo "== Query edge cases =="
check_same unknown_country "$TMP/small.csv" Atlantis 30000
check_same threshold_zero "$TMP/small.csv" Mexico 0
check_same threshold_negative "$TMP/small.csv" Mexico -5
check_same threshold_huge "$TMP/small.csv" Mexico 1e12
check_same threshold_exact_income "$TMP/small.csv" Mexico 29999.99
check_same threshold_fraction_cent "$TMP/small.csv" Mexico 29999.994
check_same threshold_float_noise "$TMP/small.csv" Mexico 25000.5
check_same threshold_decimal "$TMP/small.csv" Mexico 0.51
check_same country_case_sensitive "$TMP/small.csv" mexico 30000

echo "== File edge cases =="
printf '%s\n' "$HDR" > "$TMP/header_only.csv"
check_same header_only "$TMP/header_only.csv" Mexico 30000
if [ "$O_RC" = 0 ] && grep -q "Matching cases: 0" "$TMP/header_only.o.out"; then ok "header-only file reports 0 cases"; else bad "header-only file"; fi

: > "$TMP/empty.csv"
run_both empty "$TMP/empty.csv" Mexico 30000
if [ "$B_RC" = 2 ] && [ "$O_RC" = 2 ] && grep -q "empty" "$TMP/empty.o.err"; then ok "empty file: exit 2 with message"; else bad "empty file (rc $B_RC/$O_RC)"; fi

run_both missing "$TMP/does_not_exist.csv" Mexico 30000
if [ "$B_RC" = 2 ] && [ "$O_RC" = 2 ] && grep -q "cannot open" "$TMP/missing.o.err"; then ok "missing file: exit 2 with message"; else bad "missing file (rc $B_RC/$O_RC)"; fi

sed 's/$/\r/' "$TMP/small.csv" > "$TMP/crlf.csv"
check_same crlf_line_endings "$TMP/crlf.csv" Mexico 30000
if cmp -s "$TMP/crlf_line_endings.o.out" "$TMP/expected_small.txt"; then ok "CRLF file gives the hand-checked answer"; else bad "CRLF answer"; fi

printf '%s' "$(cat "$TMP/small.csv")" > "$TMP/no_newline.csv"
check_same no_trailing_newline "$TMP/no_newline.csv" Mexico 30000
if cmp -s "$TMP/no_trailing_newline.o.out" "$TMP/expected_small.txt"; then ok "no trailing newline gives the hand-checked answer"; else bad "no-trailing-newline answer"; fi

LONG=$(printf 'x%.0s' $(seq 1 1200))
cat > "$TMP/malformed.csv" <<EOF
$HDR
G1,A,Mexico,Housing,Open,n,10,2,20000.00
too,few,fields
B1,A,Mexico,Housing,Open,n,abc,2,20000.00
B2,A,Mexico,Housing,Open,n,10,2,20000.001
B3,A,Mexico,Housing,Open,n,10,2,12345678.00
B4,A,,Housing,Open,n,10,2,20000.00
B5,A,Mexico,,Open,n,10,2,20000.00
B6,A,Mexico,Housing,Open,n,10,2,-5
B7,A,Mexico,Housing,Open,n,10,2,1e4
B8,A,Mexico,Housing,Open,n,,2,20000.00
B9,A,Mexico,Housing,Open,$LONG,10,2,20000.00
G2,A,Mexico,Housing,Open,n,30,2,20000.5
EOF
check_same malformed_rows "$TMP/malformed.csv" Mexico 30000
if grep -q "Housing *2 *20.00" "$TMP/malformed_rows.o.out" && [ "$(grep '^skipped_rows=' "$TMP/malformed_rows.o.err")" = "skipped_rows=10" ]; then
    ok "malformed rows skipped (10), good rows kept"
else
    bad "malformed rows: expected 2 good rows and 10 skipped"
fi

LONGNAME=$(printf 'T%.0s' $(seq 1 40))
cat > "$TMP/longname.csv" <<EOF
$HDR
L1,A,Mexico,${LONGNAME}A,Open,n,10,2,100
L2,A,Mexico,${LONGNAME}B,Open,n,30,2,100
EOF
check_same long_names_truncated "$TMP/longname.csv" Mexico 30000

echo "== Dictionary limit (more than 255 distinct case types) =="
{ echo "$HDR"; for i in $(seq 1 300); do echo "K$i,A,Mexico,Type$i,Open,n,10,2,100"; done; } > "$TMP/many_types.csv"
run_both many_types "$TMP/many_types.csv" Mexico 30000
if [ "$O_RC" = 2 ] && grep -q "distinct" "$TMP/many_types.o.err"; then ok "optimized stops with a clear error"; else bad "optimized should exit 2 with an error (rc=$O_RC)"; fi
if [ "$B_RC" = 0 ]; then ok "baseline has no such limit"; else bad "baseline rc=$B_RC"; fi

echo "== Command-line errors =="
./build/optimized > /dev/null 2>&1; o1=$?
./build/baseline  > /dev/null 2>&1; b1=$?
[ "$o1" = 1 ] && [ "$b1" = 1 ] && ok "no arguments: exit 1" || bad "no arguments (rc $b1/$o1)"
./build/optimized "$TMP/small.csv" Mexico abc > /dev/null 2>&1; o2=$?
./build/baseline  "$TMP/small.csv" Mexico abc > /dev/null 2>&1; b2=$?
[ "$o2" = 1 ] && [ "$b2" = 1 ] && ok "non-numeric threshold: exit 1" || bad "non-numeric threshold (rc $b2/$o2)"
./build/optimized "$TMP/small.csv" Mexico nan > /dev/null 2>&1; o3=$?
[ "$o3" = 1 ] && ok "NaN threshold: exit 1" || bad "NaN threshold (rc $o3)"
./build/optimized "$TMP/small.csv" Mexico 30000 0 > /dev/null 2>&1; o4=$?
./build/baseline  "$TMP/small.csv" Mexico 30000 0 > /dev/null 2>&1; b4=$?
[ "$o4" = 1 ] && [ "$b4" = 1 ] && ok "RUNS = 0: exit 1" || bad "RUNS = 0 (rc $b4/$o4)"

echo "== Random data: both programs must agree =="
for seed in 1 2 3; do
    ./build/gen_data 20000 "$seed" > "$TMP/rand$seed.csv"
    for country in Mexico USA Nigeria; do
        for thr in 15000 30000 60000 120000.01 1000000; do
            check_same "random seed=$seed $country < $thr" "$TMP/rand$seed.csv" "$country" "$thr"
        done
    done
done

echo "== Experimental variants must agree with the production build =="
gcc -Wall -Wextra -O2 -DQUERY_VARIANT=1 optimized.c -o build/optimized_branchless || exit 1
gcc -Wall -Wextra -O2 -DCLUSTER_BY_COUNTRY=1 optimized.c -o build/optimized_cluster || exit 1
for variant in branchless cluster; do
    for file in "$TMP/rand1.csv" "$TMP/small.csv" "$TMP/malformed.csv" "$TMP/header_only.csv"; do
        for country in Mexico USA Atlantis; do
            for thr in 0 30000 1000000; do
                ./build/optimized "$file" "$country" "$thr" 1 > "$TMP/v.ref" 2> /dev/null
                ./build/optimized_$variant "$file" "$country" "$thr" 1 > "$TMP/v.out" 2> /dev/null
                if cmp -s "$TMP/v.ref" "$TMP/v.out"; then ok "$variant: $(basename "$file") $country < $thr"; else bad "$variant: $(basename "$file") $country < $thr"; fi
            done
        done
    done
done

echo "== Memory (valgrind) =="
if command -v valgrind > /dev/null 2>&1; then
    vg() { # NAME PROGRAM FILE COUNTRY THRESHOLD: clean = no leaks, no errors
        valgrind --leak-check=full --error-exitcode=99 -q "./build/$2" "$3" "$4" "$5" 1 > /dev/null 2> "$TMP/vg.txt"
        local rc=$?
        if [ "$rc" = 0 ] || [ "$rc" = 2 ]; then
            if grep -q "definitely lost\|indirectly lost\|Invalid\|uninitialised" "$TMP/vg.txt"; then bad "$1"; else ok "$1"; fi
        else
            bad "$1 (valgrind rc=$rc)"
        fi
    }
    ./build/gen_data 20000 7 > "$TMP/vg20k.csv"
    for p in baseline optimized; do
        vg "valgrind $p: normal run" "$p" "$TMP/vg20k.csv" Mexico 30000
        vg "valgrind $p: no matching country" "$p" "$TMP/small.csv" Atlantis 30000
        vg "valgrind $p: header-only file" "$p" "$TMP/header_only.csv" Mexico 30000
        vg "valgrind $p: malformed rows" "$p" "$TMP/malformed.csv" Mexico 30000
        vg "valgrind $p: empty file (error path)" "$p" "$TMP/empty.csv" Mexico 30000
    done
    vg "valgrind optimized: too many case types (error path)" optimized "$TMP/many_types.csv" Mexico 30000
    vg "valgrind optimized_cluster: normal run" optimized_cluster "$TMP/vg20k.csv" Mexico 30000
    vg "valgrind optimized_cluster: header-only file" optimized_cluster "$TMP/header_only.csv" Mexico 30000
else
    echo "  (valgrind not installed - skipped)"
fi

echo
echo "Passed: $pass   Failed: $fail"
[ "$fail" = 0 ]
