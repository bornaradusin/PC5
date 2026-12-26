/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: GOG: an installed game's goggame-<id>.info (the program it starts) and goggame-<id>.script
 * (its registry values, INI values and support files), as GOG Galaxy applies them. After Playden's
 * src/gog/info_file and src/gog/install_script (https://github.com/leolobato/playden-ps5, GPL 3.0
 * or later, Copyright Playden contributors), written again in C for PC5. */
#include "pc5_gog_base.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* The file name in dir that is name in any case (goggame-<id>.info), into out. */
static int find_ci(const char *dir, const char *name, char *out, size_t size)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = -1;
    if (!d) return -1;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, name)) {
            found = pc5_format(out, size, "%s/%s", dir, e->d_name);
            break;
        }
    closedir(d);
    return found;
}

static int read_json(const char *path, Pc5Buf *buf, Pc5Json *json)
{
    if (pc5_read_file(path, buf, 1 << 20) || pc5_buf_terminate(buf)) return -1;
    const char *text = (char *)buf->data;
    size_t len = buf->len;
    if (len >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) text += 3, len -= 3;
    return pc5_json_parse(json, text, len, 200000);
}

/* ---- the program it starts ---------------------------------------------------------------- */

int pc5_gog_primary_task(const char *game_dir, uint64_t product, char *path, size_t path_size, char *arguments,
                         size_t arguments_size, char *working, size_t working_size)
{
    char name[64], file[PC5_PATH];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int result = -1;
    path[0] = arguments[0] = working[0] = 0;
    snprintf(name, sizeof(name), "goggame-%llu.info", (unsigned long long)product);
    if (!product || find_ci(game_dir, name, file, sizeof(file)) || read_json(file, &buf, &json)) goto out;
    uint32_t tasks = pc5_json_get(&json, 0, "playTasks");
    int chosen = -1;
    for (int pass = 0; pass < 2 && chosen < 0; pass++)
        for (uint32_t i = 0; tasks && chosen < 0; i++) {
            uint32_t t = pc5_json_item(&json, tasks, i);
            char type[24], category[24], p[PC5_PATH], normal[PC5_PATH];
            if (!t) break;
            gog_json_str(&json, t, "type", type, sizeof(type));
            gog_json_str(&json, t, "category", category, sizeof(category));
            gog_json_str(&json, t, "path", p, sizeof(p));
            if (strcmp(type, "FileTask") || pc5_gog_path(p, normal, sizeof(normal))) continue;
            /* the primary task; a launcher gives way to the game task it hides */
            int primary = gog_json_true(&json, pc5_json_get(&json, t, "isPrimary"));
            int hidden_game = gog_json_true(&json, pc5_json_get(&json, t, "isHidden")) && !strcmp(category, "game");
            if (pass == 0 ? (primary && strcmp(category, "launcher")) || hidden_game : primary) {
                chosen = (int)i;
                pc5_copy(path, path_size, normal);
                gog_json_str(&json, t, "arguments", arguments, arguments_size);
                char w[PC5_PATH];
                gog_json_str(&json, t, "workingDir", w, sizeof(w));
                if (w[0] && pc5_gog_path(w, working, working_size)) working[0] = 0;
            }
        }
    for (char *c = arguments; *c; c++)
        if ((unsigned char)*c < 0x20) *c = ' ';
    result = chosen >= 0 ? 0 : -1;
out:
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

/* ---- INI files ----------------------------------------------------------------------------- */

static const char *trim(const char *s, const char *end, const char **out_end)
{
    while (s < end && (*s == ' ' || *s == '\t')) s++;
    while (end > s && (end[-1] == ' ' || end[-1] == '\t')) end--;
    *out_end = end;
    return s;
}

int pc5_gog_ini_set(const char *text, size_t length, const char *section, const char *key, const char *value,
                    Pc5Buf *out)
{
    const char *eol = memchr(text, '\r', length) ? "\r\n" : memchr(text, '\n', length) ? "\n" : "\r\n";
    const char *p = text, *end = text + length;
    const char *in_section = NULL, *last_line_end = NULL;
    out->len = 0;
    while (p <= end) {
        const char *line_end = memchr(p, '\n', (size_t)(end - p));
        const char *next = line_end ? line_end + 1 : end;
        if (!line_end) line_end = end;
        const char *content_end = line_end > p && line_end[-1] == '\r' ? line_end - 1 : line_end;
        const char *te, *t = trim(p, content_end, &te);
        if (t < te && *t == '[') {
            const char *close = memchr(t, ']', (size_t)(te - t));
            if (in_section) break;   /* past the section: insert at its end */
            if (close) {
                const char *ne, *n = trim(t + 1, close, &ne);
                if ((size_t)(ne - n) == strlen(section) && !strncasecmp(n, section, (size_t)(ne - n))) {
                    in_section = p;
                    last_line_end = next;
                }
            }
        } else if (in_section && t < te && *t != ';' && *t != '#') {
            const char *eq = memchr(t, '=', (size_t)(te - t));
            last_line_end = next;
            if (eq) {
                const char *ke, *k = trim(t, eq, &ke);
                if ((size_t)(ke - k) == strlen(key) && !strncasecmp(k, key, (size_t)(ke - k))) {
                    const char *ve, *v = trim(eq + 1, te, &ve);
                    if ((size_t)(ve - v) == strlen(value) && !strncmp(v, value, (size_t)(ve - v))) return 0;
                    /* the whole line replaced */
                    if (pc5_buf_put(out, text, (size_t)(p - text)) || pc5_buf_printf(out, "%s=%s", key, value) ||
                        pc5_buf_put(out, content_end, (size_t)(end - content_end)))
                        return -1;
                    return 1;
                }
            }
        }
        if (next >= end) break;
        p = next;
    }
    if (in_section) {
        /* after the section's last line that has something */
        size_t at = (size_t)(last_line_end - text);
        int needs_eol = at > 0 && text[at - 1] != '\n';
        if (pc5_buf_put(out, text, at) || (needs_eol && pc5_buf_puts(out, eol)) ||
            pc5_buf_printf(out, "%s=%s%s", key, value, eol) || pc5_buf_put(out, text + at, length - at))
            return -1;
        return 1;
    }
    /* a new section at the end */
    if (pc5_buf_put(out, text, length)) return -1;
    if (length && text[length - 1] != '\n' && pc5_buf_puts(out, eol)) return -1;
    int blank = length >= 2 && text[length - 1] == '\n' && (text[length - 2] == '\n' ||
                (length >= 3 && text[length - 2] == '\r' && text[length - 3] == '\n'));
    if (length && !blank && pc5_buf_puts(out, eol)) return -1;
    if (pc5_buf_printf(out, "[%s]%s%s=%s%s", section, eol, key, value, eol)) return -1;
    return 1;
}

/* ---- an install script --------------------------------------------------------------------- */

typedef struct Script {
    const char *root, *prefix, *game_dir, *windows_dir;
    uint64_t product;
    char language[24];
    int first;
    int changes, failures;
} Script;

/* {app}, {supportDir} and {productID} put in; a location (folder: the game's own allowed). */
static int locate(const Script *s, const char *raw, char *out, size_t size)
{
    char rest[PC5_PATH], normal[PC5_PATH], base[PC5_PATH];
    const char *after;
    if (!strncmp(raw, "{app}", 5)) {
        after = raw + 5;
        pc5_copy(base, sizeof(base), s->game_dir);
    } else if (!strncmp(raw, "{supportDir}", 12)) {
        after = raw + 12;
        snprintf(base, sizeof(base), "%s/" GOG_META_DIR "/support/%llu", s->game_dir, (unsigned long long)s->product);
    } else {
        return -1;
    }
    if (*after && *after != '\\' && *after != '/') return -1;
    size_t at = 0;
    for (const char *p = after; *p && at + 24 < sizeof(rest); p++) {
        if (!strncmp(p, "{productID}", 11)) {
            at += (size_t)snprintf(rest + at, sizeof(rest) - at, "%llu", (unsigned long long)s->product);
            p += 10;
        } else {
            rest[at++] = *p;
        }
    }
    rest[at] = 0;
    if (strchr(rest, '{') || strchr(rest, '}')) return -1;
    while (at && (rest[at - 1] == '\\' || rest[at - 1] == '/')) rest[--at] = 0;
    const char *r = rest;
    while (*r == '\\' || *r == '/') r++;
    if (!*r) return pc5_format(out, size, "%s", base);
    if (pc5_gog_path(r, normal, sizeof(normal))) return -1;
    return pc5_format(out, size, "%s/%s", base, normal);
}

/* A value with {productID} and {app} (the game's folder as Windows sees it); -1 for a leftover token. */
static int expand(const Script *s, const char *raw, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = raw; *p; p++) {
        const char *put = NULL;
        char id[24];
        if (!strncmp(p, "{productID}", 11)) {
            snprintf(id, sizeof(id), "%llu", (unsigned long long)s->product);
            put = id;
            p += 10;
        } else if (!strncmp(p, "{app}", 5)) {
            put = s->windows_dir;
            p += 4;
        }
        if (put) {
            size_t n = strlen(put);
            if (at + n >= size) return -1;
            memcpy(out + at, put, n);
            at += n;
            continue;
        }
        if (*p == '{' || *p == '}' || (unsigned char)*p < 0x20) return -1;
        if (at + 1 >= size) return -1;
        out[at++] = *p;
    }
    out[at] = 0;
    return 0;
}

