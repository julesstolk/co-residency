/*
 * mem_lat_receiver.c — Memory-Latency Receiver (portable: ARM32/ARM64/x86)
 *
 * The ARM counterpart of mem_probe_receiver.c.
 *
 * Mechanism: allocate a buffer much larger than the last-level cache and
 * lay out a single pointer-chase cycle through it in RANDOM order.  Each
 * "chase" (p = *p) therefore misses every cache level and goes to DRAM,
 * and the random order defeats the hardware prefetcher.  We time a batch
 * of chases and report the average latency of one DRAM access.
 *
 * When a bandwidth hog (mem_bw_sender) runs on the same board, the shared
 * memory controller is saturated and each access takes longer — the ratio
 * rises above the threshold and we declare CO-RESIDENT.
 *
 * Portability: timing uses clock_gettime (not rdtsc) so it compiles and
 * runs on 32-bit Raspbian (armhf), 64-bit Pi OS (aarch64) and x86 alike —
 * no architecture-specific assembly.
 *
 * Clock choice: CLOCK_MONOTONIC.  On the Pi this is the ARM architected
 * counter (CNTVCT) — cheap to read and with resolution of tens of ns, so a
 * batch that really takes several ms is measured accurately.  (An earlier
 * version used CLOCK_THREAD_CPUTIME_ID to exclude descheduling time, but on
 * Raspberry Pi kernels that clock is backed by a coarse, jiffy-resolution
 * timer: a multi-ms batch read back as ~0 ns, so every ratio was just
 * quantization noise.  CLOCK_MONOTONIC avoids that trap.)
 *
 * Rejecting scheduler noise: instead of the mean or median, each round
 * reports the MINIMUM of many samples.  The minimum is the batch least
 * disturbed by preemption, so a busy-but-cache-resident neighbour (the
 * negative control) does NOT lift it — only a true DRAM hog slows every
 * sample, the minimum included.  That keeps the control honest without
 * needing the broken thread clock.
 *
 * Build:  gcc -O2 -o mem_lat_receiver mem_lat_receiver.c
 * Usage:  ./mem_lat_receiver [buffer_MiB] [threshold]
 *         defaults: 64 MiB, 1.2x
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#define CACHELINE    64u
#define DEFAULT_MB   64u
#define CHASES_START 100000u      /* starting batch; auto-calibrated upward */
#define CHASES_MAX   200000000u   /* calibration cap */
#define CAL_TARGET   120000000ull /* ns: grow the batch to ~120 ms */
#define SAMPLES      8u           /* samples per measurement (keep the min) */
#define THRESHOLD    1.2          /* latency-rise ratio -> co-resident.
                                   * A latency-bound chase under a bandwidth
                                   * hog rises only ~1.2-1.4x on a Pi (not the
                                   * 1.5x a Pi 4 split-lock would give), and on
                                   * a high-bandwidth Pi 5 the rise is at the
                                   * low end — so 1.2 by default.  The 16 KiB
                                   * control stays ~1.0x, so this still
                                   * separates hog from control.  Verify on
                                   * your board and pass arg 2 to override. */

static volatile sig_atomic_t g_running = 1;
static void on_sig(int s) { (void)s; g_running = 0; }

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Follow the pointer chain n times. Returns the final pointer so the
 * compiler cannot discard the loop. */
static void *chase(void *p, size_t n)
{
    /* Read through a VOLATILE pointer so each load is an observable access the
     * compiler must emit.  Without this, -O2 proves the chased loads are
     * unused (even though the result is stored to a volatile sink) and deletes
     * the whole loop -> every batch times an empty loop -> "0.0 ns/access",
     * ratio frozen at 1.000, and NO sender is ever detected. */
    while (n--) p = *(void * volatile *)p;
    return p;
}

