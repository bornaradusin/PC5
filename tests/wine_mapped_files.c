/* SPDX-License-Identifier: GPL-3.0-or-later
 * A program that maps many files and keeps them mapped, as a game that streams
 * its asset bundles does. Each mapping makes the Wine server duplicate the
 * file's descriptor; this checks that those duplicates are parked too, and that
 * every mapping and view still works afterwards.
 *
 *   mapped_files.exe MODE COUNT
 *     keep       the file handle, the mapping and the view are all kept
 *     closefile  the file handle is closed after mapping
 *     views      both handles are closed, only the view is kept
 *     write      writable mappings, written through the view after all are mapped
 *     rename     every file renamed while mapped, then mapped again
 *
 * It prints "mapped N" and waits for a line on stdin (so the server's
 * descriptors can be counted), then checks and prints PASS. */
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIZE 65536

#define CHECK(x, ...) do { if (!(x)) { printf("FAIL line %d (error %lu): ", __LINE__, GetLastError()); \
    printf(__VA_ARGS__); printf("\n"); fflush(stdout); ExitProcess(1); } } while (0)

static void name_of(char *out, int i, const char *ext)
{
    sprintf(out, "mapped\\f%05d.%s", i, ext);
}

static void fill(char *data, int i)
{
    int k;
    for (k = 0; k < SIZE; k++) data[k] = (char)(i * 7 + k * 13);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "keep";
    int n = argc > 2 ? atoi(argv[2]) : 600, i;
    int writing = !strcmp(mode, "write");
    HANDLE *files = calloc(n, sizeof(*files)), *maps = calloc(n, sizeof(*maps));
    char **views = calloc(n, sizeof(*views));
    static char data[SIZE], read_back[SIZE];
    char path[MAX_PATH], other[MAX_PATH], line[16];
    DWORD done;

    CreateDirectoryA("mapped", NULL);
    for (i = 0; i < n; i++)
    {
        HANDLE f;
        name_of(path, i, "bin");
        f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        CHECK(f != INVALID_HANDLE_VALUE, "create %s", path);
        fill(data, i);
        CHECK(WriteFile(f, data, SIZE, &done, NULL) && done == SIZE, "write %s", path);
        CloseHandle(f);
    }

    for (i = 0; i < n; i++)
    {
        name_of(path, i, "bin");
        files[i] = CreateFileA(path, GENERIC_READ | (writing ? GENERIC_WRITE : 0),
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        CHECK(files[i] != INVALID_HANDLE_VALUE, "open file %d of %d", i, n);
        maps[i] = CreateFileMappingA(files[i], NULL, writing ? PAGE_READWRITE : PAGE_READONLY, 0, 0, NULL);
        CHECK(maps[i] != NULL, "mapping of file %d of %d", i, n);
        views[i] = MapViewOfFile(maps[i], writing ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, 0);
        CHECK(views[i] != NULL, "view of file %d of %d", i, n);
        if (strcmp(mode, "keep") && strcmp(mode, "rename")) { CloseHandle(files[i]); files[i] = NULL; }
        if (!strcmp(mode, "views")) { CloseHandle(maps[i]); maps[i] = NULL; }
    }

    printf("mapped %d\n", n);
    fflush(stdout);
    if (!fgets(line, sizeof(line), stdin)) line[0] = 0;

    if (!strcmp(mode, "rename"))
        for (i = 0; i < n; i++)
        {
            name_of(path, i, "bin");
            name_of(other, i, "ren");
            DeleteFileA(other);
            CHECK(MoveFileA(path, other), "rename file %d", i);
        }

    for (i = 0; i < n; i++)
    {
        fill(data, i);
        CHECK(!memcmp(views[i], data, SIZE), "the view of file %d changed", i);
        if (maps[i])
        {
            char *again = MapViewOfFile(maps[i], FILE_MAP_READ, 0, 0, 0);
            CHECK(again != NULL, "a second view of file %d", i);
            CHECK(!memcmp(again, data, SIZE), "a second view of file %d reads something else", i);
            UnmapViewOfFile(again);
        }
        /* the view's file keeps its name, with and without its handles */
        {
            char mapped_name[MAX_PATH], want[32];
            sprintf(want, "f%05d.%s", i, !strcmp(mode, "rename") ? "ren" : "bin");
            CHECK(GetMappedFileNameA(GetCurrentProcess(), views[i], mapped_name, sizeof(mapped_name)),
                  "name of view %d", i);
            if (strcmp(mode, "rename")) CHECK(strstr(mapped_name, want) != NULL, "view %d is of %s", i, mapped_name);
        }
        if (files[i])
        {
            LARGE_INTEGER zero = {0};
            /* a second mapping of a file whose first mapping's descriptor is parked */
            HANDLE second = CreateFileMappingA(files[i], NULL, PAGE_READONLY, 0, 0, NULL);
            char *view;
            CHECK(second != NULL, "a second mapping of file %d", i);
            view = MapViewOfFile(second, FILE_MAP_READ, 0, 0, 0);
            CHECK(view != NULL && !memcmp(view, data, SIZE), "the second mapping of file %d", i);
            UnmapViewOfFile(view);
            CloseHandle(second);
            CHECK(SetFilePointerEx(files[i], zero, NULL, FILE_BEGIN), "seek %d", i);
            CHECK(ReadFile(files[i], read_back, SIZE, &done, NULL) && done == SIZE, "read through handle %d", i);
            CHECK(!memcmp(read_back, data, SIZE), "handle %d reads something else", i);
        }
    }

    if (writing)
    {
        for (i = 0; i < n; i++)
        {
            memset(views[i], 'A' + i % 26, 100);
            CHECK(FlushViewOfFile(views[i], 0), "flush view %d", i);
        }
        for (i = 0; i < n; i++)
        {
            HANDLE f;
            name_of(path, i, "bin");
            f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            CHECK(f != INVALID_HANDLE_VALUE, "open written file %d", i);
            CHECK(ReadFile(f, read_back, 100, &done, NULL) && done == 100, "read written file %d", i);
            CHECK(read_back[0] == 'A' + i % 26 && read_back[99] == 'A' + i % 26, "file %d lost its write", i);
            CloseHandle(f);
        }
    }

    /* what the game could no longer do: open and map one more, and load a library */
    {
        HANDLE f = CreateFileA("mapped\\one-more.bin", GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        CHECK(f != INVALID_HANDLE_VALUE, "one more file");
        CloseHandle(f);
        CHECK(LoadLibraryA("msimg32.dll") != NULL, "loading msimg32.dll");
    }

    for (i = 0; i < n; i++)
    {
        UnmapViewOfFile(views[i]);
        if (maps[i]) CloseHandle(maps[i]);
        if (files[i]) CloseHandle(files[i]);
        name_of(path, i, !strcmp(mode, "rename") ? "ren" : "bin");
        CHECK(DeleteFileA(path), "delete file %d once it is no longer mapped", i);
    }
    printf("PASS %s %d\n", mode, n);
    return 0;
}