static int lang_matches(const Script *s, const Pc5Json *json, uint32_t langs)
{
    if (!langs || !json->tokens[langs].children) return 1;
    for (uint32_t i = 0;; i++) {
        uint32_t t = pc5_json_item(json, langs, i);
        char code[32];
        if (!t) return 0;
        if (pc5_json_text(json, t, code, sizeof(code))) continue;
        if (!strcmp(code, "*") || !strcasecmp(code, s->language)) return 1;
        /* a deprecated code of the same language ("en" for "en-US") */
        size_t n = strlen(code);
        if (n >= 2 && !strncasecmp(code, s->language, n) && s->language[n] == '-') return 1;
    }
}

/* .reg text: \ and " escaped. */
static int reg_escape(const char *text, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = text; *p; p++) {
        if ((*p == '\\' || *p == '"') && at + 2 < size) out[at++] = '\\';
        if (at + 1 >= size) return -1;
        out[at++] = *p;
    }
    out[at] = 0;
    return 0;
}

static int append_once(const char *file, const char *block)
{
    Pc5Buf buf = { 0 };
    if (pc5_read_file(file, &buf, 256u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return -1;
    }
    int held = strstr((char *)buf.data, block) != NULL;
    pc5_buf_free(&buf);
    if (held) return 0;
    FILE *f = fopen(file, "a");
    if (!f) return -1;
    int failed = fputs(block, f) < 0;
    if (fclose(f)) failed = 1;
    return failed ? -1 : 1;
}

static void set_registry(Script *s, const Pc5Json *json, uint32_t args)
{
    char root[48], subkey[1100], key[1100], name[300], type[24], data[2048], value[2048], ekey[2300], ename[700],
        edata[4200], block[8000], file[PC5_PATH];
    gog_json_str(json, args, "root", root, sizeof(root));
    gog_json_str(json, args, "subkey", subkey, sizeof(subkey));
    gog_json_str(json, args, "valueName", name, sizeof(name));
    gog_json_str(json, args, "valueType", type, sizeof(type));
    int hklm = !strcasecmp(root, "HKEY_LOCAL_MACHINE"), hkcu = !strcasecmp(root, "HKEY_CURRENT_USER");
    if ((!hklm && !hkcu) || !type[0]) return;
    if (expand(s, subkey, key, sizeof(key))) return;
    /* '/' as '\', no doubled, leading or trailing '\' */
    size_t at = 0;
    for (const char *p = key; *p; p++) {
        char c = *p == '/' ? '\\' : *p;
        if (c == '\\' && (!at || key[at - 1] == '\\')) continue;
        key[at++] = c;
    }
    while (at && key[at - 1] == '\\') at--;
    key[at] = 0;
    if (!key[0] || expand(s, name, value, sizeof(value)) || strchr(value, '\\') || strchr(value, '"')) return;
    pc5_copy(name, sizeof(name), value);
    uint32_t data_token = pc5_json_get(json, args, "valueData");
    if (!strcasecmp(type, "string")) {
        if (!data_token || pc5_json_text(json, data_token, data, sizeof(data)) || expand(s, data, value, sizeof(value)) ||
            reg_escape(value, edata, sizeof(edata)))
            return;
    } else if (!strcasecmp(type, "dword")) {
        char *e;
        if (!data_token || pc5_json_text(json, data_token, data, sizeof(data))) return;
        unsigned long long v = !strncasecmp(data, "0x", 2) ? strtoull(data + 2, &e, 16) : strtoull(data, &e, 10);
        if (*e || v > 0xffffffffull) return;
        snprintf(edata, sizeof(edata), "%08llx", v);
    } else {
        return;   /* other types aren't written */
    }
    for (const char *p = key; *p; p++)
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) return;
    if (reg_escape(key, ekey, sizeof(ekey)) || reg_escape(name, ename, sizeof(ename))) return;
    /* HKLM's Software in both views (64-bit Windows keeps 32-bit programs' under Wow6432Node) */
    for (int view = 0; view < (hklm && !strncasecmp(key, "Software\\", 9) ? 2 : 1); view++) {
        char viewed[2400];
        if (view) snprintf(viewed, sizeof(viewed), "Software\\\\Wow6432Node\\\\%s", ekey + 10);
        else pc5_copy(viewed, sizeof(viewed), ekey);
        if (pc5_format(block, sizeof(block), "\n[%s]\n%s%s%s=%s%s%s\n", viewed, name[0] ? "\"" : "@", ename,
                       name[0] ? "\"" : "", !strcasecmp(type, "dword") ? "dword:" : "\"", edata,
                       !strcasecmp(type, "dword") ? "" : "\"") ||
            pc5_format(file, sizeof(file), "%s/prefixes/%s/%s", s->root, s->prefix, hklm ? "system.reg" : "user.reg"))
            return;
        int r = append_once(file, block);
        if (r > 0) s->changes++;
        if (r < 0) s->failures++;
    }
}

