/*
 * mem_bw_sender.c — Memory-Bandwidth Sender (portable: ARM32/ARM64/x86)
 *
 * The ARM counterpart of mem_lock_sender.c.
 *
 * Why this is different from the x86 sender:
 *   The x86 tools lock the memory BUS with a split-lock atomic (lock xaddq
 *   across a cache line).  ARM forbids unaligned atomics, so that trick is
 *   impossible.  Instead this sender creates contention the ARM way: it
 *   streams buffers LARGER than the last-level cache in a tight loop,
 *   saturating the single shared memory controller.  A co-resident probe
 *   then sees its own DRAM accesses slow down.
 *
 * Multi-threaded: one streaming thread per core (leaving one core for the
 * receiver).  A SINGLE core usually cannot saturate a Pi's memory
 * controller, so a one-thread hog produces no detectable signal — this is
 * why the earlier single-threaded version showed nothing.
 *
 * HOG vs CONTROL (the negative control is the buffer size):
 *   Default (64 MiB/thread) far exceeds any Pi cache, so every pass goes to
 *   DRAM and all threads together flood the memory controller — the "hog".
 *   Pass a small size (e.g. 16) and each thread's buffer fits in its core's
 *   L1: the threads are just as CPU-busy but produce almost no DRAM
 *   traffic.  That is the negative control — it isolates "memory-bandwidth
 *   contention" from "merely busy CPU neighbours".
 *
 * Build:  gcc -O2 -pthread -o mem_bw_sender mem_bw_sender.c
 * Usage:  ./mem_bw_sender [buffer_KiB_per_thread] [n_threads]
 *         ./mem_bw_sender                 (default: 64 MiB/thread, ncpu-1 threads → HOG)
 *         ./mem_bw_sender 16              (16 KiB/thread → negative CONTROL)
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>

#define DEFAULT_KB 65536u   /* 64 MiB per thread — far larger than any Pi cache */

static volatile sig_atomic_t g_running = 1;
static void on_sig(int s) { (void)s; g_running = 0; }

static size_t g_words;   /* uint64 words per per-thread buffer */

static void *worker(void *arg)
{
    (void)arg;
    size_t n = g_words;
    /* volatile so the compiler cannot optimise the streaming loop away. */
    volatile uint64_t *buf = malloc(n * sizeof(uint64_t));
    if (!buf) { perror("malloc"); return NULL; }
    for (size_t i = 0; i < n; i++) buf[i] = i;

    while (g_running) {
        /* Sequential read-modify-write over the whole buffer; the
         * prefetcher keeps the bus full, so a large buffer maxes out
         * this thread's share of memory bandwidth. */
        for (size_t i = 0; i < n; i++) buf[i] += 3;
    }
    free((void *)buf);
    return NULL;
}

int main(int argc, char *argv[])
{
    size_t kb = (argc > 1) ? (size_t)strtoull(argv[1], NULL, 10) : DEFAULT_KB;
    if (kb == 0) kb = DEFAULT_KB;

    size_t bytes = kb * 1024u;
    g_words = bytes / sizeof(uint64_t);
    if (g_words == 0) g_words = 1;

    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu < 1) ncpu = 1;
    /* Pi 5 has far more memory bandwidth than the Pi 4 this was first tuned
     * on, so a 3-thread hog (ncpu-1) often fails to saturate the controller
     * and the probe sees no slowdown.  Default to ALL cores: the receiver is
     * latency-bound (mostly stalled on DRAM), so it still issues accesses
     * even when it shares a core with a hog thread, and each access still
     * sees the inflated latency.  Override with arg 2 (e.g. "... 65536 3"). */
    long nthreads = ncpu;   /* all cores — max bandwidth pressure */
    if (argc > 2) { long t = atol(argv[2]); if (t > 0) nthreads = t; }

    signal(SIGINT,  on_sig);
    signal(SIGTERM, on_sig);

    int is_hog = bytes > (8u << 20);   /* per-thread > 8 MiB certainly exceeds cache */
    printf("Memory Bandwidth Sender\n");
    printf("  Threads    : %ld (of %ld cores)\n", nthreads, ncpu);
    printf("  Per-thread : %zu KiB (%s)\n", kb,
           is_hog ? "exceeds cache -> streams DRAM (HOG)"
                  : "fits in cache -> ~no DRAM traffic (CONTROL)");
    printf("  Press Ctrl+C to stop.\n\n");

    pthread_t *tid = malloc((size_t)nthreads * sizeof(pthread_t));
    if (!tid) { perror("malloc"); return 1; }
    for (long i = 0; i < nthreads; i++) {
        if (pthread_create(&tid[i], NULL, worker, NULL) != 0) {
            perror("pthread_create");
            g_running = 0;
            nthreads = i;
            break;
        }
    }

    /* Heartbeat so you can see it's alive. */
    unsigned secs = 0;
    while (g_running) {
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
        printf("\r  streaming on %ld threads... %us  ", nthreads, ++secs);
        fflush(stdout);
    }

    for (long i = 0; i < nthreads; i++) pthread_join(tid[i], NULL);
    free(tid);
    printf("\nStopped after %us.\n", secs);
    return 0;
}
