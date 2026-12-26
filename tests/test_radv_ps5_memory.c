/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's host check of the console's device memory (RADV's PS5 winsys,
 * src/amd/vulkan/winsys/ps5/radv_ps5_platform.c with patches/radv, included whole, with a
 * kernel of its own behind it): Attack on Titan 3's 1 GiB depth texture (D32, 4096x4096x16,
 * 1090519052 bytes, #887) is backed when the pool's free memory lies in pieces no one of which
 * is 1 GiB, as the CPU's memory leaves it (thousands of runs of Wine's memory between them);
 * a sparse range takes a piece of such a buffer, across its blocks; and a pool that hasn't
 * the memory at all says so in the log, with its largest free block and all its free memory.
 * Built by tests/test.sh (check_radv_ps5_memory), with empty ps5platform/ headers. */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What ps5platform/kernel.h and agc.h give the winsys. */
#define PS5_KERNEL_PROT_CPU_READ 0x01
#define PS5_KERNEL_PROT_CPU_WRITE 0x02
#define PS5_KERNEL_PROT_GPU_READ 0x10
#define PS5_KERNEL_PROT_GPU_WRITE 0x20
#define PS5_KERNEL_MAP_FIXED 0x10
#define PS5_KERNEL_PAGE_SIZE 0x4000
#define PS5_KERNEL_DIRECT_ALIGNMENT 0x4000
#define PS5_AGC_INIT_VERSION 1
struct ps5_agc_submit_description {
    uint32_t *words;
    uint32_t word_count;
};
int64_t sceKernelGetDirectMemorySize(void);
int32_t sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t *address, size_t *bytes);
int32_t sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t bytes, size_t alignment, int type, int64_t *physical);
int32_t sceKernelReleaseDirectMemory(int64_t physical, size_t bytes);
int32_t sceKernelMapDirectMemory(void **address, size_t bytes, int protection, int flags, int64_t physical, size_t alignment);
int32_t sceKernelReserveVirtualRange(void **address, size_t bytes, int flags, size_t alignment);
int32_t sceKernelMunmap(void *address, size_t bytes);
int32_t sceKernelMprotect(const void *address, size_t bytes, int protection);
int32_t sceAgcInit(unsigned version);
int32_t sceAgcDriverSubmitDcb(struct ps5_agc_submit_description *description);
int32_t sceAgcSuspendPoint(void);
int32_t sceAgcDriverSetTFRing(uintptr_t va, uint32_t size);
int32_t sceAgcDriverSetHsOffchipParam(uint32_t granularity, uint32_t buffering);

#include "radv_ps5_platform.c"

static int checks, failed;
#define CHECK(what, ...) do { checks++; if (!(what)) { failed++; \
    printf("test_radv_ps5_memory:%d: ", __LINE__); printf(__VA_ARGS__); putchar('\n'); } } while (0)

/* ---- the kernel: a 12 GiB pool of 16 KiB pages, its free runs in order, and the mappings */
#define PAGE UINT64_C(0x4000)
#define POOL (UINT64_C(12) << 30)
static struct run { uint64_t from, to; } runs[200000];   /* free, in bytes, in order */
static int run_count;
static struct mapping { uint64_t va, bytes; int64_t physical; } maps[200000];
static int map_count;

