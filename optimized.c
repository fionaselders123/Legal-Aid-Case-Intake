/* optimized.c - columnar (struct-of-arrays), dictionary-coded query engine.
 *
 * Question answered (same as baseline.c): for cases in COUNTRY with household
 * income below THRESHOLD, how many cases are there per case type, and what is
 * the average number of days each stayed open?
 *
 * Why this layout is fast
 * -----------------------
 * The query needs only four values per record. The baseline keeps them inside a
 * 256-byte struct, so every record the loop looks at pulls in 4 cache lines of
 * mostly unused text. Here each value lives in its own contiguous array:
 *
 *     country_id[]    uint8_t    1 byte   dictionary-coded (see Dict)
 *     type_id[]       uint8_t    1 byte   dictionary-coded
 *     income_cents[]  uint32_t   4 bytes  integer compare, no floating point
 *     days_open[]     int32_t    4 bytes
 *
 * That is 10 bytes per record, and the loop reads them sequentially, so every
 * 64-byte cache line it loads is fully used and the hardware prefetcher can
 * stream the arrays ahead of the loop. Only country_id is read for most records
 * (about 95% fail the country test), so the typical record costs 1 byte.
 *
 * Other decisions:
 *   - Four allocations in total (one per column), sized by a counting pass over
 *     the file. The file is streamed through a small line buffer, so memory use
 *     never includes a copy of the whole CSV.
 *   - Strings become small integer IDs when the file is loaded, so the hot loop
 *     compares bytes and never calls strcmp.
 *   - The filter is written inline in the loop (no function pointer), so the
 *     compiler can keep every pointer in a register.
 *   - Per-type counters are plain arrays indexed by type ID (no linked list).
 *   - The query function takes 'restrict' pointers. counts[] and sums[] are
 *     never the same memory as the columns, and uint8_t pointers could
 *     otherwise alias anything, which made the compiler reload type_id[i] after
 *     every store. Promising no aliasing removes that reload.
 *
 * Limits: at most 255 distinct countries and 255 distinct case types (each ID
 * is one byte). The program stops with an error if a file has more.
 *
 * Build:  gcc -Wall -O2 optimized.c -o optimized
 * Run:    ./optimized cases.csv COUNTRY INCOME_THRESHOLD [RUNS]
 * Exit:   0 ok, 1 bad command line, 2 file or data error.
 * Optional experiment: compile with -DQUERY_VARIANT=1 for a branchless loop.
 */
#define _POSIX_C_SOURCE 200809L
#include "case_csv.h"

#ifndef QUERY_VARIANT
#define QUERY_VARIANT 0 /* 0 = branching loop (production), 1 = branchless (experiment) */
#endif

#ifndef CLUSTER_BY_COUNTRY
#define CLUSTER_BY_COUNTRY 0 /* 1 = experiment: group rows by country after loading */
#endif

#define MAX_DICT 255 /* IDs 0..254 fit in a uint8_t */

/* Maps each distinct string to a small integer ID, in order of first appearance. */
typedef struct {
    char names[MAX_DICT][NAME_CAP];
    int count;
    int last; /* ID of the previous hit: consecutive rows often repeat a value */
} Dict;

typedef struct {
    size_t n;                /* number of records stored */
    uint8_t *country_id;     /* column 1 */
    uint8_t *type_id;        /* column 2 */
    uint32_t *income_cents;  /* column 3 */
    int32_t *days_open;      /* column 4 */
    Dict countries;
    Dict types;
    size_t country_start[MAX_DICT + 1]; /* CLUSTER_BY_COUNTRY only: rows of country c are
                                           country_start[c] .. country_start[c+1]-1 */
} CaseTable;

static unsigned long alloc_count = 0; /* heap allocations made while loading */

/* Returns the ID for the string, adding it if new. Returns -1 if the dictionary is full. */
static int dict_intern(Dict *d, const char *s, size_t len)
{
    if (len >= NAME_CAP)
        len = NAME_CAP - 1; /* same truncation rule as the baseline's char arrays */
    if (d->count > 0 && memcmp(d->names[d->last], s, len) == 0 && d->names[d->last][len] == '\0')
        return d->last;
    for (int i = 0; i < d->count; i++) {
        if (memcmp(d->names[i], s, len) == 0 && d->names[i][len] == '\0') {
            d->last = i;
            return i;
        }
    }
    if (d->count >= MAX_DICT)
        return -1;
    memcpy(d->names[d->count], s, len);
    d->names[d->count][len] = '\0';
    d->last = d->count;
    return d->count++;
}

static int dict_lookup(const Dict *d, const char *s)
{
    for (int i = 0; i < d->count; i++)
        if (strcmp(d->names[i], s) == 0)
            return i;
    return -1;
}

/* Converts a dollar threshold into whole cents so that, for integer c,
 *   (c < result)  is the same test as  (c / 100.0 < threshold).
 * The 1e-6 tolerance absorbs floating-point error (30000.1 * 100 is not exactly
 * 3000010). Anything at or below zero matches nothing; huge values are capped. */
