# Legal Aid Case Query: Cache-Friendly Columnar Layout in C

Legal aid organizations often need to answer questions like: *for cases in a given
country with household income below a threshold, how many cases are there per case
type, and how many days did each stay open on average?* This project answers that
question over millions of intake records and shows why the way records are laid out in
memory, not the arithmetic, decides how fast it runs.

- `baseline.c` is the straightforward version: one `malloc` per 256-byte record, string
  fields, a function-pointer filter, and a linked list of counters.
- `optimized.c` is the production version: four contiguous column arrays (10 bytes per
  record), dictionary-coded strings, an inline filter, and counters in a plain array.
- `case_csv.h` holds the parsing and validation code both programs share, so they accept
  and reject exactly the same rows and print the same report.

**Result:** on 4 million records the query runs about **13.8x faster** (76.3 ms to 5.5 ms)
with identical output, and loading makes **4 heap allocations instead of 4,000,013**.
Full analysis is in the project document.

## Files

| Path | Purpose |
| --- | --- |
| `baseline.c`, `optimized.c`, `case_csv.h` | the two implementations and shared parsing code |
| `gen_data.c` | deterministic synthetic data generator (same count and seed give the same file) |
| `run_bench.sh` | benchmark across input sizes, writes `results/benchmark_thr<T>.csv` |
| `run_levels.sh` | compare `-O0`, `-O2`, `-O3`, writes `results/opt_levels.csv` |
| `experiments/run_variants.sh` | branchless and country-clustered experiments |
| `tests/run_tests.sh` | correctness, edge-case and Valgrind tests |
| `plot_results.py` | draws `results/scaling.png` and `results/opt_levels.png` |
| `results/` | recorded benchmark data, charts and a cachegrind summary |
| `Makefile` | shortcuts for all of the above |

## Requirements

`gcc` on Linux or macOS (uses `clock_gettime`), `bash` and `awk` for the scripts. On
Windows use WSL or Git Bash. Optional: `valgrind` (leak and cache checks), `python3` with
`matplotlib` (charts).

## Compile

```bash
# one optimization level
gcc -Wall -O2 baseline.c  -o baseline
gcc -Wall -O2 optimized.c -o optimized
gcc -Wall -O2 gen_data.c  -o gen_data

# all three levels used in the comparison
gcc -Wall -O0 optimized.c -o optimized_O0
gcc -Wall -O2 optimized.c -o optimized_O2
gcc -Wall -O3 optimized.c -o optimized_O3
# (same for baseline.c)  or:  make levels
```

All programs compile with no warnings under `-Wall -Wextra` at `-O0`, `-O2` and `-O3`.

## Usage

```bash
./gen_data 1000000 42 > cases_1000000.csv       # records, seed
./optimized cases_1000000.csv Mexico 30000 5     # file, country, income threshold, timed runs
./baseline  cases_1000000.csv Mexico 30000 5
```

The report goes to stdout (identical for both programs):

```
Country: Mexico  Income < 30000.00  Matching cases: 10807
case_type           count   avg_days
Benefits              925     366.93
Consumer              867     346.06
...
```
(Output shown for `gen_data 1000000 42`.)

Timing and diagnostics go to stderr:

```
records=1000000
skipped_rows=0
record_size_bytes=10
heap_allocations_during_load=4
load_ms=...
query_median_ms=...
query_min_ms=...
```

Exit codes: `0` success, `1` bad command line, `2` file or data error (missing or empty
file, more than 255 distinct countries or case types, out of memory).

**Input rules.** The first line is a header. A row is skipped (and counted in
`skipped_rows`) if it has fewer than 9 fields, an empty country or case type, a
non-numeric or oversized `days_open`/`household_size`, an income that is not dollars with
at most 2 decimals and 7 integer digits, or a line of 1,024+ characters. CRLF line endings
and a missing final newline are handled. Names longer than 31 characters are truncated.

## Benchmarks

```bash
./run_bench.sh Mexico 30000 11     # sizes 100K, 500K, 1M, 2M, 4M; median of 11 runs, 3 repeats
./run_levels.sh Mexico 30000 11    # -O0 / -O2 / -O3
./tests/run_tests.sh               # 158 checks, including Valgrind
```

Each run discards one warm-up query, then records the median of the timed queries; the
scripts take the median of several whole-program repeats. Query time is measured
separately from file loading.

Results from a 2-core Xeon VM (gcc 13.3.0, `-O2`), country Mexico, income under 30,000:

| Records | Baseline (ms) | Optimized (ms) | Speedup | Heap allocations (baseline / optimized) |
| --- | --- | --- | --- | --- |
| 100,000 | 0.860 | 0.127 | 6.8x | 100,008 / 4 |
| 500,000 | 4.106 | 0.676 | 6.1x | 500,010 / 4 |
| 1,000,000 | 18.536 | 1.358 | 13.6x | 1,000,011 / 4 |
| 2,000,000 | 37.119 | 2.784 | 13.3x | 2,000,012 / 4 |
| 4,000,000 | 76.276 | 5.530 | 13.8x | 4,000,013 / 4 |

![Query time versus input size](results/scaling.png)

Compiler levels at 4M records: the optimized query takes 12.5 ms at `-O0`, 5.6 ms at `-O2`
and 5.6 ms at `-O3`, so `-O3` adds nothing over `-O2` here (`results/opt_levels.csv`).
Your numbers will differ with your CPU, but the ratios should be similar.

## Experiments

`optimized.c` has two optional compile-time experiments (output is verified identical):

- `-DQUERY_VARIANT=1`: branchless loop. Slower (7.7 ms vs 5.5 ms at 4M).
- `-DCLUSTER_BY_COUNTRY=1`: after loading, rows are grouped by country so a query scans
  only its country's block. Query 0.58 ms at 4M (about 147x faster than the baseline),
  at the cost of 4 extra allocations and a temporary second copy of the columns.

`experiments/run_variants.sh` reproduces these; `results/cachegrind_summary.txt` has the
cache and branch-misprediction counts behind the analysis.

## Leak check

```bash
valgrind --leak-check=full ./optimized cases_100000.csv Mexico 30000 1
```

Expected: `All heap blocks were freed -- no leaks are possible`. The test suite also checks
the error paths (empty file, too many case types).
