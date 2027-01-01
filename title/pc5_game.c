/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5 in a game's process (pc5_game.h). */
#include "pc5_game.h"
#include "pc5_logs.h"
#include "pc5_cab.h"
#include "pc5_msi.h"
#include "pc5_i18n.h"
#include "pc5_controls.h"
#include "pc5_library.h"
#include "pc5_gog.h"
#include "pc5_pe.h"
#include "pc5_play.h"
#include "pw_pc5_hud.h"

#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef PW_PC5
#include "pc5_identity.h"
#include "pc5_net.h"
#include "pc5_steam_store.h"
#include "pc5_steam_online.h"
void pc5_net_ps5_init(const char *app, void (*log)(const char *line));
#ifdef PW_PC5
static int game_ping_post(void *context, const char *url, const void *body, size_t size, int *status)
{
    Pc5Buf answer = { 0 };
    int rc;
    (void)context;
    rc = pc5_net_request(NULL, "POST", url, "application/json", body, size, &answer, 4096, status, NULL, NULL, 0);
    pc5_buf_free(&answer);
    return rc;
}
#endif
static void *game_ws_open(const char *url, char *error, size_t size) { return pc5_ws_open(url, error, size); }
static int game_ws_send(void *ws, const void *data, size_t size) { return pc5_ws_send((Pc5Ws *)ws, data, size); }
static int game_ws_recv(void *ws, Pc5Buf *out, size_t cap, int timeout_ms) { return pc5_ws_recv((Pc5Ws *)ws, out, cap, timeout_ms); }
static void game_ws_close(void *ws) { pc5_ws_close((Pc5Ws *)ws); }

static uint32_t read_steam_appid_file(const char *path)
{
    Pc5Buf b = { 0 };
    uint32_t id = 0;
    if (!pc5_read_file(path, &b, 64) && !pc5_buf_terminate(&b))
        id = (uint32_t)strtoul((const char *)b.data, NULL, 10);
    pc5_buf_free(&b);
    return id;
}
#endif

enum { LIGHT_EVERY_MS = 100 };

static void say(Pc5GameSession *game, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void say(Pc5GameSession *game, const char *format, ...)
{
    char line[300];
    va_list args;
    if (!game->ops.log) return;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    game->ops.log(line);
}

/* A colour at a light bar's brightness: its strongest channel to 230. */
static uint32_t bright(uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255, hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
    if (hi < 8) return 0;
    return (r * 230 / hi) << 16 | (g * 230 / hi) << 8 | (b * 230 / hi);
}

/* The tint in the cover file's header ("PC5D" or "PC5C", width, height, tint). */
static uint32_t cover_tint(const char *root, const char *prefix)
{
    char path[PC5_PATH];
    uint8_t head[16];
    int fd;

    if (!prefix[0] || pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/cover.bin", root, prefix) ||
        (fd = open(path, O_RDONLY)) < 0)
        return 0;
    int got = (int)read(fd, head, sizeof(head));
    close(fd);
    if (got != 16 || memcmp(head, "PC5", 3)) return 0;
    return ((uint32_t)head[12] | (uint32_t)head[13] << 8 | (uint32_t)head[14] << 16) & 0xffffffu;
}

/* 1 when the file holds needle, 0 when not, -1 when it can't be read. */
static int file_holds(const char *path, const char *needle)
{
    static char buffer[65536 + 64];   /* once, at a game's start */
    size_t length = strlen(needle), kept = 0, got;
    int found = 0;
    FILE *file;

    if (!length || length > 64 || !(file = fopen(path, "rb"))) return -1;
    while (!found && (got = fread(buffer + kept, 1, 65536, file)) > 0) {
        size_t total = kept + got;
        for (size_t at = 0; !found && at + length <= total; at++)
            found = buffer[at] == needle[0] && !memcmp(buffer + at, needle, length);
        /* The needle may span two reads: keep the tail. */
        kept = total < length - 1 ? total : length - 1;
        memmove(buffer, buffer + total - kept, kept);
    }
    int failed = ferror(file);
    fclose(file);
    return failed ? -1 : found;
}

int pc5_prefix_media(const char *root, const char *prefix, const char *app)
{
    char system[PC5_PATH], media[PC5_PATH], chunk[16384];
    FILE *in, *out;
    size_t got;
    int ok = 1;

    if (!prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(system, sizeof(system), "%s/prefix/system.reg", root)
            : pc5_format(system, sizeof(system), "%s/prefixes/%s/system.reg", root, prefix))
        return -1;
    int held = file_holds(system, "winegstreamer.dll");
    if (held) return held > 0 ? 0 : -1;
    if (pc5_format(media, sizeof(media), "%s/pc5/prefix-media.reg", app) || !(in = fopen(media, "rb")))
        return -1;
    if (!(out = fopen(system, "ab"))) {
        fclose(in);
        return -1;
    }
    while (ok && (got = fread(chunk, 1, sizeof(chunk), in)) > 0)
        ok = fwrite(chunk, 1, got, out) == got;
    ok = ok && !ferror(in);
    fclose(in);
    ok = !fclose(out) && ok;
    return ok ? 1 : -1;
}

/* The first line of a small text file, or "" when there is none. */
static void first_line(const char *path, char *out, size_t size)
{
    Pc5Buf text = { 0 };
    out[0] = 0;
    if (pc5_read_file(path, &text, 4096) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return;
    }
    char *end = strchr((char *)text.data, '\n');
    if (end) *end = 0;
    pc5_copy(out, size, (char *)text.data);
    pc5_buf_free(&text);
}

/* A copy of from at to, in chunks (a title's heap is small): 0, or -1. */
static int copy_file(const char *from, const char *to)
{
    static char chunk[65536];   /* once, at a game's start */
    FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
    size_t got;
    int ok = in && out;

    while (ok && (got = fread(chunk, 1, sizeof(chunk), in)) > 0)
        ok = fwrite(chunk, 1, got, out) == got;
    ok = ok && in && !ferror(in);
    if (in) fclose(in);
    if (out) ok = !fclose(out) && ok;
    return ok ? 0 : -1;
}

static int is_wine_builtin_dll(const char *path)
{
    unsigned char head[256];
    FILE *in = fopen(path, "rb");
    if (!in) return 0;
    size_t got = fread(head, 1, sizeof(head), in);
    fclose(in);
    if (got < 64 || head[0] != 'M' || head[1] != 'Z') return 0;
    static const char tag[] = "Wine builtin DLL";
    size_t tag_len = sizeof(tag) - 1;
    for (size_t i = 0; i + tag_len <= got; i++)
        if (!memcmp(head + i, tag, tag_len)) return 1;
    return 0;
}

static void prune_stale_wine_builtins(const char *root, const char *prefix, const char *app)
{
    static const struct { const char *folder, *pe_dir; } dirs[] = {
        { "system32", "x86_64-windows" },
        { "syswow64", "i386-windows" },
    };
    for (size_t i = 0; i < 2; i++) {
        char sysdir[PC5_PATH];
        if (pc5_format(sysdir, sizeof(sysdir), "%s/prefixes/%s/drive_c/windows/%s", root, prefix, dirs[i].folder))
            continue;
        DIR *d = opendir(sysdir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!pc5_ends_with_ci(e->d_name, ".dll")) continue;
            char lower[256];
            size_t len = strlen(e->d_name);
            if (len >= sizeof(lower)) continue;
            for (size_t k = 0; k <= len; k++) {
                char c = e->d_name[k];
                lower[k] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
            }
            char own[PC5_PATH], tpl[PC5_PATH], full[PC5_PATH];
            if (pc5_format(own, sizeof(own), "%s/win/wine/lib/wine/%s/%s", app, dirs[i].pe_dir, lower) ||
                pc5_format(tpl, sizeof(tpl), "%s/pc5/prefix/drive_c/windows/%s/%s", app, dirs[i].folder, e->d_name) ||
                pc5_format(full, sizeof(full), "%s/%s", sysdir, e->d_name))
                continue;
            if (!pc5_is_file(own) || pc5_is_file(tpl)) continue;
            if (is_wine_builtin_dll(full)) unlink(full);
        }
        closedir(d);
    }
}

int pc5_prefix_system(const char *root, const char *prefix, const char *app)
{
    char note[PC5_PATH], has[64], list[PC5_PATH];
    Pc5Buf text = { 0 };
    int copied = 0, failed = 0;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default") || !app || !app[0]) return 0;
    if (pc5_format(note, sizeof(note), "%s/prefixes/%s/pc5/template.txt", root, prefix) ||
        pc5_format(list, sizeof(list), "%s/pc5/prefix.list", app))
        return -1;
    first_line(note, has, sizeof(has));
    if (!strcmp(has, PC5_VERSION)) return 0;
    if (!pc5_is_file(list)) return 0;   /* an app without its template's list */
    if (pc5_read_file(list, &text, 16u << 20) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return -1;
    }
    for (char *line = (char *)text.data, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char from[PC5_PATH], to[PC5_PATH], part[PC5_PATH];
        if ((strncmp(line, "drive_c/windows/system32/", 25) && strncmp(line, "drive_c/windows/syswow64/", 25)) ||
            strchr(line + 25, '/') || !pc5_ends_with_ci(line, ".dll"))
            continue;
        if (pc5_format(from, sizeof(from), "%s/pc5/prefix/%s", app, line) ||
            pc5_format(to, sizeof(to), "%s/prefixes/%s/%s", root, prefix, line) ||
            pc5_format(part, sizeof(part), "%s.pc5-part", to)) {
            failed = 1;
            continue;
        }
        if (pc5_exists(to) && !(is_wine_builtin_dll(from) && is_wine_builtin_dll(to))) continue;
        char *slash = strrchr(to, '/');
        *slash = 0;
        int folder_made = !pc5_mkdirs(to);
        *slash = '/';
        /* Written beside and renamed into place: a cut-short copy leaves nothing half there. */
        if (!folder_made || copy_file(from, part) || rename(part, to)) {
            unlink(part);
            failed = 1;
            continue;
        }
        copied++;
    }
    pc5_buf_free(&text);
    if (failed) return -1;
    prune_stale_wine_builtins(root, prefix, app);
    char folder[PC5_PATH], line[64];
    snprintf(line, sizeof(line), "%s\n", PC5_VERSION);
    if (pc5_format(folder, sizeof(folder), "%s/prefixes/%s/pc5", root, prefix) || pc5_mkdirs(folder) ||
        pc5_write_file(note, line, strlen(line)))
        return -1;
    return copied;
}

int pc5_prefix_dxvk(const char *root, const char *prefix, const char *app)
{
    static const char *const dlls[] = { "d3d8.dll", "d3d9.dll", "d3d10core.dll", "d3d11.dll", "dxgi.dll",
                                        "d3d12.dll", "d3d12core.dll" };   /* and VKD3D-Proton's */
    static const char *const folders[] = { "system32", "syswow64" };
    char wanted[128], has[128], note[PC5_PATH];

    if (!prefix || !prefix[0] || !strcmp(prefix, "default") || !app || !app[0]) return 0;
    if (pc5_format(note, sizeof(note), "%s/pc5/dxvk.txt", app)) return -1;
    first_line(note, wanted, sizeof(wanted));
    if (!wanted[0]) return 0;   /* an app that doesn't name its DXVK */
    if (pc5_format(note, sizeof(note), "%s/prefixes/%s/pc5/dxvk.txt", root, prefix)) return -1;
    first_line(note, has, sizeof(has));
    if (!strcmp(has, wanted)) return 0;
    for (size_t f = 0; f < 2; f++) {
        for (size_t d = 0; d < sizeof(dlls) / sizeof(dlls[0]); d++) {
            char from[PC5_PATH], to[PC5_PATH], part[PC5_PATH];
            if (pc5_format(from, sizeof(from), "%s/pc5/prefix/drive_c/windows/%s/%s", app, folders[f], dlls[d]) ||
                pc5_format(to, sizeof(to), "%s/prefixes/%s/drive_c/windows/%s/%s", root, prefix, folders[f], dlls[d]) ||
                pc5_format(part, sizeof(part), "%s.pc5-part", to))
                return -1;
            if (!pc5_is_file(to)) continue;   /* a Windows without this one: nothing to replace */
            /* Written beside the old one and renamed over it: a cut-short copy leaves the old DLL. */
            if (copy_file(from, part) || rename(part, to)) {
                unlink(part);
                return -1;
            }
        }
    }
    char text[160], folder[PC5_PATH];
    snprintf(text, sizeof(text), "%s\n", wanted);
    if (pc5_format(folder, sizeof(folder), "%s/prefixes/%s/pc5", root, prefix) || pc5_mkdirs(folder)) return -1;
    return pc5_write_file(note, text, strlen(text)) ? -1 : 1;
}

/* text appended to the file at path: 0, or -1 */
static int append_text(const char *path, const char *text)
{
    FILE *out = fopen(path, "ab");
    int ok = out && fwrite(text, 1, strlen(text), out) == strlen(text);
    if (out) ok = !fclose(out) && ok;
    return ok ? 0 : -1;
}

/* 1 when stem (lower case, without .dll) is a Microsoft DirectX helper DLL that Wine's
 * builtin version lacks parts of (same families as pc5_library.c's own_dll). */
static int dx9_runtime_dll(const char *stem)
{
    static const char *const families[] = { "d3dcompiler_", "d3dx9_", "d3dx10_", "d3dx11_" };
    for (size_t i = 0; i < sizeof(families) / sizeof(families[0]); i++) {
        size_t n = strlen(families[i]);
        if (!strncmp(stem, families[i], n) && stem[n] >= '0' && stem[n] <= '9') return 1;
    }
    return 0;
}

/* 1 when stem (lower case, without .dll) is Microsoft's XACT or XAudio2 2.0 to 2.7: taken
 * from DirectX's cabinets with the helper DLLs, but given only to a game whose sound needs
 * Microsoft's own (pc5_prefix_xact); Wine's plays every other game's. */
static int xact_dll(const char *stem)
{
    if (!strncmp(stem, "xactengine", 10))
        return (stem[10] == '2' || stem[10] == '3') && stem[11] == '_' && stem[12] >= '0' && stem[12] <= '9';
    return !strncmp(stem, "xaudio2_", 8) && stem[8] >= '0' && stem[8] <= '7' && !stem[9];
}

/* A cabinet in a file: size bytes from base. */
typedef struct Dx9CabIn {
    int fd;
    uint64_t size;
    uint64_t base;
} Dx9CabIn;

static int dx9_cab_read(void *context, uint64_t offset, void *out, size_t size)
{
    Dx9CabIn *in = context;
    uint8_t *p = out;
    if (offset > in->size || size > in->size - offset) return -1;
    offset += in->base;
    while (size) {
        ssize_t got = pread(in->fd, p, size, (off_t)offset);
        if (got <= 0) return -1;
        p += (size_t)got;
        offset += (uint64_t)got;
        size -= (size_t)got;
    }
    return 0;
}

typedef struct Dx9CabOut {
    const char *dst_dir;
    int fd;
    char to[PC5_PATH];
    char part[PC5_PATH];
    int extracted;
} Dx9CabOut;

static int dx9_cab_begin(void *context, const char *name, uint32_t size)
{
    Dx9CabOut *out = context;
    const char *base = name;
    char stem[48];

    (void)size;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    size_t n = strlen(base);
    if (n < 5 || n - 4 >= sizeof(stem) || !pc5_ends_with_ci(base, ".dll")) return 0;
    for (size_t i = 0; i < n - 4; i++) {
        char c = base[i];
        stem[i] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
    }
    stem[n - 4] = 0;
    if (!dx9_runtime_dll(stem) && !xact_dll(stem)) return 0;
    if (pc5_format(out->to, sizeof(out->to), "%s/%s.dll", out->dst_dir, stem) ||
        pc5_format(out->part, sizeof(out->part), "%s.pc5-part", out->to))
        return -1;
    if (pc5_is_file(out->to)) return 0;
    if (pc5_mkdirs(out->dst_dir)) return -1;
    out->fd = open(out->part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return out->fd < 0 ? -1 : 1;
}

static int dx9_cab_write(void *context, const void *data, size_t size)
{
    Dx9CabOut *out = context;
    const uint8_t *p = data;
    while (size) {
        ssize_t put = write(out->fd, p, size);
        if (put <= 0) return -1;
        p += (size_t)put;
        size -= (size_t)put;
    }
    return 0;
}

static int dx9_cab_end(void *context)
{
    Dx9CabOut *out = context;
    int ok = out->fd >= 0 && !close(out->fd);
    out->fd = -1;
    if (!ok || rename(out->part, out->to)) {
        unlink(out->part);
        return -1;
    }
    out->extracted++;
    return 0;
}

/* "syswow64" for a DirectX helper's or XACT's *_x86.cab, "system32" for *_x64.cab, NULL
 * otherwise. */
static const char *dx9_cab_arch(const char *name)
{
    static const char *const families[] = { "d3dcompiler_", "d3dx9_", "d3dx10_", "d3dx11_", "xact", "xaudio" };
    char low[128];
    size_t n = strlen(name);
    if (n < 12 || n >= sizeof(low)) return NULL;
    for (size_t i = 0; i <= n; i++) {
        char c = name[i];
        low[i] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
    }
    int match = 0;
    for (size_t i = 0; i < sizeof(families) / sizeof(families[0]); i++)
        if (strstr(low, families[i])) { match = 1; break; }
    if (!match) return NULL;
    if (pc5_ends_with_ci(low, "_x86.cab")) return "syswow64";
    if (pc5_ends_with_ci(low, "_x64.cab")) return "system32";
    return NULL;
}

/* pc5_dx9_extract_cabs, with *failed set when a cabinet couldn't be read or a DLL written. */
static int dx9_extract_cabs(const char *root, const char *cab_dir, int *failed)
{
    DIR *dir;
    struct dirent *entry;
    int extracted = 0;

    if (!root || !root[0] || !cab_dir || !cab_dir[0] || !(dir = opendir(cab_dir))) return 0;
    while ((entry = readdir(dir))) {
        const char *arch = dx9_cab_arch(entry->d_name);
        char cab_path[PC5_PATH], dst_dir[PC5_PATH], why[PC5_ERROR] = "";
        struct stat st;
        if (!arch) continue;
        if (pc5_format(cab_path, sizeof(cab_path), "%s/%s", cab_dir, entry->d_name) ||
            pc5_format(dst_dir, sizeof(dst_dir), "%s/pc5/dx9/%s", root, arch)) {
            *failed = 1;
            continue;
        }
        int fd = open(cab_path, O_RDONLY);
        if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
            if (fd >= 0) close(fd);
            else *failed = 1;
            continue;
        }
        Dx9CabIn in = { fd, (uint64_t)st.st_size, 0 };
        Dx9CabOut out = { dst_dir, -1, "", "", 0 };
        Pc5CabIn cab = { &in, in.size, dx9_cab_read };
        Pc5CabOut cb = { &out, dx9_cab_begin, dx9_cab_write, dx9_cab_end };
        if (pc5_cab_extract(&cab, &cb, why, sizeof(why)) < 0) *failed = 1;
        if (out.fd >= 0) {
            close(out.fd);
            unlink(out.part);
        }
        close(fd);
        extracted += out.extracted;
    }
    closedir(dir);
    return extracted;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* The offset of the first cabinet at or after from inside the file at fd (size bytes), its size
 * in *cab_size: a program carrying one, as Microsoft's self-extracting packages do. -1 when it
 * has none. */
static int64_t embedded_cabinet_from(int fd, uint64_t size, uint64_t from, uint64_t *cab_size)
{
    enum { CHUNK = 1 << 20, HEADER = 36 };
    static uint8_t buf[CHUNK + HEADER];
    uint64_t at = from;

    while (at < size) {
        size_t want = size - at < sizeof(buf) ? (size_t)(size - at) : sizeof(buf), have = 0;
        while (have < want) {
            ssize_t got = pread(fd, buf + have, want - have, (off_t)(at + have));
            if (got <= 0) return -1;
            have += (size_t)got;
        }
        for (size_t i = 0; i + HEADER <= have; i++) {
            const uint8_t *h = buf + i;
            if (h[0] != 'M' || h[1] != 'S' || h[2] != 'C' || h[3] != 'F') continue;
            uint32_t reserved1 = rd32(h + 4), total = rd32(h + 8), reserved2 = rd32(h + 12), files = rd32(h + 16),
                     reserved3 = rd32(h + 20);
            /* a real header: its reserved fields 0, version 1.3, a folder and a file, all inside */
            if (reserved1 || reserved2 || reserved3 || h[24] != 3 || h[25] != 1 || !(h[26] | h[27]) ||
                !(h[28] | h[29]) || files >= total || total > size - (at + i))
                continue;
            *cab_size = total;
            return (int64_t)(at + i);
        }
        if (want < sizeof(buf)) break;
        at += want - HEADER;   /* a header across the chunk's end is read again in the next */
    }
    return -1;
}

/* The first cabinet of the file (embedded_cabinet_from). */
static int64_t embedded_cabinet(int fd, uint64_t size, uint64_t *cab_size)
{
    return embedded_cabinet_from(fd, size, 0, cab_size);
}

/* A file of Microsoft's package written into cab_dir/.package: only the cabinets of the
 * helper DLLs and XACT, which dx9_extract_cabs reads from there. */
static int dx9_package_begin(void *context, const char *name, uint32_t size)
{
    Dx9CabOut *out = context;
    const char *base = name;

    (void)size;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    if (!dx9_cab_arch(base)) return 0;
    if (pc5_format(out->to, sizeof(out->to), "%s/%s", out->dst_dir, base) ||
        pc5_format(out->part, sizeof(out->part), "%s.pc5-part", out->to) || pc5_mkdirs(out->dst_dir))
        return -1;
    out->fd = open(out->part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return out->fd < 0 ? -1 : 1;
}

/* Microsoft's DirectX End-User Runtime as it is downloaded (directx_Jun2010_redist.exe), put
 * in cab_dir by the player: a program carrying a cabinet that holds DirectX's cabinets. Each
 * .exe in cab_dir with one: the cabinets of the helper DLLs and XACT written to
 * cab_dir/.package, read from there (their DLLs into pc5/dx9) and removed. Read once: noted
 * in cab_dir/packages.txt by name and size, a .exe without a cabinet too. Returns the DLLs
 * extracted. */
static int dx9_extract_packages(const char *root, const char *cab_dir, int *failed)
{
    DIR *dir;
    struct dirent *entry;
    char notes[PC5_PATH], temp[PC5_PATH];
    Pc5Buf noted = { 0 };
    int extracted = 0;

    if (!root || !root[0] || !cab_dir || !cab_dir[0] || pc5_format(notes, sizeof(notes), "%s/packages.txt", cab_dir) ||
        pc5_format(temp, sizeof(temp), "%s/.package", cab_dir) || !(dir = opendir(cab_dir)))
        return 0;
    if (pc5_is_file(notes) && (pc5_read_file(notes, &noted, 1 << 20) || pc5_buf_terminate(&noted))) {
        pc5_buf_free(&noted);
        closedir(dir);
        *failed = 1;
        return 0;
    }
    while ((entry = readdir(dir))) {
        char path[PC5_PATH], note[PC5_PATH + 32], why[PC5_ERROR] = "";
        struct stat st;
        uint64_t cab_size = 0;
        int64_t at;
        int fd;

        if (!pc5_ends_with_ci(entry->d_name, ".exe") || pc5_format(path, sizeof(path), "%s/%s", cab_dir, entry->d_name) ||
            stat(path, &st) || !S_ISREG(st.st_mode) ||
            pc5_format(note, sizeof(note), "%s\t%lld\n", entry->d_name, (long long)st.st_size))
            continue;
        /* read before: its line at the notes' start or after a line's end */
        const char *seen = noted.len ? strstr((const char *)noted.data, note) : NULL;
        while (seen && seen != (const char *)noted.data && seen[-1] != '\n') seen = strstr(seen + 1, note);
        if (seen) continue;
        if ((fd = open(path, O_RDONLY)) < 0) {
            *failed = 1;
            continue;
        }
        if ((at = embedded_cabinet(fd, (uint64_t)st.st_size, &cab_size)) >= 0) {
            Dx9CabIn in = { fd, cab_size, (uint64_t)at };
            Dx9CabOut out = { temp, -1, "", "", 0 };
            Pc5CabIn cab = { &in, in.size, dx9_cab_read };
            Pc5CabOut cb = { &out, dx9_package_begin, dx9_cab_write, dx9_cab_end };
            if (pc5_cab_extract(&cab, &cb, why, sizeof(why)) < 0) *failed = 1;
            if (out.fd >= 0) {
                close(out.fd);
                unlink(out.part);
            }
            extracted += dx9_extract_cabs(root, temp, failed);
            DIR *made = opendir(temp);
            struct dirent *file;
            while (made && (file = readdir(made))) {
                char gone[PC5_PATH];
                if (file->d_name[0] != '.' && !pc5_format(gone, sizeof(gone), "%s/%s", temp, file->d_name)) unlink(gone);
            }
            if (made) closedir(made);
            rmdir(temp);
        }
        close(fd);
        if (append_text(notes, note)) *failed = 1;
    }
    closedir(dir);
    pc5_buf_free(&noted);
    return extracted;
}

int pc5_dx9_extract_cabs(const char *root, const char *cab_dir)
{
    int failed = 0;
    return dx9_extract_packages(root, cab_dir, &failed) + dx9_extract_cabs(root, cab_dir, &failed);
}

/* ---- Microsoft's Visual C++ 2005 MFC, for a 32-bit program that needs it and doesn't carry it ---- */

const char pc5_mfc80_url[] =
    "https://download.microsoft.com/download/8/B/4/8B42259F-5D70-43F4-AC2E-4B208FD8D66A/vcredist_x86.EXE";
const char pc5_mfc80_sha256[] = "8648c5fc29c44b9112fe52f9a33f80e7fc42d10f3b5b42b2121542a13e44adfd";

/* What came of it for a game: prefixes/<prefix>/pc5/mfc80.txt. */
static int mfc80_note(const char *root, const char *prefix, char *out, size_t size)
{
    return pc5_format(out, size, "%s/prefixes/%s/pc5/mfc80.txt", root, prefix);
}

/* The entry of dir whose name is name in any case, into out (dir/entry): 0, or -1 for none. */
static int entry_any_case(const char *dir, const char *name, char *out, size_t size)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = -1;
    while (d && found && (e = readdir(d)))
        if (!strcasecmp(e->d_name, name)) found = pc5_format(out, size, "%s/%s", dir, e->d_name) ? -1 : 0;
    if (d) closedir(d);
    return found;
}

/* 1 when dir has an entry whose name starts with start (any case). */
static int has_entry_starting(const char *dir, const char *start)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) found = !strncasecmp(e->d_name, start, strlen(start));
    if (d) closedir(d);
    return found;
}