static uint32_t threshold_to_cents(double threshold)
{
    double x = threshold * 100.0;
    if (!(x > 0.0))
        return 0;
    if (x >= 4e9)
        return 4000000000u; /* above any income the parser accepts (< 1e9 cents) */
    uint64_t whole = (uint64_t)x;
    double frac = x - (double)whole;
    return (uint32_t)(whole + (frac > 1e-6 ? 1 : 0));
}

static void free_table(CaseTable *t)
{
    free(t->country_id);
    free(t->type_id);
    free(t->income_cents);
    free(t->days_open);
    t->country_id = t->type_id = NULL;
    t->income_cents = NULL;
    t->days_open = NULL;
}

/* Counting pass: number of data rows the file can hold (lines minus the header). */
static int count_rows(FILE *f, size_t *rows)
{
    char buf[1 << 16];
    size_t n, lines = 0;
    int last = '\n';
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        for (size_t i = 0; i < n; i++)
            lines += (buf[i] == '\n');
        last = buf[n - 1];
    }
    if (ferror(f))
        return -1;
    if (last != '\n')
        lines++; /* final line without a trailing newline */
    *rows = lines > 0 ? lines - 1 : 0;
    return lines > 0 ? 0 : -2; /* -2 = empty file */
}

/* Loads the CSV into columns. Returns 0 on success, -1 on error (message printed).
 * 'skipped' receives the number of malformed rows that were ignored. */
static int load_table(const char *path, CaseTable *t, size_t *skipped)
{
    memset(t, 0, sizeof *t);
    *skipped = 0;

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "error: cannot open '%s': %s\n", path, strerror(errno));
        return -1;
    }

    size_t rows = 0;
    int rc = count_rows(f, &rows);
    if (rc == -2) {
        fprintf(stderr, "error: '%s' is empty\n", path);
        fclose(f);
        return -1;
    }
    if (rc != 0 || fseek(f, 0, SEEK_SET) != 0) {
        fprintf(stderr, "error: cannot read '%s'\n", path);
        fclose(f);
        return -1;
    }

    /* One allocation per column. malloc(1) when there are no rows keeps the pointers non-NULL. */
    size_t cap = rows ? rows : 1;
    t->country_id = malloc(cap * sizeof *t->country_id);
    t->type_id = malloc(cap * sizeof *t->type_id);
    t->income_cents = malloc(cap * sizeof *t->income_cents);
    t->days_open = malloc(cap * sizeof *t->days_open);
    alloc_count += 4;
    if (!t->country_id || !t->type_id || !t->income_cents || !t->days_open) {
        fprintf(stderr, "error: out of memory for %zu records\n", rows);
        free_table(t);
        fclose(f);
        return -1;
    }

    char line[LINE_CAP];
    if (read_line(f, line, sizeof line) == 0) { /* header */
        fprintf(stderr, "error: '%s' is empty\n", path);
        free_table(t);
        fclose(f);
        return -1;
    }

    size_t n = 0;
    int st;
    while (n < rows && (st = read_line(f, line, sizeof line)) != 0) {
        Row r;
        if (st < 0 || !parse_row(line, &r)) {
            (*skipped)++;
            continue;
        }
        int cid = dict_intern(&t->countries, r.f[F_COUNTRY].s, r.f[F_COUNTRY].len);
        int tid = dict_intern(&t->types, r.f[F_TYPE].s, r.f[F_TYPE].len);
        if (cid < 0 || tid < 0) {
            fprintf(stderr, "error: more than %d distinct countries or case types\n", MAX_DICT);
            free_table(t);
            fclose(f);
            return -1;
        }
        t->country_id[n] = (uint8_t)cid;
        t->type_id[n] = (uint8_t)tid;
        t->income_cents[n] = r.income_cents;
        t->days_open[n] = r.days_open;
        n++;
    }
    t->n = n;
    fclose(f);
    return 0;
}

#if CLUSTER_BY_COUNTRY
/* Experiment: reorders all four columns so rows of the same country sit next to
 * each other (a counting sort on country ID, O(n)). A query then scans only the
 * block for its country instead of every row. Returns 0, or -1 if out of memory. */
static int cluster_by_country(CaseTable *t)
{
    size_t pos[MAX_DICT];
    memset(t->country_start, 0, sizeof t->country_start);
    for (size_t i = 0; i < t->n; i++)
        t->country_start[t->country_id[i] + 1]++;
    for (int c = 0; c < MAX_DICT; c++)
        t->country_start[c + 1] += t->country_start[c];
    memcpy(pos, t->country_start, sizeof pos);

    size_t cap = t->n ? t->n : 1;
    uint8_t *cid = malloc(cap * sizeof *cid);
    uint8_t *tid = malloc(cap * sizeof *tid);
    uint32_t *inc = malloc(cap * sizeof *inc);
    int32_t *days = malloc(cap * sizeof *days);
    alloc_count += 4;
    if (!cid || !tid || !inc || !days) {
        free(cid);
        free(tid);
        free(inc);
        free(days);
        return -1;
    }
    for (size_t i = 0; i < t->n; i++) {
        size_t d = pos[t->country_id[i]]++;
        cid[d] = t->country_id[i];
        tid[d] = t->type_id[i];
        inc[d] = t->income_cents[i];
        days[d] = t->days_open[i];
    }
    free_table(t);
    t->country_id = cid;
    t->type_id = tid;
    t->income_cents = inc;
    t->days_open = days;
    return 0;
}
#endif

