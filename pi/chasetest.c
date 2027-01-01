/*
 * chasetest.c — is the pointer-chase being optimized away?
 *
 * Builds the SAME random cache-line cycle the receiver uses, then times a
 * fixed batch of chases two ways:
 *   A) plain, result stored to a volatile (exactly what mem_lat_receiver does)
 *   B) same, but with a compiler barrier each hop that forbids elision
 *
 * If A reads ~0 ns/access and B reads tens of ns, the receiver's loop is
 * being optimized out and the barrier is the fix.
 *
 *   docker run --rm -v "$(pwd)":/src gcc:13 \
 *       sh -c "gcc -O2 -o /tmp/ct /src/chasetest.c && /tmp/ct"
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define CL 64u

static uint64_t ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

int main(int argc, char **argv)
{
    size_t mb = (argc > 1) ? strtoull(argv[1], 0, 10) : 64;
    size_t slots = (mb * 1024u * 1024u) / CL;

    void *region;
    if (posix_memalign(&region, CL, slots * CL)) { perror("memalign"); return 1; }
    char *base = region;

    size_t *perm = malloc(slots * sizeof *perm);
    for (size_t i = 0; i < slots; i++) perm[i] = i;
    srand(1);
    for (size_t i = slots - 1; i > 0; i--) {
        size_t j = (((uint64_t)rand() << 15) ^ (uint64_t)rand()) % (i + 1);
        size_t t = perm[i]; perm[i] = perm[j]; perm[j] = t;
    }
    for (size_t i = 0; i < slots; i++) {
        char *cur = base + perm[i] * CL;
        char *nxt = base + perm[(i + 1) % slots] * CL;
        *(void **)cur = nxt;
    }
    void *start = base + perm[0] * CL;

    size_t N = 20000000;   /* 20M hops */

    /* A: plain chase, store result to volatile (what the receiver does). */
    volatile void *sinkA;
    uint64_t a0 = ns();
    void *p = start;
    for (size_t i = 0; i < N; i++) p = *(void **)p;
    sinkA = p;
    uint64_t a1 = ns();

    /* B: same chase with a per-hop compiler barrier (elision-proof). */
    volatile void *sinkB;
    uint64_t b0 = ns();
    void *q = start;
    for (size_t i = 0; i < N; i++) {
        q = *(void **)q;
        __asm__ volatile("" : "+r"(q) : : "memory");
    }
    sinkB = q;
    uint64_t b1 = ns();

    printf("slots=%zu  N=%zu  (buffer=%zu MiB)\n", slots, N, mb);
    printf("A plain   : %10llu ns total   %6.2f ns/access\n",
           (unsigned long long)(a1 - a0), (double)(a1 - a0) / N);
    printf("B barrier : %10llu ns total   %6.2f ns/access\n",
           (unsigned long long)(b1 - b0), (double)(b1 - b0) / N);
    (void)sinkA; (void)sinkB;
    return 0;
}
