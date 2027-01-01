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
    int detailed;               /* run once more with more logging for an issue ("PC5 detailed log"): never counted */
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
    int linked;                 /* the console is linked to its player's GitHub account: only such a
                                   console's results may change a game's status beyond needs testing */
} Pc5PlayGame;

/* What a report says about the game whose session issue is (its title, store ids, program's build,
 * the console's id): 0, or -1 when the console's id can't be had (the rest is filled in). */
int pc5_play_game_info(const char *root, const Pc5LogIssue *issue, int (*random)(void *data, size_t size), Pc5PlayGame *game);
/* The program's file name from its Windows path ("game.exe"). */
const char *pc5_play_program_name(const char *exe);
/* The end of a session's log (keep bytes at most) as it may go on a public issue: the console's
 * ids and paths taken out (as a report's), then pc5_scrub_public's. 0, or -1. */
int pc5_play_public_log(const char *root, const char *text, size_t length, const Pc5LogIssue *issue, const char *console,
                        size_t keep, Pc5Buf *out);
/* The first lines of text that say something went wrong (Wine's err: lines, exceptions, crashes; not
 * the ones every session has, nor the same message twice), at most PC5_FIRST_ERRORS of them, into out
 * (size bytes) between a line saying so and one starting the log's end: its length, 0 for none. Some
 * of them are kept for what comes late in a session: the last few first-chance access violations,
 * "Internal Memory is running out", and the game's own crash reporter starting (crash_reporter.exe,
 * UnityCrashHandler, CrashReportClient.exe) with the lines just before it. */
size_t pc5_play_first_errors(const char *text, size_t length, char *out, size_t size);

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

/* ---- reporting on GitHub as the player (2.6.3-test13 on) ---------------------------------
 *
 * A problem goes on GitHub only from a console linked to its player's GitHub account, as the
 * player: PC5 links it itself with GitHub's device flow (PC5 Reports, the GitHub App: issues on
 * PC5's repository only), and keeps the account's token on the console. The results server keeps
 * no token or account name (only the name's hash, which it gets by checking the token with GitHub:
 * pc5_github_linked_body); it only says which failures are confirmed
 * (/v1/status), which issue a game has (/v1/issue-for) and which logs are wanted (/v1/wanted).
 * A console not linked sends its anonymous results and nothing else. */
#define PC5_GITHUB_CLIENT_ID "Iv23liOgEDi2BDHBQS3d"   /* PC5 Reports' client id (public, as any device flow's) */
#define PC5_GITHUB_REPO "bornaradusin/PC5"
#define PC5_GITHUB_OWNER "bornaradusin"
#define PC5_GITHUB_API "https://api.github.com"
#define PC5_FULL_LOG_URL PC5_PLAY_SERVER "/v1/full-log"
#define PC5_PING_URL PC5_PLAY_SERVER "/v1/ping"

/* PC5's heartbeat, for the number of consoles with PC5 open: {"console": the reports' random id,
 * "pc5": its version}, nothing else. pc5_ping_body makes it; pc5_ping_start sends it now and every
 * PC5_PING_EVERY_S seconds on a thread of its own (one a process: started again, it goes on), until
 * pc5_ping_stop. Offline, nothing is said. */
enum { PC5_PING_EVERY_S = 300 };
int pc5_ping_body(const char *root, int (*random)(void *data, size_t size), char *out, size_t size);
void pc5_ping_start(const char *root, int (*random)(void *data, size_t size), Pc5PlayPost post);
void pc5_ping_stop(void);

enum {
    PC5_FULL_LOG_BYTES = 1000 * 1000,   /* a detailed session's log sent whole: its end, the server takes 1 MiB */
    PC5_ISSUE_LOG_CHARS = 20000,        /* a log's end on an issue the player opens */
    PC5_FIRST_ERRORS = 30,              /* the first error lines put before it, when its start is cut */
    PC5_FIRST_ERRORS_BYTES = 4000,      /* at most, of those 20000 */
    PC5_MY_ISSUES = 40,                 /* the issues the player opened or joined, kept for My reports */
};

/* The account's token (<root>/pc5/github-token.txt, the console only). expires: when the token
 * stops working (seconds since 1970; 0: it doesn't), refresh_expires the same for the refresh token. */