/* path and all in it gone (a few folders deep, as a package's are). */
static void remove_tree(const char *path, int depth)
{
    DIR *d = depth < 8 ? opendir(path) : NULL;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char sub[PC5_PATH];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || pc5_format(sub, sizeof(sub), "%s/%s", path, e->d_name) ||
            lstat(sub, &st))
            continue;
        if (S_ISDIR(st.st_mode)) remove_tree(sub, depth + 1);
        else unlink(sub);
    }
    if (d) closedir(d);
    rmdir(path);
}

int pc5_mfc80_needed(const char *root, const char *prefix, const char *program)
{
    char dir[PC5_PATH], path[PC5_PATH], found[PC5_PATH];
    Pc5PeInfo pe;
    Pc5Buf note = { 0 };

    if (!root || !prefix || !prefix[0] || !strcmp(prefix, "default") || !program || pc5_pe_read(program, &pe) || pe.dll ||
        pe.bits != 32 || !(pe.imports & PC5_IMPORT_MFC80))
        return 0;
    /* One beside the program is the game's own. */
    pc5_copy(dir, sizeof(dir), program);
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    *slash = 0;
    if (!entry_any_case(dir, "mfc80u.dll", found, sizeof(found)) || !entry_any_case(dir, "mfc80.dll", found, sizeof(found)))
        return 0;
    /* In the game's Windows already: its own package installed it, or this did. */
    if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/drive_c/windows/winsxs/manifests", root, prefix) &&
        has_entry_starting(path, "x86_microsoft.vc80.mfc_"))
        return 0;
    /* Tried by this PC5 already and it failed: not every start again. */
    int tried = 0;
    if (!mfc80_note(root, prefix, path, sizeof(path)) && pc5_is_file(path) && !pc5_read_file(path, &note, 4096) &&
        !pc5_buf_terminate(&note))
        tried = !strncmp((char *)note.data, "failed\n", 7);
    pc5_buf_free(&note);
    return !tried;
}

/* Each file of the package's cabinet into a folder, by its own name (vcredist.msi, vcredis1.cab). */
static int mfc80_cab_begin(void *context, const char *name, uint32_t size)
{
    Dx9CabOut *out = context;
    const char *base = name;
    (void)size;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    if (!base[0] || base[0] == '.' || pc5_format(out->to, sizeof(out->to), "%s/%s", out->dst_dir, base) ||
        pc5_format(out->part, sizeof(out->part), "%s.pc5-part", out->to))
        return -1;
    out->fd = open(out->part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return out->fd < 0 ? -1 : 1;
}

/* A file's whole bytes copied to another: 0, or -1. */
static int copy_whole(const char *from, const char *to)
{
    Pc5Buf data = { 0 };
    int failed = pc5_read_file(from, &data, 4u << 20) || pc5_write_file(to, data.data, data.len);
    pc5_buf_free(&data);
    return failed ? -1 : 0;
}

/* The assemblies the package put in its own Windows (stage) that are MFC's, moved into the game's
 * Windows as Wine looks them up (actctx.c lookup_winsxs): winsxs/<arch>_<name>_<key>_<version>_
 * none_<hash>/ with the DLLs, and its manifest as winsxs/manifests/<that>.manifest. Windows' own
 * hash stays: a "deadbeef" one is how Wine marks its builtin assemblies. How many, or -1. */
static int mfc80_move_assemblies(const char *stage, const char *winsxs, char *error, size_t size)
{
    static const char *const wanted[] = { "x86_microsoft.vc80.mfc_", "x86_microsoft.vc80.mfcloc_" };
    char drive[PC5_PATH], windows[PC5_PATH], from_sxs[PC5_PATH], manifests[PC5_PATH];
    DIR *d;
    struct dirent *e;
    int moved = 0;

    if (pc5_format(drive, sizeof(drive), "%s/drive_c", stage) || entry_any_case(drive, "windows", windows, sizeof(windows)) ||
        entry_any_case(windows, "winsxs", from_sxs, sizeof(from_sxs)) || !(d = opendir(from_sxs))) {
        snprintf(error, size, "the package put no assemblies in WinSxS");
        return -1;
    }
    if (pc5_format(manifests, sizeof(manifests), "%s/manifests", winsxs) || pc5_mkdirs(manifests)) {
        closedir(d);
        snprintf(error, size, "C:\\windows\\winsxs can't be made");
        return -1;
    }
    while ((e = readdir(d))) {
        char lower[PC5_NAME], from[PC5_PATH], to[PC5_PATH], manifest_to[PC5_PATH], manifest_from[PC5_PATH] = "";
        size_t n = strlen(e->d_name);
        int take = 0;
        if (e->d_name[0] == '.' || n >= sizeof(lower)) continue;
        for (size_t i = 0; i <= n; i++) lower[i] = (char)tolower((unsigned char)e->d_name[i]);
        for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) take |= !strncmp(lower, wanted[i], strlen(wanted[i]));
        if (!take || !strstr(lower, "_none_")) continue;
        if (pc5_format(from, sizeof(from), "%s/%s", from_sxs, e->d_name) || pc5_format(to, sizeof(to), "%s/%s", winsxs, lower) ||
            pc5_format(manifest_to, sizeof(manifest_to), "%s/%s.manifest", manifests, lower))
            continue;
        DIR *inside = opendir(from);
        struct dirent *f;
        while (inside && (f = readdir(inside)))
            if (pc5_ends_with_ci(f->d_name, ".manifest")) pc5_format(manifest_from, sizeof(manifest_from), "%s/%s", from, f->d_name);
        if (inside) closedir(inside);
        if (!manifest_from[0]) continue;
        remove_tree(to, 0);
        if (rename(from, to)) {
            snprintf(error, size, "%s couldn't be moved: %s", lower, strerror(errno));
            closedir(d);
            return -1;
        }
        char moved_manifest[PC5_PATH];
        const char *leaf = strrchr(manifest_from, '/') + 1;
        if (pc5_format(moved_manifest, sizeof(moved_manifest), "%s/%s", to, leaf) || copy_whole(moved_manifest, manifest_to)) {
            snprintf(error, size, "%s's manifest couldn't be written", lower);
            closedir(d);
            return -1;
        }
        moved++;
    }
    closedir(d);
    return moved;
}

/* 0 when the file at package is the one whose SHA-256 is sha256 (lower-case hex), else -1 and
 * why in error. */
static int microsoft_package(const char *package, const char *sha256, char *error, size_t size)
{
    Pc5Sha256 sha;
    uint8_t digest[32], block[65536];
    char hex[65];
    ssize_t got = 0;
    int in = open(package, O_RDONLY);
    pc5_sha256_init(&sha);
    while (in >= 0 && (got = read(in, block, sizeof(block))) > 0) pc5_sha256_update(&sha, block, (size_t)got);
    if (in >= 0) close(in);
    pc5_sha256_final(&sha, digest);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    if (in < 0 || got < 0 || strcmp(hex, sha256)) {
        snprintf(error, size, "the package isn't Microsoft's (SHA-256 %s)", in < 0 || got < 0 ? "unread" : hex);
        return -1;
    }
    return 0;
}

int pc5_mfc80_install(const char *root, const char *prefix, const char *package, const char *sha256,
                      void (*log)(void *context, const char *line), void *context)
{
    char note[PC5_PATH], temp[PC5_PATH], stage[PC5_PATH], msi[PC5_PATH], winsxs[PC5_PATH], error[PC5_ERROR] = "";
    char line[PC5_ERROR + 64];
    Pc5MsiReport report;
    int moved = -1, fd = -1;

    memset(&report, 0, sizeof(report));
    if (!root || !prefix || !prefix[0] || mfc80_note(root, prefix, note, sizeof(note)) ||
        pc5_format(temp, sizeof(temp), "%s/prefixes/%s/pc5/mfc80-package", root, prefix) ||
        pc5_format(stage, sizeof(stage), "%s/stage", temp) || pc5_format(msi, sizeof(msi), "%s/vcredist.msi", temp) ||
        pc5_format(winsxs, sizeof(winsxs), "%s/prefixes/%s/drive_c/windows/winsxs", root, prefix))
        return -1;
    remove_tree(temp, 0);
    if (pc5_mkdirs(stage)) {
        snprintf(error, sizeof(error), "%.200s can't be made", temp);
        goto out;
    }
    /* Only the package Microsoft publishes, byte for byte. */
    if (sha256 && microsoft_package(package, sha256, error, sizeof(error))) goto out;
    /* A self-extracting program: its cabinet holds vcredist.msi and the cabinet beside it. */
    struct stat st;
    uint64_t cab_size = 0;
    int64_t at;
    if ((fd = open(package, O_RDONLY)) < 0 || fstat(fd, &st) || (at = embedded_cabinet(fd, (uint64_t)st.st_size, &cab_size)) < 0) {
        snprintf(error, sizeof(error), "no cabinet in the package");
        goto out;
    }
    {
        Dx9CabIn in = { fd, cab_size, (uint64_t)at };
        Dx9CabOut cab_out = { temp, -1, "", "", 0 };
        Pc5CabIn cab = { &in, in.size, dx9_cab_read };
        Pc5CabOut cb = { &cab_out, mfc80_cab_begin, dx9_cab_write, dx9_cab_end };
        if (pc5_cab_extract(&cab, &cb, error, sizeof(error)) < 0) {
            if (cab_out.fd >= 0) close(cab_out.fd);
            goto out;
        }
    }
    if (!pc5_is_file(msi)) {
        snprintf(error, sizeof(error), "the package has no vcredist.msi");
        goto out;
    }
    /* Installed into a Windows of its own, then only MFC's assemblies moved into the game's:
     * Wine has the C runtime, ATL and OpenMP of Visual C++ 2005 itself. */
    if (pc5_msi_install(msi, 0, stage, &report, error, sizeof(error))) goto out;
    moved = mfc80_move_assemblies(stage, winsxs, error, sizeof(error));
    if (!moved) snprintf(error, sizeof(error), "the package had no MFC");

out:
    if (fd >= 0) close(fd);
    remove_tree(temp, 0);
    if (moved <= 0) {
        snprintf(line, sizeof(line), "PC5 problem mfc80: %s", error);
        if (log) log(context, line);
        (void)pc5_write_file(note, "failed\n", 7);
        return -1;
    }
    snprintf(line, sizeof(line), "PC5 mfc80 installed (%.120s) assemblies=%d files=%d", report.product[0] ? report.product : "?",
             moved, report.files);
    if (log) log(context, line);
    (void)pc5_write_file(note, "installed\n", 10);
    return 1;
}

/* ---- Microsoft's Visual C++ 2015-2022 MFC, for a program that needs it and doesn't carry it ---- */

const char pc5_mfc140_url_x86[] =
    "https://download.visualstudio.microsoft.com/download/pr/78d061c5-9ef3-42ab-98ed-3309d1095dc4/"
    "7B0117E6E20E9E349029C000A8A2715A52CF37C15B6BB697B2908E8BC7066CDF/VC_redist.x86.exe";
const char pc5_mfc140_sha256_x86[] = "7b0117e6e20e9e349029c000a8a2715a52cf37c15b6bb697b2908e8bc7066cdf";
const char pc5_mfc140_url_x64[] =
    "https://download.visualstudio.microsoft.com/download/pr/78d061c5-9ef3-42ab-98ed-3309d1095dc4/"
    "9C02C9ED120F671B900E6B9471D890E3B2414117A7E53F4AE2E855466FA2B7C9/VC_redist.x64.exe";
const char pc5_mfc140_sha256_x64[] = "9c02c9ed120f671b900e6b9471d890e3b2414117a7e53f4ae2e855466fa2b7c9";

/* What came of it for a game: prefixes/<prefix>/pc5/mfc140.txt. */
static int mfc140_note(const char *root, const char *prefix, char *out, size_t size)
{
    return pc5_format(out, size, "%s/prefixes/%s/pc5/mfc140.txt", root, prefix);
}

/* The Windows folder a program of bits loads its system DLLs from: syswow64 for 32-bit. */
static const char *mfc140_system(int bits)
{
    return bits == 64 ? "system32" : "syswow64";
}

int pc5_mfc140_needed(const char *root, const char *prefix, const char *program)
{
    char dir[PC5_PATH], path[PC5_PATH], found[PC5_PATH];
    Pc5PeInfo pe;
    Pc5Buf note = { 0 };

    if (!root || !prefix || !prefix[0] || !strcmp(prefix, "default") || !program || pc5_pe_read(program, &pe) || pe.dll ||
        !(pe.imports & PC5_IMPORT_MFC140))
        return 0;
    /* One beside the program is the game's own. */
    pc5_copy(dir, sizeof(dir), program);
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    *slash = 0;
    if (!entry_any_case(dir, "mfc140u.dll", found, sizeof(found)) || !entry_any_case(dir, "mfc140.dll", found, sizeof(found)))
        return 0;
    /* In the game's Windows already: its own package installed it, or this did. */
    if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/drive_c/windows/%s", root, prefix, mfc140_system(pe.bits)) &&
        !entry_any_case(path, "mfc140u.dll", found, sizeof(found)))
        return 0;
    /* Tried by this PC5 already and it failed: not every start again. */
    int tried = 0;
    if (!mfc140_note(root, prefix, path, sizeof(path)) && pc5_is_file(path) && !pc5_read_file(path, &note, 4096) &&
        !pc5_buf_terminate(&note))
        tried = !strncmp((char *)note.data, "failed\n", 7);
    pc5_buf_free(&note);
    return tried ? 0 : pe.bits == 64 ? 64 : 32;
}

/* The value of attribute name in one XML element (from its '<' to its '>'), into out: 0, or -1. */
static int xml_attribute(const char *element, const char *end, const char *name, char *out, size_t size)
{
    size_t n = strlen(name);
    for (const char *p = element + 1; p + n + 2 < end; p++) {
        if (p[-1] != ' ' || strncmp(p, name, n) || p[n] != '=' || p[n + 1] != '"') continue;
        const char *value = p + n + 2, *close = memchr(value, '"', (size_t)(end - value));
        if (!close || (size_t)(close - value) >= size) return -1;
        memcpy(out, value, (size_t)(close - value));
        out[close - value] = 0;
        return 0;
    }
    return -1;
}

/* The redistributable is a WiX Burn bundle: a program, then its cabinets, the first its own
 * (0 is its manifest), the next the packages, each named by its SourcePath (a0, a1, ...).
 * Each cabinet k is unpacked into temp/c<k>; then the files of the Additional Runtime package
 * (packages\vcRuntimeAdditional_<arch>\: its MSI and cab1.cab, which holds MFC) are moved into
 * add by their own names, as the manifest's Payload elements name them. How many, or -1. */
static int mfc140_unpack(const char *package, const char *temp, const char *add, char *error, size_t size)
{
    char dir[PC5_PATH], manifest[PC5_PATH];
    struct stat st;
    uint64_t from = 0, cab_size = 0;
    int64_t at;
    int fd = open(package, O_RDONLY), cabinets = 0, moved = 0;
    Pc5Buf text = { 0 };

    if (fd < 0 || fstat(fd, &st)) {
        if (fd >= 0) close(fd);
        snprintf(error, size, "the package can't be read");
        return -1;
    }
    while (cabinets < 4 && (at = embedded_cabinet_from(fd, (uint64_t)st.st_size, from, &cab_size)) >= 0) {
        Dx9CabIn in = { fd, cab_size, (uint64_t)at };
        Dx9CabOut cab_out = { dir, -1, "", "", 0 };
        Pc5CabIn cab = { &in, in.size, dx9_cab_read };
        Pc5CabOut cb = { &cab_out, mfc80_cab_begin, dx9_cab_write, dx9_cab_end };
        if (pc5_format(dir, sizeof(dir), "%s/c%d", temp, cabinets) || pc5_mkdirs(dir) ||
            pc5_cab_extract(&cab, &cb, error, size) < 0) {
            if (cab_out.fd >= 0) close(cab_out.fd);
            if (!error[0]) snprintf(error, size, "%.200s can't be made", dir);
            close(fd);
            return -1;
        }
        cabinets++;
        from = (uint64_t)at + cab_size;
    }
    close(fd);
    if (pc5_format(manifest, sizeof(manifest), "%s/c0/0", temp) || pc5_read_file(manifest, &text, 1u << 20) ||
        pc5_buf_terminate(&text) || !strstr((char *)text.data, "<BurnManifest")) {
        pc5_buf_free(&text);
        snprintf(error, size, "the package isn't a Burn bundle (no manifest)");
        return -1;
    }
    if (pc5_mkdirs(add)) {
        pc5_buf_free(&text);
        snprintf(error, size, "%.200s can't be made", add);
        return -1;
    }
    for (const char *p = (char *)text.data; (p = strstr(p, "<Payload ")); p++) {
        const char *end = strchr(p, '>');
        char file[PC5_PATH], source[64], found[PC5_PATH], to[PC5_PATH];
        if (!end) break;
        if (xml_attribute(p, end, "FilePath", file, sizeof(file)) || xml_attribute(p, end, "SourcePath", source, sizeof(source)) ||
            strncasecmp(file, "packages\\vcRuntimeAdditional_", 29) || strchr(source, '/') || strchr(source, '\\') ||
            source[0] == '.')
            continue;
        const char *leaf = strrchr(file, '\\') + 1;
        if (!leaf[0] || leaf[0] == '.' || strchr(leaf, '/')) continue;
        /* its file is in one of the packages' cabinets (c1, ...) */
        int got = -1;
        for (int k = 1; got && k < cabinets; k++)
            if (!pc5_format(dir, sizeof(dir), "%s/c%d", temp, k)) got = entry_any_case(dir, source, found, sizeof(found));
        if (got || pc5_format(to, sizeof(to), "%s/%s", add, leaf) || rename(found, to)) continue;
        moved++;
    }
    pc5_buf_free(&text);
    if (!moved) snprintf(error, size, "the package has no Additional Runtime");
    return moved ? moved : -1;
}

/* MFC's DLLs (mfc*.dll) the package put in its own Windows' system folders (stage) moved into the
 * game's, where the game has none of that name. How many, or -1. */
static int mfc140_move(const char *stage, const char *windows, char *error, size_t size)
{
    static const char *const systems[] = { "syswow64", "system32" };
    int moved = 0;
    for (size_t i = 0; i < sizeof(systems) / sizeof(systems[0]); i++) {
        char from_dir[PC5_PATH], to_dir[PC5_PATH];
        DIR *d;
        struct dirent *e;
        if (pc5_format(from_dir, sizeof(from_dir), "%s/drive_c/windows/%s", stage, systems[i]) || !(d = opendir(from_dir)))
            continue;
        if (pc5_format(to_dir, sizeof(to_dir), "%s/%s", windows, systems[i]) || pc5_mkdirs(to_dir)) {
            closedir(d);
            snprintf(error, size, "C:\\windows\\%s can't be made", systems[i]);
            return -1;
        }
        while ((e = readdir(d))) {
            char from[PC5_PATH], to[PC5_PATH], lower[PC5_NAME], found[PC5_PATH];
            size_t n = strlen(e->d_name);
            if (n >= sizeof(lower)) continue;
            for (size_t c = 0; c <= n; c++) lower[c] = (char)tolower((unsigned char)e->d_name[c]);
            if (strncmp(lower, "mfc", 3) || !pc5_ends_with_ci(lower, ".dll") || !entry_any_case(to_dir, lower, found, sizeof(found)) ||
                pc5_format(from, sizeof(from), "%s/%s", from_dir, e->d_name) || pc5_format(to, sizeof(to), "%s/%s", to_dir, lower))
                continue;
            if (rename(from, to)) {
                snprintf(error, size, "%s couldn't be moved: %s", lower, strerror(errno));
                closedir(d);
                return -1;
            }
            moved++;
        }
        closedir(d);
    }
    return moved;
}

int pc5_mfc140_install(const char *root, const char *prefix, const char *package, const char *sha256,
                       void (*log)(void *context, const char *line), void *context)
{
    char note[PC5_PATH], temp[PC5_PATH], stage[PC5_PATH], add[PC5_PATH], msi[PC5_PATH] = "", windows[PC5_PATH];
    char error[PC5_ERROR] = "", line[PC5_ERROR + 64];
    Pc5MsiReport report;
    int moved = -1;

    memset(&report, 0, sizeof(report));
    if (!root || !prefix || !prefix[0] || mfc140_note(root, prefix, note, sizeof(note)) ||
        pc5_format(temp, sizeof(temp), "%s/prefixes/%s/pc5/mfc140-package", root, prefix) ||
        pc5_format(stage, sizeof(stage), "%s/stage", temp) || pc5_format(add, sizeof(add), "%s/add", temp) ||
        pc5_format(windows, sizeof(windows), "%s/prefixes/%s/drive_c/windows", root, prefix))
        return -1;
    remove_tree(temp, 0);
    if (pc5_mkdirs(stage)) {
        snprintf(error, sizeof(error), "%.200s can't be made", temp);
        goto out;
    }
    /* Only the package Microsoft publishes, byte for byte. */
    if (sha256 && microsoft_package(package, sha256, error, sizeof(error))) goto out;
    if (mfc140_unpack(package, temp, add, error, sizeof(error)) < 0) goto out;
    {
        DIR *d = opendir(add);
        struct dirent *e;
        while (d && !msi[0] && (e = readdir(d)))
            if (pc5_ends_with_ci(e->d_name, ".msi")) pc5_format(msi, sizeof(msi), "%s/%s", add, e->d_name);
        if (d) closedir(d);
    }
    if (!msi[0]) {
        snprintf(error, sizeof(error), "the package has no Additional Runtime MSI");
        goto out;
    }
    /* Installed into a Windows of its own, then only MFC's DLLs moved into the game's. */
    if (pc5_msi_install(msi, 0, stage, &report, error, sizeof(error))) goto out;
    moved = mfc140_move(stage, windows, error, sizeof(error));
    if (!moved) snprintf(error, sizeof(error), "the package had no MFC");

out:
    remove_tree(temp, 0);
    if (moved <= 0) {
        snprintf(line, sizeof(line), "PC5 problem mfc140: %s", error);
        if (log) log(context, line);
        (void)pc5_write_file(note, "failed\n", 7);
        return -1;
    }
    snprintf(line, sizeof(line), "PC5 mfc140 installed (%.120s) dlls=%d", report.product[0] ? report.product : "?", moved);
    if (log) log(context, line);
    (void)pc5_write_file(note, "installed\n", 10);
    return 1;
}

