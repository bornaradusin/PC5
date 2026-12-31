/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: keeping logs for a report (pc5_logs.h). */
#include "pc5_logs.h"
#include "pc5_cab.h"
#include "pc5_zip.h"

#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* prospero-win's sessions (native/pw_diagnostics.h, PW_DIAGNOSTICS_SESSIONS):
 * session-0.log to session-7.log in turn, next.txt naming the next. A long
 * session also has session-N.start.log (how it began),
 * session-N.crash.log (the part with its first crash, when later parts would
 * have pushed it out) and session-N.previous.log (the part before the newest). */
enum { SESSIONS = 8, NO_PICTURE_S = 60 };

/* A session's parts in the order they were written, the newest last, and the end of the
 * name each is kept by. */
static const char *const PARTS[][2] = {
    { "start.", "-start" }, { "crash.", "-crash" }, { "previous.", "-earlier" }, { "", "" },
};
enum { PART_COUNT = 4, NEWEST = PART_COUNT - 1 };

/* The game's own files kept with its log: a log's first 256 KiB and last 1.75 MiB (how it
 * began, Unity's Player.log naming the graphics and the memory, and how it ended), a dump of up
 * to 16 MiB, 32 files and 40 MiB in all, found among 20000 entries at most,
 * written from just before the session began to a minute after it ended. */
enum {
    GAME_TEXT_MAX = 2 << 20, GAME_TEXT_HEAD = 256 << 10, GAME_DUMP_MAX = 16 << 20, GAME_FILES_MAX = 32, GAME_DEPTH_MAX = 8,
    GAME_ENTRIES_MAX = 20000, GAME_BEFORE_S = 2, GAME_AFTER_S = 60,
};
#define GAME_BYTES_MAX (40ull << 20)

/* The rest of the line after needle, if the line holds it. */
static const char *after(const char *line, const char *end, const char *needle)
{
    size_t n = strlen(needle);
    const char *p = line;
    /* memchr finds the needle's first letter quickly: a session's log is read through for
     * a few dozen needles a line. */
    while (n && p + n <= end && (p = memchr(p, needle[0], (size_t)(end - p) - n + 1))) {
        if (!memcmp(p, needle, n)) return p + n;
        p++;
    }
    return NULL;
}

static void line_text(const char *from, const char *end, char *out, size_t size)
{
    size_t n = (size_t)(end - from);
    while (n && (from[n - 1] == '\r' || from[n - 1] == ' ')) n--;
    if (n >= size) n = size - 1;
    memcpy(out, from, n);
    out[n] = 0;
}

/* A word of the line (up to the next space). */
static void word(const char *from, const char *end, char *out, size_t size)
{
    size_t n = 0;
    while (from + n < end && from[n] != ' ' && from[n] != '\r' && n + 1 < size) n++;
    memcpy(out, from, n);
    out[n] = 0;
}

/* 1 when the line holds needle, its case aside. */
static int contains_ci_range(const char *line, const char *end, const char *needle)
{
    size_t n = strlen(needle);
    for (const char *p = line; p + n <= end; p++) {
        size_t i = 0;
        while (i < n && pc5_lower((unsigned char)p[i]) == pc5_lower((unsigned char)needle[i])) i++;
        if (i == n) return 1;
    }
    return 0;
}

/* Copy protection that can't run on the console, known by a DLL a game loads or a program it
 * starts (matched in the line's path, any case). An anti-cheat needs Windows' own kernel, so no
 * copy runs ("anti-cheat" on GitHub); a store's app the game needs running ("needs store app")
 * can't start, though another store's copy may not need it. A name a game's own file could have
 * starts with its folder's backslash. */
enum { PROTECTION_ANTI_CHEAT = 1, PROTECTION_STORE_APP };
static const struct { const char *needle, *what; int kind; } PROTECTIONS[] = {
    { "easyanticheat", "Easy Anti-Cheat", PROTECTION_ANTI_CHEAT },
    { "start_protected_game", "Easy Anti-Cheat", PROTECTION_ANTI_CHEAT },
    { "beclient", "BattlEye", PROTECTION_ANTI_CHEAT },
    { "beservice", "BattlEye", PROTECTION_ANTI_CHEAT },
    { "battleye", "BattlEye", PROTECTION_ANTI_CHEAT },
    { "eaanticheat", "EA Anti-Cheat", PROTECTION_ANTI_CHEAT },
    { "vanguard", "Riot Vanguard", PROTECTION_ANTI_CHEAT },
    { "gameguard", "nProtect GameGuard", PROTECTION_ANTI_CHEAT },
    { "gamemon.des", "nProtect GameGuard", PROTECTION_ANTI_CHEAT },
    { "\\npgg", "nProtect GameGuard", PROTECTION_ANTI_CHEAT },
    { "xigncode", "XIGNCODE3", PROTECTION_ANTI_CHEAT },
    { "\\x3.xem", "XIGNCODE3", PROTECTION_ANTI_CHEAT },
    { "ace-base", "Anti-Cheat Expert", PROTECTION_ANTI_CHEAT },
    { "sguard64", "Anti-Cheat Expert", PROTECTION_ANTI_CHEAT },
    { "mhyprot", "mhyprot", PROTECTION_ANTI_CHEAT },
    { "\\equ8", "EQU8", PROTECTION_ANTI_CHEAT },
    { "uplay_r1_loader", "Ubisoft Connect", PROTECTION_STORE_APP },
    { "uplay_r2_loader", "Ubisoft Connect", PROTECTION_STORE_APP },
    { "upc_r1_loader", "Ubisoft Connect", PROTECTION_STORE_APP },
    { "upc_r2_loader", "Ubisoft Connect", PROTECTION_STORE_APP },
    { "socialclub", "the Rockstar Games Launcher (Social Club)", PROTECTION_STORE_APP },
    { "\\activation64.dll", "the EA app (its activation)", PROTECTION_STORE_APP },
    { "\\activation.dll", "the EA app (its activation)", PROTECTION_STORE_APP },
    { "eadesktop", "the EA app", PROTECTION_STORE_APP },
    { "\\battle.net", "Battle.net", PROTECTION_STORE_APP },
    { "epicgameslauncher", "the Epic Games Launcher", PROTECTION_STORE_APP },
};

