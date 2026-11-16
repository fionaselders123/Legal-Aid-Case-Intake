# Legal-Aid-Case-Intake

A C program that loads a large table of legal aid case intake records and answers a
reporting question: for cases in a given country with household income below a
threshold, how many cases are there per case type, and what is the average number of
days each stayed open?

Two implementations answer the same query:

- `baseline.c` is the naive version. It makes one `malloc` per ~250-byte record, keeps
  fixed `char` arrays for every string field, calls a predicate through a function
  pointer for every record, and tracks per-type counters in a linked list.
- `optimized.c` is the columnar version. It reads the file once, sizes the arrays in a
  single pass, stores each column in its own contiguous array, dictionary-codes the
  country and case type to `uint8_t` IDs, stores income as integer cents, and runs the
  filter inline in a tight loop.

`gen_data.c` creates deterministic synthetic data (the same record count and seed always
give the same file).

## Requirements

- `gcc` (C99 or later) on Linux or macOS (uses `clock_gettime(CLOCK_MONOTONIC)`)
- `bash` and `awk` for the benchmark script
- `valgrind` (optional, for the leak check)

## Compile

```bash
gcc -Wall -O2 gen_data.c -o gen_data
gcc -Wall -O2 baseline.c -o baseline
gcc -Wall -O2 optimized.c -o optimized
```

Both programs must compile with no warnings.

## Run

Generate a dataset (record count, seed):

```bash
./gen_data 1000000 42 > cases_1000000.csv
```

Run a query (file, country, income threshold, optional number of timed runs, default 5):

```bash
./baseline  cases_1000000.csv Mexico 30000 5
./optimized cases_1000000.csv Mexico 30000 5
```

## Run the benchmarks

```bash
chmod +x run_bench.sh
./run_bench.sh Mexico 30000 5
```

This builds everything, generates the 100K, 1M, and 4M datasets (seed 42) if they do not
exist, runs both versions, checks that their outputs are identical, and prints a table.
Each program does one discarded warm-up run, then reports the median of the timed runs.

## Expected output

Results (identical for both versions) go to stdout:

```
Country: Mexico  Income < 30000.00  Matching cases: 12345
case_type           count   avg_days
Benefits              ...        ...
Consumer              ...        ...
```

Timing and allocation info go to stderr:

```
records=1000000
record_size_bytes=...
heap_allocations_during_load=...
load_ms=...
query_median_ms=...
```

The benchmark script prints one summary row per dataset size:

```
records    baseline_ms    optimized_ms   speedup    allocs_base  allocs_opt   output
```

## Leak check

```bash
valgrind --leak-check=full ./baseline  cases_100000.csv Mexico 30000 1
valgrind --leak-check=full ./optimized cases_100000.csv Mexico 30000 1
```

Both should report zero bytes in use at exit and `All heap blocks were freed`.

## Notes

- The query time is measured separately from file loading to isolate memory access
  behavior. Load time is reported separately.
- Income is generated with whole-cent precision, so the baseline's `double` comparison
  and the optimized integer-cents comparison give identical results.
