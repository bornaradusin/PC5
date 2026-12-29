/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: keeping prospero-win's logs (<root>/logs) for a report. Each session
 * (PC5's, or a game's) writes session-N.log while it runs, since a crash
 * can't write its log afterwards. When PC5 opens it reads the sessions that
 * have ended. One with a problem is kept as a zip named for when and what
 * (issue-2026-10-22_18-47_grand-theft-auto-iv.zip), with the files the game
 * itself wrote while it ran (its own logs, crash reports and dumps) and a
 * page saying what PC5 saw. A game's newest session is kept the same way
 * (log-...zip) even when nothing went wrong, so a problem without a crash
 * still has its log; older ones of that game, and PC5's own sessions that
 * went well, are deleted. Logs older than seven days go, whatever they hold. */
#ifndef PC5_LOGS_H
#define PC5_LOGS_H
#include "pc5.h"

enum { PC5_LOG_DAYS = 7 };

typedef enum Pc5LogProblem {
    PC5_LOG_FINE,
    PC5_LOG_CRASHED,          /* the process ended without closing its log */
    PC5_LOG_GAME_CRASHED,     /* Wine reported an unhandled exception */
    PC5_LOG_NO_PICTURE,       /* the game closed within a minute, having shown nothing */
    PC5_LOG_FORCED,           /* the game didn't close when asked and was ended */
    PC5_LOG_PC5_PROBLEM,      /* PC5 logged a problem (an install or uninstall that failed) */
    PC5_LOG_CLOSED_EARLY,     /* the game closed by itself within a minute, for a reason PC5 found (cause) */
} Pc5LogProblem;

/* What likely went wrong, when the log shows it: what a player can act on. */
typedef enum Pc5LogCause {
    PC5_CAUSE_NONE,
    PC5_CAUSE_INSTALLER,      /* it tried to start an installer (vc_redist.x64.exe), which can't run on the console */
    PC5_CAUSE_COPY_FILES,     /* its copy loaded files that aren't the game's as its store ships it (OnlineFix64.dll) */
    PC5_CAUSE_NO_OPENGL,      /* its OpenGL never started: it drew with no rendering context */
    PC5_CAUSE_CRASH_REPORT,   /* the game's own crash report (Unreal's CrashContext) says what it was */
    PC5_CAUSE_MISSING_DLL,    /* its program couldn't load: a DLL it needs is nowhere (mfc100u.dll, Kenshi) */
    PC5_CAUSE_WRONG_DLL,      /* a DLL it loads is of the other kind, 32-bit for a 64-bit game (c000007b) */
    PC5_CAUSE_ANTI_CHEAT,     /* it loaded or started an anti-cheat (Easy Anti-Cheat), which needs Windows' kernel */
    PC5_CAUSE_STORE_APP,      /* it needs its store's app running (Ubisoft Connect's uplay_r1_loader64.dll) */
    PC5_CAUSE_OUT_OF_MEMORY,  /* the console ran out of memory ("Internal Memory is running out", then bad_alloc) */
    PC5_CAUSE_NO_SUD,         /* Direct system calls on, but the kstuff running can't handle them (#903) */
    PC5_CAUSE_STEAM_LIBRARY,  /* its Steam library crashed as it loaded (a stand-in of the copy's own, #1003) */
    PC5_CAUSE_DIRECT_CALLS,   /* it made a system call directly with Direct system calls off: the console closed it (#1038) */
    PC5_CAUSE_GODOT_OPENGL,   /* a Godot 4 game crashed in OpenGL (Mesa): PC5 starts it with Direct3D 12 from then on (#1037) */
    PC5_CAUSE_GODOT_D3D12,    /* ... and didn't start with Direct3D 12 either: PC5 starts it with OpenGL again */
} Pc5LogCause;

typedef struct Pc5LogIssue {
    Pc5LogProblem problem;
    char profile[PC5_ID];     /* the game's id, or "launcher" for PC5 */
    char detail[200];         /* Wine's line about the crash, or PC5's problem */
    char file[PC5_PATH];      /* where the log is kept */
    int64_t time;             /* when the session began (seconds since 1970) */
    int64_t ended;            /* about when its last line was written */
    int closed;               /* it has its end line (it didn't stop half-way) */
    char prefix[PC5_PATH];    /* the game's Wine prefix, as its log names it, or "" */
    char exe[PC5_PATH];       /* the program Wine ran (C:\Games\...), or "" */
    char arguments[512];      /* the launch options it was given (launch.txt or PC5's own), or "" */
    char firmware[32];        /* the console's, as the log names it, or "" */
    int files;                /* the game's own files kept with the log */
    Pc5LogCause cause;
    char cause_what[160];     /* the installer's or file's name, or the crash report's message */
    int godot4;               /* a Godot 4.3 or newer game ("Godot Engine v4.3"): one that can draw with Direct3D 12 */
    int shown;                /* it showed a picture */
} Pc5LogIssue;

/* What a session's log says: the problem, if any. */
Pc5LogProblem pc5_log_classify(const char *text, size_t length, Pc5LogIssue *issue);

/* What the console's kernel messages of the session (kernel) add to what its log (text) says:
 * the game's program made a system call directly ("PPRBUG-22859: the process pid=99 directly
 * issued a syscall 54"), the process the log's first line names, with Direct system calls off,
 * so the console closed it (#1038). Only when the log itself names no cause. */
void pc5_log_kernel_cause(const char *text, size_t length, const char *kernel, size_t kernel_length, Pc5LogIssue *issue);

