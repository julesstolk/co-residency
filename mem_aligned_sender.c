/*
 * mem_aligned_sender.c — Negative-Control Sender
 *
 * Companion to mem_lock_sender.c.  This is the NEGATIVE CONTROL: it runs
 * the exact same loop, the exact same atomic instruction (lock xaddq),
 * over a buffer of the exact same size, at the same rate — but it targets
 * CACHE-LINE-ALIGNED addresses (byte 0 of each line) instead of byte 56.
 *
 * Why this is the right control:
 *   An 8-byte atomic at byte 0 lies entirely within one 64-byte cache
 *   line.  The LOCK prefix is then satisfied by the cache-coherency
 *   protocol (a "cache lock") — the CPU does NOT have to assert LOCK#
 *   on the memory bus.  So a co-resident receiver should see NO bandwidth
 *   drop.
 *
 *   mem_lock_sender.c targets byte 56: the 8-byte access spills into the
 *   next line (a "split lock"), which the CPU can only serialise by
 *   locking the whole memory bus — the effect the receiver detects.
 *
 * The ONLY difference between the two senders is the +56 offset.  Run
 * this one against the same receiver to confirm that any CO-RESIDENT
 * reading you get from mem_lock_sender is caused by the bus lock and not
 * by the mere presence of a busy neighbour.
 *
 * Build (MinGW / GCC):
 *   gcc -O2 -o mem_aligned_sender mem_aligned_sender.c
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

/* Number of cache lines to hammer per inner loop pass. */
#define N_LINES 256

static volatile int g_running = 1;

#ifdef _WIN32
static BOOL WINAPI ctrl_handler(DWORD t) { (void)t; g_running = 0; return TRUE; }
#else
static void sig_handler(int s) { (void)s; g_running = 0; }
#endif

/*
 * Perform an atomic 64-bit add on a CACHE-LINE-ALIGNED address.
 *
 * Identical instruction to the split-lock sender, but because the target
 * is aligned the 8-byte access stays within a single cache line.  The
 * LOCK is handled locally by cache coherency — no memory-bus lock, no
 * global DRAM stall.  This is what makes it a negative control.
 */
static inline void locked_xadd_aligned(volatile char *addr)
{
    int64_t addend = 1;
    __asm__ volatile(
        "lock xaddq %[v], (%[p])"
        : [v] "+r" (addend)
        : [p] "r"  (addr)
        : "memory"
    );
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;

#ifdef _WIN32
    SetConsoleCtrlHandler(ctrl_handler, TRUE);
#else
    signal(SIGINT,  sig_handler);
    signal(SIGTERM, sig_handler);
#endif

    /*
     * Same allocation as the split-lock sender so the two differ only in
     * the target offset within each cache line.
     */
    size_t alloc_sz = (size_t)(N_LINES + 2) * 64 + 64;
    char *raw = calloc(1, alloc_sz);
    if (!raw) { perror("calloc"); return 1; }

    /* Align to cache-line boundary. */
    char *base = (char *)(((uintptr_t)raw + 63) & ~(uintptr_t)63);

    /*
     * Each atomic op targets byte 0 of cache line i — fully contained in
     * one line, so no split lock:
     *
     *   base + i*64 + 0   (i = 0 .. N_LINES-1)
     */
    printf("Aligned Sender (NEGATIVE CONTROL)\n");
    printf("  Buffer base : %p\n", (void *)base);
    printf("  Aligned     : byte 0 of each of %d cache lines (no bus lock)\n", N_LINES);
    printf("  Press Ctrl+C to stop.\n\n");

    uint64_t outer = 0;
    while (g_running) {
        for (int i = 0; i < N_LINES; i++) {
            locked_xadd_aligned(base + (size_t)i * 64 + 0);
        }
        outer++;

        /* Print throughput every ~1 million passes. */
        if (outer % 1000000 == 0) {
            printf("\r  %llu G atomic ops sent  ",
                   (unsigned long long)(outer / 1000000ULL) *
                   (unsigned long long)N_LINES / 1000ULL);
            fflush(stdout);
        }
    }

    printf("\nStopped. Outer loops: %llu\n", (unsigned long long)outer);
    free(raw);
    return 0;
}
