/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's host check of the free memory Wine patch 1128 goes by (prospero-win's
 * wine/ps5/pw_wine_dmem_ps5.c, included whole, with a kernel of its own behind it): right with
 * memory cut up in thousands of pieces, where 3 GB free once counted as 0.1, and between two
 * counts. */
#include "pw_wine_dmem_ps5.c"

enum { PAGES = 12288 << 6 };                    /* 12 GB in 16 KiB pages */
static struct { int from, to; } gaps[20000];    /* free, in order */
static int gap_count;
static int checks, failed;
#define CHECK(what, ...) do { checks++; if (!(what)) { failed++; \
    printf("test_ps5_free_memory:%d: ", __LINE__); printf(__VA_ARGS__); putchar('\n'); } } while (0)

size_t sceKernelGetDirectMemorySize(void) { return (size_t)PAGES * PAGE; }
/* the largest free block between start and end */
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t *address, size_t *bytes)
{
    int low = 0, high = gap_count, first = (int)(start / PAGE), last = (int)(end / PAGE), best = 0;
    (void)alignment;
    while (low < high) { int mid = (low + high) / 2; if (gaps[mid].to <= first) low = mid + 1; else high = mid; }
    for (; low < gap_count && gaps[low].from < last; low++) {
        int from = gaps[low].from > first ? gaps[low].from : first, to = gaps[low].to < last ? gaps[low].to : last;
        if (to - from > best) { best = to - from; *address = (int64_t)from * PAGE; }
    }
    *bytes = (size_t)best * PAGE;
    return best ? 0 : -1;
}
int sceKernelReserveVirtualRange(void **a, size_t b, int c, size_t d) { (void)a; (void)b; (void)c; (void)d; return -1; }
int sceKernelAllocateMainDirectMemory(size_t a, size_t b, int c, int64_t *d) { (void)a; (void)b; (void)c; (void)d; return -1; }
int sceKernelMapDirectMemory(void **a, size_t b, int c, int d, int64_t e, size_t f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return -1; }
int sceKernelMprotect(const void *a, size_t b, int c) { (void)a; (void)b; (void)c; return -1; }
int sceKernelMunmap(void *a, size_t b) { (void)a; (void)b; return -1; }
int sceKernelReleaseDirectMemory(int64_t a, size_t b) { (void)a; (void)b; return -1; }
int sceKernelVirtualQuery(const void *a, int b, void *c, size_t d) { (void)a; (void)b; (void)c; (void)d; return -1; }

int main(void)
{
    unsigned random = 1, took;

    for (int pieces = 1; pieces <= 4096; pieces *= 4) {
        size_t free_bytes = 0, counted;
        int step = PAGES / pieces, complete = 0;

        for (gap_count = 0; gap_count < pieces; gap_count++) {
            int pages = 1 + (int)((random = random * 1103515245u + 12345u) >> 8) % (step / 2);
            gaps[gap_count].from = gap_count * step;
            gaps[gap_count].to = gap_count * step + pages;
            free_bytes += (size_t)pages * PAGE;
        }
        /* it stops after 5 ms of the clock, which a busy PC can use up: again, then */
        for (int tries = 0; tries < 50 && !complete; tries++) counted = count_free_bytes(sceKernelGetDirectMemorySize(), &complete);
        CHECK(complete && counted == free_bytes, "%d pieces: %zu MB counted of %zu", pieces, counted >> 20, free_bytes >> 20);
    }
    /* between two counts: less what was taken since, more what was given back */
    gaps[0].from = 0;
    gaps[0].to = 1024 << 6;
    gap_count = 1;
    state = 1;
    dmem.stats.backed_bytes = 100 << 20;
    CHECK(__wine_ps5_free_direct_memory(&took) == (size_t)1024 << 20, "the first count is wrong");
    gaps[0].to = 1;                             /* not asked again this soon */
    dmem.stats.backed_bytes = 400 << 20;
    CHECK(__wine_ps5_free_direct_memory(NULL) == (size_t)724 << 20, "300 MB taken since the count aren't counted");
    dmem.stats.backed_bytes = 0;
    CHECK(__wine_ps5_free_direct_memory(NULL) == (size_t)1124 << 20, "100 MB given back since the count aren't counted");
    usleep(300000);
    CHECK(__wine_ps5_free_direct_memory(NULL) == PAGE, "it isn't counted again later");
    printf("test_ps5_free_memory: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