Pc5LogProblem pc5_log_classify(const char *text, size_t length, Pc5LogIssue *issue)
{
    const char *protection = NULL;
    int protection_kind = 0;
    const char *end_of_text = text + length, *line = text;
    double first_t = -1, last_t = -1;
    int ended = 0, launch_failed = 0, unhandled = 0, forced = 0, pc5_problem = 0, picture = 0, asked = 0, handed_off = 0;
    int out_of_memory = 0, no_sud = 0, godot4 = 0, gallium_crash = 0;
    char steam_library[32] = "";
    char crash[200] = "", problem[200] = "", installer[160] = "", copy_file[160] = "", missing_dll[64] = "",
         wrong_dll[64] = "";
    int no_opengl = 0, imports_failed = 0;

    memset(issue, 0, sizeof(*issue));
    pc5_copy(issue->profile, sizeof(issue->profile), "launcher");
    while (line < end_of_text) {
        const char *end = memchr(line, '\n', (size_t)(end_of_text - line)), *found;
        if (!end) end = end_of_text;
        if (line == text && (found = after(line, end, " profile="))) {
            word(found, end, issue->profile, sizeof(issue->profile));
            if ((found = after(line, end, " time="))) issue->time = strtoll(found, NULL, 10);
        }
        if ((found = after(line, end, " t="))) {
            double t = strtod(found, NULL);
            if (first_t < 0) first_t = t;
            last_t = t;
        }
        if ((found = after(line, end, "session_end reason="))) {
            ended = 1;
            launch_failed |= !strncmp(found, "wine64-launch-failed", 20);
        }
        if (!unhandled && ((found = after(line, end, "Unhandled exception")) ||
                           (found = after(line, end, "Unhandled page fault")) ||
                           (found = after(line, end, "unhandled exception")))) {
            const char *from = after(line, end, "WINE ");
            unhandled = 1;
            line_text(from ? from : line, end, crash, sizeof(crash));
        }
        if (after(line, end, "close timeout")) forced = 1;
        if (after(line, end, "close requested by=combo")) asked = 1;   /* the player held touchpad + Options */
        if (!pc5_problem && (found = after(line, end, "PC5 problem "))) {
            pc5_problem = 1;
            line_text(found, end, problem, sizeof(problem));
        }
        if (after(line, end, "display released to vulkan")) picture = 1;
        /* Causes a player can act on. A program the game tried to start that PC5 can't hand over to:
         * "wine-ps5: C:\\...\\vc_redist.x64.exe is a helper: not handed off". */
        if (!installer[0] && (found = after(line, end, " is a helper: not handed off"))) {
            const char *name_end = found - strlen(" is a helper: not handed off"), *name = name_end;
            while (name > line && name[-1] != '\\' && name[-1] != '/' && name[-1] != ' ') name--;
            if (name_end > name) line_text(name, name_end, installer, sizeof(installer));
            /* Only an installer: a crash reporter a game starts beside it (Unity's
             * UnityCrashHandler64.exe) is handed over to nothing either, and stops nothing. */
            static const char *const setups[] = { "redist", "setup", "install", "unins", "dxweb", "dotnet", "prereq",
                                                  "physx", "oalinst" };
            int is_setup = 0;
            for (size_t i = 0; i < sizeof(setups) / sizeof(setups[0]) && installer[0] && !is_setup; i++)
                is_setup = contains_ci_range(installer, installer + strlen(installer), setups[i]);
            if (!is_setup) installer[0] = 0;
        }
        if (!copy_file[0] && after(line, end, "trace:loaddll:")) {
            static const char *const others[] = { "OnlineFix64.dll", "OnlineFix.dll", "steam_api64_o.dll", "steam_api_o.dll" };
            for (size_t i = 0; i < sizeof(others) / sizeof(others[0]) && !copy_file[0]; i++)
                if (contains_ci_range(line, end, others[i])) pc5_copy(copy_file, sizeof(copy_file), others[i]);
        }
        /* Copy protection, in a DLL loaded or a program started (by Wine, or one PC5 left out). */
        if (!protection && (after(line, end, "trace:loaddll:") || after(line, end, "NtCreateUserProcess L\"") ||
                            after(line, end, " is a helper") || after(line, end, "hand-off to "))) {
            for (size_t i = 0; i < sizeof(PROTECTIONS) / sizeof(PROTECTIONS[0]) && !protection; i++)
                if (contains_ci_range(line, end, PROTECTIONS[i].needle)) {
                    protection = PROTECTIONS[i].what;
                    protection_kind = PROTECTIONS[i].kind;
                }
        }
        if (after(line, end, "called without a rendering context")) no_opengl = 1;
        /* A Godot 4 game that crashed inside Mesa's OpenGL ("STDOUT Godot Engine v4.7.2.stable",
         * then "crash report: at L"libgallium_wgl.dll"+0x626967": Mortal Kombat Platinum, #1037):
         * Godot draws with Direct3D 12 when its arguments ask, from 4.3 on (4.0 to 4.2 have none). */
        if ((found = after(line, end, "STDOUT Godot Engine v4.")) && strtol(found, NULL, 10) >= 3) godot4 = 1;
        if (after(line, end, "crash report: at L\"libgallium_wgl.dll\"")) gallium_crash = 1;
        /* Direct system calls on, but the kstuff running doesn't take PC5's request for it
         * ("wine-ps5: kstuff SUD enable rc=52": 0 when it does): the game's direct calls then go
         * to the console, which closes it (SYSTEM_ILLEGAL_FUNCTION_CALL, #903). */
        if ((found = after(line, end, "kstuff SUD enable rc=")) && strtol(found, NULL, 10) != 0) no_sud = 1;
        /* Its Steam library crashed as it loaded, before the game ran at all ("err:module:loader_init
         * "steam_api64.dll" failed to initialize, aborting": ASTLIBRA's own stand-in, #1003). */
        if (!steam_library[0] && (found = after(line, end, "err:module:loader_init \"")) &&
            after(line, end, "\" failed to initialize") && contains_ci_range(found, end, "steam_api")) {
            size_t n = 0;
            while (found + n < end && found[n] != '"' && n + 1 < sizeof(steam_library)) {
                steam_library[n] = found[n];
                n++;
            }
            steam_library[n] = 0;
        }
        /* The console out of memory (#773): its system says so, then a part of Wine that can't
         * get memory stops everything ("libc++abi: terminating due to uncaught exception of type
         * std::bad_alloc"), with no Windows crash, so the game is just gone. */
        if (after(line, end, "Internal Memory is running out") ||
            (after(line, end, "libc++abi: terminating") && after(line, end, "bad_alloc")))
            out_of_memory = 1;
        /* A DLL nowhere to be found, and the program that couldn't load for it ("Importing dlls for
         * ... failed"), or one of the other kind (c000007b: a 32-bit DLL beside a 64-bit game). */
        if (!missing_dll[0] && (found = after(line, end, "err:module:import_dll Library ")) && after(line, end, ") not found"))
            word(found, end, missing_dll, sizeof(missing_dll));
        if (after(line, end, "err:module:loader_init Importing dlls for ") && after(line, end, "failed")) imports_failed = 1;
        /* A .NET game that needs Managed DirectX, which Wine Mono doesn't have (Ceville, #737):
         * "Could not load file or assembly 'Microsoft.DirectX.AudioVideoPlayback, Version=...".
         * Other assemblies a game looks for and goes on without (XmlSerializers) are left out. */
        if (!missing_dll[0] && (found = after(line, end, "Could not load file or assembly '")) &&
            !strncmp(found, "Microsoft.DirectX", 17)) {
            size_t n = 0;
            while (found + n < end && found[n] != ',' && found[n] != '\'' && n + 5 < sizeof(missing_dll)) n++;
            memcpy(missing_dll, found, n);
            memcpy(missing_dll + n, ".dll", 5);
            imports_failed = 1;
        }
        if (!wrong_dll[0] && (found = after(line, end, "err:module:import_dll Loading library ")) &&
            after(line, end, "failed (error c000007b)"))
            word(found, end, wrong_dll, sizeof(wrong_dll));
        /* A game's own launcher that started the game itself (Warcraft III's Frozen Throne.exe
         * starting war3.exe): PC5 starts that program in its place, so no picture is expected. */
        if (after(line, end, "PW_WINE64 restart ") && after(line, end, " reason=handoff")) handed_off = 1;
        if (after(line, end, "PW_WINE64 alive ")) {
            const char *shown = after(line, end, " shown="), *vk = after(line, end, " vk_shown=");
            if ((shown && strtoull(shown, NULL, 10) > 0) || (vk && strtoull(vk, NULL, 10) > 0)) picture = 1;
        }
        /* Where the game is: its prefix, its program, and the console it ran on. */
        if (!issue->prefix[0] && after(line, end, "PW_WINE64 profile id=") && (found = after(line, end, " prefix=")))
            word(found, end, issue->prefix, sizeof(issue->prefix));
        if (!issue->exe[0] && after(line, end, "PW_WINE64 ntdll=") && (found = after(line, end, " exe=")))
            line_text(found, end, issue->exe, sizeof(issue->exe));
        /* The launch options, so a report shows whether launch.txt was read (#574: -dx11 asked for,
         * but the file wasn't beside the program PC5 starts). */
        if (!issue->arguments[0] && after(line, end, "PW_WINE64 arguments words=") && (found = after(line, end, " line=")))
            line_text(found, end, issue->arguments, sizeof(issue->arguments));
        if (!issue->firmware[0] && after(line, end, "PC5 system ") && (found = after(line, end, " firmware=")))
            word(found, end, issue->firmware, sizeof(issue->firmware));
        line = end + 1;
    }
    if (missing_dll[0] && imports_failed) {
        issue->cause = PC5_CAUSE_MISSING_DLL;
        pc5_copy(issue->cause_what, sizeof(issue->cause_what), missing_dll);
    } else if (protection) {
        issue->cause = protection_kind == PROTECTION_ANTI_CHEAT ? PC5_CAUSE_ANTI_CHEAT : PC5_CAUSE_STORE_APP;
        pc5_copy(issue->cause_what, sizeof(issue->cause_what), protection);
    } else if (no_sud) {
        issue->cause = PC5_CAUSE_NO_SUD;
    } else if (steam_library[0]) {
        issue->cause = PC5_CAUSE_STEAM_LIBRARY;
        pc5_copy(issue->cause_what, sizeof(issue->cause_what), steam_library);
    } else if (installer[0]) {
        issue->cause = PC5_CAUSE_INSTALLER;
        pc5_copy(issue->cause_what, sizeof(issue->cause_what), installer);
    } else if (copy_file[0]) {
        issue->cause = PC5_CAUSE_COPY_FILES;
        pc5_copy(issue->cause_what, sizeof(issue->cause_what), copy_file);
    } else if (no_opengl) {
        issue->cause = PC5_CAUSE_NO_OPENGL;
    } else if (wrong_dll[0]) {
        issue->cause = PC5_CAUSE_WRONG_DLL;
        pc5_copy(issue->cause_what, sizeof(issue->cause_what), wrong_dll);
    } else if (out_of_memory) {
        issue->cause = PC5_CAUSE_OUT_OF_MEMORY;
    } else if (godot4 && gallium_crash && !pc5_godot_names_drawing(issue->arguments)) {
        issue->cause = PC5_CAUSE_GODOT_OPENGL;
    }
    issue->godot4 = godot4;
    issue->shown = picture;
    issue->closed = ended;
    issue->ended = issue->time;
    if (first_t >= 0 && last_t > first_t) issue->ended += (int64_t)(last_t - first_t);
    if (!strcmp(issue->profile, "launcher")) {
        if (pc5_problem) {
            issue->problem = PC5_LOG_PC5_PROBLEM;
            pc5_copy(issue->detail, sizeof(issue->detail), problem);
        }
    } else if (unhandled) {
        issue->problem = PC5_LOG_GAME_CRASHED;
        pc5_copy(issue->detail, sizeof(issue->detail), crash);
    } else if (asked || handed_off) {
        /* The player closed it, quickly or not, and a game that ignored Alt+F4 was ended as asked;
         * or the program handed off to the game it started. */
    } else if (forced) {
        issue->problem = PC5_LOG_FORCED;
    } else if (launch_failed) {
        issue->problem = PC5_LOG_NO_PICTURE;
        pc5_copy(issue->detail, sizeof(issue->detail), "Wine couldn't start it.");
    } else if (!picture && first_t >= 0 && last_t - first_t < NO_PICTURE_S) {
        /* A game closed with the PS button soon after starting looks the same when it
         * ended unasked (no end line): both are reported, a quick close rarely. */
        issue->problem = PC5_LOG_NO_PICTURE;
    } else if (issue->cause && first_t >= 0 && last_t - first_t < NO_PICTURE_S) {
        /* It showed something (an installer's question) and closed by itself soon after, for a
         * reason the log shows (RV There Yet's starter, closed when vc_redist couldn't start). */
        issue->problem = PC5_LOG_CLOSED_EARLY;
    }
    /* Out of memory ends the game with no crash of its own: it went wrong all the same. */
    if (out_of_memory && issue->problem == PC5_LOG_FINE && !asked && strcmp(issue->profile, "launcher"))
        issue->problem = PC5_LOG_CRASHED;
    if (!strcmp(issue->profile, "launcher")) issue->cause = PC5_CAUSE_NONE;
    /* Copy protection is the cause only of a game that failed: one that ran is fine as it is. */
    if (issue->problem == PC5_LOG_FINE && (issue->cause == PC5_CAUSE_ANTI_CHEAT || issue->cause == PC5_CAUSE_STORE_APP ||
                                           issue->cause == PC5_CAUSE_NO_SUD || issue->cause == PC5_CAUSE_STEAM_LIBRARY ||
                                           issue->cause == PC5_CAUSE_GODOT_OPENGL))
        issue->cause = PC5_CAUSE_NONE;
    return issue->problem;
}

static const char *const GODOT_DRAWING[] = { "as-it-is", "d3d12", "opengl-again" };

Pc5GodotDrawing pc5_godot_drawing(const char *root, const char *id)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    Pc5GodotDrawing drawing = PC5_GODOT_AS_IT_IS;

    if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/godot.txt", root, id) && pc5_is_file(path) &&
        !pc5_read_file(path, &text, 4096)) {
        /* Its last line that isn't a note. */
        const char *line = (const char *)text.data, *end_of_text = line + text.len;
        while (line < end_of_text) {
            const char *end = memchr(line, '\n', (size_t)(end_of_text - line));
            if (!end) end = end_of_text;
            for (int i = 1; i < 3 && *line != '#'; i++)
                if ((size_t)(end - line) >= strlen(GODOT_DRAWING[i]) && !strncmp(line, GODOT_DRAWING[i], strlen(GODOT_DRAWING[i])))
                    drawing = (Pc5GodotDrawing)i;
            line = end + 1;
        }
    }
    pc5_buf_free(&text);
    return drawing;
}