static void pool_take(uint64_t from, uint64_t to) {
    for (int i = 0; i < run_count; i++) {
        struct run r = runs[i];
        if (to <= r.from || from >= r.to)
            continue;
        if (from <= r.from && to >= r.to) {             /* all of it */
            memmove(&runs[i], &runs[i + 1], (run_count - i - 1) * sizeof(*runs));
            run_count--, i--;
        } else if (from <= r.from) {                    /* its start */
            runs[i].from = to;
        } else if (to >= r.to) {                        /* its end */
            runs[i].to = from;
        } else {                                        /* its middle: two runs */
            memmove(&runs[i + 2], &runs[i + 1], (run_count - i - 1) * sizeof(*runs));
            runs[i].to = from;
            runs[i + 1] = (struct run){ to, r.to };
            run_count++, i++;
        }
    }
}
static void pool_give(uint64_t from, uint64_t to) {
    int i = 0;
    while (i < run_count && runs[i].to < from)
        i++;
    memmove(&runs[i + 1], &runs[i], (run_count - i) * sizeof(*runs));
    runs[i] = (struct run){ from, to };
    run_count++;
    /* merge with the neighbours */
    if (i + 1 < run_count && runs[i].to == runs[i + 1].from) {
        runs[i].to = runs[i + 1].to;
        memmove(&runs[i + 1], &runs[i + 2], (run_count - i - 2) * sizeof(*runs));
        run_count--;
    }
    if (i > 0 && runs[i - 1].to == runs[i].from) {
        runs[i - 1].to = runs[i].to;
        memmove(&runs[i], &runs[i + 1], (run_count - i - 1) * sizeof(*runs));
        run_count--;
    }
}
static uint64_t pool_free(void) {
    uint64_t n = 0;
    for (int i = 0; i < run_count; i++)
        n += runs[i].to - runs[i].from;
    return n;
}
static uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

int64_t sceKernelGetDirectMemorySize(void) { return (int64_t)POOL; }
/* the largest free block between start and end, from an aligned address */
int32_t sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t *address, size_t *bytes) {
    uint64_t best = 0, at = 0;
    for (int i = 0; i < run_count; i++) {
        uint64_t from = align_up(runs[i].from > (uint64_t)start ? runs[i].from : (uint64_t)start, alignment ? alignment : PAGE);
        uint64_t to = runs[i].to < (uint64_t)end ? runs[i].to : (uint64_t)end;
        if (to > from && to - from > best)
            best = to - from, at = from;
    }
    *bytes = best;
    *address = (int64_t)at;
    return best ? 0 : -1;
}
/* first fit */
int32_t sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t bytes, size_t alignment, int type, int64_t *physical) {
    (void)type;
    if (!bytes || bytes % PAGE)
        return -1;
    for (int i = 0; i < run_count; i++) {
        uint64_t from = align_up(runs[i].from > (uint64_t)start ? runs[i].from : (uint64_t)start, alignment ? alignment : PAGE);
        if (from + bytes <= runs[i].to && from + bytes <= (uint64_t)end) {
            pool_take(from, from + bytes);
            *physical = (int64_t)from;
            return 0;
        }
    }
    return (int32_t)0x8002000c;   /* ENOMEM */
}
int32_t sceKernelReleaseDirectMemory(int64_t physical, size_t bytes) {
    pool_give((uint64_t)physical, (uint64_t)physical + bytes);
    return 0;
}
static void unmap_range(uint64_t va, uint64_t bytes) {
    for (int i = 0; i < map_count; i++)
        if (maps[i].va >= va && maps[i].va + maps[i].bytes <= va + bytes)
            maps[i--] = maps[--map_count];
}
int32_t sceKernelMapDirectMemory(void **address, size_t bytes, int protection, int flags, int64_t physical, size_t alignment) {
    static uint64_t next = UINT64_C(0x9000000000);
    (void)protection, (void)flags, (void)alignment;
    if (!*address) {
        *address = (void *)(uintptr_t)next;
        next += align_up(bytes, UINT64_C(0x200000));
    }
    unmap_range((uint64_t)(uintptr_t)*address, bytes);
    maps[map_count++] = (struct mapping){ (uint64_t)(uintptr_t)*address, bytes, physical };
    return 0;
}
int32_t sceKernelReserveVirtualRange(void **address, size_t bytes, int flags, size_t alignment) {
    (void)flags, (void)alignment;
    if (*address)
        unmap_range((uint64_t)(uintptr_t)*address, bytes);
    return 0;
}
int32_t sceKernelMunmap(void *address, size_t bytes) { unmap_range((uint64_t)(uintptr_t)address, bytes); return 0; }
int32_t sceKernelMprotect(const void *address, size_t bytes, int protection) { (void)address, (void)bytes, (void)protection; return 0; }
int32_t sceAgcInit(unsigned version) { (void)version; return 0; }
int32_t sceAgcDriverSubmitDcb(struct ps5_agc_submit_description *description) { (void)description; return 0; }
int32_t sceAgcSuspendPoint(void) { return 0; }
int32_t sceAgcDriverSetTFRing(uintptr_t va, uint32_t size) { (void)va, (void)size; return 0; }
int32_t sceAgcDriverSetHsOffchipParam(uint32_t granularity, uint32_t buffering) { (void)granularity, (void)buffering; return 0; }

