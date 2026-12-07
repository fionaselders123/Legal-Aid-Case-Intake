/* case_csv.h - helpers shared by baseline.c and optimized.c.
 *
 * Both programs include this header so they accept and reject exactly the same
 * input rows, parse the same command line, and print the same report. That is
 * what makes "identical output" a meaningful correctness check: any difference
 * between the two programs comes from the data layout, not from parsing rules.
 *
 * CSV format (first line is a header and is skipped):
 *   case_id,client_name,country,case_type,status,notes,days_open,household_size,income
 *
 * A data row is accepted only if ALL of these hold; otherwise it is counted as
 * "skipped" and ignored:
 *   - it has at least 9 comma-separated fields
 *   - country and case_type are not empty
 *   - days_open and household_size are 1-6 digit whole numbers
 *   - income is dollars with 1-7 digits, optionally followed by a '.' and 1-2
 *     digits (so it fits exactly in a uint32_t number of cents)
 *   - the line is shorter than LINE_CAP characters
 * Names longer than NAME_CAP-1 characters are truncated (in both programs).
 */
#ifndef CASE_CSV_H
#define CASE_CSV_H

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define N_FIELDS 9
#define LINE_CAP 1024
#define NAME_CAP 32

enum { F_CASE_ID, F_NAME, F_COUNTRY, F_TYPE, F_STATUS, F_NOTES, F_DAYS, F_HOUSEHOLD, F_INCOME };

typedef struct {
    const char *s;
    size_t len;
} Slice;

typedef struct {
    Slice f[N_FIELDS];
    int32_t days_open;
    int32_t household_size;
    uint32_t income_cents;
} Row;

typedef struct {
    const char *path;
    const char *country;
    double threshold;
    int runs;
} Cli;

/* ---------- timing ---------- */

static inline double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static inline int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Sorts t[0..n-1] and returns the median and minimum. */
static inline void summarize_times(double *t, int n, double *median, double *min)
{
    qsort(t, (size_t)n, sizeof(double), cmp_double);
    *min = t[0];
    *median = (n % 2) ? t[n / 2] : (t[n / 2 - 1] + t[n / 2]) / 2.0;
}

/* ---------- command line ---------- */

static inline int parse_cli(int argc, char **argv, Cli *c)
{
    if (argc < 4 || argc > 5) {
        fprintf(stderr, "Usage: %s cases.csv COUNTRY INCOME_THRESHOLD [RUNS]\n", argv[0]);
        fprintf(stderr, "  RUNS = timed query runs, 1-1000 (default 5); one extra warm-up run is discarded\n");
        return 0;
    }
    char *end = NULL;
    c->path = argv[1];
    c->country = argv[2];
    c->threshold = strtod(argv[3], &end);
    if (end == argv[3] || *end != '\0' || !isfinite(c->threshold)) {
        fprintf(stderr, "error: INCOME_THRESHOLD must be a number, got '%s'\n", argv[3]);
        return 0;
    }
    c->runs = 5;
    if (argc == 5) {
        long r = strtol(argv[4], &end, 10);
        if (end == argv[4] || *end != '\0' || r < 1 || r > 1000) {
            fprintf(stderr, "error: RUNS must be a whole number from 1 to 1000, got '%s'\n", argv[4]);
            return 0;
        }
        c->runs = (int)r;
    }
    return 1;
}

/* ---------- line reading ---------- */

/* Reads one line into buf. Returns 1 = line read, 0 = end of file,
 * -1 = line did not fit in cap bytes (the rest of it is discarded). */
static inline int read_line(FILE *f, char *buf, size_t cap)
{
    if (!fgets(buf, (int)cap, f))
        return 0;
    size_t n = strlen(buf);
    if (n == cap - 1 && buf[n - 1] != '\n') {
        int c;
        while ((c = fgetc(f)) != EOF && c != '\n')
            ;
        return -1;
    }
    return 1;
}

/* ---------- row parsing ---------- */

/* Splits a line into its first N_FIELDS comma-separated fields (a '\n' or '\r'
 * ends the line). Returns 1 if at least N_FIELDS fields were present. */
static inline int split_fields(const char *p, Slice f[N_FIELDS])
{
    int n = 0;
    const char *start = p;
    for (;; p++) {
        if (*p == ',' || *p == '\n' || *p == '\r' || *p == '\0') {
            if (n < N_FIELDS) {
                f[n].s = start;
                f[n].len = (size_t)(p - start);
            }
            n++;
            if (*p != ',')
                break;
            start = p + 1;
        }
    }
    return n >= N_FIELDS;
}

static inline int parse_uint(Slice s, size_t max_digits, uint32_t *out)
{
    if (s.len == 0 || s.len > max_digits)
        return 0;
    uint32_t v = 0;
    for (size_t i = 0; i < s.len; i++) {
        if (s.s[i] < '0' || s.s[i] > '9')
            return 0;
        v = v * 10 + (uint32_t)(s.s[i] - '0');
    }
    *out = v;
    return 1;
}

/* Parses "1234", "1234.5" or "1234.56" into whole cents (at most 7 dollar digits). */
static inline int parse_cents(Slice s, uint32_t *out)
{
    size_t i = 0, int_digits = 0;
    uint32_t dollars = 0, cents = 0;
    while (i < s.len && s.s[i] >= '0' && s.s[i] <= '9') {
        if (++int_digits > 7)
            return 0;
        dollars = dollars * 10 + (uint32_t)(s.s[i] - '0');
        i++;
    }
    if (int_digits == 0)
        return 0;
    if (i < s.len) {
        if (s.s[i] != '.')
            return 0;
        i++;
        size_t frac = s.len - i;
        if (frac < 1 || frac > 2)
            return 0;
        for (; i < s.len; i++) {
            if (s.s[i] < '0' || s.s[i] > '9')
                return 0;
            cents = cents * 10 + (uint32_t)(s.s[i] - '0');
        }
        if (frac == 1)
            cents *= 10;
    }
    *out = dollars * 100 + cents;
    return 1;
}

/* Returns 1 and fills r if the line is a valid data row, else 0. */
static inline int parse_row(const char *line, Row *r)
{
    uint32_t days, household;
    if (!split_fields(line, r->f))
        return 0;
    if (r->f[F_COUNTRY].len == 0 || r->f[F_TYPE].len == 0)
        return 0;
    if (!parse_uint(r->f[F_DAYS], 6, &days) || !parse_uint(r->f[F_HOUSEHOLD], 6, &household) ||
        !parse_cents(r->f[F_INCOME], &r->income_cents))
        return 0;
    r->days_open = (int32_t)days;
    r->household_size = (int32_t)household;
    return 1;
}

/* ---------- report (identical output from both programs) ---------- */

static inline void report_header(const char *country, double threshold, unsigned long long total)
{
    printf("Country: %s  Income < %.2f  Matching cases: %llu\n", country, threshold, total);
    printf("%-14s %10s %10s\n", "case_type", "count", "avg_days");
}

static inline void report_row(const char *type, unsigned long long count, long long sum_days)
{
    printf("%-14s %10llu %10.2f\n", type, count, (double)sum_days / (double)count);
}

#endif /* CASE_CSV_H */