int pc5_prefix_dx9_cabs(const char *root, const char *prefix, const char *program)
{
    static const char *const subs[] = {
        "", "_CommonRedist/DirectX/Jun2010", "_CommonRedist/DirectX", "Redist/DirectX/Jun2010",
        "Redist/DirectX", "redist/DirectX", "DirectX", "directx", "Support/DirectX",
    };
    char base[PC5_PATH], note[PC5_PATH], has[PC5_PATH], folder[PC5_PATH];
    int total = 0, failed = 0;

    if (!root || !root[0] || !prefix || !prefix[0] || !strcmp(prefix, "default") || !program || !program[0]) return 0;
    /* Looked for once per program: its path in the prefix's note means done. */
    if (pc5_format(note, sizeof(note), "%s/prefixes/%s/pc5/dx9.txt", root, prefix)) return -1;
    first_line(note, has, sizeof(has));
    if (!strcmp(has, program)) return 0;
    pc5_copy(base, sizeof(base), program);
    char *slash = strrchr(base, '/');
    if (!slash) return 0;
    *slash = 0;
    for (int up = 0; up < 2; up++) {
        for (size_t i = 0; i < sizeof(subs) / sizeof(subs[0]); i++) {
            char dir[PC5_PATH];
            if (subs[i][0] ? pc5_format(dir, sizeof(dir), "%s/%s", base, subs[i])
                           : pc5_format(dir, sizeof(dir), "%s", base))
                continue;
            total += dx9_extract_cabs(root, dir, &failed);
        }
        slash = strrchr(base, '/');
        if (!slash || slash == base) break;
        *slash = 0;
    }
    if (failed) return -1;   /* no note: looked for again at the next start */
    char text[PC5_PATH + 2];
    if (pc5_format(text, sizeof(text), "%s\n", program) ||
        pc5_format(folder, sizeof(folder), "%s/prefixes/%s/pc5", root, prefix) || pc5_mkdirs(folder) ||
        pc5_write_file(note, text, strlen(text)))
        return -1;
    return total;
}

int pc5_prefix_dx9(const char *root, const char *prefix)
{
    static const char *const folders[] = { "system32", "syswow64" };
    char user[PC5_PATH], cab_dir[PC5_PATH];
    int user_ready = 0, changed = 0, failed = 0;

    if (!root || !root[0] || !prefix || !prefix[0] || !strcmp(prefix, "default")) return 0;
    if (!pc5_format(cab_dir, sizeof(cab_dir), "%s/pc5/dx9", root)) pc5_dx9_extract_cabs(root, cab_dir);
    if (pc5_format(user, sizeof(user), "%s/prefixes/%s/user.reg", root, prefix)) return -1;
    user_ready = pc5_is_file(user);

    for (size_t f = 0; f < 2; f++) {
        char src_dir[PC5_PATH], dst_dir[PC5_PATH];
        DIR *dir;
        struct dirent *entry;

        if (pc5_format(src_dir, sizeof(src_dir), "%s/pc5/dx9/%s", root, folders[f]) ||
            pc5_format(dst_dir, sizeof(dst_dir), "%s/prefixes/%s/drive_c/windows/%s", root, prefix, folders[f])) {
            failed = 1;
            continue;
        }
        if (!(dir = opendir(src_dir))) continue;
        while ((entry = readdir(dir))) {
            char stem[48], from[PC5_PATH], to[PC5_PATH], part[PC5_PATH];
            struct stat st_from, st_to;
            size_t n = strlen(entry->d_name);

            if (n < 5 || n - 4 >= sizeof(stem) || !pc5_ends_with_ci(entry->d_name, ".dll")) continue;
            for (size_t i = 0; i < n - 4; i++) {
                char c = entry->d_name[i];
                stem[i] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
            }
            stem[n - 4] = 0;
            if (!dx9_runtime_dll(stem)) continue;

            if (pc5_format(from, sizeof(from), "%s/%s", src_dir, entry->d_name) ||
                pc5_format(to, sizeof(to), "%s/%s.dll", dst_dir, stem) ||
                pc5_format(part, sizeof(part), "%s.pc5-part", to)) {
                failed = 1;
                continue;
            }
            if (stat(from, &st_from) || !S_ISREG(st_from.st_mode)) continue;
            if (stat(to, &st_to) || st_to.st_size != st_from.st_size) {
                if (pc5_mkdirs(dst_dir) || copy_file(from, part) || rename(part, to)) {
                    unlink(part);
                    failed = 1;
                    continue;
                }
                changed++;
            }
            if (user_ready) {
                char needle[80], reg[160];
                if (pc5_format(needle, sizeof(needle), "\"%s\"=", stem) ||
                    pc5_format(reg, sizeof(reg), "\n[Software\\\\Wine\\\\DllOverrides]\n\"%s\"=\"native,builtin\"\n",
                               stem)) {
                    failed = 1;
                    continue;
                }
                int held = file_holds(user, needle);
                if (held < 0) {
                    failed = 1;
                    continue;
                }
                if (!held) {
                    if (append_text(user, reg)) {
                        failed = 1;
                        continue;
                    }
                    changed++;
                }
            }
        }
        closedir(dir);
    }
    return failed ? -1 : changed;
}

/* Games whose sound needs Microsoft's XACT rather than Wine's: the program's name (lower
 * case), the folder of the prefix its DLLs go to, and the DLLs. Saints Row 2 hands XACT its own
 * XAudio2 engine and mastering voice, which Wine's XACT doesn't take: its voices went missing,
 * its ambient sound was too loud and out of step, and its cutscenes stood still without them.
 * With Microsoft's xactengine3_2.dll and xaudio2_2.dll it plays as it should. */
static const struct {
    const char *program, *folder, *dlls[3];
} xact_games[] = {
    { "sr2_pc.exe", "syswow64", { "xactengine3_2", "xaudio2_2", NULL } },
};

/* name.dll in dir in any case, into out: 1 when there is one. */
static int dll_in(const char *dir, const char *stem, char *out, size_t size)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    char want[64];
    int found = 0;

    if (!d) return 0;
    if (pc5_format(want, sizeof(want), "%s.dll", stem)) {
        closedir(d);
        return 0;
    }
    while (!found && (e = readdir(d)))
        if (!pc5_casecmp(e->d_name, want)) found = !pc5_format(out, size, "%s/%s", dir, e->d_name);
    closedir(d);
    return found;
}

int pc5_prefix_xact(const char *root, const char *prefix, const char *program, char *missing, size_t missing_size)
{
    char name[64], user[PC5_PATH];
    const char *base;
    size_t n = 0;
    int changed = 0, failed = 0, absent = 0;

    if (missing_size) missing[0] = 0;
    if (!root || !root[0] || !prefix || !prefix[0] || !strcmp(prefix, "default") || !program || !program[0]) return 0;
    base = strrchr(program, '/') ? strrchr(program, '/') + 1 : program;
    for (; base[n] && n + 1 < sizeof(name); n++) name[n] = (char)pc5_lower((unsigned char)base[n]);
    name[n] = 0;
    if (pc5_format(user, sizeof(user), "%s/prefixes/%s/user.reg", root, prefix)) return -1;
    for (size_t g = 0; g < sizeof(xact_games) / sizeof(xact_games[0]); g++) {
        char src_dir[PC5_PATH], dst_dir[PC5_PATH];
        if (strcmp(name, xact_games[g].program)) continue;
        if (pc5_format(src_dir, sizeof(src_dir), "%s/pc5/dx9/%s", root, xact_games[g].folder) ||
            pc5_format(dst_dir, sizeof(dst_dir), "%s/prefixes/%s/drive_c/windows/%s", root, prefix, xact_games[g].folder))
            return -1;
        for (int i = 0; xact_games[g].dlls[i]; i++) {
            const char *stem = xact_games[g].dlls[i];
            char from[PC5_PATH], to[PC5_PATH], part[PC5_PATH], needle[80], reg[160];
            struct stat st_from, st_to;

            if (!dll_in(src_dir, stem, from, sizeof(from)) || stat(from, &st_from) || !S_ISREG(st_from.st_mode)) {
                size_t used = strlen(missing);
                if (missing_size > used)
                    snprintf(missing + used, missing_size - used, "%s%s.dll", used ? ", " : "", stem);
                absent = 1;
                continue;
            }
            if (pc5_format(to, sizeof(to), "%s/%s.dll", dst_dir, stem) || pc5_format(part, sizeof(part), "%s.pc5-part", to)) {
                failed = 1;
                continue;
            }
            if (stat(to, &st_to) || st_to.st_size != st_from.st_size) {
                if (pc5_mkdirs(dst_dir) || copy_file(from, part) || rename(part, to)) {
                    unlink(part);
                    failed = 1;
                    continue;
                }
                changed++;
            }
            /* Microsoft's in place of Wine's: native first, in this game's prefix only */
            if (!pc5_is_file(user)) continue;
            if (pc5_format(needle, sizeof(needle), "\"%s\"=\"native,builtin\"", stem) ||
                pc5_format(reg, sizeof(reg), "\n[Software\\\\Wine\\\\DllOverrides]\n\"%s\"=\"native,builtin\"\n", stem)) {
                failed = 1;
                continue;
            }
            int held = file_holds(user, needle);
            if (held < 0 || (!held && append_text(user, reg))) {
                failed = 1;
                continue;
            }
            if (!held) changed++;
        }
    }
    if (failed) return -1;
    return absent ? -2 : changed;
}

/* ---- a Steam game's install script (pc5_prefix_steam_script) ----------------------------- */

/* Valve's text KeyValues, a token at a time: a quoted or bare string, '{', '}'. */
typedef struct Vdf {
    const char *p, *end;
} Vdf;

/* 1 a string (in out), '{' or '}' as 2 and 3, 0 at the end, -1 on text that isn't KeyValues. */
static int vdf_next(Vdf *v, char *out, size_t size)
{
    for (;;) {
        while (v->p < v->end && (*v->p == ' ' || *v->p == '\t' || *v->p == '\r' || *v->p == '\n')) v->p++;
        if (v->p + 1 < v->end && v->p[0] == '/' && v->p[1] == '/') {
            while (v->p < v->end && *v->p != '\n') v->p++;
            continue;
        }
        break;
    }
    if (v->p >= v->end) return 0;
    if (*v->p == '{') { v->p++; return 2; }
    if (*v->p == '}') { v->p++; return 3; }
    size_t at = 0;
    if (*v->p == '"') {
        for (v->p++; v->p < v->end && *v->p != '"'; v->p++) {
            char c = *v->p;
            if (c == '\\' && v->p + 1 < v->end) {
                c = *++v->p;
                c = c == 'n' ? '\n' : c == 't' ? '\t' : c;
            }
            if (at + 1 < size) out[at++] = c;
        }
        if (v->p >= v->end) return -1;
        v->p++;
    } else {
        while (v->p < v->end && *v->p != ' ' && *v->p != '\t' && *v->p != '\r' && *v->p != '\n' && *v->p != '{' &&
               *v->p != '}' && *v->p != '"') {
            if (at + 1 < size) out[at++] = *v->p;
            v->p++;
        }
    }
    out[at] = 0;
    return 1;
}

/* Skips the rest of a block whose '{' was read. */
static int vdf_skip(Vdf *v)
{
    char scratch[8];
    for (int depth = 1; depth;) {
        int t = vdf_next(v, scratch, sizeof(scratch));
        if (t <= 0) return -1;
        if (t == 2) depth++;
        if (t == 3) depth--;
    }
    return 0;
}

typedef struct SteamScript {
    const char *root, *prefix, *windows_dir;
    int changes, failures, dropped;
} SteamScript;

/* %INSTALLDIR% as the game's folder; another %TOKEN%, or text past ASCII, leaves the value out. */
static int steam_expand(const SteamScript *s, const char *raw, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = raw; *p; p++) {
        if ((unsigned char)*p > 0x7e || (unsigned char)*p < 0x20) return -1;
        if (*p == '%') {
            if (strncasecmp(p, "%INSTALLDIR%", 12)) return -1;
            size_t n = strlen(s->windows_dir);
            if (at + n >= size) return -1;
            memcpy(out + at, s->windows_dir, n);
            at += n;
            p += 11;
            continue;
        }
        if (at + 1 >= size) return -1;
        out[at++] = *p;
    }
    out[at] = 0;
    return 0;
}

static int reg_text(const char *text, char *out, size_t size)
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

/* 1 when the hive at path holds text (a whole block, longer than file_holds takes), 0 not, -1 unread. */
static int reg_holds(const char *path, const char *text)
{
    Pc5Buf buf = { 0 };
    if (pc5_read_file(path, &buf, 256u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return -1;
    }
    int held = strstr((const char *)buf.data, text) != NULL;
    pc5_buf_free(&buf);
    return held;
}

/* A value set in the prefix's hive, once: key in the registry's own form ("Software\X"). */
static void steam_value(SteamScript *s, int machine, int view, const char *key, const char *name, int dword,
                        const char *data)
{
    char ekey[1200], ename[600], edata[2400], block[4400], file[PC5_PATH], viewed[1300];
    if (reg_text(key, ekey, sizeof(ekey)) || reg_text(name, ename, sizeof(ename))) { s->dropped++; return; }
    if (dword) {
        char *end;
        unsigned long long v = !strncasecmp(data, "0x", 2) ? strtoull(data + 2, &end, 16) : strtoull(data, &end, 10);
        if (!data[0] || *end || v > 0xffffffffull) { s->dropped++; return; }
        snprintf(edata, sizeof(edata), "dword:%08llx", v);
    } else {
        char quoted[2300];
        if (reg_text(data, quoted, sizeof(quoted))) { s->dropped++; return; }
        snprintf(edata, sizeof(edata), "\"%s\"", quoted);
    }
    int is_software = machine && !strncasecmp(key, "Software\\", 9);
    /* HKLM's Software in both views, as Steam (a 32-bit program) writes it; a WOW64 key in its own */
    for (int pass = 0; pass < 2; pass++) {
        int wow = pass == 1;
        if (view == 32 && !wow && is_software) continue;
        if (view == 64 && wow) continue;
        if (wow && (!is_software || view == 64)) continue;
        if (wow) snprintf(viewed, sizeof(viewed), "Software\\\\Wow6432Node\\\\%s", ekey + 10);
        else pc5_copy(viewed, sizeof(viewed), ekey);
        if (pc5_format(block, sizeof(block), "\n[%s]\n%s%s%s=%s\n", viewed, name[0] ? "\"" : "@", ename, name[0] ? "\"" : "",
                       edata) ||
            pc5_format(file, sizeof(file), "%s/prefixes/%s/%s", s->root, s->prefix, machine ? "system.reg" : "user.reg")) {
            s->failures++;
            return;
        }
        int held = reg_holds(file, block);
        if (held < 0) { s->failures++; return; }
        if (held) continue;
        if (append_text(file, block)) s->failures++;
        else s->changes++;
    }
}

/* A key's values ("string" or "dword" blocks, each value or a language's block of them). */
static int steam_key(SteamScript *s, Vdf *v, int machine, int view, const char *key)
{
    char word[1100], name[600], value[2200], expanded[2200];
    for (;;) {
        int t = vdf_next(v, word, sizeof(word));
        if (t == 3) return 0;
        if (t != 1) return -1;
        if (vdf_next(v, value, sizeof(value)) != 2) return -1;   /* "string" { ... } */
        int dword = !strcasecmp(word, "dword"), string = !strcasecmp(word, "string");
        for (;;) {
            int u = vdf_next(v, name, sizeof(name));
            if (u == 3) break;
            if (u != 1) return -1;
            int w = vdf_next(v, value, sizeof(value));
            if (w == 2) {
                /* a language's block: English's values only */
                if (strcasecmp(name, "english") || (!dword && !string)) {
                    if (vdf_skip(v)) return -1;
                    continue;
                }
                for (;;) {
                    char lname[600], lvalue[2200];
                    int x = vdf_next(v, lname, sizeof(lname));
                    if (x == 3) break;
                    if (x != 1 || vdf_next(v, lvalue, sizeof(lvalue)) != 1) return -1;
                    if (!strcasecmp(lname, "(Default)")) lname[0] = 0;
                    if (steam_expand(s, lvalue, expanded, sizeof(expanded))) s->dropped++;
                    else steam_value(s, machine, view, key, lname, dword, expanded);
                }
                continue;
            }
            if (w != 1) return -1;
            if (!dword && !string) { s->dropped++; continue; }
            if (!strcasecmp(name, "(Default)")) name[0] = 0;
            if (steam_expand(s, value, expanded, sizeof(expanded))) s->dropped++;
            else steam_value(s, machine, view, key, name, dword, expanded);
        }
    }
}

static void steam_script_text(SteamScript *s, const char *text, size_t length)
{
    Vdf v = { text, text + length };
    char word[1100];
    /* "InstallScript" { ... "Registry" { "<root>\<key>" { ... } } } */
    int depth = 0;
    for (;;) {
        int t = vdf_next(&v, word, sizeof(word));
        if (t <= 0) return;
        if (t == 2) { depth++; continue; }
        if (t == 3) { depth--; continue; }
        if (depth != 1 || strcasecmp(word, "Registry")) {
            /* a value, or another block at its top */
            const char *before = v.p;
            int u = vdf_next(&v, word, sizeof(word));
            if (u == 2 && depth >= 1) { if (vdf_skip(&v)) return; }
            else if (u != 1) v.p = before;
            continue;
        }
        if (vdf_next(&v, word, sizeof(word)) != 2) return;
        for (;;) {
            char path[1100];
            int u = vdf_next(&v, path, sizeof(path));
            if (u == 3) break;
            if (u != 1 || vdf_next(&v, word, sizeof(word)) != 2) return;
            static const struct { const char *root; int machine, view; const char *prefix; } roots[] = {
                { "HKEY_LOCAL_MACHINE_WOW64_32\\", 1, 32, "" }, { "HKEY_LOCAL_MACHINE_WOW64_64\\", 1, 64, "" },
                { "HKEY_LOCAL_MACHINE\\", 1, 0, "" }, { "HKEY_CURRENT_USER\\", 0, 0, "" },
                { "HKEY_CLASSES_ROOT\\", 1, 0, "Software\\Classes\\" },
            };
            int known = -1;
            for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]) && known < 0; i++)
                if (!strncasecmp(path, roots[i].root, strlen(roots[i].root))) known = (int)i;
            if (known < 0) {
                s->dropped++;
                if (vdf_skip(&v)) return;
                continue;
            }
            char key[1200];
            const char *rest = path + strlen(roots[known].root);
            int bad = pc5_format(key, sizeof(key), "%s%s", roots[known].prefix, rest) != 0;
            for (const char *p = key; *p && !bad; p++)
                if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) bad = 1;
            if (bad) {
                s->dropped++;
                if (vdf_skip(&v)) return;
                continue;
            }
            if (steam_key(s, &v, roots[known].machine, roots[known].view, key)) return;
        }
    }
}

int pc5_prefix_steam_script(const char *root, const char *prefix, const char *game_dir, const char *windows_dir)
{
    SteamScript s = { root, prefix, windows_dir, 0, 0, 0 };
    DIR *d;
    struct dirent *e;
    char system[PC5_PATH];
    if (!root || !prefix || !prefix[0] || !strcmp(prefix, "default") ||
        pc5_format(system, sizeof(system), "%s/prefixes/%s/system.reg", root, prefix) || !pc5_is_file(system) ||
        !(d = opendir(game_dir)))
        return 0;
    while ((e = readdir(d))) {
        const char *n = e->d_name;
        size_t len = strlen(n);
        int script = (!strncasecmp(n, "installscript", 13) && pc5_ends_with_ci(n, ".vdf")) ||
                     (len > 12 && pc5_ends_with_ci(n, "_install.vdf") && isdigit((unsigned char)n[0]));
        char path[PC5_PATH];
        Pc5Buf buf = { 0 };
        if (!script || pc5_format(path, sizeof(path), "%s/%s", game_dir, n) || pc5_read_file(path, &buf, 1 << 20)) {
            pc5_buf_free(&buf);
            continue;
        }
        /* UTF-16 with its byte order mark as UTF-8 (past ASCII left out anyway) */
        if (buf.len >= 2 && buf.data[0] == 0xff && buf.data[1] == 0xfe) {
            size_t at = 0;
            for (size_t i = 2; i + 1 < buf.len; i += 2) buf.data[at++] = buf.data[i + 1] ? '?' : buf.data[i];
            buf.len = at;
        } else if (buf.len >= 3 && !memcmp(buf.data, "\xef\xbb\xbf", 3)) {
            memmove(buf.data, buf.data + 3, buf.len - 3);
            buf.len -= 3;
        }
        steam_script_text(&s, (const char *)buf.data, buf.len);
        pc5_buf_free(&buf);
    }
    closedir(d);
    return s.failures ? -1 : s.changes;
}

/* ---- .NET's heap limit (pc5_dotnet_heap_limit) ---------------------------------------- */

static size_t count_of(const char *text, const char *needle)
{
    size_t n = 0, len = strlen(needle);
    for (const char *p = strstr(text, needle); p; p = strstr(p + len, needle)) n++;
    return n;
}

/* After the '{' of the object of the first "key": at or after from, member put in (a ',' after it
 * when the object isn't empty). 0, or -1 when the layout isn't that. */
static int insert_member(Pc5Buf *out, const char *text, const char *key, size_t from, const char *member)
{
    char quoted[64];
    snprintf(quoted, sizeof(quoted), "\"%s\"", key);
    const char *at = strstr(text + from, quoted);
    if (!at) return -1;
    const char *brace = at + strlen(quoted);
    while (*brace && *brace != '{') {
        if (*brace != ' ' && *brace != '\t' && *brace != '\r' && *brace != '\n' && *brace != ':') return -1;
        brace++;
    }
    if (!*brace) return -1;
    const char *next = brace + 1;
    while (*next == ' ' || *next == '\t' || *next == '\r' || *next == '\n') next++;
    out->len = 0;
    if (pc5_buf_put(out, text, (size_t)(brace + 1 - text)) || pc5_buf_puts(out, member) ||
        (*next != '}' && pc5_buf_puts(out, ",")) || pc5_buf_puts(out, brace + 1))
        return -1;
    return 0;
}

static int heap_limit_file(const char *path)
{
    Pc5Buf text = { 0 }, out = { 0 };
    struct stat st;
    int result = 0;
    if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size > 64 * 1024 || pc5_read_file(path, &text, 64 * 1024) ||
        pc5_buf_terminate(&text))
        goto out;
    const char *s = (const char *)text.data;
    if (strstr(s, "System.GC.HeapHardLimit") || count_of(s, "\"runtimeOptions\"") != 1 ||
        count_of(s, "\"configProperties\"") > 1)
        goto out;   /* its own limit, or a layout left as the game shipped it */
    const char *options = strstr(s, "\"runtimeOptions\""), *properties = strstr(s, "\"configProperties\"");
    int failed;
    if (properties) {
        if (properties < options) goto out;
        failed = insert_member(&out, s, "configProperties", (size_t)(options - s),
                               "\n      \"System.GC.HeapHardLimit\": 2147483648");
    } else {
        failed = insert_member(&out, s, "runtimeOptions", 0,
                               "\n    \"configProperties\": {\n      \"System.GC.HeapHardLimit\": 2147483648\n    }");
    }
    if (failed) goto out;
    char part[PC5_PATH + 16];
    if (pc5_format(part, sizeof(part), "%s.pc5-part", path) || pc5_write_file(part, out.data, out.len) || rename(part, path)) {
        unlink(part);
        result = -1;
        goto out;
    }
    result = 1;
out:
    pc5_buf_free(&text);
    pc5_buf_free(&out);
    return result;
}

/* The runtimeconfigs of folder dir, when a coreclr.dll is beside them. */
static int heap_limit_folder(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int coreclr = 0, changed = 0, failed = 0;
    if (!d) return 0;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, "coreclr.dll")) coreclr = 1;
    if (coreclr) {
        rewinddir(d);
        while ((e = readdir(d))) {
            char path[PC5_PATH];
            if (!pc5_ends_with_ci(e->d_name, ".runtimeconfig.json") || strlen(e->d_name) <= 19 ||
                pc5_format(path, sizeof(path), "%s/%s", dir, e->d_name))
                continue;
            int r = heap_limit_file(path);
            if (r > 0) changed++;
            if (r < 0) failed = 1;
        }
    }
    closedir(d);
    return failed ? -1 : changed;
}

int pc5_dotnet_heap_limit(const char *game_dir)
{
    DIR *d;
    struct dirent *e;
    int changed = heap_limit_folder(game_dir), failed = changed < 0;
    if (changed < 0) changed = 0;
    if (!(d = opendir(game_dir))) return failed ? -1 : changed;
    while ((e = readdir(d))) {
        char sub[PC5_PATH];
        struct stat st;
        if (e->d_name[0] == '.' || pc5_format(sub, sizeof(sub), "%s/%s", game_dir, e->d_name) || lstat(sub, &st) ||
            !S_ISDIR(st.st_mode))
            continue;
        int r = heap_limit_folder(sub);
        if (r > 0) changed += r;
        if (r < 0) failed = 1;
    }
    closedir(d);
    return failed ? -1 : changed;
}

