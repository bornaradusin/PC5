/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: how a game's session went, worked out from its log, and the report PC5 sends about it.
 * Every console sends these, anonymously (a random console id, never the serial; paths and ids
 * scrubbed); there is no setting to turn it off.
 *
 * The game's runner writes a "PW_WINE64 play" line every 30 seconds (the seconds the game ran,
 * the minutes in which the player gave input and in which the game drew; cumulative), so the
 * newest one says it all, however much of a long log is kept. From it and the log's end:
 *
 *   level  boots     the game drew something
 *          menu      it ran and drew for a while, with little or no input
 *          playable  input in at least 10 minutes, and its picture changed in at least 10 (it drew
 *                    in at least 10, from a PC5 whose play lines don't count the picture)
 *   end    closed    it closed, or was closed, normally
 *          crashed   Wine reported an unhandled exception, the console stopped the game for a fault
 *                    ("PW_WINE64 fault signal="), or the program ended with an NTSTATUS
 *                    error code (0xc0000005 and the like; Wine patch 1108 logs it)
 *          failed    it closed within a minute: no picture, or for a reason PC5 found
 *          unknown   it stopped without its end line and without a crash in the log (the PS
 *                    button, the console turned off): not counted as a failure
 *
 * A report is JSON: a random id for the console (never its serial), PC5's version, the
 * firmware, the game (its PC5 id, title, Steam app id), its build (the program's size and the
 * SHA-256 of its first 4 MiB), the result, the game's settings as its log names them, and the
 * log's end with the paths in it replaced (<GAME_DIR>, <PREFIX>, <ROOT>, <USB>, <APP>) and
 * the ids pc5_logs_scrub_ids takes out. Reports wait in <root>/pc5/results/ until they are
 * sent; at most PC5_PLAY_QUEUE are kept, the oldest go first. */
#ifndef PC5_PLAY_H
#define PC5_PLAY_H
#include "pc5.h"
#include "pc5_logs.h"

/* Where reports go: PC5's results server (server/results, a Cloudflare Worker). */
#define PC5_PLAY_SERVER "https://pc5-results.pc5-results.workers.dev"
#define PC5_PLAY_URL PC5_PLAY_SERVER "/v1/report"

enum {
    PC5_PLAY_PLAYABLE_MINUTES = 10,   /* input and drawing in at least this many minutes */
    PC5_PLAY_MENU_MINUTES = 2,        /* drawing in at least this many: past a splash screen */
    PC5_PLAY_QUEUE = 50,
    PC5_PLAY_LOG_BYTES = 192 * 1024,  /* the log's end sent with a report */
};

typedef enum Pc5PlayLevel { PC5_PLAY_NONE, PC5_PLAY_BOOTS, PC5_PLAY_MENU, PC5_PLAY_IS_PLAYABLE } Pc5PlayLevel;
typedef enum Pc5PlayEnd { PC5_PLAY_CLOSED, PC5_PLAY_CRASHED, PC5_PLAY_FAILED, PC5_PLAY_UNKNOWN } Pc5PlayEnd;

typedef struct Pc5PlayResult {
    Pc5PlayLevel level;
    Pc5PlayEnd end;
    uint64_t seconds, input_minutes, frame_minutes, frames, picture_minutes;
    int pictured;               /* the play lines count picture_min */
    int faulted;                /* the console stopped the game for a fault (a signal) */
    int tracked;                /* the log has play lines (a PC5 that writes them) */
    int exited;                 /* the log has the program's exit code */
    uint32_t exit_code;
    char version[32];           /* PC5's, from the log */
    char firmware[32];
    char mode[32];              /* the controller mode (xbox, dualsense...) */
    char settings[640];         /* the "PC5 game" line's key=value pairs, as they are */
} Pc5PlayResult;

/* What a game's session log says. 0, or -1 when it isn't a game's session. */
int pc5_play_read(const char *text, size_t length, const Pc5LogIssue *issue, Pc5PlayResult *result);
const char *pc5_play_level_key(Pc5PlayLevel level);   /* "none", "boots", "menu", "playable" */
const char *pc5_play_end_key(Pc5PlayEnd end);         /* "closed", "crashed", "failed", "unknown" */

/* The paths in a log made general, in place (the text gets shorter, never longer): the game's
 * folder (its Windows path, C:\Games\...), its prefix, PC5's root, USB drives and PC5's app.
 * game_dir and prefix may be "" or NULL. The new length. */
size_t pc5_play_strip_paths(char *text, size_t length, const char *game_dir, const char *prefix, const char *root);

/* What goes into a report besides the result. */
typedef struct Pc5PlayGame {
    char console[33];           /* pc5_play_console_id */
    char title[PC5_NAME];
    uint32_t steam_appid;
    uint64_t gog_id;
    uint64_t exe_size;          /* 0: the program wasn't found */
    char exe_head[65];          /* SHA-256 of its first 4 MiB, hex; "" when not found */
    char product[PC5_NAME];     /* the program's ProductName ("" none): the game's name when no store id says it */
    uint64_t folder_bytes;      /* the game's folder as PC5 installed it: its size and files (0: not known) */
    uint32_t folder_files;
    int reported;               /* the player asked for it to be looked at (Report) */
} Pc5PlayGame;

/* The report, as JSON, into out. log is the log's end already stripped (may be NULL). */
int pc5_play_report(Pc5Buf *out, const Pc5PlayResult *result, const Pc5LogIssue *issue, const Pc5PlayGame *game,
                    const char *log, size_t log_length);

/* The console's random id (32 hex digits), made the first time from random(): kept in
 * <root>/pc5/console-id.txt. 0, or -1. */
int pc5_play_console_id(const char *root, int (*random)(void *data, size_t size), char out[33]);

/* The program's size and the SHA-256 of its first 4 MiB. 0, or -1 when it can't be read. */
int pc5_play_exe_build(const char *path, uint64_t *size, char hex[65]);
/* The program's path on the console from its Windows path (C:\... in the prefix's drive_c). */
int pc5_play_exe_path(const char *prefix, const char *exe, char *out, size_t size);

/* Everything about a session, from its log, as a report into the queue. 0 queued, 1 nothing to
 * report (not a game, or a log without play lines), -1 an error. */
int pc5_play_note(const char *root, const char *text, size_t length, const Pc5LogIssue *issue,
                  int (*random)(void *data, size_t size));

/* Sends the reports waiting, oldest first, with post (the server's answer's HTTP status in
 * *status). One the server took (2xx) or refused for good (4xx, not 429) is deleted; anything
 * else stops, for the next time. The reports sent. */
typedef int (*Pc5PlayPost)(void *context, const char *url, const void *body, size_t size, int *status);
int pc5_play_send(const char *root, const char *url, Pc5PlayPost post, void *context);
/* Report (a game's problem, from PC5): the game's newest report waiting marked as one the player
 * wants looked at. 0 marked, 1 none is waiting (the server marks the one it has: /v1/flag), -1. */
int pc5_play_flag(const char *root, const char *profile);

/* The GitHub account the console is linked to (Settings › Network), kept in
 * <root>/pc5/github-account.txt: its name, or "" when there is none. */
void pc5_play_account(const char *root, char *out, size_t size);
int pc5_play_account_set(const char *root, const char *login);   /* "" forgets it */

/* The reports waiting, deleted (the player said no to sharing). */
void pc5_play_forget(const char *root);
int pc5_play_waiting(const char *root);

#endif
