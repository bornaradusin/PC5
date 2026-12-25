/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's host check of Wine patch 1127: on the PS5 (16 KiB host pages) a write that runs hot
 * beside a read-only page in its host page is reported at that page (Wine patch 0974); when no
 * vectored handler takes that report, the exception dispatcher asks the unix side, which lets
 * the host page take writes, and the write runs again, as on Windows, where it raises nothing.
 * tests/test.sh takes subpage_forget, subpage_whole, subpage_keep_whole and
 * virtual_subpage_unclaimed from Wine's dlls/ntdll/unix/virtual.c, subpage_unclaimed from
 * dlls/ntdll/exception.c and its parameters from dlls/ntdll/unixlib.h, with prospero-win's
 * patches applied, into subpage_funcs.c, and builds this around them: a thread, a host page
 * and a unix call of its own. */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int BOOL;
typedef int LONG;
typedef unsigned int DWORD;
typedef long NTSTATUS;
typedef uintptr_t ULONG_PTR, UINT_PTR;
typedef uint64_t ULONG64;
typedef uint64_t unixlib_handle_t;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xc0000001)
#define EXCEPTION_ACCESS_VIOLATION 0xc0000005u
#define EXCEPTION_READ_FAULT 0
#define EXCEPTION_WRITE_FAULT 1
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ROUND_ADDR(addr, mask) ((void *)((UINT_PTR)(addr) & ~(UINT_PTR)(mask)))
#define TRACE(...) ((void)0)
#define MESSAGE(...) (messages_shown++)
typedef struct
{
    DWORD ExceptionCode, ExceptionFlags;
    void *ExceptionRecord, *ExceptionAddress;
    DWORD NumberParameters;
    ULONG_PTR ExceptionInformation[15];
} EXCEPTION_RECORD;
struct thread_data { void *subpage_report, *subpage_report_pc; };

static const size_t page_size = 0x1000, host_page_size = 0x4000, host_page_mask = 0x3fff;
static struct thread_data thread, *current = &thread;
static int messages_shown, mprotect_calls, mprotect_fails, unix_calls, locked;
static void *mprotect_base;
static size_t mprotect_size;
static int virtual_mutex;
static unixlib_handle_t __wine_unixlib_handle = 1;

static struct thread_data *get_thread_data(void) { return current; }
static LONG InterlockedIncrement(LONG *value) { return ++*value; }
static void server_enter_uninterrupted_section(int *mutex, sigset_t *sigset) { (void)mutex; (void)sigset; locked++; }
static void server_leave_uninterrupted_section(int *mutex, sigset_t *sigset) { (void)mutex; (void)sigset; locked--; }
static int mprotect_range(void *base, size_t size, int set, int clear)
{
    (void)set; (void)clear;
    mprotect_calls++; mprotect_base = base; mprotect_size = size;
    return mprotect_fails ? -1 : 0;
}
static NTSTATUS __wine_unix_call(unixlib_handle_t handle, unsigned int code, void *args);
#define WINE_UNIX_CALL(code, args) __wine_unix_call(__wine_unixlib_handle, (code), (args))

#include "subpage_funcs.c"

/* The unix call, as ntdll's table makes it: unix_subpage_unclaimed is virtual_subpage_unclaimed. */
static NTSTATUS __wine_unix_call(unixlib_handle_t handle, unsigned int code, void *args)
{
    (void)handle;
    unix_calls++;
    return code == unix_subpage_unclaimed ? virtual_subpage_unclaimed(args) : STATUS_UNSUCCESSFUL;
}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static EXCEPTION_RECORD write_fault(ULONG_PTR addr, ULONG_PTR pc, ULONG_PTR access)
{
    EXCEPTION_RECORD rec;
    memset(&rec, 0, sizeof(rec));
    rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    rec.ExceptionAddress = (void *)pc;
    rec.NumberParameters = 2;
    rec.ExceptionInformation[0] = access;
    rec.ExceptionInformation[1] = addr;
    return rec;
}

