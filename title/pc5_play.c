/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: how a game's session went, and the report about it (pc5_play.h). */
#include "pc5_play.h"
#include "pc5_identity.h"
#include "pc5_library.h"
#include "pc5_pe.h"
#include "pc5_i18n.h"
#include "pc5_json.h"

#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- reading the log ------------------------------------------------------------------ */

/* Where needle ends in [line, end), or NULL. */
static const char *after(const char *line, const char *end, const char *needle)
{
    size_t n = strlen(needle);
    for (const char *p = line; p + n <= end; p++)
        if (!memcmp(p, needle, n)) return p + n;
    return NULL;
}

/* The word after key (up to a space or the line's end) into out. */
static void word_after(const char *line, const char *end, const char *key, char *out, size_t size)
{
    const char *p = after(line, end, key);
    size_t n = 0;
    if (size) out[0] = 0;
    if (!p || !size) return;
    while (p + n < end && p[n] != ' ' && p[n] != '\r' && p[n] != '\n' && n + 1 < size) n++;
    memcpy(out, p, n);
    out[n] = 0;
}

static uint64_t number_after(const char *line, const char *end, const char *key)
{
    char text[24];
    word_after(line, end, key, text, sizeof(text));
    return text[0] ? strtoull(text, NULL, 10) : 0;
}

int pc5_play_read(const char *text, size_t length, const Pc5LogIssue *issue, Pc5PlayResult *result)
{
    const char *end_of_text = text + length, *line = text;

    memset(result, 0, sizeof(*result));
    if (!issue || !strcmp(issue->profile, "launcher") || !issue->profile[0]) return -1;
    while (line < end_of_text) {
        const char *end = memchr(line, '\n', (size_t)(end_of_text - line)), *found;
        if (!end) end = end_of_text;
        if (after(line, end, "PW_WINE64 play s=")) {
            result->tracked = 1;
            result->seconds = number_after(line, end, " s=");
            result->input_minutes = number_after(line, end, " input_min=");
            result->frame_minutes = number_after(line, end, " frame_min=");
            result->frames = number_after(line, end, " frames=");
            result->pictured = after(line, end, " picture_min=") != NULL;
            result->picture_minutes = number_after(line, end, " picture_min=");
        } else if (after(line, end, "PC5 system ")) {
            word_after(line, end, " firmware=", result->firmware, sizeof(result->firmware));
            word_after(line, end, " version=", result->version, sizeof(result->version));
        } else if ((found = after(line, end, "PC5 game "))) {
            size_t n = (size_t)(end - found);
            while (n && (found[n - 1] == '\r' || found[n - 1] == ' ')) n--;
            if (n >= sizeof(result->settings)) n = sizeof(result->settings) - 1;
            memcpy(result->settings, found, n);
            result->settings[n] = 0;
        } else if (after(line, end, "PW_WINE64 fault signal=")) {
            result->faulted = 1;
        } else if ((found = after(line, end, "wine-ps5: process exit code="))) {
            result->exited = 1;
            result->exit_code = (uint32_t)strtoul(found, NULL, 16);
        } else if (after(line, end, "PW_WINE64 profile ")) {
            word_after(line, end, " mode=", result->mode, sizeof(result->mode));
        } else if (after(line, end, "PC5 detailed log ")) {
            result->detailed = 1;
        }
        line = end + 1;
    }
    if (!result->tracked || !result->frames || !result->frame_minutes) result->level = PC5_PLAY_NONE;
    else if (result->input_minutes >= PC5_PLAY_PLAYABLE_MINUTES &&
             (result->pictured ? result->picture_minutes : result->frame_minutes) >= PC5_PLAY_PLAYABLE_MINUTES)
        result->level = PC5_PLAY_IS_PLAYABLE;
    else if (result->frame_minutes >= PC5_PLAY_MENU_MINUTES) result->level = PC5_PLAY_MENU;
    else result->level = PC5_PLAY_BOOTS;
    /* An end only with its evidence: a session that stopped without its end line and without a
     * crash in its log (the PS button, the console turned off) is not a failure. */
    switch (issue->problem) {
    case PC5_LOG_FINE: result->end = issue->closed ? PC5_PLAY_CLOSED : PC5_PLAY_UNKNOWN; break;
    case PC5_LOG_FORCED: result->end = PC5_PLAY_CLOSED; break;
    case PC5_LOG_CRASHED: result->end = issue->closed ? PC5_PLAY_FAILED : PC5_PLAY_UNKNOWN; break;   /* out of memory */
    case PC5_LOG_GAME_CRASHED: result->end = PC5_PLAY_CRASHED; break;
    case PC5_LOG_NO_PICTURE:
    case PC5_LOG_CLOSED_EARLY: result->end = PC5_PLAY_FAILED; break;
    default: result->end = PC5_PLAY_UNKNOWN; break;
    }
    /* An NTSTATUS error as the program's exit code is a crash with no exception reported (but
     * Ctrl+C's, 0xc000013a, which is a close). */
    if (result->faulted && issue->problem != PC5_LOG_FORCED) result->end = PC5_PLAY_CRASHED;
    if (result->exited && result->exit_code >= 0xc0000000u && result->exit_code != 0xc000013au &&
        (result->end == PC5_PLAY_CLOSED || result->end == PC5_PLAY_UNKNOWN) && issue->problem != PC5_LOG_FORCED)
        result->end = PC5_PLAY_CRASHED;
    return 0;
}

const char *pc5_play_level_key(Pc5PlayLevel level)
{
    switch (level) {
    case PC5_PLAY_BOOTS: return "boots";
    case PC5_PLAY_MENU: return "menu";
    case PC5_PLAY_IS_PLAYABLE: return "playable";
    default: return "none";
    }
}

const char *pc5_play_end_key(Pc5PlayEnd end)
{
    switch (end) {
    case PC5_PLAY_CLOSED: return "closed";
    case PC5_PLAY_CRASHED: return "crashed";
    case PC5_PLAY_FAILED: return "failed";
    default: return "unknown";
    }
}

/* ---- paths out of the log ------------------------------------------------------------- */

static int same_ci(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (pc5_lower((unsigned char)a[i]) != pc5_lower((unsigned char)b[i])) return 0;
    return 1;
}

/* Every pattern (any case) replaced by with, which must not be longer. */
static size_t replace_all(char *text, size_t length, const char *pattern, const char *with)
{
    size_t n = strlen(pattern), w = strlen(with), at = 0;
    if (!n || w > n) return length;
    while (at + n <= length) {
        if (same_ci(text + at, pattern, n)) {
            memcpy(text + at, with, w);
            memmove(text + at + w, text + at + n, length - at - n);
            length -= n - w;
            at += w;
        } else {
            at++;
        }
    }
    return length;
}

/* A prefix ("/mnt/usb", then a digit) and the digit replaced by with. */
static size_t replace_numbered(char *text, size_t length, const char *pattern, const char *with)
{
    size_t n = strlen(pattern), w = strlen(with), at = 0;
    while (at + n < length) {
        if (!memcmp(text + at, pattern, n) && text[at + n] >= '0' && text[at + n] <= '9') {
            memcpy(text + at, with, w);
            memmove(text + at + w, text + at + n + 1, length - at - n - 1);
            length -= n + 1 - w;
            at += w;
        } else {
            at++;
        }
    }
    return length;
}

/* /mnt/sandbox/<title>/app0 as <APP>. */
static size_t replace_app(char *text, size_t length)
{
    static const char sandbox[] = "/mnt/sandbox/", app[] = "/app0";
    size_t at = 0;
    while (at + sizeof(sandbox) - 1 < length) {
        if (!memcmp(text + at, sandbox, sizeof(sandbox) - 1)) {
            size_t from = at + sizeof(sandbox) - 1, to = from;
            while (to + sizeof(app) - 1 <= length && to - from < 48 && text[to] != '/') to++;
            if (to + sizeof(app) - 1 <= length && !memcmp(text + to, app, sizeof(app) - 1)) {
                size_t gone = to + sizeof(app) - 1 - at;
                memcpy(text + at, "<APP>", 5);
                memmove(text + at + 5, text + at + gone, length - at - gone);
                length -= gone - 5;
                at += 5;
                continue;
            }
        }
        at++;
    }
    return length;
}

size_t pc5_play_strip_paths(char *text, size_t length, const char *game_dir, const char *prefix, const char *root)
{
    if (game_dir && strlen(game_dir) > 10) {
        /* As Wine's traces write it too: L"C:\\Games\\..." */
        char doubled[2 * PC5_PATH];
        size_t n = 0;
        for (const char *p = game_dir; *p && n + 2 < sizeof(doubled); p++) {
            doubled[n++] = *p;
            if (*p == '\\') doubled[n++] = '\\';
        }
        doubled[n] = 0;
        length = replace_all(text, length, doubled, "<GAME_DIR>");
        length = replace_all(text, length, game_dir, "<GAME_DIR>");
    }
    if (prefix && strlen(prefix) > 8) length = replace_all(text, length, prefix, "<PREFIX>");
    if (root && strlen(root) > 6) length = replace_all(text, length, root, "<ROOT>");
    length = replace_numbered(text, length, "/mnt/usb", "<USB>");
    length = replace_numbered(text, length, "/mnt/ext", "<EXT>");
    return replace_app(text, length);
}

/* ---- the report ------------------------------------------------------------------------ */

/* Text as a JSON string: escapes, and a byte that isn't UTF-8 as '?'. */
static int json_string(Pc5Buf *out, const char *text, size_t length)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p = (const unsigned char *)text, *end = p + length;
    if (pc5_buf_puts(out, "\"")) return -1;
    while (p < end) {
        unsigned char c = *p;
        size_t n = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
        int ok = n && p + n <= end && !(n > 1 && c < 0xc2 && n == 2);
        for (size_t i = 1; ok && i < n; i++) ok = (p[i] & 0xc0) == 0x80;
        if (!ok) {
            if (pc5_buf_puts(out, "?")) return -1;
            p++;
            continue;
        }
        if (n > 1) {
            if (pc5_buf_put(out, p, n)) return -1;
        } else if (c == '"' || c == '\\') {
            char two[2] = { '\\', (char)c };
            if (pc5_buf_put(out, two, 2)) return -1;
        } else if (c == '\n') {
            if (pc5_buf_puts(out, "\\n")) return -1;
        } else if (c == '\t') {
            if (pc5_buf_puts(out, "\\t")) return -1;
        } else if (c < 0x20 || c == 0x7f) {
            char six[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 15] };
            if (pc5_buf_put(out, six, 6)) return -1;
        } else if (pc5_buf_put(out, p, 1)) {
            return -1;
        }
        p += n;
    }
    return pc5_buf_puts(out, "\"");
}

static int json_text(Pc5Buf *out, const char *text)
{
    return json_string(out, text, strlen(text));
}

/* "key=value key=value" as a JSON object of strings. */
static int json_pairs(Pc5Buf *out, const char *pairs)
{
    int first = 1;
    const char *p = pairs;
    if (pc5_buf_puts(out, "{")) return -1;
    while (*p) {
        const char *start, *equals, *stop;
        while (*p == ' ') p++;
        start = p;
        while (*p && *p != ' ') p++;
        stop = p;
        equals = memchr(start, '=', (size_t)(stop - start));
        if (!equals || equals == start) continue;
        if ((!first && pc5_buf_puts(out, ",")) || json_string(out, start, (size_t)(equals - start)) ||
            pc5_buf_puts(out, ":") || json_string(out, equals + 1, (size_t)(stop - equals - 1)))
            return -1;
        first = 0;
    }
    return pc5_buf_puts(out, "}");
}

/* The program's file name from its Windows path. */
static const char *program_name(const char *exe)
{
    const char *slash = strrchr(exe, '\\');
    return slash ? slash + 1 : exe;
}