static void set_ini(Script *s, const Pc5Json *json, uint32_t args)
{
    char raw[PC5_PATH], path[PC5_PATH], section[256], key[256], data[2048], value[2048];
    gog_json_str(json, args, "filename", raw, sizeof(raw));
    gog_json_str(json, args, "section", section, sizeof(section));
    gog_json_str(json, args, "keyName", key, sizeof(key));
    gog_json_str(json, args, "keyValue", data, sizeof(data));
    if (locate(s, raw, path, sizeof(path)) || !key[0] || strchr(key, '=') || strchr(section, ']') ||
        expand(s, data, value, sizeof(value)))
        return;
    for (const char *p = section; *p; p++)
        if ((unsigned char)*p < 0x20) return;
    Pc5Buf text = { 0 }, out = { 0 };
    pc5_read_file(path, &text, 1 << 20);
    int r = pc5_gog_ini_set((char *)text.data ? (char *)text.data : "", text.len, section, key, value, &out);
    if (r > 0 && !gog_write_whole(path, out.data, out.len)) s->changes++;
    else if (r < 0) s->failures++;
    pc5_buf_free(&text);
    pc5_buf_free(&out);
}

/* Copies the folder from into to, its files only (a file there kept unless overwrite). */
static int copy_tree(const char *from, const char *to, int overwrite, int depth)
{
    DIR *d;
    struct dirent *e;
    int copied = 0;
    if (depth > 32 || !(d = opendir(from))) return 0;
    pc5_mkdirs(to);
    while ((e = readdir(d))) {
        char a[PC5_PATH], b[PC5_PATH];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (pc5_format(a, sizeof(a), "%s/%s", from, e->d_name) || pc5_format(b, sizeof(b), "%s/%s", to, e->d_name) ||
            lstat(a, &st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            copied += copy_tree(a, b, overwrite, depth + 1);
        } else if (S_ISREG(st.st_mode) && (overwrite || !pc5_exists(b))) {
            Pc5Buf buf = { 0 };
            if (!pc5_read_file(a, &buf, 1u << 30) && !gog_write_whole(b, buf.data, buf.len)) copied++;
            pc5_buf_free(&buf);
        }
    }
    closedir(d);
    return copied;
}

static void support_data(Script *s, const Pc5Json *json, uint32_t args)
{
    char type[24], raw_target[PC5_PATH], raw_source[PC5_PATH], target[PC5_PATH], source[PC5_PATH];
    gog_json_str(json, args, "type", type, sizeof(type));
    gog_json_str(json, args, "target", raw_target, sizeof(raw_target));
    gog_json_str(json, args, "source", raw_source, sizeof(raw_source));
    if (strcmp(type, "folder") || locate(s, raw_target, target, sizeof(target))) return;
    if (!raw_source[0]) {
        if (!pc5_mkdirs(target)) s->changes++;
        return;
    }
    if (!s->first || locate(s, raw_source, source, sizeof(source)) || !strncmp(target, source, strlen(source))) return;
    s->changes += copy_tree(source, target, gog_json_true(json, pc5_json_get(json, args, "overwrite")), 0);
}

static void run_script(Script *s)
{
    char name[64], file[PC5_PATH];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    snprintf(name, sizeof(name), "goggame-%llu.script", (unsigned long long)s->product);
    if (find_ci(s->game_dir, name, file, sizeof(file)) || read_json(file, &buf, &json)) goto out;
    uint32_t actions = pc5_json_get(&json, 0, "actions");
    for (uint32_t i = 0; actions && i < 1024; i++) {
        uint32_t a = pc5_json_item(&json, actions, i);
        char action[32];
        if (!a) break;
        if (json.tokens[a].type != PC5_JSON_OBJECT || !lang_matches(s, &json, pc5_json_get(&json, a, "languages"))) continue;
        uint32_t install = pc5_json_get(&json, a, "install");
        gog_json_str(&json, install, "action", action, sizeof(action));
        uint32_t args = pc5_json_get(&json, install, "arguments");
        if (!args || json.tokens[args].type != PC5_JSON_OBJECT) continue;
        if (!strcmp(action, "setRegistry")) set_registry(s, &json, args);
        else if (!strcmp(action, "setIni")) set_ini(s, &json, args);
        else if (!strcmp(action, "supportData")) support_data(s, &json, args);
    }
out:
    pc5_buf_free(&buf);
    pc5_json_free(&json);
}

/* GOG's install key for one id, in both registry views: its folder as Windows sees it (path,
 * workingDir), its id and, from goggame-<id>.info in dir when there is one, its name. The number of
 * values written, or -1. */
static int write_key(const char *file, const char *dir, uint64_t id, const char *windows_dir)
{
    char info[64], info_path[PC5_PATH], game_name[200] = "", ename[420] = "", epath[2 * PC5_PATH];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int written = 0, failed = 0;
    snprintf(info, sizeof(info), "goggame-%llu.info", (unsigned long long)id);
    if (!find_ci(dir, info, info_path, sizeof(info_path)) && !read_json(info_path, &buf, &json))
        if (pc5_json_text(&json, pc5_json_get(&json, 0, "name"), game_name, sizeof(game_name))) game_name[0] = 0;
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    for (const char *p = game_name; *p; p++)
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) {
            game_name[0] = 0;
            break;
        }
    int plain = 1;
    for (const char *p = windows_dir; *p; p++) plain &= (unsigned char)*p >= 0x20 && (unsigned char)*p <= 0x7e;
    if (!plain || reg_escape(windows_dir, epath, sizeof(epath)) || reg_escape(game_name, ename, sizeof(ename))) return 0;
    for (int view = 0; view < 2; view++) {
        char block[3 * PC5_PATH + 800];
        if (pc5_format(block, sizeof(block),
                       "\n[Software\\\\%sGOG.com\\\\Games\\\\%llu]\n\"path\"=\"%s\"\n\"workingDir\"=\"%s\"\n"
                       "\"gameID\"=\"%llu\"\n%s%s%s",
                       view ? "Wow6432Node\\\\" : "", (unsigned long long)id, epath, epath, (unsigned long long)id,
                       ename[0] ? "\"gameName\"=\"" : "", ename, ename[0] ? "\"\n" : "")) {
            failed = 1;
            continue;
        }
        int r = append_once(file, block);
        if (r < 0) failed = 1;
        if (r > 0) written++;
    }
    return failed ? -1 : written;
}