int main(void)
{
    /* What the log of #971 showed: mov [rcx+0x10], rbx at 0x102863eaca writes 0x1028684998, a
     * writable page; the read-only page beside it, 0x1028686000, shares its host page
     * 0x1028684000, and the write was reported there. */
    char *host = (char *)(UINT_PTR)0x1028684000ull, *readonly = host + 0x2000;
    ULONG_PTR pc = 0x102863eacaull;
    EXCEPTION_RECORD rec;

    thread.subpage_report = readonly; thread.subpage_report_pc = (void *)pc;
    rec = write_fault((ULONG_PTR)readonly, pc, EXCEPTION_WRITE_FAULT);
    CHECK(subpage_unclaimed(&rec), "an unclaimed report runs the write again");
    CHECK(mprotect_calls == 1 && mprotect_base == host && mprotect_size == host_page_size,
          "its host page is protected again: %d %p %#zx", mprotect_calls, mprotect_base, mprotect_size);
    CHECK(subpage_whole(host), "the host page keeps its pages' union");
    CHECK(!thread.subpage_report && !thread.subpage_report_pc, "the report is answered once");
    CHECK(!locked && messages_shown == 1, "the lock is let go (%d) and the log says it (%d)", locked, messages_shown);
    CHECK(!subpage_unclaimed(&rec), "the same exception again is the program's");

    /* A protection change in the host page splits it again, as for a hot read. */
    subpage_forget(readonly, page_size);
    CHECK(!subpage_whole(host), "a protection change splits the host page again");

    /* A write fault this thread got for anything else is the program's: another instruction, another
     * page, no report at all, a read, another thread's report. */
    mprotect_calls = 0;
    thread.subpage_report = readonly; thread.subpage_report_pc = (void *)pc;
    rec = write_fault((ULONG_PTR)readonly, pc + 4, EXCEPTION_WRITE_FAULT);
    CHECK(!subpage_unclaimed(&rec) && thread.subpage_report == readonly, "another instruction's write");
    rec = write_fault((ULONG_PTR)readonly + 0x1000, pc, EXCEPTION_WRITE_FAULT);
    CHECK(!subpage_unclaimed(&rec), "a write to another page");
    unix_calls = 0;
    rec = write_fault((ULONG_PTR)readonly, pc, EXCEPTION_READ_FAULT);
    CHECK(!subpage_unclaimed(&rec) && !unix_calls, "a read isn't asked about");
    rec = write_fault((ULONG_PTR)readonly, pc, EXCEPTION_WRITE_FAULT);
    rec.ExceptionCode = 0xc0000096u;   /* a privileged instruction */
    CHECK(!subpage_unclaimed(&rec) && !unix_calls, "another exception isn't asked about");
    {
        struct thread_data other = { 0 };
        current = &other;
        rec = write_fault((ULONG_PTR)readonly, pc, EXCEPTION_WRITE_FAULT);
        CHECK(!subpage_unclaimed(&rec), "another thread's report");
        current = &thread;
    }
    CHECK(!mprotect_calls && !subpage_whole(host), "none of them changed the host page");
    thread.subpage_report = NULL; thread.subpage_report_pc = NULL;
    rec = write_fault(0, 0, EXCEPTION_WRITE_FAULT);
    CHECK(!subpage_unclaimed(&rec), "no report, a write at 0");

    /* When the host page can't be protected again, the exception is the program's, as before. */
    mprotect_fails = 1;
    thread.subpage_report = readonly; thread.subpage_report_pc = (void *)pc;
    rec = write_fault((ULONG_PTR)readonly, pc, EXCEPTION_WRITE_FAULT);
    CHECK(!subpage_unclaimed(&rec) && !locked, "a failed protection");

    /* Without ntdll's unix side (a PE ntdll on its own) nothing is asked. */
    mprotect_fails = 0; __wine_unixlib_handle = 0; unix_calls = 0;
    thread.subpage_report = readonly; thread.subpage_report_pc = (void *)pc;
    CHECK(!subpage_unclaimed(&rec) && !unix_calls, "no unix side");

    printf("test_wine_subpage_unclaimed: a write reported beside a read-only page that no vectored handler takes "
           "runs again: %s\n", fails ? "FAILED" : "passed");
    return fails != 0;
}
