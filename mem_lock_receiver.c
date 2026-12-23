/*
 * mem_lock_receiver.c — Memory Locking Receiver
 *
 * Companion to mem_lock_sender.c.  Implements the "memory locking
 * receiver" described in Section 4.1 of:
 *   Varadarajan et al., "A Placement Vulnerability Study in Multi-Tenant
 *   Public Clouds", USENIX Security 2015.
 *
 * Mechanism: performs the same split-lock atomic operations as the
 * sender and measures how many complete per unit time.  When the sender
 * is running co-residently, the memory bus is saturated and throughput
 * drops measurably.  Unlike the probe receiver this works even when the
 * LLC geometry is unknown — it just needs the memory bus.
 *
 * Build (MinGW / GCC):
 *   gcc -O2 -o mem_lock_receiver mem_lock_receiver.c
 *
 * Usage:
 *   ./mem_lock_receiver          — baseline, then loop
 *   ./mem_lock_receiver <thresh> — override slowdown threshold (default 1.5)
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <signal.h>

#ifdef _WIN32
#  include <windows.h>
#  define SLEEP_MS(ms) Sleep(ms)
   typedef LARGE_INTEGER hrtime_t;
   static LARGE_INTEGER g_freq;
#else
#  include <unistd.h>
#  include <time.h>
#  define SLEEP_MS(ms) usleep((ms)*1000)
#endif

#define N_LINES     256     /* cache lines to hammer per inner loop */
#define OPS_PER_RUN 100000  /* outer-loop iterations per timing window */
#define NUM_SAMPLES 10      /* samples per measurement round */
#define THRESHOLD   1.5     /* throughput-drop ratio → co-resident */

static volatile int g_running = 1;
#ifdef _WIN32
static BOOL WINAPI ctrl_handler(DWORD t) { (void)t; g_running = 0; return TRUE; }
#else
static void sig_handler(int s) { (void)s; g_running = 0; }
#endif

/* ── RDTSC ── */
static inline uint64_t rdtsc(void)
{
#ifdef _MSC_VER
    return __rdtsc();
#else
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
#endif
}

/*
 * Atomic XADD on a split-lock address (crosses cache line boundary at
 * byte 56 of each line), same as the sender.
 */
static inline void locked_xadd_splitlock(volatile char *addr)
{
    int64_t addend = 1;
    __asm__ volatile(
        "lock xaddq %[v], (%[p])"
        : [v] "+r" (addend)
        : [p] "r"  (addr)
        : "memory"
    );
}

/*
 * Run OPS_PER_RUN outer loops (each with N_LINES atomic ops) and return
 * total RDTSC ticks taken.
 */
static uint64_t do_ops(char *base)
{
    uint64_t t0 = rdtsc();
    for (int outer = 0; outer < OPS_PER_RUN; outer++) {
        for (int i = 0; i < N_LINES; i++)
            locked_xadd_splitlock(base + (size_t)i * 64 + 56);
    }
    return rdtsc() - t0;
}

/* Median of NUM_SAMPLES measurements. */
static uint64_t measure_median(char *base)
{
    uint64_t s[NUM_SAMPLES];
    for (int i = 0; i < NUM_SAMPLES; i++) s[i] = do_ops(base);

    for (int i = 1; i < NUM_SAMPLES; i++) {
        uint64_t key = s[i]; int j = i-1;
        while (j >= 0 && s[j] > key) { s[j+1] = s[j]; j--; }
        s[j+1] = key;
    }
    return s[NUM_SAMPLES / 2];
}

int main(int argc, char *argv[])
{
    double threshold = THRESHOLD;
    if (argc >= 2) threshold = atof(argv[1]);

#ifdef _WIN32
    SetConsoleCtrlHandler(ctrl_handler, TRUE);
    QueryPerformanceFrequency(&g_freq);
#else
    signal(SIGINT,  sig_handler);
    signal(SIGTERM, sig_handler);
#endif

    /* Allocate + align buffer. */
    size_t alloc_sz = (size_t)(N_LINES + 2) * 64 + 64;
    char *raw = calloc(1, alloc_sz);
    if (!raw) { perror("calloc"); return 1; }
    char *base = (char *)(((uintptr_t)raw + 63) & ~(uintptr_t)63);

    printf("Memory Locking Receiver\n");
    printf("  Buffer     : %p (split-lock at byte 56 of %d lines)\n",
           (void *)base, N_LINES);
    printf("  Ops/sample : %d x %d = %d atomic ops\n",
           OPS_PER_RUN, N_LINES, OPS_PER_RUN * N_LINES);
    printf("  Threshold  : %.1fx slower → CO-RESIDENT\n\n", threshold);

    /* ── Establish baseline ── */
    printf("Measuring baseline (make sure sender is NOT running)...\n");
    uint64_t base_median = measure_median(base);
    printf("  Baseline median: %llu cycles\n\n", (unsigned long long)base_median);

    /*
     * The receiver is measuring how many cycles N ops take.
     * More cycles = slower throughput = sender is running.
     * Ratio = measured / baseline; ratio > threshold → co-resident.
     */
    printf("Now start mem_lock_sender in another window.\n");
    printf("Watching for slowdown (Ctrl+C to stop)...\n\n");
    printf("%-12s %-18s %-10s %-20s\n",
           "Round", "Median (cycles)", "Ratio", "Status");
    printf("%-12s %-18s %-10s %-20s\n",
           "-----", "---------------", "-----", "------");

    int count = 0;
    while (g_running) {
        uint64_t med   = measure_median(base);
        double   ratio = (double)med / (double)base_median;
        const char *status = (ratio >= threshold) ? "*** CO-RESIDENT ***"
                                                  : "not co-resident";
        printf("%-12d %-18llu %-10.3f %s\n",
               ++count, (unsigned long long)med, ratio, status);
        fflush(stdout);
        SLEEP_MS(100);
    }

    printf("\nDone.\n");
    free(raw);
    return 0;
}
