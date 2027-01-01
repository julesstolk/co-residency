/*
 * clockcheck.c — is the monotonic clock fine enough to time a DRAM access?
 *
 * The receiver reports "0.0 ns/access", which means a timed batch reads back
 * as ~0 elapsed ns.  That happens when the clock's effective resolution is
 * coarser than the batch.  This prints:
 *   1. The advertised resolution of each clock (clock_getres).
 *   2. The *effective* resolution — the smallest nonzero gap seen between two
 *      back-to-back reads (what actually matters).
 *   3. A timed fixed-work loop, so we can see if a few ms of work reads as 0.
 *
 * Build & run in a throwaway container (no image rebuild):
 *   docker run --rm -it -v "$(pwd)":/src gcc:13 \
 *       sh -c "gcc -O2 -o /tmp/ck /src/clockcheck.c && /tmp/ck"
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include <stdlib.h>

static uint64_t ns(clockid_t c)
{
    struct timespec ts;
    clock_gettime(c, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void report(const char *name, clockid_t c)
{
    struct timespec res;
    if (clock_getres(c, &res) != 0) { printf("  %-22s: unavailable\n", name); return; }
    printf("  %-22s: clock_getres = %ld.%09ld s", name,
           (long)res.tv_sec, (long)res.tv_nsec);

    /* Effective resolution: smallest nonzero delta between consecutive reads. */
    uint64_t smallest = UINT64_MAX;
    uint64_t prev = ns(c);
    for (int i = 0; i < 2000000; i++) {
        uint64_t now = ns(c);
        uint64_t d = now - prev;
        if (d > 0 && d < smallest) smallest = d;
        prev = now;
    }
    if (smallest == UINT64_MAX)
        printf("   | effective tick: NEVER ADVANCED in 2M reads (!!)\n");
    else
        printf("   | effective tick: %llu ns\n", (unsigned long long)smallest);
}

int main(void)
{
    printf("Clock resolution check\n\n");
    report("CLOCK_MONOTONIC",     CLOCK_MONOTONIC);
    report("CLOCK_MONOTONIC_RAW", CLOCK_MONOTONIC_RAW);

    /* Fixed work: a volatile accumulate over ~8M iterations (several ms).
     * If even this reads back as ~0, the clock cannot time our batches. */
    volatile uint64_t acc = 0;
    uint64_t t0 = ns(CLOCK_MONOTONIC);
    for (uint64_t i = 0; i < 8000000ull; i++) acc += i;
    uint64_t t1 = ns(CLOCK_MONOTONIC);
    printf("\n  8M-iteration loop measured at: %llu ns  (acc=%llu)\n",
           (unsigned long long)(t1 - t0), (unsigned long long)acc);
    printf("  -> if this is 0 or a round multiple of the tick, the clock is too coarse.\n");
    return 0;
}
