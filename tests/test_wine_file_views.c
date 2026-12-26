/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's host check of Wine patch 1128: with Read data files on, a view of a file is read in
 * pieces as it is used, and dropped when memory runs short. And of Wine patch 1129: a large
 * shared section's memory is taken a chunk at a time as it is used, the same for every view
 * of it (Top Spin 4 Recomp froze the console, #1079). A page not read yet waits with
 * VPROT_DEMAND, as a game's own memory committed on demand does (Wine patch 1107), and the two
 * can be neighbours: views start every 64 KiB, and memory is put in place 256 KiB at a time.
 * Path of Exile 2 stopped loading its hideout because its own memory's fault took the end of a
 * file's view with it, as zeros.
 *
 * tests/test.sh takes the file copies' code, virtual_handle_fault and demand_commit_range from
 * Wine's dlls/ntdll/unix/virtual.c, with prospero-win's patches applied and as the console
 * compiles them, into file_views_funcs.c. Around them here: an address space whose pages are
 * backed or not, with 4 KiB Windows pages in 16 KiB host pages, and a memory limit. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "wine/list.h"

typedef int BOOL;
typedef int NTSTATUS;
typedef unsigned int DWORD, UINT, ULONG;
typedef unsigned char BYTE;
typedef uintptr_t ULONG_PTR, UINT_PTR, SIZE_T;
typedef unsigned long long ULONGLONG, ULONG64;
typedef long long LONGLONG;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xc000000d)
#define STATUS_NO_MEMORY ((NTSTATUS)0xc0000017)
#define STATUS_ACCESS_VIOLATION ((NTSTATUS)0xc0000005)
#define STATUS_GUARD_PAGE_VIOLATION ((NTSTATUS)0x80000001)
#define STATUS_IN_PAGE_ERROR ((NTSTATUS)0xc0000006)
#define STATUS_EXECUTABLE_MEMORY_WRITE 0
#define EXCEPTION_READ_FAULT 0
#define EXCEPTION_WRITE_FAULT 1
#define EXCEPTION_EXECUTE_FAULT 8
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ROUND_ADDR(addr, mask) ((void *)((UINT_PTR)(addr) & ~(UINT_PTR)(mask)))
#define ROUND_SIZE(addr, size, mask) (((SIZE_T)(size) + ((UINT_PTR)(addr) & (mask)) + (mask)) & ~(UINT_PTR)(mask))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define WARN(...) ((void)0)
#define VPROT_READ 0x01
#define VPROT_WRITE 0x02
#define VPROT_EXEC 0x04
#define VPROT_WRITECOPY 0x08
#define VPROT_GUARD 0x10
#define VPROT_COMMITTED 0x20
#define VPROT_WRITEWATCH 0x40
#define VPROT_DEMAND 0x80
enum { VM_STAT_FAULTS, VM_STAT_COUNT };

typedef struct
{
    NTSTATUS ExceptionCode;
    void *ExceptionAddress;
    DWORD NumberParameters;
    ULONG_PTR ExceptionInformation[15];
} EXCEPTION_RECORD;
struct thread_stack_info { int unused; };
struct thread_data
{
    BOOL allow_writes;
    unsigned int subpage_step_count;
    char *subpage_step[4];
    void *subpage_report, *subpage_report_pc;
};
struct file_copy;
struct shared_backing;
struct file_view { void *base; size_t size; unsigned int protect; struct file_copy *copy; struct shared_backing *shared; };

enum { PAGE = 0x1000, HOST = 0x4000, SPACE = 64 << 20 };
static const size_t page_size = PAGE, page_mask = PAGE - 1, host_page_size = HOST, host_page_mask = HOST - 1;
static char *space;                             /* aligned to 256 KiB */
static BYTE vprots[SPACE / PAGE];
static BYTE backed[SPACE / HOST];
static size_t backed_bytes, limit_bytes;
static struct file_view views[16];
static unsigned int view_count;
static struct thread_data thread;
static int virtual_mutex, locked, checks, failed;
static BOOL enable_write_exceptions;
static char *demand_range_lo, *demand_range_hi;
static long long stats[VM_STAT_COUNT];
static int file_ends_early;                     /* the next reads find nothing, as at the end */