int pc5_godot_drawing_set(const char *root, const char *id, Pc5GodotDrawing drawing)
{
    char path[PC5_PATH], text[400];
    const char *note = drawing == PC5_GODOT_D3D12
                           ? "# PC5: this Godot game crashed in OpenGL, so PC5 starts it with Direct3D 12\n"
                             "# (" PC5_GODOT_D3D12_OPTIONS ")\n"
                           : "# PC5: this Godot game crashed in OpenGL, and didn't start with Direct3D 12 either,\n"
                             "# so PC5 starts it with OpenGL again\n";

    if (drawing < PC5_GODOT_AS_IT_IS || drawing > PC5_GODOT_OPENGL_AGAIN ||
        pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/godot.txt", root, id))
        return -1;
    if (drawing == PC5_GODOT_AS_IT_IS) return unlink(path) && errno != ENOENT ? -1 : 0;
    snprintf(text, sizeof(text), "%s%s\n", note, GODOT_DRAWING[drawing]);
    return pc5_write_file(path, text, strlen(text));
}

Pc5GodotDrawing pc5_godot_after(const Pc5LogIssue *issue, Pc5GodotDrawing now)
{
    if (!strcmp(issue->profile, "launcher")) return now;
    if (now == PC5_GODOT_AS_IT_IS && issue->cause == PC5_CAUSE_GODOT_OPENGL) return PC5_GODOT_D3D12;
    /* Direct3D 12 as PC5 gave it (its options in the arguments) that didn't start: closed before it
     * showed anything, or crashed before it did or in its first minute. A crash later on is the
     * game's, as in OpenGL. */
    if (now == PC5_GODOT_D3D12 && strstr(issue->arguments, PC5_GODOT_D3D12_OPTIONS) &&
        (issue->cause == PC5_CAUSE_NONE || issue->cause == PC5_CAUSE_CRASH_REPORT) &&
        (issue->problem == PC5_LOG_NO_PICTURE ||
         ((issue->problem == PC5_LOG_GAME_CRASHED || issue->problem == PC5_LOG_CRASHED) &&
          (!issue->shown || issue->ended - issue->time < NO_PICTURE_S))))
        return PC5_GODOT_OPENGL_AGAIN;
    return now;
}

int pc5_godot_names_drawing(const char *arguments)
{
    return arguments && (strstr(arguments, "--rendering-driver") || strstr(arguments, "--rendering-method"));
}

/* One file of a zip PC5 wrote (pc5_zip.c: stored or deflated), added to out: 0, or -1 when it
 * isn't there or can't be read. */
static int zip_member(const Pc5Buf *zip, const char *wanted, Pc5Buf *out)
{
    if (zip->len < 22) return -1;
    const uint8_t *z = zip->data, *end = z + zip->len - 22;
    while (end > z && !(end[0] == 0x50 && end[1] == 0x4b && end[2] == 5 && end[3] == 6)) end--;
    if (end == z && !(end[0] == 0x50 && end[1] == 0x4b && end[2] == 5 && end[3] == 6)) return -1;
    uint32_t count = end[10] | end[11] << 8, at = end[16] | end[17] << 8 | end[18] << 16 | (uint32_t)end[19] << 24;
    size_t n = strlen(wanted);
    for (uint32_t i = 0; i < count && (uint64_t)at + 46 <= zip->len; i++) {
        const uint8_t *c = z + at;
        uint32_t name = c[28] | c[29] << 8, extra = c[30] | c[31] << 8, comment = c[32] | c[33] << 8;
        uint32_t method = c[10] | c[11] << 8, packed = c[20] | c[21] << 8 | c[22] << 16 | (uint32_t)c[23] << 24;
        uint32_t plain = c[24] | c[25] << 8 | c[26] << 16 | (uint32_t)c[27] << 24;
        uint32_t local = c[42] | c[43] << 8 | c[44] << 16 | (uint32_t)c[45] << 24;
        if (c[0] != 0x50 || c[1] != 0x4b || c[2] != 1 || c[3] != 2 || (uint64_t)at + 46 + name > zip->len) return -1;
        if (name == n && !memcmp(c + 46, wanted, n)) {
            if ((uint64_t)local + 30 > zip->len || plain > (64u << 20)) return -1;
            const uint8_t *l = z + local;
            uint64_t data = (uint64_t)local + 30 + (uint32_t)(l[26] | l[27] << 8) + (uint32_t)(l[28] | l[29] << 8);
            if (data + packed > zip->len) return -1;
            if (method == 0) return plain == packed ? pc5_buf_put(out, z + data, plain) : -1;
            if (method != 8) return -1;
            uint8_t *bytes = pc5_alloc(plain ? plain : 1);
            int failed = !bytes || pc5_inflate(z + data, packed, NULL, 0, bytes, plain) != (long)plain ||
                         pc5_buf_put(out, bytes, plain);
            pc5_free(bytes);
            return failed ? -1 : 0;
        }
        at += 46 + name + extra + comment;
    }
    return -1;
}

int pc5_godot_earlier(const char *root, const char *id)
{
    char path[PC5_PATH], newest[PC5_PATH], base[PC5_PATH], logs[PC5_PATH];
    Pc5Buf text = { 0 };
    Pc5LogIssue issue;
    int zipped, switched = 0;

    /* Only a game PC5 hasn't decided for yet (no godot.txt: nothing after an OpenGL crash, nor
     * OpenGL again after Direct3D 12), whose newest kept log is a problem's. A session that went
     * well since is the newest (log-...), and a week's logs are all PC5 keeps. */
    if (!id || !id[0] || !strcmp(id, "launcher") ||
        pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/godot.txt", root, id) || pc5_exists(path) ||
        pc5_format(logs, sizeof(logs), "%s/logs", root) || pc5_logs_newest(root, id, newest, sizeof(newest)))
        return 0;
    const char *name = strrchr(newest, '/');
    name = name ? name + 1 : newest;
    zipped = pc5_ends_with_ci(name, ".zip");
    if (strncmp(name, "issue-", 6) || strlen(name) >= sizeof(base)) return 0;
    pc5_copy(base, sizeof(base), name);
    base[strlen(base) - 4] = 0;   /* .zip or .log */
    /* Its parts in the order a session's are read (read_session), from the zip or as plain files. */
    if (zipped) {
        Pc5Buf zip = { 0 };
        if (!pc5_read_file(newest, &zip, 128u << 20))
            for (int i = 0; i < PART_COUNT; i++) {
                char member[PC5_PATH + 16];
                if (!pc5_format(member, sizeof(member), "%s%s.log", base, PARTS[i][1])) zip_member(&zip, member, &text);
            }
        pc5_buf_free(&zip);
    } else {
        for (int i = 0; i < PART_COUNT; i++) {
            Pc5Buf part = { 0 };
            if (!pc5_format(path, sizeof(path), "%s/%s%s.log", logs, base, PARTS[i][1]) && pc5_is_file(path) &&
                !pc5_read_file(path, &part, 64u << 20))
                pc5_buf_put(&text, part.data, part.len);
            pc5_buf_free(&part);
        }
    }
    if (text.len) {
        pc5_log_classify((const char *)text.data, text.len, &issue);
        /* The same rule as after a session now: a Godot 4.3 or newer game that crashed in OpenGL
         * (Mesa's), with no drawing named in its arguments. */
        if (!strcmp(issue.profile, id) && pc5_godot_after(&issue, PC5_GODOT_AS_IT_IS) == PC5_GODOT_D3D12) {
            char note[PC5_PATH + 400];
            snprintf(note, sizeof(note),
                     "# PC5: this Godot game crashed in OpenGL (its log from before: %s), so PC5 starts it with\n"
                     "# Direct3D 12 (" PC5_GODOT_D3D12_OPTIONS ")\nd3d12\n",
                     name);
            switched = !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/godot.txt", root, id) &&
                       !pc5_write_file(path, note, strlen(note));
        }
    }
    pc5_buf_free(&text);
    return switched;
}

void pc5_log_kernel_cause(const char *text, size_t length, const char *kernel, size_t kernel_length, Pc5LogIssue *issue)
{
    const char *end_of_text = text + length, *first_end, *found;
    char pid[24] = "", needle[64];

    if (issue->cause != PC5_CAUSE_NONE || !issue->problem || !strcmp(issue->profile, "launcher") || !kernel ||
        !kernel_length)
        return;
    /* Direct system calls off for this game ("kstuff SUD off: the game's Direct system calls
     * option is off"): with it on, PC5 takes the calls, or the log already says why it can't. */
    if (!after(text, end_of_text, "kstuff SUD off")) return;
    first_end = memchr(text, '\n', length);
    if (!first_end) first_end = end_of_text;
    if (!(found = after(text, first_end, " pid="))) return;
    word(found, first_end, pid, sizeof(pid));
    if (!pid[0] || snprintf(needle, sizeof(needle), "the process pid=%s directly issued a syscall", pid) >= (int)sizeof(needle))
        return;
    if (after(kernel, kernel + kernel_length, needle)) issue->cause = PC5_CAUSE_DIRECT_CALLS;
}

void pc5_dll_from(const char *dll, char *out, size_t size)
{
    /* MFC by its number: mfc140u.dll, mfcm90.dll, mfc42.dll. */
    static const struct { const char *number, *visual_cpp; } mfc[] = {
        { "42", "6.0" }, { "70", ".NET 2002" }, { "71", ".NET 2003" }, { "80", "2005" }, { "90", "2008" },
        { "100", "2010" }, { "110", "2012" }, { "120", "2013" }, { "140", "2015-2022" },
    };
    const char *p = dll;
    if (size) out[0] = 0;
    /* Managed DirectX 1.1 (Microsoft.DirectX.dll, Microsoft.DirectX.AudioVideoPlayback.dll):
     * .NET's DirectX, from Microsoft's DirectX 9.0c redistributable. */
    if (!strncmp(dll, "Microsoft.DirectX", 17)) {
        snprintf(out, size, "Managed DirectX 1.1");
        return;
    }
    if (pc5_lower((unsigned char)p[0]) != 'm' || pc5_lower((unsigned char)p[1]) != 'f' || pc5_lower((unsigned char)p[2]) != 'c')
        return;
    p += 3;
    if (pc5_lower((unsigned char)*p) == 'm') p++;   /* mfcm: MFC's managed part */
    for (size_t i = 0; i < sizeof(mfc) / sizeof(mfc[0]); i++) {
        size_t n = strlen(mfc[i].number);
        if (!strncmp(p, mfc[i].number, n) && !(p[n] >= '0' && p[n] <= '9')) {
            snprintf(out, size, "Microsoft Visual C++ %s's MFC", mfc[i].visual_cpp);
            return;
        }
    }
}

void pc5_log_cause_text(const Pc5LogIssue *issue, char *out, size_t size)
{
    switch (issue->cause) {
    case PC5_CAUSE_INSTALLER:
        snprintf(out, size, "the game tried to start %s, an installer, which can't run on the console", issue->cause_what);
        break;
    case PC5_CAUSE_COPY_FILES:
        snprintf(out, size, "its copy loaded %s, which isn't one of the game's files as its store ships it", issue->cause_what);
        break;
    case PC5_CAUSE_NO_OPENGL:
        snprintf(out, size, "its OpenGL never started: it drew with no rendering context");
        break;
    case PC5_CAUSE_CRASH_REPORT:
        snprintf(out, size, "the game's own crash report says: %s", issue->cause_what);
        break;
    case PC5_CAUSE_MISSING_DLL: {
        char from[40];
        pc5_dll_from(issue->cause_what, from, sizeof(from));
        snprintf(out, size, "its program couldn't load: it needs %s%s%s, which isn't there", issue->cause_what,
                 from[0] ? ", from " : "", from);
        break;
    }
    case PC5_CAUSE_WRONG_DLL:
        snprintf(out, size, "%s beside it is of the other kind (32-bit for a 64-bit game, or the reverse)", issue->cause_what);
        break;
    case PC5_CAUSE_ANTI_CHEAT:
        snprintf(out, size, "anti-cheat: it runs %s, which needs Windows' own kernel, so no copy of the game runs on the console",
                 issue->cause_what);
        break;
    case PC5_CAUSE_STORE_APP:
        snprintf(out, size, "needs store app: it needs %s running beside it, which can't run on the console", issue->cause_what);
        break;
    case PC5_CAUSE_OUT_OF_MEMORY:
        snprintf(out, size, "out of memory: the console ran out of memory, and the game ended with it");
        break;
    case PC5_CAUSE_NO_SUD:
        snprintf(out, size, "no SUD: Direct system calls is on, but the kstuff running can't handle them (it needs "
                 "kstuff-ng with SUD)");
        break;
    case PC5_CAUSE_DIRECT_CALLS:
        snprintf(out, size, "direct system calls: the game made a system call directly with Direct system calls off, "
                 "and the console closed it (it needs Direct system calls on, with kstuff-ng with SUD)");
        break;
    case PC5_CAUSE_GODOT_OPENGL:
        snprintf(out, size, "Godot's OpenGL crashed: this Godot 4 game crashed in OpenGL, so PC5 starts it with "
                 "Direct3D 12 from now on (" PC5_GODOT_D3D12_OPTIONS ")");
        break;
    case PC5_CAUSE_GODOT_D3D12:
        snprintf(out, size, "Godot's Direct3D 12 didn't start: this Godot 4 game crashed in OpenGL, and didn't start "
                 "with Direct3D 12 either, so PC5 starts it with OpenGL again");
        break;
    case PC5_CAUSE_STEAM_LIBRARY:
        snprintf(out, size, "Steam library crashed: %s crashed as it loaded, before the game ran (a Steam stand-in of "
                 "the copy's own: Steam emulator PC5's puts PC5's in its place)", issue->cause_what);
        break;
    default:
        if (size) out[0] = 0;
        break;
    }
}

const char *pc5_log_problem_text(Pc5LogProblem problem)
{
    switch (problem) {
    case PC5_LOG_GAME_CRASHED: return "stopped with an error";
    case PC5_LOG_NO_PICTURE: return "closed before showing anything";
    case PC5_LOG_FORCED: return "had to be closed";
    case PC5_LOG_CRASHED: return "ended unexpectedly";
    case PC5_LOG_PC5_PROBLEM: return "PC5 logged a problem";
    case PC5_LOG_CLOSED_EARLY: return "closed soon after starting";
    case PC5_LOG_FINE: break;
    }
    return "nothing went wrong that PC5 could see";
}

/* ---- what the log shows ------------------------------------------------------------- */

/* What pc5_log_notes keeps: a few of each, so a long log costs no more than a short one. */
enum { NOTE_MISSING = 6, NOTE_STARTED = 6, NOTE_LIBS = 16, NOTE_ERRORS = 32, NOTE_ERRORS_SHOWN = 6,
       NOTE_MODULES = 1024, NOTE_SAID = 160 };

typedef struct { char path[160]; unsigned long long base; } NoteModule;
typedef struct { char text[112]; size_t key; int count; } NoteError;
typedef struct { char name[64]; int how; } NoteProgram;   /* how: STARTED_ */
enum { STARTED_NOT, STARTED_HELPER, STARTED_HANDED };

/* Wine's errors that every start on the console has, which say nothing about a game. */
static const char *const USUAL_ERRORS[] = {
    "err:environ:run_wineboot", "err:wgl:internal_context_create", "err:dnsapi:DllMain", "err:ps5audio:",
    "err:secur32:", "err:service:device_notify_proc", "err:winediag:wined3d_dll_init", "err:winediag:MIDIMAP_drvOpen",
};

/* The drawing libraries a game loads: what it drew with, as far as a log can say. */
static const char *const DRAWING[] = {
    "d3d8.dll", "d3d9.dll", "d3d10.dll", "d3d10_1.dll", "d3d10core.dll", "d3d11.dll", "d3d12.dll", "d3d12core.dll",
    "dxgi.dll", "ddraw.dll", "opengl32.dll", "wined3d.dll", "vulkan-1.dll",
};

static const char *exception_text(unsigned long code)
{
    switch (code) {
    case 0xc0000005ul: return "an access violation: it used memory it doesn't have";
    case 0xc0000094ul: return "an integer division by zero";
    case 0xc000008eul: return "a floating-point division by zero";
    case 0xc00000fdul: return "a stack overflow";
    case 0xc0000409ul: return "a fast fail: the game stopped itself (a failed check, or a stack buffer overrun)";
    case 0xc000001dul: return "an instruction the console's processor doesn't have";
    case 0xc0000096ul: return "a privileged instruction";
    case 0x80000003ul: return "a breakpoint: the game's own check stopped it";
    case 0xe06d7363ul: return "a C++ exception the game didn't catch";
    case 0x40000015ul: return "the game called abort()";
    case 0xc0000135ul: return "a DLL it needs is missing";
    case 0xc0000017ul: return "it ran out of memory";
    }
    return NULL;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* A path in a Wine trace (L"C:\\Games\\x.dll"): its backslashes single, a letter Wine wrote as
 * \c751 (Korean, Chinese) as its UTF-8, up to the closing quote. */
static void wine_path(const char *from, const char *end, char *out, size_t size)
{
    size_t n = 0;
    for (const char *p = from; p < end && *p != '"' && n + 1 < size; p++) {
        if (*p == '\\' && p + 1 < end && p[1] == '\\') {
            out[n++] = *++p;
            continue;
        }
        if (*p == '\\' && end - p >= 5) {
            int a = hex_digit(p[1]), b = hex_digit(p[2]), c = hex_digit(p[3]), d = hex_digit(p[4]);
            unsigned code = a >= 0 && b >= 0 && c >= 0 && d >= 0 ? (unsigned)a << 12 | (unsigned)b << 8 | (unsigned)c << 4 | (unsigned)d : 0;
            if (code >= 0x80 && (code < 0xd800 || code > 0xdfff)) {
                if (code < 0x800 && n + 3 < size) {
                    out[n++] = (char)(0xc0 | code >> 6), out[n++] = (char)(0x80 | (code & 0x3f));
                } else if (code >= 0x800 && n + 4 < size) {
                    out[n++] = (char)(0xe0 | code >> 12), out[n++] = (char)(0x80 | ((code >> 6) & 0x3f));
                    out[n++] = (char)(0x80 | (code & 0x3f));
                }
                p += 4;
                continue;
            }
        }
        out[n++] = *p;
    }
    out[n] = 0;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/') name = p + 1;
    return name;
}

static int equal_ci(const char *a, const char *b)
{
    while (*a && pc5_lower((unsigned char)*a) == pc5_lower((unsigned char)*b)) a++, b++;
    return !*a && !*b;
}

static int is_windows_file(const char *path)
{
    return contains_ci_range(path, path + strlen(path), ":\\windows\\");
}

static void note_program(NoteProgram *programs, int *count, const char *path, int how)
{
    const char *name = base_name(path);
    for (int i = 0; i < *count; i++)
        if (!strcmp(programs[i].name, name)) {
            if (how > programs[i].how) programs[i].how = how;
            return;
        }
    if (*count < NOTE_STARTED) {
        pc5_copy(programs[*count].name, sizeof(programs[*count].name), name);
        programs[(*count)++].how = how;
    }
}

static void note_error(NoteError *errors, int *count, const char *from, const char *end)
{
    size_t key = 0;
    while (from + key < end && from[key] != ' ' && from[key] != '\r') key++;
    if (key >= 21 && !memcmp(from, "err:module:import_dll", 21)) return;   /* a line of its own */
    for (size_t i = 0; i < sizeof(USUAL_ERRORS) / sizeof(USUAL_ERRORS[0]); i++) {
        size_t n = strlen(USUAL_ERRORS[i]);
        if (key >= n && !memcmp(from, USUAL_ERRORS[i], n)) return;
    }
    for (int i = 0; i < *count; i++)
        if (errors[i].key == key && !memcmp(errors[i].text, from, key < sizeof(errors[i].text) ? key : sizeof(errors[i].text) - 1)) {
            errors[i].count++;
            return;
        }
    if (*count < NOTE_ERRORS) {
        line_text(from, end, errors[*count].text, sizeof(errors[*count].text));
        errors[*count].key = key;
        errors[(*count)++].count = 1;
    }
}

/* A field of a status line (" dmem_peak=5248384K"): its number, or -1. */
static long long field(const char *line, const char *end, const char *name)
{
    const char *found = after(line, end, name);
    return found && found < end && *found >= '0' && *found <= '9' ? strtoll(found, NULL, 10) : -1;
}

void pc5_log_notes(const char *text, size_t length, Pc5Buf *out)
{
    const char *end_of_text = text + length, *line = text, *alive = NULL, *alive_end = NULL;
    char missing[NOTE_MISSING][64], needed_by[NOTE_MISSING][160], crash[200] = "", said[NOTE_SAID] = "", locale[48] = "", dxvk[24] = "";
    char pending[160] = "", libs[NOTE_LIBS][200], godot[120] = "";
    NoteProgram programs[NOTE_STARTED];
    NoteError errors[NOTE_ERRORS];
    NoteModule *modules = calloc(NOTE_MODULES, sizeof(*modules));
    int missing_n = 0, programs_n = 0, errors_n = 0, libs_n = 0, modules_n = 0, said_n = 0;
    int tile = 0, vkd3d = 0, zink = 0, unshared = 0, shared_on = 0;
    long long free_low = -1, dmem_peak = -1, dmem_failures = -1;
    double first_t = -1, last_t = -1;

    while (text && line < end_of_text) {
        const char *end = memchr(line, '\n', (size_t)(end_of_text - line)), *found;
        if (!end) end = end_of_text;
        if ((found = after(line, end, " t="))) {
            double t = strtod(found, NULL);
            if (first_t < 0) first_t = t;
            last_t = t;
        }
        if ((found = after(line, end, "err:module:import_dll Library ")) && missing_n < NOTE_MISSING) {
            const char *needed = after(found, end, "needed by L\"");
            int seen = 0;
            word(found, end, missing[missing_n], sizeof(missing[0]));
            for (int i = 0; i < missing_n; i++) seen |= equal_ci(missing[i], missing[missing_n]);
            needed_by[missing_n][0] = 0;
            if (needed) wine_path(needed, end, needed_by[missing_n], sizeof(needed_by[0]));
            if (!seen) missing_n++;
        }
        if ((found = after(line, end, "trace:loaddll:build_module Loaded L\""))) {
            char path[160];
            const char *at = after(found, end, "\" at ");
            wine_path(found, end, path, sizeof(path));
            if (at && modules && modules_n < NOTE_MODULES) {
                pc5_copy(modules[modules_n].path, sizeof(modules[0].path), path);
                modules[modules_n++].base = strtoull(at, NULL, 16);
            }
            const char *name = base_name(path);
            for (size_t i = 0; i < sizeof(DRAWING) / sizeof(DRAWING[0]); i++) {
                if (!equal_ci(name, DRAWING[i])) continue;
                int seen = 0;
                for (int j = 0; j < libs_n; j++) seen |= !strncmp(libs[j], DRAWING[i], strlen(DRAWING[i]));
                if (seen || libs_n >= NOTE_LIBS) break;
                if (!is_windows_file(path)) snprintf(libs[libs_n++], sizeof(libs[0]), "%s (the game's own: %s)", DRAWING[i], path);
                else snprintf(libs[libs_n++], sizeof(libs[0]), "%s (%s)", DRAWING[i],
                              after(found, end, ": native") ? "native" : "builtin");
                break;
            }
        }
        if (!dxvk[0] && (found = after(line, end, "DXVK: ")) && *found >= '0' && *found <= '9')
            word(found, end, dxvk, sizeof(dxvk));
        if (after(line, end, ":vkd3d-proton:")) vkd3d = 1;
        /* A picture one Direct3D 11 device shared that another couldn't open (DXVK), once a frame
         * while a video plays: the video shows green (Unreal Engine's video player). */
        if (after(line, end, "OpenSharedResourceGeneric: Handle not found")) unshared++;
        if (after(line, end, "D3D11: A device shares a Direct3D 11 device's Vulkan device")) shared_on = 1;
        if (after(line, end, "OpenGL Device: zink") || after(line, end, "PW_WINE64 zink provider=ok")) zink = 1;
        if (!locale[0] && (found = after(line, end, "PW_WINE64 pc5 locale="))) word(found, end, locale, sizeof(locale));
        if (after(line, end, " PC5 tile game=")) tile = 1;
        /* How PC5 started a Godot 4 game (#1037: "PC5 Godot: d3d12 after an OpenGL crash"). */
        if (!godot[0] && (found = after(line, end, " PC5 Godot: "))) line_text(found, end, godot, sizeof(godot));
        /* The programs it started: the console runs one at a time. */
        if ((found = after(line, end, "trace:process:NtCreateUserProcess L\""))) {
            const char *image = after(found, end, "image L\"");
            wine_path(image ? image : found, end, pending, sizeof(pending));
            /* Wine's own programs, started at each start, left out; Windows' own a game starts
             * (cmd.exe running wmic for Metro Exodus) are the game's. */
            static const char *const wine_own[] = { "wineboot.exe", "winedevice.exe", "services.exe", "plugplay.exe",
                                                    "explorer.exe", "rpcss.exe", "winemenubuilder.exe", "svchost.exe" };
            for (size_t i = 0; i < sizeof(wine_own) / sizeof(wine_own[0]); i++)
                if (is_windows_file(pending) && equal_ci(base_name(pending), wine_own[i])) pending[0] = 0;
        }
        if (pending[0] && after(line, end, "process creation is not supported")) {
            note_program(programs, &programs_n, pending, STARTED_NOT);
            pending[0] = 0;
        }
        if ((found = after(line, end, "wine-ps5: hand-off to ")) && after(line, end, ": this program ends")) {
            char path[160];
            line_text(found, after(line, end, ": this program ends") - strlen(": this program ends"), path, sizeof(path));
            note_program(programs, &programs_n, path, STARTED_HANDED);
        }
        if ((found = after(line, end, "wine-ps5: ")) && after(line, end, " is a helper")) {
            char path[160];
            line_text(found, after(line, end, " is a helper") - strlen(" is a helper"), path, sizeof(path));
            note_program(programs, &programs_n, path, STARTED_HELPER);
        }
        if (!crash[0] && (found = after(line, end, "Unhandled ")) &&
            (!strncmp(found, "exception", 9) || !strncmp(found, "page fault", 10) || !strncmp(found, "division by zero", 16)))
            line_text(found - 10, end, crash, sizeof(crash));
        /* What the game itself printed about memory (Unity's "Could not allocate memory"). */
        if (after(line, end, " STDOUT ") || after(line, end, " STDERR ")) {
            static const char *const phrases[] = { "out of memory", "could not allocate", "failed to allocate",
                                                   "allocation failed", "e_outofmemory", "bad_alloc" };
            for (size_t i = 0; i < sizeof(phrases) / sizeof(phrases[0]); i++)
                if (contains_ci_range(line, end, phrases[i])) {
                    const char *from = after(line, end, " STDOUT ");
                    if (!from) from = after(line, end, " STDERR ");
                    if (!said_n++) line_text(from, end, said, sizeof(said));
                    break;
                }
        }
        if (after(line, end, "PW_WINE64 memory flexible_free=")) {
            long long v = field(line, end, "flexible_free=");
            if (v >= 0 && (free_low < 0 || v < free_low)) free_low = v;
            if ((v = field(line, end, " dmem_peak=")) > dmem_peak) dmem_peak = v;
            if ((v = field(line, end, " dmem_failures=")) > dmem_failures) dmem_failures = v;
        }
        if (after(line, end, "PW_WINE64 alive ")) { alive = line; alive_end = end; }
        if ((found = after(line, end, "WINE ")) && (found = after(found, end, ":err:")))
            note_error(errors, &errors_n, found - 4, end);
        else if ((found = after(line, end, "WINESERVER ")) && (after(found, end, "can't ") || after(found, end, "failed")))
            note_error(errors, &errors_n, found, end);
        line = end + 1;
    }

    size_t before = out->len;
    pc5_buf_puts(out, "\nWhat the log shows:\n");
    size_t heading = out->len;
    if (first_t >= 0 && last_t >= first_t) {
        long long s = (long long)(last_t - first_t);
        if (s < 60) pc5_buf_printf(out, "  It ran for %lld s.\n", s);
        else pc5_buf_printf(out, "  It ran for %lld min %lld s.\n", s / 60, s % 60);
    }
    if (crash[0]) {
        const char *code = strstr(crash, "exception 0x"), *at = strstr(crash, " at address ");
        const char *meaning = code ? exception_text(strtoul(code + 10, NULL, 16)) : NULL;
        if (strstr(crash, "division by zero")) meaning = "a division by zero";
        else if (strstr(crash, "page fault on ")) {
            const char *to = strstr(crash, " access to ");
            unsigned long long address = to ? strtoull(to + 11, NULL, 16) : 1ull << 40;
            meaning = address < 0x10000 ? "a page fault near address 0: a null pointer" : "a page fault: it used memory it doesn't have";
        }
        if (meaning) pc5_buf_printf(out, "  Its crash was %s.\n", meaning);
        if (at && modules) {
            unsigned long long pc = strtoull(at + 12, NULL, 16), best = 0;
            int found = -1;
            for (int i = 0; i < modules_n; i++)
                if (modules[i].base <= pc && modules[i].base >= best) { best = modules[i].base; found = i; }
            /* A module is rarely larger than 256 MiB: further away, the address is in no module. */
            if (found >= 0 && pc - best < (256ull << 20))
                pc5_buf_printf(out, "  The crash address is %#llx past the start of %s, the nearest module below it.\n",
                               pc - best, modules[found].path);
        }
    }
    for (int i = 0; i < missing_n; i++)
        pc5_buf_printf(out, "  A DLL it needs isn't there: %s, needed by %s.\n", missing[i], needed_by[i][0] ? needed_by[i] : "?");
    for (int i = 0; i < programs_n; i++)
        pc5_buf_printf(out, "  It started %s: %s.\n", programs[i].name,
                       programs[i].how == STARTED_HANDED   ? "handed over, PC5 started it in the game's place"
                       : programs[i].how == STARTED_HELPER ? "a helper PC5 leaves out"
                                                           : "it couldn't start, the console runs one program at a time");
    if (libs_n || dxvk[0] || vkd3d || zink) {
        pc5_buf_puts(out, "  Drawing:");
        for (int i = 0; i < libs_n; i++) pc5_buf_printf(out, "%s %s", i ? "," : "", libs[i]);
        if (dxvk[0]) pc5_buf_printf(out, "%s DXVK %s", libs_n ? ";" : "", dxvk);
        if (vkd3d) pc5_buf_printf(out, "%s vkd3d-proton", libs_n || dxvk[0] ? ";" : "");
        if (zink) pc5_buf_printf(out, "%s zink (OpenGL on Vulkan)", libs_n || dxvk[0] || vkd3d ? ";" : "");
        pc5_buf_puts(out, ".\n");
    }
    if (said_n) pc5_buf_printf(out, "  The game said: %s%s\n", said, said_n > 1 ? " (and more like it)" : "");
    if (godot[0]) pc5_buf_printf(out, "  PC5 Godot: %s.\n", godot);
    if (unshared)
        pc5_buf_printf(out, "  Pictures one of its Direct3D 11 devices shared couldn't be opened by another (%d times): "
                            "its videos may show green%s.\n",
                       unshared, shared_on ? ", though its devices share one Vulkan device"
                                           : "; its devices don't share one Vulkan device (d3d11.shareDevice)");
    if (free_low >= 0 || dmem_peak >= 0) {
        pc5_buf_puts(out, "  Memory:");
        if (free_low >= 0) pc5_buf_printf(out, " flexible memory free at least %lld MB", free_low / 1024);
        if (dmem_peak >= 0) pc5_buf_printf(out, "%s direct memory in use at most %lld MB", free_low >= 0 ? "," : "", dmem_peak / 1024);
        if (dmem_failures > 0) pc5_buf_printf(out, ", %lld direct memory requests refused", dmem_failures);
        pc5_buf_puts(out, ".\n");
    }
    if (alive) {
        long long shown = field(alive, alive_end, " shown="), vk = field(alive, alive_end, " vk_shown=");
        long long audio = field(alive, alive_end, " audio="), audible = field(alive, alive_end, " audible=");
        char size[24] = "";
        const char *last = after(alive, alive_end, " last=");
        if (last) word(last, alive_end, size, sizeof(size));
        pc5_buf_printf(out, "  At its last check: pictures shown %lld (Vulkan %lld), the last %s; sound blocks %lld, %lld of them audible.\n",
                       shown, vk, size[0] ? size : "?", audio, audible);
        /* Those count what Windows drew and PC5's own loading pictures. A game drawing with
         * Direct3D, OpenGL or Vulkan shows its own pictures through its swap chain, which
         * neither counts: "Vulkan 4" there is not a game that stopped drawing (#745, #747). */
        if (libs_n || dxvk[0] || vkd3d || zink)
            pc5_buf_puts(out, "  (Those count what Windows drew and PC5's loading screen, not the pictures the game "
                              "drew itself: those show as \"swapchain presents\" and in its fps.)\n");
    }
    if (locale[0]) pc5_buf_printf(out, "  The language it was given: %s.\n", locale);
    pc5_buf_printf(out, "  Started from %s.\n", tile ? "its tile on the console's home screen" : "PC5's library");
    /* The errors seen most, those every start has left out. */
    for (int shown = 0; shown < NOTE_ERRORS_SHOWN && errors_n; shown++) {
        int top = 0;
        for (int i = 1; i < errors_n; i++)
            if (errors[i].count > errors[top].count) top = i;
        if (!errors[top].count) break;
        if (!shown) pc5_buf_puts(out, "  Wine's errors (those every start has left out):\n");
        pc5_buf_printf(out, "    %s%s", errors[top].text, errors[top].count > 1 ? "" : "\n");
        if (errors[top].count > 1) pc5_buf_printf(out, " (%d times)\n", errors[top].count);
        errors[top].count = 0;
    }
    if (out->len == heading) out->len = before;
    free(modules);
}

/* ---- tidying ------------------------------------------------------------------------ */

/* Days since 1970-01-01 to a date (Howard Hinnant's civil_from_days). */
static void civil(int64_t days, int *year, int *month, int *day)
{
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    unsigned doe = (unsigned)(days - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *day = (int)(doy - (153 * mp + 2) / 5 + 1);
    *month = (int)(mp < 10 ? mp + 3 : mp - 9);
    *year = (int)(yoe + era * 400 + (*month <= 2));
}

static int stamp(int64_t time, int offset_s, char *out, size_t size)
{
    int64_t local = time + offset_s, days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
    int64_t seconds = local - days * 86400;
    int year, month, day;
    civil(days, &year, &month, &day);
    return pc5_format(out, size, "%04d-%02d-%02d_%02d-%02d", year, month, day, (int)(seconds / 3600),
                      (int)(seconds / 60 % 60));
}

/* The session running now: the one before next.txt's. -1 when unknown. */
static int current_session(const char *logs)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    int current = -1;

    if (!pc5_join(path, sizeof(path), logs, "next.txt") && !pc5_read_file(path, &text, 32)) {
        int next = atoi((char *)text.data);
        if (next >= 0 && next < SESSIONS) current = (next + SESSIONS - 1) % SESSIONS;
    }
    pc5_buf_free(&text);
    return current;
}

/* A session's parts in order (PARTS), as one text. 0, or -1 when its newest part can't be
 * read. */
static int read_session(const char *logs, int session, Pc5Buf *text)
{
    char path[PC5_PATH];

    for (int i = 0; i < PART_COUNT; i++) {
        Pc5Buf part = { 0 };
        int failed;
        if (pc5_format(path, sizeof(path), "%s/session-%d.%slog", logs, session, PARTS[i][0])) return -1;
        if (i < NEWEST && !pc5_is_file(path)) continue;
        failed = pc5_read_file(path, &part, 64u << 20) || pc5_buf_put(text, part.data, part.len);
        pc5_buf_free(&part);
        if (failed && i == NEWEST) return -1;
    }
    return 0;
}

/* ---- the game's own files ------------------------------------------------------------- */

static int contains_ci(const char *text, const char *needle)
{
    size_t n = strlen(needle);
    for (; *text; text++) {
        size_t i = 0;
        while (i < n && text[i] && pc5_lower((unsigned char)text[i]) == needle[i]) i++;
        if (i == n) return 1;
    }
    return 0;
}

/* What a file of this name is to a report: 1 a log (its end is enough), 2 a
 * crash dump (whole or not at all), 0 nothing. */
static int game_file_kind(const char *name)
{
    if (pc5_ends_with_ci(name, ".dmp") || pc5_ends_with_ci(name, ".mdmp")) return 2;
    if (pc5_ends_with_ci(name, ".log")) return 1;
    if (pc5_ends_with_ci(name, ".txt"))
        return contains_ci(name, "log") || contains_ci(name, "crash") || contains_ci(name, "error");
    if (pc5_ends_with_ci(name, ".html") || pc5_ends_with_ci(name, ".htm"))
        return contains_ci(name, "log") || contains_ci(name, "crash");
    if (pc5_ends_with_ci(name, ".xml") || pc5_ends_with_ci(name, ".json") || pc5_ends_with_ci(name, ".runtime-xml"))
        return contains_ci(name, "crash");
    return 0;
}

typedef struct Collect {
    Pc5Zip *zip;
    Pc5Buf *about;
    Pc5LogIssue *issue;
    int64_t from, to;
    int offset_s;
    int files, entries;
    uint64_t bytes;
} Collect;

/* The last max bytes of a file (all of it when it is smaller); *cut when the start was left out. */
static int read_end(const char *path, uint64_t size, size_t max, Pc5Buf *out, int *cut)
{
    int fd = open(path, O_RDONLY);
    size_t want = size > max ? max : (size_t)size;
    *cut = size > max;
    if (fd < 0) return -1;
    if ((*cut && lseek(fd, (off_t)(size - want), SEEK_SET) < 0) || pc5_buf_reserve(out, want)) {
        close(fd);
        return -1;
    }
    while (out->len < want) {
        ssize_t n = read(fd, out->data + out->len, want - out->len);
        if (n <= 0) break;
        out->len += (size_t)n;
    }
    close(fd);
    return 0;
}

/* A text log larger than max: its first head bytes, a line saying what was left out, and its
 * last bytes, max in all. */
static int read_ends(const char *path, uint64_t size, size_t max, size_t head, Pc5Buf *out)
{
    char gap[96], amount[32];
    int fd = open(path, O_RDONLY), failed = 0;
    if (fd < 0) return -1;
    pc5_size_text(size - max, amount, sizeof(amount));
    snprintf(gap, sizeof(gap), "\n[... PC5 left out %s here: the log's start and end are kept ...]\n", amount);
    size_t tail = max - head;
    failed = pc5_buf_reserve(out, max + strlen(gap));
    for (int part = 0; part < 2 && !failed; part++) {
        size_t want = part ? tail : head, got = 0;
        if (part && (pc5_buf_puts(out, gap) || lseek(fd, (off_t)(size - tail), SEEK_SET) < 0)) { failed = 1; break; }
        while (got < want) {
            ssize_t n = read(fd, out->data + out->len, want - got);
            if (n <= 0) break;
            out->len += (size_t)n;
            got += (size_t)n;
        }
    }
    close(fd);
    return failed ? -1 : 0;
}

static void windows_path(const char *rel, char *out, size_t size)
{
    size_t n = 0;
    if (size < 4) return;
    out[n++] = 'C'; out[n++] = ':'; out[n++] = '\\';
    for (; *rel && n + 1 < size; rel++) out[n++] = *rel == '/' ? '\\' : *rel;
    out[n] = 0;
}

/* <ErrorMessage> of an Unreal crash report in data, as the issue's cause. */
static void crash_message(const Pc5Buf *data, Pc5LogIssue *issue)
{
    const char *text = (const char *)data->data, *end = text + data->len;
    const char *open = text ? after(text, end, "<ErrorMessage>") : NULL, *close = NULL;
    if (!open) return;
    for (const char *p = open; p + 15 <= end && !close; p++)
        if (!memcmp(p, "</ErrorMessage>", 15)) close = p;
    if (!close || close == open) return;
    size_t n = 0;
    for (const char *p = open; p < close && n + 1 < sizeof(issue->cause_what); p++) {
        char ch = *p == '\r' || *p == '\n' || *p == '\t' ? ' ' : *p;
        if (ch == ' ' && (!n || issue->cause_what[n - 1] == ' ')) continue;
        issue->cause_what[n++] = ch;
    }
    while (n && issue->cause_what[n - 1] == ' ') n--;
    issue->cause_what[n] = 0;
    if (n) issue->cause = PC5_CAUSE_CRASH_REPORT;
}

/* A game's own files go to GitHub in a report: the IDs they hold for the player's machine or
 * account are zeros there, their length kept. Unreal's crash report's <MachineId>, <LoginId>,
 * <EpicAccountId> and <UserName>, and an analytics log's "session_id", "user_id" and the like. */
/* A private network's IPv4 address at data[at] (10/8, 172.16/12, 192.168/16, 100.64/10): its
 * length, its last two numbers' digits blanked to 'x' (what kind of network it was stays). As
 * Playden's diagnostics/redaction does with the home network's addresses. */
static size_t scrub_address(unsigned char *data, size_t length, size_t at)
{
    unsigned octet[4];
    size_t start[4], end[4], i = at;
    if (at && ((data[at - 1] >= '0' && data[at - 1] <= '9') || data[at - 1] == '.')) return 0;
    for (int k = 0; k < 4; k++) {
        size_t digits = 0;
        octet[k] = 0;
        start[k] = i;
        while (i < length && data[i] >= '0' && data[i] <= '9' && digits < 4) octet[k] = octet[k] * 10 + (unsigned)(data[i++] - '0'), digits++;
        if (!digits || digits > 3 || octet[k] > 255) return 0;
        end[k] = i;
        if (k < 3) {
            if (i >= length || data[i] != '.') return 0;
            i++;
        }
    }
    if (i < length && ((data[i] >= '0' && data[i] <= '9') || (data[i] == '.' && i + 1 < length && data[i + 1] >= '0' && data[i + 1] <= '9')))
        return 0;
    int private_net = octet[0] == 10 || (octet[0] == 172 && octet[1] >= 16 && octet[1] <= 31) ||
                      (octet[0] == 192 && octet[1] == 168) || (octet[0] == 100 && octet[1] >= 64 && octet[1] <= 127);
    if (!private_net) return 0;
    for (int k = 2; k < 4; k++)
        for (size_t j = start[k]; j < end[k]; j++) data[j] = 'x';
    return i - at;
}

void pc5_logs_scrub_ids(unsigned char *data, size_t length)
{
    static const char *const tags[] = { "MachineId", "LoginId", "EpicAccountId", "UserName" };
    if (data) {
        /* the home network's addresses, and any bearer token */
        for (size_t at = 0; at < length; at++) {
            if (data[at] >= '0' && data[at] <= '9') {
                size_t n = scrub_address(data, length, at);
                if (n) at += n - 1;
            } else if (at + 7 <= length && !memcmp(data + at, "Bearer ", 7)) {
                for (size_t i = at + 7; i < length && data[i] > ' ' && data[i] != '"'; i++) data[i] = '0';
            }
        }
    }
    static const char *const keys[] = { "session_id", "user_id", "device_id", "machine_id", "account_id",
                                        "android_id", "google_aid", "ios_id", "uuid" };
    char needle[48];

    if (!data) return;
    for (size_t t = 0; t < sizeof(tags) / sizeof(tags[0]); t++) {
        size_t n = (size_t)snprintf(needle, sizeof(needle), "<%s>", tags[t]);
        for (size_t at = 0; at + n <= length; at++) {
            if (memcmp(data + at, needle, n)) continue;
            for (size_t i = at + n; i < length && data[i] != '<' && data[i] != '\n'; i++) data[i] = '0';
        }
    }
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
        size_t n = (size_t)snprintf(needle, sizeof(needle), "\"%s\"", keys[k]);
        for (size_t at = 0; at + n <= length; at++) {
            if (memcmp(data + at, needle, n)) continue;
            size_t i = at + n;
            while (i < length && (data[i] == ' ' || data[i] == ':')) i++;
            if (i >= length || data[i] != '"') continue;   /* a number or null: nothing to blank */
            for (i++; i < length && data[i] != '"' && data[i] != '\n'; i++) data[i] = '0';
        }
    }
}

static void walk(Collect *c, const char *dir, const char *rel, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *entry;

    if (!d) return;
    while ((entry = readdir(d)) && c->entries < GAME_ENTRIES_MAX && c->files < GAME_FILES_MAX) {
        char full[PC5_PATH], inner[PC5_PATH], shown[PC5_PATH];
        struct stat st;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        c->entries++;
        if (pc5_join(full, sizeof(full), dir, entry->d_name) ||
            pc5_format(inner, sizeof(inner), "%s%s%s", rel, rel[0] ? "/" : "", entry->d_name) || stat(full, &st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < GAME_DEPTH_MAX) walk(c, full, inner, depth + 1);
            continue;
        }
        int kind = S_ISREG(st.st_mode) ? game_file_kind(entry->d_name) : 0;
        if (!kind || (int64_t)st.st_mtime < c->from || (int64_t)st.st_mtime > c->to) continue;
        windows_path(inner, shown, sizeof(shown));
        uint64_t size = (uint64_t)st.st_size;
        char amount[32];
        pc5_size_text(size, amount, sizeof(amount));
        if (kind == 2 && size > GAME_DUMP_MAX) {
            pc5_buf_printf(c->about, "  left out, too large to attach: %s (%s)\n", shown, amount);
            continue;
        }
        uint64_t taken = kind == 1 && size > GAME_TEXT_MAX ? GAME_TEXT_MAX : size;
        if (c->bytes + taken > GAME_BYTES_MAX) {
            pc5_buf_printf(c->about, "  left out, no room: %s (%s)\n", shown, amount);
            continue;
        }
        Pc5Buf data = { 0 };
        char name[PC5_PATH + 8];
        int cut = 0;
        int unread = kind == 1 && size > GAME_TEXT_MAX ? (cut = 1, read_ends(full, size, GAME_TEXT_MAX, GAME_TEXT_HEAD, &data))
                                                     : read_end(full, size, kind == 1 ? GAME_TEXT_MAX : GAME_DUMP_MAX, &data, &cut);
        if (!unread && kind == 1) pc5_logs_scrub_ids(data.data, data.len);
        if (!unread &&
            !pc5_format(name, sizeof(name), "game/%s", inner) &&
            !pc5_zip_add(c->zip, name, data.data, data.len, (int64_t)st.st_mtime + c->offset_s)) {
            c->files++;
            c->bytes += data.len;
            /* Unreal's crash report says what it was ("Unhandled Exception: EXCEPTION_ACCESS_VIOLATION
             * writing address 0x0..."): the likely cause when the log showed none. */
            if (!c->issue->cause && pc5_ends_with_ci(entry->d_name, "CrashContext.runtime-xml"))
                crash_message(&data, c->issue);
            pc5_buf_printf(c->about, "  %s (%s%s)\n", shown, amount, cut ? ", its first 256 KB and last 1.75 MB" : "");
        }
        pc5_buf_free(&data);
    }
    closedir(d);
}

/* Where the game's files are: its prefix's drive_c, under root/prefixes (the
 * name the log gives, so the same log read anywhere finds them). */
static int game_drive(const char *root, const Pc5LogIssue *issue, char *out, size_t size)
{
    const char *name = strrchr(issue->prefix, '/');
    name = name ? name + 1 : issue->prefix;
    if (!name[0]) name = issue->profile;
    if (!name[0] || !strcmp(name, "default") || strstr(name, "..")) return -1;
    return pc5_format(out, size, "%s/prefixes/%s/drive_c", root, name);
}

/* The folder the game's program is in, under drive_c: C:\Games\Name\x64\game.exe gives
 * Games/Name (its top two folders, where a game writes beside itself). */
static int game_folder(const char *exe, char *out, size_t size)
{
    const char *p = exe;
    size_t n = 0;
    int parts = 0;
    if (pc5_lower((unsigned char)p[0]) < 'a' || pc5_lower((unsigned char)p[0]) > 'z' || p[1] != ':' || p[2] != '\\')
        return -1;
    for (p += 3; *p && n + 1 < size; p++) {
        if (*p == '\\') {
            if (++parts == 2) break;
            out[n++] = '/';
        } else {
            out[n++] = *p;
        }
    }
    out[n] = 0;
    return parts >= 1 && n && !strstr(out, "..") ? 0 : -1;
}

/* What PC5 saw of Steam when the game started (pc5_steam_check_keep: the game's
 * pc5/steam-check.txt), for about.txt. */
static void steam_check(const char *root, const Pc5LogIssue *issue, Pc5Buf *about)
{
    char drive[PC5_PATH], path[PC5_PATH];
    Pc5Buf text = { 0 };
    if (game_drive(root, issue, drive, sizeof(drive)) || strlen(drive) < 9) return;
    drive[strlen(drive) - 8] = 0;   /* "/drive_c" off: the game's prefix */
    if (pc5_format(path, sizeof(path), "%s/pc5/steam-check.txt", drive) || !pc5_is_file(path) ||
        pc5_read_file(path, &text, 16 * 1024) || !text.len) {
        pc5_buf_free(&text);
        return;
    }
    pc5_buf_puts(about, "\nSteam, as PC5 saw it when the game started:\n");
    pc5_buf_put(about, text.data, text.len);
    pc5_buf_free(&text);
}

static void collect_game_files(const char *root, Pc5LogIssue *issue, Pc5Zip *zip, Pc5Buf *about, int offset_s)
{
    char drive[PC5_PATH], dir[PC5_PATH], folder[PC5_PATH];
    Collect c = { zip, about, issue, issue->time - GAME_BEFORE_S, issue->ended + GAME_AFTER_S, offset_s, 0, 0, 0 };

    if (game_drive(root, issue, drive, sizeof(drive)) || !pc5_is_dir(drive)) return;
    pc5_buf_puts(about, "\nThe game's own files, written while it ran:\n");
    size_t before = about->len;
    if (!pc5_join(dir, sizeof(dir), drive, "users")) walk(&c, dir, "users", 1);
    if (!game_folder(issue->exe, folder, sizeof(folder)) && strncmp(folder, "users/", 6) &&
        !pc5_join(dir, sizeof(dir), drive, folder))
        walk(&c, dir, folder, 2);
    if (about->len == before) pc5_buf_puts(about, "  none\n");
    issue->files = c.files;
}

/* ---- keeping a session ---------------------------------------------------------------- */

static void about_page(Pc5Buf *about, const Pc5LogIssue *issue, const char *when, const char *base)
{
    pc5_buf_printf(about, "Kept by PC5 %s for a report: https://github.com/bornaradusin/PC5/issues\n\n", PC5_VERSION);
    if (!strcmp(issue->profile, "launcher")) pc5_buf_printf(about, "PC5's own session, begun %s.\n", when);
    else pc5_buf_printf(about, "The game %s, begun %s (the console's clock).\n", issue->profile, when);
    if (issue->exe[0]) pc5_buf_printf(about, "Program: %s\n", issue->exe);
    if (issue->exe[0])
        pc5_buf_printf(about, "Launch options: %s\n", issue->arguments[0] ? issue->arguments : "none (no launch.txt beside the program)");
    if (issue->firmware[0]) pc5_buf_printf(about, "Console firmware: %s\n", issue->firmware);
    pc5_buf_printf(about, "What PC5 saw: %s%s%s\n", pc5_log_problem_text(issue->problem), issue->detail[0] ? ": " : "",
                   issue->detail);
    char cause[260];
    pc5_log_cause_text(issue, cause, sizeof(cause));
    if (cause[0]) pc5_buf_printf(about, "Likely cause: %s.\n", cause);
    if (!issue->closed)
        pc5_buf_puts(about, "Its log has no end line: it was closed with the PS button, or the console stopped while it ran.\n");
    pc5_buf_printf(about, "\nPC5's log: %s.log, with %s-earlier.log and %s-start.log when the session was long, and "
                          "%s-crash.log, the part with its crash, when a long session went on after it.\n",
                   base, base, base, base);
}

static int part_path(const char *logs, int session, const char *part, char *out, size_t size)
{
    return pc5_format(out, size, "%s/session-%d.%slog", logs, session, part);
}

/* ---- the console's kernel messages (pc5_logs.h) ---------------------------------------- */

enum { KMSG_AT = 256, KMSG_MAX = 1 << 20, KMSG_EVERY_MS = 3000, KMSG_BUFFER = 4 << 20 };

/* Anywhere but the console: none (pc5_game_ps5.c has the console's). */
__attribute__((weak)) int pc5_kmsg_read(Pc5Buf *out)
{
    (void)out;
    errno = ENOSYS;
    return -1;
}

static int kmsg_hex(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* The kernel's messages go to GitHub in a report: a MAC address (aa:bb:cc:dd:ee:ff) and a run
 * of 32 hex digits or more (a console's IDPS or PSID, 16 bytes) are blanked to x, their length
 * kept; an address in memory (16 digits at most) stays. */
static void kmsg_scrub(unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length;) {
        if (!kmsg_hex(data[i]) || (i && (kmsg_hex(data[i - 1]) || data[i - 1] == ':'))) {
            i++;
            continue;
        }
        size_t j = i, groups = 0;
        while (j + 1 < length && kmsg_hex(data[j]) && kmsg_hex(data[j + 1]) && groups < 6) {
            groups++;
            j += 2;
            if (groups < 6 && (j >= length || data[j] != ':')) break;
            if (groups < 6) j++;
        }
        if (groups == 6 && (j >= length || !kmsg_hex(data[j]))) {
            for (size_t k = i; k < j; k++)
                if (data[k] != ':') data[k] = 'x';
            i = j;
            continue;
        }
        j = i;
        while (j < length && kmsg_hex(data[j])) j++;
        if (j - i >= 32) memset(data + i, 'x', j - i);
        i = j;
    }
}

static int kmsg_path(const char *logs, int session, const char *part, char *out, size_t size)
{
    return pc5_format(out, size, "%s/session-%d.%s", logs, session, part);
}

/* Where text's new part begins after the bytes last seen (at): just after their last place
 * in it, else 0 with *gap set, as the buffer went round past them. */
static size_t kmsg_after(const Pc5Buf *now, const Pc5Buf *at, int *gap)
{
    *gap = 0;
    if (!at->len) return 0;
    if (now->len >= at->len)
        for (size_t i = now->len - at->len + 1; i-- > 0;)
            if (!memcmp(now->data + i, at->data, at->len)) return i + at->len;
    *gap = 1;
    return 0;
}

static int kmsg_append(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "ab");
    if (!file) return -1;
    int failed = size && fwrite(data, 1, size, file) != size;
    /* On disk now: a kernel panic or a power cut would otherwise lose the last
     * messages, the ones that say why (#1112). Only runs when there is something new. */
    failed |= fflush(file) != 0;
    if (!failed) fsync(fileno(file));
    failed |= fclose(file) != 0;
    return failed ? -1 : 0;
}

int pc5_kmsg_record(const char *logs, int session, int fresh, const Pc5Buf *now, const char *note)
{
    char log[PC5_PATH], earlier[PC5_PATH], at_path[PC5_PATH];
    Pc5Buf at = { 0 };
    int failed = 0;

    if (kmsg_path(logs, session, "kernel.log", log, sizeof(log)) ||
        kmsg_path(logs, session, "kernel-earlier.log", earlier, sizeof(earlier)) ||
        kmsg_path(logs, session, "kernel.at", at_path, sizeof(at_path)))
        return -1;
    if (fresh) {
        unlink(log);
        unlink(earlier);
        static const char head[] = "PC5: the console's kernel messages while this session ran (kern.msgbuf, read every 3 s)\n";
        failed = kmsg_append(log, head, sizeof(head) - 1);
    } else {
        int gap;
        if (pc5_read_file(at_path, &at, KMSG_AT * 2)) return -1;   /* not recorded: nothing to add to */
        size_t from = kmsg_after(now, &at, &gap);
        pc5_buf_free(&at);
        if (from < now->len) {
            struct stat st;
            if (!stat(log, &st) && (uint64_t)st.st_size > KMSG_MAX) {
                unlink(earlier);
                rename(log, earlier);
            }
            if (note) failed |= kmsg_append(log, note, strlen(note)) || kmsg_append(log, "\n", 1);
            if (gap) {
                static const char missed[] = "--- (some messages were missed: the console's buffer went round)\n";
                failed |= kmsg_append(log, missed, sizeof(missed) - 1);
            }
            failed |= kmsg_append(log, now->data + from, now->len - from);
            if (now->data[now->len - 1] != '\n') failed |= kmsg_append(log, "\n", 1);
        }
    }
    size_t keep = now->len < KMSG_AT ? now->len : KMSG_AT;
    if (!failed && keep) failed = pc5_write_file(at_path, now->data + now->len - keep, keep);
    return failed ? -1 : 0;
}

typedef struct KmsgRun {
    char logs[PC5_PATH];
    int session;
    void (*log)(const char *line);
} KmsgRun;

static void *kmsg_main(void *arg)
{
    KmsgRun *run = arg;
    Pc5Buf now = { 0 };
    int fresh = 1;

    for (;;) {
        now.len = 0;
        if (pc5_kmsg_read(&now) || !now.len) {
            if (fresh && run->log && errno != ENOSYS) {   /* ENOSYS: not a console */
                char line[96];
                snprintf(line, sizeof(line), "PC5 kernel messages: not readable (errno %d)", errno);
                run->log(line);
            }
            if (fresh) break;
        } else {
            if (pc5_kmsg_record(run->logs, run->session, fresh, &now, NULL) && fresh) break;
            if (fresh && run->log) {
                char line[96];
                snprintf(line, sizeof(line), "PC5 kernel messages: recorded, %zu bytes in the buffer", now.len);
                run->log(line);
            }
            fresh = 0;
        }
        struct timespec wait = { KMSG_EVERY_MS / 1000, (KMSG_EVERY_MS % 1000) * 1000000L };
        nanosleep(&wait, NULL);
    }
    pc5_buf_free(&now);
    pc5_free(run);
    return NULL;
}

void pc5_kmsg_start(const char *root, void (*log)(const char *line))
{
    static int started;
    KmsgRun *run;
    pthread_t thread;

    if (started) return;
    if (!(run = pc5_alloc(sizeof(*run)))) return;
    run->log = log;
    if (pc5_format(run->logs, sizeof(run->logs), "%s/logs", root) || (run->session = current_session(run->logs)) < 0 ||
        pc5_thread_start(&thread, kmsg_main, run, 1)) {
        pc5_free(run);
        return;
    }
    started = 1;
}

/* The kernel messages that came after session ended, when it is the one just before this one:
 * the console has them still, unless it went round since. */
static void kmsg_after_end(const char *logs, int session)
{
    char at_path[PC5_PATH];
    int current = current_session(logs);
    Pc5Buf now = { 0 };

    if (current < 0 || session != (current + SESSIONS - 1) % SESSIONS ||
        kmsg_path(logs, session, "kernel.at", at_path, sizeof(at_path)) || !pc5_is_file(at_path))
        return;
    if (!pc5_kmsg_read(&now) && now.len)
        pc5_kmsg_record(logs, session, 0, &now, "--- read when PC5 opened again: what came after, this session's own start among it");
    pc5_buf_free(&now);
}

static void kmsg_remove(const char *logs, int session)
{
    static const char *const parts[] = { "kernel.log", "kernel-earlier.log", "kernel.at" };
    char path[PC5_PATH];
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        if (!kmsg_path(logs, session, parts[i], path, sizeof(path))) unlink(path);
}

/* The session's parts as plain files, kind-<when>_<profile>.log, -earlier.log, -crash.log
 * and -start.log: when a zip can't be written. The newest first: without it, nothing. */
static int keep_plain(const char *logs, int session, const char *base, char *out, size_t size)
{
    char from[PC5_PATH], to[PC5_PATH];
    for (int i = NEWEST; i >= 0; i--) {
        if (part_path(logs, session, PARTS[i][0], from, sizeof(from)) ||
            pc5_format(to, sizeof(to), "%s/%s%s.log", logs, base, PARTS[i][1]))
            return -1;
        if (!pc5_exists(from)) continue;
        if (rename(from, to)) return i < NEWEST ? 0 : -1;
        if (i == NEWEST) pc5_copy(out, size, to);
    }
    return 0;
}

/* Keeps session N as kind-<when>_<profile>.zip: its log's parts, the files the game wrote
 * while it ran, and a page saying what PC5 saw. The path in issue->file. */
static int keep(const char *root, const char *logs, int session, const char *kind, Pc5LogIssue *issue, int offset_s,
                int64_t now, const Pc5Buf *notes)
{
    char when[32], base[PC5_PATH], zip_path[PC5_PATH], log_path[PC5_PATH], when_text[48];
    Pc5Buf about = { 0 };
    Pc5Zip zip;
    int64_t at = issue->time ? issue->time : now;

    if (stamp(at, offset_s, when, sizeof(when))) return -1;
    for (int n = 1; n < 100; n++) {
        char suffix[8] = "";
        if (n > 1) snprintf(suffix, sizeof(suffix), "-%d", n);
        if (pc5_format(base, sizeof(base), "%s-%s_%s%s", kind, when, issue->profile, suffix) ||
            pc5_format(zip_path, sizeof(zip_path), "%s/%s.zip", logs, base) ||
            pc5_format(log_path, sizeof(log_path), "%s/%s.log", logs, base))
            return -1;
        if (!pc5_exists(zip_path) && !pc5_exists(log_path)) break;
    }
    pc5_copy(when_text, sizeof(when_text), when);
    if (strlen(when_text) == 16) { when_text[10] = ' '; when_text[13] = ':'; }

    if (!pc5_zip_open(&zip, zip_path)) {
        int failed = 0;
        for (int i = 0; i < PART_COUNT && !failed; i++) {
            char from[PC5_PATH], name[PC5_PATH + 16];
            Pc5Buf data = { 0 };
            struct stat st;
            if (part_path(logs, session, PARTS[i][0], from, sizeof(from)) || stat(from, &st)) continue;
            failed = pc5_read_file(from, &data, 64u << 20);
            if (!failed) pc5_logs_scrub_ids(data.data, data.len);   /* a report is public: no home network's addresses */
            failed = failed || pc5_format(name, sizeof(name), "%s%s.log", base, PARTS[i][1]) ||
                     pc5_zip_add(&zip, name, data.data, data.len, (int64_t)st.st_mtime + offset_s);
            pc5_buf_free(&data);
        }
        /* The console's kernel messages while it ran, and after it ended (read in pc5_logs_tidy). */
        int kernel = 0;
        for (int i = 0; i < 2 && !failed; i++) {
            static const char *const parts[2][2] = { { "kernel-earlier.log", "-kernel-earlier" }, { "kernel.log", "-kernel" } };
            char from[PC5_PATH], name[PC5_PATH + 24];
            Pc5Buf data = { 0 };
            struct stat st;
            if (kmsg_path(logs, session, parts[i][0], from, sizeof(from)) || stat(from, &st)) continue;
            if (pc5_read_file(from, &data, 4u << 20)) continue;
            pc5_logs_scrub_ids(data.data, data.len);
            kmsg_scrub(data.data, data.len);
            failed = pc5_format(name, sizeof(name), "%s%s.log", base, parts[i][1]) ||
                     pc5_zip_add(&zip, name, data.data, data.len, (int64_t)st.st_mtime + offset_s);
            kernel |= i == 1;
            pc5_buf_free(&data);
        }
        if (!failed) {
            /* The game's files first: its crash report may say the likely cause about.txt gives. */
            Pc5Buf files = { 0 };
            if (strcmp(issue->profile, "launcher")) collect_game_files(root, issue, &zip, &files, offset_s);
            about_page(&about, issue, when_text, base);
            if (kernel)
                pc5_buf_printf(&about, "The console's kernel messages: %s-kernel.log (with %s-kernel-earlier.log when "
                                       "there were many), from while it ran and after it ended.\n", base, base);
            if (notes && notes->len) pc5_buf_put(&about, notes->data, notes->len);
            if (strcmp(issue->profile, "launcher")) steam_check(root, issue, &about);
            if (files.len) pc5_buf_put(&about, files.data, files.len);
            pc5_buf_free(&files);
            failed = pc5_zip_add(&zip, "about.txt", about.data, about.len, now + offset_s);
        }
        pc5_buf_free(&about);
        if (!failed && !pc5_zip_close(&zip)) {
            for (int i = 0; i < PART_COUNT; i++) {
                char from[PC5_PATH];
                if (!part_path(logs, session, PARTS[i][0], from, sizeof(from))) unlink(from);
            }
            kmsg_remove(logs, session);
            pc5_copy(issue->file, sizeof(issue->file), zip_path);
            return 0;
        }
        if (failed) pc5_zip_abandon(&zip);
    }
    issue->files = 0;
    return keep_plain(logs, session, base, issue->file, sizeof(issue->file));
}

/* A kept log's name: kind-YYYY-MM-DD_HH-MM_<profile>[-N] then .zip, .log, -earlier.log,
 * -crash.log or -start.log. Its time in when (16 characters) and 1 when it is profile's. */
static int kept_for(const char *name, const char *kind, const char *profile, char when[17])
{
    size_t k = strlen(kind), p = strlen(profile);
    static const char *const ends[] = { ".zip", ".log", "-earlier.log", "-crash.log", "-start.log" };
    enum { ENDS = sizeof(ends) / sizeof(ends[0]) };
    if (strncmp(name, kind, k) || name[k] != '-' || strlen(name) < k + 18 || name[k + 17] != '_') return 0;
    memcpy(when, name + k + 1, 16);
    when[16] = 0;
    const char *rest = name + k + 18;
    if (strncmp(rest, profile, p)) return 0;
    rest += p;
    if (rest[0] == '-' && rest[1] >= '0' && rest[1] <= '9') {
        const char *digits = rest + 1;
        while (*digits >= '0' && *digits <= '9') digits++;
        for (int i = 0; i < ENDS; i++)
            if (!strcmp(digits, ends[i])) return 1;
    }
    for (int i = 0; i < ENDS; i++)
        if (!strcmp(rest, ends[i])) return 1;
    return 0;
}

/* Of a game's logs kept as log-... (it went well), only the newest stays. */
static void keep_newest(const char *logs, const char *profile)
{
    char newest[17] = "", when[17], path[PC5_PATH];
    DIR *dir;
    struct dirent *entry;

    for (int pass = 0; pass < 2; pass++) {
        if (!(dir = opendir(logs))) return;
        while ((entry = readdir(dir))) {
            if (!kept_for(entry->d_name, "log", profile, when)) continue;
            if (!pass) {
                if (strcmp(when, newest) > 0) memcpy(newest, when, sizeof(newest));
            } else if (strcmp(when, newest) < 0 && !pc5_join(path, sizeof(path), logs, entry->d_name)) {
                unlink(path);
            }
        }
        closedir(dir);
    }
}

int pc5_logs_newest(const char *root, const char *profile, char *out, size_t size)
{
    char logs[PC5_PATH], when[17], best[17] = "", name[PC5_PATH] = "";
    DIR *dir;
    struct dirent *entry;

    if (pc5_format(logs, sizeof(logs), "%s/logs", root) || !(dir = opendir(logs))) return -1;
    while ((entry = readdir(dir))) {
        const char *n = entry->d_name;
        if (pc5_ends_with_ci(n, "-earlier.log") || pc5_ends_with_ci(n, "-crash.log") || pc5_ends_with_ci(n, "-start.log"))
            continue;
        if ((kept_for(n, "issue", profile, when) || kept_for(n, "log", profile, when)) &&
            (strcmp(when, best) > 0 || (!strcmp(when, best) && pc5_ends_with_ci(n, ".zip")))) {
            memcpy(best, when, sizeof(best));
            pc5_copy(name, sizeof(name), n);
        }
    }
    closedir(dir);
    return name[0] ? pc5_join(out, size, logs, name) : -1;
}

static Pc5LogsSession session_call;
static void *session_context;

void pc5_logs_on_session(Pc5LogsSession call, void *context)
{
    session_call = call;
    session_context = context;
}

int pc5_logs_current(const char *root, Pc5Buf *text)
{
    char logs[PC5_PATH];
    text->len = 0;
    if (pc5_format(logs, sizeof(logs), "%s/logs", root) || !pc5_is_dir(logs)) return -1;
    int current = current_session(logs);
    if (current < 0 || read_session(logs, current, text) || !text->len) return -1;
    return 0;
}

int pc5_logs_tidy(const char *root, int keep_all, int64_t now, int offset_s, Pc5LogIssue *newest)
{
    char logs[PC5_PATH], path[PC5_PATH], marker[PC5_PATH];
    char played[SESSIONS][PC5_ID];
    int current, issues = 0, games = 0;
    DIR *dir;
    struct dirent *entry;

    if (newest) memset(newest, 0, sizeof(*newest));
    if (pc5_format(logs, sizeof(logs), "%s/logs", root) || !pc5_is_dir(logs)) return 0;
    current = current_session(logs);
    /* The sessions that have ended. */
    for (int session = 0; current >= 0 && session < SESSIONS; session++) {
        Pc5Buf text = { 0 };
        Pc5LogIssue issue;
        if (session == current || pc5_format(path, sizeof(path), "%s/session-%d.log", logs, session) ||
            !pc5_is_file(path) || read_session(logs, session, &text)) {
            pc5_buf_free(&text);
            continue;
        }
        pc5_log_classify((const char *)text.data, text.len, &issue);
        /* The kernel's messages after it ended (the console closed the game, and PC5 with it,
         * then PC5 opened again), and what they add: a direct system call (#1038). */
        kmsg_after_end(logs, session);
        int game = strcmp(issue.profile, "launcher") != 0;
        if (game && issue.problem && !issue.cause) {
            char kernel_path[PC5_PATH];
            Pc5Buf kernel = { 0 };
            if (!kmsg_path(logs, session, "kernel.log", kernel_path, sizeof(kernel_path)) && pc5_is_file(kernel_path) &&
                !pc5_read_file(kernel_path, &kernel, 4u << 20))
                pc5_log_kernel_cause((const char *)text.data, text.len, (const char *)kernel.data, kernel.len, &issue);
            pc5_buf_free(&kernel);
        }
        /* A Godot 4 game's drawing, as this session changes it (#1037): Direct3D 12 from its next
         * start after an OpenGL crash, OpenGL again when that didn't start either. */
        if (game) {
            Pc5GodotDrawing was = pc5_godot_drawing(root, issue.profile), now_drawing = pc5_godot_after(&issue, was);
            if (now_drawing != was) pc5_godot_drawing_set(root, issue.profile, now_drawing);
            if (now_drawing == PC5_GODOT_OPENGL_AGAIN && (was == PC5_GODOT_D3D12 || issue.cause == PC5_CAUSE_GODOT_OPENGL))
                issue.cause = PC5_CAUSE_GODOT_D3D12;
        }
        /* What the log shows, for about.txt: a game's session only, and only one that is kept. */
        Pc5Buf notes = { 0 };
        if (game) pc5_log_notes((const char *)text.data, text.len, &notes);
        /* PC5's own crash (pc5_console.c leaves crash-<session>.txt behind). */
        if (!pc5_format(marker, sizeof(marker), "%s/pc5/crash-%d.txt", root, session) && pc5_exists(marker)) {
            if (!issue.problem) issue.problem = PC5_LOG_CRASHED;
            unlink(marker);
        }
        if (session_call && game) session_call(session_context, (const char *)text.data, text.len, &issue);
        pc5_buf_free(&text);
        if (issue.problem) {
            if (!keep(root, logs, session, "issue", &issue, offset_s, now, &notes)) {
                issues++;
                if (newest && issue.time >= newest->time) *newest = issue;
            }
        } else if (keep_all || game) {
            /* A game's newest session stays even when it went well: a problem without a
             * crash (no sound, a wrong picture) still has its log. */
            if (!keep(root, logs, session, "log", &issue, offset_s, now, &notes) && game && !keep_all && games < SESSIONS)
                pc5_copy(played[games++], PC5_ID, issue.profile);
        } else {
            for (int i = 0; i < PART_COUNT; i++)
                if (!part_path(logs, session, PARTS[i][0], path, sizeof(path))) unlink(path);
            kmsg_remove(logs, session);
        }
        pc5_buf_free(&notes);
    }
    for (int i = 0; i < games; i++) keep_newest(logs, played[i]);
    /* Anything older than a week, but the session running now. */
    if ((dir = opendir(logs))) {
        char now_parts[PART_COUNT][48] = { "" };
        for (int i = 0; current >= 0 && i < PART_COUNT; i++)
            snprintf(now_parts[i], sizeof(now_parts[i]), "session-%d.%slog", current, PARTS[i][0]);
        while ((entry = readdir(dir))) {
            struct stat st;
            int running = 0;
            for (int i = 0; i < PART_COUNT; i++) running |= now_parts[i][0] && !strcmp(entry->d_name, now_parts[i]);
            if ((!pc5_ends_with_ci(entry->d_name, ".log") && !pc5_ends_with_ci(entry->d_name, ".zip")) || running ||
                pc5_join(path, sizeof(path), logs, entry->d_name) || stat(path, &st) || !S_ISREG(st.st_mode))
                continue;
            if ((int64_t)st.st_mtime < now - (int64_t)PC5_LOG_DAYS * 86400) unlink(path);
        }
        closedir(dir);
    }
    return issues;
}

int pc5_firmware_from_kernel(const char *version, char *out, size_t size)
{
    const char *at = version;

    while (at && (at = strstr(at, "releases/"))) {
        const char *p = at += 9;
        int digits = 0, minor = 0, major = 0;
        while (*p >= '0' && *p <= '9' && digits < 3) major = major * 10 + *p++ - '0', digits++;
        if (digits && *p == '.') {
            const char *dot = p++;
            while (*p >= '0' && *p <= '9' && minor < 3) p++, minor++;
            /* "09.60" as libkernel's number reads, 9.60 */
            if (minor && !(*p >= '0' && *p <= '9') && *p != '.')
                return pc5_format(out, size, "%d.%.*s", major, minor, dot + 1);
        }
    }
    return -1;
}