enum { GOG_IDS_MAX = 8, GOG_EXE_MAX = 16u << 20 };

static int add_id(uint64_t *ids, int *count, uint64_t id)
{
    for (int i = 0; i < *count; i++)
        if (ids[i] == id) return 0;
    if (*count >= GOG_IDS_MAX) return 0;
    ids[(*count)++] = id;
    return 1;
}

/* What the last pc5_gog_folder_registry found, for the game's log: its own ids, the ids its programs
 * name and how many programs it read (pc5_gog_folder_registry_found). */
static struct {
    uint64_t own[GOG_IDS_MAX], named[GOG_IDS_MAX];
    int own_count, named_count, programs, too_big;
} found;

/* The letters of word, in any case, at data[at] in characters of width bytes; the place after them
 * or 0. */
static size_t match_word(const unsigned char *data, size_t len, size_t at, size_t width, const char *word)
{
    for (; *word; word++, at += width) {
        if (at + width > len || tolower(data[at]) != *word || (width == 2 && data[at + 1])) return 0;
    }
    return at;
}

/* One or two of \ and /, a registry path's separator as a program spells it (Qt's QSettings takes
 * either; a path in a text file doubles the backslash); the place after it or 0. */
static size_t match_separator(const unsigned char *data, size_t len, size_t at, size_t width)
{
    size_t n = 0;
    while (n < 2 && at + width <= len && (data[at] == '\\' || data[at] == '/') && (width == 1 || !data[at + 1]))
        at += width, n++;
    return n ? at : 0;
}