/* The pool as the game leaves it: everything taken, then free blocks of `piece` bytes every
 * `every` bytes, each split from the next by memory taken in runs of 16 KiB to 1 MiB, as
 * Wine's memory is taken (the 12-20 log: 4.2 GiB of it in 6806 runs). */
static void pool_in_pieces(uint64_t piece, uint64_t every, uint64_t free_total) {
    unsigned random = 887;
    run_count = 0;
    for (uint64_t at = 0, given = 0; at + piece <= POOL && given < free_total; at += every, given += piece) {
        pool_give(at, at + piece);
        /* runs of Wine's memory freed and taken again at the edge of each piece: the blocks
         * are not all one size or aligned alike */
        random = random * 1103515245u + 12345u;
        uint64_t nibble = ((random >> 8) % 64 + 1) * PAGE;
        pool_take(at + piece - nibble, at + piece);
    }
}

/* The buffer's blocks: side by side at its address, each its own direct memory, none shared. */
static bool covered(const struct radv_ps5_memory *m) {
    uint64_t at = (uint64_t)(uintptr_t)m->cpu, end = at + m->bytes;
    while (at < end) {
        int found = -1;
        for (int i = 0; i < map_count; i++)
            if (maps[i].va == at) found = i;
        if (found < 0)
            return false;
        at += maps[found].bytes;
    }
    return at == end;
}