int main(int argc, char *argv[])
{
    size_t mb     = (argc > 1) ? (size_t)strtoull(argv[1], NULL, 10) : DEFAULT_MB;
    double thresh = (argc > 2) ? atof(argv[2]) : THRESHOLD;
    if (mb == 0) mb = DEFAULT_MB;

    signal(SIGINT,  on_sig);
    signal(SIGTERM, on_sig);

    size_t slots = (mb * 1024u * 1024u) / CACHELINE;
    if (slots < 2) { fprintf(stderr, "buffer too small\n"); return 1; }

    void *region = NULL;
    if (posix_memalign(&region, CACHELINE, slots * CACHELINE) != 0) {
        perror("posix_memalign");
        return 1;
    }
    char *base = (char *)region;

    /* Fisher-Yates permutation of slot indices → one random cycle. */
    size_t *perm = malloc(slots * sizeof *perm);
    if (!perm) { perror("malloc"); return 1; }
    for (size_t i = 0; i < slots; i++) perm[i] = i;
    srand((unsigned)time(NULL));
    for (size_t i = slots - 1; i > 0; i--) {
        size_t j = (size_t)((((uint64_t)rand() << 15) ^ (uint64_t)rand()) % (i + 1));
        size_t t = perm[i]; perm[i] = perm[j]; perm[j] = t;
    }
    /* Link each slot to the next in the permutation, closing the loop. */
    for (size_t i = 0; i < slots; i++) {
        char *cur = base + perm[i]       * CACHELINE;
        char *nxt = base + perm[(i + 1) % slots] * CACHELINE;
        *(void **)cur = nxt;
    }
    void *start = base + perm[0] * CACHELINE;
    free(perm);

    printf("Memory Latency Receiver\n");
    printf("  Buffer     : %zu MiB (%zu cache-line slots, random chase)\n", mb, slots);
    printf("  Threshold  : %.2fx slower -> CO-RESIDENT\n\n", thresh);

    /* Baseline — measure with NO sender running. */
    printf("Measuring baseline (make sure the sender is NOT running)...\n");
    volatile void *sink = NULL;

    /* Auto-calibrate the batch size.  A single CHASES_START batch (~ms) can
     * be shorter than this Pi's clock resolution — some kernels back even
     * CLOCK_MONOTONIC with a coarse clocksource — so elapsed reads back as
     * ~0 and every ratio is meaningless noise (the symptom: "0.0 ns/access"
     * and a CO-RESIDENT verdict with no sender running).  Grow the batch
     * until one run takes ~CAL_TARGET ns, so it is timed accurately whatever
     * the clock granularity. */
    size_t chases = CHASES_START;
    for (;;) {
        uint64_t t0 = now_ns();
        sink = chase(start, chases);
        uint64_t t1 = now_ns();
        uint64_t el = t1 - t0;
        if (el >= CAL_TARGET || chases >= CHASES_MAX) break;
        uint64_t grow = el ? (CAL_TARGET / el) + 1 : 8;   /* el==0 -> jump 8x */
        if (grow < 2) grow = 2;
        chases = (chases > CHASES_MAX / grow) ? CHASES_MAX : chases * grow;
    }

    double samp[SAMPLES];
    for (unsigned s = 0; s < SAMPLES; s++) {
        uint64_t t0 = now_ns();
        sink = chase(start, chases);
        uint64_t t1 = now_ns();
        samp[s] = (double)(t1 - t0) / (double)chases;   /* ns per access */
    }
    qsort(samp, SAMPLES, sizeof(double), cmp_dbl);
    double baseline = samp[0];                  /* minimum = least-disturbed */
    if (baseline <= 0.0) baseline = 1e-9;       /* guard against divide-by-zero */

    printf("  Batch      : %zu chases x %u samples (auto-calibrated)\n", chases, SAMPLES);
    printf("  Baseline   : %.1f ns/access\n", baseline);

    /* Sanity check: a random chase over a buffer much larger than cache MUST
     * hit DRAM, i.e. tens of ns per access.  If it is still a few ns or less
     * after calibration, the buffer is fitting in cache — run with more MiB. */
    if (baseline < 15.0) {
        printf("\n  !! WARNING: baseline %.1f ns/access is implausibly low for DRAM.\n",
               baseline);
        printf("     The chase is hitting cache — run with a larger buffer:\n");
        printf("     ./mem_lat_receiver 256\n");
    }
    printf("\n");

    printf("Now start mem_bw_sender in another window.\n");
    printf("Watching for slowdown (Ctrl+C to stop)...\n\n");
    printf("Round   ns/access   Ratio    Status\n");
    printf("-----   ---------   -----    ------\n");

    unsigned round = 0;
    while (g_running) {
        for (unsigned s = 0; s < SAMPLES; s++) {
            uint64_t t0 = now_ns();
            sink = chase(start, chases);
            uint64_t t1 = now_ns();
            samp[s] = (double)(t1 - t0) / (double)chases;
        }
        qsort(samp, SAMPLES, sizeof(double), cmp_dbl);
        double best  = samp[0];                 /* minimum = least-disturbed */
        double ratio = best / baseline;
        printf("%-7u %-11.1f %-8.3f %s\n", ++round, best, ratio,
               ratio >= thresh ? "*** CO-RESIDENT ***" : "not co-resident");
        fflush(stdout);
    }

    (void)sink;
    printf("\nStopped after %u rounds.\n", round);
    free(region);
    return 0;
}