/* The GOG ids a program names as GOG.com\Games\<id> (or GOG.com/Games/<id>), in ASCII or UTF-16
 * and in any case: the install key it reads. A launcher shared between games (each Sam & Max
 * season's reads the first season's key, #994) reads a key no goggame file in its own folder names. */
static void exe_ids(const char *path, uint64_t *ids, int *count)
{
    Pc5Buf buf = { 0 };
    if (pc5_read_file(path, &buf, GOG_EXE_MAX)) {
        pc5_buf_free(&buf);
        return;
    }
    found.programs++;
    const unsigned char *data = buf.data;
    for (size_t width = 1; width <= 2; width++)
        for (size_t at = 0; at + width <= buf.len; at++) {
            if (tolower(data[at]) != 'g') continue;
            size_t c = match_word(data, buf.len, at, width, "gog.com");
            if (c) c = match_separator(data, buf.len, c, width);
            if (c) c = match_word(data, buf.len, c, width, "games");
            if (c) c = match_separator(data, buf.len, c, width);
            if (!c) continue;
            uint64_t id = 0;
            size_t digits = 0;
            for (; c + width <= buf.len && isdigit(data[c]) && (width == 1 || !data[c + 1]) && digits < 19; c += width, digits++)
                id = id * 10 + (uint64_t)(data[c] - '0');
            if (digits >= 5 && id) {
                add_id(ids, count, id);
                add_id(found.named, &found.named_count, id);
            }
        }
    pc5_buf_free(&buf);
}