static int folder_has_coreclr(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = 0;
    if (!d) return 0;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, "coreclr.dll")) {
            found = 1;
            break;
        }
    closedir(d);
    return found;
}

int pc5_dotnet_coreclr(const char *game_dir)
{
    DIR *d;
    struct dirent *e;
    if (!game_dir || !game_dir[0]) return 0;
    if (folder_has_coreclr(game_dir)) return 1;
    if (!(d = opendir(game_dir))) return 0;
    int found = 0;
    while ((e = readdir(d))) {
        char sub[PC5_PATH];
        struct stat st;
        if (e->d_name[0] == '.' || pc5_format(sub, sizeof(sub), "%s/%s", game_dir, e->d_name) || lstat(sub, &st) ||
            !S_ISDIR(st.st_mode))
            continue;
        if (folder_has_coreclr(sub)) {
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

int pc5_dotnet_config(const char *program, char *version, size_t size)
{
    char dir[PC5_PATH], want[PC5_PATH], config[PC5_PATH], part[PC5_PATH + 16], text[512];
    const char *base;
    DIR *d;
    struct dirent *e;
    int found = 0;

    if (size) version[0] = 0;
    if (!program || !program[0] || pc5_format(dir, sizeof(dir), "%s", program)) return 0;
    base = strrchr(program, '/') ? strrchr(program, '/') + 1 : program;
    char *slash = strrchr(dir, '/');
    if (!slash || !base[0] || pc5_format(want, sizeof(want), "%s.config", base)) return 0;
    *slash = 0;
    if (pc5_pe_dotnet_version(program, version, size)) return 0;   /* not a .NET program */
    /* its own config, in any case: left as it is */
    if (!(d = opendir(dir))) return -1;
    while (!found && (e = readdir(d))) found = !pc5_casecmp(e->d_name, want);
    closedir(d);
    if (found) return 0;
    if (pc5_format(config, sizeof(config), "%s/%s", dir, want) || pc5_format(part, sizeof(part), "%s.pc5-part", config) ||
        pc5_format(text, sizeof(text),
                   "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                   "<configuration>\n"
                   "  <startup>\n"
                   "    <supportedRuntime version=\"%s\"/>\n"
                   "  </startup>\n"
                   "</configuration>\n",
                   version))
        return -1;
    if (pc5_write_file(part, text, strlen(text)) || rename(part, config)) {
        unlink(part);
        return -1;
    }
    return 1;
}

/* The app's file at from appended to the file at to: 0, or -1 */
static int append_file(const char *from, const char *to)
{
    Pc5Buf text = { 0 };
    int status = pc5_read_file(from, &text, 64u << 20) || pc5_buf_terminate(&text) ? -1
                                                                                    : append_text(to, (char *)text.data);
    pc5_buf_free(&text);
    return status;
}

/* The version of the app's Wine Mono (pc5/mono-version.txt), "" when it has none. */
static void mono_version(const char *app, char *out, size_t size)
{
    char note[PC5_PATH];
    out[0] = 0;
    if (!pc5_format(note, sizeof(note), "%s/pc5/mono-version.txt", app)) first_line(note, out, size);
    for (char *p = out; *p; p++)
        if (!((*p >= '0' && *p <= '9') || *p == '.')) { out[0] = 0; break; }
}

int pc5_prefix_dotnet(const char *root, const char *prefix, const char *app)
{
    char version[32], system[PC5_PATH], user[PC5_PATH], from[PC5_PATH], value[PC5_PATH * 2], needle[64], text[PC5_PATH * 2 + 96];
    int changed = 0, held;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default") || !app || !app[0]) return 0;
    mono_version(app, version, sizeof(version));
    if (!version[0]) return 0;   /* an app without Wine Mono */
    if (pc5_format(system, sizeof(system), "%s/prefixes/%s/system.reg", root, prefix) ||
        pc5_format(user, sizeof(user), "%s/prefixes/%s/user.reg", root, prefix))
        return -1;
    /* What its installer registers: the template has it, a game installed before doesn't. */
    if ((held = file_holds(system, "NET Framework Setup\\\\NDP\\\\v4\\\\Full]")) < 0) return -1;
    if (!held) {
        Pc5Buf list = { 0 };
        int failed = 0;
        if (pc5_format(from, sizeof(from), "%s/pc5/prefix.list", app) || pc5_read_file(from, &list, 64u << 20) ||
            pc5_buf_terminate(&list)) {
            pc5_buf_free(&list);
            return -1;
        }
        /* C:\windows\Microsoft.NET, which it puts beside the runtime (fusion.dll, mscorlib.dll, ...) */
        static const char net[] = "drive_c/windows/Microsoft.NET/";
        for (char *line = (char *)list.data, *next; !failed && line && *line; line = next) {
            char to[PC5_PATH], source[PC5_PATH], part[PC5_PATH];
            size_t n;
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            if (strncmp(line, net, sizeof(net) - 1)) continue;
            n = strlen(line);
            if (pc5_format(to, sizeof(to), "%s/prefixes/%s/%s", root, prefix, line) ||
                pc5_format(source, sizeof(source), "%s/pc5/prefix/%s", app, line)) { failed = 1; break; }
            if (line[n - 1] == '/') { failed = pc5_mkdirs(to) != 0; continue; }
            if (pc5_format(part, sizeof(part), "%s.pc5-part", to) || copy_file(source, part) || rename(part, to)) {
                unlink(part);
                failed = 1;
            }
        }
        pc5_buf_free(&list);
        if (failed || pc5_format(from, sizeof(from), "%s/pc5/prefix-dotnet.reg", app) || append_file(from, system))
            return -1;
        changed = 1;
    }
    /* Where the runtime is: root as a Windows path on Z:, with the registry's doubled
     * backslashes. Appended again when the version (and so the folder) changes: the last
     * value read wins. */
    size_t at = 0;
    at += (size_t)snprintf(value + at, sizeof(value) - at, "Z:");
    for (const char *p = root; *p && at + 3 < sizeof(value); p++) {
        if (*p == '/') { value[at++] = '\\'; value[at++] = '\\'; }
        else value[at++] = *p;
    }
    value[at] = 0;
    if ((size_t)snprintf(needle, sizeof(needle), "pc5\\\\mono-%s\\\\mono-2.0\"", version) >= sizeof(needle) ||
        (size_t)snprintf(text, sizeof(text), "\n[Software\\\\Wine\\\\Mono]\n\"RuntimePath\"=\"%s\\\\pc5\\\\mono-%s\\\\mono-2.0\"\n",
                         value, version) >= sizeof(text))
        return -1;
    if ((held = file_holds(user, needle)) < 0) return -1;
    if (!held) {
        if (append_text(user, text)) return -1;
        changed = 1;
    }
    return changed;
}

int pc5_prefix_fonts(const char *root, const char *prefix, const char *app)
{
    char user[PC5_PATH], from[PC5_PATH];

    if (!app || !app[0]) return 0;
    if (pc5_format(from, sizeof(from), "%s/pc5/prefix-fonts.reg", app)) return -1;
    if (!pc5_is_file(from)) return 0;   /* an app without the fonts */
    if (!prefix || !prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(user, sizeof(user), "%s/prefix/user.reg", root)
            : pc5_format(user, sizeof(user), "%s/prefixes/%s/user.reg", root, prefix))
        return -1;
    int held = file_holds(user, "\"Arial\"=\"Liberation Sans\"");
    if (held) return held > 0 ? 0 : -1;
    return append_file(from, user) ? -1 : 1;
}

/* Arial's files, as games open them in C:\Windows\Fonts by name, and Liberation Sans's, which has
 * Arial's metrics: (Arial's file, Liberation's) pairs. */
static const char *const arial_files[][2] = {
    { "arial.ttf", "LiberationSans-Regular.ttf" }, { "arialbd.ttf", "LiberationSans-Bold.ttf" },
    { "ariali.ttf", "LiberationSans-Italic.ttf" }, { "arialbi.ttf", "LiberationSans-BoldItalic.ttf" },
};

int pc5_prefix_arial(const char *root, const char *prefix, const char *app)
{
    char windows[PC5_PATH], fonts[PC5_PATH], to[PC5_PATH], from[PC5_PATH];
    int added = 0;

    if (!app || !app[0]) return 0;
    if (!prefix || !prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(windows, sizeof(windows), "%s/prefix/drive_c/windows", root)
            : pc5_format(windows, sizeof(windows), "%s/prefixes/%s/drive_c/windows", root, prefix))
        return -1;
    if (!pc5_exists(windows)) return 0;   /* no Windows yet: the next start adds them */
    if (pc5_format(fonts, sizeof(fonts), "%s/Fonts", windows) || pc5_mkdirs(fonts)) return -1;
    for (size_t i = 0; i < sizeof(arial_files) / sizeof(arial_files[0]); i++) {
        Pc5Buf data = { 0 };
        if (pc5_format(to, sizeof(to), "%s/%s", fonts, arial_files[i][0]) ||
            pc5_format(from, sizeof(from), "%s/win/wine/share/wine/fonts/%s", app, arial_files[i][1]))
            return -1;
        if (pc5_exists(to) || !pc5_is_file(from)) continue;   /* the player's own Arial stays */
        int failed = pc5_read_file(from, &data, 4u << 20) || pc5_write_file(to, data.data, data.len);
        pc5_buf_free(&data);
        if (failed) return -1;
        added++;
    }
    return added;
}

/* ---- a web game's files cut short ----------------------------------------------------------- */

/* 1 when one of dir's block files (data_0 … data_3) is cut short: smaller than its 8192-byte header,
 * or without its magic (0xC104CAC3). Chromium can't map it and stops (Noreya, #693). */
static int web_blocks_cut_short(const char *dir)
{
    for (int i = 0; i < 4; i++) {
        char block[PC5_PATH];
        unsigned char magic[4];
        struct stat st;
        if (pc5_format(block, sizeof(block), "%s/data_%d", dir, i) || stat(block, &st) || !S_ISREG(st.st_mode)) continue;
        if (st.st_size < 8192) return 1;
        int fd = open(block, O_RDONLY);
        if (fd < 0) continue;
        ssize_t got = read(fd, magic, sizeof(magic));
        close(fd);
        if (got != 4 || magic[0] != 0xc3 || magic[1] != 0xca || magic[2] != 0x04 || magic[3] != 0xc1) return 1;
    }
    return 0;
}

/* 1 when dir/index is a Chromium disk cache's index cut short: empty, or the block-file cache's
 * (magic 0xC103CAC3) shorter than its header and smallest table (368 + 4 * 0x10000 bytes); or its
 * block files are cut short, or data_0 is missing beside an index. */
static int web_cache_cut_short(const char *dir)
{
    char index[PC5_PATH], data0[PC5_PATH];
    unsigned char magic[4];
    struct stat st;

    if (pc5_format(index, sizeof(index), "%s/index", dir) || stat(index, &st) || !S_ISREG(st.st_mode)) return 0;
    if (web_blocks_cut_short(dir)) return 1;
    if (!pc5_format(data0, sizeof(data0), "%s/data_0", dir) && st.st_size >= 4 && !pc5_exists(data0)) {
        int fd0 = open(index, O_RDONLY);
        if (fd0 >= 0) {
            ssize_t got0 = read(fd0, magic, sizeof(magic));
            close(fd0);
            /* Only the block-file cache has data_N files; the simple cache's index has none. */
            if (got0 == 4 && magic[0] == 0xc3 && magic[1] == 0xca && magic[2] == 0x03 && magic[3] == 0xc1) return 1;
        }
    }
    if (st.st_size < 4) return 1;
    int fd = open(index, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t got = read(fd, magic, sizeof(magic));
    close(fd);
    return got == 4 && magic[0] == 0xc3 && magic[1] == 0xca && magic[2] == 0x03 && magic[3] == 0xc1 &&
           st.st_size < 368 + 4 * 0x10000;
}

/* The files of dir (not its folders) removed: 0, or -1. */
static int remove_files(const char *dir)
{
    char file[PC5_PATH];
    DIR *d = opendir(dir);
    struct dirent *e;
    int failed = 0;

    if (!d) return -1;
    while ((e = readdir(d)))
        if (!pc5_format(file, sizeof(file), "%s/%s", dir, e->d_name) && pc5_is_file(file) && unlink(file)) failed = -1;
    closedir(d);
    return failed;
}

/* In an app's folder (AppData\Roaming\<app>), its caches up to two folders down (GPUCache,
 * Cache\Cache_Data) cut short emptied, and, when it is a Chromium profile, its empty .json files
 * moved aside. The number changed, or -1. */
static int web_app_folder(const char *app)
{
    char path[PC5_PATH], moved[PC5_PATH];
    int changed = 0, chromium = 0;
    DIR *d = opendir(app);
    struct dirent *e;

    if (!d) return 0;
    if (!pc5_format(path, sizeof(path), "%s/Local State", app) && pc5_is_file(path)) chromium = 1;
    if (!pc5_format(path, sizeof(path), "%s/GPUCache", app) && pc5_is_dir(path)) chromium = 1;
    while ((e = readdir(d))) {
        struct stat st;
        if (e->d_name[0] == '.' || pc5_format(path, sizeof(path), "%s/%s", app, e->d_name) || stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (web_cache_cut_short(path)) changed += remove_files(path) ? 0 : 1;
            DIR *inner = opendir(path);
            struct dirent *f;
            char deeper[PC5_PATH];
            while (inner && (f = readdir(inner)))
                if (f->d_name[0] != '.' && !pc5_format(deeper, sizeof(deeper), "%s/%s", path, f->d_name) &&
                    pc5_is_dir(deeper) && web_cache_cut_short(deeper))
                    changed += remove_files(deeper) ? 0 : 1;
            if (inner) closedir(inner);
        } else if (chromium && S_ISREG(st.st_mode) && st.st_size == 0 && pc5_ends_with_ci(e->d_name, ".json") &&
                   !pc5_format(moved, sizeof(moved), "%s.pc5-empty", path) && !rename(path, moved)) {
            changed++;
        }
    }
    closedir(d);
    return changed;
}

int pc5_prefix_web_files(const char *root, const char *prefix)
{
    static const char *const kinds[] = { "AppData/Roaming", "AppData/Local" };
    char users[PC5_PATH], apps[PC5_PATH], app[PC5_PATH];
    int changed = 0;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default") ||
        pc5_format(users, sizeof(users), "%s/prefixes/%s/drive_c/users", root, prefix))
        return 0;
    DIR *d = opendir(users);
    struct dirent *e;
    if (!d) return 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
            if (pc5_format(apps, sizeof(apps), "%s/%s/%s", users, e->d_name, kinds[k])) continue;
            DIR *a = opendir(apps);
            struct dirent *f;
            while (a && (f = readdir(a)))
                if (f->d_name[0] != '.' && !pc5_format(app, sizeof(app), "%s/%s", apps, f->d_name) && pc5_is_dir(app))
                    changed += web_app_folder(app);
            if (a) closedir(a);
        }
    }
    closedir(d);
    return changed;
}

/* Programs whose own check refuses Windows 10, by name, and the Windows they were made for. */
static const struct { const char *program, *version; } program_versions[] = {
    { "Conviction_game.exe", "win7" },   /* Splinter Cell: Conviction's system check: "Operating System not supported" */
};

int pc5_prefix_versions(const char *root, const char *prefix)
{
    char user[PC5_PATH], needle[PC5_NAME + 64], text[PC5_NAME + 128];
    int added = 0;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(user, sizeof(user), "%s/prefix/user.reg", root)
            : pc5_format(user, sizeof(user), "%s/prefixes/%s/user.reg", root, prefix))
        return -1;
    if (!pc5_is_file(user)) return 0;   /* no Windows yet: Wine makes it, and the next start adds them */
    for (size_t i = 0; i < sizeof(program_versions) / sizeof(program_versions[0]); i++) {
        if (pc5_format(needle, sizeof(needle), "[Software\\\\Wine\\\\AppDefaults\\\\%s]", program_versions[i].program) ||
            pc5_format(text, sizeof(text), "\n%s\n\"Version\"=\"%s\"\n", needle, program_versions[i].version))
            return -1;
        int held = file_holds(user, needle);
        if (held < 0) return -1;
        if (held) continue;
        if (append_text(user, text)) return -1;
        added = 1;
    }
    return added;
}

/* The processor's name, family, model and stepping, as Windows' Identifier shows them, from
 * the processor itself; the console's when it doesn't say. */
static void processor(char *name, size_t size, unsigned *family, unsigned *model, unsigned *stepping)
{
    pc5_copy(name, size, "AMD Zen 2 8-Core Processor");
    *family = 23, *model = 71, *stepping = 0;
#if defined(__x86_64__) || defined(__i386__)
    unsigned regs[12] = { 0 }, a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    if (a >= 0x80000004u) {
        for (unsigned i = 0; i < 3; i++)
            __asm__ volatile("cpuid" : "=a"(regs[i * 4]), "=b"(regs[i * 4 + 1]), "=c"(regs[i * 4 + 2]), "=d"(regs[i * 4 + 3])
                             : "a"(0x80000002u + i), "c"(0));
        char brand[49] = { 0 };
        memcpy(brand, regs, 48);
        char *start = brand;
        while (*start == ' ') start++;
        size_t n = strlen(start);
        while (n && start[n - 1] == ' ') start[--n] = 0;
        if (n) pc5_copy(name, size, start);
    }
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0));
    unsigned base = (a >> 8) & 0xf, ext = (a >> 20) & 0xff;
    *family = base == 0xf ? base + ext : base;
    *model = ((a >> 4) & 0xf) | (base >= 0x6 ? ((a >> 16) & 0xf) << 4 : 0);
    *stepping = a & 0xf;
#endif
}

int pc5_prefix_hardware(const char *root, const char *prefix, const char *name, int count)
{
    char system[PC5_PATH], brand[64];
    unsigned family, model, stepping;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(system, sizeof(system), "%s/prefix/system.reg", root)
            : pc5_format(system, sizeof(system), "%s/prefixes/%s/system.reg", root, prefix))
        return -1;
    if (!pc5_is_file(system)) return 0;   /* no Windows yet: the next start adds them */
    int held = file_holds(system, "[Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\0]");
    if (held) return held > 0 ? 0 : -1;
    processor(brand, sizeof(brand), &family, &model, &stepping);
    if (name && name[0]) pc5_copy(brand, sizeof(brand), name);
    if (count < 1) count = 1;
    if (count > 64) count = 64;
    Pc5Buf text = { 0 };
    int failed = pc5_buf_printf(&text, "\n[Hardware\\\\Description\\\\System]\n\"Identifier\"=\"AT compatible\"\n");
    for (int i = 0; i < count && !failed; i++)
        failed = pc5_buf_printf(&text,
                                "\n[Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\%d]\n"
                                "\"~MHz\"=dword:00000dac\n\"Identifier\"=\"AMD64 Family %u Model %u Stepping %u\"\n"
                                "\"ProcessorNameString\"=\"%s\"\n\"VendorIdentifier\"=\"AuthenticAMD\"\n",
                                i, family, model, stepping, brand);
    failed = failed || pc5_buf_terminate(&text) || append_text(system, (const char *)text.data);
    pc5_buf_free(&text);
    return failed ? -1 : 1;
}

/* The Visual C++ 2010, 2012 and 2013 runtimes, as their redistributables record them, at the
 * versions of Wine's own msvcr100, msvcr110 and msvcr120 (wine.inf records only 2015 and later).
 * A launcher or setup that checks for them (and would start their installer, which can't run
 * as a second program here) finds them installed. Both registry views get both, as a PC that
 * has both redistributables has. */
int pc5_prefix_runtimes(const char *root, const char *prefix)
{
    static const char *const keys[] = {
        "VisualStudio\\\\12.0\\\\VC\\\\Runtimes\\\\%s]\n\"Bld\"=dword:00009ed8\n\"Installed\"=dword:00000001\n"
        "\"Major\"=dword:0000000c\n\"Minor\"=dword:00000000\n\"Rbld\"=dword:00000000\n\"Version\"=\"v12.0.40664.00\"\n",
        "VisualStudio\\\\11.0\\\\VC\\\\Runtimes\\\\%s]\n\"Installed\"=dword:00000001\n"
        "\"Major\"=dword:0000000b\n\"Minor\"=dword:00000000\n",
        "VisualStudio\\\\10.0\\\\VC\\\\VCRedist\\\\%s]\n\"Installed\"=dword:00000001\n\"Version\"=\"v10.0.30319\"\n",
    };
    char system[PC5_PATH], user[PC5_PATH], text[4096];
    size_t used = 0;
    int changed = 0;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(system, sizeof(system), "%s/prefix/system.reg", root)
            : pc5_format(system, sizeof(system), "%s/prefixes/%s/system.reg", root, prefix))
        return -1;
    if (!pc5_is_file(system)) return 0;   /* no Windows yet: the next start adds them */
    int held = file_holds(system, "[Software\\\\Microsoft\\\\VisualStudio\\\\12.0\\\\VC");
    if (held < 0) return -1;
    if (!held) {
        for (int wow = 0; wow < 2; wow++)
            for (int arch = 0; arch < 2; arch++)
                for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
                    int n = snprintf(text + used, sizeof(text) - used, "\n[Software\\\\%sMicrosoft\\\\",
                                     wow ? "Wow6432Node\\\\" : "");
                    if (n < 0 || (size_t)n >= sizeof(text) - used) return -1;
                    used += (size_t)n;
                    n = snprintf(text + used, sizeof(text) - used, keys[i], arch ? "x86" : "x64");
                    if (n < 0 || (size_t)n >= sizeof(text) - used) return -1;
                    used += (size_t)n;
                }
        if (append_text(system, text)) return -1;
        changed = 1;
    }
    /* Visual C++ 2022 (14.51) runtime version keys + native,builtin DLL overrides so games
     * checking for newer VC++ 14.51 (such as Phantom Blade Zero) find it recorded and pick up
     * any native 14.51 DLLs placed in system32 while falling back to builtin otherwise. */
    int held14 = file_holds(system, "\"Version\"=\"v14.51.36247.00\"");
    if (held14 < 0) return -1;
    if (!held14) {
        static const char vc1451[] =
            "\n[Software\\\\Microsoft\\\\VisualStudio\\\\14.0\\\\VC\\\\Runtimes\\\\x64]\n"
            "\"Bld\"=dword:00008d97\n\"Installed\"=dword:00000001\n\"Major\"=dword:0000000e\n"
            "\"Minor\"=dword:00000033\n\"Rbld\"=dword:00000000\n\"Version\"=\"v14.51.36247.00\"\n"
            "\n[Software\\\\Wow6432Node\\\\Microsoft\\\\VisualStudio\\\\14.0\\\\VC\\\\Runtimes\\\\x64]\n"
            "\"Bld\"=dword:00008d97\n\"Installed\"=dword:00000001\n\"Major\"=dword:0000000e\n"
            "\"Minor\"=dword:00000033\n\"Rbld\"=dword:00000000\n\"Version\"=\"v14.51.36247.00\"\n";
        if (append_text(system, vc1451)) return -1;
        changed = 1;
    }
    /* PlayFab Game Save (Forza Horizon 6 and other GDK titles): force the Win32 in-proc
     * save provider so games do not fail initialization (E:0-0-L-8) waiting on missing
     * Windows Gaming Services / GRTS COM objects. */
    int held_gs = file_holds(system, "\"ForceUseInprocGameSaves\"=dword:00000001");
    if (held_gs < 0) return -1;
    if (!held_gs) {
        static const char gaming_services[] =
            "\n[Software\\\\Microsoft\\\\GamingServices]\n"
            "\"ForceUseInprocGameSaves\"=dword:00000001\n";
        if (append_text(system, gaming_services)) return -1;
        changed = 1;
    }
    if (!(!prefix || !prefix[0] || !strcmp(prefix, "default")
            ? pc5_format(user, sizeof(user), "%s/prefix/user.reg", root)
            : pc5_format(user, sizeof(user), "%s/prefixes/%s/user.reg", root, prefix)) &&
        pc5_is_file(user)) {
        static const char *const vc_dlls[] = {
            "concrt140", "msvcp140", "msvcp140_1", "msvcp140_2",
            "msvcp140_atomic_wait", "msvcp140_codecvt_ids",
            "vcamp140", "vccorlib140", "vcomp140",
            "vcruntime140", "vcruntime140_1", "vcruntime140_threads",
        };
        for (size_t i = 0; i < sizeof(vc_dlls) / sizeof(vc_dlls[0]); i++) {
            char needle[80], reg[160];
            if (pc5_format(needle, sizeof(needle), "\"%s\"=", vc_dlls[i]) ||
                pc5_format(reg, sizeof(reg), "\n[Software\\\\Wine\\\\DllOverrides]\n\"%s\"=\"native,builtin\"\n", vc_dlls[i]))
                return -1;
            int uheld = file_holds(user, needle);
            if (uheld < 0) return -1;
            if (!uheld) {
                if (append_text(user, reg)) return -1;
                changed = 1;
            }
        }
    }
    return changed;
}