int pc5_play_report(Pc5Buf *out, const Pc5PlayResult *result, const Pc5LogIssue *issue, const Pc5PlayGame *game,
                    const char *log, size_t log_length)
{
    char cause[200] = "";
    if (issue->cause) pc5_log_cause_text(issue, cause, sizeof(cause));
    if (pc5_buf_puts(out, "{\"v\":1,\"console\":") || json_text(out, game->console) ||
        pc5_buf_puts(out, ",\"pc5\":") || json_text(out, result->version) ||
        pc5_buf_puts(out, ",\"firmware\":") || json_text(out, result->firmware[0] ? result->firmware : issue->firmware) ||
        pc5_buf_printf(out, ",\"started\":%lld,\"reported\":%s", (long long)issue->time, game->reported ? "true" : "false") ||
        pc5_buf_puts(out, ",\"game\":{\"id\":") || json_text(out, issue->profile) ||
        pc5_buf_puts(out, ",\"title\":") || json_text(out, game->title) ||
        pc5_buf_printf(out, ",\"steam_appid\":%u,\"gog_id\":%llu,\"exe\":", (unsigned)game->steam_appid,
                       (unsigned long long)game->gog_id) ||
        json_text(out, program_name(issue->exe)) || pc5_buf_puts(out, ",\"product\":") || json_text(out, game->product) ||
        pc5_buf_printf(out, "},\"build\":{\"exe_size\":%llu,\"exe_head_sha256\":", (unsigned long long)game->exe_size) ||
        json_text(out, game->exe_head) ||
        pc5_buf_printf(out, ",\"folder_bytes\":%llu,\"folder_files\":%u", (unsigned long long)game->folder_bytes,
                       (unsigned)game->folder_files) ||
        pc5_buf_puts(out, "},\"result\":{\"level\":") || json_text(out, pc5_play_level_key(result->level)) ||
        pc5_buf_puts(out, ",\"end\":") || json_text(out, pc5_play_end_key(result->end)) ||
        pc5_buf_printf(out, ",\"seconds\":%llu,\"input_minutes\":%llu,\"frame_minutes\":%llu,\"frames\":%llu,"
                       "\"picture_minutes\":%llu,\"problem\":",
                       (unsigned long long)result->seconds, (unsigned long long)result->input_minutes,
                       (unsigned long long)result->frame_minutes, (unsigned long long)result->frames,
                       (unsigned long long)result->picture_minutes) ||
        json_text(out, issue->problem ? pc5_log_problem_text(issue->problem) : "") ||
        pc5_buf_puts(out, ",\"cause\":") || json_text(out, cause) ||
        (result->exited ? pc5_buf_printf(out, ",\"exit_code\":\"0x%08x\"", (unsigned)result->exit_code) : 0) ||
        pc5_buf_puts(out, ",\"detail\":") || json_text(out, issue->detail) ||
        pc5_buf_puts(out, "},\"mode\":") || json_text(out, result->mode) ||
        pc5_buf_puts(out, ",\"settings\":") || json_pairs(out, result->settings) ||
        (result->detailed ? pc5_buf_puts(out, ",\"detailed\":true") : 0) ||
        (game->linked ? pc5_buf_puts(out, ",\"linked\":true") : 0) ||
        pc5_buf_puts(out, ",\"log\":") || json_string(out, log ? log : "", log ? log_length : 0) ||
        pc5_buf_puts(out, "}"))
        return -1;
    return 0;
}

/* ---- the console's id and the program's build ------------------------------------------- */

static int is_id(const char *text)
{
    size_t n = 0;
    for (; text[n]; n++)
        if (!((text[n] >= '0' && text[n] <= '9') || (text[n] >= 'a' && text[n] <= 'f'))) return 0;
    return n == 32;
}

int pc5_play_console_id(const char *root, int (*random)(void *data, size_t size), char out[33])
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    uint8_t bytes[16];

    out[0] = 0;
    if (pc5_format(path, sizeof(path), "%s/pc5/console-id.txt", root)) return -1;
    if (!pc5_read_file(path, &text, 256) && text.data) {
        size_t n = text.len;
        while (n && (text.data[n - 1] == '\n' || text.data[n - 1] == '\r' || text.data[n - 1] == ' ')) n--;
        if (n == 32) {
            memcpy(out, text.data, 32);
            out[32] = 0;
        }
    }
    pc5_buf_free(&text);
    if (is_id(out)) return 0;
    if (!random || random(bytes, sizeof(bytes))) return -1;
    for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", bytes[i]);
    if (pc5_format(path, sizeof(path), "%s/pc5", root) || pc5_mkdirs(path) ||
        pc5_format(path, sizeof(path), "%s/pc5/console-id.txt", root) || pc5_write_file(path, out, 32))
        return -1;
    return 0;
}

int pc5_play_exe_path(const char *prefix, const char *exe, char *out, size_t size)
{
    char rest[PC5_PATH];
    size_t n = 0;
    if (!prefix || !prefix[0] || !exe || !((exe[0] | 32) >= 'a' && (exe[0] | 32) <= 'z') || exe[1] != ':' ||
        (exe[2] != '\\' && exe[2] != '/'))
        return -1;
    for (const char *p = exe + 3; *p && n + 1 < sizeof(rest); p++) rest[n++] = *p == '\\' ? '/' : *p;
    rest[n] = 0;
    return pc5_format(out, size, "%s/dosdevices/%c:/%s", prefix, pc5_lower((unsigned char)exe[0]), rest);
}

int pc5_play_exe_build(const char *path, uint64_t *size, char hex[65])
{
    enum { HEAD = 4 << 20, CHUNK = 256 << 10 };
    struct stat st;
    Pc5Sha256 sha;
    uint8_t digest[32];
    uint8_t *chunk;
    size_t done = 0;
    int fd = open(path, O_RDONLY);

    *size = 0;
    hex[0] = 0;
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !(chunk = malloc(CHUNK))) {
        close(fd);
        return -1;
    }
    pc5_sha256_init(&sha);
    while (done < HEAD) {
        ssize_t got = read(fd, chunk, CHUNK);
        if (got < 0) {
            free(chunk);
            close(fd);
            return -1;
        }
        if (!got) break;
        if (done + (size_t)got > HEAD) got = (ssize_t)(HEAD - done);
        pc5_sha256_update(&sha, chunk, (size_t)got);
        done += (size_t)got;
    }
    free(chunk);
    close(fd);
    pc5_sha256_final(&sha, digest);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    *size = (uint64_t)st.st_size;
    return 0;
}

/* ---- the queue ------------------------------------------------------------------------- */

static int results_dir(const char *root, char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/results", root);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The reports waiting, oldest first (their names start with the session's time). */
static int waiting(const char *root, char ***names)
{
    char dir_path[PC5_PATH];
    DIR *dir;
    struct dirent *entry;
    int count = 0, room = 0;

    *names = NULL;
    if (results_dir(root, dir_path, sizeof(dir_path)) || !(dir = opendir(dir_path))) return 0;
    while ((entry = readdir(dir))) {
        if (!pc5_ends_with_ci(entry->d_name, ".json") || entry->d_name[0] == '.') continue;
        if (count == room) {
            char **more = realloc(*names, (size_t)(room = room ? room * 2 : 16) * sizeof(char *));
            if (!more) break;
            *names = more;
        }
        if (!((*names)[count] = strdup(entry->d_name))) break;
        count++;
    }
    closedir(dir);
    if (count) qsort(*names, (size_t)count, sizeof(char *), by_name);
    return count;
}

static void free_names(char **names, int count)
{
    for (int i = 0; i < count; i++) free(names[i]);
    free(names);
}

int pc5_play_waiting(const char *root)
{
    char **names;
    int count = waiting(root, &names);
    free_names(names, count);
    return count;
}

void pc5_play_forget(const char *root)
{
    char **names, dir[PC5_PATH], path[PC5_PATH];
    int count = waiting(root, &names);
    for (int i = 0; i < count; i++)
        if (!results_dir(root, dir, sizeof(dir)) && !pc5_join(path, sizeof(path), dir, names[i])) unlink(path);
    free_names(names, count);
}

/* The Windows folder the game is in: C:\Games\<name> from its program's path, else the
 * program's own folder. */
static void game_folder(const char *exe, char *out, size_t size)
{
    const char *games = NULL, *end;
    out[0] = 0;
    for (const char *p = exe; *p; p++)
        if (*p == '\\' && same_ci(p, "\\Games\\", 7)) {
            games = p + 7;
            break;
        }
    if (games && (end = strchr(games, '\\'))) {
        size_t n = (size_t)(end - exe);
        if (n < size) {
            memcpy(out, exe, n);
            out[n] = 0;
        }
        return;
    }
    if ((end = strrchr(exe, '\\')) && (size_t)(end - exe) < size) {
        memcpy(out, exe, (size_t)(end - exe));
        out[end - exe] = 0;
    }
}

static int full_log_note(const char *root, const char *text, size_t length, const Pc5LogIssue *issue,
                         const Pc5PlayGame *game, const Pc5PlayResult *result, const char *folder);

int pc5_play_game_info(const char *root, const Pc5LogIssue *issue, int (*random)(void *data, size_t size), Pc5PlayGame *game)
{
    Pc5Info info;
    Pc5Identity identity;
    char exe[PC5_PATH];
    const char *prefix_name;
    int rc = 0;
    memset(game, 0, sizeof(*game));
    if (pc5_play_console_id(root, random, game->console)) game->console[0] = 0, rc = -1;
    if (!pc5_info_read(root, issue->profile, &info)) {
        pc5_copy(game->title, sizeof(game->title), info.title);
        game->folder_bytes = info.bytes;
        game->folder_files = info.files;
    }
    prefix_name = strrchr(issue->prefix, '/');
    if (prefix_name && !pc5_identity_read(root, prefix_name + 1, &identity)) {
        game->steam_appid = identity.steam_appid;
        game->gog_id = identity.gog_id;
    }
    if (!pc5_play_exe_path(issue->prefix, issue->exe, exe, sizeof(exe))) {
        Pc5PeInfo pe;
        (void)pc5_play_exe_build(exe, &game->exe_size, game->exe_head);
        if (!pc5_pe_read(exe, &pe)) pc5_copy(game->product, sizeof(game->product), pe.product);
    }
    return rc;
}

const char *pc5_play_program_name(const char *exe)
{
    return program_name(exe ? exe : "");
}


/* needle in the n bytes at hay, or NULL. */
static const char *pc5_memmem(const char *hay, size_t n, const char *needle, size_t k)
{
    if (!k || k > n) return NULL;
    for (const char *p = hay, *last = hay + n - k; p <= last; p++)
        if (*p == *needle && !memcmp(p, needle, k)) return p;
    return NULL;
}

/* Lines every session has, which say nothing about why a game stopped. */
static int everyday_error(const char *line, size_t n)
{
    static const char *const words[] = { "run_wineboot failed to start wineboot", "No libresolv support",
                                         "internal_context_create", "Using the Vulkan renderer", "ps5audio:mixer_loop",
                                         "device_notify_proc failed to open RPC handle" };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        if (pc5_memmem(line, n, words[i], strlen(words[i]))) return 1;
    return 0;
}

/* A line that says something went wrong: Wine's err: lines, an exception, a fault or a crash,
 * a first-chance access violation (Wine's "wine: first-chance access violation"), or the console
 * running out of memory ("Internal Memory is running out"). */
static int error_line(const char *line, size_t n)
{
    static const char *const words[] = { ":err:", "Unhandled", "exception", "crash", "exit code", "first-chance access violation",
                                         "Internal Memory is running out" };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        if (pc5_memmem(line, n, words[i], strlen(words[i]))) return !everyday_error(line, n);
    return 0;
}

/* A first-chance access violation: a game that handles its own (Java, .NET, anti-cheat) has
 * thousands, so only the last few go in (FIRST_FAULTS), the ones nearest a crash. */
enum { FIRST_FAULTS = 5, CRASH_BEFORE = 6, CRASH_LINE_MAX = 400 };
/* Of PC5_FIRST_ERRORS, the lines left for what comes late in a session and says it ended: those
 * faults, the console's memory running out, the crash reporter and the lines before it (and a
 * third of the room). */
enum { FIRST_LATE = 12 };
static int fault_line(const char *line, size_t n)
{
    static const char fault[] = "first-chance access violation";
    return pc5_memmem(line, n, fault, sizeof(fault) - 1) != NULL;
}

/* A line saying the game started its own crash reporter (Wine's CreateProcess lines, or PC5's
 * "... is a helper: not handed off"). */
static int crash_reporter_line(const char *line, size_t n)
{
    static const char *const names[] = { "crash_reporter.exe", "UnityCrashHandler", "CrashReportClient.exe" };
    if (!pc5_memmem(line, n, "CreateProcess", 13) && !pc5_memmem(line, n, "handed off", 10)) return 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        for (size_t k = strlen(names[i]), at = 0; at + k <= n; at++)
            if (same_ci(line + at, names[i], k)) return 1;
    return 0;
}

/* The message of a log line: after its "REC seq=... t=... " (the same message again differs
 * only there). */
static const char *line_body(const char *p, size_t n, size_t *body_n)
{
    const char *message = pc5_memmem(p, n, " t=", 3), *space = message ? memchr(message + 3, ' ', n - (size_t)(message + 3 - p)) : NULL;
    const char *body = space ? space + 1 : p;
    *body_n = n - (size_t)(body - p);
    return body;
}

/* The line p (n bytes, at most max of it) put into out after used, when its message isn't there
 * yet and there is room before the end's line (tail bytes): 1 when it was. */
static int first_put(char *out, size_t size, size_t *used, size_t tail, const char *p, size_t n, size_t max)
{
    size_t body_n;
    const char *body = line_body(p, n, &body_n);
    if (n > max) n = max;
    if (body_n > n - (size_t)(body - p)) body_n = n - (size_t)(body - p);
    if (!body_n || pc5_memmem(out, *used, body, body_n) || *used + n + 1 + tail >= size) return 0;
    memcpy(out + *used, p, n);
    *used += n;
    out[(*used)++] = '\n';
    return 1;
}

size_t pc5_play_first_errors(const char *text, size_t length, char *out, size_t size)
{
    static const char head[] = "# PC5: the first errors, from the part of the log that isn't below\n";
    static const char tail[] = "# PC5: the end of the log\n";
    const char *before[CRASH_BEFORE];   /* the lines just before this one, oldest first */
    size_t before_n[CRASH_BEFORE], kept = 0, used = 0, lines = 0, ordinary = 0, faults = 0, fault = 0;
    int crash_seen = 0;
    if (!size) return 0;
    out[0] = 0;
    if (sizeof(head) + sizeof(tail) > size) return 0;
    memcpy(out, head, sizeof(head) - 1);
    used = sizeof(head) - 1;
    for (const char *p = text, *end = text + length; p < end;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = nl ? (size_t)(nl - p) : (size_t)(end - p);
        faults += fault_line(p, n) && error_line(p, n);
        p += n + 1;
    }
    for (const char *p = text, *end = text + length; p < end && lines < PC5_FIRST_ERRORS;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = nl ? (size_t)(nl - p) : (size_t)(end - p);
        int late = fault_line(p, n) || pc5_memmem(p, n, "Internal Memory is running out", 30);
        if (!crash_seen && crash_reporter_line(p, n)) {
            /* The game's crash reporter: the lines before it say what it reports, then it. */
            crash_seen = 1;
            for (size_t i = 0; i < kept && lines < PC5_FIRST_ERRORS; i++)
                if (!everyday_error(before[i], before_n[i]))
                    lines += (size_t)first_put(out, size, &used, sizeof(tail), before[i], before_n[i], CRASH_LINE_MAX);
            if (lines < PC5_FIRST_ERRORS) lines += (size_t)first_put(out, size, &used, sizeof(tail), p, n, CRASH_LINE_MAX);
        } else if (error_line(p, n)) {
            /* The same message again (its REC seq= and time differ) is shown once; of the faults,
             * the last FIRST_FAULTS; room kept for what comes late (FIRST_LATE). */
            if (!late && ordinary < PC5_FIRST_ERRORS - FIRST_LATE) {
                size_t put = (size_t)first_put(out, size, &used, sizeof(tail) + size / 3, p, n, (size_t)-1);
                lines += put;
                ordinary += put;
            } else if (late && (!fault_line(p, n) || fault++ + FIRST_FAULTS >= faults)) {
                lines += (size_t)first_put(out, size, &used, sizeof(tail), p, n, (size_t)-1);
            }
        }
        if (kept == CRASH_BEFORE) {
            memmove(before, before + 1, sizeof(before[0]) * (CRASH_BEFORE - 1));
            memmove(before_n, before_n + 1, sizeof(before_n[0]) * (CRASH_BEFORE - 1));
            kept--;
        }
        before[kept] = p;
        before_n[kept++] = n;
        p += n + 1;
    }
    if (!lines) {
        out[0] = 0;
        return 0;
    }
    memcpy(out + used, tail, sizeof(tail) - 1);
    used += sizeof(tail) - 1;
    out[used] = 0;
    return used;
}

int pc5_play_public_log(const char *root, const char *text, size_t length, const Pc5LogIssue *issue, const char *console,
                        size_t keep, Pc5Buf *out)
{
    size_t take = length > keep ? keep : length, first = 0;
    char *log, folder[PC5_PATH];
    int rc;
    memset(out, 0, sizeof(*out));
    if (!(log = malloc(keep + 1))) return -1;
    /* A long log loses its start, where a game that stops at once says why (#1142, #1139...): its
     * first errors go before its end, in the same room. */
    if (length > take && keep > 4 * PC5_FIRST_ERRORS_BYTES) {
        first = pc5_play_first_errors(text, length - take, log, PC5_FIRST_ERRORS_BYTES);
        take = keep - first < take ? keep - first : take;
    }
    memcpy(log + first, text + (length - take), take);
    take += first;
    log[take] = 0;
    pc5_logs_scrub_ids((unsigned char *)log, take);
    game_folder(issue->exe, folder, sizeof(folder));
    take = pc5_play_strip_paths(log, take, folder, issue->prefix, root);
    rc = pc5_scrub_public(log, take, console, out);
    free(log);
    return rc;
}

int pc5_play_note(const char *root, const char *text, size_t length, const Pc5LogIssue *issue,
                  int (*random)(void *data, size_t size))
{
    Pc5PlayResult result;
    Pc5PlayGame game;
    Pc5Buf report = { 0 };
    char dir[PC5_PATH], path[PC5_PATH], folder[PC5_PATH], **names;
    size_t log_length = length > PC5_PLAY_LOG_BYTES ? PC5_PLAY_LOG_BYTES : length;
    char *log;
    int count, rc;

    if (pc5_play_read(text, length, issue, &result) || !result.tracked) return 1;
    if (pc5_play_game_info(root, issue, random, &game)) return -1;
    game.linked = pc5_github_linked(root);
    if (!(log = malloc(log_length + 1))) return -1;
    memcpy(log, text + (length - log_length), log_length);
    pc5_logs_scrub_ids((unsigned char *)log, log_length);
    game_folder(issue->exe, folder, sizeof(folder));
    log_length = pc5_play_strip_paths(log, log_length, folder, issue->prefix, root);
    rc = pc5_play_report(&report, &result, issue, &game, log, log_length);
    free(log);
    if (rc || results_dir(root, dir, sizeof(dir)) || pc5_mkdirs(dir) ||
        pc5_format(path, sizeof(path), "%s/%012lld-%s.json", dir, (long long)issue->time, issue->profile) ||
        pc5_write_file(path, report.data, report.len)) {
        pc5_buf_free(&report);
        return -1;
    }
    pc5_buf_free(&report);
    /* A session run once more for its issue's full log: the log whole, to /v1/full-log. */
    if (result.detailed) (void)full_log_note(root, text, length, issue, &game, &result, folder);
    /* At most PC5_PLAY_QUEUE wait: the oldest go. */
    count = waiting(root, &names);
    for (int i = 0; i + PC5_PLAY_QUEUE < count; i++)
        if (!pc5_join(path, sizeof(path), dir, names[i])) unlink(path);
    free_names(names, count);
    return 0;
}

int pc5_play_flag(const char *root, const char *profile)
{
    char **names, dir[PC5_PATH], path[PC5_PATH], suffix[PC5_ID + 8];
    int count = waiting(root, &names), rc = 1;

    if (results_dir(root, dir, sizeof(dir)) || pc5_format(suffix, sizeof(suffix), "-%s.json", profile)) {
        free_names(names, count);
        return -1;
    }
    for (int i = count - 1; i >= 0 && rc == 1; i--) {
        Pc5Buf body = { 0 };
        char *at;
        size_t n = strlen(names[i]), s = strlen(suffix);
        if (n <= s || strcmp(names[i] + n - s, suffix) || pc5_join(path, sizeof(path), dir, names[i]) ||
            pc5_read_file(path, &body, 4u << 20) || !body.data) {
            pc5_buf_free(&body);
            continue;
        }
        /* "reported":false is in the report's head, before anything a game wrote. */
        at = strstr((char *)body.data, "\"reported\":false");
        if (at) {
            memcpy(at + 11, "true ", 5);   /* the same length: a space before the comma is still JSON */
            rc = pc5_write_file(path, body.data, body.len) ? -1 : 0;
        } else {
            rc = 0;   /* marked already */
        }
        pc5_buf_free(&body);
    }
    free_names(names, count);
    return rc;
}

void pc5_play_account(const char *root, char *out, size_t size)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    size_t n = 0;

    if (size) out[0] = 0;
    if (!size || pc5_format(path, sizeof(path), "%s/pc5/github-account.txt", root) || pc5_read_file(path, &text, 256) ||
        !text.data) {
        pc5_buf_free(&text);
        return;
    }
    while (n < text.len && n + 1 < size) {
        char c = (char)text.data[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) break;
        out[n++] = c;
    }
    out[n] = 0;
    pc5_buf_free(&text);
}