static int has_suffix(const char *name, const char *suffix)
{
    size_t n = strlen(name), s = strlen(suffix);
    return n > s && !strcasecmp(name + n - s, suffix);
}

/* One folder, and one folder down: GOG's install key for each goggame-<id>.* file's id (kept in
 * own), or with programs set, for each id the folder's programs name (exe_ids) that no goggame file
 * does, with the folder they're in. */
static int folder_registry(const char *file, const char *dir, const char *windows_dir, int depth, int programs,
                           uint64_t *own, int *own_count)
{
    DIR *d = opendir(dir);
    struct dirent *entry;
    uint64_t named[GOG_IDS_MAX];
    int named_count = 0, written = 0, failed = 0;
    if (!d) return 0;
    while ((entry = readdir(d))) {
        const char *name = entry->d_name;
        char path[PC5_PATH], windows[PC5_PATH];
        struct stat st;
        if (name[0] == '.' || pc5_join(path, sizeof(path), dir, name) || stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth == 0 && !pc5_format(windows, sizeof(windows), "%s\\%s", windows_dir, name)) {
                int r = folder_registry(file, path, windows, 1, programs, own, own_count);
                if (r < 0) failed = 1;
                else written += r;
            }
            continue;
        }
        if (programs) {
            if (S_ISREG(st.st_mode) && has_suffix(name, ".exe")) {
                if (st.st_size <= (off_t)GOG_EXE_MAX) exe_ids(path, named, &named_count);
                else found.too_big++;
            }
            continue;
        }
        if (strncasecmp(name, "goggame-", 8)) continue;
        char *end;
        uint64_t id = strtoull(name + 8, &end, 10);
        if (!id || end == name + 8 || *end != '.' || !add_id(own, own_count, id)) continue;
        int r = write_key(file, dir, id, windows_dir);
        if (r < 0) failed = 1;
        else written += r;
    }
    closedir(d);
    for (int i = 0; i < named_count; i++) {
        int theirs = 0;
        for (int j = 0; j < *own_count; j++) theirs |= own[j] == named[i];
        if (theirs) continue;
        int r = write_key(file, dir, named[i], windows_dir);
        if (r < 0) failed = 1;
        else written += r;
    }
    return failed ? -1 : written;
}