/* 1 when the folder dir has a file of that name, in any case. */
static int folder_has(const char *dir, const char *name)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = 0;

    if (!d) return 0;
    while (!found && (e = readdir(d))) found = !strcasecmp(e->d_name, name);
    closedir(d);
    return found;
}

/* Games whose program refuses to start without the keys its installer wrote ("The game is not
 * properly installed"), known by a file in the program's folder (so its settings program
 * gets them too). PC5 copies a game's folder and runs no installer, so it writes them itself:
 * the folder as the installer would have, and the languages whose files the game has.
 * The CD key the installer asked for is not among them: that is the player's. */
static const struct {
    const char *marker;      /* a file in the game's folder, any case */
    const char *key;         /* under HKLM\Software (and Wow6432Node), with the registry's doubled backslashes */
    const char *languages;   /* "lang_<c>" for each <c> whose dat/<c>_text.afs is there; the first when none is */
} installer_keys[] = {
    { "PES6.exe", "KONAMIPES6\\\\PES6", "efgisp" },   /* Pro Evolution Soccer 6 and its settings.exe */
};

/* Games that start a setup program of their own when their settings aren't in the registry
 * yet, which the console can't start (one program at a time), so they never reach their menu.
 * Their settings as that setup program writes them, once: a player's own are never replaced. */
static const struct {
    const char *marker;   /* a file in the game's folder, any case */
    const char *key;      /* under HKLM\Software (and Wow6432Node), with the registry's doubled backslashes */
    const char *values;   /* the key's values, a line each, as the registry file has them */
} settings_keys[] = {
    /* Brian Lara International Cricket 2007 (#96): ICC2007.exe starts HardwareSetup.exe without
     * them. 1920x1080 at 60 Hz, windowed, no multisampling: the player's values, which worked. */
    { "ICC2007.exe", "Codemasters\\\\International Cricket 2007",
      "\"Audio Mode\"=dword:00000001\n\"Display Format\"=dword:00000016\n\"Display Height\"=dword:00000438\n"
      "\"Display Width\"=dword:00000780\n\"Fullscreen\"=dword:00000000\n\"MultiSample\"=dword:00000000\n"
      "\"Refresh Rate\"=dword:0000003c\n" },
};

/* Films a game shows before its menu that hang on the console, set aside (renamed <name>.pc5-skip)
 * so the game goes past them as it does when they are missing. Only an intro the game has no
 * need of: the film is kept beside it, and putting the name back plays it again. */
static const struct {
    const char *marker;   /* a file in the game's folder, any case */
    const char *film;     /* the film, from the game's folder, '/' between folders */
} skipped_films[] = {
    /* Brian Lara International Cricket 2007 (#96): Windows Media's DirectShow parser stops at
     * its two intros, and the game never reaches its menu; without them it plays whole matches. */
    { "ICC2007.exe", "Data/Movies/sting.wmv" },
    { "ICC2007.exe", "Data/Movies/fmv_lara.wmv" },
};

/* path under dir ('/' between its names, each matched in any case) as found there, into out:
 * 1 when it is there. */
static int find_any_case(const char *dir, const char *path, char *out, size_t size)
{
    char name[256];
    const char *p = path;

    if (pc5_format(out, size, "%s", dir)) return 0;
    while (*p) {
        size_t n = 0;
        while (*p && *p != '/' && n + 1 < sizeof(name)) name[n++] = *p++;
        name[n] = 0;
        while (*p == '/') p++;
        DIR *d = opendir(out);
        struct dirent *e;
        int found = 0;
        if (!d) return 0;
        while (!found && (e = readdir(d)))
            if (!strcasecmp(e->d_name, name)) {
                size_t used = strlen(out);
                found = !pc5_format(out + used, size - used, "/%s", e->d_name);
            }
        closedir(d);
        if (!found) return 0;
    }
    return 1;
}

int pc5_prefix_installs(const char *root, const char *prefix, const char *program)
{
    char system[PC5_PATH], drive[PC5_PATH], dir[PC5_PATH], value[PC5_PATH * 2], needle[160], text[PC5_PATH * 2 + 1024];
    int added = 0;

    if (!prefix || !prefix[0] || !strcmp(prefix, "default") || !program || !program[0]) return 0;
    if (pc5_format(system, sizeof(system), "%s/prefixes/%s/system.reg", root, prefix) ||
        pc5_format(drive, sizeof(drive), "%s/prefixes/%s/drive_c/", root, prefix))
        return -1;
    if (!pc5_is_file(system)) return 0;   /* no Windows yet: Wine makes it, and the next start adds them */
    /* The program's folder as Windows sees it, on C:. A game played from a USB drive or extended
     * storage is there too: its folder on the drive is C:\Games\<folder> to Windows. */
    const char *slash = strrchr(program, '/');
    size_t length = strlen(drive);
    char inside[PC5_PATH], top[PC5_PATH];
    Pc5Info info;
    if (!slash || (size_t)(slash - program) >= sizeof(dir)) return 0;
    memcpy(dir, program, (size_t)(slash - program));
    dir[slash - program] = 0;
    if (!strncmp(dir, drive, length)) {
        pc5_copy(inside, sizeof(inside), dir + length);
    } else {
        size_t n;
        if (pc5_info_read(root, prefix, &info) || pc5_game_folder(root, prefix, top, sizeof(top))) return 0;
        n = strlen(top);
        if (strncmp(dir, top, n) || (dir[n] && dir[n] != '/') ||
            pc5_format(inside, sizeof(inside), "Games/%s%s", info.folder, dir + n))
            return 0;   /* not in the game's folder */
    }
    size_t at = (size_t)snprintf(value, sizeof(value), "C:\\\\");
    for (const char *p = inside; *p && at + 3 < sizeof(value); p++) {
        if (*p == '/') { value[at++] = '\\'; value[at++] = '\\'; }
        else value[at++] = *p;
    }
    if (at + 3 >= sizeof(value)) return -1;
    value[at++] = '\\';
    value[at++] = '\\';
    value[at] = 0;
    for (size_t i = 0; i < sizeof(installer_keys) / sizeof(installer_keys[0]); i++) {
        if (!folder_has(dir, installer_keys[i].marker)) continue;
        if (pc5_format(needle, sizeof(needle), "[Software\\\\Wow6432Node\\\\%s]", installer_keys[i].key)) return -1;
        int held = file_holds(system, needle);
        if (held < 0) return -1;
        if (held) continue;
        char languages[160] = "", data[PC5_PATH], afs[16];
        int any = 0;
        size_t used = 0;
        for (const char *c = installer_keys[i].languages; *c; c++) {
            snprintf(afs, sizeof(afs), "%c_text.afs", *c);
            int has = !pc5_format(data, sizeof(data), "%s/dat", dir) && folder_has(data, afs);
            any |= has;
            used += (size_t)snprintf(languages + used, sizeof(languages) - used, "\"lang_%c\"=dword:0000000%d\n", *c, has);
        }
        if (!any) languages[strlen("\"lang_x\"=dword:0000000")] = '1';   /* the first language */
        used = 0;
        for (int wow = 0; wow < 2; wow++) {
            const char *node = wow ? "Wow6432Node\\\\" : "";
            int n = snprintf(text + used, sizeof(text) - used,
                             "\n[Software\\\\%s%s]\n\"installdir\"=\"%s\"\n%s\n[Software\\\\%s%s\\\\1.0]\n", node,
                             installer_keys[i].key, value, languages, node, installer_keys[i].key);
            if (n < 0 || (size_t)n >= sizeof(text) - used) return -1;
            used += (size_t)n;
        }
        if (append_text(system, text)) return -1;
        added = 1;
    }
    for (size_t i = 0; i < sizeof(settings_keys) / sizeof(settings_keys[0]); i++) {
        if (!folder_has(dir, settings_keys[i].marker)) continue;
        if (pc5_format(needle, sizeof(needle), "[Software\\\\Wow6432Node\\\\%s]", settings_keys[i].key)) return -1;
        int held = file_holds(system, needle);
        if (held < 0) return -1;
        if (held) continue;
        size_t used = 0;
        for (int wow = 0; wow < 2; wow++) {
            int n = snprintf(text + used, sizeof(text) - used, "\n[Software\\\\%s%s]\n%s",
                             wow ? "Wow6432Node\\\\" : "", settings_keys[i].key, settings_keys[i].values);
            if (n < 0 || (size_t)n >= sizeof(text) - used) return -1;
            used += (size_t)n;
        }
        if (append_text(system, text)) return -1;
        added = 1;
    }
    for (size_t i = 0; i < sizeof(skipped_films) / sizeof(skipped_films[0]); i++) {
        char film[PC5_PATH], aside[PC5_PATH];
        if (!folder_has(dir, skipped_films[i].marker) || !find_any_case(dir, skipped_films[i].film, film, sizeof(film)) ||
            !pc5_is_file(film) || pc5_format(aside, sizeof(aside), "%s.pc5-skip", film) || pc5_exists(aside))
            continue;
        if (rename(film, aside)) return -1;
        added = 1;
    }
    return added;
}

/* ---- a web game's settings beside its program ----------------------------------------- */

/* Settings files a web game (Electron) keeps beside its program and rewrites as it runs, with
 * what its store ships in them. A start that ended mid-write left one empty, and the game then
 * stopped at every start ("SyntaxError: Unexpected end of JSON input"). */
static const struct {
    const char *marker;    /* the game's program, any case */
    const char *file;      /* beside it */
    const char *content;   /* as shipped */
} web_settings[] = {
    /* Noreya: The Gold Project (#693): loadNative reads save.json before its window opens. GOG's
     * build manifest lists it as 19 bytes, md5 e5f43aabacdb862c53e3290608c2f1a5, which is this. */
    { "Noreya The Gold Project.exe", "save.json", "{\"fullscreen\":true}" },
};

/* 1 when text (size bytes) can't be a whole JSON object or array: nothing in it, or cut short
 * (it doesn't end with } or ]). */
static int json_cut_short(const unsigned char *text, size_t size)
{
    while (size && (text[size - 1] <= ' ')) size--;
    size_t start = 0;
    while (start < size && text[start] <= ' ') start++;
    return start == size || (text[start] != '{' && text[start] != '[') ||
           (text[size - 1] != '}' && text[size - 1] != ']');
}

int pc5_prefix_web_settings(const char *program)
{
    char dir[PC5_PATH], asar[PC5_PATH], file[PC5_PATH], kept[PC5_PATH];
    const char *slash = program ? strrchr(program, '/') : NULL;
    int put = 0;

    if (!slash || (size_t)(slash - program) >= sizeof(dir)) return 0;
    memcpy(dir, program, (size_t)(slash - program));
    dir[slash - program] = 0;
    /* An Electron game: its app in resources/app.asar (or resources/app) beside its program. */
    if (pc5_format(asar, sizeof(asar), "%s/resources", dir) || !pc5_is_dir(asar) ||
        !(folder_has(asar, "app.asar") || folder_has(asar, "app")))
        return 0;
    for (size_t i = 0; i < sizeof(web_settings) / sizeof(web_settings[0]); i++) {
        Pc5Buf text = { 0 };
        if (pc5_casecmp(slash + 1, web_settings[i].marker) || !find_any_case(dir, web_settings[i].file, file, sizeof(file)) ||
            pc5_read_file(file, &text, 1 << 20)) {
            pc5_buf_free(&text);
            continue;
        }
        int broken = json_cut_short(text.data, text.len);
        /* The broken one kept once beside it (<name>.pc5-broken), then the shipped one written. */
        if (broken && !pc5_format(kept, sizeof(kept), "%s.pc5-broken", file) &&
            (pc5_exists(kept) || !pc5_write_file(kept, text.data, text.len)) &&
            !pc5_write_file(file, web_settings[i].content, strlen(web_settings[i].content)))
            put++;
        else if (broken)
            put = -1;
        pc5_buf_free(&text);
        if (put < 0) return -1;
    }
    return put;
}

/* ---- a Java game's options in its launcher's config ----------------------------------------- */

/* Options a Java game's launcher passes to Java from the config beside it, and what PC5 passes in
 * their place. */
static const struct {
    const char *program;   /* the game's program, any case */
    const char *file;      /* its config, beside it */
    const char *from, *to;
} java_options[] = {
    /* Project Zomboid 42 (#1109): -XX:+UseZGC reserves the Java heap with Windows' placeholder
     * memory, which Wine on the console doesn't give ("Failed to reserve 3G address space for
     * Java heap", "Failed to create Java VM"); G1 reserves it as plain memory. */
    { "ProjectZomboid64.exe", "ProjectZomboid64.json", "-XX:+UseZGC", "-XX:+UseG1GC" },
};

int pc5_prefix_java_options(const char *program)
{
    char dir[PC5_PATH], file[PC5_PATH], kept[PC5_PATH];
    const char *slash = program ? strrchr(program, '/') : NULL;
    int changed = 0;

    if (!slash || (size_t)(slash - program) >= sizeof(dir)) return 0;
    memcpy(dir, program, (size_t)(slash - program));
    dir[slash - program] = 0;
    for (size_t i = 0; i < sizeof(java_options) / sizeof(java_options[0]); i++) {
        Pc5Buf text = { 0 }, out = { 0 };
        if (pc5_casecmp(slash + 1, java_options[i].program) || !find_any_case(dir, java_options[i].file, file, sizeof(file)) ||
            pc5_read_file(file, &text, 1 << 20) || pc5_buf_terminate(&text) || !strstr((char *)text.data, java_options[i].from)) {
            pc5_buf_free(&text);
            continue;
        }
        /* Every one of them replaced, the config as it was kept beside it (<name>.pc5-original). */
        const char *at = (const char *)text.data, *found;
        size_t n = strlen(java_options[i].from);
        int failed = 0;
        while (!failed && (found = strstr(at, java_options[i].from))) {
            failed = pc5_buf_put(&out, at, (size_t)(found - at)) || pc5_buf_puts(&out, java_options[i].to);
            at = found + n;
        }
        if (!failed) failed = pc5_buf_puts(&out, at);
        if (failed || pc5_format(kept, sizeof(kept), "%s.pc5-original", file) || pc5_write_file(kept, text.data, text.len) ||
            pc5_write_file(file, out.data, out.len))
            changed = -1;
        else if (changed >= 0)
            changed++;
        pc5_buf_free(&text);
        pc5_buf_free(&out);
    }
    return changed;
}

/* ---- an Infinity Engine game's [Alias] paths ------------------------------------------------ */

/* A game played from a USB drive is at C:\Games\<folder> only through Wine's link table: no folder
 * of that name is under drive_c, so its paths are looked for in the game's real folder (#746). */
static char alias_usb_windows[PC5_PATH];   /* C:\Games\<folder>, or "" */
static char alias_usb_host[PC5_PATH];      /* where that is on the console */

/* The Windows path windows (C:\..., any case, \ or / between its folders) on the console: 1 when
 * it is a folder under drive (the prefix's drive_c), each of its names matched in any case. */
static int windows_folder_exists(const char *drive, const char *windows)
{
    char at[PC5_PATH], name[256];
    const char *p = windows;

    if (pc5_lower((unsigned char)p[0]) != 'c' || p[1] != ':' || (p[2] && p[2] != '\\' && p[2] != '/')) return 0;
    if (strlen(drive) >= sizeof(at)) return 0;
    pc5_copy(at, sizeof(at), drive);
    size_t usb = strlen(alias_usb_windows);
    if (usb && !strncasecmp(windows, alias_usb_windows, usb) &&
        (!windows[usb] || windows[usb] == '\\' || windows[usb] == '/')) {
        pc5_copy(at, sizeof(at), alias_usb_host);
        p = windows + usb - 2;   /* the walk below starts 2 past p, at the rest of the path */
    }
    if (at[0] && at[strlen(at) - 1] == '/') at[strlen(at) - 1] = 0;
    for (p += 2; *p;) {
        size_t n = 0;
        while (*p == '\\' || *p == '/') p++;
        while (*p && *p != '\\' && *p != '/' && n + 1 < sizeof(name)) name[n++] = *p++;
        name[n] = 0;
        if (!n) break;
        if (!strcmp(name, ".")) continue;
        DIR *d = opendir(at);
        struct dirent *e;
        int found = 0;
        if (!d) return 0;
        while (!found && (e = readdir(d)))
            if (!strcasecmp(e->d_name, name)) {
                size_t used = strlen(at);
                found = (size_t)snprintf(at + used, sizeof(at) - used, "/%s", e->d_name) < sizeof(at) - used;
            }
        closedir(d);
        if (!found) return 0;
    }
    return pc5_is_dir(at);
}

/* 1 when text holds needle (lower case), in any case. */
static int holds_ci(const char *text, const char *needle)
{
    size_t n = strlen(needle);
    for (; *text; text++)
        if (!strncasecmp(text, needle, n)) return 1;
    return 0;
}

/* path's length without its trailing \, / or blanks (spaces, tabs, and control characters an
 * editor left, which a log line doesn't show). */
static size_t alias_trimmed(const char *path, size_t length)
{
    while (length && (path[length - 1] == '\\' || path[length - 1] == '/' || (unsigned char)path[length - 1] <= ' '))
        length--;
    return length;
}

/* Why each path of the last pc5_prefix_infinity_aliases was left as it was, for the log (#746:
 * a copy whose paths stayed on D:\ though the game's folder was there, and the log couldn't say why). */
static Pc5Buf alias_why;

static int alias_starts_with(const char *path, size_t length, const char *base, size_t base_length)
{
    if (!base_length || length < base_length) return 0;
    for (size_t i = 0; i < base_length; i++) {
        int a = pc5_lower((unsigned char)path[i]), b = pc5_lower((unsigned char)base[i]);
        if (a == '/') a = '\\';
        if (b == '/') b = '\\';
        if (a != b) return 0;
    }
    return length == base_length || path[base_length] == '\\' || path[base_length] == '/';
}

/* One alias's value (paths between ;) into out, each that doesn't exist on the console put where
 * the same folder is in the game's copy (game: its program's folder as Windows sees it, with a \
 * at its end): under game in place of old, the folder HD0 named, or game's own folder of the
 * path's last name (CD2) for a disc's drive. 1 when a path changed. */
static int alias_value(const char *drive, const char *value, size_t length, const char *old, size_t old_length,
                       const char *game, Pc5Buf *out)
{
    int changed = 0;

    for (size_t at = 0; at <= length;) {
        size_t end = at;
        while (end < length && value[end] != ';') end++;
        size_t start = at, n;
        while (start < end && (unsigned char)value[start] <= ' ') start++;
        n = alias_trimmed(value + start, end - start);
        char path[PC5_PATH], moved[PC5_PATH] = "";
        int slash = n < end - start && (value[start + n] == '\\' || value[start + n] == '/');   /* a \ at its end */
        if (at) pc5_buf_puts(out, ";");
        /* A drive's path (X:\...): a relative one (.\) is the game's folder wherever it is. */
        if (n >= 2 && n < sizeof(path) && value[start + 1] == ':' &&
            pc5_lower((unsigned char)value[start]) >= 'a' && pc5_lower((unsigned char)value[start]) <= 'z') {
            memcpy(path, value + start, n);
            path[n] = 0;
            if (!windows_folder_exists(drive, path)) {
                size_t game_length = strlen(game);
                if (alias_starts_with(path, n, old, old_length)) {
                    const char *rest = path + old_length;
                    while (*rest == '\\' || *rest == '/') rest++;
                    if (*rest ? pc5_format(moved, sizeof(moved), "%s%s%s", game, rest, slash ? "\\" : "")
                              : pc5_format(moved, sizeof(moved), "%.*s%s", (int)(game_length - 1), game, slash ? "\\" : ""))
                        moved[0] = 0;
                } else {
                    const char *last = path + n;
                    while (last > path && last[-1] != '\\' && last[-1] != '/' && last[-1] != ':') last--;
                    if (*last && pc5_format(moved, sizeof(moved), "%s%s%s", game, last, slash ? "\\" : "")) moved[0] = 0;
                }
                if (moved[0] && !windows_folder_exists(drive, moved)) {
                    pc5_buf_printf(&alias_why, "%s%s: %s isn't there either", alias_why.len ? "; " : "", path, moved);
                    moved[0] = 0;
                } else if (!moved[0]) {
                    pc5_buf_printf(&alias_why, "%s%s: no folder for it in the game's copy", alias_why.len ? "; " : "", path);
                }
            }
        }
        if (moved[0]) {
            pc5_buf_puts(out, moved);
            changed = 1;
        } else {
            pc5_buf_printf(out, "%.*s", (int)(end - at), value + at);
        }
        at = end + 1;
    }
    return changed;
}

/* ini (its text) with its [Alias] paths put on the game's copy, into out: 1 when one changed. */
static int alias_ini(const char *drive, const char *text, const char *game, Pc5Buf *out)
{
    char old[PC5_PATH] = "";
    size_t old_length = 0;
    int in_alias = 0, changed = 0;

    /* HD0, the folder the game was installed in, first: the other paths may be under it. */
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n'), *p = line;
        if (!end) end = line + strlen(line);
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (*p == '[') in_alias = end - p >= 7 && !strncasecmp(p, "[alias]", 7);
        else if (in_alias && end - p > 5 && !strncasecmp(p, "HD0:=", 5)) {
            const char *v = p + 5, *stop = v;
            while (stop < end && *stop != ';' && *stop != '\r') stop++;
            while (v < stop && (unsigned char)*v <= ' ') v++;
            old_length = alias_trimmed(v, (size_t)(stop - v));
            if (old_length >= sizeof(old)) old_length = 0;
            memcpy(old, v, old_length);
            old[old_length] = 0;
        }
        line = *end ? end + 1 : end;
    }
    in_alias = 0;
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n'), *p = line, *eq;
        if (!end) end = line + strlen(line);
        size_t cr = end > line && end[-1] == '\r';
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (*p == '[') in_alias = end - p >= 7 && !strncasecmp(p, "[alias]", 7);
        /* HD0:=, CD1:= ... CD6:= */
        if (in_alias && *p != '[' && *p != ';' && (eq = memchr(p, '=', (size_t)(end - p))) && eq > p && eq[-1] == ':') {
            pc5_buf_printf(out, "%.*s", (int)(eq + 1 - line), line);
            changed |= alias_value(drive, eq + 1, (size_t)(end - cr - eq - 1), old, old_length, game, out);
            pc5_buf_puts(out, cr ? "\r" : "");
        } else {
            pc5_buf_printf(out, "%.*s", (int)(end - line), line);
        }
        if (*end) pc5_buf_puts(out, "\n");
        line = *end ? end + 1 : end;
    }
    return changed;
}

/* ini's [Alias] lines (its text), "HD0:=...; CD1:=...", appended to shown. */
static void alias_lines(const char *name, const char *text, Pc5Buf *shown)
{
    int in_alias = 0, first = 1;

    pc5_buf_printf(shown, "%s%s:", shown->len ? "; " : "", name);
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n'), *p = line, *stop;
        if (!end) end = line + strlen(line);
        stop = end > line && end[-1] == '\r' ? end - 1 : end;
        while (p < stop && (*p == ' ' || *p == '\t')) p++;
        if (*p == '[') in_alias = stop - p >= 7 && !strncasecmp(p, "[alias]", 7);
        else if (in_alias && p < stop && *p != ';' && memchr(p, '=', (size_t)(stop - p))) {
            pc5_buf_printf(shown, "%s %.*s", first ? "" : ",", (int)(stop - p), p);
            first = 0;
        }
        line = *end ? end + 1 : end;
    }
}