/* The hot loop. Reads the columns sequentially; counts[] and sums[] are indexed
 * by case-type ID. A negative 'country' (name not in the file) matches nothing. */
static void run_query(const CaseTable *t, int country, uint32_t thresh_cents,
                      unsigned long long *restrict counts, long long *restrict sums)
{
    memset(counts, 0, MAX_DICT * sizeof counts[0]);
    memset(sums, 0, MAX_DICT * sizeof sums[0]);
    if (country < 0)
        return;

    const uint8_t *restrict cid = t->country_id;
    const uint8_t *restrict tid = t->type_id;
    const uint32_t *restrict inc = t->income_cents;
    const int32_t *restrict days = t->days_open;
    const size_t n = t->n;
    const uint8_t want = (uint8_t)country;

#if CLUSTER_BY_COUNTRY
    /* Experiment: only this country's block of rows is scanned. */
    for (size_t i = t->country_start[country]; i < t->country_start[country + 1]; i++) {
        if (inc[i] < thresh_cents) {
            counts[tid[i]]++;
            sums[tid[i]] += days[i];
        }
    }
    (void)cid;
    (void)n;
    (void)want;
#elif QUERY_VARIANT == 1
    /* Experiment: no branch, but every record updates the counters. */
    for (size_t i = 0; i < n; i++) {
        uint64_t m = (uint64_t)((cid[i] == want) & (inc[i] < thresh_cents));
        counts[tid[i]] += m;
        sums[tid[i]] += (int64_t)days[i] * (int64_t)m;
    }
#else
    for (size_t i = 0; i < n; i++) {
        if (cid[i] == want && inc[i] < thresh_cents) {
            counts[tid[i]]++;
            sums[tid[i]] += days[i];
        }
    }
#endif
}

static const Dict *sort_dict; /* qsort has no context argument, so cmp_type_id reads this */
static int cmp_type_id(const void *a, const void *b)
{
    return strcmp(sort_dict->names[*(const int *)a], sort_dict->names[*(const int *)b]);
}

int main(int argc, char **argv)
{
    Cli cli;
    if (!parse_cli(argc, argv, &cli))
        return 1;

    CaseTable table;
    size_t skipped = 0;
    double t0 = now_ms();
    if (load_table(cli.path, &table, &skipped) != 0)
        return 2;
#if CLUSTER_BY_COUNTRY
    if (cluster_by_country(&table) != 0) {
        fprintf(stderr, "error: out of memory while grouping rows by country\n");
        free_table(&table);
        return 2;
    }
#endif
    double load_ms = now_ms() - t0;

    const uint32_t thresh_cents = threshold_to_cents(cli.threshold);
    const int country = dict_lookup(&table.countries, cli.country);

    unsigned long long counts[MAX_DICT];
    long long sums[MAX_DICT];

    /* One discarded warm-up run (fills caches, faults pages in), then timed runs. */
    run_query(&table, country, thresh_cents, counts, sums);
    double *times = malloc((size_t)cli.runs * sizeof *times);
    if (!times) {
        fprintf(stderr, "error: out of memory\n");
        free_table(&table);
        return 2;
    }
    for (int i = 0; i < cli.runs; i++) {
        double s = now_ms();
        run_query(&table, country, thresh_cents, counts, sums);
        times[i] = now_ms() - s;
    }
    double median, best;
    summarize_times(times, cli.runs, &median, &best);
    free(times);

    int order[MAX_DICT];
    int k = 0;
    unsigned long long total = 0;
    for (int i = 0; i < table.types.count; i++) {
        if (counts[i] > 0) {
            order[k++] = i;
            total += counts[i];
        }
    }
    sort_dict = &table.types;
    qsort(order, (size_t)k, sizeof order[0], cmp_type_id);

    report_header(cli.country, cli.threshold, total);
    for (int i = 0; i < k; i++)
        report_row(table.types.names[order[i]], counts[order[i]], sums[order[i]]);

    fprintf(stderr, "records=%zu\n", table.n);
    fprintf(stderr, "skipped_rows=%zu\n", skipped);
    fprintf(stderr, "record_size_bytes=%zu\n",
            sizeof(uint8_t) * 2 + sizeof(uint32_t) + sizeof(int32_t));
    fprintf(stderr, "heap_allocations_during_load=%lu\n", alloc_count);
    fprintf(stderr, "load_ms=%.3f\n", load_ms);
    fprintf(stderr, "query_median_ms=%.3f\n", median);
    fprintf(stderr, "query_min_ms=%.3f\n", best);

    free_table(&table);
    return 0;
}
