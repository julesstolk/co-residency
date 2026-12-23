/*
 * mem_probe_receiver.c — Memory Probing Receiver
 *
 * Implements the receiver from Figure 4 of:
 *   Varadarajan et al., "A Placement Vulnerability Study in Multi-Tenant
 *   Public Clouds", USENIX Security 2015.
 *
 * Mechanism: a pointer-chasing buffer whose working set is larger than
 * the LLC forces every access to DRAM.  Using a stride of
 * LLC_sets × cache_line_size maps consecutive accesses to the same LLC
 * set, defeating hardware prefetching.  When the memory locking sender
 * is running on the same machine, DRAM latency rises detectably.
 *
 * Usage:
 *   ./mem_probe_receiver              — auto-detect LLC, loop forever
 *   ./mem_probe_receiver <llc_mb>     — specify LLC size in MiB
 *   ./mem_probe_receiver <llc_mb> <ways> <sets>
 *
 * Build (MinGW / GCC):
 *   gcc -O2 -o mem_probe_receiver mem_probe_receiver.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <signal.h>

#ifdef _WIN32
#  include <windows.h>
#  define SLEEP_MS(ms) Sleep(ms)
#else
#  include <unistd.h>
#  define SLEEP_MS(ms) usleep((ms) * 1000)
#endif

#define CACHELINE_SZ    64
#define PROBE_COUNT     10000       /* pointer chases per sample */
#define NUM_SAMPLES     10          /* samples per measurement */
#define THRESHOLD       1.5         /* slowdown ratio to declare co-residence */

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