int pc5_prefix_infinity_aliases(const char *root, const char *prefix, const char *program, Pc5Buf *shown)
{
    char drive[PC5_PATH], dir[PC5_PATH], inside[PC5_PATH], top[PC5_PATH], game[PC5_PATH], file[PC5_PATH];
    const char *slash = program ? strrchr(program, '/') : NULL;
    Pc5Info info;
    int changed = 0;

    alias_why.len = 0;
    alias_usb_windows[0] = alias_usb_host[0] = 0;
    if (!prefix || !prefix[0] || !strcmp(prefix, "default") || !slash) return 0;
    if (pc5_format(drive, sizeof(drive), "%s/prefixes/%s/drive_c/", root, prefix) ||
        (size_t)(slash - program) >= sizeof(dir))
        return 0;
    memcpy(dir, program, (size_t)(slash - program));
    dir[slash - program] = 0;
    /* The program's folder as Windows sees it, as for the installer keys: on C:, a game played
     * from a USB drive at C:\Games\<folder> too. */
    if (!strncmp(dir, drive, strlen(drive))) {
        pc5_copy(inside, sizeof(inside), dir + strlen(drive));
    } else {
        size_t n;
        if (pc5_info_read(root, prefix, &info) || pc5_game_folder(root, prefix, top, sizeof(top))) return 0;
        n = strlen(top);
        if (strncmp(dir, top, n) || (dir[n] && dir[n] != '/') ||
            pc5_format(inside, sizeof(inside), "Games/%s%s", info.folder, dir + n))
            return 0;
        if (strlen(top) < sizeof(alias_usb_host) &&
            !pc5_format(alias_usb_windows, sizeof(alias_usb_windows), "C:\\Games\\%s", info.folder))
            pc5_copy(alias_usb_host, sizeof(alias_usb_host), top);
        else
            alias_usb_windows[0] = alias_usb_host[0] = 0;
    }
    if (pc5_format(game, sizeof(game), "C:\\%s\\", inside)) return 0;
    for (char *c = game; *c; c++) {
        if (*c == '/') *c = '\\';
        if ((unsigned char)*c >= 0x80) return 0;   /* the ini is read in the console's code page: ASCII only */
    }
    if (!windows_folder_exists(drive, game))
        pc5_buf_printf(&alias_why, "the game's folder %s isn't found under %s", game, drive);
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return 0;
    while ((e = readdir(d))) {
        Pc5Buf text = { 0 }, out = { 0 };
        if (!pc5_ends_with_ci(e->d_name, ".ini") || pc5_format(file, sizeof(file), "%s/%s", dir, e->d_name) ||
            !pc5_is_file(file) || pc5_read_file(file, &text, 256 * 1024) || pc5_buf_terminate(&text)) {
            pc5_buf_free(&text);
            continue;
        }
        int infinity = holds_ci((const char *)text.data, "[alias]") && holds_ci((const char *)text.data, "hd0:=");
        if (infinity && alias_ini(drive, (const char *)text.data, game, &out) && out.data && !pc5_buf_terminate(&out)) {
            /* The ini as it was, kept once beside it (<name>.ini.pc5-old). */
            char kept[PC5_PATH];
            if (pc5_format(kept, sizeof(kept), "%s.pc5-old", file) ||
                (!pc5_exists(kept) && pc5_write_file(kept, text.data, text.len)) ||
                pc5_write_file(file, out.data, out.len))
                changed = -1;
            else if (changed >= 0)
                changed = 1;
        }
        /* What the game finds its data by, for its log. */
        if (infinity && shown) alias_lines(e->d_name, out.data && changed >= 0 ? (const char *)out.data : (const char *)text.data, shown);
        pc5_buf_free(&text);
        pc5_buf_free(&out);
    }
    closedir(d);
    return changed;
}

const char *pc5_prefix_infinity_aliases_why(void)
{
    return alias_why.len && !pc5_buf_terminate(&alias_why) ? (const char *)alias_why.data : "";
}

/* ---- the runtime's copy ------------------------------------------------------------------- */

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

/* 1 when a DLL beside the program is a .NET one (a C++ library for .NET a native game loads,
 * as an Unreal Engine game's speech): it needs the runtime as a .NET program does. */
static int beside_dotnet(const char *program)
{
    char dir[PC5_PATH], path[PC5_PATH];
    const char *slash = strrchr(program, '/');
    int found = 0, looked = 0;
    DIR *d;
    struct dirent *e;

    if (!slash || (size_t)(slash - program) >= sizeof(dir)) return 0;
    memcpy(dir, program, (size_t)(slash - program));
    dir[slash - program] = 0;
    if (!(d = opendir(dir))) return 0;
    while (!found && looked < 1000 && (e = readdir(d))) {
        Pc5PeInfo pe;
        if (!pc5_ends_with_ci(e->d_name, ".dll")) continue;
        looked++;
        if (!pc5_format(path, sizeof(path), "%s/%s", dir, e->d_name) && !pc5_pe_read(path, &pe) &&
            (pe.imports & PC5_IMPORT_DOTNET))
            found = 1;
    }
    closedir(d);
    return found;
}

int pc5_runtime_begin(Pc5Runtime *runtime, const char *root, const char *app, const char *program)
{
    char version[32], done[PC5_PATH], list[PC5_PATH];
    Pc5PeInfo pe;
    int dotnet;

    memset(runtime, 0, sizeof(*runtime));
    if (!program || pc5_pe_read(program, &pe)) return 0;
    dotnet = (pe.imports & PC5_IMPORT_DOTNET) != 0;
    mono_version(app, version, sizeof(version));
    if (!version[0]) return 0;
    if (pc5_format(runtime->from, sizeof(runtime->from), "%s/pc5/mono", app) ||
        pc5_format(runtime->to, sizeof(runtime->to), "%s/pc5/mono-%s", root, version) ||
        pc5_format(done, sizeof(done), "%s/.complete", runtime->to) ||
        pc5_format(list, sizeof(list), "%s/pc5/mono.list", app)) {
        snprintf(runtime->error, sizeof(runtime->error), N_("The app's path is too long."));
        return -1;
    }
    if (pc5_exists(done)) return 0;
    if (!dotnet && !beside_dotnet(program)) return 0;
    if (pc5_read_file(list, &runtime->list, 16u << 20) || pc5_buf_terminate(&runtime->list) || pc5_mkdirs(runtime->to)) {
        snprintf(runtime->error, sizeof(runtime->error), N_("PC5 can't read the app's .NET runtime."));
        pc5_buf_free(&runtime->list);
        return -1;
    }
    for (size_t i = 0; i < runtime->list.len; i++) {
        if (runtime->list.data[i] == '\n') {
            runtime->list.data[i] = 0;
            runtime->total++;
        }
    }
    return 1;
}

int pc5_runtime_step(Pc5Runtime *runtime, int budget_ms)
{
    uint64_t until = now_ms() + (uint64_t)(budget_ms > 0 ? budget_ms : 1);
    char from[PC5_PATH], to[PC5_PATH], part[PC5_PATH];

    while (runtime->at < runtime->list.len) {
        const char *line = (const char *)runtime->list.data + runtime->at;
        size_t n = strlen(line);
        runtime->at += n + 1;
        if (!n) continue;
        if (pc5_format(from, sizeof(from), "%s/%s", runtime->from, line) ||
            pc5_format(to, sizeof(to), "%s/%s", runtime->to, line) || pc5_format(part, sizeof(part), "%s.pc5-part", to)) {
            snprintf(runtime->error, sizeof(runtime->error), N_("A path of the .NET runtime is too long."));
            return -1;
        }
        if (line[n - 1] == '/') {
            if (pc5_mkdirs(to)) {
                snprintf(runtime->error, sizeof(runtime->error), N_("PC5 can't make the .NET runtime's folders: is the console full?"));
                return -1;
            }
        } else {
            char folder[PC5_PATH];
            pc5_copy(folder, sizeof(folder), to);
            *strrchr(folder, '/') = 0;   /* its folder, should the list not name it */
            if (!pc5_is_file(from)) {
                /* Not a full disk: the app's own copy lacks it (copied off a PC without it). */
                const char *name = strrchr(line, '/');
                snprintf(runtime->error, sizeof(runtime->error),
                         N_("The app's .NET runtime has no %.80s. Copy the PPSA11018 folder to the console again."),
                         name ? name + 1 : line);
                return -1;
            }
            if (pc5_mkdirs(folder) || copy_file(from, part) || rename(part, to)) {
                unlink(part);
                snprintf(runtime->error, sizeof(runtime->error), N_("PC5 can't copy the .NET runtime: is the console full?"));
                return -1;
            }
        }
        runtime->done++;
        if (now_ms() >= until) return 0;
    }
    if (pc5_format(to, sizeof(to), "%s/.complete", runtime->to) || pc5_write_file(to, "", 0)) {
        snprintf(runtime->error, sizeof(runtime->error), N_("PC5 can't finish the .NET runtime's copy."));
        return -1;
    }
    return 1;
}

void pc5_runtime_end(Pc5Runtime *runtime)
{
    pc5_buf_free(&runtime->list);
}

