/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Files mapped by many threads while their views are read in pieces and dropped (Wine patch
 * 1128), beside memory of the program's own that comes and goes. Every byte read must be the
 * file's. Run by tests/test_wine_file_views.py.
 *
 *     wine_file_views.exe SECONDS
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { FILES = 160, READERS = 12, CHURNERS = 2, KB = 1024, MB = 1024 * 1024 };
static struct { SRWLOCK lock; char *base; uint32_t size, offset; } views[FILES];
static char folder[MAX_PATH];
static volatile LONG bad, checks, stop;

#define FAIL(...) do { if (InterlockedIncrement(&bad) <= 20) { printf("FAIL " __VA_ARGS__); putchar('\n'); fflush(stdout); } } while (0)

static uint32_t value(int file, uint32_t offset)
{
    uint32_t x = offset * 2654435761u + file * 40503u + 1;
    return x ^ (x >> 13);
}
static uint32_t file_size(int file) { return 3 * MB + (file % 7) * 300 * KB + (file % 5) * 4936; }
static void name_of(char *path, const char *kind, int file) { snprintf(path, MAX_PATH, "%s\\%s%03d.bin", folder, kind, file); }
static uint32_t random_of(uint32_t *seed) { return *seed = *seed * 1664525 + 1013904223; }

static void map_file(int file, uint32_t offset)
{
    char path[MAX_PATH];
    HANDLE handle, mapping;

    name_of(path, "f", file);
    handle = CreateFileA(path, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL);
    mapping = CreateFileMappingA(handle, NULL, PAGE_READONLY, 0, 0, NULL);
    views[file].base = MapViewOfFile(mapping, FILE_MAP_READ, 0, offset, 0);
    views[file].offset = offset;
    views[file].size = file_size(file) - offset;
    if (!views[file].base) FAIL("map file %d: error %lu", file, GetLastError());
    CloseHandle(mapping);
    CloseHandle(handle);
}
/* step: 4 for every value */
static void check_range(int file, uint32_t at, uint32_t length, uint32_t step)
{
    for (uint32_t i = at; i + 4 <= at + length; i += step)
    {
        uint32_t got = *(volatile uint32_t *)(views[file].base + i), want = value(file, views[file].offset + i);
        if (got != want) { FAIL("file %d at %u: %08x, not %08x", file, views[file].offset + i, got, want); return; }
    }
    InterlockedIncrement(&checks);
}
static void check_all(int first, int end, uint32_t step)
{
    for (int file = first; file < end; file++) check_range(file, 0, views[file].size & ~3u, step);
}

/* the kernel reads from the view */
static void write_out(int file, uint32_t at)
{
    static __thread uint32_t back[64 * KB];
    char path[MAX_PATH];
    HANDLE handle;
    DWORD done = 0;

    if (at + sizeof(back) > views[file].size) return;
    name_of(path, "out", (int)GetCurrentThreadId());
    handle = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (!WriteFile(handle, views[file].base + at, sizeof(back), &done, NULL) || done != sizeof(back))
        FAIL("write from file %d's view: error %lu", file, GetLastError());
    SetFilePointer(handle, 0, NULL, FILE_BEGIN);
    ReadFile(handle, back, sizeof(back), &done, NULL);
    for (uint32_t i = 0; i < done / 4; i++)
        if (back[i] != value(file, views[file].offset + at + i * 4)) { FAIL("written from file %d", file); break; }
    CloseHandle(handle);
}
static void query(int file)
{
    MEMORY_BASIC_INFORMATION info;

    if (!VirtualQuery(views[file].base, &info, sizeof(info)) || info.State != MEM_COMMIT || info.Type != MEM_MAPPED ||
        info.Protect != PAGE_READONLY || info.RegionSize != ((views[file].size + 4095) & ~4095u))
        FAIL("file %d's view is described as state %lx, protection %lx, %llu bytes", file, info.State, info.Protect,
             (unsigned long long)info.RegionSize);
}

