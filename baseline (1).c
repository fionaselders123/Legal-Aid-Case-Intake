/* baseline.c - NAIVE implementation, kept intentionally cache-unfriendly.
 *
 * Question answered (same as optimized.c): for cases in COUNTRY with household
 * income below THRESHOLD, how many cases are there per case type, and what is
 * the average number of days each stayed open?
 *
 * This is the "before" picture for the project. It is correct, but it stores
 * and searches data the way a first draft would:
 *   - one malloc per ~256-byte record, referenced through a CaseRecord ** array
 *   - fixed char arrays for every string field (names, notes, status, ...)
 *   - strcmp on strings to test a field that has only a few distinct values
 *   - the filter is called through a function pointer for every record
 *   - per-case-type counters live in a linked list searched with strcmp
 * Parsing and validation come from case_csv.h, shared with optimized.c, so both
 * programs accept the same rows and print the same report.
 *
 * Build:  gcc -Wall -O2 baseline.c -o baseline
 * Run:    ./baseline cases.csv COUNTRY INCOME_THRESHOLD [RUNS]
 * Exit:   0 ok, 1 bad command line, 2 file or memory error.
 */
#define _POSIX_C_SOURCE 200809L
#include "case_csv.h"

typedef struct {
    char case_id[16];
    char client_name[64];
    char country[NAME_CAP];
    char case_type[NAME_CAP];
    char status[16];
    char notes[80];
    int days_open;
    int household_size;
    double income;
} CaseRecord;

typedef struct TypeCounter {
    char case_type[NAME_CAP];
    unsigned long long count;
    long long sum_days;
    struct TypeCounter *next;
} TypeCounter;

typedef struct {
    const char *country;
    double income_threshold;
} Query;

typedef int (*MatchFn)(const CaseRecord *, const Query *);

static unsigned long alloc_count = 0; /* heap allocations made while loading */

/* Copies a slice into a fixed char array, truncating if it does not fit. */
static void copy_slice(char *dst, size_t cap, Slice s)
{
    size_t n = s.len < cap - 1 ? s.len : cap - 1;
    memcpy(dst, s.s, n);
    dst[n] = '\0';
}

static void free_records(CaseRecord **records, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(records[i]);
    free(records);
}

/* Returns the record array (possibly with n == 0), or NULL on error (message printed). */
static CaseRecord **load_records(const char *path, size_t *out_n, size_t *skipped)
{
    *out_n = 0;
    *skipped = 0;

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "error: cannot open '%s': %s\n", path, strerror(errno));
        return NULL;
    }

    char line[LINE_CAP];
    if (read_line(f, line, sizeof line) == 0) { /* header */
        fprintf(stderr, "error: '%s' is empty\n", path);
        fclose(f);
        return NULL;
    }

    size_t cap = 1024, n = 0;
    CaseRecord **records = malloc(cap * sizeof *records);
    alloc_count++;
    if (!records) {
        fprintf(stderr, "error: out of memory\n");
        fclose(f);
        return NULL;
    }

    int st;
    while ((st = read_line(f, line, sizeof line)) != 0) {
        Row row;
        if (st < 0 || !parse_row(line, &row)) {
            (*skipped)++;
            continue;
        }
        if (n == cap) {
            CaseRecord **bigger = realloc(records, cap * 2 * sizeof *records);
            alloc_count++;
            if (!bigger) {
                fprintf(stderr, "error: out of memory after %zu records\n", n);
                free_records(records, n);
                fclose(f);
                return NULL;
            }
            records = bigger;
            cap *= 2;
        }
        CaseRecord *r = malloc(sizeof *r); /* one allocation per record */
        alloc_count++;
        if (!r) {
            fprintf(stderr, "error: out of memory after %zu records\n", n);
            free_records(records, n);
            fclose(f);
            return NULL;
        }
        copy_slice(r->case_id, sizeof r->case_id, row.f[F_CASE_ID]);
        copy_slice(r->client_name, sizeof r->client_name, row.f[F_NAME]);
        copy_slice(r->country, sizeof r->country, row.f[F_COUNTRY]);
        copy_slice(r->case_type, sizeof r->case_type, row.f[F_TYPE]);
        copy_slice(r->status, sizeof r->status, row.f[F_STATUS]);
        copy_slice(r->notes, sizeof r->notes, row.f[F_NOTES]);
        r->days_open = row.days_open;
        r->household_size = row.household_size;
        r->income = (double)row.income_cents / 100.0;
        records[n++] = r;
    }
    fclose(f);
    *out_n = n;
    return records;
}