int pc5_game_env(const char *root, const char *prefix, char *names, size_t size)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    int set = 0;

    if (names && size) names[0] = 0;
    if (!prefix || !prefix[0] || pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/env.txt", root, prefix) ||
        pc5_read_file(path, &text, 64 * 1024) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return 0;
    }
    for (char *line = (char *)text.data, *next; line && *line && set < PC5_GAME_ENV_MAX; line = next) {
        char *equals, *end;
        size_t n;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        while (*line == ' ' || *line == '\t') line++;
        for (end = line + strlen(line); end > line && (end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t'); end--) {}
        *end = 0;
        if (!line[0] || line[0] == '#' || !(equals = strchr(line, '='))) continue;
        *equals = 0;
        for (n = strlen(line); n && (line[n - 1] == ' ' || line[n - 1] == '\t'); n--) line[n - 1] = 0;
        char *value = equals + 1;
        while (*value == ' ' || *value == '\t') value++;
        if (!pc5_game_env_name_ok(line)) continue;
        if (setenv(line, value, 1)) continue;
        set++;
        if (names && size) {
            size_t at = strlen(names);
            snprintf(names + at, size - at, "%s%s", at ? "," : "", line);
        }
    }
    pc5_buf_free(&text);
    return set;
}

int pc5_game_env_name_ok(const char *name)
{
    /* What Wine, prospero-win and PC5 set themselves, and what finds programs and libraries. */
    static const char *const kept[] = { "WINE", "PW_", "LD_", "PS5", "PC5" };
    /* ... except prospero-win's per-frame profile, for finding what slows a game down
     * (docs/cs-thread-profile.md), whose switches only add lines to the log, and how long a
     * wait spins before it sleeps (Wine patch 0998; 0 off), and how long the pointer stays on
     * screen unused (Wine patch 0999; 0 always), and turning off read-ahead (Wine patch 1001; 0 off),
     * and the GiB of the high area left to a program's own addresses (Wine patch 1042: an Xbox 360
     * recompilation's guest memory, gtav-recomp, #779), and Direct system calls (Wine patch 1069),
     * and reading data files instead of mapping them (Wine patch 1100), and keeping Wine's own heap
     * out of direct memory (prospero-win's heap backing), and keeping freed memory back before it is
     * used again, for a game that uses an object just after freeing it (Wine patch 1113, #866), and
     * turning demand-commit on or off for a game (Wine patch 1107: on for 64-bit programs). */
    static const char *const profile[] = { "PW_NATIVE_PROFILE", "PW_VK_RADV_PROFILE", "PW_VK_RADV_EVENT_US",
                                           "PW_NATIVE_SLOW_SYSCALL_US", "WINE_PS5_SYNC_SPIN_US",
                                           "WINE_PS5_CURSOR_IDLE_MS", "WINE_PS5_READ_AHEAD",
                                           "WINE_PS5_HIGH_FREE_GIB", "WINE_PS5_NO_SELF_HANDOFF", "WINE_PS5_SUD",
                                           "WINE_PS5_READ_VIEWS", "WINE_PS5_HEAP_FLEXIBLE", "WINE_HEAP_DELAY_FREE",
                                           "WINE_PS5_DEMAND_COMMIT", "WINE_PS5_FILE_DROP",
                                           "WINE_PS5_FILE_LAZY_MB", "WINE_PS5_FILE_KEEP_FREE_MB" };
    for (size_t i = 0; i < sizeof(profile) / sizeof(profile[0]); i++)
        if (!strcmp(name, profile[i])) return 1;
    if (!name[0] || strlen(name) > 64 || !((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z') ||
                                           name[0] == '_'))
        return 0;
    for (const char *c = name; *c; c++)
        if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_')) return 0;
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++)
        if (!strncasecmp(name, kept[i], strlen(kept[i]))) return 0;
    return pc5_casecmp(name, "PATH") && pc5_casecmp(name, "HOME") && pc5_casecmp(name, "TMPDIR");
}

/* The folders in the game's pc5/path.txt (one a line, as Windows writes them), each once,
 * after what path has, ';' between. */
static void redist_path(const char *root, const char *prefix, char *path, size_t size)
{
    char file[PC5_PATH];
    Pc5Buf text = { 0 };
    if (!prefix || !prefix[0] || !strcmp(prefix, "default") ||
        pc5_format(file, sizeof(file), "%s/prefixes/%s/pc5/path.txt", root, prefix) || !pc5_is_file(file) ||
        pc5_read_file(file, &text, 65536) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return;
    }
    for (char *line = (char *)text.data, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (!n || strchr(line, ';')) continue;
        /* Once: not when path has it already. */
        int had = 0;
        for (const char *at = path; *at && !had;) {
            const char *end = strchr(at, ';');
            size_t len = end ? (size_t)(end - at) : strlen(at);
            had = len == n && !strncasecmp(at, line, n);
            at = end ? end + 1 : at + len;
        }
        size_t used = strlen(path);
        if (!had && used + n + 2 < size) snprintf(path + used, size - used, "%s%s", used ? ";" : "", line);
    }
    pc5_buf_free(&text);
}

void pc5_game_begin(Pc5GameSession *game, const Pc5GameOps *ops, const char *root, const char *app,
                    const char *prefix, const char *title)
{
    memset(game, 0, sizeof(*game));
    game->ops = *ops;
    pc5_settings_load(root, &game->settings);
    pc5_copy(game->app, sizeof(game->app), app ? app : "");
    pc5_copy(game->title, sizeof(game->title), title ? title : "");
    game->cover_tint = cover_tint(root, prefix ? prefix : "");
    pc5_copy(game->root, sizeof(game->root), root ? root : "");
    pc5_copy(game->prefix, sizeof(game->prefix), prefix ? prefix : "");
    /* The console's kernel messages with the game's log, from now (pc5_logs.h). */
    if (root && root[0]) pc5_kmsg_start(root, ops->log);
    game->light_target = bright(game->cover_tint);
    game->trigger_amplitude = 0;
    game->resistance = game->settings.triggers == PC5_TRIGGERS_RESISTANCE || game->settings.triggers == PC5_TRIGGERS_BOTH;
    if (prefix && app && app[0]) {
        int media = pc5_prefix_media(root, prefix, app);
        if (media) say(game, "PC5 prefix media %s", media > 0 ? "registered" : "registration failed");
        int system = pc5_prefix_system(root, prefix, app);
        if (system) say(game, "PC5 prefix system files %s %d", system > 0 ? "added" : "failed", system > 0 ? system : 0);
        int dxvk = pc5_prefix_dxvk(root, prefix, app);
        if (dxvk) say(game, "PC5 prefix DXVK %s", dxvk > 0 ? "updated" : "update failed");
        int dotnet = pc5_prefix_dotnet(root, prefix, app);
        if (dotnet) say(game, "PC5 prefix .NET %s", dotnet > 0 ? "updated" : "update failed");
        int fonts = pc5_prefix_fonts(root, prefix, app);
        if (fonts) say(game, "PC5 prefix fonts %s", fonts > 0 ? "named" : "naming failed");
        int arial = pc5_prefix_arial(root, prefix, app);
        if (arial) say(game, "PC5 prefix Arial files %s %d", arial > 0 ? "added" : "failed", arial > 0 ? arial : 0);
        int versions = pc5_prefix_versions(root, prefix);
        if (versions) say(game, "PC5 prefix Windows versions %s", versions > 0 ? "added" : "failed");
        int web = pc5_prefix_web_files(root, prefix);
        if (web) say(game, "PC5 prefix web game files cut short by an earlier start put right: %d", web);
        int runtimes = pc5_prefix_runtimes(root, prefix);
        if (runtimes) say(game, "PC5 prefix Visual C++ 2010-2013 runtimes %s", runtimes > 0 ? "recorded" : "failed");
        long processors = sysconf(_SC_NPROCESSORS_ONLN);
        int hardware = pc5_prefix_hardware(root, prefix, "", processors > 0 ? (int)processors : 8);
        if (hardware) say(game, "PC5 prefix processor keys %s", hardware > 0 ? "added" : "failed");
        char started[PC5_PATH];
        unsetenv("PC5_DISK_FREE_2GB");
        if (!pc5_game_program(root, prefix, started, sizeof(started))) {
            int installs = pc5_prefix_installs(root, prefix, started);
            if (installs) say(game, "PC5 prefix installer keys %s", installs > 0 ? "added" : "failed");
            int settings = pc5_prefix_web_settings(started);
            if (settings) say(game, "PC5 web game settings cut short by an earlier start %s", settings > 0 ? "put back as shipped" : "couldn't be put back");
            int java = pc5_prefix_java_options(started);
            if (java) say(game, "PC5 Java options in the game's launcher config %s", java > 0 ? "changed to ones that work here (the original kept as .pc5-original)" : "couldn't be changed");
            Pc5Buf shown = { 0 };
            int aliases = pc5_prefix_infinity_aliases(root, prefix, started, &shown);
            if (aliases) say(game, "PC5 Infinity Engine [Alias] paths %s", aliases > 0 ? "put on the game's folder" : "failed");
            if (shown.len && !pc5_buf_terminate(&shown)) say(game, "PC5 Infinity Engine [Alias] in %.600s", (const char *)shown.data);
            if (shown.len && pc5_prefix_infinity_aliases_why()[0])
                say(game, "PC5 Infinity Engine [Alias] left as they were: %.600s", pc5_prefix_infinity_aliases_why());
            /* An Infinity Engine game multiplies the free space in 32 bits and, on a big drive, can
             * find too little ("Not enough hard drive space to continue", #746): Windows 9x's cap
             * of 2 GB, on any drive (Wine patches 1056, 1057). */
            if (shown.len) {
                setenv("PC5_DISK_FREE_2GB", "1", 1);
                say(game, "PC5 Infinity Engine free disk space shown as at most 2 GB");
            }
            pc5_buf_free(&shown);
            /* A game from GOG: its install script's registry and INI values (and the first time its
             * support files), with its folder as Windows sees it (pc5_gog.h). */
            char gog_dir[PC5_PATH], gog_windows[PC5_PATH];
            if (!pc5_game_folder(root, prefix, gog_dir, sizeof(gog_dir)) && pc5_gog_installed_product(gog_dir)) {
                const char *folder = strrchr(gog_dir, '/');
                if (!pc5_format(gog_windows, sizeof(gog_windows), "C:\\Games\\%s", folder ? folder + 1 : gog_dir)) {
                    int gog = pc5_gog_before_play(root, prefix, gog_dir, gog_windows);
                    if (gog) say(game, "PC5 GOG install script %s %d", gog > 0 ? "values set" : "partly failed", gog > 0 ? gog : 0);
                }
            }
            /* Any game from GOG, however it came: GOG's install key with its folder, which a launcher
             * may read to find its game (Telltale's episode menus, #994). */
            if (!pc5_game_folder(root, prefix, gog_dir, sizeof(gog_dir))) {
                const char *folder = strrchr(gog_dir, '/');
                if (!pc5_format(gog_windows, sizeof(gog_windows), "C:\\Games\\%s", folder ? folder + 1 : gog_dir)) {
                    int key = pc5_gog_folder_registry(root, prefix, gog_dir, gog_windows);
                    if (key) say(game, "PC5 GOG install key %s %d", key > 0 ? "written" : "failed", key > 0 ? key : 0);
                    char keys_found[600];
                    if (pc5_gog_folder_registry_found(keys_found, sizeof(keys_found))[0])
                        say(game, "PC5 GOG install keys: %s", keys_found);
                }
            }
            if (!pc5_game_folder(root, prefix, gog_dir, sizeof(gog_dir))) {
                /* A Steam game's install script: its Registry section, as Steam applies it on the
                 * first start (Fallout: New Vegas's launcher looks for its Installed Path). */
                const char *folder = strrchr(gog_dir, '/');
                if (!pc5_format(gog_windows, sizeof(gog_windows), "C:\\Games\\%s", folder ? folder + 1 : gog_dir)) {
                    int steam = pc5_prefix_steam_script(root, prefix, gog_dir, gog_windows);
                    if (steam) say(game, "PC5 Steam install script registry %s %d", steam > 0 ? "values set" : "partly failed", steam > 0 ? steam : 0);
                }
                int heap = pc5_dotnet_heap_limit(gog_dir);
                if (heap) say(game, "PC5 .NET heap limit %s %d", heap > 0 ? "written into the game's runtimeconfig" : "failed", heap > 0 ? heap : 0);
            }
            int harvested = pc5_prefix_dx9_cabs(root, prefix, started);
            if (harvested) say(game, "PC5 DirectX cabinets %s %d", harvested > 0 ? "extracted" : "failed", harvested > 0 ? harvested : 0);
        }
        int dx9 = pc5_prefix_dx9(root, prefix);
        if (dx9) say(game, "PC5 prefix DirectX files %s %d", dx9 > 0 ? "added" : "failed", dx9 > 0 ? dx9 : 0);
        if (!pc5_game_program(root, prefix, started, sizeof(started))) {
            char missing[160], dotnet[64];
            int config = pc5_dotnet_config(started, dotnet, sizeof(dotnet));
            if (config > 0) say(game, "PC5 .NET version written beside the program, in its .config: %s", dotnet);
            else if (config < 0) say(game, "PC5 .NET version for the program's .config failed (%s)", dotnet);
            int xact = pc5_prefix_xact(root, prefix, started, missing, sizeof(missing));
            if (xact == -2)
                say(game, "PC5 this game's sound needs Microsoft's XACT, which pc5/dx9 doesn't have (%s): "
                          "put Microsoft's DirectX End-User Runtime (directx_Jun2010_redist.exe) there",
                    missing);
            else if (xact)
                say(game, "PC5 Microsoft's XACT for this game %s %d", xact > 0 ? "added" : "failed", xact > 0 ? xact : 0);
        }
    }
    /* Frame generation and the aspect ratio, which libvulkan.prx reads from the
     * environment (the picture of a game drawn on the CPU follows its profile's
     * scaling), a 32-bit game's address space, which Wine does (patch 0921:
     * 4 GB for any program unless PW_LARGE_ADDRESS_AWARE=0, which Auto sets: then only for one
     * whose large-address flag asks for it, as on Windows), and CPU sharing, which Wine's server
     * reads (patch 0882, WINE_PS5_SCHED=1; the profile says it too, but PC5 writes
     * only the profiles of the games it installed). */
    int memory_4gb = 0, stretch = 0, ultrawide = 0, ultrawide_width = 0, ultrawide_height = 0, cpu_sharing = 0, cpu_cores = 0, video_memory_full = 0, video_memory_mb = 0, pointer_hide = 0;
    int surround = 0, direct_syscalls = 0, steam_online = 0, read_files = 0;
    game->create_kept = 0;
    game->fps_cap = 0;
    if (prefix && prefix[0]) {
        Pc5Controls controls;
        pc5_controls_load(root, prefix, &controls);
        game->frame_generation = controls.frame_generation;
        game->fps_cap = controls.fps_cap;
        memory_4gb = controls.memory_4gb;
        stretch = controls.stretch;
        ultrawide = controls.resolution == 3 || controls.resolution == 4;
        ultrawide_width = controls.resolution == 4 ? 2560 : 3440;
        ultrawide_height = controls.resolution == 4 ? 1080 : 1440;
        cpu_sharing = controls.cpu_sharing;
        cpu_cores = controls.cpu_cores;
        video_memory_full = controls.video_memory_full;
        video_memory_mb = controls.video_memory_mb >= 512 && controls.video_memory_mb <= 6144 ? controls.video_memory_mb : 0;
        pointer_hide = controls.pointer_hide;
        surround = controls.surround;
        direct_syscalls = controls.direct_syscalls;
        read_files = controls.read_files;
        steam_online = controls.steam_online && !controls.steam_off;
        /* A two-finger click mapped to a key (Keyboard & mouse): the game's, not PC5's keyboard. */
        game->create_kept = controls.create_kept && controls.mode != PC5_PAD_KEYBOARD;
        game->two_finger_key = controls.mode == PC5_PAD_KEYBOARD &&
                               strcmp(pc5_keys[controls.key[PC5_TWO_FINGER] % pc5_key_count].name, "none");
    }
    /* The mouse pointer as the game shows it, unless its Controller page says it hides when
     * unused (Wine patch 0999: 0 never hides). A game's env.txt, applied after, can say too. */
    setenv("WINE_PS5_CURSOR_IDLE_MS", pointer_hide ? "5000" : "0", 1);
    /* A USB keyboard types as the layout of PC5's language (Wine patch 0992), unless Settings ›
     * System › Keyboard layout says US. The controller's keys are the same under any layout. */
    {
        const char *layout = game->settings.keyboard_us ? "us"
                             : pc5_keyboard_layout(game->settings.language,
                                                   game->ops.console_language ? game->ops.console_language() : -1);
        setenv("WINE_PS5_KEYBOARD", layout, 1);
        say(game, "PC5 keyboard layout=%s", layout);
    }
    /* Video memory: the console's 12 GB are shared between the game and its graphics, but
     * DXGI said 8 GB were the graphics' own, and a Direct3D 11 or 12 game that sized its
     * textures to that ran the console out of memory. Auto tells it 4 GB (DXVK's dxgi, with
     * patches/dxvk 0005 for the budget), a size chosen that size (2 GB to 6 GB; 512 MB to 3 GB
     * for a 32-bit game); Full the whole heap.
     * A game's env.txt, applied after, can set DXVK_CONFIG itself. */
    {
        /* With the DXVK options of a game PC5 knows (pc5_known_dxvk: GTA IV's), and those a game
         * needs for what its program has in it (pc5_program_dxvk: Unreal Engine's video player). */
        char dxvk_config[256] = "", program[PC5_PATH];
        const int found = prefix && prefix[0] && !pc5_game_program(root, prefix, program, sizeof(program));
        const char *known = found ? pc5_known_dxvk(program) : NULL;
        const char *needed = found ? pc5_program_dxvk(root, prefix, program) : NULL;
        if (!video_memory_full)
            snprintf(dxvk_config, sizeof(dxvk_config), "dxgi.maxDeviceMemory = %d",
                     video_memory_mb ? video_memory_mb : 4096);
        if (known) {
            size_t n = strlen(dxvk_config);
            snprintf(dxvk_config + n, sizeof(dxvk_config) - n, "%s%s", n ? "; " : "", known);
            say(game, "PC5 DXVK options for this game: %s", known);
        }
        if (needed) {
            size_t n = strlen(dxvk_config);
            snprintf(dxvk_config + n, sizeof(dxvk_config) - n, "%s%s", n ? "; " : "", needed);
            say(game, "PC5 DXVK options for what this game has in it: %s", needed);
        }
        if (dxvk_config[0]) setenv("DXVK_CONFIG", dxvk_config, 1);
        else unsetenv("DXVK_CONFIG");
    }
    /* Read data files (Manage): a game's data files copied into memory instead of mapped (Wine
     * patch 1100; Path of Exile 2 needs it, #905), only for a game whose switch is On, as the
     * copy doesn't see what is written to the file later. A game's env.txt, applied after, can
     * set WINE_PS5_READ_VIEWS too. */
    if (read_files) {
        setenv("WINE_PS5_READ_VIEWS", "1", 1);
        say(game, "PC5 this game's data files are read into memory, not mapped");
    } else
        unsetenv("WINE_PS5_READ_VIEWS");
    /* Resolution 2560x1080 or 3440x1440: the console is asked for that HDMI mode, for an
     * ultrawide monitor. With 120 Hz output on (Settings), the 119.88 Hz mode first (modes 83
     * and 84); refused, the 59.94 Hz one (modes 80 and 81), and 120 Hz output is off for the
     * game. Refused too, nothing changes: the picture is shown in 16:9, as Aspect ratio says,
     * and 120 Hz output stays as Settings say. Accepted, RADV looks whether the output has that
     * size, and draws for it (patches/radv 0021 and 0022). At 59.94 Hz, 120 Hz output is off with it. */
    int hdmi_ultrawide = 0, hdmi_ultrawide_120 = 0;
    if (ultrawide && game->ops.hdmi_ultrawide) {
        int rc = 0;
        if (game->settings.high_refresh) {
            rc = game->ops.hdmi_ultrawide(ultrawide_width, ultrawide_height, 1);
            hdmi_ultrawide = hdmi_ultrawide_120 = rc == 0;
            say(game, "PC5 HDMI %dx%d@119.88 %s rc=0x%08x%s", ultrawide_width, ultrawide_height,
                hdmi_ultrawide ? "accepted" : "refused", (unsigned)rc,
                hdmi_ultrawide ? "" : ": trying 59.94 Hz");
        }
        if (!hdmi_ultrawide) {
            rc = game->ops.hdmi_ultrawide(ultrawide_width, ultrawide_height, 0);
            hdmi_ultrawide = rc == 0;
            say(game, "PC5 HDMI %dx%d@59.94 %s rc=0x%08x%s", ultrawide_width, ultrawide_height,
                hdmi_ultrawide ? "accepted" : "refused", (unsigned)rc,
                hdmi_ultrawide ? (game->settings.high_refresh ? ": 120 Hz output off for this game" : "")
                               : ": the output stays 16:9");
        }
    }
    if (hdmi_ultrawide) setenv("PW_PC5_HDMI_UW", ultrawide_width == 2560 ? "2560x1080" : "3440x1440", 1);
    else unsetenv("PW_PC5_HDMI_UW");
    const int high_refresh = game->settings.high_refresh && (!hdmi_ultrawide || hdmi_ultrawide_120);
    /* One generator at most: PC5's own (PW_PC5_FRAMEGEN=1; 60 -> 120, or 30 -> 60 at 60 Hz) or
     * MihawkGen at three pictures a frame (PW_FRAMEGEN=3; 40 -> 120). That one only with 120 Hz
     * output: without, it would be 30 -> 60 as PC5's own is, and the menu shows it as that. */
    const int generator = game->frame_generation == 2 && !high_refresh ? 1 : game->frame_generation;
    if (generator == 1) setenv("PW_PC5_FRAMEGEN", "1", 1);
    else unsetenv("PW_PC5_FRAMEGEN");
    if (generator == 2) setenv("PW_FRAMEGEN", "3", 1);
    else unsetenv("PW_FRAMEGEN");
    /* Frame rate cap: RADV's presenter shows a frame no sooner than its turn at that rate
     * (patches/radv 0013). Not with frame generation, which sets the rate itself. */
    char fps_cap[8];
    snprintf(fps_cap, sizeof(fps_cap), "%d", game->fps_cap);
    if (!generator && (game->fps_cap == 30 || game->fps_cap == 40 || game->fps_cap == 60)) setenv("PW_PC5_FPS_CAP", fps_cap, 1);
    else unsetenv("PW_PC5_FPS_CAP");
    /* 120 Hz output: RADV opens the display at 119.88 Hz where the TV takes it (patches/radv 0004),
     * the title tells Wine (WINE_PS5_REFRESH); "0" keeps it at 60 Hz. */
    setenv("PW_PC5_HIGH_REFRESH", high_refresh ? "1" : "0", 1);
    /* Programs a game starts: off for every game until a started program no longer takes PC5
     * down with it (2.3.7 on a 9.00 console); its setting is kept but not shown. The title would
     * start them for Wine (pc5_children.h). */
    setenv("PW_PC5_CHILDREN", "0", 1);
    /* A game's Windows language is PC5's (Settings › Language): the chosen one's, or with System
     * default the console's, which the title takes itself (PW_PC5_LOCALE empty). A game without
     * the console's language may show its text's names instead (Bastion in Turkish): PC5 set to
     * English starts it in English. */
    {
        const char *locale = game->settings.language[0] ? pc5_language_locale(game->settings.language) : NULL;
        setenv("PW_PC5_LOCALE", locale ? locale : "", 1);
    }
    if (stretch) setenv("PW_PC5_STRETCH", "1", 1);
    else unsetenv("PW_PC5_STRETCH");
    /* Mesa's multipart shader cache defaults to 50 partitions, holding 200 regular-file
     * descriptors open permanently (~80% of PS5's ~250 open-file limit) once shaders grow
     * across updates (Phantom Blade Zero #927). Cap at 4 partitions (16 FDs) while keeping
     * the full 1 GiB cache size (4 x 256 MiB). */
    setenv("MESA_DISK_CACHE_DATABASE_NUM_PARTS", "4", 0);
    /* A launcher that starts the game: Wine hands that program to PC5 (Wine patch 0923,
     * pc5_handoff_take), which starts it in the launcher's place. */
    char handoff[PC5_PATH], handoff_dir[PC5_PATH];
    if (prefix && prefix[0] && strcmp(prefix, "default") &&
        !pc5_handoff_env(root, prefix, handoff, sizeof(handoff), handoff_dir, sizeof(handoff_dir))) {
        unlink(handoff);   /* one left from before was never taken */
        setenv("PW_HANDOFF", handoff, 1);
        setenv("PW_HANDOFF_DIR", handoff_dir, 1);
    } else {
        unsetenv("PW_HANDOFF");
        unsetenv("PW_HANDOFF_DIR");
    }
    /* When this launch came from a launcher hand-off, tell Wine the launcher: its file name,
     * which CreateToolhelp32Snapshot lists (Wine patch 1082), and its path, command line and
     * working folder, which the program reads when it opens its parent (Wine patch 1125;
     * Red Dead Redemption 2, #874). */
    unsetenv("PW_HANDOFF_PARENT");
    unsetenv("PW_HANDOFF_PARENT_PATH");
    unsetenv("PW_HANDOFF_PARENT_COMMAND");
    unsetenv("PW_HANDOFF_PARENT_DIR");
    if (prefix && prefix[0] && strcmp(prefix, "default")) {
        static Pc5HandoffParent parent;
        if (pc5_handoff_parent(root, prefix, &parent)) {
            setenv("PW_HANDOFF_PARENT", parent.name, 1);
            if (parent.path[0]) setenv("PW_HANDOFF_PARENT_PATH", parent.path, 1);
            if (parent.command[0]) setenv("PW_HANDOFF_PARENT_COMMAND", parent.command, 1);
            if (parent.dir[0]) setenv("PW_HANDOFF_PARENT_DIR", parent.dir, 1);
            say(game, "PC5 hand-off parent=%s", parent.name);
        }
    }
    if (memory_4gb) unsetenv("PW_LARGE_ADDRESS_AWARE");
    else setenv("PW_LARGE_ADDRESS_AWARE", "0", 1);
    if (cpu_sharing) setenv("WINE_PS5_SCHED", "1", 1);
    else unsetenv("WINE_PS5_SCHED");
    /* CPU cores (Graphics): limit how many logical CPUs Wine reports (Wine patch 0958,
     * CPU_TOPOLOGY). 0 (All) leaves every PS5 core visible; env.txt, applied after, can
     * still set CPU_TOPOLOGY or WINE_CPU_TOPOLOGY itself. */
    unsetenv("WINE_CPU_TOPOLOGY");
    if (cpu_cores == 4) setenv("CPU_TOPOLOGY", "4:0,1,2,3", 1);
    else if (cpu_cores == 6) setenv("CPU_TOPOLOGY", "6:0,1,2,3,4,5", 1);
    else if (cpu_cores == 8) setenv("CPU_TOPOLOGY", "8:0,1,2,3,4,5,6,7", 1);
    else unsetenv("CPU_TOPOLOGY");
    /* Direct system calls (Manage): kstuff-ng's Syscall User Dispatch only for a game that asks
     * for it (Wine patches 1058 and 1069), as it sends every syscall of the game through kstuff. */
    if (direct_syscalls) setenv("WINE_PS5_SUD", "1", 1);
    else unsetenv("WINE_PS5_SUD");
    /* Sound output: the speakers the game is offered (Wine's audio driver) and, for 5.1 or 7.1,
     * the console's port in 7.1; the title plays stereo if the console won't open that. */
    setenv("WINE_PS5_SPEAKERS", surround == 2 ? "8" : surround == 1 ? "6" : "2", 1);
    /* DirectX 12 Ultimate feature level 12_2 for Forza Horizon 6 (bypasses FH204
     * "Your graphics card is not supported"); env.txt, applied after, can still override. */
    unsetenv("VKD3D_FEATURE_LEVEL");
    /* The game's program by name for Mesa, which matches its per-game options by it and has
     * none from the console (Wolfenstein: Youngblood's exact swapchain image count, patches/radv
     * 0019); env.txt, applied after, can still name another. After Playden's prospero-win
     * 460564d (https://github.com/leolobato/prospero-win). */
    unsetenv("MESA_PROCESS_NAME");
    if (prefix && prefix[0]) {
        char prog[PC5_PATH];
        if (!pc5_game_program(root, prefix, prog, sizeof(prog))) {
            const char *base = strrchr(prog, '/'), *back = strrchr(prog, '\\');
            if (back && (!base || back > base)) base = back;
            base = base ? base + 1 : prog;
            if (base[0]) {
                setenv("MESA_PROCESS_NAME", base, 1);
                say(game, "PC5 process name=%s", base);
            }
            if (pc5_ends_with_ci(prog, "forzahorizon6.exe")) {
                setenv("VKD3D_FEATURE_LEVEL", "12_2", 1);
                say(game, "PC5 Forza Horizon 6: VKD3D_FEATURE_LEVEL=12_2");
            } else if (pc5_ends_with_ci(prog, "from glory to goo.exe")) {
                /* From Glory To Goo's translation loader throws ArgumentNullException on
                 * unsupported locales like zh_CN, leaving all UI text and buttons blank (#805). */
                setenv("PW_PC5_LOCALE", "en_US.UTF-8", 1);
                say(game, "PC5 From Glory To Goo: PW_PC5_LOCALE=en_US.UTF-8");
            } else if (pc5_ends_with_ci(prog, "aot3.exe")) {
                /* Attack on Titan 3 checks TiledResourcesTier >= 2 under FL 12_1 and asserts
                 * "can't create resource" if Tier 1 is reported; FL 12_0 uses the Tier 1 path (#887). */
                setenv("VKD3D_FEATURE_LEVEL", "12_0", 1);
                say(game, "PC5 Attack on Titan 3: VKD3D_FEATURE_LEVEL=12_0");
            } else if (!pc5_casecmp(base, "bcr.exe") && !cpu_cores) {
                /* Bionic Commando Rearmed divides by zero as it starts when it sees more than 8
                 * processors, on a PC too (#1078); players there keep it to 4. CPU cores set to
                 * 6 or 8, or env.txt, still chooses. */
                setenv("CPU_TOPOLOGY", "4:0,1,2,3", 1);
                say(game, "PC5 Bionic Commando Rearmed: CPU_TOPOLOGY=4");
            }
        }
        /* A Godot 4 game PC5 starts with Direct3D 12 after it crashed in OpenGL, or with OpenGL
         * again when that didn't start either (#1037, pc5_profile_refresh gave it the options). */
        Pc5GodotDrawing godot = pc5_godot_drawing(root, prefix);
        char launch[512] = "";
        if (godot == PC5_GODOT_D3D12 &&
            (pc5_game_launch_options(root, prefix, launch, sizeof(launch)) || !pc5_godot_names_drawing(launch)))
            say(game, "PC5 Godot: d3d12 after an OpenGL crash");
        else if (godot == PC5_GODOT_OPENGL_AGAIN)
            say(game, "PC5 Godot: OpenGL again, as d3d12 didn't start either");
    }
    /* .NET Core / 5+ (CoreCLR) games: disable W^X dual-mapping, tiered JIT hot-patching, and
     * ReadyToRun native stubs that crash CoreCLR under Wine on PS5 (Superfighters Deluxe, #868/#870).
     * Applied before env.txt so a game's env.txt can still override any of these. */
    {
        char coreclr_dir[PC5_PATH];
        if (prefix && prefix[0] && !pc5_game_folder(root, prefix, coreclr_dir, sizeof(coreclr_dir)) &&
            pc5_dotnet_coreclr(coreclr_dir)) {
            setenv("DOTNET_EnableWriteXorExecute", "0", 1);
            setenv("DOTNET_TieredCompilation", "0", 1);
            setenv("DOTNET_ReadyToRun", "0", 1);
            say(game, "PC5 .NET CoreCLR defaults: DOTNET_EnableWriteXorExecute=0 DOTNET_TieredCompilation=0 DOTNET_ReadyToRun=0");
        } else {
            unsetenv("DOTNET_EnableWriteXorExecute");
            unsetenv("DOTNET_TieredCompilation");
            unsetenv("DOTNET_ReadyToRun");
        }
    }
    /* Run once more with detailed logging for its issue (pc5_detailed_set): its profile has the
     * channels already; said in the log (its report is then marked detailed, never counted, and
     * its whole log is sent for the issue), and taken: once. */
    {
        char debug[256];
        int issue;
        if (root && root[0] && prefix && prefix[0] && !pc5_detailed_take(root, prefix, debug, sizeof(debug), &issue))
            say(game, "PC5 detailed log issue=%d debug=%s", issue, debug[0] ? debug : "-");
    }
    /* The game's own settings it reads from its environment (pc5/env.txt, pc5_game.h). */
    {
        char names[512];
        int set = pc5_game_env(root, prefix, names, sizeof(names));
        if (set) say(game, "PC5 env.txt set=%d %s", set, names);
        /* A per-frame profile writes so much that the log's usual chunk holds only its last
         * few seconds: larger chunks, so a slow stretch is in what's kept. */
        if (set && game->ops.log_chunk &&
            (strstr(names, "PW_NATIVE_PROFILE") || strstr(names, "PW_VK_RADV_PROFILE") || strstr(names, "DXVK_CS_PROFILE"))) {
            game->ops.log_chunk((size_t)16 << 20);
            say(game, "PC5 log chunks of 16 MB for the profile");
        }
    }
    /* A Java game's launcher made with jpackage: its app folder in PATH from the start, which
     * Wine takes from WINEPATH (pc5_game_winepath); and the folders the game's redistributables
     * put in PATH (pc5_msi.h, pc5/path.txt). */
    char winepath[PC5_PATH + 40], path[2048] = "";
    if (prefix && prefix[0] && strcmp(prefix, "default") && !pc5_game_winepath(root, prefix, winepath, sizeof(winepath))) {
        pc5_copy(path, sizeof(path), winepath);
        say(game, "PC5 Java launcher: %s in PATH", winepath);
    }
    redist_path(root, prefix, path, sizeof(path));
    if (path[0]) setenv("WINEPATH", path, 1);
    else unsetenv("WINEPATH");

#ifdef PW_PC5
    /* The heartbeat while the game runs (PC5's screens aren't up): PC5 is open (pc5_play.h). */
    if (root && root[0] && app && app[0]) {
        pc5_net_ps5_init(app, game->ops.log);
        pc5_ping_start(root, pc5_net_random, game_ping_post);
    }
    unsetenv("PC5_STEAM_ONLINE_HOST");
    unsetenv("PC5_STEAM_ONLINE_PORT");
    unsetenv("PC5_STEAM_ONLINE_TOKEN");
    unsetenv("PC5_STEAM_ONLINE_APPID");
    if (steam_online && root && root[0] && prefix && prefix[0] && strcmp(prefix, "default")) {
        uint32_t steam_appid = 0;
        char folder[PC5_PATH], appid_path[PC5_PATH];
        if (!pc5_game_folder(root, prefix, folder, sizeof(folder)) &&
            !pc5_join(appid_path, sizeof(appid_path), folder, "steam_appid.txt"))
            steam_appid = read_steam_appid_file(appid_path);
        if (!steam_appid) {
            Pc5Identity ident;
            if (!pc5_identity_read(root, prefix, &ident) && ident.steam_appid)
                steam_appid = ident.steam_appid;
        }
        if (steam_appid) {
            pc5_net_ps5_init(app, game->ops.log);
            const Pc5SteamNet snet = { NULL, pc5_net_get, pc5_net_request, pc5_net_download,
                                       game_ws_open, game_ws_send, game_ws_recv, game_ws_close, pc5_net_random,
                                       game->ops.log };
            pc5_steam_store_init(root, &snet);
            if (pc5_steam_signed_in(NULL, 0)) {
                uint16_t port = 0;
                char token[64] = { 0 }, account[PC5_NAME] = { 0 }, err[256] = { 0 };
                uint64_t steamid = 0;
                game->steam_online = pc5_steam_online_start(steam_appid, 0, &port, token, sizeof(token),
                                                            &steamid, account, sizeof(account), err, sizeof(err));
                if (game->steam_online && port) {
                    char port_s[16], appid_s[16];
                    snprintf(port_s, sizeof(port_s), "%u", (unsigned)port);
                    snprintf(appid_s, sizeof(appid_s), "%u", steam_appid);
                    setenv("PC5_STEAM_ONLINE_HOST", "127.0.0.1", 1);
                    setenv("PC5_STEAM_ONLINE_PORT", port_s, 1);
                    setenv("PC5_STEAM_ONLINE_TOKEN", token, 1);
                    setenv("PC5_STEAM_ONLINE_APPID", appid_s, 1);
                    say(game, "PC5 Steam Online: ready on 127.0.0.1:%u appid=%u steamid=%llu account=%s",
                        (unsigned)port, steam_appid, (unsigned long long)steamid, account);
                } else {
                    say(game, "PC5 Steam Online: unavailable for appid=%u (%s)", steam_appid, err);
                }
            }
        }
    }
#endif
    say(game, "PC5 game fps=%d overlay=%#x corner=%d vibration=%d light=%d triggers=%d trigger_rumble=%d "
        "trigger_resistance=%d tint=%06x frame_generation=%d fps_cap=%d memory_32bit=%s aspect_ratio=%s cpu_sharing=%d cpu_cores=%d high_refresh=%d speakers=%d direct_system_calls=%d steam_online=%d",
        game->settings.fps,
        pc5_game_overlay_lines(&game->settings), (int)game->settings.fps_corner, game->settings.vibration,
        (int)game->settings.light_bar, (int)game->settings.triggers, game->settings.trigger_rumble,
        game->settings.trigger_resistance, (unsigned)game->cover_tint, game->frame_generation,
        game->frame_generation ? 0 : game->fps_cap, memory_4gb ? "4gb" : "auto",
        stretch ? "stretch" : "keep", cpu_sharing, cpu_cores, game->settings.high_refresh,
        surround == 2 ? 8 : surround == 1 ? 6 : 2, direct_syscalls, steam_online);
}

/* PC5's language from the app's folder: code as PC5 passed it. */
static void use_language(const char *app, const char *code)
{
    char path[PC5_PATH];
    if (code && code[0] && strcmp(code, "en") && !pc5_format(path, sizeof(path), "%s/pc5/lang", app))
        (void)pc5_i18n_use(path, code, NULL, NULL);
}

/* The fonts for the loading screen in the language in use: 0 when loaded. */
static int loading_fonts(const char *app, Pc5Fonts *fonts)
{
    char path[PC5_PATH];
    const Pc5Language *language;

    memset(fonts, 0, sizeof(*fonts));
    if (pc5_format(path, sizeof(path), "%s/pc5/fonts.bin", app) || pc5_fonts_load(fonts, path)) return -1;
    language = pc5_language(pc5_language_find(pc5_i18n_code()));
    if (language->cjk && !pc5_format(path, sizeof(path), "%s/pc5/fonts-%s.bin", app, pc5_i18n_code()))
        (void)pc5_fonts_extra(fonts, path);
    return 0;
}

int pc5_game_early_loading(const char *root, const char *app, const char *prefix, const char *title,
                           const char *language, const char *folder, uint32_t fade_ms,
                           void (*show)(const uint32_t *pixels, void *context), void *context,
                           void (*wait_ms)(uint32_t ms))
{
    Pc5Fonts fonts;
    Pc5Matrix *matrix;
    char own[PC5_PATH];
    int shown = -1;

    if (!app || !app[0] || !show) return -1;
    use_language(app, language);
    if (loading_fonts(app, &fonts)) memset(&fonts, 0, sizeof(fonts));
    if ((matrix = pc5_matrix_create(&fonts, title, 0))) {
        if (root && !pc5_loading_own(root, prefix, folder, title, prefix, own, sizeof(own)))
            (void)pc5_matrix_picture(matrix, own);
        /* from black: the matrix fades in over its first half second */
        for (uint32_t at = 0;; at += PC5_MATRIX_STEP_MS) {
            const uint32_t *pixels = pc5_matrix_step(matrix);
            if (!pixels) break;
            show(pixels, context);
            shown = 0;
            if (at >= fade_ms || !wait_ms) break;
            wait_ms(PC5_MATRIX_STEP_MS);
        }
        pc5_matrix_destroy(matrix);
    } else
        pc5_fonts_free(&fonts);
    pc5_i18n_end();   /* read again with the game's own loading screen */
    return shown;
}

void pc5_game_shown_before(Pc5GameSession *game)
{
    game->shown_before = 1;
}

void pc5_game_loading_setup(Pc5GameSession *game, const char *language, const char *folder)
{
    pc5_copy(game->language, sizeof(game->language), language ? language : "");
    pc5_copy(game->folder, sizeof(game->folder), folder ? folder : "");
}

const uint32_t *pc5_game_loading(Pc5GameSession *game, uint64_t now_ms)
{
    if (game->matrix_failed) return NULL;
    if (!game->matrix) {
        Pc5Fonts fonts;
        char own[PC5_PATH];
        if (game->language[0]) use_language(game->app, game->language);
        if (loading_fonts(game->app, &fonts)) say(game, "PC5 loading screen without its fonts: %s/pc5/fonts.bin", game->app);
        game->matrix = pc5_matrix_create(&fonts, game->title, (uint32_t)now_ms * 2654435761u);
        pc5_fonts_free(&fonts);
        if (!game->matrix) {
            game->matrix_failed = 1;
            say(game, "PC5 loading screen: out of memory");
            return NULL;
        }
        if (!pc5_loading_own(game->root, game->prefix, game->folder, game->title, game->prefix, own, sizeof(own)))
            say(game, "PC5 loading picture %s: %s", own, pc5_matrix_picture(game->matrix, own) ? "not readable" : "shown");
        if (game->shown_before) pc5_matrix_at_once(game->matrix);   /* it is already on the screen */
        game->matrix_at = 0;
    }
    if (game->matrix_at && now_ms < game->matrix_at) return NULL;
    game->matrix_at = now_ms + PC5_MATRIX_STEP_MS;
    return pc5_matrix_step(game->matrix);
}

void pc5_game_loading_done(Pc5GameSession *game)
{
    pc5_matrix_destroy(game->matrix);
    game->matrix = NULL;
    game->matrix_failed = 1;   /* not again */
}

/* A strength in percent as the triggers' 1-8: 25 % is 2, 100 % is 8. */
static uint8_t trigger_level(int percent)
{
    int level = percent * 8 / 100;
    return (uint8_t)(level < 1 ? 1 : level > 8 ? 8 : level);
}

static void set_trigger_pair(Pc5GameSession *game, int pad, const Pc5Trigger *l2, const Pc5Trigger *r2,
                             const char *why)
{
    if (!game->ops.triggers || pad < 0) return;
    int rc = game->ops.triggers(pad, l2, r2);
    if (game->triggers_sent++ && !rc) return;
    if (l2->mode == PC5_TRIGGER_GAME || r2->mode == PC5_TRIGGER_GAME)
        say(game, "PC5 triggers %s effects=%d,%d rc=%d", why, l2->effect, r2->effect, rc);
    else
        say(game, "PC5 triggers %s mode=%d rc=%d", why, (int)l2->mode, rc);
}

static void set_triggers(Pc5GameSession *game, int pad, const Pc5Trigger *both, const char *why)
{
    set_trigger_pair(game, pad, both, both, why);
}

void pc5_game_player_rumble(const Pc5GameSession *game, uint32_t left, uint32_t right, uint8_t *large,
                            uint8_t *small)
{
    *large = (uint8_t)((left >> 8) * (uint32_t)game->settings.vibration / 100);
    *small = (uint8_t)((right >> 8) * (uint32_t)game->settings.vibration / 100);
}

void pc5_game_rumble(Pc5GameSession *game, int pad, uint32_t left, uint32_t right, uint8_t *large, uint8_t *small)
{
    /* The motors at Vibration's strength (0 % is off). */
    *large = (uint8_t)((left >> 8) * (uint32_t)game->settings.vibration / 100);
    *small = (uint8_t)((right >> 8) * (uint32_t)game->settings.vibration / 100);
    if (!game->game_triggers &&
        (game->settings.triggers == PC5_TRIGGERS_RUMBLE || game->settings.triggers == PC5_TRIGGERS_BOTH)) {
        /* The stronger motor's speed as the triggers' amplitude: 1 up to 2, 4, 6
         * or 8 at the triggers' rumble strength (25 to 100 %), 0 when the game
         * stops. Then they are off again, or push back (both). */
        uint32_t speed = left > right ? left : right, most = (uint32_t)trigger_level(game->settings.trigger_rumble);
        uint8_t amplitude = (uint8_t)(speed ? 1 + (speed * (most - 1) + 32767) / 65535 : 0);
        if (amplitude != game->trigger_amplitude) {
            game->trigger_amplitude = amplitude;
            if (amplitude) {
                Pc5Trigger both = { .mode = PC5_TRIGGER_VIBRATION, .position = 2, .amplitude = amplitude,
                                     .frequency = (uint8_t)(left >= right ? 30 : 60) };
                game->resistance = 0;   /* not over the rumble */
                set_triggers(game, pad, &both, "rumble");
            } else if (game->settings.triggers == PC5_TRIGGERS_BOTH) {
                game->resistance = 1;   /* pc5_game_pad sends it */
            } else {
                Pc5Trigger off = { .mode = PC5_TRIGGER_OFF };
                set_triggers(game, pad, &off, "rumble");
            }
        }
    }
}

static int same_trigger(const Pc5Trigger *a, const Pc5Trigger *b)
{
    return a->mode == b->mode && a->effect == b->effect && !memcmp(a->data, b->data, sizeof(a->data));
}

void pc5_game_output(Pc5GameSession *game, int pad, const Pc5PadOutput *output, uint8_t *large, uint8_t *small)
{
    uint32_t light = output->light & 0xffffffu;

    if ((output->set & PC5_OUTPUT_LIGHT) && game->ops.light_bar && pad >= 0 &&
        (!game->game_light || light != game->light)) {
        int rc = game->ops.light_bar(pad, light);
        if (!game->game_light || rc) say(game, "PC5 light bar the game's %06x rc=%d", (unsigned)light, rc);
        game->game_light = 1;
        game->light = light;
        game->light_sent = 1;
    }
    if ((output->set & PC5_OUTPUT_TRIGGERS) &&
        (!game->game_triggers || !same_trigger(&output->trigger[0], &game->game_trigger[0]) ||
         !same_trigger(&output->trigger[1], &game->game_trigger[1]))) {
        game->game_triggers = 1;
        game->resistance = 0;
        game->trigger_amplitude = 0;
        game->game_trigger[0] = output->trigger[0];
        game->game_trigger[1] = output->trigger[1];
        set_trigger_pair(game, pad, &output->trigger[0], &output->trigger[1], "game");
    }
    pc5_game_rumble(game, pad, (uint32_t)output->large * 257u, (uint32_t)output->small * 257u, large, small);
}

void pc5_game_player_output(Pc5GameSession *game, unsigned place, int pad, const Pc5PadOutput *output,
                            uint8_t *large, uint8_t *small)
{
    uint32_t light = output->light & 0xffffffu;

    pc5_game_player_rumble(game, (uint32_t)output->large * 257u, (uint32_t)output->small * 257u, large, small);
    if (place < 1 || place > 3 || pad < 0) return;
    if ((output->set & PC5_OUTPUT_LIGHT) && game->ops.light_bar &&
        (!game->player_out[place].light_set || light != game->player_out[place].light)) {
        int rc = game->ops.light_bar(pad, light);
        if (!game->player_out[place].light_set || rc)
            say(game, "PC5 player %u light bar the game's %06x rc=%d", place + 1, (unsigned)light, rc);
        game->player_out[place].light_set = 1;
        game->player_out[place].light = light;
    }
    if ((output->set & PC5_OUTPUT_TRIGGERS) && game->ops.triggers &&
        (!game->player_out[place].triggers_set ||
         !same_trigger(&output->trigger[0], &game->player_out[place].trigger[0]) ||
         !same_trigger(&output->trigger[1], &game->player_out[place].trigger[1]))) {
        int rc = game->ops.triggers(pad, &output->trigger[0], &output->trigger[1]);
        if (!game->player_out[place].triggers_set || rc)
            say(game, "PC5 player %u triggers game effects=%d,%d rc=%d", place + 1, output->trigger[0].effect,
                output->trigger[1].effect, rc);
        game->player_out[place].triggers_set = 1;
        game->player_out[place].trigger[0] = output->trigger[0];
        game->player_out[place].trigger[1] = output->trigger[1];
    }
}

void pc5_game_player_left(Pc5GameSession *game, unsigned place, int pad)
{
    Pc5Trigger off = { .mode = PC5_TRIGGER_OFF };

    if (place < 1 || place > 3) return;
    if (pad >= 0 && game->player_out[place].triggers_set && game->ops.triggers) game->ops.triggers(pad, &off, &off);
    if (pad >= 0 && game->player_out[place].light_set && game->ops.light_bar_reset) game->ops.light_bar_reset(pad);
    memset(&game->player_out[place], 0, sizeof(game->player_out[place]));
}

void pc5_game_pad(Pc5GameSession *game, int pad, uint64_t now_ms, uint32_t screen)
{
    if (pad < 0) return;
    if (game->resistance && !game->game_triggers) {
        /* Pushing back from a third of the way in, 2 (25 %) to 8 (100 %) firm. */
        Pc5Trigger both = { .mode = PC5_TRIGGER_FEEDBACK, .position = 3,
                             .strength = trigger_level(game->settings.trigger_resistance) };
        game->resistance = 0;
        set_triggers(game, pad, &both, "resistance");
    }
    if (game->settings.light_bar == PC5_LIGHT_CONSOLE || !game->ops.light_bar || game->game_light) return;
    if (game->light_at && now_ms - game->light_at < LIGHT_EVERY_MS) return;
    game->light_at = now_ms;
    if (game->settings.light_bar == PC5_LIGHT_SCREEN && screen) game->light_target = bright(screen);
    else if (game->settings.light_bar == PC5_LIGHT_GAME) game->light_target = bright(game->cover_tint);
    if (!game->light_target && !game->light_sent) return;   /* nothing to show yet: the console's own */
    /* A quarter of the way each step: changes of picture fade in. */
    uint32_t next = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        int now = (int)((game->light >> shift) & 255), target = (int)((game->light_target >> shift) & 255);
        int step = game->light_sent ? (target - now) / 4 : target - now;
        if (!step && now != target) step = target > now ? 1 : -1;
        next |= (uint32_t)(now + step) << shift;
    }
    if (game->light_sent && next == game->light) return;
    int rc = game->ops.light_bar(pad, next);
    if (!game->light_sent || rc) say(game, "PC5 light bar %06x rc=%d", (unsigned)next, rc);
    game->light = next;
    game->light_sent = 1;
}