#define CHECK(what, ...) do { checks++; if (!(what)) { failed++; \
    printf("test_wine_file_views:%d: ", __LINE__); printf(__VA_ARGS__); putchar('\n'); } } while (0)

static void mutex_lock(int *mutex) { (void)mutex; locked++; }
static void mutex_unlock(int *mutex) { (void)mutex; locked--; }
static void server_enter_uninterrupted_section(int *mutex, sigset_t *set) { (void)set; mutex_lock(mutex); }
static void server_leave_uninterrupted_section(int *mutex, sigset_t *set) { (void)set; mutex_unlock(mutex); }
static void vm_stat_add(int which, long long value) { stats[which] += value; }

static BYTE get_page_vprot(const void *addr) { return vprots[((const char *)addr - space) / PAGE]; }
static BYTE get_host_page_vprot(const void *addr)
{
    const char *page = ROUND_ADDR(addr, host_page_mask);
    BYTE vprot = 0;
    if (page < space || page >= space + SPACE) return 0;
    for (int i = 0; i < HOST / PAGE; i++) vprot |= get_page_vprot(page + i * PAGE);
    return vprot;
}
static void set_page_vprot_bits(const void *addr, size_t size, BYTE set, BYTE clear)
{
    size_t at = ((const char *)addr - space) / PAGE, end = ((const char *)addr - space + size + PAGE - 1) / PAGE;
    for (; at < end; at++) vprots[at] = (vprots[at] & ~clear) | set;
}
static SIZE_T get_vprot_range_size(char *base, SIZE_T size, BYTE mask, BYTE *vprot)
{
    SIZE_T done = PAGE;
    *vprot = get_page_vprot(base);
    while (done < size && !((get_page_vprot(base + done) ^ *vprot) & mask)) done += PAGE;
    return min(done, size);
}
static int get_unix_prot(BYTE vprot)
{
    if (!(vprot & VPROT_COMMITTED) || (vprot & (VPROT_GUARD | VPROT_DEMAND))) return PROT_NONE;
    return (vprot & VPROT_READ ? PROT_READ : 0) | (vprot & VPROT_WRITE ? PROT_READ | PROT_WRITE : 0);
}
static int get_host_page_unix_prot(const void *addr, const char *start, const char *end, BYTE set, BYTE clear)
{
    (void)start; (void)end;
    return get_unix_prot((get_host_page_vprot(addr) & ~clear) | set);
}
static struct file_view *find_view(const void *addr, size_t size)
{
    for (unsigned int i = 0; i < view_count; i++)
        if ((const char *)addr >= (char *)views[i].base &&
            (const char *)addr < (char *)views[i].base + ROUND_SIZE(0, views[i].size, host_page_mask) &&
            (const char *)addr + size <= (char *)views[i].base + ROUND_SIZE(0, views[i].size, host_page_mask))
            return &views[i];
    return NULL;
}

/* the console's memory: a page is backed when it is first opened, with zeros or, where
 * __wine_ps5_fill says so, a file's bytes; not past the limit */