/* ── CPUID (for LLC auto-detection) ── */
static void do_cpuid(uint32_t leaf, uint32_t sub,
                     uint32_t *eax, uint32_t *ebx,
                     uint32_t *ecx, uint32_t *edx)
{
#ifdef _MSC_VER
    int info[4];
    __cpuidex(info, (int)leaf, (int)sub);
    *eax = (uint32_t)info[0]; *ebx = (uint32_t)info[1];
    *ecx = (uint32_t)info[2]; *edx = (uint32_t)info[3];
#else
    __asm__ volatile("cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(leaf), "c"(sub));
#endif
}

typedef struct { uint32_t ways, sets, line_sz, size_bytes; } CacheInfo;

/* Walk CPUID leaf 4 to find the highest-level (LLC) cache. */
static CacheInfo detect_llc(void)
{
    CacheInfo llc = { 16, 16384, 64, 16*16384*64 }; /* safe default: ~16 MB */
    uint32_t eax, ebx, ecx, edx;

    for (uint32_t sub = 0; ; sub++) {
        do_cpuid(4, sub, &eax, &ebx, &ecx, &edx);
        uint32_t type  = eax & 0x1f;
        if (type == 0) break;                       /* no more caches */
        if (type != 1 && type != 3) continue;       /* skip instruction-only */

        uint32_t ways      = ((ebx >> 22) & 0x3ff) + 1;
        uint32_t partitions= ((ebx >> 12) & 0x3ff) + 1;
        uint32_t line_sz   = (ebx & 0xfff) + 1;
        uint32_t sets      = ecx + 1;
        uint32_t total     = ways * partitions * line_sz * sets;

        if (total > llc.size_bytes) {
            llc.ways      = ways;
            llc.sets      = sets;
            llc.line_sz   = line_sz;
            llc.size_bytes= total;
        }
    }
    return llc;
}

/*
 * Build a circular pointer-chase buffer.
 *
 * Layout: buffer[0] → buffer[stride] → buffer[2*stride] → … → buffer[0]
 *
 * The stride = sets × line_sz maps consecutive pointer chases to the same
 * LLC set index, so the LLC cannot absorb any re-use and every access
 * fetches from DRAM.
 */
static char **build_ptr_chase(size_t total_bytes, size_t stride)
{
    /* Allocate + align to cache line. */
    char *raw = calloc(1, total_bytes + CACHELINE_SZ);
    if (!raw) { perror("calloc"); return NULL; }
    char *buf = (char *)(((uintptr_t)raw + CACHELINE_SZ - 1)
                         & ~(uintptr_t)(CACHELINE_SZ - 1));

    size_t n = total_bytes / stride;
    if (n < 2) n = 2;

    for (size_t i = 0; i < n - 1; i++)
        *(char **)(buf + i * stride) = buf + (i + 1) * stride;
    *(char **)(buf + (n - 1) * stride) = buf;

    /* Intentionally do NOT free 'raw': the pointer chase lives for the
     * process lifetime.  On exit the OS reclaims it. */
    return (char **)buf;
}

/*
 * Run the pointer-chase PROBE_COUNT times and return the RDTSC cycle count.
 * The volatile annotation prevents the compiler eliminating the loop.
 */
static uint64_t probe(char **head)
{
    uint64_t t0 = rdtsc();
    volatile char **p = (volatile char **)head;
    for (int i = 0; i < PROBE_COUNT; i++)
        p = (volatile char **)*p;
    uint64_t t1 = rdtsc();
    (void)p;
    return t1 - t0;
}

/* Take NUM_SAMPLES measurements and return the median. */
static uint64_t measure_median(char **buf)
{
    uint64_t samples[NUM_SAMPLES];
    for (int i = 0; i < NUM_SAMPLES; i++)
        samples[i] = probe(buf);

    /* Simple insertion sort for small N. */
    for (int i = 1; i < NUM_SAMPLES; i++) {
        uint64_t key = samples[i];
        int j = i - 1;
        while (j >= 0 && samples[j] > key) { samples[j+1] = samples[j]; j--; }
        samples[j+1] = key;
    }
    return samples[NUM_SAMPLES / 2];
}

int main(int argc, char *argv[])
{
#ifdef _WIN32
    SetConsoleCtrlHandler(ctrl_handler, TRUE);
#else
    signal(SIGINT,  sig_handler);
    signal(SIGTERM, sig_handler);
#endif

    /* ── Detect or accept LLC parameters ── */
    CacheInfo llc = detect_llc();

    if (argc >= 2) {
        uint32_t mb = (uint32_t)atoi(argv[1]);
        llc.size_bytes = mb * 1024 * 1024;
    }
    if (argc >= 4) {
        llc.ways = (uint32_t)atoi(argv[2]);
        llc.sets = (uint32_t)atoi(argv[3]);
    }

    uint32_t stride    = llc.sets * CACHELINE_SZ;
    size_t   buf_bytes = (size_t)(llc.ways + 1) * llc.size_bytes;

    printf("Memory Probing Receiver\n");
    printf("  LLC detected : %u bytes (%u ways, %u sets, %u-byte lines)\n",
           llc.size_bytes, llc.ways, llc.sets, llc.line_sz);
    printf("  Stride       : %u bytes (%.1f KiB)\n",
           stride, stride / 1024.0);
    printf("  Buffer       : %.1f MiB\n", buf_bytes / 1048576.0);
    printf("  Probe count  : %d per sample, %d samples per measurement\n",
           PROBE_COUNT, NUM_SAMPLES);
    printf("  Threshold    : %.1fx slowdown → CO-RESIDENT\n\n", THRESHOLD);

    /* ── Build buffer ── */
    char **buf = build_ptr_chase(buf_bytes, stride);
    if (!buf) return 1;

    /* ── Establish baseline (run without sender) ── */
    printf("Measuring baseline (make sure the sender is NOT running)...\n");
    uint64_t baseline = 0;
    for (int i = 0; i < NUM_SAMPLES; i++) baseline += probe(buf);
    baseline /= NUM_SAMPLES;
    uint64_t base_median = measure_median(buf);
    printf("  Baseline mean  : %llu cycles\n", (unsigned long long)baseline);
    printf("  Baseline median: %llu cycles\n\n", (unsigned long long)base_median);
    printf("Now start mem_lock_sender in another window.\n");
    printf("Watching for slowdown (Ctrl+C to stop)...\n\n");
    printf("%-12s %-18s %-10s %-12s\n",
           "Measurement", "Median (cycles)", "Ratio", "Status");
    printf("%-12s %-18s %-10s %-12s\n",
           "-----------", "---------------", "-----", "------");

    /* ── Measurement loop ── */
    int count = 0;
    while (g_running) {
        uint64_t med = measure_median(buf);
        double ratio = (double)med / (double)base_median;
        const char *status = (ratio >= THRESHOLD) ? "*** CO-RESIDENT ***" : "not co-resident";

        printf("%-12d %-18llu %-10.3f %s\n",
               ++count, (unsigned long long)med, ratio, status);
        fflush(stdout);

        /* Small pause between rounds. */
        SLEEP_MS(100);
    }

    printf("\nDone.\n");
    return 0;
}