typedef struct Pc5GithubToken {
    char access[256], refresh[256];
    int64_t expires, refresh_expires;
} Pc5GithubToken;
int pc5_github_token_load(const char *root, Pc5GithubToken *token);   /* 0, or -1 when there is none */
int pc5_github_token_save(const char *root, const Pc5GithubToken *token);
/* The token and the account's name forgotten (unlinked). */
void pc5_github_forget(const char *root);
/* 1 when the console is linked: an account's name and its token. */
int pc5_github_linked(const char *root);

/* The linked account on PC5's results server, for the check on issues opened on GitHub's site
 * (.github/scripts/linked_check.py): {"console": the reports' random id, "token": the account's
 * PC5 Reports user token}, over HTTPS. The server checks the token with GitHub (it is PC5 Reports'
 * and whose it is) and keeps only the SHA-256 of that account's name in lower case, never the token
 * or the name: a console can't say it is linked to an account it isn't. Sent when the console is
 * linked, once a day while it stays linked (POST /v1/linked: a renamed account follows), and taken
 * back when it isn't (POST /v1/link/forget). <root>/pc5/github-linked.txt says what was sent:
 * "<time>\n<hash>\n" (the hash, worked out here too, only to see that the account changed).
 * pc5_github_login_hash: the hash in hex (65 with its 0), -1 for an empty name.
 * pc5_github_linked_body: -1 for a token that isn't one (letters, digits and _ only). */
int pc5_github_login_hash(const char *login, char out[65]);
int pc5_github_linked_body(const char *root, int (*random)(void *data, size_t size), const char *token, char *out,
                           size_t size);
/* 1 when the server should be told again (nothing sent, a day since, or another account). */
int pc5_github_linked_due(const char *root, int64_t now, const char *hash);
int pc5_github_linked_mark(const char *root, int64_t now, const char *hash);
/* 1 when something was sent and not taken back yet (the server still has it). */
int pc5_github_linked_told(const char *root);
void pc5_github_linked_clear(const char *root);

/* key's value in an x-www-form-urlencoded answer (GitHub's device flow), decoded into out: 0, or -1
 * when it isn't there. */
int pc5_form_value(const char *form, size_t length, const char *key, char *out, size_t size);

/* A log's text as it may go on a public issue, into out (the console took paths and its ids out
 * already: pc5_play_strip_paths, pc5_logs_scrub_ids): public IPv4 and IPv6 addresses, MAC
 * addresses, SteamID64s, e-mail addresses, the names after AccountName, PersonaName, UserName,
 * NickName, steam_user and LoginName, Windows user folders other than steamuser's, and console (the
 * console's id, may be NULL). The Action's scrub() (.github/scripts/auto_issues.py), the same rules. */
int pc5_scrub_public(const char *text, size_t length, const char *console, Pc5Buf *out);

/* 1 when debug is WINEDEBUG channels a wanted log may run with: the results server's DEBUG_CHANNELS
 * (server/results/src/index.js), light ones only, at most 200 characters; "" is fine too. */
int pc5_debug_valid(const char *debug);

/* The results server's key for a game (index.js's gameKey): steam-<app>, gog-<id>,
 * exe-<program>-<product> or pc5-<id>. */
void pc5_game_key(uint32_t steam_appid, uint64_t gog_id, const char *exe, const char *product, const char *id,
                  char *out, size_t size);

/* A game run once more with more logging for its issue (Run once more with detailed logging, or
 * its next start): <root>/prefixes/<profile>/pc5/detailed.txt, "<issue> <debug>". Its profile's
 * [debug] winedebug takes debug while it is there (pc5_profile_refresh), and the game's session
 * takes it (pc5_detailed_take: once), writing "PC5 detailed log" in its log: that session's report
 * is marked detailed (never counted) and its whole log goes to /v1/full-log. debug must be
 * pc5_debug_valid's. */
int pc5_detailed_set(const char *root, const char *profile, int issue, const char *debug);
/* The logging waiting for profile (0), or -1 when none is (or it isn't valid). */
int pc5_detailed_peek(const char *root, const char *profile, char *debug, size_t size, int *issue);
/* The same, and the entry deleted: once. */
int pc5_detailed_take(const char *root, const char *profile, char *debug, size_t size, int *issue);
int pc5_detailed_waiting(const char *root, const char *profile);   /* 1 when one is */