/* How PC5 starts a Godot 4 game (#1037: Mortal Kombat Platinum's OpenGL, Mesa's, crashes), kept
 * in prefixes/<id>/pc5/godot.txt: as the game chooses (OpenGL, as PC5 gives Godot games), with
 * Direct3D 12 after it crashed in OpenGL (PC5_GODOT_D3D12_OPTIONS before its arguments, unless
 * they name a drawing themselves), or with OpenGL again when Direct3D 12 didn't start either
 * (once: it doesn't go back and forth). launch.txt is the player's: PC5 doesn't write it. */
typedef enum Pc5GodotDrawing { PC5_GODOT_AS_IT_IS, PC5_GODOT_D3D12, PC5_GODOT_OPENGL_AGAIN } Pc5GodotDrawing;
#define PC5_GODOT_D3D12_OPTIONS "--rendering-method forward_plus --rendering-driver d3d12"
Pc5GodotDrawing pc5_godot_drawing(const char *root, const char *id);
int pc5_godot_drawing_set(const char *root, const char *id, Pc5GodotDrawing drawing);
/* What a game's session (issue) changes of its drawing (now): Direct3D 12 after an OpenGL crash;
 * OpenGL again after Direct3D 12 given by PC5 crashed or closed before it showed anything, or in
 * its first minute, for no other cause. */
Pc5GodotDrawing pc5_godot_after(const Pc5LogIssue *issue, Pc5GodotDrawing now);
/* 1 when arguments name Godot's drawing (--rendering-driver, --rendering-method). */
int pc5_godot_names_drawing(const char *arguments);
/* A Godot 4 game's OpenGL crash from before PC5 knew to switch (an earlier version kept its log,
 * #1037): when PC5 hasn't decided for the game yet (no godot.txt) and its newest kept log, of the
 * week PC5 keeps, is a problem's (issue-...) that shows that crash, Direct3D 12 from this start
 * on, kept in godot.txt as after a session now. A session that went well since is the newer log,
 * so a game that works now stays as it is. 1 when it switched, else 0. */
int pc5_godot_earlier(const char *root, const char *id);

/* Where a DLL Wine doesn't have comes from, for a player to look for it: "Microsoft Visual C++
 * 2010's MFC" for mfc100u.dll; "" when PC5 doesn't know. */
void pc5_dll_from(const char *dll, char *out, size_t size);

/* A game's own text file, before it goes into a report on GitHub: the IDs it holds for the
 * player's machine or account blanked with zeros, the length kept (Unreal's crash report's
 * MachineId, LoginId, EpicAccountId and UserName; an analytics log's session_id, user_id ...). */
void pc5_logs_scrub_ids(unsigned char *data, size_t length);

/* What PC5 saw, in a few words ("stopped with an error"), for a report. */
const char *pc5_log_problem_text(Pc5LogProblem problem);

/* What a session's log shows that a report needs, a line each ("A DLL it needs isn't there: ..."),
 * added to out under "What the log shows:" for about.txt. Read when the log is kept, after the
 * game has closed: nothing while it runs. */
void pc5_log_notes(const char *text, size_t length, Pc5Buf *out);
/* The likely cause in a sentence, for a report and about.txt ("the game tried to start
 * vc_redist.x64.exe, an installer, which can't run on the console"); "" for none. */
void pc5_log_cause_text(const Pc5LogIssue *issue, char *out, size_t size);

/* Tidies root/logs as above, leaving the session now running alone. now is
 * the time in seconds since 1970 and offset_s the console's offset from UTC,
 * for the kept logs' names. Returns how many sessions had a problem; the
 * newest of them is in *newest (when not NULL). */
/* Called by pc5_logs_tidy with every session that ended, its whole log and what it says,
 * before the log is kept or deleted (PC5's game results, pc5_play.h); NULL: none. */
typedef void (*Pc5LogsSession)(void *context, const char *text, size_t length, const Pc5LogIssue *issue);
void pc5_logs_on_session(Pc5LogsSession call, void *context);
int pc5_logs_tidy(const char *root, int keep_all, int64_t now, int offset_s, Pc5LogIssue *newest);

/* The log of the session running now (root/logs/session-<n>.log and its parts), so it can be had
 * without closing PC5 (#1133). 0, or -1 when there is none. */
int pc5_logs_current(const char *root, Pc5Buf *text);

/* The console's kernel messages with a session's log (#998, #866: a game the console stopped
 * leaves no end line, and PC5's log can't say why). pc5_kmsg_read gives the console's whole
 * kernel message buffer (FreeBSD's kern.msgbuf: it isn't emptied by reading, nor by etaHEN's
 * klog server): 0, or -1 with errno where it can't be read (anywhere but the console).
 * pc5_kmsg_start records this session's new messages every few seconds in
 * logs/session-N.kernel.log (the older half in session-N.kernel-earlier.log past 1 MiB), as the
 * process that would tell why it ended is the one that ends; pc5_logs_tidy adds the messages
 * that came after it, when PC5 opens again, and keeps them in the session's zip. */
int pc5_kmsg_read(Pc5Buf *out);
void pc5_kmsg_start(const char *root, void (*log)(const char *line));
/* One reading (now) into session's kernel log: fresh starts it, else the messages after the
 * ones it last saw, after note (a line) when there are any. 0, or -1. */
int pc5_kmsg_record(const char *logs, int session, int fresh, const Pc5Buf *now, const char *note);

/* The newest kept log of a game (issue-... or log-...), its path in out. 0, or -1 when there is none. */
int pc5_logs_newest(const char *root, const char *profile, char *out, size_t size);

/* The console's firmware ("13.60") from the kernel's version text (kern.version, which
 * names the release branch it was built from: "... r229358/releases/13.60: ..."), its major
 * number without a leading zero, as libkernel's number is written. 0, or -1 when the text
 * names none. */
int pc5_firmware_from_kernel(const char *version, char *out, size_t size);

#endif