/* The filter, called through a function pointer for every record. */
static int matches(const CaseRecord *r, const Query *q)
{
    return strcmp(r->country, q->country) == 0 && r->income < q->income_threshold;
}

static TypeCounter *find_or_add(TypeCounter **head, const char *type)
{
    for (TypeCounter *c = *head; c; c = c->next)
        if (strcmp(c->case_type, type) == 0)
            return c;
    TypeCounter *c = calloc(1, sizeof *c);
    if (!c)
        return NULL;
    size_t len = strlen(type);
    if (len >= sizeof c->case_type)
        len = sizeof c->case_type - 1;
    memcpy(c->case_type, type, len); /* calloc already zeroed the terminator */
    c->next = *head;
    *head = c;
    return c;
}

static void free_counters(TypeCounter *head)
{
    while (head) {
        TypeCounter *next = head->next;
        free(head);
        head = next;
    }
}

/* The hot loop. Returns a freshly allocated counter list (caller frees), or NULL
 * if nothing matched. Stops early (returning what it has) if a node cannot be allocated. */
static TypeCounter *run_query(CaseRecord **records, size_t n, const Query *q, MatchFn fn)
{
    TypeCounter *head = NULL;
    for (size_t i = 0; i < n; i++) {
        if (fn(records[i], q)) {
            TypeCounter *c = find_or_add(&head, records[i]->case_type);
            if (!c)
                return head;
            c->count++;
            c->sum_days += records[i]->days_open;
        }
    }
    return head;
}

static int cmp_counter(const void *a, const void *b)
{
    const TypeCounter *x = *(TypeCounter *const *)a;
    const TypeCounter *y = *(TypeCounter *const *)b;
    return strcmp(x->case_type, y->case_type);
}

static int print_results(TypeCounter *head, const char *country, double threshold)
{
    size_t k = 0;
    unsigned long long total = 0;
    for (TypeCounter *c = head; c; c = c->next) {
        k++;
        total += c->count;
    }
    TypeCounter **arr = malloc((k ? k : 1) * sizeof *arr);
    if (!arr)
        return -1;
    size_t i = 0;
    for (TypeCounter *c = head; c; c = c->next)
        arr[i++] = c;
    qsort(arr, k, sizeof arr[0], cmp_counter);

    report_header(country, threshold, total);
    for (i = 0; i < k; i++)
        report_row(arr[i]->case_type, arr[i]->count, arr[i]->sum_days);
    free(arr);
    return 0;
}

int main(int argc, char **argv)
{
    Cli cli;
    if (!parse_cli(argc, argv, &cli))
        return 1;
    Query q = { cli.country, cli.threshold };

    double t0 = now_ms();
    size_t n = 0, skipped = 0;
    CaseRecord **records = load_records(cli.path, &n, &skipped);
    double load_ms = now_ms() - t0;
    if (!records)
        return 2;

    /* One discarded warm-up run, then timed runs. */
    free_counters(run_query(records, n, &q, matches));

    double *times = malloc((size_t)cli.runs * sizeof *times);
    if (!times) {
        fprintf(stderr, "error: out of memory\n");
        free_records(records, n);
        return 2;
    }
    TypeCounter *result = NULL;
    for (int i = 0; i < cli.runs; i++) {
        double s = now_ms();
        TypeCounter *res = run_query(records, n, &q, matches);
        times[i] = now_ms() - s;
        if (i == cli.runs - 1)
            result = res; /* keep the last run's counters for the report */
        else
            free_counters(res);
    }
    double median, best;
    summarize_times(times, cli.runs, &median, &best);
    free(times);

    int rc = print_results(result, q.country, q.income_threshold);

    fprintf(stderr, "records=%zu\n", n);
    fprintf(stderr, "skipped_rows=%zu\n", skipped);
    fprintf(stderr, "record_size_bytes=%zu\n", sizeof(CaseRecord));
    fprintf(stderr, "heap_allocations_during_load=%lu\n", alloc_count);
    fprintf(stderr, "load_ms=%.3f\n", load_ms);
    fprintf(stderr, "query_median_ms=%.3f\n", median);
    fprintf(stderr, "query_min_ms=%.3f\n", best);

    free_counters(result);
    free_records(records, n);
    return rc == 0 ? 0 : 2;
}