int main(void)
{
    /* Attack on Titan 3's shadow texture as vkd3d-proton commits it, aligned as RADV asks. */
    const uint64_t texture = 1090519052, aligned = align_up(texture, PAGE);
    struct radv_ps5_memory memory, range;

    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(radv_ps5_platform_init(), "the platform didn't start");

    /* 1. 3 GiB free, in blocks of at most 24 MiB: no one block holds 1 GiB, and 32 of them
     *    (patches/radv 0015's limit) hold at most 768 MiB. */
    pool_in_pieces(UINT64_C(24) << 20, UINT64_C(80) << 20, UINT64_C(3) << 30);
    const uint64_t before = pool_free();
    int64_t where;
    size_t largest;
    sceKernelAvailableDirectMemorySize(0, (int64_t)POOL, PAGE, &where, &largest);
    printf("test_radv_ps5_memory: pool: %llu MiB free, largest free block %llu MiB\n",
           (unsigned long long)(before >> 20), (unsigned long long)(largest >> 20));
    bool taken = radv_ps5_memory_alloc(texture, 0x10000, false, &memory);
    CHECK(taken, "the 1 GiB texture's %llu bytes were refused with %llu MiB free in blocks of at most %llu MiB",
          (unsigned long long)texture, (unsigned long long)(before >> 20), (unsigned long long)(largest >> 20));
    if (taken) {
        printf("test_radv_ps5_memory: the 1 GiB texture: taken in %u blocks\n", (unsigned)memory.block_count);
        CHECK(memory.bytes == aligned && covered(&memory), "its blocks don't lie side by side over all of it");
        CHECK(before - pool_free() >= aligned && before - pool_free() < aligned + (UINT64_C(2) << 20),
              "it took %llu bytes of the pool for %llu", (unsigned long long)(before - pool_free()),
              (unsigned long long)aligned);

        radv_ps5_memory_free(&memory);
        CHECK(pool_free() == before, "freeing it gave back %llu of %llu MiB",
              (unsigned long long)(pool_free() >> 20), (unsigned long long)(before >> 20));
    }

    /* 2. A sparse range takes 64 MiB of a 256 MiB buffer of several blocks (fewer than 32, as
     *    patches/radv 0015 takes too) from its middle, across its blocks. */
    pool_in_pieces(UINT64_C(24) << 20, UINT64_C(80) << 20, UINT64_C(1) << 30);
    const uint64_t before2 = pool_free();
    taken = radv_ps5_memory_alloc(UINT64_C(256) << 20, 0x10000, false, &memory);
    CHECK(taken && memory.block_count > 1, "a 256 MiB buffer wasn't taken in several blocks");
    if (taken) {
        CHECK(radv_ps5_vrange_reserve(UINT64_C(256) << 20, false, false, 0, &range), "no sparse range");
        const uint64_t offset = UINT64_C(100) << 20, piece = UINT64_C(64) << 20;
        bool bound = radv_ps5_vrange_bind(range.cpu + (UINT64_C(16) << 20), piece, &memory, offset);
        CHECK(bound, "a sparse range couldn't take 64 MiB of a buffer that took several blocks");
        if (bound) {
            /* each page of the range shows the page of the buffer it was bound to */
            for (uint64_t at = 0; at < piece; at += PAGE * 61) {
                uint64_t va = (uint64_t)(uintptr_t)range.cpu + (UINT64_C(16) << 20) + at, want = UINT64_MAX, got = UINT64_MAX;
                uint64_t src = (uint64_t)(uintptr_t)memory.cpu + offset + at;
                for (int i = 0; i < map_count; i++) {
                    if (va >= maps[i].va && va < maps[i].va + maps[i].bytes && maps[i].va >= (uint64_t)(uintptr_t)range.cpu &&
                        maps[i].va < (uint64_t)(uintptr_t)range.cpu + range.bytes)
                        got = (uint64_t)maps[i].physical + (va - maps[i].va);
                    if (src >= maps[i].va && src < maps[i].va + maps[i].bytes && maps[i].va >= (uint64_t)(uintptr_t)memory.cpu &&
                        maps[i].va < (uint64_t)(uintptr_t)memory.cpu + memory.bytes)
                        want = (uint64_t)maps[i].physical + (src - maps[i].va);
                }
                if (got != want) {
                    CHECK(false, "the range's page at +%llu shows %#llx, not the buffer's %#llx", (unsigned long long)at,
                          (unsigned long long)got, (unsigned long long)want);
                    break;
                }
            }
        }
        radv_ps5_vrange_release(&range);
        radv_ps5_memory_free(&memory);
        CHECK(pool_free() == before2, "freeing it gave back %llu of %llu MiB",
              (unsigned long long)(pool_free() >> 20), (unsigned long long)(before2 >> 20));
    }

    /* 3. 512 MiB free in all: refused, everything given back, and the log says why. */
    pool_in_pieces(UINT64_C(16) << 20, UINT64_C(48) << 20, UINT64_C(512) << 20);
    const uint64_t little = pool_free();
    CHECK(!radv_ps5_memory_alloc(texture, 0x10000, false, &memory), "1 GiB taken from %llu MiB",
          (unsigned long long)(little >> 20));
    CHECK(pool_free() == little, "a refused buffer kept %llu MiB", (unsigned long long)((little - pool_free()) >> 20));
    /* tests/test.sh finds this number in the winsys's refusal line */
    printf("test_radv_ps5_memory: refused with %llu MiB free in all\n", (unsigned long long)(little >> 20));

    printf("test_radv_ps5_memory: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