static DWORD WINAPI reader(void *number)
{
    uint32_t seed = (uint32_t)(uintptr_t)number * 7919 + 1;

    while (!stop)
    {
        uint32_t random = random_of(&seed), action = (random >> 20) % 100, length = action < 20 ? 512 * KB : 4 * KB, at;
        int file = (random >> 8) % FILES;

        if (action < 6)
        {
            AcquireSRWLockExclusive(&views[file].lock);
            UnmapViewOfFile(views[file].base);
            map_file(file, action & 1 ? 64 * KB : 0);
            ReleaseSRWLockExclusive(&views[file].lock);
            continue;
        }
        AcquireSRWLockShared(&views[file].lock);
        at = random * 31u % (views[file].size - length) & ~3u;
        if (views[file].base) check_range(file, at, length, action < 20 ? 64 : 4);
        if (views[file].base && action == 60) write_out(file, at);
        if (views[file].base && action == 70) query(file);
        if (views[file].base && action >= 97)       /* the end, and the zeros after it */
        {
            check_range(file, (views[file].size & ~3u) - 60 * KB, 60 * KB, 4);
            for (uint32_t i = views[file].size; i & 4095; i++)
                if (views[file].base[i]) { FAIL("file %d has something after its end", file); break; }
        }
        ReleaseSRWLockShared(&views[file].lock);
    }
    return 0;
}

/* Memory of the program's own, over 1 MB: committed on demand on the console, and of sizes that
 * put it next to views within the 256 KiB opened at a time (what gave a file's end as zeros). */
static DWORD WINAPI churner(void *number)
{
    uint32_t seed = (uint32_t)(uintptr_t)number * 104729 + 7;
    char *blocks[24] = { NULL };

    while (!stop)
    {
        uint32_t random = random_of(&seed), size = MB + 64 * KB * ((random >> 16) % 5);
        int i = (random >> 9) % 24;

        if (blocks[i]) { VirtualFree(blocks[i], 0, MEM_RELEASE); blocks[i] = NULL; continue; }
        if (!(blocks[i] = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))) { FAIL("no memory"); continue; }
        for (uint32_t at = 0; at < size; at += 4 * KB)
        {
            if (*(uint32_t *)(blocks[i] + at)) { FAIL("new memory isn't zeros"); break; }
            *(uint32_t *)(blocks[i] + at) = 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    static uint32_t bytes[5 * MB / 4];
    HANDLE threads[READERS + CHURNERS];
    char path[MAX_PATH], other[MAX_PATH];
    DWORD done, old;

    GetTempPathA(sizeof(folder), folder);
    strcat(folder, "pc5views");
    CreateDirectoryA(folder, NULL);
    for (int file = 0; file < FILES; file++)
    {
        HANDLE handle;
        for (uint32_t i = 0; i < file_size(file) / 4; i++) bytes[i] = value(file, i * 4);
        name_of(path, "f", file);
        handle = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (!WriteFile(handle, bytes, file_size(file), &done, NULL)) FAIL("make file %d: error %lu", file, GetLastError());
        CloseHandle(handle);
        InitializeSRWLock(&views[file].lock);
        map_file(file, 0);
    }
    for (int i = 0; i < READERS + CHURNERS; i++)
        threads[i] = CreateThread(NULL, 0, i < READERS ? reader : churner, (void *)(uintptr_t)(i + 1), 0, NULL);
    Sleep((argc > 1 ? atoi(argv[1]) : 20) * 1000);
    stop = 1;
    WaitForMultipleObjects(READERS + CHURNERS, threads, TRUE, INFINITE);

    /* a part closed and opened again, with everything else read in between */
    if (!VirtualProtect(views[3].base + MB, 8 * KB, PAGE_NOACCESS, &old) || old != PAGE_READONLY) FAIL("close a part");
    check_all(10, FILES, 4096);
    if (!VirtualProtect(views[3].base + MB, 8 * KB, PAGE_READONLY, &old) || old != PAGE_NOACCESS) FAIL("open it again");
    check_all(3, 4, 4);

    /* renamed, and deleted, while mapped: what isn't read yet is still the file's */
    for (int file = 20; file < 24; file++)
    {
        name_of(path, "f", file);
        name_of(other, "moved", file);
        if (!MoveFileA(path, other)) FAIL("rename file %d: error %lu", file, GetLastError());
        name_of(path, "f", file + 10);
        DeleteFileA(path);
    }
    check_all(50, FILES, 4096);
    check_all(20, 34, 4);

    for (int file = 0; file < FILES; file++)
    {
        if (!UnmapViewOfFile(views[file].base)) FAIL("unmap file %d", file);
        name_of(path, "f", file);
        DeleteFileA(path);
        name_of(path, "moved", file);
        DeleteFileA(path);
    }
    RemoveDirectoryA(folder);
    printf("%s %ld checks, %ld failed\n", bad ? "FAILED" : "PASS", checks, bad);
    return bad != 0;
}
