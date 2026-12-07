/* gen_data.c - deterministic synthetic legal aid case intake generator.
 * Usage: ./gen_data NUM_RECORDS SEED > cases.csv
 * Same N and SEED always produce the same file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

static uint64_t state;

static uint32_t next_rand(void)
{
    /* xorshift64* */
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (uint32_t)((state * 2685821657736338717ULL) >> 32);
}

static const char *COUNTRIES[] = {
    "USA", "Mexico", "Canada", "Guatemala", "Honduras", "El Salvador",
    "Cuba", "Haiti", "Jamaica", "Colombia", "Venezuela", "Brazil",
    "Peru", "Ecuador", "Nicaragua", "Dominican Republic", "India",
    "Philippines", "Vietnam", "Nigeria"
};
static const char *CASE_TYPES[] = {
    "Housing", "Family Law", "Consumer", "Benefits", "Employment",
    "Immigration", "Health", "Education", "Elder Law", "Veterans",
    "Tax", "Other"
};
static const char *STATUSES[] = { "Open", "Closed", "Pending" };

#define N_COUNTRIES (sizeof(COUNTRIES) / sizeof(COUNTRIES[0]))
#define N_TYPES     (sizeof(CASE_TYPES) / sizeof(CASE_TYPES[0]))
#define N_STATUSES  (sizeof(STATUSES) / sizeof(STATUSES[0]))

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s NUM_RECORDS SEED > cases.csv\n", argv[0]);
        return 1;
    }
    long n = atol(argv[1]);
    state = (uint64_t)atol(argv[2]) * 0x9E3779B97F4A7C15ULL + 88172645463325252ULL;
    if (n <= 0) {
        fprintf(stderr, "NUM_RECORDS must be positive\n");
        return 1;
    }

    printf("case_id,client_name,country,case_type,status,notes,days_open,household_size,income\n");
    for (long i = 0; i < n; i++) {
        uint32_t country = next_rand() % N_COUNTRIES;
        uint32_t type = next_rand() % N_TYPES;
        uint32_t status = next_rand() % N_STATUSES;
        uint32_t days = next_rand() % 721;
        uint32_t hh = 1 + next_rand() % 8;
        uint32_t dollars = 5000 + next_rand() % 115001; /* 5,000 - 120,000 */
        uint32_t cents = next_rand() % 100;
        uint32_t name_a = next_rand() % 100000;
        uint32_t name_b = next_rand() % 100000;
        uint32_t ref = next_rand() % 1000000;

        printf("C%08ld,First%u Last%u,%s,%s,%s,"
               "Intake note: follow-up scheduled; ref %u; documents requested,"
               "%u,%u,%u.%02u\n",
               i, name_a, name_b, COUNTRIES[country], CASE_TYPES[type],
               STATUSES[status], ref, days, hh, dollars, cents);
    }
    return 0;
}