int pc5_play_account_set(const char *root, const char *login)
{
    char path[PC5_PATH];
    if (pc5_format(path, sizeof(path), "%s/pc5/github-account.txt", root)) return -1;
    if (!login || !login[0]) return unlink(path) && pc5_exists(path) ? -1 : 0;
    if (pc5_format(path, sizeof(path), "%s/pc5", root) || pc5_mkdirs(path) ||
        pc5_format(path, sizeof(path), "%s/pc5/github-account.txt", root))
        return -1;
    return pc5_write_file(path, login, strlen(login));
}

int pc5_play_send(const char *root, const char *url, Pc5PlayPost post, void *context)
{
    char **names, dir[PC5_PATH], path[PC5_PATH];
    int count = waiting(root, &names), sent = 0;

    if (results_dir(root, dir, sizeof(dir))) {
        free_names(names, count);
        return 0;
    }
    for (int i = 0; i < count; i++) {
        Pc5Buf body = { 0 };
        int status = 0;
        if (pc5_join(path, sizeof(path), dir, names[i]) || pc5_read_file(path, &body, 4u << 20)) {
            pc5_buf_free(&body);
            unlink(path);   /* unreadable or too big: it would never go */
            continue;
        }
        if (post(context, url, body.data, body.len, &status)) status = 0;
        pc5_buf_free(&body);
        if (status >= 200 && status < 300) {
            unlink(path);
            sent++;
        } else if (status >= 400 && status < 500 && status != 429) {
            unlink(path);
        } else {
            break;
        }
    }
    free_names(names, count);
    return sent;
}

/* ---- reporting on GitHub as the player ---------------------------------------------------- */

int pc5_play_json_string(Pc5Buf *out, const char *text, size_t length)
{
    return json_string(out, text ? text : "", text ? length : 0);
}

static int pc5_file(const char *root, const char *name, char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/%s", root, name);
}

static int write_pc5_file(const char *root, const char *name, const void *data, size_t size)
{
    char path[PC5_PATH];
    if (pc5_format(path, sizeof(path), "%s/pc5", root) || pc5_mkdirs(path) || pc5_file(root, name, path, sizeof(path)))
        return -1;
    return pc5_write_file(path, data, size);
}

/* The file's text, terminated: 0, or -1 when there is none. */
static int read_pc5_file(const char *root, const char *name, Pc5Buf *text, size_t max)
{
    char path[PC5_PATH];
    memset(text, 0, sizeof(*text));
    if (pc5_file(root, name, path, sizeof(path)) || pc5_read_file(path, text, max) || pc5_buf_terminate(text)) {
        pc5_buf_free(text);
        return -1;
    }
    return 0;
}

int pc5_github_token_load(const char *root, Pc5GithubToken *token)
{
    Pc5Buf text;
    char *line, *save = NULL;
    int n = 0;
    memset(token, 0, sizeof(*token));
    if (read_pc5_file(root, "github-token.txt", &text, 4096)) return -1;
    for (line = strtok_r((char *)text.data, "\n", &save); line; line = strtok_r(NULL, "\n", &save), n++) {
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[--len] = 0;
        if (!strcmp(line, "-")) line[0] = 0;
        if (n == 0) pc5_copy(token->access, sizeof(token->access), line);
        else if (n == 1) pc5_copy(token->refresh, sizeof(token->refresh), line);
        else if (n == 2) token->expires = strtoll(line, NULL, 10);
        else if (n == 3) token->refresh_expires = strtoll(line, NULL, 10);
    }
    pc5_buf_free(&text);
    for (const char *p = token->access; *p; p++)
        if (*p <= ' ' || *p > '~') {   /* it goes in a header: printable only */
            token->access[0] = 0;
            break;
        }
    for (const char *p = token->refresh; *p; p++)
        if (*p <= ' ' || *p > '~') {
            token->refresh[0] = 0;
            break;
        }
    return token->access[0] ? 0 : -1;
}

int pc5_github_token_save(const char *root, const Pc5GithubToken *token)
{
    char text[700], path[PC5_PATH];
    int rc;
    if (pc5_format(text, sizeof(text), "%s\n%s\n%lld\n%lld\n", token->access[0] ? token->access : "-",
                   token->refresh[0] ? token->refresh : "-", (long long)token->expires, (long long)token->refresh_expires))
        return -1;
    rc = write_pc5_file(root, "github-token.txt", text, strlen(text));
    if (!rc && !pc5_file(root, "github-token.txt", path, sizeof(path))) (void)chmod(path, 0600);
    return rc;
}

void pc5_github_forget(const char *root)
{
    char path[PC5_PATH];
    if (!pc5_file(root, "github-token.txt", path, sizeof(path))) unlink(path);
    (void)pc5_play_account_set(root, "");
}

int pc5_github_linked(const char *root)
{
    char login[64];
    Pc5GithubToken token;
    pc5_play_account(root, login, sizeof(login));
    return login[0] && !pc5_github_token_load(root, &token);
}

int pc5_github_login_hash(const char *login, char out[65])
{
    Pc5Sha256 sha;
    uint8_t digest[32];
    out[0] = 0;
    if (!login || !login[0]) return -1;
    pc5_sha256_init(&sha);
    for (const char *p = login; *p; p++) {
        char c = *p >= 'A' && *p <= 'Z' ? (char)(*p - 'A' + 'a') : *p;
        pc5_sha256_update(&sha, &c, 1);
    }
    pc5_sha256_final(&sha, digest);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", digest[i]);
    return 0;
}