static const char *fill_source;
static char *fill_low, *fill_high;
static size_t filled;
extern size_t __wine_ps5_fill(const void *address, size_t bytes, const void *source);
size_t __wine_ps5_fill(const void *address, size_t bytes, const void *source)
{
    size_t taken = filled;
    filled = 0;
    fill_source = source;
    fill_low = (char *)address;
    fill_high = fill_low + bytes;
    return taken;
}
extern int __wine_ps5_owns(const void *address, size_t bytes);
int __wine_ps5_owns(const void *address, size_t bytes) { (void)address; (void)bytes; return 1; }
extern size_t __wine_ps5_free_direct_memory(unsigned int *count_us);
size_t __wine_ps5_free_direct_memory(unsigned int *count_us)
{
    *count_us = 0;
    return limit_bytes > backed_bytes ? limit_bytes - backed_bytes : 0;
}
static int mprotect_range(void *base, size_t size, BYTE set, BYTE clear)
{
    char *page = ROUND_ADDR(base, host_page_mask), *end = (char *)base + size;
    size_t need = 0;
    for (char *p = page; p < end; p += HOST)
        if (get_host_page_unix_prot(p, NULL, NULL, set, clear) && !backed[(p - space) / HOST]) need += HOST;
    if (backed_bytes + need > limit_bytes) { errno = ENOMEM; return -1; }
    for (char *p = page; p < end; p += HOST)
    {
        if (!get_host_page_unix_prot(p, NULL, NULL, set, clear) || backed[(p - space) / HOST]) continue;
        if (fill_source && p >= fill_low && p + HOST <= fill_high)
        {
            memcpy(p, fill_source + (p - fill_low), HOST);
            filled += HOST;
        }
        else memset(p, 0, HOST);
        backed[(p - space) / HOST] = 1;
        backed_bytes += HOST;
    }
    return 0;
}
static int mprotect_exec(void *base, size_t size, int prot) { (void)base; (void)size; (void)prot; return 0; }
static void *anon_mmap_fixed(void *start, size_t size, int prot, int flags)
{
    (void)prot; (void)flags;
    for (char *p = start; p < (char *)start + size; p += HOST)
    {
        if (backed[(p - space) / HOST]) backed_bytes -= HOST;
        backed[(p - space) / HOST] = 0;
        /* the page's own again, if a shared section's chunk was there */
        if (mmap(p, HOST, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != p) abort();
        memset(p, 0xdd, HOST);                  /* nobody may read this */
    }
    return start;
}

/* direct memory for large shared sections' chunks (Wine patch 1129): a memfd, given out
 * a chunk at a time; mapped over the space, those pages are backed */
enum { PHYS = 8 << 20 };
static int phys_fd = -1;
static size_t phys_next, phys_taken, phys_released;
extern int __wine_ps5_shared_alloc(size_t bytes, LONGLONG *offset);
int __wine_ps5_shared_alloc(size_t bytes, LONGLONG *offset)
{
    if (phys_next + bytes > PHYS) { errno = ENOMEM; return -1; }
    *offset = (LONGLONG)phys_next;
    phys_next += bytes;
    phys_taken++;
    return 0;
}
extern void __wine_ps5_shared_release(LONGLONG offset, size_t bytes);
void __wine_ps5_shared_release(LONGLONG offset, size_t bytes) { (void)offset; (void)bytes; phys_released++; }
extern int __wine_ps5_map_shared(void *address, size_t bytes, LONGLONG offset);
int __wine_ps5_map_shared(void *address, size_t bytes, LONGLONG offset)
{
    char *p = address;
    if (((uintptr_t)p | bytes | (size_t)offset) & (HOST - 1) || offset + bytes > PHYS) { errno = EINVAL; return -1; }
    if (mmap(p, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, phys_fd, offset) != p) return -1;
    for (; p < (char *)address + bytes; p += HOST)
        if (!backed[(p - space) / HOST]) { backed[(p - space) / HOST] = 1; backed_bytes += HOST; }
    return 0;
}
static void *anon_mmap_alloc(size_t size, int prot) { return mmap(NULL, size, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); }
static ssize_t test_pread(int fd, void *buffer, size_t size, off_t offset)
{
    return file_ends_early ? 0 : pread(fd, buffer, size, offset);
}

/* what a fault here never comes to */
static BOOL is_inside_signal_stack(struct thread_data *data, void *stack) { (void)data; (void)stack; return FALSE; }
static BOOL is_inside_thread_stack(struct thread_data *data, void *addr, struct thread_stack_info *info) { (void)data; (void)addr; (void)info; return FALSE; }
static BOOL is_stack_reserve(struct thread_data *data, void *addr, struct thread_stack_info *info) { (void)data; (void)addr; (void)info; return FALSE; }
static NTSTATUS grow_thread_stack(struct thread_data *data, char *page, struct thread_stack_info *info) { (void)data; (void)page; (void)info; return STATUS_ACCESS_VIOLATION; }
static NTSTATUS grow_thread_stack_to(struct thread_data *data, char *page, struct thread_stack_info *info) { return grow_thread_stack(data, page, info); }
static BOOL is_vprot_exec_write(BYTE vprot) { (void)vprot; return FALSE; }
static BOOL is_write_watch_range(const void *addr, size_t size) { (void)addr; (void)size; return FALSE; }
static BOOL subpage_whole(const void *page) { (void)page; return FALSE; }
static BOOL subpage_exec_crosses_next(const char *page, const char *addr, char **next) { (void)page; (void)addr; (void)next; return FALSE; }
static BOOL subpage_exec_hot(const char *page, char **next) { (void)page; (void)next; return FALSE; }
static BOOL subpage_hot(const char *page, BOOL write, char **next) { (void)page; (void)write; (void)next; return FALSE; }
static void fault_top_note(const void *addr, ULONG_PTR err, BYTE page, BYTE host, NTSTATUS ret, const void *pc)
{ (void)addr; (void)err; (void)page; (void)host; (void)ret; (void)pc; }

#define pread test_pread
#define mprotect(addr, size, prot) mprotect_range(addr, size, 0, 0)
#include "file_views_funcs.c"
#undef mprotect
#undef pread

static char byte_of(size_t offset) { return (char)(offset * 31 + (offset >> 12) * 7 + 1) | 1; }  /* never 0 */

/* reads as a program does: opens the page by a fault when it isn't there */
static NTSTATUS touch(char *addr, ULONG_PTR kind)
{
    EXCEPTION_RECORD rec = { .NumberParameters = 2, .ExceptionInformation = { kind, (ULONG_PTR)addr } };
    int need = kind == EXCEPTION_WRITE_FAULT ? PROT_WRITE : PROT_READ;
    if (backed[(addr - space) / HOST] && (get_host_page_unix_prot(addr, NULL, NULL, 0, 0) & need)) return STATUS_SUCCESS;
    return virtual_handle_fault(&thread, &rec, NULL);
}
static BOOL waits(const char *addr) { return !backed[(addr - space) / HOST] && (get_page_vprot(addr) & VPROT_DEMAND); }

static struct file_view *add_view(size_t at, size_t size, BYTE vprot)
{
    struct file_view *view = &views[view_count++];
    *view = (struct file_view){ .base = space + at, .size = size, .protect = vprot & ~VPROT_DEMAND };
    set_page_vprot_bits(view->base, size, vprot, 0xff);
    anon_mmap_fixed(view->base, ROUND_SIZE(0, size, host_page_mask), PROT_NONE, 0);
    return view;
}
static struct file_view *add_game_memory(size_t at, size_t size)
{
    return add_view(at, size, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED | VPROT_DEMAND);
}
static struct file_view *add_file(size_t at, const char *path)
{
    struct file_copy *copy = calloc(1, sizeof(*copy));
    struct file_view *view;
    struct stat st;

    if (stat(path, &st) || !copy) abort();
    view = add_view(at, ROUND_SIZE(0, st.st_size, page_mask), VPROT_READ | VPROT_COMMITTED | VPROT_DEMAND);
    copy->path = strdup(path);
    copy->dev = st.st_dev; copy->ino = st.st_ino;
    copy->file_size = st.st_size; copy->file_time = st.st_mtime;
    copy->view = view;
    view->copy = copy;
    list_add_tail(&file_copies, &copy->entry);
    return view;
}
/* every byte of a view, read a page at a time from its end: the file's, then zeros */
static size_t wrong_bytes(struct file_view *view)
{
    size_t size = view->copy->file_size, wrong = 0;
    for (size_t at = view->size; at; at -= PAGE)
    {
        char *page = (char *)view->base + at - PAGE;
        if (touch(page, EXCEPTION_READ_FAULT)) { wrong += PAGE; continue; }
        for (size_t i = 0; i < PAGE; i++)
            wrong += page[i] != (at - PAGE + i < size ? byte_of(at - PAGE + i) : 0);
    }
    return wrong;
}
static void reset(size_t limit)
{
    while (view_count)
    {
        struct file_view *view = &views[--view_count];
        anon_mmap_fixed(view->base, ROUND_SIZE(0, view->size, host_page_mask), PROT_NONE, 0);
        file_view_forget(view);
        shared_view_forget(view);
    }
    memset(vprots, 0, sizeof(vprots));
    limit_bytes = limit;
    file_free_memory(TRUE);
    CHECK(!backed_bytes && !file_resident && list_empty(&file_copies) && !locked, "something is left of the last case");
}

int main(void)
{
    enum { K = 1024, FILE_SIZE = 1896834 };     /* the file that failed: it ends 0xf182 into a 64 KiB unit */
    char path[] = "/tmp/pc5-file-views-XXXXXX";
    static char bytes[FILE_SIZE];
    struct file_view *file, *before, *after;
    int fd = mkstemp(path);

    for (size_t i = 0; i < FILE_SIZE; i++) bytes[i] = byte_of(i);
    if (fd == -1 || write(fd, bytes, FILE_SIZE) != FILE_SIZE) { perror(path); return 1; }
    close(fd);
    setenv("WINE_PS5_READ_VIEWS", "1", 1);
    setenv("WINE_PS5_FILE_KEEP_FREE_MB", "1", 1);
    space = mmap(NULL, SPACE + 256 * K, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    space = (char *)(((uintptr_t)space + 256 * K - 1) & ~(uintptr_t)(256 * K - 1));
    if (!file_buffer_ready()) return 1;

    /* A file's view with a game's memory right before and right after it, sharing its first
     * and last 256 KiB. The game touches its own memory first: the file's pages must go on
     * waiting for the file (they were opened as zeros), and then hold its bytes. */
    reset(SPACE);
    before = add_game_memory(256 * K, 1088 * K);
    file = add_file(1344 * K, path);
    after = add_game_memory(1344 * K + ROUND_SIZE(0, file->size, 0xffff), 1024 * K);
    CHECK(((uintptr_t)file->base & (256 * K - 1)) && ((uintptr_t)after->base & (256 * K - 1)), "no 256 KiB are shared");
    CHECK(!touch((char *)before->base + before->size - 8, EXCEPTION_WRITE_FAULT), "the memory before the file isn't opened");
    CHECK(waits(file->base), "opening the memory before a file's view opened the view's start as well");
    CHECK(!touch(after->base, EXCEPTION_WRITE_FAULT), "the memory after the file isn't opened");
    CHECK(waits((char *)file->base + file->size - 1), "opening the memory after a file's view opened the view's end as well");
    CHECK(!wrong_bytes(file), "a file between a game's memory has wrong bytes");

    /* The other way round: reading the file leaves the game's memory waiting, and it is zeros. */
    reset(SPACE);
    before = add_game_memory(256 * K, 1088 * K);
    file = add_file(1344 * K, path);
    after = add_game_memory(1344 * K + ROUND_SIZE(0, file->size, 0xffff), 1024 * K);
    CHECK(!wrong_bytes(file), "a file has wrong bytes");
    CHECK(waits((char *)before->base + before->size - 1) && waits(after->base), "reading a file opened the memory beside it");
    CHECK(!touch(after->base, EXCEPTION_READ_FAULT) && !*(char *)after->base, "a game's new memory isn't zeros");

    /* Two files side by side: each gets its own bytes. */
    reset(SPACE);
    file = add_file(64 * K, path);
    after = add_file(64 * K + ROUND_SIZE(0, file->size, 0xffff), path);
    CHECK(!touch(after->base, EXCEPTION_READ_FAULT) && waits((char *)file->base + file->size - 1), "a file's read opened its neighbour's end");
    CHECK(!wrong_bytes(file) && !wrong_bytes(after), "files side by side have wrong bytes");

    /* The kernel can't fault: what it is about to read or write is put in place first. */
    reset(SPACE);
    before = add_game_memory(0, 1088 * K);
    file = add_file(1088 * K, path);
    CHECK(!demand_commit_range((char *)before->base + 1000 * K, 88 * K), "a buffer isn't put in place");
    CHECK(waits(file->base), "a buffer before a file's view opened the view");
    CHECK(!demand_commit_range((char *)file->base + 300 * K, 700 * K) && !waits((char *)file->base + 999 * K) &&
          !memcmp((char *)file->base + 300 * K, bytes + 300 * K, 700 * K), "a file's bytes aren't there for the kernel");

    /* A write to a read-only view is still the program's error. */
    CHECK(touch(file->base, EXCEPTION_WRITE_FAULT) == STATUS_ACCESS_VIOLATION, "a write to a read-only view is let through");

    /* Dropped, and read again. One whose protection changed is kept. */
    reset(SPACE);
    file = add_file(64 * K, path);
    CHECK(!wrong_bytes(file) && file_view_drop(file->copy) && !backed_bytes && waits(file->base), "a view isn't dropped");
    CHECK(!wrong_bytes(file), "a view dropped and read again has wrong bytes");
    set_page_vprot_bits((char *)file->base + 64 * K, PAGE, 0, VPROT_READ);
    CHECK(!file_view_drop(file->copy) && backed_bytes, "a view with a page of another protection is dropped");

    /* More files than memory: all of it right, and a game's own memory still gets some. */
    reset(4096 * K);
    for (int i = 0; i < 6; i++) add_file((64 + i * 2048) * K, path);
    before = add_game_memory(16384 * K, 1024 * K);
    for (int round = 0; round < 3; round++)
        for (int i = 0; i < 6; i++) CHECK(!wrong_bytes(&views[i]), "file %d has wrong bytes with little memory", i);
    for (size_t at = 0; at < before->size; at += HOST)
        CHECK(!touch((char *)before->base + at, EXCEPTION_WRITE_FAULT), "a game gets no memory while files hold it");
    CHECK(file_dropped_bytes, "nothing was dropped");

    /* A read that ends before the file does is an error, not zeros; the next one can succeed. */
    reset(SPACE);
    file = add_file(64 * K, path);
    file_ends_early = 1;
    fd = dup(2);
    if (!freopen("/dev/null", "w", stderr)) return 1;   /* the log line this makes */
    CHECK(touch(file->base, EXCEPTION_READ_FAULT) == STATUS_ACCESS_VIOLATION && waits(file->base), "a read that ended early gave zeros");
    file_ends_early = 0;
    dup2(fd, 2);
    close(fd);
    CHECK(!wrong_bytes(file), "a file isn't read after a read that failed");

    /* Wine patch 1129 (#1079): a large shared section's memory is taken as it is used, a
     * chunk at a time, and every view of it shows the same memory. Top Spin 4 Recomp maps
     * views of one 8 GB section over each other; all of a 1 GB view taken at once from the
     * console's system pool froze the console. Here: a 2 MB section of 256 KiB chunks, a
     * committed view of all of it, a view of its first 1 MB at another address, and a
     * reserved view (SEC_RESERVE, nothing committed) of its second 1 MB. */
    {
        enum { CHUNK = 256 * K, SECTION = 8 * CHUNK };
        struct { ULONGLONG magic, chunk, size, count; } header = { 0x505335444D454D4CULL, CHUNK, SECTION, 8 };
        char table[] = "/tmp/pc5-shared-section-XXXXXX";
        struct shared_backing *shared;
        struct file_view *all, *alias, *reserved, *game;
        volatile char *a, *b;
        int tfd = mkstemp(table);

        phys_fd = memfd_create("pc5-direct-memory", 0);
        if (tfd == -1 || phys_fd == -1 || ftruncate(phys_fd, PHYS) || ftruncate(tfd, sizeof(header) + 8 * 8) ||
            pwrite(tfd, &header, sizeof(header), 0) != sizeof(header)) { perror(table); return 1; }
        unlink(table);
        reset(SPACE);
        CHECK(!shared_prepare(tfd, 0, SECTION, &shared) && shared, "a shared section's table isn't known");
        all = add_view(32 << 20, SECTION, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED | VPROT_DEMAND);
        all->shared = shared;
        CHECK(!shared_prepare(tfd, 0, SECTION / 2, &shared) && shared, "a view of half of it isn't taken");
        game = add_game_memory((40 << 20) - 512 * K, 512 * K);
        alias = add_view(40 << 20, SECTION / 2, VPROT_READ | VPROT_WRITE | VPROT_COMMITTED | VPROT_DEMAND);
        alias->shared = shared;
        CHECK(!shared_prepare(tfd, SECTION / 2, SECTION / 2, &shared) && shared, "a reserved view isn't taken");
        reserved = add_view(48 << 20, SECTION / 2, VPROT_READ | VPROT_WRITE | VPROT_DEMAND);
        reserved->shared = shared;
        CHECK(shared_prepare(tfd, SECTION, CHUNK, &shared) == STATUS_INVALID_PARAMETER,
              "a view past the section's end is taken");
        CHECK(!backed_bytes && !phys_taken, "mapping the views took memory");
        a = all->base;
        b = alias->base;

        /* a write in one view is in the other, from the same chunk; nothing else is taken */
        CHECK(!touch((char *)a + 300 * K, EXCEPTION_WRITE_FAULT), "a committed page of a shared view isn't opened");
        a[300 * K] = 0x5a;
        CHECK(phys_taken == 1 && backed_bytes == CHUNK, "a fault took %zu chunks, %zu bytes", phys_taken, backed_bytes);
        CHECK(!touch((char *)b + 300 * K, EXCEPTION_READ_FAULT) && b[300 * K] == 0x5a && phys_taken == 1,
              "the other view doesn't show the same memory");
        b[301 * K] = 0x6b;
        CHECK(a[301 * K] == 0x6b && !a[299 * K], "a write in the other view isn't in the first, or it isn't zeros");

        /* a page not committed is the program's error, and takes nothing */
        CHECK(touch(reserved->base, EXCEPTION_READ_FAULT) == STATUS_ACCESS_VIOLATION &&
              waits(reserved->base) && phys_taken == 1, "a page not committed in a reserved view is opened");
        /* the same pages committed through the reserved view: the first view's memory */
        set_page_vprot_bits(reserved->base, CHUNK, VPROT_COMMITTED, 0);
        CHECK(!touch((char *)a + SECTION / 2, EXCEPTION_WRITE_FAULT), "the first view's second half isn't opened");
        a[SECTION / 2 + 5] = 0x7c;
        CHECK(!touch((char *)reserved->base + 5, EXCEPTION_READ_FAULT) &&
              ((volatile char *)reserved->base)[5] == 0x7c && phys_taken == 2, "a reserved view's committed page isn't the section's");

        /* the kernel can't fault: put in place first, the section's memory, not the view's */
        CHECK(!touch((char *)a, EXCEPTION_WRITE_FAULT) && phys_taken == 3, "the first chunk isn't opened");
        a[3] = 0x11;
        CHECK(!demand_commit_range((char *)game->base + 256 * K, 512 * K), "a buffer across a shared view isn't put in place");
        CHECK(backed[((char *)game->base + 256 * K - space) / HOST] && b[3] == 0x11 && phys_taken == 3,
              "a buffer from a game's memory into a shared view gave the view memory of its own");
        CHECK(!demand_commit_range((char *)reserved->base + CHUNK, CHUNK) && waits((char *)reserved->base + CHUNK) &&
              phys_taken == 3, "a buffer in pages not committed took memory");

        /* direct memory runs out: the fault fails, the page waits, the chunk isn't marked */
        {
            size_t next = phys_next;
            phys_next = PHYS;
            fd = dup(2);
            if (!freopen("/dev/null", "w", stderr)) return 1;   /* the log line this makes */
            CHECK(touch((char *)a + 7 * CHUNK, EXCEPTION_WRITE_FAULT) == STATUS_ACCESS_VIOLATION &&
                  waits((char *)a + 7 * CHUNK), "a fault without memory opened the page");
            dup2(fd, 2);
            close(fd);
            phys_next = next;
            CHECK(!touch((char *)a + 7 * CHUNK, EXCEPTION_WRITE_FAULT) && phys_taken == 4 && !a[7 * CHUNK],
                  "the page isn't opened once there is memory");
        }
        reset(SPACE);
        close(tfd);
    }

    reset(SPACE);
    unlink(path);
    printf("test_wine_file_views: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