int pc5_gog_folder_registry(const char *root, const char *prefix, const char *game_dir, const char *windows_dir)
{
    char file[PC5_PATH];
    uint64_t own[GOG_IDS_MAX];
    int own_count = 0;
    memset(&found, 0, sizeof(found));
    if (pc5_format(file, sizeof(file), "%s/prefixes/%s/system.reg", root, prefix) || !pc5_is_file(file)) return 0;
    int written = folder_registry(file, game_dir, windows_dir, 0, 0, own, &own_count);
    memcpy(found.own, own, sizeof(own[0]) * (size_t)own_count);
    found.own_count = own_count;
    if (!own_count) return written;
    /* The game is from GOG: the keys its programs read too, other than its own. */
    int named = folder_registry(file, game_dir, windows_dir, 0, 1, own, &own_count);
    return written < 0 || named < 0 ? -1 : written + named;
}

static void list_ids(char *out, size_t size, const uint64_t *ids, int count)
{
    size_t n = 0;
    out[0] = 0;
    for (int i = 0; i < count && n < size; i++) {
        int w = snprintf(out + n, size - n, "%s%llu", i ? "," : "", (unsigned long long)ids[i]);
        if (w < 0) break;
        n += (size_t)w;
    }
    if (!count) snprintf(out, size, "none");
}

const char *pc5_gog_folder_registry_found(char *out, size_t size)
{
    char own[200], named[200];
    if (!size) return out;
    out[0] = 0;
    if (!found.own_count) return out;
    list_ids(own, sizeof(own), found.own, found.own_count);
    list_ids(named, sizeof(named), found.named, found.named_count);
    snprintf(out, size, "own %s; named by its programs %s (%d programs read, %d too big to read)", own, named,
             found.programs, found.too_big);
    return out;
}

int pc5_gog_before_play(const char *root, const char *prefix, const char *game_dir, const char *windows_dir)
{
    char path[PC5_PATH], products[512], language[24], marker[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (!pc5_gog_installed_product(game_dir)) return 0;
    if (pc5_format(path, sizeof(path), "%s/" GOG_META_DIR "/record.txt", game_dir) || pc5_read_file(path, &buf, 65536) ||
        pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return -1;
    }
    products[0] = language[0] = 0;
    for (char *line = (char *)buf.data; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        if (!strncmp(line, "products\t", 9)) pc5_copy(products, sizeof(products), line + 9);
        if (!strncmp(line, "language\t", 9)) pc5_copy(language, sizeof(language), line + 9);
        line = end;
    }
    pc5_buf_free(&buf);
    Script s;
    memset(&s, 0, sizeof(s));
    s.root = root;
    s.prefix = prefix;
    s.game_dir = game_dir;
    s.windows_dir = windows_dir;
    pc5_copy(s.language, sizeof(s.language), language[0] ? language : "en-US");
    s.first = !pc5_format(marker, sizeof(marker), "%s/" GOG_META_DIR "/scripts-run", game_dir) && !pc5_exists(marker);
    for (char *p = products; *p;) {
        char *comma = strchr(p, ',');
        if (comma) *comma = 0;
        s.product = gog_id(p);
        if (s.product) run_script(&s);
        if (!comma) break;
        p = comma + 1;
    }
    if (s.first && !s.failures) pc5_write_file(marker, "1\n", 2);
    if (s.changes || s.failures) gog_say("PC5 GOG install scripts: %d changes, %d failed", s.changes, s.failures);
    return s.failures ? -1 : s.changes;
}