int pc5_github_linked_body(const char *root, int (*random)(void *data, size_t size), const char *token, char *out,
                           size_t size)
{
    static const char allowed[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
    char id[33];
    size_t n = token ? strlen(token) : 0;
    if (n < 20 || n > 255 || strspn(token, allowed) != n || pc5_play_console_id(root, random, id)) return -1;
    return pc5_format(out, size, "{\"console\":\"%s\",\"token\":\"%s\"}", id, token);
}

/* github-linked.txt's time and hash: 0, or -1 when nothing was sent. */
static int linked_sent(const char *root, int64_t *at, char hash[65])
{
    Pc5Buf text;
    long long when = 0;
    int rc;
    *at = 0;
    hash[0] = 0;
    if (read_pc5_file(root, "github-linked.txt", &text, 256)) return -1;
    rc = sscanf((const char *)text.data, "%lld %64[0-9a-f]", &when, hash) == 2 && strlen(hash) == 64 ? 0 : -1;
    pc5_buf_free(&text);
    *at = (int64_t)when;
    return rc;
}

int pc5_github_linked_due(const char *root, int64_t now, const char *hash)
{
    int64_t at;
    char sent[65];
    if (linked_sent(root, &at, sent)) return 1;
    return strcmp(sent, hash) || now < at || now - at >= 86400;
}

int pc5_github_linked_mark(const char *root, int64_t now, const char *hash)
{
    char text[96];
    if (pc5_format(text, sizeof(text), "%lld\n%s\n", (long long)now, hash)) return -1;
    return write_pc5_file(root, "github-linked.txt", text, strlen(text));
}

int pc5_github_linked_told(const char *root)
{
    int64_t at;
    char sent[65];
    return !linked_sent(root, &at, sent);
}

void pc5_github_linked_clear(const char *root)
{
    char path[PC5_PATH];
    if (!pc5_file(root, "github-linked.txt", path, sizeof(path))) unlink(path);
}

static int hex_digit(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int pc5_form_value(const char *form, size_t length, const char *key, char *out, size_t size)
{
    size_t k = strlen(key), at = 0;
    if (size) out[0] = 0;
    while (at < length) {
        size_t end = at;
        while (end < length && form[end] != '&') end++;
        if (end - at > k && !memcmp(form + at, key, k) && form[at + k] == '=') {
            size_t n = 0;
            for (size_t i = at + k + 1; i < end && n + 1 < size; i++) {
                int c = (unsigned char)form[i];
                if (c == '+') {
                    c = ' ';
                } else if (c == '%' && i + 2 < end && hex_digit(form[i + 1]) >= 0 && hex_digit(form[i + 2]) >= 0) {
                    c = hex_digit(form[i + 1]) * 16 + hex_digit(form[i + 2]);
                    i += 2;
                }
                out[n++] = (char)c;
            }
            if (size) out[n] = 0;
            return 0;
        }
        at = end + 1;
    }
    return -1;
}

/* ---- a log made public (the Action's scrub()) ---- */

static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_hex(int c) { return hex_digit(c) >= 0; }
static int is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

/* An IPv4 address Python's ipaddress calls private, loopback, unspecified or link-local: kept. */
static int ipv4_local(const unsigned o[4])
{
    static const struct { uint32_t net; int bits; } local[] = {
        { 0x00000000u, 8 }, { 0x0a000000u, 8 }, { 0x7f000000u, 8 }, { 0xa9fe0000u, 16 }, { 0xac100000u, 12 },
        { 0xc0000000u, 29 }, { 0xc00000aau, 31 }, { 0xc0000200u, 24 }, { 0xc0a80000u, 16 }, { 0xc6120000u, 15 },
        { 0xc6336400u, 24 }, { 0xcb007100u, 24 }, { 0xf0000000u, 4 }, { 0xffffffffu, 32 },
    };
    uint32_t a = (uint32_t)o[0] << 24 | (uint32_t)o[1] << 16 | (uint32_t)o[2] << 8 | (uint32_t)o[3];
    for (size_t i = 0; i < sizeof(local) / sizeof(local[0]); i++) {
        uint32_t mask = 0xffffffffu << (32 - local[i].bits);
        if ((a & mask) == local[i].net) return 1;
    }
    return 0;
}

/* Each rule: what it takes at at (its length, its replacement written into out), or 0. */
static size_t scrub_ipv4(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    unsigned o[4];
    size_t i = at;
    if (at && (is_digit(t[at - 1]) || t[at - 1] == '.')) return 0;
    for (int k = 0; k < 4; k++) {
        size_t d = 0;
        o[k] = 0;
        while (i < n && is_digit(t[i]) && d < 3) o[k] = o[k] * 10 + (unsigned)(t[i++] - '0'), d++;
        if (!d) return 0;
        if (k < 3) {
            if (i >= n || t[i] != '.') return 0;
            i++;
        }
    }
    if (i < n && (is_digit(t[i]) || t[i] == '.')) return 0;
    for (int k = 0; k < 4; k++)
        if (o[k] > 255) return 0;   /* not an address: as it is */
    if (ipv4_local(o) || pc5_buf_puts(out, "<address>")) return 0;
    return i - at;
}

static size_t scrub_mac(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    size_t i = at;
    if (at && (is_hex(t[at - 1]) || t[at - 1] == ':' || t[at - 1] == '-')) return 0;
    for (int k = 0; k < 6; k++) {
        if (i + 2 > n || !is_hex(t[i]) || !is_hex(t[i + 1])) return 0;
        i += 2;
        if (k < 5) {
            if (i >= n || (t[i] != ':' && t[i] != '-')) return 0;
            i++;
        }
    }
    if (i < n && (is_hex(t[i]) || t[i] == ':' || t[i] == '-')) return 0;
    if (pc5_buf_puts(out, "<mac>")) return 0;
    return i - at;
}

/* The 16 bytes of an IPv6 address in text (inet_pton's rules): 0, or -1. */
static int ipv6_parse(const char *text, uint8_t a[16])
{
    int groups[8], count = 0, gap = -1;
    const char *p = text;
    if (p[0] == ':' && p[1] != ':') return -1;
    while (*p) {
        if (p[0] == ':' && p[1] == ':') {
            if (gap >= 0) return -1;
            gap = count;
            p += 2;
            continue;
        }
        if (*p == ':') {
            p++;
            if (!*p) return -1;
            continue;
        }
        int v = 0, d = 0;
        while (is_hex(*p) && d < 5) v = v * 16 + hex_digit(*p++), d++;
        if (!d || d > 4 || count == 8) return -1;
        groups[count++] = v;
        if (*p && *p != ':') return -1;
    }
    if ((gap < 0 && count != 8) || (gap >= 0 && count > 7)) return -1;
    memset(a, 0, 16);
    for (int g = 0; g < count; g++) {
        int slot = gap >= 0 && g >= gap ? 8 - (count - g) : g;
        a[2 * slot] = (uint8_t)(groups[g] >> 8);
        a[2 * slot + 1] = (uint8_t)groups[g];
    }
    return 0;
}

static size_t scrub_ipv6(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    static const uint8_t zero[16];
    size_t i = at, colons = 0, len;
    char text[64];
    uint8_t a[16];
    if (at && (is_hex(t[at - 1]) || t[at - 1] == ':' || t[at - 1] == '.')) return 0;
    while (i < n && (is_hex(t[i]) || t[i] == ':') && i - at < 45) colons += t[i++] == ':';
    if (colons < 2 || colons > 7) return 0;
    len = i - at;
    if (i < n && t[i] == '%') {   /* a zone: %eth0 */
        i++;
        while (i < n && (is_alpha(t[i]) || is_digit(t[i]) || t[i] == '_')) i++;
    }
    if (i < n && (is_hex(t[i]) || t[i] == ':')) return 0;
    memcpy(text, t + at, len);
    text[len] = 0;
    if (ipv6_parse(text, a)) return 0;
    {
        int all_zero = !memcmp(a, zero, 16), loop = !memcmp(a, zero, 15) && a[15] == 1;
        int link = a[0] == 0xfe && (a[1] & 0xc0) == 0x80;
        int ula = (a[0] & 0xfe) == 0xfc;
        int mapped = !memcmp(a, zero, 10) && a[10] == 0xff && a[11] == 0xff;
        int doc = a[0] == 0x20 && a[1] == 0x01 && a[2] == 0x0d && a[3] == 0xb8;
        int ietf = a[0] == 0x20 && a[1] == 0x01 && a[2] < 0x02;   /* 2001::/23 */
        int discard = a[0] == 0x01 && !memcmp(a + 1, zero, 7);    /* 100::/64 */
        if (all_zero || loop || link || ula || mapped || doc || ietf || discard) return 0;
    }
    if (pc5_buf_puts(out, "<address>")) return 0;
    return i - at;
}

static size_t scrub_steam_id(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    if (at + 17 > n || memcmp(t + at, "7656119", 7)) return 0;
    for (size_t i = at + 7; i < at + 17; i++)
        if (!is_digit(t[i])) return 0;
    return pc5_buf_puts(out, "<steam id>") ? 0 : 17;
}

static int mail_local(int c) { return is_alpha(c) || is_digit(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-'; }
static int mail_domain(int c) { return is_alpha(c) || is_digit(c) || c == '.' || c == '-'; }

/* An e-mail address whose local part starts at at. */
static size_t scrub_email(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    size_t i = at, d, end = 0;
    if (at && mail_local(t[at - 1])) return 0;
    while (i < n && mail_local(t[i])) i++;
    if (i == at || i >= n || t[i] != '@') return 0;
    d = ++i;
    while (i < n && mail_domain(t[i])) i++;
    /* the domain's last dot with 2 letters or more after it, and something before it */
    for (size_t dot = i; dot-- > d + 1;) {
        size_t e = dot + 1;
        if (t[dot] != '.') continue;
        while (e < i && is_alpha(t[e])) e++;
        if (e - dot - 1 >= 2) {
            end = e;
            break;
        }
    }
    if (!end || pc5_buf_puts(out, "<e-mail>")) return 0;
    return end - at;
}

/* AccountName=, "PersonaName": ... and the like: the name after it. */
static size_t scrub_account(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    static const char *const keys[][2] = { { "account", "name" }, { "persona", "name" }, { "user", "name" },
                                           { "nick", "name" }, { "steam", "user" }, { "login", "name" } };
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
        size_t a = strlen(keys[k][0]), b = strlen(keys[k][1]), i = at, v;
        if (i + a > n || !same_ci(t + i, keys[k][0], a)) continue;
        i += a;
        if (i < n && t[i] == '_') i++;
        if (i + b > n || !same_ci(t + i, keys[k][1], b)) continue;
        i += b;
        if (i < n && t[i] == '"') i++;
        while (i < n && is_space(t[i])) i++;
        if (i >= n || (t[i] != '=' && t[i] != ':')) continue;
        i++;
        while (i < n && is_space(t[i])) i++;
        if (i < n && t[i] == '"') i++;
        v = i;
        while (i < n && t[i] != '"' && !is_space(t[i])) i++;
        if (i == v) continue;
        if (pc5_buf_put(out, t + at, v - at) || pc5_buf_puts(out, "<name>")) return 0;
        return i - at;
    }
    return 0;
}

/* \Users\<name> but steamuser's, Public, Default and All Users. */
static size_t scrub_win_user(const char *t, size_t n, size_t at, Pc5Buf *out)
{
    static const char *const kept[] = { "steamuser\\", "public\\", "default\\", "all users\\" };
    size_t i = at + 7, v;
    if (at + 7 > n || !same_ci(t + at, "\\users\\", 7)) return 0;
    for (size_t k = 0; k < sizeof(kept) / sizeof(kept[0]); k++) {
        size_t m = strlen(kept[k]);
        if (i + m <= n && same_ci(t + i, kept[k], m)) return 0;
    }
    v = i;
    while (i < n && t[i] != '\\' && t[i] != '"' && t[i] != '\'' && !is_space(t[i])) i++;
    if (i == v) return 0;
    if (pc5_buf_put(out, t + at, 7) || pc5_buf_puts(out, "<user>")) return 0;
    return i - at;
}

typedef size_t (*ScrubRule)(const char *t, size_t n, size_t at, Pc5Buf *out);

/* One rule over the whole text, as Python's re.sub does it: left to right, never overlapping. */
static int scrub_pass(const Pc5Buf *in, Pc5Buf *out, ScrubRule rule)
{
    const char *t = (const char *)in->data;
    size_t n = in->len, at = 0, plain = 0;
    memset(out, 0, sizeof(*out));
    while (at < n) {
        size_t mark, used;
        if (pc5_buf_put(out, t + plain, at - plain)) return -1;
        plain = at;
        mark = out->len;
        used = rule(t, n, at, out);
        if (used) {
            at += used;
            plain = at;
        } else {
            out->len = mark;   /* nothing here */
            at++;
        }
    }
    return pc5_buf_put(out, t + plain, n - plain);
}

int pc5_scrub_public(const char *text, size_t length, const char *console, Pc5Buf *out)
{
    static const ScrubRule rules[] = { scrub_ipv4, scrub_mac, scrub_ipv6, scrub_steam_id, scrub_email, scrub_account,
                                       scrub_win_user };
    Pc5Buf now = { 0 }, next = { 0 };
    memset(out, 0, sizeof(*out));
    if (pc5_buf_put(&now, text ? text : "", text ? length : 0)) return -1;
    for (size_t r = 0; r < sizeof(rules) / sizeof(rules[0]); r++) {
        if (scrub_pass(&now, &next, rules[r])) {
            pc5_buf_free(&now);
            pc5_buf_free(&next);
            return -1;
        }
        pc5_buf_free(&now);
        now = next;
        memset(&next, 0, sizeof(next));
    }
    if (console && console[0]) {
        size_t c = strlen(console), at = 0;
        Pc5Buf done = { 0 };
        int rc = 0;
        while (at < now.len && !rc) {
            if (at + c <= now.len && !memcmp(now.data + at, console, c)) {
                rc = pc5_buf_puts(&done, "<console>");
                at += c;
            } else {
                rc = pc5_buf_put(&done, now.data + at, 1);
                at++;
            }
        }
        pc5_buf_free(&now);
        now = done;
        if (rc) {
            pc5_buf_free(&now);
            return -1;
        }
    }
    if (pc5_buf_terminate(&now)) {
        pc5_buf_free(&now);
        return -1;
    }
    *out = now;
    return 0;
}

/* ---- the logging a wanted log runs with ---- */

int pc5_debug_valid(const char *debug)
{
    static const char *const channels[] = { "seh", "tid", "pid", "timestamp", "loaddll", "module", "process", "threadname",
        "d3d", "d3d9", "d3d11", "d3d12", "dxgi", "vulkan", "opengl", "wgl", "xinput", "dinput", "hid", "winmm", "dsound",
        "mmdevapi", "xaudio2", "xact3", "virtual", "steam" };
    static const char *const classes[] = { "err", "warn", "fixme", "trace" };
    const char *p = debug;
    if (!debug || strlen(debug) > 200) return 0;
    if (!debug[0]) return 1;
    for (;;) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p), i = 0, cls = 0;
        char item[64], sign;
        if (!n || n >= sizeof(item)) return 0;
        memcpy(item, p, n);
        item[n] = 0;
        for (size_t c = 0; c < 4; c++)
            if (!strncmp(item, classes[c], strlen(classes[c]))) {
                cls = c + 1;
                i = strlen(classes[c]);
                break;
            }
        if (item[i] != '+' && item[i] != '-') return 0;
        sign = item[i++];
        if (!item[i]) return 0;
        for (const char *q = item + i; *q; q++)
            if (!((*q >= 'a' && *q <= 'z') || is_digit(*q) || *q == '_')) return 0;
        if (!strcmp(item + i, "all")) {
            if (!(((cls == 1 || cls == 2) && sign == '+') || (cls == 3 && sign == '-'))) return 0;
        } else {
            int known = 0;
            for (size_t c = 0; c < sizeof(channels) / sizeof(channels[0]); c++) known |= !strcmp(item + i, channels[c]);
            if (!known) return 0;
        }
        if (!end) return 1;
        p = end + 1;
    }
}

/* ---- the server's key for a game ---- */

static void slug(const char *text, char *out, size_t size)
{
    char lower[204];
    size_t n = 0, len = strnlen(text, 200);
    int dash = 0;
    for (size_t i = 0; i < len; i++) lower[i] = (char)pc5_lower((unsigned char)text[i]);
    lower[len] = 0;
    if (len >= 4 && !strcmp(lower + len - 4, ".exe")) lower[len -= 4] = 0;
    for (size_t i = 0; i < len && n + 1 < size; i++) {
        char c = lower[i];
        if ((c >= 'a' && c <= 'z') || is_digit(c)) {
            if (dash && n && n + 2 < size) out[n++] = '-';
            out[n++] = c;
            dash = 0;
        } else {
            dash = 1;
        }
    }
    if (size) out[n] = 0;
}

void pc5_game_key(uint32_t steam_appid, uint64_t gog_id, const char *exe, const char *product, const char *id,
                  char *out, size_t size)
{
    char a[210], b[210], both[430];
    if (steam_appid) {
        snprintf(out, size, "steam-%u", (unsigned)steam_appid);
        return;
    }
    if (gog_id) {
        snprintf(out, size, "gog-%llu", (unsigned long long)gog_id);
        return;
    }
    slug(exe ? exe : "", a, sizeof(a));
    slug(product ? product : "", b, sizeof(b));
    snprintf(both, sizeof(both), "%s%s%s", a, a[0] && b[0] ? "-" : "", b);
    if (strlen(both) > 58) both[58] = 0;
    for (size_t n = strlen(both); n && both[n - 1] == '-';) both[--n] = 0;
    if (both[0]) snprintf(out, size, "exe-%s", both);
    else snprintf(out, size, "pc5-%s", id ? id : "");
}

/* ---- a pc5 file of lines, each its first word's ---- */

static int valid_profile(const char *profile)
{
    if (!profile || !profile[0] || strlen(profile) >= PC5_ID) return 0;
    for (const char *p = profile; *p; p++)
        if (*p <= ' ' || *p == '/' || *p == '\\') return 0;
    return 1;
}

/* The lines of a pc5 file but the one whose first word is skip, into kept, and that one into
 * found: 0 when it was there, -1 when not. */
static int lines_but(const char *root, const char *name, const char *skip, Pc5Buf *kept, char *found, size_t found_size)
{
    Pc5Buf text;
    char *line, *save = NULL;
    int rc = -1;
    memset(kept, 0, sizeof(*kept));
    if (found_size) found[0] = 0;
    if (read_pc5_file(root, name, &text, 256 * 1024)) return -1;
    for (line = strtok_r((char *)text.data, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t first = strcspn(line, " \t");
        if (skip && first == strlen(skip) && !strncmp(line, skip, first)) {
            pc5_copy(found, found_size, line);
            rc = 0;
            continue;
        }
        if (pc5_buf_puts(kept, line) || pc5_buf_puts(kept, "\n")) break;
    }
    pc5_buf_free(&text);
    return rc;
}

/* ---- detailed logs waiting for a game's next start ---- */

static int detailed_file(const char *root, const char *profile, char *out, size_t size)
{
    if (!valid_profile(profile)) return -1;
    return pc5_format(out, size, "%s/prefixes/%s/pc5/detailed.txt", root, profile);
}

int pc5_detailed_set(const char *root, const char *profile, int issue, const char *debug)
{
    char path[PC5_PATH], dir[PC5_PATH], text[300];
    if (!pc5_debug_valid(debug) || issue <= 0 || detailed_file(root, profile, path, sizeof(path)) ||
        pc5_format(dir, sizeof(dir), "%s/prefixes/%s/pc5", root, profile) || pc5_mkdirs(dir) ||
        pc5_format(text, sizeof(text), "%d %s\n", issue, debug[0] ? debug : "-"))
        return -1;
    return pc5_write_file(path, text, strlen(text));
}

int pc5_detailed_peek(const char *root, const char *profile, char *debug, size_t size, int *issue)
{
    char path[PC5_PATH], words[256] = "";
    Pc5Buf text = { 0 };
    int number = 0;
    if (size) debug[0] = 0;
    if (issue) *issue = 0;
    if (detailed_file(root, profile, path, sizeof(path)) || pc5_read_file(path, &text, 1024) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return -1;
    }
    int got = sscanf((const char *)text.data, "%d %255s", &number, words);
    pc5_buf_free(&text);
    if (got < 1 || number <= 0) return -1;
    if (!strcmp(words, "-")) words[0] = 0;
    if (!pc5_debug_valid(words)) return -1;   /* changed by hand: nothing unknown runs */
    pc5_copy(debug, size, words);
    if (issue) *issue = number;
    return 0;
}

int pc5_detailed_take(const char *root, const char *profile, char *debug, size_t size, int *issue)
{
    char path[PC5_PATH];
    int rc = pc5_detailed_peek(root, profile, debug, size, issue);
    if (!detailed_file(root, profile, path, sizeof(path))) unlink(path);   /* once, valid or not */
    return rc;
}

int pc5_detailed_waiting(const char *root, const char *profile)
{
    char debug[256];
    return !pc5_detailed_peek(root, profile, debug, sizeof(debug), NULL);
}

/* ---- the player's issues ---- */

int pc5_my_issues_load(const char *root, Pc5MyIssue *list, int max)
{
    Pc5Buf text;
    char *line, *save = NULL;
    int count = 0;
    if (read_pc5_file(root, "github-issues.txt", &text, 256 * 1024)) return 0;
    for (line = strtok_r((char *)text.data, "\n", &save); line && count < max; line = strtok_r(NULL, "\n", &save)) {
        Pc5MyIssue *m = &list[count];
        char *field[12], *p = line, *tab;
        int n = 0;
        memset(m, 0, sizeof(*m));
        while (n < 12) {
            field[n++] = p;
            if (!(tab = strchr(p, '\t'))) break;
            *tab = 0;
            p = tab + 1;
        }
        if (n < 9 || (m->number = atoi(field[0])) <= 0) continue;
        m->opened = atoi(field[1]) != 0;
        m->open = atoi(field[2]) != 0;
        m->fix_ready = atoi(field[3]) != 0;
        m->fixed = atoi(field[4]) != 0;
        m->news = atoi(field[5]) != 0;
        m->comments = strtoll(field[6], NULL, 10);
        pc5_copy(m->key, sizeof(m->key), field[7]);
        pc5_copy(m->title, sizeof(m->title), field[8]);
        if (n > 9) pc5_copy(m->fix_version, sizeof(m->fix_version), field[9]);   /* not in an older list */
        if (n > 10 && strcmp(field[10], "-") && valid_profile(field[10])) pc5_copy(m->profile, sizeof(m->profile), field[10]);
        if (n > 11) m->tested = strtoll(field[11], NULL, 10);
        count++;
    }
    pc5_buf_free(&text);
    return count;
}

static void no_tabs(char *text)
{
    for (char *p = text; *p; p++)
        if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
}

int pc5_my_issues_save(const char *root, const Pc5MyIssue *list, int count)
{
    Pc5Buf text = { 0 };
    int rc = 0;
    for (int i = 0; i < count && !rc; i++) {
        char key[160], title[PC5_NAME], fix[24], profile[PC5_ID];
        pc5_copy(key, sizeof(key), list[i].key[0] ? list[i].key : "-");
        pc5_copy(title, sizeof(title), list[i].title[0] ? list[i].title : "-");
        pc5_copy(fix, sizeof(fix), list[i].fix_version);
        pc5_copy(profile, sizeof(profile), valid_profile(list[i].profile) ? list[i].profile : "-");
        no_tabs(key);
        no_tabs(title);
        no_tabs(fix);
        rc = pc5_buf_printf(&text, "%d\t%d\t%d\t%d\t%d\t%d\t%lld\t%s\t%s\t%s\t%s\t%lld\n", list[i].number, list[i].opened,
                            list[i].open, list[i].fix_ready, list[i].fixed, list[i].news, (long long)list[i].comments, key,
                            title, fix, profile, (long long)list[i].tested);
    }
    if (!rc) rc = write_pc5_file(root, "github-issues.txt", text.data ? (const char *)text.data : "", text.len);
    pc5_buf_free(&text);
    return rc;
}

int pc5_my_issues_add(const char *root, const Pc5MyIssue *issue)
{
    Pc5MyIssue *list = calloc(PC5_MY_ISSUES + 1, sizeof(*list));
    int count, rc, at = -1;
    if (!list || issue->number <= 0) {
        free(list);
        return -1;
    }
    count = pc5_my_issues_load(root, list, PC5_MY_ISSUES);
    for (int i = 0; i < count; i++)
        if (list[i].number == issue->number) at = i;
    if (at >= 0) {
        list[at] = *issue;
    } else {
        if (count == PC5_MY_ISSUES) {   /* the oldest goes */
            memmove(list, list + 1, sizeof(*list) * (size_t)(count - 1));
            count--;
        }
        list[count++] = *issue;
    }
    rc = pc5_my_issues_save(root, list, count);
    free(list);
    return rc;
}

int pc5_my_issues_has_key(const char *root, const char *key)
{
    Pc5MyIssue *list;
    int count, found = 0;
    if (!key || !key[0] || !(list = calloc(PC5_MY_ISSUES, sizeof(*list)))) return 0;
    count = pc5_my_issues_load(root, list, PC5_MY_ISSUES);
    for (int i = 0; i < count; i++) found |= !strcmp(list[i].key, key);
    free(list);
    return found;
}

static int by_number(const void *a, const void *b)
{
    const Pc5MyIssue *x = a, *y = b;
    return (x->number > y->number) - (x->number < y->number);
}

int pc5_my_issues_merge(Pc5MyIssue *list, int count, int max, const Pc5MyIssue *found, int found_count)
{
    Pc5MyIssue *all;
    int total = count;
    if (count < 0 || max <= 0 || !(all = calloc((size_t)(count + (found_count > 0 ? found_count : 0)) + 1, sizeof(*all))))
        return count < 0 ? 0 : count;
    memcpy(all, list, sizeof(*all) * (size_t)count);
    for (int i = 0; i < found_count; i++) {
        int there = found[i].number <= 0;
        for (int k = 0; k < total && !there; k++) there = all[k].number == found[i].number;
        if (!there) all[total++] = found[i];
    }
    if (total > count) qsort(all, (size_t)total, sizeof(*all), by_number);
    if (total > max) {   /* the newest kept */
        memmove(all, all + (total - max), sizeof(*all) * (size_t)max);
        total = max;
    }
    memcpy(list, all, sizeof(*all) * (size_t)total);
    free(all);
    return total;
}

void pc5_my_issue_state(const Pc5MyIssue *issue, char *out, size_t size)
{
    if (!issue->open)
        pc5_tf(out, size, issue->fixed ? "Fixed" : "Closed");
    else if (issue->fix_ready && issue->fix_version[0])
        pc5_tf(out, size, "Fix out in %s \xe2\x80\x94 please test", issue->fix_version);
    else if (issue->fix_ready)
        pc5_tf(out, size, "Fix out \xe2\x80\x94 please test");
    else
        pc5_tf(out, size, "Being looked at");
}

void pc5_test_fix_version(const char *comment, char *out, size_t size)
{
    const char *mark = comment ? strstr(comment, "<!-- pc5-test-fix: ") : NULL;
    size_t n = 0;
    if (size) out[0] = 0;
    if (!mark || !size) return;
    mark += strlen("<!-- pc5-test-fix: ");
    while (n + 1 < size && ((mark[n] >= '0' && mark[n] <= '9') || mark[n] == '.' || mark[n] == '-' ||
                            (mark[n] >= 'a' && mark[n] <= 'z')))
        n++;
    if (mark[n] != ' ') n = 0;   /* not the mark's whole version */
    memcpy(out, mark, n);
    out[n] = 0;
}

void pc5_issue_news(const Pc5MyIssue *before, const Pc5MyIssue *now, int owner_said, int log_asked, int not_enough,
                    char *out, size_t size)
{
    const char *game = now->title[0] && strcmp(now->title, "-") ? now->title : "your game";
    if (size) out[0] = 0;
    if (before->open && !now->open)
        pc5_tf(out, size, "Your report on %s (#%d) was closed%s.", game, now->number, now->fixed ? " as fixed" : "");
    else if (!before->open && now->open)
        pc5_tf(out, size, "Your report on %s (#%d) was opened again.", game, now->number);
    else if (not_enough)
        pc5_tf(out, size, "The fix for %s (#%d) doesn't seem to be enough yet: it's being looked at again.", game, now->number);
    else if (now->fix_version[0] && strcmp(before->fix_version, now->fix_version))
        pc5_tf(out, size, "A fix for %s (#%d) is out in PC5 %s: please update and test it.", game, now->number,
               now->fix_version);
    else if (!before->fix_ready && now->fix_ready)
        pc5_tf(out, size, "A fix for %s (#%d) is ready: update PC5 and try it again.", game, now->number);
    else if (log_asked)
        pc5_tf(out, size, "A log of %s (#%d) was asked for: play it until the problem happens again.", game, now->number);
    else if (owner_said)
        pc5_tf(out, size, "There's a reply on your report on %s (#%d): see My reports.", game, now->number);
}

/* ---- one Report a game a day ---- */

int pc5_report_day_ok(const char *root, const char *profile, int64_t day)
{
    Pc5Buf kept;
    char found[200], name[PC5_ID];
    long long was = -1;
    int there = valid_profile(profile) && !lines_but(root, "github-reported.txt", profile, &kept, found, sizeof(found));
    pc5_buf_free(&kept);
    if (!there || sscanf(found, "%63s %lld", name, &was) != 2) return 1;
    return was != (long long)day;
}

int pc5_report_day_mark(const char *root, const char *profile, int64_t day)
{
    Pc5Buf kept;
    char found[200];
    int rc;
    if (!valid_profile(profile)) return -1;
    (void)lines_but(root, "github-reported.txt", profile, &kept, found, sizeof(found));
    rc = pc5_buf_printf(&kept, "%s %lld\n", profile, (long long)day) ? -1
         : write_pc5_file(root, "github-reported.txt", kept.data, kept.len);
    pc5_buf_free(&kept);
    return rc;
}

/* ---- what Report does, and the issue it opens ---- */

Pc5ReportWay pc5_report_way(const Pc5LogIssue *issue, int open_issue, int newer_fixed, int playing_consoles)
{
    if (issue && issue->cause == PC5_CAUSE_ANTI_CHEAT) return PC5_REPORT_ANTI_CHEAT;
    if (issue && issue->cause == PC5_CAUSE_STORE_APP) return PC5_REPORT_STORE;
    if (newer_fixed) return PC5_REPORT_UPDATE;
    if (open_issue > 0) return PC5_REPORT_JOIN;
    if (playing_consoles > 0) return PC5_REPORT_WORKS;
    return PC5_REPORT_NEW;
}

const char *pc5_report_kind_key(int kind)
{
    static const char *const keys[PC5_REPORT_KINDS] = { "crash", "sound", "picture", "controls", "performance", "other" };
    return keys[kind >= 0 && kind < PC5_REPORT_KINDS ? kind : PC5_REPORT_KINDS - 1];
}

static const char *kind_words(int kind)
{
    static const char *const words[PC5_REPORT_KINDS] = { "crashes or closes", "has a sound problem",
        "has a picture problem", "has a controls problem", "runs too slowly", "has a problem" };
    return words[kind >= 0 && kind < PC5_REPORT_KINDS ? kind : PC5_REPORT_KINDS - 1];
}

/* The issue form's "What goes wrong" answers. */
static const char *kind_answer(int kind)
{
    static const char *const answers[PC5_REPORT_KINDS] = { "Stops with an error", "Sound problem", "Picture problem",
        "Controller problem", "Too slow", "Something else" };
    return answers[kind >= 0 && kind < PC5_REPORT_KINDS ? kind : PC5_REPORT_KINDS - 1];
}

/* Text on one line for markdown, at most max bytes, and nothing that would make HTML. */
static int put_plain(Pc5Buf *out, const char *text, size_t max)
{
    size_t n = 0;
    for (const char *p = text ? text : ""; *p && n < max; p++, n++) {
        char c = *p == '\n' || *p == '\r' || *p == '\t' ? ' ' : *p == '<' ? '(' : *p == '>' ? ')' : *p;
        if (pc5_buf_put(out, &c, 1)) return -1;
    }
    return 0;
}

static int put_log(Pc5Buf *out, const char *log, size_t length)
{
    const char *start = log;
    size_t n = length;
    if (!log || !length) return pc5_buf_puts(out, "No log was sent with this report.");
    if (n > PC5_ISSUE_LOG_CHARS) {   /* its end, from a line's start */
        const char *nl;
        start = log + n - PC5_ISSUE_LOG_CHARS;
        n = PC5_ISSUE_LOG_CHARS;
        if ((nl = memchr(start, '\n', n)) && (size_t)(nl - start) + 1 < n) {
            n -= (size_t)(nl - start) + 1;
            start = nl + 1;
        }
    }
    if (pc5_buf_puts(out, "<details><summary>The end of the log</summary>\n\n```\n")) return -1;
    for (size_t i = 0; i < n; i++) {   /* ``` would end the block */
        if (i + 2 < n && start[i] == '`' && start[i + 1] == '`' && start[i + 2] == '`') {
            if (pc5_buf_puts(out, "'''")) return -1;
            i += 2;
        } else if (pc5_buf_put(out, start + i, 1)) {
            return -1;
        }
    }
    return pc5_buf_puts(out, "\n```\n\n</details>");
}

static int put_mark(Pc5Buf *out, const Pc5ReportText *t)
{
    Pc5Buf j = { 0 };
    const char *key = t->game_key ? t->game_key : "", *build = t->build ? t->build : "", *pc5 = t->pc5 ? t->pc5 : "";
    int rc = pc5_buf_puts(&j, "{\"game\":") || pc5_play_json_string(&j, key, strlen(key)) ||
             pc5_buf_printf(&j, ",\"kind\":\"%s\",\"build\":", pc5_report_kind_key(t->kind)) ||
             pc5_play_json_string(&j, build, strlen(build)) || pc5_buf_puts(&j, ",\"pc5\":") ||
             pc5_play_json_string(&j, pc5, strlen(pc5)) || pc5_buf_puts(&j, "}");
    for (size_t i = 0; !rc && i + 1 < j.len; i++)   /* "--" can't be in a comment */
        if (j.data[i] == '-' && j.data[i + 1] == '-') j.data[i + 1] = '_';
    if (!rc) rc = pc5_buf_puts(out, "<!-- pc5-report: ") || pc5_buf_put(out, j.data, j.len) || pc5_buf_puts(out, " -->");
    pc5_buf_free(&j);
    return rc;
}

int pc5_report_issue(const Pc5ReportText *t, Pc5Buf *title, Pc5Buf *body)
{
    memset(title, 0, sizeof(*title));
    memset(body, 0, sizeof(*body));
    if (put_plain(title, t->game && t->game[0] ? t->game : "A game", 80) ||
        pc5_buf_printf(title, ": %s (reported in PC5)", kind_words(t->kind)) ||
        pc5_buf_puts(body, "### Game\n\n") || put_plain(body, t->game && t->game[0] ? t->game : "Not known", 120) ||
        pc5_buf_puts(body, "\n\n### Program\n\n") || put_plain(body, t->exe && t->exe[0] ? t->exe : "_No response_", 80) ||
        pc5_buf_puts(body, "\n\n### PC5 version\n\n") || put_plain(body, t->pc5, 32) ||
        pc5_buf_puts(body, "\n\n### Firmware\n\n") ||
        put_plain(body, t->firmware && t->firmware[0] ? t->firmware : "_No response_", 32) ||
        pc5_buf_puts(body, "\n\n### Where is your copy from?\n\n") ||
        put_plain(body, t->store && t->store[0] ? t->store : "Not known", 80) ||
        pc5_buf_puts(body, "\n\n### What goes wrong\n\n") || pc5_buf_puts(body, kind_answer(t->kind)) ||
        pc5_buf_puts(body, "\n\n### What happened\n\n") ||
        put_plain(body, t->said && t->said[0] ? t->said : "Reported from PC5 after playing it.", 500) ||
        (t->settings && t->settings[0] ? pc5_buf_puts(body, "\n\nPC5's settings for it: ") || put_plain(body, t->settings, 700) : 0) ||
        pc5_buf_puts(body, "\n\n### Log\n\n") || put_log(body, t->log, t->log_length) ||
        pc5_buf_puts(body, "\n\n<sub>Reported from PC5 by the player, with their console's log (paths, addresses and "
                           "account names taken out).</sub>\n\n") ||
        put_mark(body, t) || pc5_buf_terminate(title) || pc5_buf_terminate(body)) {
        pc5_buf_free(title);
        pc5_buf_free(body);
        return -1;
    }
    return 0;
}

int pc5_report_comment(const Pc5ReportText *t, Pc5Buf *body)
{
    memset(body, 0, sizeof(*body));
    if (pc5_buf_puts(body, "This happens on my console too: ") || put_plain(body, t->game, 120) ||
        pc5_buf_printf(body, " %s on PC5 ", kind_words(t->kind)) || put_plain(body, t->pc5, 32) ||
        pc5_buf_puts(body, ", firmware ") || put_plain(body, t->firmware && t->firmware[0] ? t->firmware : "-", 32) ||
        pc5_buf_puts(body, ", build `") || put_plain(body, t->build && t->build[0] ? t->build : "-", 12) ||
        pc5_buf_puts(body, "`. Reported from PC5.") ||
        (t->said && t->said[0] ? pc5_buf_puts(body, "\n\n") || put_plain(body, t->said, 500) : 0) ||
        pc5_buf_puts(body, "\n\n") || put_log(body, t->log, t->log_length) || pc5_buf_puts(body, "\n\n") ||
        put_mark(body, t) || pc5_buf_terminate(body)) {
        pc5_buf_free(body);
        return -1;
    }
    return 0;
}

/* ---- the replies on a player's issue (My reports) ---- */

static int has_ci(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (; *text; text++)
        if (!strncasecmp(text, word, n)) return 1;
    return 0;
}

int pc5_comment_asks_log(const char *body, int by_owner)
{
    if (!body) return 0;
    if (strstr(body, "<!-- pc5-needs-log -->")) return 1;
    return by_owner && has_ci(body, " log") &&
           (has_ci(body, "send") || has_ci(body, "attach") || has_ci(body, "upload") || has_ci(body, "need") ||
            has_ci(body, "please"));
}

int64_t pc5_github_time(const char *text)
{
    int y, mo, d, h, mi, s;
    char z = 0;
    if (!text || sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%c", &y, &mo, &d, &h, &mi, &s, &z) != 7 || z != 'Z' || y < 1970 ||
        mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60)
        return 0;
    /* days since 1970 (Howard Hinnant's days_from_civil) */
    int64_t yy = y - (mo <= 2), era = (yy >= 0 ? yy : yy - 399) / 400, yoe = yy - era * 400;
    int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

/* ---- Markdown as plain text ---- */

static int md_word(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80; }

/* An HTML entity at p ("&amp;"): its text into out (and how many bytes it took), 0 when it isn't one PC5 reads. */
static size_t md_entity(const char *p, const char **out)
{
    static const struct { const char *name, *text; } names[] = {
        { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&#39;", "'" }, { "&apos;", "'" },
        { "&nbsp;", " " }, { "&#x27;", "'" }, { "&mdash;", "\xe2\x80\x94" }, { "&ndash;", "\xe2\x80\x93" },
        { "&rarr;", "\xe2\x86\x92" }, { "&hellip;", "\xe2\x80\xa6" },
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strncmp(p, names[i].name, strlen(names[i].name))) {
            *out = names[i].text;
            return strlen(names[i].name);
        }
    return 0;
}

/* One line's inline marks (text of n bytes) into out. */
static int md_inline(const char *t, size_t n, Pc5Buf *out)
{
    for (size_t i = 0; i < n;) {
        char c = t[i];
        const char *ent;
        size_t took;
        if (c == '\\' && i + 1 < n && strchr("\\`*_{}[]()#+-.!|~<>", t[i + 1])) {
            if (pc5_buf_put(out, t + i + 1, 1)) return -1;
            i += 2;
        } else if (c == '`') {   /* code: as it is, to its closing run of as many backticks */
            size_t run = 0, j;
            while (i + run < n && t[i + run] == '`') run++;
            for (j = i + run; j + run <= n; j++) {
                size_t k = 0;
                while (k < run && t[j + k] == '`') k++;
                if (k == run && (j + run == n || t[j + run] != '`')) break;
            }
            if (j + run > n) {   /* not closed: the backticks as they are */
                if (pc5_buf_put(out, t + i, run)) return -1;
                i += run;
                continue;
            }
            size_t a = i + run, b = j;
            if (b > a + 1 && t[a] == ' ' && t[b - 1] == ' ') a++, b--;
            if (pc5_buf_put(out, t + a, b - a)) return -1;
            i = j + run;
        } else if ((c == '!' && i + 1 < n && t[i + 1] == '[') || c == '[') {
            /* [words](address) and ![words](address) */
            size_t open = i + (c == '!'), close = open + 1, depth = 1;
            for (; close < n && depth; close++) depth += t[close] == '[' ? 1 : t[close] == ']' ? -1 : 0;
            if (depth || close >= n || t[close] != '(') {
                if (pc5_buf_put(out, t + i, 1)) return -1;
                i++;
                continue;
            }
            size_t url = close + 1, end = url;
            while (end < n && t[end] != ')' && t[end] != ' ') end++;
            size_t url_end = end;
            while (end < n && t[end] != ')') end++;   /* a title after the address: left out */
            if (end >= n) {
                if (pc5_buf_put(out, t + i, 1)) return -1;
                i++;
                continue;
            }
            size_t words = open + 1, words_n = close - 1 - words;
            if (c == '!') {
                if (md_inline(t + words, words_n, out)) return -1;
            } else {
                if (md_inline(t + words, words_n, out)) return -1;
                if (url_end > url && (words_n != url_end - url || strncmp(t + words, t + url, words_n)) &&
                    t[url] != '#' && (pc5_buf_puts(out, " (") || pc5_buf_put(out, t + url, url_end - url) || pc5_buf_puts(out, ")")))
                    return -1;
            }
            i = end + 1;
        } else if (c == '<') {
            /* <https://...> as its address; an HTML tag left out (<br> a new line) */
            size_t j = i + 1;
            while (j < n && t[j] != '>' && t[j] != '<') j++;
            if (j < n && t[j] == '>' && (!strncmp(t + i + 1, "http://", 7) || !strncmp(t + i + 1, "https://", 8))) {
                if (pc5_buf_put(out, t + i + 1, j - i - 1)) return -1;
                i = j + 1;
            } else if (j < n && t[j] == '>' && i + 1 < n &&
                       ((t[i + 1] >= 'a' && t[i + 1] <= 'z') || (t[i + 1] >= 'A' && t[i + 1] <= 'Z') || t[i + 1] == '/')) {
                if (!strncasecmp(t + i, "<br", 3) && pc5_buf_puts(out, "\n")) return -1;
                i = j + 1;
            } else {
                if (pc5_buf_put(out, t + i, 1)) return -1;
                i++;
            }
        } else if (c == '&' && (took = md_entity(t + i, &ent))) {
            if (pc5_buf_puts(out, ent)) return -1;
            i += took;
        } else if ((c == '*' || c == '_' || c == '~') && i + 1 < n && t[i + 1] == c) {
            /* ** __ ~~ left out (a word_with__two stays) */
            int inside = i > 0 && md_word((unsigned char)t[i - 1]) && i + 2 < n && md_word((unsigned char)t[i + 2]);
            if (c == '_' && inside) {
                if (pc5_buf_put(out, t + i, 2)) return -1;
            }
            i += 2;
        } else if (c == '*' || c == '_') {
            /* emphasis: a mark beside a word on one side only; snake_case and 2 * 3 stay */
            int before = i > 0 && md_word((unsigned char)t[i - 1]), after = i + 1 < n && md_word((unsigned char)t[i + 1]);
            int space_before = i == 0 || t[i - 1] == ' ', space_after = i + 1 >= n || t[i + 1] == ' ';
            int mark = c == '*' ? !(space_before && space_after) : (before != after);
            if (!mark && pc5_buf_put(out, t + i, 1)) return -1;
            i++;
        } else {
            if (pc5_buf_put(out, t + i, 1)) return -1;
            i++;
        }
    }
    return 0;
}

/* The n bytes at s are all of set. */
static int md_only(const char *s, size_t n, const char *set)
{
    for (size_t i = 0; i < n; i++)
        if (!strchr(set, s[i]) || !s[i]) return 0;
    return 1;
}

/* A rule: three or more of one of - * _, spaces between allowed. */
static int md_rule(const char *s, size_t n)
{
    size_t marks = 0;
    if (!n || !strchr("-*_", s[0]) || !s[0]) return 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == s[0]) marks++;
        else if (s[i] != ' ') return 0;
    }
    return marks >= 3;
}

int pc5_markdown_plain(const char *md, size_t length, Pc5Buf *out)
{
    Pc5Buf text = { 0 }, line = { 0 };
    int code = 0, blank = 1, rc = 0;   /* blank: the last line put was blank (none at the start) */
    memset(out, 0, sizeof(*out));
    /* HTML comments and \r out first: a comment may run over lines */
    for (size_t i = 0; i < length && !rc;) {
        if (!strncmp(md + i, "<!--", 4) && i + 4 <= length) {
            const char *end = NULL;
            for (size_t j = i + 4; j + 3 <= length; j++)
                if (!strncmp(md + j, "-->", 3)) {
                    end = md + j + 3;
                    break;
                }
            i = end ? (size_t)(end - md) : length;
        } else {
            if (md[i] != '\r') rc = pc5_buf_put(&text, md + i, 1);
            i++;
        }
    }
    const char *t = text.data ? (const char *)text.data : "";
    size_t n = text.len;
    for (size_t at = 0; at < n && !rc;) {
        const char *nl = memchr(t + at, '\n', n - at);
        size_t len = nl ? (size_t)(nl - (t + at)) : n - at, indent = 0;
        const char *l = t + at;
        at += len + (nl != NULL);
        while (indent < len && (l[indent] == ' ' || l[indent] == '\t')) indent++;
        const char *s = l + indent;
        size_t sn = len - indent;
        if (sn >= 3 && (!strncmp(s, "```", 3) || !strncmp(s, "~~~", 3))) {   /* a code block's fence */
            code = !code;
            continue;
        }
        line.len = 0;
        if (code) {
            rc = pc5_buf_puts(&line, "    ") || pc5_buf_put(&line, l, len);
        } else if (!sn) {
            /* blank */
        } else if (md_rule(s, sn)) {
            /* a rule: a blank line */
        } else if (s[0] == '|' && md_only(s, sn, "|-: ")) {
            continue;   /* a table's line under its heads */
        } else {
            size_t lead = 0;
            while (lead < 2 * (indent / 2) && lead < 8) {   /* a list in a list: two spaces a level */
                if ((rc = pc5_buf_puts(&line, " "))) break;
                lead++;
            }
            if (s[0] == '#') {   /* a heading */
                size_t h = 0;
                while (h < sn && s[h] == '#') h++;
                if (h <= 6 && (h == sn || s[h] == ' ')) {
                    s += h, sn -= h;
                    while (sn && *s == ' ') s++, sn--;
                    while (sn && (s[sn - 1] == '#' || s[sn - 1] == ' ')) sn--;
                }
            }
            while (sn && s[0] == '>') {   /* a quote */
                s++, sn--;
                if (sn && s[0] == ' ') s++, sn--;
                if (!rc) rc = pc5_buf_puts(&line, "| ");
            }
            if (sn >= 2 && (s[0] == '-' || s[0] == '*' || s[0] == '+') && s[1] == ' ') {
                s += 2, sn -= 2;
                if (sn >= 4 && s[0] == '[' && (s[1] == ' ' || s[1] == 'x' || s[1] == 'X') && s[2] == ']' && s[3] == ' ') {
                    if (!rc) rc = pc5_buf_puts(&line, s[1] == ' ' ? "[ ] " : "[x] ");
                    s += 4, sn -= 4;
                } else if (!rc) {
                    rc = pc5_buf_puts(&line, "\xe2\x80\xa2 ");
                }
            }
            if (!rc && s[0] == '|') {   /* a table's row: its cells with a dot between */
                size_t a = 1;
                int first = 1;
                while (sn && (s[sn - 1] == ' ' || s[sn - 1] == '|')) sn--;
                while (a < sn && !rc) {
                    size_t b = a;
                    while (b < sn && !(s[b] == '|' && s[b - 1] != '\\')) b++;
                    size_t x = a, y = b;
                    while (x < y && s[x] == ' ') x++;
                    while (y > x && s[y - 1] == ' ') y--;
                    if (!first) rc = pc5_buf_puts(&line, " \xc2\xb7 ");
                    if (!rc) rc = md_inline(s + x, y - x, &line);
                    first = 0;
                    a = b + 1;
                }
            } else if (!rc) {
                while (sn && s[sn - 1] == ' ') sn--;
                rc = md_inline(s, sn, &line);
            }
        }
        if (rc) break;
        /* the line, unless it's blank after one (or at the start) */
        size_t keep = line.len;
        while (keep && (line.data[keep - 1] == ' ' || line.data[keep - 1] == '\t')) keep--;
        int empty = 1;
        for (size_t i = 0; i < keep && empty; i++) empty = line.data[i] == ' ' || line.data[i] == '\n';
        if (empty && !code) {
            if (!blank) rc = pc5_buf_puts(out, "\n");
            blank = 1;
            continue;
        }
        rc = pc5_buf_put(out, line.data, keep) || pc5_buf_puts(out, "\n");
        blank = 0;
    }
    /* no blank lines at the end */
    while (!rc && out->len && out->data[out->len - 1] == '\n') out->len--;
    if (!rc) rc = pc5_buf_terminate(out);
    pc5_buf_free(&text);
    pc5_buf_free(&line);
    if (rc) pc5_buf_free(out);
    return rc ? -1 : 0;
}

/* ---- the replies, read from GitHub's comments ---- */

static const char *const replies_bot = "github-actions[bot]";

int pc5_github_replies(const char *json_text, size_t length, const char *player, Pc5Replies *out, Pc5Buf *text)
{
    Pc5Json json;
    uint32_t chosen[PC5_REPLIES_SHOWN];
    int count = 0, total = 0, last_player = -1, newest_owner = -1;
    memset(out, 0, sizeof(*out));
    memset(text, 0, sizeof(*text));
    if (!json_text || pc5_json_parse(&json, json_text, length, 1u << 18)) return -1;
    if (!json.count || json.tokens[0].type != PC5_JSON_ARRAY) {
        pc5_json_free(&json);
        return -1;
    }
    char *body = malloc(65536);
    if (!body) {
        pc5_json_free(&json);
        return -1;
    }
    /* first the player's newest comment, the owner's newest, and the newest pc5-try and pc5-test-fix marks */
    for (uint32_t i = 0;; i++) {
        uint32_t comment = pc5_json_item(&json, 0, i), user, token;
        char login[64] = "", association[32] = "";
        if (!comment) break;
        total = (int)i + 1;
        if ((user = pc5_json_get(&json, comment, "user"))) {
            token = pc5_json_get(&json, user, "login");
            if (!token || pc5_json_text(&json, token, login, sizeof(login))) login[0] = 0;
        }
        token = pc5_json_get(&json, comment, "author_association");
        if (!token || pc5_json_text(&json, token, association, sizeof(association))) association[0] = 0;
        token = pc5_json_get(&json, comment, "body");
        if (!token || pc5_json_text(&json, token, body, 65536)) body[0] = 0;
        int owner = !strcasecmp(login, PC5_GITHUB_OWNER) && !strcmp(association, "OWNER");
        if (player && player[0] && !strcasecmp(login, player) && !owner) last_player = (int)i;
        if (owner) {
            const char *mark = strstr(body, "<!-- pc5-try:");
            newest_owner = (int)i;
            if (mark) {
                const char *end = strstr(mark, "-->");
                size_t n;
                mark += strlen("<!-- pc5-try:");
                n = end ? (size_t)(end - mark) : 0;
                if (n && n < sizeof(out->try_text)) {
                    memcpy(out->try_text, mark, n);
                    out->try_text[n] = 0;
                } else {
                    out->try_text[0] = 0;   /* too long or not closed: not a mark PC5 takes */
                }
            }
        }
        if (owner || !strcmp(login, replies_bot)) {
            char version[24];
            pc5_test_fix_version(body, version, sizeof(version));
            if (version[0]) pc5_copy(out->fix_version, sizeof(out->fix_version), version);
        }
    }
    /* the replies after the player's newest comment, newest first */
    for (int i = total - 1; i > last_player && count < PC5_REPLIES_SHOWN; i--) {
        uint32_t comment = pc5_json_item(&json, 0, (uint32_t)i), user = pc5_json_get(&json, comment, "user"), token;
        char login[64] = "", association[32] = "";
        if (user && (token = pc5_json_get(&json, user, "login")) && pc5_json_text(&json, token, login, sizeof(login)))
            login[0] = 0;
        token = pc5_json_get(&json, comment, "author_association");
        if (!token || pc5_json_text(&json, token, association, sizeof(association))) association[0] = 0;
        if ((!strcasecmp(login, PC5_GITHUB_OWNER) && !strcmp(association, "OWNER")) || !strcmp(login, replies_bot))
            chosen[count++] = comment;
    }
    if (!count && newest_owner >= 0) {
        chosen[count++] = pc5_json_item(&json, 0, (uint32_t)newest_owner);
        out->earlier = 1;
    }
    int rc = 0;
    for (int k = 0; k < count && !rc; k++) {
        uint32_t user = pc5_json_get(&json, chosen[k], "user"), token;
        char login[64] = "", when[32] = "", who[96];
        Pc5Buf plain;
        if (user && (token = pc5_json_get(&json, user, "login")) && pc5_json_text(&json, token, login, sizeof(login)))
            login[0] = 0;
        token = pc5_json_get(&json, chosen[k], "created_at");
        if (!token || pc5_json_text(&json, token, when, sizeof(when))) when[0] = 0;
        token = pc5_json_get(&json, chosen[k], "body");
        if (!token || pc5_json_text(&json, token, body, 65536)) body[0] = 0;
        int owner = strcmp(login, replies_bot) != 0;
        int64_t at = pc5_github_time(when);
        if (at > out->newest) out->newest = at;
        if (pc5_comment_asks_log(body, owner)) out->log_asked = 1;
        pc5_tf(who, sizeof(who), owner ? "PC5's developer" : "PC5's issue bot");
        if (pc5_markdown_plain(body, strlen(body), &plain)) {
            rc = -1;
            break;
        }
        rc = pc5_buf_printf(text, "%s%s \xc2\xb7 %.10s\n%s\n", k ? "\n" : "", who, when[0] ? when : "-",
                            plain.data ? (const char *)plain.data : "");
        pc5_buf_free(&plain);
    }
    out->count = count;
    if (!rc) rc = pc5_buf_terminate(text);
    free(body);
    pc5_json_free(&json);
    if (rc) {
        pc5_buf_free(text);
        return -1;
    }
    return 0;
}

int pc5_replies_save(const char *root, int number, int64_t comments, const Pc5Replies *r, const char *text)
{
    char name[64], try_text[PC5_TRY_TEXT], fix[24];
    Pc5Buf file = { 0 };
    int rc;
    if (number <= 0) return -1;
    pc5_copy(try_text, sizeof(try_text), r->try_text);
    pc5_copy(fix, sizeof(fix), r->fix_version);
    no_tabs(try_text);
    no_tabs(fix);
    rc = pc5_format(name, sizeof(name), "github-replies/%d.txt", number) ||
         pc5_buf_printf(&file, "%lld\t%d\t%d\t%d\t%lld\t%s\t%s\n", (long long)comments, r->count, r->earlier, r->log_asked,
                        (long long)r->newest, fix[0] ? fix : "-", try_text[0] ? try_text : "-") ||
         pc5_buf_puts(&file, text ? text : "");
    if (!rc) {
        char dir[PC5_PATH];
        rc = pc5_format(dir, sizeof(dir), "%s/pc5/github-replies", root) || pc5_mkdirs(dir) ||
             write_pc5_file(root, name, file.data, file.len);
    }
    pc5_buf_free(&file);
    return rc ? -1 : 0;
}

int pc5_replies_load(const char *root, int number, int64_t *comments, Pc5Replies *r, Pc5Buf *text)
{
    char name[64], *nl, *field[7], *p;
    Pc5Buf file;
    int n = 0;
    memset(r, 0, sizeof(*r));
    memset(text, 0, sizeof(*text));
    *comments = -1;
    if (number <= 0 || pc5_format(name, sizeof(name), "github-replies/%d.txt", number) ||
        read_pc5_file(root, name, &file, 1 << 20))
        return -1;
    p = (char *)file.data;
    if (!(nl = strchr(p, '\n'))) {
        pc5_buf_free(&file);
        return -1;
    }
    *nl = 0;
    while (n < 7) {
        char *tab;
        field[n++] = p;
        if (!(tab = strchr(p, '\t'))) break;
        *tab = 0;
        p = tab + 1;
    }
    if (n < 7) {
        pc5_buf_free(&file);
        return -1;
    }
    *comments = strtoll(field[0], NULL, 10);
    r->count = atoi(field[1]);
    r->earlier = atoi(field[2]) != 0;
    r->log_asked = atoi(field[3]) != 0;
    r->newest = strtoll(field[4], NULL, 10);
    if (strcmp(field[5], "-")) pc5_copy(r->fix_version, sizeof(r->fix_version), field[5]);
    if (strcmp(field[6], "-")) pc5_copy(r->try_text, sizeof(r->try_text), field[6]);
    if (pc5_buf_puts(text, nl + 1) || pc5_buf_terminate(text)) {
        pc5_buf_free(text);
        pc5_buf_free(&file);
        return -1;
    }
    pc5_buf_free(&file);
    return 0;
}

int pc5_report_answer(const Pc5Answer *a, Pc5Buf *body)
{
    static const char *const marks[] = { "fails", "works", "log" };
    const char *pc5 = a->pc5 && a->pc5[0] ? a->pc5 : "-", *firmware = a->firmware && a->firmware[0] ? a->firmware : "-";
    int kind = a->kind >= PC5_ANSWER_FAILS && a->kind <= PC5_ANSWER_LOG ? (int)a->kind : 0;
    int has_log = kind != PC5_ANSWER_WORKS && a->log && a->log_length;   /* Works now sends none */
    int rc;
    memset(body, 0, sizeof(*body));
    if (kind == PC5_ANSWER_WORKS) rc = pc5_buf_puts(body, "Works now on PC5 ");
    else if (kind == PC5_ANSWER_FAILS) rc = pc5_buf_puts(body, "Still fails on PC5 ");
    else rc = pc5_buf_puts(body, "The log asked for, of ") || put_plain(body, a->game && a->game[0] ? a->game : "the game", 120) ||
              pc5_buf_puts(body, " on PC5 ");
    rc = rc || put_plain(body, pc5, 32) || pc5_buf_puts(body, ", firmware ") || put_plain(body, firmware, 32) ||
         pc5_buf_puts(body, kind == PC5_ANSWER_LOG ? ". (Sent from PC5.)" : ". (Said from PC5.)") ||
         (a->settings && a->settings[0]
              ? pc5_buf_puts(body, "\n\nPC5's settings for it: ") || put_plain(body, a->settings, 700) : 0);
    if (!rc && kind != PC5_ANSWER_WORKS) {
        if (has_log) rc = pc5_buf_puts(body, "\n\n") || put_log(body, a->log, a->log_length);
        else rc = pc5_buf_puts(body, "\n\nNo log with it: the game wasn't played since the last reply.");
    }
    rc = rc || pc5_buf_printf(body, "\n\n<!-- pc5-answer: %s log=%d -->", marks[kind], has_log ? 1 : 0) ||
         pc5_buf_terminate(body);
    if (rc) pc5_buf_free(body);
    return rc ? -1 : 0;
}

/* ---- a detailed session's whole log, for /v1/full-log ---- */

static int full_log_note(const char *root, const char *text, size_t length, const Pc5LogIssue *issue,
                         const Pc5PlayGame *game, const Pc5PlayResult *result, const char *folder)
{
    size_t take = length > PC5_FULL_LOG_BYTES ? PC5_FULL_LOG_BYTES : length;
    char *log = malloc(take + 1), dir[PC5_PATH], path[PC5_PATH];
    Pc5Buf public = { 0 }, body = { 0 };
    int rc = -1;
    if (!log) return -1;
    memcpy(log, text + (length - take), take);
    pc5_logs_scrub_ids((unsigned char *)log, take);
    take = pc5_play_strip_paths(log, take, folder, issue->prefix, root);
    if (!pc5_scrub_public(log, take, game->console, &public)) {
        const char *start = (const char *)public.data;
        size_t n = public.len;
        if (n > PC5_FULL_LOG_BYTES) {   /* a little longer for its addresses: its end still */
            start += n - PC5_FULL_LOG_BYTES;
            n = PC5_FULL_LOG_BYTES;
        }
        if (!pc5_buf_puts(&body, "{\"console\":") && !json_text(&body, game->console) &&
            !pc5_buf_puts(&body, ",\"game\":{\"id\":") && !json_text(&body, issue->profile) &&
            !pc5_buf_puts(&body, ",\"title\":") && !json_text(&body, game->title) &&
            !pc5_buf_printf(&body, ",\"steam_appid\":%u,\"gog_id\":%llu,\"exe\":", (unsigned)game->steam_appid,
                            (unsigned long long)game->gog_id) &&
            !json_text(&body, program_name(issue->exe)) && !pc5_buf_puts(&body, ",\"product\":") &&
            !json_text(&body, game->product) &&
            !pc5_buf_printf(&body, "},\"build\":{\"exe_size\":%llu,\"exe_head_sha256\":", (unsigned long long)game->exe_size) &&
            !json_text(&body, game->exe_head) && !pc5_buf_puts(&body, "},\"pc5\":") && !json_text(&body, result->version) &&
            !pc5_buf_printf(&body, ",\"started\":%lld,\"detailed\":true,\"log\":", (long long)issue->time) &&
            !json_string(&body, start, n) && !pc5_buf_puts(&body, "}") &&
            !pc5_format(dir, sizeof(dir), "%s/pc5/full-logs", root) && !pc5_mkdirs(dir) &&
            !pc5_format(path, sizeof(path), "%s/%012lld-%s.json", dir, (long long)issue->time, issue->profile))
            rc = pc5_write_file(path, body.data, body.len);
    }
    pc5_buf_free(&public);
    pc5_buf_free(&body);
    free(log);
    return rc;
}

int pc5_play_send_dir(const char *root, const char *folder, const char *url, Pc5PlayPost post, void *context)
{
    char dir[PC5_PATH], path[PC5_PATH];
    DIR *d;
    struct dirent *entry;
    char **names = NULL;
    int count = 0, room = 0, sent = 0;
    if (pc5_format(dir, sizeof(dir), "%s/pc5/%s", root, folder) || !(d = opendir(dir))) return 0;
    while ((entry = readdir(d))) {
        if (!pc5_ends_with_ci(entry->d_name, ".json") || entry->d_name[0] == '.') continue;
        if (count == room) {
            char **more = realloc(names, (size_t)(room = room ? room * 2 : 8) * sizeof(char *));
            if (!more) break;
            names = more;
        }
        if (!(names[count] = strdup(entry->d_name))) break;
        count++;
    }
    closedir(d);
    if (count) qsort(names, (size_t)count, sizeof(char *), by_name);
    for (int i = 0; i < count; i++) {
        Pc5Buf body = { 0 };
        int status = 0;
        if (pc5_join(path, sizeof(path), dir, names[i]) || pc5_read_file(path, &body, 4u << 20)) {
            pc5_buf_free(&body);
            unlink(path);
            continue;
        }
        if (post(context, url, body.data, body.len, &status)) status = 0;
        pc5_buf_free(&body);
        if ((status >= 200 && status < 300) || (status >= 400 && status < 500 && status != 429)) {
            unlink(path);   /* taken, or refused for good (not wanted any more) */
            sent += status < 300;
        } else {
            break;
        }
    }
    free_names(names, count);
    return sent;
}

/* ---- the heartbeat ---- */

int pc5_ping_body(const char *root, int (*random)(void *data, size_t size), char *out, size_t size)
{
    char id[33];
    if (pc5_play_console_id(root, random, id)) return -1;
    return pc5_format(out, size, "{\"console\":\"%s\",\"pc5\":\"%s\"}", id, PC5_VERSION);
}

static struct {
    atomic_int running, stop;
    char root[PC5_PATH];
    int (*random)(void *data, size_t size);
    Pc5PlayPost post;
} ping;

static void *ping_worker(void *arg)
{
    (void)arg;
    while (!atomic_load(&ping.stop)) {
        char body[128];
        int status = 0;
        if (!pc5_ping_body(ping.root, ping.random, body, sizeof(body)))
            (void)ping.post(NULL, PC5_PING_URL, body, strlen(body), &status);
        for (int i = 0; i < PC5_PING_EVERY_S && !atomic_load(&ping.stop); i++) sleep(1);
    }
    atomic_store(&ping.running, 0);
    return NULL;
}

void pc5_ping_start(const char *root, int (*random)(void *data, size_t size), Pc5PlayPost post)
{
    pthread_t thread;
    if (!root || !root[0] || !post) return;
    atomic_store(&ping.stop, 0);
    if (atomic_exchange(&ping.running, 1)) return;   /* going on already */
    pc5_copy(ping.root, sizeof(ping.root), root);
    ping.random = random;
    ping.post = post;
    if (pc5_thread_start(&thread, ping_worker, NULL, 1)) atomic_store(&ping.running, 0);
}

void pc5_ping_stop(void)
{
    atomic_store(&ping.stop, 1);
}
