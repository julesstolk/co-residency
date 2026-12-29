/*
 * mem_bw_sender.c — Memory-Bandwidth Sender (portable: ARM32/ARM64/x86)
 *
 * The ARM counterpart of mem_lock_sender.c.
 *
 * Why this is different from the x86 sender:
 *   The x86 tools lock the memory BUS with a split-lock atomic (lock xaddq
 *   across a cache line).  ARM forbids unaligned atomics, so that trick is
 *   impossible.  Instead this sender creates contention the ARM way: it
 *   streams a buffer LARGER than the last-level cache in a tight loop,
 *   saturating the single shared memory controller.  A co-resident probe
 *   then sees its own DRAM accesses slow down.
 *
 * HOG vs CONTROL (the negative control is the buffer size):
 *   Default (128 MiB) is far larger than any Pi cache, so every pass goes
 *   to DRAM and hammers the memory controller — this is the "hog".
 *   Pass a small size (e.g. 16) and the buffer fits in L1/L2: the loop is
 *   just as CPU-busy but produces almost no DRAM traffic.  That is the
 *   negative control — it isolates "memory-bandwidth contention" from
 *   "merely a busy CPU neighbour".
 *
 * Build:  gcc -O2 -o mem_bw_sender mem_bw_sender.c
 * Usage:  ./mem_bw_sender [buffer_KiB]      (default 131072 KiB = 128 MiB)
 *         ./mem_bw_sender 16                (16 KiB → negative control)
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>

#define DEFAULT_KB 131072u   /* 128 MiB — larger than any Pi cache */

static volatile sig_atomic_t g_running = 1;
static void on_sig(int s) { (void)s; g_running = 0; }

int main(int argc, char *argv[])
{
    size_t kb = (argc > 1) ? (size_t)strtoull(argv[1], NULL, 10) : DEFAULT_KB;
    if (kb == 0) kb = DEFAULT_KB;

    size_t bytes = kb * 1024u;
    size_t n     = bytes / sizeof(uint64_t);
    if (n == 0) n = 1;

    signal(SIGINT,  on_sig);
    signal(SIGTERM, on_sig);

    /* volatile so the compiler cannot optimise the streaming loop away. */
    volatile uint64_t *buf = malloc(n * sizeof(uint64_t));
    if (!buf) { perror("malloc"); return 1; }
    for (size_t i = 0; i < n; i++) buf[i] = i;

    int is_hog = bytes > (8u << 20);   /* > 8 MiB: certainly exceeds Pi cache */
    printf("Memory Bandwidth Sender\n");
    printf("  Buffer : %zu KiB (%s)\n", kb,
           is_hog ? "exceeds cache -> streams DRAM (HOG)"
                  : "fits in cache -> ~no DRAM traffic (CONTROL)");
    printf("  Press Ctrl+C to stop.\n\n");

    uint64_t passes = 0;
    while (g_running) {
        /* Sequential read-modify-write over the whole buffer: the
         * prefetcher keeps the bus full, so a large buffer maxes out
         * memory bandwidth. */
        for (size_t i = 0; i < n; i++) buf[i] += 3;
        passes++;
        if (passes % 64 == 0) {
            printf("\r  %llu passes streamed  ", (unsigned long long)passes);
            fflush(stdout);
        }
    }

    printf("\nStopped after %llu passes.\n", (unsigned long long)passes);
    free((void *)buf);
    return 0;
}