/* The issues the player opened or joined from this console (My reports): <root>/pc5/github-issues.txt. */
typedef struct Pc5MyIssue {
    int number;
    int opened;                 /* 1 opened, 0 joined */
    int open;                   /* as GitHub said last */
    int fix_ready, fixed;       /* its labels "fix ready", "fixed (automatic)" */
    int news;                   /* something changed since the player looked (My reports) */
    int64_t comments;           /* its comments, as last seen */
    char key[160];              /* the game and signature (game|sig), or the game's key for a Report */
    char title[PC5_NAME];       /* the game's */
    char fix_version[24];       /* the PC5 the player was asked to test the fix in ("<!-- pc5-test-fix: X -->",
                                   .github/scripts/auto_issues.py), "" none */
    char profile[PC5_ID];       /* the game's id in the library when PC5 knows it (a Report), "" not */
    int64_t tested;             /* when the player last answered on it from PC5 (seconds since 1970), 0 never */
} Pc5MyIssue;
int pc5_my_issues_load(const char *root, Pc5MyIssue *list, int max);   /* how many */
int pc5_my_issues_save(const char *root, const Pc5MyIssue *list, int count);
/* One added (or, with its number there, updated). 0, or -1. */
int pc5_my_issues_add(const char *root, const Pc5MyIssue *issue);
/* 1 when the player already joined or opened one for key. */
int pc5_my_issues_has_key(const char *root, const char *key);
/* The issues the player opened through PC5 that the list hasn't got (another console's, or a list
 * lost): each of found added unless its number is there, then the list in the order of its numbers,
 * the newest PC5_MY_ISSUES kept. How many there are now (at most max). */
int pc5_my_issues_merge(Pc5MyIssue *list, int count, int max, const Pc5MyIssue *found, int found_count);
/* How an issue stands, in words for My reports: "Fixed", "Closed", "Fix out in 2.7.2 — please test"
 * (fix_ready, with the PC5 the player was asked to test), "Being looked at". */
void pc5_my_issue_state(const Pc5MyIssue *issue, char *out, size_t size);
/* The PC5 version a comment asks the player to test a fix in ("<!-- pc5-test-fix: X -->"), into out
 * ("" when it doesn't). */
void pc5_test_fix_version(const char *comment, char *out, size_t size);

/* What changed on an issue since it was last seen, in words for a notice ("" none): it was
 * closed (fixed when fixed), a fix is ready (update PC5 and try again), the player was asked to test
 * it in a PC5 (fix_version), the owner replied, a log was asked for, or the fix wasn't enough. owner_said: the repository owner commented since;
 * log_asked: a comment since asks for a log; not_enough: "fix doesn't seem to be enough". */
void pc5_issue_news(const Pc5MyIssue *before, const Pc5MyIssue *now, int owner_said, int log_asked, int not_enough,
                    char *out, size_t size);

/* A comment that asks for the game's log: the owner's words ("please send the log"), or the
 * needs-log bot's mark (issue_triage.py's "<!-- pc5-needs-log -->"). */
int pc5_comment_asks_log(const char *body, int by_owner);

/* ---- the replies on a player's issue, read on the console (My reports) ----
 *
 * GitHub's newest page of an issue's comments (oldest first, as its API lists them), read for the
 * player: the replies after their own newest comment from the repository's owner (login
 * PC5_GITHUB_OWNER whose author_association is OWNER) and from GitHub's Actions bot, newest first,
 * at most PC5_REPLIES_SHOWN; none after it, the owner's newest (earlier set). Into text as plain
 * text a reply each ("PC5's developer · 2026-12-26", then its words: pc5_markdown_plain). */
enum { PC5_REPLIES_SHOWN = 3, PC5_TRY_TEXT = 300 };
typedef struct Pc5Replies {
    int count;                  /* replies in text */
    int earlier;                /* none came after the player's own newest comment: the owner's newest */
    int log_asked;              /* one of them asks for the game's log (pc5_comment_asks_log) */
    int64_t newest;             /* when the newest of them was written (seconds since 1970), 0 none */
    char try_text[PC5_TRY_TEXT]; /* the owner's newest "<!-- pc5-try: ... -->" mark's settings, as written ("" none):
                                   pc5_controls_try reads them */
    char fix_version[24];       /* the newest "<!-- pc5-test-fix: X -->" (pc5_test_fix_version), "" none */
} Pc5Replies;
int pc5_github_replies(const char *json, size_t length, const char *player, Pc5Replies *out, Pc5Buf *text);
/* GitHub's time ("2026-12-26T01:02:03Z") in seconds since 1970, 0 when it isn't one. */
int64_t pc5_github_time(const char *text);
/* A comment's Markdown as plain text for the console: headings, bold, italics and strikes without
 * their marks, list items with a bullet, links as their text with the address after it, images as
 * their words, code as it is (blocks indented), tables a row a line, HTML tags and comments left out
 * and its entities read; blank lines at most one in a row. 0, or -1. */