unsigned pc5_game_overlay_lines(const Pc5Settings *settings)
{
    unsigned lines = (settings->fps ? PW_PC5_HUD_FPS : 0u) | (settings->frame_time ? PW_PC5_HUD_FRAME_TIME : 0u) |
                     (settings->cpu_usage ? PW_PC5_HUD_CPU : 0u) | (settings->gpu_usage ? PW_PC5_HUD_GPU : 0u) |
                     (settings->cpu_temperature ? PW_PC5_HUD_CPU_TEMP : 0u) |
                     (settings->soc_temperature ? PW_PC5_HUD_SOC_TEMP : 0u) | (settings->memory ? PW_PC5_HUD_MEMORY : 0u);
    /* Large: the same lines in glyphs twice the size, two at a time (pw_pc5_hud.h); Extra large:
     * every line at once, the whole overlay shown at twice its size by the display. Only with a
     * line to show. */
    if (!lines || settings->overlay_size == PC5_OVERLAY_NORMAL) return lines;
    return lines | (settings->overlay_size == PC5_OVERLAY_EXTRA_LARGE ? PW_PC5_HUD_DOUBLE : PW_PC5_HUD_LARGE);
}

/* A sensor's temperature, -1 when it can't be read; *rc what the console said. */
static int temperature(const Pc5GameSession *game, int sensor, int *rc)
{
    int celsius = -1;
    *rc = game->ops.temperature ? game->ops.temperature(sensor, &celsius) : -1;
    return !*rc && celsius > 0 && celsius < 150 ? celsius : -1;
}

/* The console's CPUs since the last sample, from its own counts (cpu_ticks): all their
 * work of all their time, and the busiest one's, in percent. 0 once it has two
 * samples; -1 when the console doesn't give them (or not yet the second). */
static int console_cpu(Pc5GameSession *game, int *percent, int *top)
{
    uint64_t busy[PC5_CPU_MOST], total[PC5_CPU_MOST], all_busy = 0, all_total = 0;
    unsigned count = game->ops.cpu_ticks ? game->ops.cpu_ticks(busy, total, PC5_CPU_MOST) : 0;
    int rc = -1;

    if (count > PC5_CPU_MOST) count = PC5_CPU_MOST;
    if (!count) {
        game->stats_cpus = 0;
        return -1;
    }
    if (count == game->stats_cpus) {
        int busiest = 0;
        for (unsigned i = 0; i < count; i++) {
            if (busy[i] < game->stats_cpu_busy[i] || total[i] < game->stats_cpu_total[i]) continue;
            uint64_t b = busy[i] - game->stats_cpu_busy[i], t = total[i] - game->stats_cpu_total[i];
            all_busy += b;
            all_total += t;
            if (t && b <= t && (int)((b * 100u + t / 2) / t) > busiest) busiest = (int)((b * 100u + t / 2) / t);
        }
        if (all_total) {
            *percent = (int)((all_busy * 100u + all_total / 2) / all_total);
            if (*percent > 100) *percent = 100;
            *top = busiest;
            rc = 0;
        }
    }
    memcpy(game->stats_cpu_busy, busy, count * sizeof(busy[0]));
    memcpy(game->stats_cpu_total, total, count * sizeof(total[0]));
    game->stats_cpus = count;
    return rc;
}

/* For the log, a line a second while the overlay is on: the three busiest threads of the
 * title's process (the game's, Wine's, the graphics' among them) since the last sample, each
 * as a share of one CPU, so a thread that holds the rest back shows near 100 even when the
 * console as a whole is mostly idle. */
static void busiest_threads(Pc5GameSession *game, uint64_t now_ms)
{
    static Pc5ThreadTime now[PC5_THREADS_MOST];
    unsigned count = game->ops.thread_times ? game->ops.thread_times(now, PC5_THREADS_MOST) : 0;
    if (count > PC5_THREADS_MOST) count = PC5_THREADS_MOST;
    if (count && game->stats_threads_at && now_ms > game->stats_threads_at) {
        uint64_t span_us = (now_ms - game->stats_threads_at) * 1000u;
        int top[3] = { -1, -1, -1 }, share[3] = { -1, -1, -1 };
        for (unsigned i = 0; i < count; i++) {
            const Pc5ThreadTime *was = NULL;
            for (unsigned j = 0; j < game->stats_thread_count && !was; j++)
                if (game->stats_threads[j].tid == now[i].tid) was = &game->stats_threads[j];
            if (!was || now[i].runtime_us < was->runtime_us) continue;
            int percent = (int)(((now[i].runtime_us - was->runtime_us) * 100u + span_us / 2) / span_us);
            for (int k = 0; k < 3; k++)
                if (percent > share[k]) {
                    for (int m = 2; m > k; m--) { share[m] = share[m - 1]; top[m] = top[m - 1]; }
                    share[k] = percent;
                    top[k] = (int)i;
                    break;
                }
        }
        char text[200] = "";
        size_t at = 0;
        for (int k = 0; k < 3 && top[k] >= 0 && at < sizeof(text); k++) {
            const Pc5ThreadTime *t = &now[top[k]];
            /* name/kernel thread id:share of one CPU%@the CPU it last ran on */
            int n = snprintf(text + at, sizeof(text) - at, "%s%s/%d:%d%%@%d", k ? " " : "", t->name[0] ? t->name : "?",
                             t->tid, share[k] > 100 ? 100 : share[k], t->cpu);
            if (n > 0) at += (size_t)n;
        }
        say(game, "PC5 threads=%u busiest %s", count, text);
    }
    memcpy(game->stats_threads, now, count * sizeof(now[0]));
    game->stats_thread_count = count;
    game->stats_threads_at = count ? now_ms : 0;
}

int pc5_game_overlay_sample(Pc5GameSession *game, uint64_t now_ms, PwPc5HudStats *stats)
{
    unsigned lines = pc5_game_overlay_lines(&game->settings);
    PwPc5HudStats s = { .lines = lines, .cpu_percent = -1, .cpu_top_percent = -1, .gpu_percent = -1,
                        .cpu_celsius = -1, .soc_celsius = -1 };
    int cpu_rc = 0, soc_rc = 0, memory_rc = 0, console = 0;
    unsigned cpus = 0;

    if (!lines || (game->stats_at && now_ms - game->stats_at < 1000)) return 0;
    /* The CPU: the console's own count of all its CPUs' work when it gives one, else the
     * game's process (its share of every CPU). The console's is kept for the log even
     * with the CPU line off. */
    if (game->ops.cpu_ticks) {
        (void)console_cpu(game, &s.cpu_percent, &s.cpu_top_percent);
        console = game->stats_cpus != 0;   /* the console gave its counts (two are needed for a number) */
        cpus = game->stats_cpus;
    }
    if (!console && (lines & PW_PC5_HUD_CPU) && game->ops.cpu_time_us) {
        uint64_t cpu = game->ops.cpu_time_us();
        cpus = game->ops.cpu_count ? game->ops.cpu_count() : 1;
        /* from the second time on: the CPU time since, of every CPU's */
        if (game->stats_at && now_ms > game->stats_at && cpu >= game->stats_cpu_us && cpus) {
            uint64_t whole = (now_ms - game->stats_at) * 1000u * cpus;
            uint64_t percent = ((cpu - game->stats_cpu_us) * 100u + whole / 2) / whole;
            s.cpu_percent = percent > 100 ? 100 : (int)percent;
        }
        game->stats_cpu_us = cpu;
    }
    if (lines & PW_PC5_HUD_CPU_TEMP) s.cpu_celsius = temperature(game, 0, &cpu_rc);
    if (lines & PW_PC5_HUD_SOC_TEMP) s.soc_celsius = temperature(game, 1, &soc_rc);
    if (lines & PW_PC5_HUD_MEMORY) {
        uint64_t used = 0, total = 0;
        memory_rc = game->ops.memory ? game->ops.memory(&used, &total) : -1;
        if (!memory_rc && total && used <= total) {
            s.memory_used = used;
            s.memory_total = total;
        }
    }
    /* once, for the log: what the console answered */
    if (!game->stats_logged) {
        say(game, "PC5 overlay lines=%#x cpus=%u cpu_from=%s cpu_temp=%d rc=%#x soc_temp=%d rc=%#x memory=%lluM/%lluM rc=%#x",
            lines, cpus, console ? "console" : "game", s.cpu_celsius, (unsigned)cpu_rc, s.soc_celsius, (unsigned)soc_rc,
            (unsigned long long)(s.memory_used >> 20), (unsigned long long)(s.memory_total >> 20),
            (unsigned)memory_rc);
        game->stats_logged = 1;
    }
    busiest_threads(game, now_ms);
    game->stats_at = now_ms;
    game->stats = s;
    *stats = s;
    return 1;
}

void pc5_game_hud(Pc5GameSession *game, int videoout, uint64_t frames, uint64_t now_ms)
{
    uint32_t image[PW_PC5_HUD_SIDE * PW_PC5_HUD_SIDE], x, y, height;
    unsigned lines = pc5_game_overlay_lines(&game->settings);
    PwPc5HudStats stats;

    if (!lines || !game->ops.cursor || videoout < 0) return;
    (void)pc5_game_overlay_sample(game, now_ms, &stats);
    if (!game->hud_second_at) {
        game->hud_second_at = now_ms;
        game->hud_second_frames = frames;
        return;
    }
    if (now_ms - game->hud_second_at < 1000) return;
    stats = game->stats;
    stats.lines = lines;
    uint64_t shown = frames - game->hud_second_frames, elapsed = now_ms - game->hud_second_at;
    stats.fps = (unsigned)((shown * 1000 + elapsed / 2) / elapsed);
    stats.frame_us = shown ? (uint32_t)(elapsed * 1000 / shown) : 0;
    stats.seconds = ++game->hud_seconds;
    game->hud_second_at = now_ms;
    game->hud_second_frames = frames;
    if (!(height = pw_pc5_hud_draw_stats(image, &stats))) {
        game->ops.cursor(videoout, NULL, 0, 0);   /* nothing to show: hidden */
        game->hud_magnified = -1;
        return;
    }
    int magnify = (lines & PW_PC5_HUD_DOUBLE) != 0;
    pw_pc5_hud_place_scaled((int)game->settings.fps_corner, 1920, 1080, height,
                            magnify && game->ops.cursor_magnify && !game->hud_magnify_refused ? 2 : 1, &x, &y);
    if (game->ops.cursor(videoout, image, x, y)) {
        if (!game->hud_shown) say(game, "PC5 overlay refused");
        game->hud_shown = 1;
        return;
    }
    game->hud_shown = 1;
    /* Extra large: the cursor at twice its size, asked as it changes (the console's answer
     * logged); refused, the overlay stays Large where it was placed for twice the size. */
    if (game->ops.cursor_magnify && magnify != game->hud_magnified && !(magnify && game->hud_magnify_refused)) {
        int rc = game->ops.cursor_magnify(videoout, magnify);
        say(game, "PC5 overlay magnified=%d rc=%d", magnify, rc);
        if (!rc) game->hud_magnified = magnify;
        else if (magnify) {
            game->hud_magnify_refused = 1;
            pw_pc5_hud_place_box((int)game->settings.fps_corner, 1920, 1080, height, &x, &y);
            game->ops.cursor(videoout, image, x, y);
        }
    }
}

/* ---- the on-screen keyboard -------------------------------------------------------------- */

enum { PAD_CREATE = 0x1u, PAD_TOUCHPAD = 0x100000u };

uint32_t pc5_game_keyboard(Pc5GameSession *game, uint32_t held, uint32_t pressed, uint32_t released,
                           unsigned fingers)
{
    /* The touchpad is the game's again from the tick after the click's release; the
     * release is PC5's too. */
    uint32_t hidden = game->keyboard_taken;
    /* The Create button kept for the PS5's screenshots: the game never sees it (Back on an
     * Xbox controller, Create on a DualSense). Leaving a game is the touchpad and OPTIONS. */
    if (game->create_kept) hidden |= PAD_CREATE;
    if (released & PAD_TOUCHPAD || !(held & PAD_TOUCHPAD)) game->keyboard_taken = 0;

    if (game->keyboard_open) {
        int state = game->ops.keyboard_state ? game->ops.keyboard_state() : -1;
        if (state == 1) return hidden;
        int accepted = game->ops.keyboard_close ? game->ops.keyboard_close() : -1;
        game->keyboard_open = 0;
        if (state == 2 && accepted == 1) {
            uint32_t length = 0;
            while (length < PC5_KEYBOARD_TEXT - 1 && game->keyboard_text[length]) length++;
            game->keyboard_length = length;
            game->keyboard_typed = 0;
            say(game, "PC5 keyboard text: %u characters to type", (unsigned)length);
        } else {
            say(game, "PC5 keyboard closed: %s (state %d, %d)",
                state == 2 && accepted == 0 ? "cancelled" : "failed", state, accepted);
        }
        return hidden;
    }
    if ((pressed & PAD_TOUCHPAD) && fingers >= 2 && game->ops.keyboard_open && !game->two_finger_key) {
        /* Taken from the game even when the keyboard can't open, so the game never sees it. */
        game->keyboard_taken = PAD_TOUCHPAD;
        hidden |= PAD_TOUCHPAD;
        memset(game->keyboard_text, 0, sizeof(game->keyboard_text));
        game->keyboard_length = game->keyboard_typed = 0;   /* text not typed yet goes */
        int rc = game->ops.keyboard_open(game->keyboard_text, PC5_KEYBOARD_TEXT);
        game->keyboard_open = rc == 0;
        say(game, "PC5 keyboard %s rc=%#x", rc ? "refused" : "open", (unsigned)rc);
    }
    return hidden;
}

const uint16_t *pc5_game_keyboard_text(const Pc5GameSession *game, size_t *count)
{
    *count = game->keyboard_typed < game->keyboard_length ? game->keyboard_length - game->keyboard_typed : 0;
    return game->keyboard_text + game->keyboard_typed;
}

void pc5_game_keyboard_typed(Pc5GameSession *game, size_t count)
{
    size_t left = game->keyboard_length - game->keyboard_typed;
    game->keyboard_typed += (uint32_t)(count < left ? count : left);
    if (game->keyboard_typed == game->keyboard_length && game->keyboard_length) {
        say(game, "PC5 keyboard typed %u characters", (unsigned)game->keyboard_length);
        game->keyboard_length = game->keyboard_typed = 0;
    }
}

void pc5_game_end(Pc5GameSession *game, int pad)
{
    Pc5Trigger off = { .mode = PC5_TRIGGER_OFF };
#ifdef PW_PC5
    if (game->steam_online) {
        pc5_steam_online_stop(game->steam_online);
        game->steam_online = NULL;
    }
#endif
    if (game->keyboard_open && game->ops.keyboard_close) game->ops.keyboard_close();
    game->keyboard_open = 0;
    if (pad >= 0 && game->triggers_sent && game->ops.triggers) game->ops.triggers(pad, &off, &off);
    if (pad >= 0 && game->light_sent && game->ops.light_bar_reset) game->ops.light_bar_reset(pad);
    pc5_matrix_destroy(game->matrix);
    game->matrix = NULL;
}
