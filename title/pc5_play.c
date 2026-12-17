/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: how a game's session went, and the report about it (pc5_play.h). */
#include "pc5_play.h"
#include "pc5_identity.h"
#include "pc5_library.h"
#include "pc5_pe.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

int pc5_play_note(const char *root, const char *text, size_t length, const Pc5LogIssue *issue,
                  int (*random)(void *data, size_t size))
{
    Pc5PlayResult result;
    Pc5PlayGame game;
    Pc5Info info;
    Pc5Identity identity;
    Pc5Buf report = { 0 };
    char dir[PC5_PATH], path[PC5_PATH], exe[PC5_PATH], folder[PC5_PATH], **names;
    const char *prefix_name;
    size_t log_length = length > PC5_PLAY_LOG_BYTES ? PC5_PLAY_LOG_BYTES : length;
    char *log;
    int count, rc;

    if (pc5_play_read(text, length, issue, &result) || !result.tracked) return 1;
    memset(&game, 0, sizeof(game));
    if (pc5_play_console_id(root, random, game.console)) return -1;
    if (!pc5_info_read(root, issue->profile, &info)) {
        pc5_copy(game.title, sizeof(game.title), info.title);
        game.folder_bytes = info.bytes;
        game.folder_files = info.files;
    }
    prefix_name = strrchr(issue->prefix, '/');
    if (prefix_name && !pc5_identity_read(root, prefix_name + 1, &identity)) {
        game.steam_appid = identity.steam_appid;
        game.gog_id = identity.gog_id;
    }
    if (!pc5_play_exe_path(issue->prefix, issue->exe, exe, sizeof(exe))) {
        Pc5PeInfo pe;
        (void)pc5_play_exe_build(exe, &game.exe_size, game.exe_head);
        if (!pc5_pe_read(exe, &pe)) pc5_copy(game.product, sizeof(game.product), pe.product);
    }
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