int pc5_markdown_plain(const char *md, size_t length, Pc5Buf *out);
/* The replies kept for an issue (<root>/pc5/github-replies/<number>.txt) with the comment count
 * they were read at, so they are asked of GitHub again only when it has more. */
int pc5_replies_save(const char *root, int number, int64_t comments, const Pc5Replies *replies, const char *text);
int pc5_replies_load(const char *root, int number, int64_t *comments, Pc5Replies *replies, Pc5Buf *text);   /* 0, or -1 */

/* What the player says on their issue from My reports, as a comment, with PC5's version, the
 * console's firmware and the game's settings: it works now, it still fails, or the log asked for.
 * log: the end of the game's newest log made public (pc5_play_public_log), NULL for none; with one
 * it goes in as a Report's does. The mark "<!-- pc5-answer: works|fails|log log=0|1 -->" ends it
 * (.github/scripts/no_reply.py: an answer without a log isn't the log asked for). */
typedef enum Pc5AnswerKind { PC5_ANSWER_FAILS, PC5_ANSWER_WORKS, PC5_ANSWER_LOG } Pc5AnswerKind;
typedef struct Pc5Answer {
    Pc5AnswerKind kind;
    const char *game, *pc5, *firmware, *settings, *log;
    size_t log_length;
} Pc5Answer;
int pc5_report_answer(const Pc5Answer *answer, Pc5Buf *body);

/* One Report a game a day from this console: 1 when profile may be reported now (day: days
 * since 1970), and pc5_report_day_mark once it was. <root>/pc5/github-reported.txt. */
int pc5_report_day_ok(const char *root, const char *profile, int64_t day);
int pc5_report_day_mark(const char *root, const char *profile, int64_t day);

/* What Report does with a game's problem, from what's known before anything is sent. */
typedef enum Pc5ReportWay {
    PC5_REPORT_NEW,         /* a new issue, as the player */
    PC5_REPORT_JOIN,        /* an issue about the game is open: the player's log goes there */
    PC5_REPORT_UPDATE,      /* fixed in a newer PC5 than this one: nothing is sent, update */
    PC5_REPORT_STORE,       /* the copy needs its store's app: nothing is sent, PC5 can't */
    PC5_REPORT_ANTI_CHEAT,  /* anti-cheat: nothing is sent, no copy runs */
    PC5_REPORT_WORKS,       /* nobody has an issue, and consoles play it: said, and it may still be sent */
} Pc5ReportWay;
Pc5ReportWay pc5_report_way(const Pc5LogIssue *issue, int open_issue, int newer_fixed, int playing_consoles);

/* The words a Report kind is said with ("crash" -> "crashes"): index 0..5 of
 * crash, sound, picture, controls, performance, other. */
enum { PC5_REPORT_KINDS = 6 };
const char *pc5_report_kind_key(int kind);

/* A Report's issue as the player opens it: its title and body (the issue form's sections, then
 * the pc5-report mark .github/scripts/auto_issues.py reads). log: its end, made public already
 * (pc5_scrub_public). */
typedef struct Pc5ReportText {
    const char *game, *exe, *pc5, *firmware, *store, *settings, *said, *game_key, *build, *log;
    int kind;
    size_t log_length;
} Pc5ReportText;
int pc5_report_issue(const Pc5ReportText *text, Pc5Buf *title, Pc5Buf *body);
/* The comment a Report puts on the open issue it joins. */
int pc5_report_comment(const Pc5ReportText *text, Pc5Buf *body);

/* text as a JSON string, quotes and all (a byte that isn't UTF-8 as '?'). 0, or -1. */
int pc5_play_json_string(Pc5Buf *out, const char *text, size_t length);

/* A detailed session's log, sent whole to /v1/full-log: waiting in <root>/pc5/full-logs/ (sent
 * with pc5_play_send_dir as reports are). */
int pc5_play_send_dir(const char *root, const char *folder, const char *url, Pc5PlayPost post, void *context);

/* The reports waiting, deleted (the player said no to sharing). */
void pc5_play_forget(const char *root);
int pc5_play_waiting(const char *root);

#endif
