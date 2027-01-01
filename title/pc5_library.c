/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the games, installing and uninstalling (pc5_library.h). */
#include "pc5_library.h"
#include "pc5_i18n.h"
#include "pc5_cover.h"
#include "pc5_gog.h"
#include "pc5_image.h"
#include "pc5_logs.h"
#include "pc5_play.h"

#include "pw_wine_library.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* TEMPLATE_ROOM: a game's copy of the Windows template, some 115 MB now that Wine's own DLLs
 * stay in the app (tools/make-prefix.py), with room to grow. */
enum { CHUNK = 4 * 1024 * 1024, TEMPLATE_ROOM = 192u * 1024 * 1024, SPARE_ROOM = 1024u * 1024 * 1024,
       REMOVE_STACK = 96 };

uint64_t pc5_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

static const char *api_key(Pc5Api api)
{
    static const char *const keys[] = { "gdi", "ddraw", "opengl", "vulkan", "d3d8", "d3d9", "d3d10", "d3d11", "d3d12" };
    return (unsigned)api < sizeof(keys) / sizeof(keys[0]) ? keys[api] : "gdi";
}

static Pc5Api api_from_key(const char *key)
{
    for (int api = PC5_API_GDI; api <= PC5_API_D3D12; api++)
        if (!strcmp(key, api_key((Pc5Api)api))) return (Pc5Api)api;
    return PC5_API_GDI;
}

void pc5_detail_text(int bits, Pc5Api api, uint64_t bytes, char *out, size_t size)
{
    char amount[32];

    if (bytes) {
        pc5_size_text(bytes, amount, sizeof(amount));
        snprintf(out, size, "%d-bit \xc2\xb7 %s \xc2\xb7 %s", bits, pc5_api_name(api), amount);
    } else {
        snprintf(out, size, "%d-bit \xc2\xb7 %s", bits, pc5_api_name(api));
    }
}

/* ---- PC5's notes ------------------------------------------------------------------- */

int pc5_info_text(const Pc5Info *info, char *out, size_t size)
{
    return pc5_format(out, size,
                      "title = %s\nfolder = %s\nexe = %s\nbits = %d\napi = %s\nbytes = %llu\nfiles = %u\ncover = %s\n%s%s%s",
                      info->title, info->folder, info->exe, info->bits, api_key(info->api),
                      (unsigned long long)info->bytes, (unsigned)info->files, info->cover,
                      info->usb[0] ? "usb = " : "", info->usb, info->usb[0] ? "\n" : "");
}

static void trim(char **begin, char **end)
{
    while (*begin < *end && (**begin == ' ' || **begin == '\t')) (*begin)++;
    while (*end > *begin && ((*end)[-1] == ' ' || (*end)[-1] == '\t' || (*end)[-1] == '\r')) (*end)--;
}

static int info_read_file(const char *path, Pc5Info *info)
{
    Pc5Buf text = { 0 };
    int fields = 0;

    memset(info, 0, sizeof(*info));
    if (pc5_read_file(path, &text, 16384)) {
        pc5_buf_free(&text);
        return -1;
    }
    for (char *line = (char *)text.data, *next; line && *line; line = next) {
        char *equals, *key_end, *value, *end;
        next = strchr(line, '\n');
        end = next ? next : line + strlen(line);
        if (next) *next++ = 0;
        if (!(equals = memchr(line, '=', (size_t)(end - line)))) continue;
        key_end = equals;
        value = equals + 1;
        trim(&line, &key_end);
        trim(&value, &end);
        *key_end = 0;
        *end = 0;
        if (!strcmp(line, "title")) { pc5_copy(info->title, sizeof(info->title), value); fields |= 1; }
        else if (!strcmp(line, "folder")) { pc5_copy(info->folder, sizeof(info->folder), value); fields |= 2; }
        else if (!strcmp(line, "exe")) { pc5_copy(info->exe, sizeof(info->exe), value); fields |= 4; }
        else if (!strcmp(line, "bits")) info->bits = atoi(value);
        else if (!strcmp(line, "api")) info->api = api_from_key(value);
        else if (!strcmp(line, "bytes")) info->bytes = strtoull(value, NULL, 10);
        else if (!strcmp(line, "files")) info->files = (uint32_t)strtoul(value, NULL, 10);
        else if (!strcmp(line, "cover")) pc5_copy(info->cover, sizeof(info->cover), value);
        else if (!strcmp(line, "usb") && !strstr(value, "..") && value[0] != '/') pc5_copy(info->usb, sizeof(info->usb), value);
    }
    pc5_buf_free(&text);
    if (info->bits != 32 && info->bits != 64) info->bits = 32;
    return fields == 7 ? 0 : -1;
}

int pc5_info_read(const char *root, const char *id, Pc5Info *info)
{
    char path[PC5_PATH];

    if (pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id)) {
        memset(info, 0, sizeof(*info));
        return -1;
    }
    return info_read_file(path, info);
}

/* ---- games played from a USB drive --------------------------------------------------- */

/* The USB drives, then extended storage (the M.2 drive, and a USB drive the console formatted as
 * extended storage): a game can be installed on any of them. The default for every process, the
 * game's too: with the USB drives alone, a game on extended storage had no folder once it was
 * running, and the program its launcher handed off to was refused as not one of the game's. */
const char *const pc5_usb_drive_roots[] = { "/mnt/usb0", "/mnt/usb1", "/mnt/usb2", "/mnt/usb3", "/mnt/usb4", "/mnt/usb5",
                                            "/mnt/usb6", "/mnt/usb7", "/mnt/ext0", "/mnt/ext1", NULL };
static const char *const *usb_roots = pc5_usb_drive_roots;

/* The link table Wine on the console reads in a directory (wine/ps5/pw_wine_cwd.h,
 * PW_CWD_LINK_TABLE): a line "name<TAB>target" for each link in it. */
#define LINK_TABLE ".pw-symlinks"

void pc5_usb_roots(const char *const *roots)
{
    usb_roots = roots ? roots : pc5_usb_drive_roots;
}

int pc5_usb_relative(const char *path, char *out, size_t size)
{
    for (int i = 0; usb_roots[i]; i++) {
        size_t n = strlen(usb_roots[i]);
        if (!strncmp(path, usb_roots[i], n) && path[n] == '/' && path[n + 1] && !strstr(path + n, "/.."))
            return pc5_format(out, size, "%s", path + n + 1);
    }
    return -1;
}

int pc5_usb_game_dir(const Pc5Info *info, char *out, size_t size)
{
    char program[PC5_PATH];

    out[0] = 0;
    if (!info->usb[0]) return -1;
    for (int i = 0; usb_roots[i]; i++)
        if (!pc5_format(out, size, "%s/%s", usb_roots[i], info->usb) && pc5_is_dir(out) &&
            !pc5_format(program, sizeof(program), "%s/%s", out, info->exe) && pc5_exists(program))
            return 0;
    out[0] = 0;
    return -1;
}

int pc5_usb_link(const char *root, const char *id, const Pc5Info *info, char *error, size_t size)
{
    char dir[PC5_PATH], games[PC5_PATH], table[PC5_PATH];
    Pc5Buf old = { 0 }, text = { 0 };
    int status = 0;

    if (pc5_usb_game_dir(info, dir, sizeof(dir))) {
        snprintf(error, size, N_("Plug in the USB drive with %.100s: it plays from the folder %.200s on it."), info->title,
                 info->usb);
        return -1;
    }
    if (pc5_format(games, sizeof(games), "%s/prefixes/%s/drive_c/Games", root, id) || pc5_mkdirs(games) ||
        pc5_format(table, sizeof(table), "%s/" LINK_TABLE, games)) {
        snprintf(error, size, N_("PC5 can't make the game's folder: %s."), strerror(errno));
        return -1;
    }
    /* The other links kept (Wine's own, made by the game), this one for the drive it is in now. */
    if (!pc5_read_file(table, &old, 65536) && !pc5_buf_terminate(&old)) {
        size_t n = strlen(info->folder);
        for (char *line = (char *)old.data, *next; line && *line; line = next) {
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            if (!strncmp(line, info->folder, n) && line[n] == '\t') continue;
            status |= pc5_buf_puts(&text, line) || pc5_buf_puts(&text, "\n");
        }
    }
    status |= pc5_buf_puts(&text, info->folder) || pc5_buf_puts(&text, "\t") || pc5_buf_puts(&text, dir) ||
              pc5_buf_puts(&text, "\n");
    if (!status && !(old.len == text.len && !memcmp(old.data, text.data, text.len)))
        status = pc5_write_file(table, text.data, text.len);
    pc5_buf_free(&old);
    pc5_buf_free(&text);
    if (status) {
        snprintf(error, size, N_("PC5 can't link the game's folder on the USB drive: %s."), strerror(errno));
        return -1;
    }
    return 0;
}

/* The game's folder, where PC5 reads it: in its Windows, or on its USB drive. -1 when the
 * drive isn't there. */
static int game_dir(const char *root, const char *id, const Pc5Info *info, char *out, size_t size)
{
    if (info->usb[0]) return pc5_usb_game_dir(info, out, size);
    return pc5_format(out, size, "%s/prefixes/%s/drive_c/Games/%s", root, id, info->folder);
}

/* ---- profiles ---------------------------------------------------------------------- */

static void windows_path(const char *folder, const char *relative, int keep_file, char *out, size_t size)
{
    char inside[PC5_PATH];
    char *slash;

    pc5_copy(inside, sizeof(inside), relative);
    if (!keep_file) {
        slash = strrchr(inside, '/');
        if (slash) *slash = 0;
        else inside[0] = 0;
    }
    for (char *p = inside; *p; p++) if (*p == '/') *p = '\\';
    if (inside[0]) snprintf(out, size, "C:\\Games\\%s\\%s", folder, inside);
    else snprintf(out, size, "C:\\Games\\%s", folder);
}

/* A Microsoft DLL a game may carry, which then goes first (native, then Wine's builtin):
 * the Visual C++ runtimes Proton sets so for every game (its wine.inf's ProtonOverrides;
 * not the *80 and *90 ones, which would need Wine's manifests gone), and the Direct3D
 * compilers and D3DX helpers, whose own copies games ship and Wine's lack parts of. name
 * is lower case, without .dll. */
static int own_dll(const char *name)
{
    static const char *const runtimes[] = {
        "atl100", "msvcp100", "msvcr100", "vcomp100", "atl110", "msvcp110", "msvcr110", "vcomp110", "atl120",
        "msvcp120", "msvcr120", "vcomp120", "api-ms-win-crt-conio-l1-1-0", "api-ms-win-crt-heap-l1-1-0",
        "api-ms-win-crt-locale-l1-1-0", "api-ms-win-crt-math-l1-1-0", "api-ms-win-crt-runtime-l1-1-0",
        "api-ms-win-crt-stdio-l1-1-0", "api-ms-win-crt-time-l1-1-0", "atl140", "concrt140", "msvcp140", "msvcp140_1",
        "msvcp140_2", "msvcp140_atomic_wait", "msvcp140_codecvt_ids", "msvcr140", "ucrtbase", "vcomp140",
        "vcruntime140", "vcruntime140_1", "ddraw",
    };
    static const char *const families[] = { "d3dcompiler_", "d3dx9_", "d3dx10_", "d3dx11_" };
    for (size_t i = 0; i < sizeof(runtimes) / sizeof(runtimes[0]); i++)
        if (!strcmp(name, runtimes[i])) return 1;
    for (size_t i = 0; i < sizeof(families) / sizeof(families[0]); i++) {
        size_t n = strlen(families[i]);
        if (!strncmp(name, families[i], n) && name[n] >= '0' && name[n] <= '9') return 1;
    }
    return 0;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int has_own_dll(const char *own_dlls, const char *name)
{
    size_t len;
    if (!own_dlls || !name || !name[0]) return 0;
    len = strlen(name);
    for (const char *p = own_dlls; *p; ) {
        const char *comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        if (n == len && !memcmp(p, name, len)) return 1;
        if (!comma) break;
        p = comma + 1;
    }
    return 0;
}

int pc5_own_dlls(const char *folder, char *out, size_t size)
{
    char names[64][40], *sorted[64];
    size_t count = 0, used = 0;
    int has_ags = 0, has_ags_backup = 0;
    DIR *dir;
    struct dirent *entry;

    if (size) out[0] = 0;
    if (!size || !(dir = opendir(folder))) return 0;
    while ((entry = readdir(dir)) && count < 63) {
        size_t n = strlen(entry->d_name);
        if (n < 5 || n - 4 >= sizeof(names[0]) || !pc5_ends_with_ci(entry->d_name, ".dll")) continue;
        for (size_t i = 0; i < n - 4; i++)
            names[count][i] = (char)((entry->d_name[i] >= 'A' && entry->d_name[i] <= 'Z') ? entry->d_name[i] + 32
                                                                                          : entry->d_name[i]);
        names[count][n - 4] = 0;
        if (!strcmp(names[count], "amd_ags_x64")) has_ags = 1;
        else if (!strncmp(names[count], "amd_ags_x64", 11) && (names[count][11] == '_' || names[count][11] == '.'))
            has_ags_backup = 1;
        if (own_dll(names[count])) {
            sorted[count] = names[count];
            count++;
        }
    }
    closedir(dir);
    /* A game folder with both amd_ags_x64.dll and a renamed original (amd_ags_x64_rne.dll,
     * amd_ags_x64_orig.dll, ...) is using a proxy/loader DLL that must run native instead of
     * being shadowed by Wine's builtin amd_ags_x64. */
    if (has_ags && has_ags_backup && count < 64) {
        strcpy(names[count], "amd_ags_x64");
        sorted[count] = names[count];
        count++;
    }
    qsort(sorted, count, sizeof(sorted[0]), by_name);
    for (size_t i = 0; i < count; i++) {
        size_t n = strlen(sorted[i]);
        if (i && !strcmp(sorted[i], sorted[i - 1])) continue;
        if (used + n + 2 > size) break;
        if (used) out[used++] = ',';
        memcpy(out + used, sorted[i], n + 1);
        used += n;
    }
    return (int)count;
}

/* The desktop of a game drawn through Vulkan (Direct3D, Vulkan, OpenGL), as its
 * Resolution says; DirectDraw games and plain Windows drawing stay at 1080p.
 * 3440x1440 and 2560x1080 are ultrawide monitors' 21:9. The console's output is 16:9, so the
 * picture has bars above and below, or with Aspect ratio Stretch fills the output,
 * for a monitor that stretches it back to 21:9. */
static const char *desktop_size(const Pc5Info *info, const Pc5Controls *controls)
{
    if (info->api <= PC5_API_DDRAW || !controls) return "1920x1080";
    return controls->resolution == 4 ? "2560x1080" : controls->resolution == 3 ? "3440x1440" :
           controls->resolution == 2 ? "3840x2160" : controls->resolution == 1 ? "2560x1440" : "1920x1080";
}

/* 1 when launch options ask the game to draw with Direct3D 12 (Godot's
 * "--rendering-driver d3d12", Unreal/Unity's "-dx12", "-d3d12", "-force-d3d12").
 * Without VKD3D-Proton (d3d12=n) such a game gets Wine's stub beside DXVK's dxgi
 * and fails D3D12CreateDevice with E_NOINTERFACE (#885). */
static int arguments_want_d3d12(const char *arguments)
{
    int expect_driver = 0;

    if (!arguments) return 0;
    for (const char *p = arguments; *p;) {
        char tok[64];
        size_t n = 0;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (*p && *p != q) {
                if (n + 1 < sizeof(tok)) tok[n++] = (char)pc5_lower((unsigned char)*p);
                p++;
            }
            if (*p == q) p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
                if (n + 1 < sizeof(tok)) tok[n++] = (char)pc5_lower((unsigned char)*p);
                p++;
            }
        }
        tok[n] = 0;
        if (expect_driver) {
            if (!strcmp(tok, "d3d12")) return 1;
            expect_driver = 0;
        }
        if (!strcmp(tok, "-dx12") || !strcmp(tok, "--dx12") || !strcmp(tok, "/dx12") ||
            !strcmp(tok, "-d3d12") || !strcmp(tok, "--d3d12") || !strcmp(tok, "/d3d12") ||
            !strcmp(tok, "-force-d3d12") || !strcmp(tok, "--force-d3d12") ||
            !strcmp(tok, "--rendering-driver=d3d12") || !strcmp(tok, "-rhi=d3d12"))
            return 1;
        if (!strcmp(tok, "--rendering-driver") || !strcmp(tok, "-rhi")) expect_driver = 1;
    }
    return 0;
}

int pc5_profile_text_at(const char *id, const Pc5Info *info, const char *arguments, const Pc5Controls *controls,
                        const char *own_dlls, const char *working_directory, char *out, size_t size)
{
    char exe[PC5_PATH + 32], cwd[PC5_PATH + 32], options[600] = "", input[1600], dlls[260];
    Pc5Controls defaults;
    /* DirectDraw through Wine's own Direct3D (wined3d), which draws with OpenGL: Mesa Zink, as
     * for OpenGL games. Without OpenGL a DirectDraw game's Direct3D (7 and older) can't start
     * and its 2D is drawn on the CPU. A game that draws as ordinary Windows programs do gets
     * Mesa Zink's OpenGL too, ready in case it loads it while it runs (an SDL, FNA, MonoGame or
     * Java game: nothing PC5 reads at install names it), and Wine's own without OpenGL with
     * Graphics mode Windows only (pc5_controls.h). One that never loads OpenGL draws as before
     * either way. */
    int want_d3d12 = info->api == PC5_API_D3D12 || arguments_want_d3d12(arguments);
    const char *graphics = !want_d3d12 && (info->api == PC5_API_OPENGL || info->api == PC5_API_DDRAW || info->api == PC5_API_GDI)
                               ? "opengl" : "dxvk";
    /* Direct3D 8 to 11 and DXGI through DXVK, as prospero-win's own profiles. Direct3D 12
     * through VKD3D-Proton only for a game whose program draws with it; any other game gets
     * Wine's own d3d12, as on prospero-win, so a library that merely tries Direct3D 12 (GTA
     * IV's 1911.dll, which then wants DirectComposition, which Wine lacks) fails there
     * quietly instead of getting further and crashing. AMD's GPU services library, which an
     * AMD-sponsored game ships (amd_ags_x64.dll) to ask the Radeon driver its version, is
     * always Wine's (patch 0978, Proton's): the game's own finds no driver, and Marvel's
     * Spider-Man Remastered then says the graphics driver is too old. */
    int native_ags = has_own_dll(own_dlls, "amd_ags_x64");
    const char *overrides = want_d3d12
                                ? (native_ags ? "d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64_rne=b"
                                              : "d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64=b")
                                : (native_ags ? "d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core,amd_ags_x64_rne=b"
                                              : "d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core,amd_ags_x64=b");
    /* Graphics API (pc5_controls.h): Wine's own Direct3D, all of it Wine's (its dxgi with
     * its d3d11 or d3d12), on OpenGL through Zink or, WineD3D on Vulkan, drawing with
     * Vulkan itself (WINE_D3D_CONFIG, which prospero-win's [debug] env passes on). A
     * DirectDraw game is WineD3D's already: on Vulkan it only gets that setting. */
    const char *wine_d3d = "";
    Pc5Graphics chosen = controls ? controls->graphics : PC5_GRAPHICS_AUTO;
    {
        Pc5Graphics choices[PC5_GRAPHICS_COUNT];
        int n = pc5_graphics_choices((int)info->api, choices), offered = 0;
        for (int i = 0; i < n; i++) offered |= choices[i] == chosen;
        if (!offered) chosen = PC5_GRAPHICS_AUTO;
    }
    if (chosen == PC5_GRAPHICS_WINDOWS_ONLY) {
        graphics = "gdi";
    } else if (chosen != PC5_GRAPHICS_AUTO && info->api != PC5_API_DDRAW) {
        overrides = native_ags ? "d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core=b"
                               : "d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core,amd_ags_x64=b";
        graphics = chosen == PC5_GRAPHICS_WINE && !want_d3d12 ? "opengl" : "dxvk";
    }
    /* Without OpenGL (graphics = dxvk), Wine's own Direct3D draws with Vulkan too: a DirectDraw
     * part of a DXVK game, or a hardware check asking Direct3D 9 or DirectDraw for the video
     * memory, otherwise finds no graphics at all ("Failed to get a GL context"). */
    /* A 32-bit game is told at most 2 GB of video memory by Wine's own Direct3D (Graphics memory:
     * Auto, pc5_controls.h), or the size chosen (512 MB to 3 GB): the console's 8 GB doesn't fit
     * the 32-bit numbers an older game's check reads it into. In MB, as WINE_D3D_CONFIG takes it. */
    int video_cap = info->bits == 32 && !(controls && controls->video_memory_full);
    int video_mb = controls && controls->video_memory_mb >= 512 && controls->video_memory_mb <= 3072 ? controls->video_memory_mb : 2048;
    char wine_d3d_text[128];
    /* 2D only (DirectDraw): no OpenGL or Vulkan at all. WineD3D makes every picture on the CPU and
     * puts it on the window as plain Windows drawing, where the game's own GDI drawing goes too. */
    const char *renderer = NULL;
    if (chosen == PC5_GRAPHICS_WINE_2D) {
        graphics = "gdi";
        renderer = "no3d";
    } else if (chosen == PC5_GRAPHICS_WINE_VULKAN || !strcmp(graphics, "dxvk"))
        renderer = "vulkan";
    if (renderer || video_cap) {
        char memory[32] = "";
        if (video_cap) snprintf(memory, sizeof(memory), "%sVideoMemorySize=%d", renderer ? "," : "", video_mb);
        snprintf(wine_d3d_text, sizeof(wine_d3d_text), "\n[debug]\nenv = WINE_D3D_CONFIG=%s%s%s\n",
                 renderer ? "renderer=" : "", renderer ? renderer : "", memory);
        wine_d3d = wine_d3d_text;
    }

    windows_path(info->folder, info->exe, 1, exe, sizeof(exe));
    if (working_directory) pc5_copy(cwd, sizeof(cwd), working_directory);
    else windows_path(info->folder, info->exe, 0, cwd, sizeof(cwd));
    if (strlen(exe) >= 260 || strlen(cwd) >= 260) return -1;
    if (arguments && arguments[0]) snprintf(options, sizeof(options), "arguments = %s\n", arguments);
    if (!controls) {
        pc5_controls_default(&defaults);
        controls = &defaults;
    }
    if (pc5_controls_input(controls, input, sizeof(input))) return -1;
    /* prospero-win takes 256 characters of overrides: the game's own DLLs fill what is left. */
    if (pc5_format(dlls, sizeof(dlls), "%s", overrides)) return -1;
    if (own_dlls && own_dlls[0]) {
        size_t base = strlen(dlls), room = 256 > base + 5 ? 256 - base - 5 : 0, n = strlen(own_dlls);
        while (n > room) {   /* whole names only */
            do n--; while (n && own_dlls[n] != ',');
        }
        if (n) snprintf(dlls + base, sizeof(dlls) - base, ";%.*s=n,b", (int)n, own_dlls);
    }
    return pc5_format(out, size,
        "; %s, installed by PC5 from the folder \"%s\".\n"
        "; PC5 writes this file again each time the game starts: launch options go in\n"
        "; launch.txt beside the game's program.\n"
        "[application]\n"
        "id = %s\n"
        "name = %s\n"
        "executable = %s\n"
        "working_directory = %s\n"
        "%s"
        "dll_overrides = %s\n"
        "prefix = %s\n"
        "runtime = wine-wow64\n"
        "architecture = %s\n"
        "graphics = %s\n"
        "\n"
        "[display]\n"
        "desktop = %s\n"
        "scaling = %s\n"
        "show_fps = false\n"
        "\n"
        "%s%s",
        info->title, info->folder, id, info->title, exe, cwd, options, dlls, id,
        info->bits == 64 ? "pe64" : "pe32", graphics, desktop_size(info, controls),
        controls->stretch ? "stretch" : "fit", input, wine_d3d);
}

/* Games PC5 knows, by their program's name. */
static const struct {
    const char *program;     /* the file name, any case */
    const char *arguments;   /* launch options, before the desktop's size when size is set */
    int size;                /* adds -width and -height, the desktop's */
    const char *dxvk;        /* DXVK options, or NULL */
} known_games[] = {
    /* Grand Theft Auto IV: The Complete Edition, as prospero-win-profiles' gtaiv profile plays
     * it on the console (1.2.0.59: about 55 fps in the city at 1080p). PlayGTAIV.exe only hands
     * over to the Rockstar Games Launcher, so GTAIV.exe is the program (pc5_source.c's
     * starter_of picks it). Without these options the game caps its settings to the video
     * memory it detects; with them it takes 1536 MB, unlocks every setting and starts full
     * screen at the desktop's size and 60 Hz. DXVK takes a change of render target 0 as a
     * weak hint to submit the queued work sooner, which played better. */
    { "GTAIV.exe", "-availablevidmem 1536 -nomemrestrict -norestrictions -refreshrate 60 -fullscreen", 1,
      "d3d9.weakRenderTargetFlushHint = True" },
    /* Max Payne 3 (#262), Rockstar's RAGE engine like GTA V: its CPU-heavy scenes dipped to about
     * 50 fps with the graphics chip 10 % busy. DXVK keeps its dynamic vertex and index buffers in
     * memory the CPU reads fast, as DXVK's own profile does for GTA V, where it took a CPU-bound
     * scene on RADV from about 55 to 110 fps (DXVK commit 977669c, issue #3311). */
    { "MaxPayne3.exe", "", 0, "d3d11.cachedDynamicResources = vi" },
};

static int known_game(const char *program)
{
    const char *slash = program ? strrchr(program, '/') : NULL, *name = slash ? slash + 1 : program;
    if (!name) return -1;
    for (size_t i = 0; i < sizeof(known_games) / sizeof(known_games[0]); i++)
        if (!pc5_casecmp(name, known_games[i].program)) return (int)i;
    return -1;
}

void pc5_known_arguments(const char *program, const char *desktop, char *out, size_t size)
{
    int i = known_game(program), width = 0, height = 0;

    if (!size) return;
    out[0] = 0;
    if (i < 0) return;
    if (known_games[i].size && desktop && sscanf(desktop, "%dx%d", &width, &height) == 2 && width > 0 && height > 0) {
        if ((size_t)snprintf(out, size, "%s -width %d -height %d", known_games[i].arguments, width, height) >= size)
            out[0] = 0;
    } else if ((size_t)snprintf(out, size, "%s", known_games[i].arguments) >= size)
        out[0] = 0;
}

const char *pc5_known_dxvk(const char *program)
{
    int i = known_game(program);
    return i < 0 ? NULL : known_games[i].dxvk;
}

static int resolve_ci(const char *base, const char *relative, char *out, size_t size);

const char *pc5_program_dxvk(const char *root, const char *id, const char *program)
{
    /* Unreal Engine's Media Foundation player decodes its videos on a Direct3D 11 device of its
     * own and hands each picture to the game's device through a shared texture; the console has
     * no memory to share between two Vulkan devices, so DXVK runs the second device on the
     * first one's Vulkan device for this game alone (patches/dxvk 0007). Without it the
     * pictures were green (The Thaumaturge, Burning Sword: Death Sun, with -dx11). */
    static const char share[] = "d3d11.shareDevice = True";
    char lower[PC5_PATH], marker[PC5_PATH], want[64], line[80];
    struct stat st;
    Pc5Buf text = { 0 };
    int found;

    if (!program) return NULL;
    pc5_copy(lower, sizeof(lower), program);
    for (char *c = lower; *c; c++) *c = (char)pc5_lower((unsigned char)*c);
    if (!strstr(lower, "/binaries/win64/") && !strstr(lower, "/binaries/win32/")) return NULL;
    if (stat(program, &st) || !id || !id[0] ||
        pc5_format(marker, sizeof(marker), "%s/prefixes/%s/pc5/media-player.txt", root, id))
        return NULL;
    snprintf(want, sizeof(want), "%lld %lld ", (long long)st.st_size, (long long)st.st_mtime);
    if (!pc5_read_file(marker, &text, 256) && !pc5_buf_terminate(&text) &&
        !strncmp((const char *)text.data, want, strlen(want))) {
        found = ((const char *)text.data)[strlen(want)] == '1';
        pc5_buf_free(&text);
        return found ? share : NULL;
    }
    pc5_buf_free(&text);
    found = pc5_pe_unreal_media_player(program);
    if (!found) {
        /* A game built with its modules apart (not one program): the player is its own DLL in
         * the engine's plugin folder, <top>/Engine/Plugins/Media/WmfMedia/Binaries/Win64, the
         * program being <top>/<project>/Binaries/Win64/<name>.exe. */
        char top[PC5_PATH], dir[PC5_PATH];
        pc5_copy(top, sizeof(top), program);
        for (int up = 0; up < 4; up++) {
            char *slash = strrchr(top, '/');
            if (!slash) { top[0] = 0; break; }
            *slash = 0;
        }
        for (int bits = 0; top[0] && !found && bits < 2; bits++) {
            char relative[64];
            DIR *d;
            struct dirent *e;
            snprintf(relative, sizeof(relative), "Engine/Plugins/Media/WmfMedia/Binaries/%s", bits ? "Win32" : "Win64");
            if (resolve_ci(top, relative, dir, sizeof(dir)) || !(d = opendir(dir))) continue;
            while (!found && (e = readdir(d))) {
                char name[256];
                size_t n = strlen(e->d_name);
                pc5_copy(name, sizeof(name), e->d_name);
                for (char *c = name; *c; c++) *c = (char)pc5_lower((unsigned char)*c);
                found = n > 4 && !strcmp(name + n - 4, ".dll") && strstr(name, "wmfmedia") != NULL;
            }
            closedir(d);
        }
    }
    snprintf(line, sizeof(line), "%s%d\n", want, found);
    (void)pc5_write_file(marker, line, strlen(line));
    return found ? share : NULL;
}

/* The folder the game's program is in, on the console. */
static void program_folder(const char *root, const char *id, const Pc5Info *info, char *out, size_t size)
{
    char dir[PC5_PATH];
    char *slash;

    pc5_copy(dir, sizeof(dir), info->exe);
    slash = strrchr(dir, '/');
    if (slash) *slash = 0; else dir[0] = 0;
    char top[PC5_PATH];
    if (game_dir(root, id, info, top, sizeof(top)) || pc5_format(out, size, "%s%s%s", top, dir[0] ? "/" : "", dir))
        out[0] = 0;
}

/* ---- recipes ----------------------------------------------------------------------- */

/* Recipes: the starting settings of a game PC5 knows, given once when it is installed and
 * only when it has none of its own yet (a reinstall keeping its settings keeps them). They
 * change nothing for any other game, and nothing for a game installed before its recipe:
 * a fix for one game that is a choice, not a Windows behaviour every game should get, goes
 * here. A recipe matches the program's file name, a file beside the program (a mod), or
 * both, in any case; its settings are controls.txt's lines, and its launch options go in a
 * launch.txt beside the program when the game has none. */
static const struct {
    const char *name;        /* for pc5/recipe.txt and the log */
    const char *program;     /* the program's file name, or NULL for any */
    const char *beside;      /* a file beside the program, or NULL */
    const char *settings;    /* controls.txt's lines, or "" */
    const char *launch;      /* launch.txt beside the program when it has none, or NULL */
} recipes[] = {
    /* #255: DirectDraw and plain Windows drawing on one window: Auto shows one at a time and
     * the screen flickers between black and the game; 2D only shows both in one picture. */
    { "Heroes of Might and Magic IV", "HEROES4.EXE", NULL, "graphics_api = wine_2d\n", NULL },
    /* #162: the Seamless HD mod reads Direct3D 9 textures as Microsoft's d3d9 lays them out,
     * which Wine's own d3d9 does (patch 0907) and DXVK's (Auto) doesn't. */
    { "Resident Evil 3 with the Seamless HD mod", NULL, "bio3hd.asi", "graphics_api = wine_vulkan\n", NULL },
    /* #120: the original GOG release draws right only with WineD3D on Vulkan. */
    { "Baldur's Gate II", "BGMain.exe", NULL, "graphics_api = wine_vulkan\n", NULL },
    /* #150: playable with 6 GB of video memory; Auto's 4 GB runs out. */
    { "Gears of War: E-Day", "GoWEDay-Steam.exe", NULL, "video_memory = 6gb\n", NULL },
    /* #131: its Direct3D 12 path doesn't start on the console; Direct3D 11 plays. */
    { "STRETCHER.MEN", "stretchermen.exe", NULL, "", "-dx11\n" },
    /* #1084: it runs with Direct system calls on (kstuff-ng with SUD) and 6 processors; with a
     * DualSense it sees only the keyboard, with the Xbox controller it plays. */
    { "Forza Horizon 6", "forzahorizon6.exe", NULL, "mode = xinput\ndirect_system_calls = on\ncpu_cores = 6\n", NULL },
};

/* Whether dir has a file of that name, in any case. */
static int has_file_any_case(const char *dir, const char *name)
{
    DIR *d = opendir(dir);
    struct dirent *entry;
    int found = 0;
    if (!d) return 0;
    while (!found && (entry = readdir(d))) found = !pc5_casecmp(entry->d_name, name);
    closedir(d);
    return found;
}

const char *pc5_recipe_name(const char *program, const char *program_dir)
{
    const char *slash = program ? strrchr(program, '/') : NULL, *name = slash ? slash + 1 : program;
    for (size_t i = 0; i < sizeof(recipes) / sizeof(recipes[0]); i++) {
        if (recipes[i].program && (!name || pc5_casecmp(name, recipes[i].program))) continue;
        if (recipes[i].beside && (!program_dir || !has_file_any_case(program_dir, recipes[i].beside))) continue;
        return recipes[i].name;
    }
    return NULL;
}

/* An NW.js game (a web browser inside the game: RPG Maker MV and MZ, and others) has nw.dll
 * beside its program, or a package.nw. Chromium runs as several programs, and the console
 * can start only one, so without the one-process flags the game waits on its launch screen
 * for helpers that never start (#534 Fear & Hunger, #610 Summer Memories). */
static int nwjs_dir(const char *dir)
{
    return dir && dir[0] && (has_file_any_case(dir, "nw.dll") || has_file_any_case(dir, "nw_elf.dll") ||
                             has_file_any_case(dir, "package.nw"));
}
static const char NWJS_LAUNCH[] = "--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox\n";

/* An Electron game is the same web browser, its own program with the game in resources/app.asar
 * (or a resources/app folder) and Chromium's files beside it; it takes the same command-line
 * flags. Without them its GPU and page programs can't start, and it stops with "GPU process
 * isn't usable" or its page "launch-failed" (#693 Noreya, #677 BaWang HD-2D). */
static int electron_dir(const char *dir)
{
    char resources[PC5_PATH], app[PC5_PATH];
    if (!dir || !dir[0] || pc5_join(resources, sizeof(resources), dir, "resources")) return 0;
    if (!has_file_any_case(resources, "app.asar") &&
        (pc5_join(app, sizeof(app), resources, "app") || !has_file_any_case(app, "package.json")))
        return 0;
    return has_file_any_case(dir, "icudtl.dat") || has_file_any_case(dir, "v8_context_snapshot.bin") ||
           has_file_any_case(dir, "chrome_100_percent.pak") || has_file_any_case(dir, "resources.pak");
}

int pc5_recipe_apply(const char *root, const char *id)
{
    Pc5Info info;
    Pc5Controls controls;
    char dir[PC5_PATH], path[PC5_PATH];
    const char *name;
    int applied = 0;
    size_t i;

    if (pc5_info_read(root, id, &info)) return -1;
    program_folder(root, id, &info, dir, sizeof(dir));
    if ((name = pc5_recipe_name(info.exe, dir[0] ? dir : NULL))) {
        for (i = 0; strcmp(recipes[i].name, name); i++) {}
        if (pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/controls.txt", root, id)) return -1;
        if (recipes[i].settings[0] && !pc5_exists(path)) {
            pc5_controls_load(root, id, &controls);
            pc5_controls_apply_text(recipes[i].settings, &controls);
            if (pc5_controls_save(root, id, &controls)) return -1;
        }
        if (recipes[i].launch && dir[0] && !pc5_format(path, sizeof(path), "%s/launch.txt", dir) && !pc5_exists(path) &&
            pc5_write_file(path, recipes[i].launch, strlen(recipes[i].launch)))
            return -1;
        applied = 1;
    }
    /* A web game (NW.js or Electron) with no launch options of its own gets the one-process
     * flags; a named recipe's launch.txt, or the player's own, is left as it is. */
    else if (nwjs_dir(dir) || electron_dir(dir)) {
        if (!pc5_format(path, sizeof(path), "%s/launch.txt", dir) && !pc5_exists(path) &&
            pc5_write_file(path, NWJS_LAUNCH, strlen(NWJS_LAUNCH)))
            return -1;
        name = nwjs_dir(dir) ? "Web game (NW.js)" : "Web game (Electron)";
        applied = 1;
    }
    if (applied && !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/recipe.txt", root, id)) {
        char text[160];
        snprintf(text, sizeof(text), "%s\n", name);
        pc5_write_file(path, text, strlen(text));
    }
    return applied;
}

/* The first line of launch.txt that says something: launch options. */
static void launch_options(const char *root, const char *id, const Pc5Info *info, char *out, size_t size)
{
    char path[PC5_PATH], dir[PC5_PATH];
    Pc5Buf text = { 0 };
    char *slash;

    out[0] = 0;
    pc5_copy(dir, sizeof(dir), info->exe);
    slash = strrchr(dir, '/');
    if (slash) *slash = 0; else dir[0] = 0;
    char top[PC5_PATH];
    if (game_dir(root, id, info, top, sizeof(top)) ||
        pc5_format(path, sizeof(path), "%s%s%s/launch.txt", top, dir[0] ? "/" : "", dir) ||
        pc5_read_file(path, &text, 4096)) {
        pc5_buf_free(&text);
        return;
    }
    for (char *line = (char *)text.data, *next; line && *line; line = next) {
        char *end;
        next = strchr(line, '\n');
        end = next ? next : line + strlen(line);
        if (next) next++;
        trim(&line, &end);
        if (line == end || *line == '#' || *line == ';') continue;
        size_t n = 0;
        for (char *p = line; p < end && n + 1 < size && n < 500; p++)
            if ((unsigned char)*p >= 0x20 && *p != 0x7f) out[n++] = *p;
        out[n] = 0;
        break;
    }
    pc5_buf_free(&text);
}

/* The arguments GOG starts the program with when it is a goggame-<id>.info's primary task in the
 * game's folder: Sam & Max's seasons share one Launcher.exe, which shows Season 1's episodes
 * unless it is given -S2 or -S3 (#994). "" when it isn't one. */
static void gog_task_arguments(const char *root, const char *id, const Pc5Info *info, char *out, size_t size)
{
    char top[PC5_PATH], task[PC5_PATH], arguments[512], working[PC5_PATH];
    DIR *d;
    struct dirent *e;

    if (size) out[0] = 0;
    if (!info->exe[0] || game_dir(root, id, info, top, sizeof(top)) || !(d = opendir(top))) return;
    while ((e = readdir(d))) {
        char *end;
        if (strncasecmp(e->d_name, "goggame-", 8) || !isdigit((unsigned char)e->d_name[8])) continue;
        unsigned long long product = strtoull(e->d_name + 8, &end, 10);
        if (strcasecmp(end, ".info") || !product) continue;
        if (!pc5_gog_primary_task(top, product, task, sizeof(task), arguments, sizeof(arguments), working, sizeof(working)) &&
            arguments[0] && !strcasecmp(task, info->exe)) {
            pc5_copy(out, size, arguments);
            break;
        }
    }
    closedir(d);
}

int pc5_game_folder(const char *root, const char *id, char *out, size_t size)
{
    Pc5Info info;

    if (pc5_info_read(root, id, &info)) return -1;
    return game_dir(root, id, &info, out, size);
}

int pc5_game_set_program(const char *root, const char *id, const Pc5Folder *folder, int exe, char *error, size_t size)
{
    if (exe < 0 || exe >= folder->exe_count) {
        snprintf(error, size, N_("Choose one of the game's programs."));
        return -1;
    }
    return pc5_game_use_program(root, id, folder->exes[exe].path, folder->exes[exe].pe.bits, pc5_folder_api(folder, exe),
                                error, size);
}

int pc5_game_use_program(const char *root, const char *id, const char *exe, int bits, Pc5Api api, char *error, size_t size)
{
    Pc5Info info;
    char path[PC5_PATH], text[2048], windows[PC5_PATH + 32];

    if (pc5_info_read(root, id, &info)) {
        snprintf(error, size, N_("PC5's notes on this game are missing."));
        return -1;
    }
    if (!exe || !exe[0]) {
        snprintf(error, size, N_("Choose one of the game's programs."));
        return -1;
    }
    pc5_copy(info.exe, sizeof(info.exe), exe);
    info.bits = bits == 64 ? 64 : 32;
    info.api = api;
    windows_path(info.folder, info.exe, 1, windows, sizeof(windows));
    if (strlen(windows) >= 260) {
        snprintf(error, size, N_("That program is too deep in the game's folder for Windows."));
        return -1;
    }
    if (pc5_info_text(&info, text, sizeof(text)) ||
        pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id) || pc5_write_file(path, text, strlen(text))) {
        snprintf(error, size, N_("PC5 can't write its notes: %s."), strerror(errno));
        return -1;
    }
    return pc5_profile_refresh(root, id, error, size);
}

/* What Wine starts for a PC5 game: its program, or the one its batch file starts, with the
 * batch file's arguments and its working folder (a Windows path, "" for the program's own). */
static int resolve_ci(const char *base, const char *relative, char *out, size_t size);

static int start_program(const char *root, const char *id, const Pc5Info *info, Pc5Info *program, char *arguments,
                         size_t arguments_size, char *work, size_t work_size, char *error, size_t size)
{
    char top[PC5_PATH], own[PC5_PATH];
    Pc5Batch *batch;
    char *slash;

    *program = *info;
    arguments[0] = work[0] = 0;
    if (!pc5_is_batch(info->exe)) return 0;
    if (!(batch = pc5_alloc(sizeof(*batch)))) {
        snprintf(error, size, N_("PC5 is out of memory."));
        return -1;
    }
    if (game_dir(root, id, info, top, sizeof(top)) || pc5_batch_read(top, info->exe, batch)) {
        snprintf(error, size, N_("%.200s doesn't start any of the game's programs."), info->exe);
        pc5_free(batch);
        return -1;
    }
    pc5_copy(program->exe, sizeof(program->exe), batch->exe);
    pc5_copy(arguments, arguments_size, batch->arguments);
    /* Its bits are the program's own, whatever the notes say (a batch file chosen as the game's
     * program before 1.8.2 kept those of the program chosen before it). */
    {
        char exe[PC5_PATH];
        Pc5PeInfo pe;
        if (!pc5_join(exe, sizeof(exe), top, batch->exe) && !pc5_pe_read(exe, &pe) && (pe.bits == 32 || pe.bits == 64))
            program->bits = pe.bits;
    }
    pc5_copy(own, sizeof(own), batch->exe);
    slash = strrchr(own, '/');
    if (slash) *slash = 0; else own[0] = 0;
    if (strcmp(own, batch->cwd)) windows_path(info->folder, batch->cwd, 1, work, work_size);
    pc5_free(batch);
    return 0;
}

int pc5_game_program(const char *root, const char *id, char *out, size_t size)
{
    Pc5Info info, program;
    char arguments[512], work[PC5_PATH + 32], error[PC5_ERROR];

    if (pc5_info_read(root, id, &info) ||
        start_program(root, id, &info, &program, arguments, sizeof(arguments), work, sizeof(work), error, sizeof(error)))
        return -1;
    char top[PC5_PATH];
    return game_dir(root, id, &info, top, sizeof(top)) || pc5_format(out, size, "%s/%s", top, program.exe);
}

/* profiles.lst, when there is one: the line for file added or taken out. */
static int index_update(const char *root, const char *file, int add)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 }, out = { 0 };
    int present = 0, status = 0;

    if (pc5_format(path, sizeof(path), "%s/profiles/profiles.lst", root) || !pc5_is_file(path)) return 0;
    if (pc5_read_file(path, &text, 64 * 1024)) { pc5_buf_free(&text); return -1; }
    for (char *line = (char *)text.data, *next; line && *line; line = next) {
        char *end;
        next = strchr(line, '\n');
        end = next ? next : line + strlen(line);
        if (next) next++;
        char *begin = line;
        trim(&begin, &end);
        int same = (size_t)(end - begin) == strlen(file) && !memcmp(begin, file, strlen(file));
        present |= same;
        if (same && !add) continue;
        if (end > begin) { pc5_buf_put(&out, begin, (size_t)(end - begin)); pc5_buf_puts(&out, "\n"); }
    }
    if (add && !present) { pc5_buf_puts(&out, file); pc5_buf_puts(&out, "\n"); }
    if ((add && !present) || (!add && present)) status = pc5_write_file(path, out.data ? out.data : (uint8_t *)"", out.len);
    pc5_buf_free(&text);
    pc5_buf_free(&out);
    return status;
}

/* The player's Wine log channels for one game, for a report that needs more than PC5 logs:
 * the first line of prefixes/<id>/pc5/winedebug.txt that isn't empty or a comment (# or ;),
 * in place of the title's (err+all,+loaddll,+process). "" when there is none, or when it
 * has more than prospero-win's [debug] winedebug takes: letters, digits and _ + - , = ., 127
 * at most. */
static void game_winedebug(const char *root, const char *id, char *out, size_t size)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };

    out[0] = 0;
    /* A detailed log asked for its issue (pc5_detailed_set): its channels, checked, for this start. */
    {
        char debug[256];
        int issue;
        if (!pc5_detailed_peek(root, id, debug, sizeof(debug), &issue) && debug[0] && strlen(debug) < 128 &&
            strlen(debug) < size) {
            memcpy(out, debug, strlen(debug) + 1);
            return;
        }
    }
    if (pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/winedebug.txt", root, id) ||
        pc5_read_file(path, &text, 4096) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return;
    }
    for (char *line = (char *)text.data, *next; line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        while (*line == ' ' || *line == '\t') line++;
        size_t n = strlen(line);
        while (n && (line[n - 1] == ' ' || line[n - 1] == '\t' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n || line[0] == '#' || line[0] == ';') continue;
        int ok = n < 128 && n < size;
        for (size_t i = 0; ok && i < n; i++) {
            char c = line[i];
            ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '+' ||
                 c == '-' || c == ',' || c == '=' || c == '.';
        }
        if (ok) memcpy(out, line, n + 1);
        break;
    }
    pc5_buf_free(&text);
}

/* Unreal's starter: <Name>.exe beside the game's Engine folder and <Name>\Binaries\Win64\
 * <Name>-Win64-Shipping.exe. It only checks for the Visual C++ runtime and starts that program.
 * On the console its check fails though Wine has the runtime, and it then runs the runtime's
 * installer, which can't run there, and closes (RV There Yet). The game's program is started in
 * its place, as the starter would; launch.txt stays the starter's (launch_options). */
int pc5_game_launch_options(const char *root, const char *id, char *out, size_t size)
{
    Pc5Info info;
    if (size) out[0] = 0;
    if (pc5_info_read(root, id, &info)) return -1;
    launch_options(root, id, &info, out, size);
    return 0;
}

int pc5_game_launch_options_set(const char *root, const char *id, const char *text)
{
    Pc5Info info;
    char path[PC5_PATH], dir[PC5_PATH], top[PC5_PATH];
    Pc5Buf old = { 0 }, out = { 0 };
    int status;

    if (pc5_info_read(root, id, &info) || game_dir(root, id, &info, top, sizeof(top))) return -1;
    pc5_copy(dir, sizeof(dir), info.exe);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0; else dir[0] = 0;
    if (pc5_format(path, sizeof(path), "%s%s%s/launch.txt", top, dir[0] ? "/" : "", dir)) return -1;
    /* Its notes stay; its options line is text. */
    if (!pc5_read_file(path, &old, 4096) && !pc5_buf_terminate(&old))
        for (char *line = (char *)old.data, *next; line && *line; line = next) {
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '#' || *p == ';') { pc5_buf_puts(&out, line); pc5_buf_puts(&out, "\n"); }
        }
    status = pc5_buf_puts(&out, text) || pc5_buf_puts(&out, "\n") || pc5_write_file(path, out.data, out.len);
    pc5_buf_free(&old);
    pc5_buf_free(&out);
    return status ? -1 : 0;
}

static void unreal_starter(const char *top, Pc5Info *program)
{
    const char *slash = strrchr(program->exe, '/'), *name = slash ? slash + 1 : program->exe;
    size_t n = strlen(name), at = slash ? (size_t)(slash - program->exe) + 1 : 0, shipping = strlen("-win64-shipping");
    char stem[PC5_NAME], relative[PC5_PATH], starter[PC5_PATH], found[PC5_PATH];
    struct stat st;

    if (!top[0] || n <= 4 || n - 4 >= sizeof(stem) || pc5_casecmp(name + n - 4, ".exe")) return;
    memcpy(stem, name, n - 4);
    stem[n - 4] = 0;
    if (n - 4 > shipping && !pc5_casecmp(stem + n - 4 - shipping, "-win64-shipping")) return;
    /* A starter is small (some 300 KB); the game's own program, which may be named so too, isn't. */
    if (pc5_join(starter, sizeof(starter), top, program->exe) || stat(starter, &st) || st.st_size > (4 << 20)) return;
    if (pc5_format(relative, sizeof(relative), "%.*sEngine", (int)at, program->exe) ||
        resolve_ci(top, relative, found, sizeof(found)) || !pc5_is_dir(found))
        return;
    if (pc5_format(relative, sizeof(relative), "%.*s%s/Binaries/Win64/%s-Win64-Shipping.exe", (int)at, program->exe, stem,
                   stem) ||
        resolve_ci(top, relative, found, sizeof(found)) || !pc5_is_file(found) || strlen(found) <= strlen(top) + 1 ||
        strncmp(found, top, strlen(top)) || found[strlen(top)] != '/')
        return;
    pc5_copy(program->exe, sizeof(program->exe), found + strlen(top) + 1);
}

/* 1 when SDL (SDL2.dll or SDL3.dll) is beside the program in dir. SDL names every way it can
 * draw (Direct3D 9, 11 and 12, OpenGL, Vulkan) and picks one while the program runs, so the
 * names its program or SDL carries don't say Direct3D 12: ScummVM 2026 with SDL3, taken for
 * Direct3D 12, got no OpenGL and closed with "Could not load any graphics mode" (#973). */
static int sdl_beside(const char *dir)
{
    char file[PC5_PATH];
    return dir[0] && ((!resolve_ci(dir, "SDL3.dll", file, sizeof(file)) && pc5_is_file(file)) ||
                      (!resolve_ci(dir, "SDL2.dll", file, sizeof(file)) && pc5_is_file(file)));
}

int pc5_profile_refresh(const char *root, const char *id, char *error, size_t size)
{
    Pc5Info info, program;
    Pc5Controls controls;
    char arguments[512], options[512], work[PC5_PATH + 32], path[PC5_PATH], file[PC5_ID + 16], folder[PC5_PATH],
         own[256];
    static char text[4096];
    Pc5Buf old = { 0 };
    int status = 0;

    if (pc5_info_read(root, id, &info)) {
        snprintf(error, size, N_("PC5's notes on this game are missing."));
        return -1;
    }
    /* A game played from its USB drive: its folder linked to the drive it is in now. */
    if (info.usb[0] && pc5_usb_link(root, id, &info, error, size)) return -1;
    char top[PC5_PATH];
    if (game_dir(root, id, &info, top, sizeof(top))) top[0] = 0;
    /* A game started from a batch file: the program it starts, with its arguments and folder. */
    if (start_program(root, id, &info, &program, arguments, sizeof(arguments), work, sizeof(work), error, size))
        return -1;
    if (!work[0]) unreal_starter(top, &program);
    /* A game installed as drawing with Windows itself may load Direct3D or Vulkan at run
     * time (before 1.6.1 PC5 didn't look): what its program names, kept in its notes. */
    /* ... and one installed as drawing with OpenGL may be a Unity game's, which draws with
     * Direct3D (before 2.3.4 PC5 didn't tell for an old one, before 2.3.5 for a newer one, which
     * may also have been taken for Direct3D 12): its Direct3D, kept in its notes too. */
    if ((info.api == PC5_API_GDI || info.api == PC5_API_OPENGL || info.api == PC5_API_D3D12) &&
        top[0] && !pc5_format(path, sizeof(path), "%s/%s", top, program.exe)) {
        Pc5PeInfo pe;
        uint32_t named = info.api == PC5_API_GDI ? pc5_pe_named_libraries(path) & PC5_IMPORT_DRAWING
                         : pc5_pe_read(path, &pe)  ? 0
                                                   : pc5_pe_unity_direct3d(path, pe.imports);
        /* ... or it names none, but it or a library beside it imports D3DX, Direct3D's helper
         * library, and loads that Direct3D itself (WRC Powerslide; before 2.4.6 PC5 didn't look). */
        if (!named && info.api == PC5_API_GDI && !pc5_pe_read(path, &pe)) {
            char dir[PC5_PATH];
            char *slash;
            pc5_copy(dir, sizeof(dir), path);
            if ((slash = strrchr(dir, '/'))) *slash = 0;
            if (slash && !pc5_java_beside(dir) && !pc5_gl_framework_beside(dir))
                named = pc5_pe_d3dx_drawing(pe.imports | pc5_dll_imports_in(dir));
        }
        /* ... but not a program that draws through SDL, which a plain Windows program's setup
         * suits: OpenGL through Zink and Direct3D 9 to 11 through DXVK (#973). */
        if (named && info.api == PC5_API_GDI) {
            char dir[PC5_PATH];
            char *slash;
            pc5_copy(dir, sizeof(dir), path);
            if ((slash = strrchr(dir, '/'))) *slash = 0;
            if (slash && sdl_beside(dir)) named = 0;
        }
        if (named) {
            info.api = program.api = pc5_api_from_imports(named);
            if (!pc5_info_text(&info, text, sizeof(text)) &&
                !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id))
                pc5_write_file(path, text, strlen(text));
        }
    }
    /* An Unreal Engine 5 game installed before 1.9.7 as drawing with Direct3D 11 (its imports
     * name only that or DXGI, and it loads d3d12.dll itself): Direct3D 12, kept in its notes.
     * So is one installed before 2.7.3 with 12on7\D3D12.dll beside it, taken for Direct3D 9
     * to 11 (Red Dead Redemption 2, #874). */
    if ((info.api == PC5_API_D3D11 || info.api == PC5_API_D3D10 || info.api == PC5_API_D3D9) &&
        !pc5_format(path, sizeof(path), "%s/prefixes/%s/drive_c/Games/%s/%s", root, id, info.folder, program.exe)) {
        Pc5PeInfo pe;
        if (!pc5_pe_read(path, &pe) && pc5_pe_unreal_d3d12(path, pe.imports & PC5_IMPORT_DRAWING)) {
            info.api = program.api = PC5_API_D3D12;
            if (!pc5_info_text(&info, text, sizeof(text)) &&
                !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id))
                pc5_write_file(path, text, strlen(text));
        }
    }
    /* A DirectDraw game that carries its own ddraw.dll drawing with Direct3D 9 (a wrapper such
     * as Classic REbirth's or DDrawCompat's): Direct3D 9, so its Graphics API changes what
     * draws it (DXVK, or Wine's own Direct3D 9); kept in its notes. */
    if (info.api == PC5_API_DDRAW &&
        !pc5_format(path, sizeof(path), "%s/prefixes/%s/drive_c/Games/%s/%s", root, id, info.folder, program.exe)) {
        char dir[PC5_PATH], dll[PC5_PATH];
        Pc5PeInfo pe;
        char *slash = strrchr(path, '/');
        pc5_copy(dir, sizeof(dir), path);
        if (slash) dir[slash - path] = 0;
        if (slash && !resolve_ci(dir, "ddraw.dll", dll, sizeof(dll)) && pc5_is_file(dll) && !pc5_pe_read(dll, &pe) && pe.dll &&
            (pe.imports & PC5_IMPORT_D3D9)) {
            info.api = program.api = PC5_API_D3D9;
            if (!pc5_info_text(&info, text, sizeof(text)) &&
                !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id))
                pc5_write_file(path, text, strlen(text));
        }
    }
    /* A Godot game installed before 1.9.8, or a bgfx game set up to draw with OpenGL before
     * 2.4.4, as drawing with Direct3D (what its program imports or names): OpenGL, kept in its
     * notes. Its program is read once (pc5/opengl.txt says it was). */
    if (info.api != PC5_API_OPENGL && info.api != PC5_API_DDRAW &&
        !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/opengl.txt", root, id) && !pc5_exists(path)) {
        char marker[PC5_PATH];
        int opengl = 0;
        pc5_copy(marker, sizeof(marker), path);
        if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/drive_c/Games/%s/%s", root, id, info.folder, program.exe) &&
            (opengl = pc5_pe_draws_opengl(path))) {
            info.api = program.api = PC5_API_OPENGL;
            if (!pc5_info_text(&info, text, sizeof(text)) &&
                !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id))
                pc5_write_file(path, text, strlen(text));
        }
        const char *note = opengl ? "# PC5 read the game's program: it draws with OpenGL\nopengl\n"
                                  : "# PC5 read the game's program: it doesn't draw with OpenGL only\nother\n";
        pc5_write_file(marker, note, strlen(note));
    }
    /* A Java game installed before 1.8.2, or an FNA or MonoGame OpenGL game before 2.3.1, as
     * drawing with Windows itself (or what its runtime's libraries import): neither its program
     * nor the libraries beside it import anything to draw with, and a Java runtime or such a
     * framework is beside it, so it draws with OpenGL (pc5_folder_api), kept in its notes. */
    if (info.api != PC5_API_OPENGL) {
        char dir[PC5_PATH];
        Pc5PeInfo pe;
        program_folder(root, id, &program, dir, sizeof(dir));
        if (dir[0] && (pc5_java_beside(dir) || pc5_gl_framework_beside(dir)) &&
            top[0] && !pc5_format(path, sizeof(path), "%s/%s", top, program.exe) &&
            !pc5_pe_read(path, &pe) && !(pe.imports & PC5_IMPORT_DRAWING) && !(pc5_dll_imports_in(dir) & PC5_IMPORT_DRAWING)) {
            info.api = program.api = PC5_API_OPENGL;
            if (!pc5_info_text(&info, text, sizeof(text)) &&
                !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id))
                pc5_write_file(path, text, strlen(text));
        }
    }
    /* A program that draws through SDL, taken for Direct3D 12 for the names it or SDL carries
     * (ScummVM 2026 with SDL3, #973): it imports nothing to draw with and has no Agility SDK,
     * so it is a plain Windows program, which gets OpenGL through Zink and Direct3D 9 to 11
     * through DXVK; kept in its notes. Without OpenGL it closes when it asks for it. */
    if (info.api == PC5_API_D3D12 && !arguments_want_d3d12(arguments)) {
        char dir[PC5_PATH], agility[PC5_PATH];
        Pc5PeInfo pe;
        program_folder(root, id, &program, dir, sizeof(dir));
        if (sdl_beside(dir) && top[0] && !pc5_format(path, sizeof(path), "%s/%s", top, program.exe) &&
            !pc5_pe_read(path, &pe) && !(pe.imports & PC5_IMPORT_DRAWING) &&
            (resolve_ci(dir, "D3D12/D3D12Core.dll", agility, sizeof(agility)) || !pc5_is_file(agility))) {
            info.api = program.api = PC5_API_GDI;
            if (!pc5_info_text(&info, text, sizeof(text)) &&
                !pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/info.txt", root, id))
                pc5_write_file(path, text, strlen(text));
        }
    }
    /* launch.txt beside the program chosen (a batch file's options come first). */
    launch_options(root, id, &info, options, sizeof(options));
    if (options[0]) {
        size_t n = strlen(arguments);
        if (pc5_format(arguments + n, sizeof(arguments) - n, "%s%s", n ? " " : "", options)) {
            snprintf(error, size, N_("The game's launch options are too long: 511 characters at most."));
            return -1;
        }
    }
    pc5_controls_load(root, id, &controls);
    /* A game from GOG without launch.txt: the arguments GOG starts its program with (#994). */
    if (!options[0]) {
        gog_task_arguments(root, id, &info, options, sizeof(options));
        size_t n = strlen(arguments);
        if (options[0] && pc5_format(arguments + n, sizeof(arguments) - n, "%s%s", n ? " " : "", options)) arguments[n] = 0;
    }
    /* A game PC5 knows, without launch.txt: the options its own launcher would give it. */
    if (!options[0]) {
        char known[256];
        pc5_known_arguments(program.exe, desktop_size(&program, &controls), known, sizeof(known));
        size_t n = strlen(arguments);
        if (known[0] && pc5_format(arguments + n, sizeof(arguments) - n, "%s%s", n ? " " : "", known)) arguments[n] = 0;
    }
    /* A Godot 4 game that crashed in OpenGL: Direct3D 12 (#1037), unless its arguments name a
     * drawing (launch.txt is the player's). First: Godot gives the game what follows "--". Also
     * after a crash an earlier PC5 kept the log of, before it knew to switch. */
    pc5_godot_earlier(root, id);
    if (pc5_godot_drawing(root, id) == PC5_GODOT_D3D12 && !pc5_godot_names_drawing(arguments)) {
        char rest[sizeof(arguments)];
        pc5_copy(rest, sizeof(rest), arguments);
        if (pc5_format(arguments, sizeof(arguments), "%s%s%s", PC5_GODOT_D3D12_OPTIONS, rest[0] ? " " : "", rest))
            pc5_copy(arguments, sizeof(arguments), rest);
    }
    program_folder(root, id, &program, folder, sizeof(folder));
    pc5_own_dlls(folder, own, sizeof(own));
    snprintf(file, sizeof(file), "%s.profile", id);
    if (pc5_profile_text_at(id, &program, arguments, &controls, own, work[0] ? work : NULL, text, sizeof(text)) ||
        pc5_format(path, sizeof(path), "%s/profiles/%s", root, file)) {
        snprintf(error, size, N_("The game's path is too long for Windows."));
        return -1;
    }
    {
        char channels[128];
        size_t n = strlen(text);
        game_winedebug(root, id, channels, sizeof(channels));
        /* In the profile's [debug] when it has one (it is the last section: WineD3D on Vulkan). */
        if (channels[0] && pc5_format(text + n, sizeof(text) - n, strstr(text, "\n[debug]\n") ? "winedebug = %s\n"
                                                                                               : "\n[debug]\nwinedebug = %s\n",
                                      channels))
            text[n] = 0;
    }
    if (pc5_read_file(path, &old, sizeof(text)) || old.len != strlen(text) || memcmp(old.data, text, old.len))
        status = pc5_write_file(path, text, strlen(text));
    pc5_buf_free(&old);
    if (status) snprintf(error, size, N_("PC5 can't write the game's profile: %s."), strerror(errno));
    else index_update(root, file, 1);
    /* A start of the game's own program: any hand-offs before it are done with. */
    if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/handoff-count.txt", root, id)) unlink(path);
    if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/handoff-parent.txt", root, id)) unlink(path);
    return status;
}

/* ---- a Java game's launcher ---------------------------------------------------------- */

static int resolve_ci(const char *base, const char *relative, char *out, size_t size);

/* A program made with Java's jpackage finds its app folder (app\<program>.cfg beside it)
 * through PATH: when PATH lacks it, the program adds it and starts itself again, which a
 * program on the console can't. With it in PATH from the start (WINEPATH, which Wine puts
 * first in PATH), it runs its game in its own process. */
int pc5_game_winepath(const char *root, const char *id, char *out, size_t size)
{
    Pc5Info info, program;
    char arguments[512], work[PC5_PATH + 32], error[PC5_ERROR], dir[PC5_PATH], cfg[PC5_PATH], found[PC5_PATH],
         windows[PC5_PATH + 32];
    const char *slash, *name;
    size_t base;

    out[0] = 0;
    if (pc5_info_read(root, id, &info) ||
        start_program(root, id, &info, &program, arguments, sizeof(arguments), work, sizeof(work), error, sizeof(error)))
        return -1;
    program_folder(root, id, &program, dir, sizeof(dir));
    slash = strrchr(program.exe, '/');
    name = slash ? slash + 1 : program.exe;
    base = strlen(name) > 4 && pc5_ends_with_ci(name, ".exe") ? strlen(name) - 4 : 0;
    if (!dir[0] || !base || pc5_format(cfg, sizeof(cfg), "app/%.*s.cfg", (int)base, name) ||
        resolve_ci(dir, cfg, found, sizeof(found)) || !pc5_is_file(found))
        return -1;
    windows_path(info.folder, program.exe, 0, windows, sizeof(windows));
    if (strchr(windows, ';')) return -1;   /* PATH's separator: it can't be in PATH */
    return pc5_format(out, size, "%s\\app", windows);
}

/* ---- a launcher's hand-off ------------------------------------------------------------ */

enum { HANDOFFS_IN_A_ROW = 3 };

/* 1 when s starts with prefix, letters of either case alike (ASCII). */
static int starts_with_case(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++) {
        char a = *s, b = *prefix;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (!a || a != b) return 0;
    }
    return 1;
}

int pc5_handoff_env(const char *root, const char *id, char *file, size_t file_size, char *dir, size_t dir_size)
{
    Pc5Info info;
    if (pc5_info_read(root, id, &info) ||
        pc5_format(file, file_size, "%s/prefixes/%s/pc5/handoff.txt", root, id) ||
        pc5_format(dir, dir_size, "C:\\Games\\%s\\", info.folder))
        return -1;
    for (char *p = dir; *p; p++) if (*p == '/') *p = '\\';
    return 0;
}

/* The bits of a program a launcher hands off to, and what it draws with, as installing notes
 * them for a game's program (pc5_folder_api): its own imports, then the libraries it names to
 * load at run time, then the libraries beside it, then a Java runtime beside it (OpenGL). What
 * it can't tell stays as the game's notes say: a launcher and its game may differ in both
 * (a 32-bit launcher for a 64-bit game). */
static void handed_program(const char *path, const char *dir, Pc5Info *program)
{
    Pc5PeInfo pe;
    uint32_t drawing;

    if (pc5_pe_read(path, &pe) || pe.dll) return;
    if (pe.bits == 32 || pe.bits == 64) program->bits = pe.bits;
    if (pc5_pe_draws_opengl(path)) program->api = PC5_API_OPENGL;   /* Godot, bgfx on OpenGL: whatever it imports */
    else if ((drawing = (pe.imports | pc5_pe_unity_direct3d(path, pe.imports)) & PC5_IMPORT_DRAWING) ||
             (drawing = pc5_pe_named_libraries(path) & PC5_IMPORT_DRAWING) ||
        (dir[0] && (drawing = pc5_dll_imports_in(dir) & PC5_IMPORT_DRAWING)))
        program->api = pc5_api_from_imports(pc5_pe_unreal_d3d12(path, drawing) ? drawing | PC5_IMPORT_D3D12 : drawing);
    else if (dir[0] && (pc5_java_beside(dir) || pc5_gl_framework_beside(dir)))
        program->api = PC5_API_OPENGL;
    else if ((drawing = pc5_pe_d3dx_drawing(pe.imports | (dir[0] ? pc5_dll_imports_in(dir) : 0))))
        program->api = pc5_api_from_imports(drawing);   /* D3DX's Direct3D, loaded at run time */
}

int pc5_handoff_take(const char *root, const char *id, char *error, size_t size)
{
    char file[PC5_PATH], dir[PC5_PATH], path[PC5_PATH], relative[PC5_PATH], cwd[PC5_PATH], arguments[512],
         folder[PC5_PATH], own[256], count_file[PC5_PATH], note[16];
    static char text[4096], parent[PC5_PATH * 2 + 4096 + 8];
    const char *line[6] = { "", "", "", "", "", "" };
    Pc5Buf handed = { 0 }, count_text = { 0 };
    Pc5Info info;
    Pc5Controls controls;
    int count = 0;

    error[0] = 0;
    if (pc5_handoff_env(root, id, file, sizeof(file), dir, sizeof(dir))) {
        snprintf(error, size, N_("PC5's notes on this game are missing."));
        return -1;
    }
    if (pc5_read_file(file, &handed, 16384) || pc5_buf_terminate(&handed)) {
        pc5_buf_free(&handed);
        return 0;   /* none */
    }
    unlink(file);   /* taken, whatever comes of it */
    char *at = (char *)handed.data;
    for (int i = 0; i < 6 && at; i++) {
        char *end = strchr(at, '\n');
        if (end) {
            if (end > at && end[-1] == '\r') end[-1] = 0;
            *end++ = 0;
        }
        line[i] = at;
        at = end;
    }
    /* The launcher's own lines after the program's (Wine patch 1125), kept for below. */
    parent[0] = 0;
    if (line[3][0]) snprintf(parent, sizeof(parent), "%s\n%s\n%s\n", line[3], line[4], line[5]);
    pc5_info_read(root, id, &info);
    /* Its program: in the game's folder, there, a Windows program. Resolve case-insensitively
     * on the console's case-sensitive filesystem so launchers whose CreateProcess path differs
     * in letter casing from the installed tree (e.g. Cloudheim #932) still hand off cleanly. */
    const char *inside = line[0] + strlen(dir), *dot = strrchr(line[0], '.');
    int ok = starts_with_case(line[0], dir) && *inside && !strstr(inside, "..") && dot && !pc5_casecmp(dot, ".exe") &&
             !pc5_format(relative, sizeof(relative), "%s", inside);
    for (char *p = relative; ok && *p; p++) if (*p == '\\') *p = '/';
    char top[PC5_PATH];
    ok = ok && !game_dir(root, id, &info, top, sizeof(top)) &&
         !resolve_ci(top, relative, path, sizeof(path)) && pc5_is_file(path);
    if (ok) {
        size_t tlen = strlen(top);
        if (strlen(path) > tlen + 1 && path[tlen] == '/')
            pc5_copy(relative, sizeof(relative), path + tlen + 1);
    }
    if (!ok) {
        snprintf(error, size, N_("The program its launcher started isn't one of the game's: %.200s"), line[0]);
        pc5_buf_free(&handed);
        return -1;
    }
    /* Its arguments: the command line after the program, quoted or not. */
    const char *args = line[1];
    if (*args == '"') {
        const char *close = strchr(args + 1, '"');
        args = close ? close + 1 : args + strlen(args);
    } else {
        while (*args && *args != ' ' && *args != '\t') args++;
    }
    while (*args == ' ' || *args == '\t') args++;
    if (pc5_format(arguments, sizeof(arguments), "%s", args)) {
        snprintf(error, size, N_("The arguments its launcher gave are too long."));
        pc5_buf_free(&handed);
        return -1;
    }
    for (size_t n = strlen(arguments); n && (arguments[n - 1] == ' ' || arguments[n - 1] == '\t'); n--) arguments[n - 1] = 0;
    /* Its working folder, when it is in the game's folder; the program's own otherwise. */
    const char *work = NULL;
    if (starts_with_case(line[2], dir) || (strlen(line[2]) + 1 == strlen(dir) && starts_with_case(dir, line[2]))) {
        if (!pc5_format(cwd, sizeof(cwd), "%s", line[2]) && !strstr(cwd, "..")) {
            size_t n = strlen(cwd);
            if (n > 3 && cwd[n - 1] == '\\') cwd[n - 1] = 0;
            work = cwd;
        }
    }
    pc5_buf_free(&handed);
    /* Not a fourth in a row: a launcher and its game that keep starting each other. */
    if (!pc5_format(count_file, sizeof(count_file), "%s/prefixes/%s/pc5/handoff-count.txt", root, id) &&
        !pc5_read_file(count_file, &count_text, 64) && !pc5_buf_terminate(&count_text))
        count = atoi((char *)count_text.data);
    pc5_buf_free(&count_text);
    if (count >= HANDOFFS_IN_A_ROW) {
        unlink(count_file);
        if (!pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/handoff-parent.txt", root, id)) unlink(path);
        snprintf(error, size, N_("Its programs kept starting each other: %d hand-offs in a row."), count);
        return -1;
    }
    snprintf(note, sizeof(note), "%d\n", count + 1);
    pc5_write_file(count_file, note, strlen(note));
    /* The profile for it, for this start, with its own bits and drawing. */
    Pc5Info program = info;
    pc5_copy(program.exe, sizeof(program.exe), relative);
    pc5_controls_load(root, id, &controls);
    program_folder(root, id, &program, folder, sizeof(folder));
    handed_program(path, folder, &program);
    pc5_own_dlls(folder, own, sizeof(own));
    if (pc5_profile_text_at(id, &program, arguments, &controls, own, work, text, sizeof(text)) ||
        pc5_format(path, sizeof(path), "%s/profiles/%s.profile", root, id)) {
        snprintf(error, size, N_("The program's path is too long for Windows."));
        return -1;
    }
    {
        char channels[128];
        size_t n = strlen(text);
        game_winedebug(root, id, channels, sizeof(channels));
        if (channels[0] && pc5_format(text + n, sizeof(text) - n, strstr(text, "\n[debug]\n") ? "winedebug = %s\n"
                                                                                               : "\n[debug]\nwinedebug = %s\n",
                                      channels))
            text[n] = 0;
    }
    {
        /* The launcher, for the program it started, which sees it as its parent (Wine patches
         * 1082 and 1125, pc5_handoff_parent): its path, command line and working folder, as
         * Wine wrote them after the program's; from an older Wine, its path in its profile. */
        Pc5Buf prev = { 0 };
        char parent_file[PC5_PATH];
        const char *exe = NULL;
        if (!parent[0] && !pc5_read_file(path, &prev, 16384) && !pc5_buf_terminate(&prev)) {
            for (char *p = (char *)prev.data; p && *p; ) {
                char *nl = strchr(p, '\n');
                if (nl) *nl = 0;
                if (!strncmp(p, "executable = ", 13)) {
                    exe = p + 13;
                    size_t elen = strlen(exe);
                    while (elen && (exe[elen - 1] == '\r' || exe[elen - 1] == ' ')) ((char *)exe)[--elen] = 0;
                    break;
                }
                p = nl ? nl + 1 : NULL;
            }
            if (exe && exe[0]) snprintf(parent, sizeof(parent), "%s\n", exe);
        }
        if (parent[0] &&
            !pc5_format(parent_file, sizeof(parent_file), "%s/prefixes/%s/pc5/handoff-parent.txt", root, id))
            pc5_write_file(parent_file, parent, strlen(parent));
        pc5_buf_free(&prev);
    }
    if (pc5_write_file(path, text, strlen(text))) {
        snprintf(error, size, N_("PC5 can't write the game's profile: %s."), strerror(errno));
        return -1;
    }
    snprintf(path, sizeof(path), "%s.profile", id);
    index_update(root, path, 1);
    return 1;
}

int pc5_handoff_parent(const char *root, const char *id, Pc5HandoffParent *parent)
{
    char file[PC5_PATH];
    Pc5Buf text = { 0 };
    char *line[3] = { NULL, NULL, NULL }, *at;
    int found = 0;

    memset(parent, 0, sizeof(*parent));
    if (pc5_format(file, sizeof(file), "%s/prefixes/%s/pc5/handoff-parent.txt", root, id)) return 0;
    if (!pc5_read_file(file, &text, 16384) && !pc5_buf_terminate(&text)) {
        at = (char *)text.data;
        for (int i = 0; i < 3 && at; i++) {
            char *end = strchr(at, '\n');
            if (end) *end++ = 0;
            size_t n = strlen(at);
            while (n && (at[n - 1] == '\r' || at[n - 1] == ' ')) at[--n] = 0;
            line[i] = at;
            at = end;
        }
        /* Its file name: after its folder, or all of it (as PC5 wrote it before). */
        const char *name = line[0] ? strrchr(line[0], '\\') : NULL;
        name = name ? name + 1 : line[0];
        if (name && name[0] && !pc5_format(parent->name, sizeof(parent->name), "%s", name)) {
            found = 1;
            if (name != line[0]) pc5_format(parent->path, sizeof(parent->path), "%s", line[0]);
            if (line[1] && pc5_format(parent->command, sizeof(parent->command), "%s", line[1])) parent->command[0] = 0;
            if (line[2] && pc5_format(parent->dir, sizeof(parent->dir), "%s", line[2])) parent->dir[0] = 0;
        }
        unlink(file);
    }
    pc5_buf_free(&text);
    return found;
}

/* ---- the library ------------------------------------------------------------------- */

static int by_title(const void *a, const void *b)
{
    const Pc5Game *x = a, *y = b;
    int order = pc5_casecmp(x->title, y->title);
    return order ? order : strcmp(x->id, y->id);
}

static int count_leftovers(const char *root)
{
    char path[PC5_PATH];
    DIR *dir;
    struct dirent *entry;
    int count = 0;

    if (pc5_format(path, sizeof(path), "%s/prefixes", root) || !(dir = opendir(path))) return 0;
    while ((entry = readdir(dir)))
        count += !strncmp(entry->d_name, ".installing-", 12) || !strncmp(entry->d_name, ".removing-", 10) ||
                 !strncmp(entry->d_name, ".updating-", 10) || !strncmp(entry->d_name, ".resetting-", 11) ||
                 !strncmp(entry->d_name, ".reset-old-", 11);
    closedir(dir);
    if (!pc5_format(path, sizeof(path), "%s/saves", root) && (dir = opendir(path))) {
        while ((entry = readdir(dir))) count += !strncmp(entry->d_name, ".keeping-", 9);
        closedir(dir);
    }
    return count;
}

static int reset_pending(const char *root, const char *prefix);

int pc5_library_load(const char *root, Pc5Library *library)
{
    PwWineLibrary *loaded = pc5_alloc(sizeof(*loaded));

    memset(library, 0, sizeof(*library));
    if (!loaded) return -1;
    pw_wine_library_load(loaded, root);
    for (uint32_t i = 0; i < loaded->count && library->count < PC5_MAX_GAMES; i++) {
        const PwWineLibraryEntry *entry = &loaded->entries[i];
        Pc5Game *game = &library->games[library->count++];
        char marker[PC5_PATH];
        Pc5Info info;

        memset(game, 0, sizeof(*game));
        pc5_copy(game->file, sizeof(game->file), entry->file);
        if (entry->status != PW_OK) {
            snprintf(game->id, sizeof(game->id), "%.*s", (int)(strlen(entry->file) > 8 ? strlen(entry->file) - 8 : 0),
                     entry->file);
            pc5_copy(game->title, sizeof(game->title), game->id);
            snprintf(game->problem, sizeof(game->problem), N_("Its profile has a mistake (%s)."), pw_result_name(entry->status));
            /* A game PC5 installed has its own folder, named after it: uninstalling
             * it deletes that folder too, not only the profile. */
            if (!pc5_info_read(root, game->id, &info)) {
                pc5_copy(game->prefix, sizeof(game->prefix), game->id);
                pc5_copy(game->title, sizeof(game->title), info.title[0] ? info.title : game->id);
            }
            continue;
        }
        const PwAppProfile *app = &entry->profile.app;
        pc5_copy(game->id, sizeof(game->id), app->id);
        pc5_copy(game->title, sizeof(game->title), app->name);
        pc5_copy(game->prefix, sizeof(game->prefix), app->prefix);
        pc5_copy(game->executable, sizeof(game->executable), app->executable);
        if (strcmp(app->prefix, "default")) pc5_format(marker, sizeof(marker), "%s/prefixes/%s/system.reg", root, app->prefix);
        else pc5_format(marker, sizeof(marker), "%s/prefix/system.reg", root);
        game->playable = pc5_is_file(marker);
        if (!game->playable) snprintf(game->problem, sizeof(game->problem), N_("Its Windows folder is missing."));
        /* Its Windows being reset, the game in two places until it is finished. */
        if (game->playable && strcmp(app->prefix, "default") && reset_pending(root, app->prefix)) {
            game->playable = 0;
            snprintf(game->problem, sizeof(game->problem), N_("Resetting its Windows isn't finished: close PC5 and open it again."));
        }
        if (!strcmp(app->prefix, app->id) && !pc5_info_read(root, app->id, &info)) {
            game->pc5 = 1;
            game->bits = info.bits == 64 ? 64 : 32;
            game->vulkan = info.api > PC5_API_DDRAW;
            game->api = (int)info.api;
            pc5_detail_text(info.bits, info.api, info.bytes, game->detail, sizeof(game->detail));
            /* Played from its USB drive: said first ("USB · 64-bit · ..."). */
            if ((game->usb = info.usb[0] != 0)) {
                char detail[sizeof(game->detail)];
                snprintf(detail, sizeof(detail), "USB \xc2\xb7 %s", game->detail);
                pc5_copy(game->detail, sizeof(game->detail), detail);
            }
        } else {
            Pc5Api api = app->graphics == PW_APP_GRAPHICS_ZINK ? PC5_API_OPENGL :
                         app->graphics == PW_APP_GRAPHICS_DXVK ? PC5_API_D3D9 : PC5_API_GDI;
            game->bits = app->architecture == PW_APP_ARCH_PE64 ? 64 : 32;
            game->vulkan = 0;   /* not PC5's: its profile's desktop is its own */
            game->api = PC5_API_GDI;   /* nor its graphics */
            snprintf(game->detail, sizeof(game->detail), "%d-bit \xc2\xb7 %s",
                     game->bits,
                     api == PC5_API_D3D9 ? "DirectX" : pc5_api_name(api));
        }
    }
    pc5_free(loaded);
    qsort(library->games, (size_t)library->count, sizeof(library->games[0]), by_title);
    library->leftovers = count_leftovers(root);
    return 0;
}

int pc5_library_find(const Pc5Library *library, const char *id)
{
    for (int i = 0; i < library->count; i++)
        if (!strcmp(library->games[i].id, id)) return i;
    return -1;
}

int pc5_new_id(const char *root, const char *name, char *id, size_t size)
{
    char base[48], candidate[PC5_ID], path[PC5_PATH];
    size_t n = 0;
    PwWineLibrary *loaded = pc5_alloc(sizeof(*loaded));
    int status = -1;

    for (const unsigned char *p = (const unsigned char *)name; *p && n + 1 < sizeof(base); p++) {
        int c = pc5_lower(*p);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) base[n++] = (char)c;
        else if (n && base[n - 1] != '-') base[n++] = '-';
    }
    while (n && base[n - 1] == '-') n--;
    base[n] = 0;
    if (!n) snprintf(base, sizeof(base), "game");
    if (!loaded) return -1;
    pw_wine_library_load(loaded, root);
    for (int k = 1; k < 1000 && status; k++) {
        int taken = 0;
        if (k == 1) pc5_copy(candidate, sizeof(candidate), base);
        else snprintf(candidate, sizeof(candidate), "%s-%d", base, k);
        static const char *const places[] = { "profiles/%s.profile", "prefixes/%s", "prefixes/.installing-%s",
                                              "prefixes/.removing-%s", "prefixes/.updating-%s", "saves/.keeping-%s",
                                              "prefixes/.resetting-%s", "prefixes/.reset-old-%s" };
        for (size_t i = 0; i < sizeof(places) / sizeof(places[0]) && !taken; i++) {
            char format[64];
            snprintf(format, sizeof(format), "%%s/%s", places[i]);
            if (!pc5_format(path, sizeof(path), format, root, candidate)) taken |= pc5_exists(path);
        }
        for (uint32_t i = 0; i < loaded->count && !taken; i++)
            taken |= loaded->entries[i].status == PW_OK && (!strcmp(loaded->entries[i].profile.app.id, candidate) ||
                                                             !strcmp(loaded->entries[i].profile.app.prefix, candidate));
        if (!taken) status = pc5_format(id, size, "%s", candidate);
    }
    pc5_free(loaded);
    return status;
}

/* ---- deleting a folder, step by step ------------------------------------------------- */

int pc5_tree_delete_begin(Pc5Remove *remove, const char *path)
{
    if (!remove->stack && !(remove->stack = pc5_alloc(sizeof(*remove->stack) * REMOVE_STACK))) return -1;
    remove->top = 0;
    remove->done = remove->failed = 0;
    if (!pc5_exists(path)) { remove->done = 1; return 0; }
    pc5_copy(remove->stack[remove->top++], PC5_PATH, path);
    pc5_copy(remove->path, sizeof(remove->path), path);
    return 0;
}

int pc5_tree_delete_add(Pc5Remove *remove, const char *path)
{
    if (!remove->stack || remove->top >= REMOVE_STACK || !pc5_exists(path)) return remove->stack ? 0 : -1;
    /* under what is being deleted now: deleted after it */
    memmove(remove->stack + 1, remove->stack, sizeof(*remove->stack) * (size_t)remove->top);
    pc5_copy(remove->stack[0], PC5_PATH, path);
    remove->top++;
    remove->done = 0;
    return 0;
}

int pc5_remove_step(Pc5Remove *remove, int budget_ms)
{
    uint64_t until = pc5_now_ms() + (uint64_t)(budget_ms > 0 ? budget_ms : 1);

    while (remove->top > 0 && !remove->failed) {
        char *path = remove->stack[remove->top - 1], child[PC5_PATH], deeper[PC5_PATH] = "";
        struct stat st;
        DIR *dir;
        struct dirent *entry;

        if (lstat(path, &st)) { remove->top--; continue; }
        if (!S_ISDIR(st.st_mode)) {
            if (unlink(path) && errno != ENOENT) goto failed;
            remove->removed++;
            remove->top--;
            continue;
        }
        if (!(dir = opendir(path))) goto failed;
        while ((entry = readdir(dir))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if (pc5_join(child, sizeof(child), path, entry->d_name)) { closedir(dir); errno = ENAMETOOLONG; goto failed; }
            if (lstat(child, &st)) continue;
            if (S_ISDIR(st.st_mode)) {
                if (!deeper[0]) memcpy(deeper, child, sizeof(deeper));
            } else {
                if (unlink(child) && errno != ENOENT) { closedir(dir); goto failed; }
                remove->removed++;
            }
        }
        closedir(dir);
        if (deeper[0]) {
            if (remove->top >= REMOVE_STACK) { errno = ENAMETOOLONG; goto failed; }
            memcpy(remove->stack[remove->top++], deeper, PC5_PATH);
        } else {
            if (rmdir(path) && errno != ENOENT) goto failed;
            remove->removed++;
            remove->top--;
        }
        if (pc5_now_ms() >= until) break;
        continue;
failed:
        remove->failed = 1;
        snprintf(remove->error, sizeof(remove->error), N_("PC5 can't delete %s: %s."), path, strerror(errno));
        return 0;
    }
    if (!remove->top && !remove->failed) remove->done = 1;
    return remove->top > 0 && !remove->failed;
}

void pc5_remove_end(Pc5Remove *remove)
{
    pc5_free(remove->stack);
    remove->stack = NULL;
    remove->top = 0;
}

/* Session logs (prospero-win's, shared) that a game wrote. */
static void delete_logs(const char *root, const char *id)
{
    char path[PC5_PATH], file[PC5_PATH], wanted[PC5_ID + 16], head[512];
    DIR *dir;
    struct dirent *entry;

    if (pc5_format(path, sizeof(path), "%s/logs", root) || !(dir = opendir(path))) return;
    snprintf(wanted, sizeof(wanted), " profile=%s ", id);
    while ((entry = readdir(dir))) {
        int fd;
        ssize_t got;
        if (strncmp(entry->d_name, "session-", 8) || !pc5_ends_with_ci(entry->d_name, ".log") ||
            pc5_join(file, sizeof(file), path, entry->d_name) || (fd = open(file, O_RDONLY)) < 0)
            continue;
        got = read(fd, head, sizeof(head) - 1);
        close(fd);
        if (got <= 0) continue;
        head[got] = 0;
        char *end = strchr(head, '\n');
        if (end) *end = 0;
        if (strstr(head, wanted)) unlink(file);
    }
    closedir(dir);
}

static int free_name(const char *dir, const char *base, char *out, size_t size);

/* An unfinished update of the game (prefixes/.updating-<prefix>) goes with it: moved aside,
 * deleted at the next start. */
static void drop_update(const char *root, const char *prefix)
{
    char from[PC5_PATH], prefixes[PC5_PATH], base[PC5_ID + 24], leaf[PC5_ID + 40], to[PC5_PATH];

    snprintf(base, sizeof(base), ".removing-update-%s", prefix);
    if (!pc5_format(from, sizeof(from), "%s/prefixes/.updating-%s", root, prefix) && pc5_exists(from) &&
        !pc5_format(prefixes, sizeof(prefixes), "%s/prefixes", root) && !free_name(prefixes, base, leaf, sizeof(leaf)) &&
        !pc5_join(to, sizeof(to), prefixes, leaf))
        rename(from, to);
}

/* A game installed on a USB drive (PC5/<name> there): its folder set aside on its drive as
 * PC5/.removing-<name>, its path in out (deleted after the game's Windows, or at the next
 * start). out "" when it has none, or the drive isn't plugged in. */
static void usb_set_aside(const char *root, const char *prefix, char *out, size_t size)
{
    Pc5Info info;
    char usb_dir[PC5_PATH], dir[PC5_PATH], base[PC5_PATH], leaf[PC5_PATH];

    out[0] = 0;
    if (pc5_info_read(root, prefix, &info) || strncmp(info.usb, PC5_USB_HOME "/", sizeof(PC5_USB_HOME)) ||
        pc5_usb_game_dir(&info, usb_dir, sizeof(usb_dir)))
        return;
    const char *name = strrchr(usb_dir, '/');
    pc5_copy(dir, sizeof(dir), usb_dir);
    dir[name - usb_dir] = 0;
    snprintf(base, sizeof(base), ".removing-%.200s", name + 1);
    if (free_name(dir, base, leaf, sizeof(leaf)) || pc5_join(out, size, dir, leaf) || rename(usb_dir, out)) out[0] = 0;
}

/* Uninstalling, its own pictures left (pc5_remove_begin). */
static int remove_begin(Pc5Remove *remove, const char *root, const Pc5Game *game, const Pc5Library *library)
{
    char from[PC5_PATH], to[PC5_PATH], profile[PC5_PATH];
    int shared = 0;

    memset(remove, 0, sizeof(*remove));
    pc5_copy(remove->root, sizeof(remove->root), root);
    for (int i = 0; library && i < library->count; i++)
        shared |= &library->games[i] != game && library->games[i].prefix[0] && !strcmp(library->games[i].prefix, game->prefix);
    /* The folder first, out of the way: from here on the game is gone, and a
     * cut-short delete is finished at the next start. */
    /* A game installed on a USB drive (PC5/<name> there): that folder too, set aside on its
     * drive and deleted after the game's Windows. Not when the drive isn't plugged in. */
    char usb_aside[PC5_PATH] = "";
    if (game->prefix[0] && strcmp(game->prefix, "default") && !shared) usb_set_aside(root, game->prefix, usb_aside, sizeof(usb_aside));
    if (game->prefix[0] && strcmp(game->prefix, "default") && !shared) {
        drop_update(root, game->prefix);
        if (pc5_format(from, sizeof(from), "%s/prefixes/%s", root, game->prefix)) goto too_long;
        for (int k = 1; k < 100; k++) {
            if (k == 1 ? pc5_format(to, sizeof(to), "%s/prefixes/.removing-%s", root, game->prefix)
                       : pc5_format(to, sizeof(to), "%s/prefixes/.removing-%s-%d", root, game->prefix, k))
                goto too_long;
            if (!pc5_exists(to)) break;
        }
        if (pc5_exists(from) && rename(from, to)) {
            snprintf(remove->error, sizeof(remove->error), N_("PC5 can't move the game's folder: %s."), strerror(errno));
            remove->failed = 1;
            return -1;
        }
    } else {
        to[0] = 0;
    }
    if (pc5_format(profile, sizeof(profile), "%s/profiles/%s", root, game->file)) goto too_long;
    if (unlink(profile) && errno != ENOENT) {
        snprintf(remove->error, sizeof(remove->error), N_("PC5 can't delete the game's profile: %s."), strerror(errno));
        remove->failed = 1;
        return -1;
    }
    index_update(root, game->file, 0);
    delete_logs(root, game->id);
    if (to[0] || usb_aside[0]) {
        if (pc5_tree_delete_begin(remove, to[0] ? to : usb_aside)) return -1;
        if (to[0] && usb_aside[0]) pc5_tree_delete_add(remove, usb_aside);
        return 0;
    }
    remove->done = 1;
    return 0;
too_long:
    snprintf(remove->error, sizeof(remove->error), N_("A path is too long."));
    remove->failed = 1;
    return -1;
}

/* ---- folders, a name at a time -------------------------------------------------------- */

/* name in dir in any case: 0 and the name as the folder has it, -1 when there is none. */
static int name_in(const char *dir, const char *name, char *out, size_t size)
{
    DIR *folder = opendir(dir);
    struct dirent *entry;
    int found = -1;

    if (!folder) return -1;
    while (found && (entry = readdir(folder)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") && !pc5_casecmp(entry->d_name, name) &&
            strlen(entry->d_name) < size) {
            pc5_copy(out, size, entry->d_name);
            found = 0;
        }
    closedir(folder);
    return found;
}

/* relative (parts between '/') in base, a part at a time in any case: 0 and the path as
 * the folders have it, -1 when a part isn't there. */
static int resolve_ci(const char *base, const char *relative, char *out, size_t size)
{
    char rest[PC5_PATH], name[PC5_PATH], next[PC5_PATH];

    pc5_copy(out, size, base);
    pc5_copy(rest, sizeof(rest), relative);
    for (char *part = rest, *slash; part && *part; part = slash) {
        if ((slash = strchr(part, '/'))) *slash++ = 0;
        if (!*part) continue;
        if (pc5_join(next, sizeof(next), out, part)) return -1;
        if (!pc5_exists(next) && (name_in(out, part, name, sizeof(name)) || pc5_join(next, sizeof(next), out, name)))
            return -1;
        pc5_copy(out, size, next);
    }
    return 0;
}

/* A name in dir that isn't taken: base, then base-2, base-3 and so on. */
static int free_name(const char *dir, const char *base, char *out, size_t size)
{
    char path[PC5_PATH];

    for (int k = 1; k < 100; k++) {
        if (k == 1 ? pc5_format(out, size, "%s", base) : pc5_format(out, size, "%s-%d", base, k)) return -1;
        if (pc5_join(path, sizeof(path), dir, out)) return -1;
        if (!pc5_exists(path)) return 0;
    }
    return -1;
}

/* Everything in base (links left out) as relative paths, a folder ending in '/' and before
 * what it holds, NUL after each, in list; keep(relative, is_folder) chooses (NULL: all). */
static int walk_tree(const char *base, Pc5Buf *list, int (*keep)(const char *relative, int folder))
{
    enum { STACK = 4096 };
    char (*stack)[PC5_PATH] = pc5_alloc(sizeof(*stack) * STACK);
    int top = 0, status = 0;

    if (!stack) return -1;
    stack[top++][0] = 0;
    while (top > 0 && !status) {
        char relative[PC5_PATH], dir_path[PC5_PATH], child[PC5_PATH], full[PC5_PATH];
        DIR *dir;
        struct dirent *entry;
        struct stat st;

        memcpy(relative, stack[--top], PC5_PATH);
        if (relative[0] ? pc5_join(dir_path, sizeof(dir_path), base, relative)
                        : pc5_format(dir_path, sizeof(dir_path), "%s", base))
            continue;
        if (!(dir = opendir(dir_path))) { status = -1; break; }
        while ((entry = readdir(dir))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if ((relative[0] ? pc5_format(child, sizeof(child), "%s/%s", relative, entry->d_name)
                             : pc5_format(child, sizeof(child), "%s", entry->d_name)) ||
                pc5_join(full, sizeof(full), base, child) || lstat(full, &st))
                continue;
            if (S_ISDIR(st.st_mode)) {
                if (keep && !keep(child, 1)) continue;
                if (top >= STACK) { status = -1; break; }
                memcpy(stack[top++], child, PC5_PATH);
                if (pc5_buf_puts(list, child) || pc5_buf_put(list, "/", 2)) status = -1;
            } else if (S_ISREG(st.st_mode)) {
                if (keep && !keep(child, 0)) continue;
                if (pc5_buf_put(list, child, strlen(child) + 1)) status = -1;
            }
        }
        closedir(dir);
    }
    pc5_free(stack);
    return status;
}

/* ---- the game's files as PC5 copied them (pc5/files.txt, a relative path a line) ---------- */

typedef struct Manifest {
    Pc5Buf text;
    char **names;                 /* into text, in any-case order */
    size_t count;
} Manifest;

static int name_order_ci(const void *a, const void *b)
{
    return pc5_casecmp(*(char *const *)a, *(char *const *)b);
}

static void manifest_free(Manifest *m)
{
    pc5_buf_free(&m->text);
    pc5_free(m->names);
    memset(m, 0, sizeof(*m));
}

/* The lines of text (taken over) as a manifest. */
static int manifest_from(Pc5Buf *text, Manifest *m)
{
    size_t lines = 0, at = 0;

    memset(m, 0, sizeof(*m));
    m->text = *text;
    *text = (Pc5Buf){ 0 };
    if (pc5_buf_terminate(&m->text)) return -1;
    for (size_t i = 0; i < m->text.len; i++) lines += m->text.data[i] == '\n';
    if (!(m->names = pc5_alloc(sizeof(*m->names) * (lines + 1)))) return -1;
    for (char *line = (char *)m->text.data, *next; line && at < m->text.len; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        at = next ? (size_t)(next - (char *)m->text.data) : m->text.len;
        size_t length = strlen(line);
        if (length && line[length - 1] == '\r') line[--length] = 0;
        if (length) m->names[m->count++] = line;
    }
    qsort(m->names, m->count, sizeof(*m->names), name_order_ci);
    return 0;
}

static int manifest_load(const char *path, Manifest *m)
{
    Pc5Buf text = { 0 };
    memset(m, 0, sizeof(*m));
    if (pc5_read_file(path, &text, 256u * 1024 * 1024)) {
        pc5_buf_free(&text);
        return -1;
    }
    return manifest_from(&text, m);
}

static int manifest_has(const Manifest *m, const char *relative)
{
    return m->count && bsearch(&relative, m->names, m->count, sizeof(*m->names), name_order_ci) != NULL;
}

/* The files of list (NUL after each, folders ending in '/'), a line each, added to out. */
static int manifest_add_list(Pc5Buf *out, const Pc5Buf *list)
{
    for (size_t at = 0; at < list->len; at += strlen((const char *)list->data + at) + 1) {
        const char *line = (const char *)list->data + at;
        size_t length = strlen(line);
        if (!length || line[length - 1] == '/') continue;
        if (pc5_buf_put(out, line, length) || pc5_buf_put(out, "\n", 1)) return -1;
    }
    return 0;
}

/* ---- kept saves ------------------------------------------------------------------------ */

static int saves_dir(const char *root, char *out, size_t size)
{
    return pc5_format(out, size, "%s/saves", root);
}

int pc5_remove_can_keep(const Pc5Game *game, const Pc5Library *library)
{
    if (!game->pc5 || !game->prefix[0] || strcmp(game->prefix, game->id) || !strcmp(game->prefix, "default")) return 0;
    for (int i = 0; library && i < library->count; i++)
        if (&library->games[i] != game && !strcmp(library->games[i].prefix, game->prefix)) return 0;
    return 1;
}

/* The files the game made in its own folder, which pc5/files.txt doesn't list (its saves and
 * settings kept beside its program, launch.txt), moved from the kept Windows' game folder to
 * its pc5-game/. Without the list (a game installed before PC5 1.8.0) nothing is. A file
 * moved already is gone from the game's folder, so this can run again. */
static int keep_game_files(const char *keeping, char *error, size_t error_size)
{
    char path[PC5_PATH], game[PC5_PATH], from[PC5_PATH], to[PC5_PATH];
    Pc5Info info;
    Manifest manifest;
    Pc5Buf list = { 0 };
    int status = 0;

    if (pc5_format(path, sizeof(path), "%s/pc5/info.txt", keeping) || info_read_file(path, &info) ||
        pc5_format(game, sizeof(game), "%s/drive_c/Games/%s", keeping, info.folder) || !pc5_is_dir(game) ||
        pc5_format(path, sizeof(path), "%s/pc5/files.txt", keeping) || manifest_load(path, &manifest))
        return 0;
    if (walk_tree(game, &list, NULL)) {
        snprintf(error, error_size, N_("PC5 can't read the game's folder."));
        status = -1;
    }
    for (size_t at = 0; !status && at < list.len; at += strlen((char *)list.data + at) + 1) {
        const char *relative = (const char *)list.data + at;
        size_t length = strlen(relative);
        if (relative[length - 1] == '/' || manifest_has(&manifest, relative)) continue;
        if (pc5_join(from, sizeof(from), game, relative) || pc5_format(to, sizeof(to), "%s/pc5-game/%s", keeping, relative)) {
            snprintf(error, error_size, N_("A path in the game is too long: %s."), relative);
            status = -1;
            break;
        }
        char *slash = strrchr(to, '/');
        *slash = 0;
        int made = pc5_mkdirs(to);
        *slash = '/';
        if (made || rename(from, to)) {
            snprintf(error, error_size, N_("PC5 can't keep %s: %s."), relative, strerror(errno));
            status = -1;
        }
    }
    pc5_buf_free(&list);
    manifest_free(&manifest);
    return status;
}

/* What a game's kept saves keep of its Windows: its users' folders and ProgramData, where games
 * put their saves and settings, its user registry (user.reg, of which the game's own keys are
 * put back), PC5's notes on it (pc5/, with its options) and what the game made in its own folder
 * (pc5-game/). The rest is Windows itself, made anew from the template when the saves are put
 * back, the game's shader cache and the rest of its registry. drive: a name in its C: drive. */
static int kept_part(const char *name, int drive)
{
    if (drive) return !pc5_casecmp(name, "users") || !pc5_casecmp(name, "ProgramData");
    return !strcmp(name, "drive_c") || !strcmp(name, "pc5") || !strcmp(name, "pc5-game") || !strcmp(name, "user.reg");
}

/* The rest of the kept Windows (kept_part) moved out of it into removing/.windows, to be
 * deleted with the game; removing is made (prefixes/.removing-<id>) when it is "". Run again,
 * it moves what is left. */
static int keep_trim(const char *keeping, const char *prefixes, const char *id, char *removing, size_t removing_size,
                     char *error, size_t error_size)
{
    char (*p)[PC5_PATH] = pc5_alloc(sizeof(*p) * 3);
    char base[PC5_ID + 16], leaf[PC5_ID + 32];
    int status = 0;

    if (!p) {
        snprintf(error, error_size, N_("Out of memory."));
        return -1;
    }
    for (int drive = 0; drive < 2 && !status; drive++) {
        Pc5Buf names = { 0 };
        struct dirent *entry;
        DIR *folder;
        if (drive ? pc5_format(p[0], PC5_PATH, "%s/drive_c", keeping) : pc5_format(p[0], PC5_PATH, "%s", keeping)) {
            snprintf(error, error_size, N_("A path is too long."));
            status = -1;
            break;
        }
        if (!(folder = opendir(p[0]))) continue;
        while (!status && (entry = readdir(folder)))
            if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") && !kept_part(entry->d_name, drive))
                status = pc5_buf_put(&names, entry->d_name, strlen(entry->d_name) + 1);
        closedir(folder);
        if (status) snprintf(error, error_size, N_("Out of memory."));
        for (size_t i = 0; !status && i < names.len; i += strlen((char *)names.data + i) + 1) {
            const char *name = (const char *)names.data + i;
            if (!removing[0]) {
                snprintf(base, sizeof(base), ".removing-%s", id);
                if (free_name(prefixes, base, leaf, sizeof(leaf)) || pc5_join(removing, removing_size, prefixes, leaf) ||
                    mkdir(removing, 0777)) {
                    snprintf(error, error_size, N_("PC5 can't keep the saves apart: %s."), strerror(errno));
                    removing[0] = 0;
                    status = -1;
                    break;
                }
            }
            snprintf(base, sizeof(base), "%s%.*s", drive ? "c-" : "", (int)(sizeof(base) - 3), name);
            if (pc5_format(p[1], PC5_PATH, "%s/.windows", removing) || (mkdir(p[1], 0777) && errno != EEXIST) ||
                free_name(p[1], base, leaf, sizeof(leaf)) || pc5_join(p[2], PC5_PATH, p[1], leaf) ||
                pc5_join(p[1], PC5_PATH, p[0], name) || rename(p[1], p[2])) {
                snprintf(error, error_size, N_("PC5 can't keep the saves apart: %s."), strerror(errno));
                status = -1;
            }
        }
        pc5_buf_free(&names);
    }
    pc5_free(p);
    return status;
}

/* The rest of keeping a game's saves, its Windows already moved to saves/.keeping-<id>: the
 * game's folders (C:\Games) and the rest that isn't saves (keep_trim) out of it to
 * prefixes/.removing-<id> (removing, deleted after; "" when there was nothing), the game out
 * of the library, the saves under their own name.
 * Run again, it finishes one cut short. */
static int keep_finish(const char *root, const char *id, const char *profile_file, char *removing, size_t removing_size,
                       char *error, size_t error_size)
{
    char saves[PC5_PATH], keeping[PC5_PATH], games[PC5_PATH], prefixes[PC5_PATH], profile[PC5_PATH];
    char leaf[PC5_ID + 32], base[PC5_ID + 16], name[PC5_ID];

    removing[0] = 0;
    if (saves_dir(root, saves, sizeof(saves)) || pc5_format(keeping, sizeof(keeping), "%s/.keeping-%s", saves, id) ||
        pc5_format(games, sizeof(games), "%s/drive_c/Games", keeping) ||
        pc5_format(prefixes, sizeof(prefixes), "%s/prefixes", root) ||
        pc5_format(profile, sizeof(profile), "%s/profiles/%s", root, profile_file)) {
        snprintf(error, error_size, N_("A path is too long."));
        return -1;
    }
    snprintf(base, sizeof(base), ".removing-%s", id);
    if (pc5_is_dir(games) && keep_game_files(keeping, error, error_size)) return -1;
    if (pc5_is_dir(games) &&
        (free_name(prefixes, base, leaf, sizeof(leaf)) || pc5_join(removing, removing_size, prefixes, leaf) ||
         rename(games, removing))) {
        snprintf(error, error_size, N_("PC5 can't move the game's folder: %s."), strerror(errno));
        removing[0] = 0;
        return -1;
    }
    /* Only the saves stay: Windows itself and the game's shader cache go with the game. */
    if (keep_trim(keeping, prefixes, id, removing, removing_size, error, error_size)) return -1;
    if (unlink(profile) && errno != ENOENT) {
        snprintf(error, error_size, N_("PC5 can't delete the game's profile: %s."), strerror(errno));
        return -1;
    }
    index_update(root, profile_file, 0);
    delete_logs(root, id);
    /* Its pictures go with the game: the saves don't need them, and an install puts back new ones. */
    {
        char pictures[PC5_PATH];
        if (!pc5_format(pictures, sizeof(pictures), "%s/pc5", keeping)) pc5_cover_delete_all(pictures);
    }
    {
        /* When they were kept: the newest of a game's kept saves is the one put back. */
        char when[PC5_PATH], text[32];
        if (!pc5_format(when, sizeof(when), "%s/pc5/kept.txt", keeping) && !pc5_exists(when)) {
            snprintf(text, sizeof(text), "%lld\n", (long long)time(NULL));
            pc5_write_file(when, text, strlen(text));
        }
    }
    if (free_name(saves, id, name, sizeof(name)) || pc5_join(games, sizeof(games), saves, name) || rename(keeping, games)) {
        snprintf(error, error_size, N_("PC5 can't put the saves in place: %s."), strerror(errno));
        return -1;
    }
    return 0;
}

/* Its own pictures stay with its kept saves, for when it is installed again. */
int pc5_remove_keep_saves(Pc5Remove *remove, const char *root, const Pc5Game *game, const Pc5Library *library)
{
    char saves[PC5_PATH], from[PC5_PATH], keeping[PC5_PATH], removing[PC5_PATH];

    memset(remove, 0, sizeof(*remove));
    pc5_copy(remove->root, sizeof(remove->root), root);
    remove->failed = 1;
    if (!pc5_remove_can_keep(game, library)) {
        snprintf(remove->error, sizeof(remove->error), N_("This game's saves can't be kept apart from it."));
        return -1;
    }
    if (saves_dir(root, saves, sizeof(saves)) || pc5_mkdirs(saves) ||
        pc5_format(from, sizeof(from), "%s/prefixes/%s", root, game->prefix) ||
        pc5_format(keeping, sizeof(keeping), "%s/.keeping-%s", saves, game->prefix)) {
        snprintf(remove->error, sizeof(remove->error), N_("PC5 can't make its saves folder: %s."), strerror(errno));
        return -1;
    }
    if (pc5_exists(keeping)) {
        snprintf(remove->error, sizeof(remove->error), N_("PC5 is still keeping this game's saves from before: start PC5 again."));
        return -1;
    }
    char usb_aside[PC5_PATH];
    usb_set_aside(root, game->prefix, usb_aside, sizeof(usb_aside));
    drop_update(root, game->prefix);
    if (rename(from, keeping)) {
        snprintf(remove->error, sizeof(remove->error), N_("PC5 can't move the game's folder: %s."), strerror(errno));
        return -1;
    }
    /* From here on a cut-short uninstall is finished at the next start. */
    if (keep_finish(root, game->prefix, game->file, removing, sizeof(removing), remove->error, sizeof(remove->error)))
        return -1;
    remove->failed = 0;
    if (removing[0] || usb_aside[0]) {
        if (pc5_tree_delete_begin(remove, removing[0] ? removing : usb_aside)) return -1;
        if (removing[0] && usb_aside[0]) pc5_tree_delete_add(remove, usb_aside);
        return 0;
    }
    remove->done = 1;
    return 0;
}

int pc5_saves_delete_begin(Pc5Remove *remove, const char *root, const char *name)
{
    char saves[PC5_PATH], from[PC5_PATH], prefixes[PC5_PATH], base[PC5_ID + 16], leaf[PC5_ID + 32], to[PC5_PATH];

    memset(remove, 0, sizeof(*remove));
    pc5_copy(remove->root, sizeof(remove->root), root);
    snprintf(base, sizeof(base), ".removing-saves-%s", name);
    if (!name[0] || name[0] == '.' || strchr(name, '/') || saves_dir(root, saves, sizeof(saves)) ||
        pc5_join(from, sizeof(from), saves, name) || pc5_format(prefixes, sizeof(prefixes), "%s/prefixes", root) ||
        free_name(prefixes, base, leaf, sizeof(leaf)) || pc5_join(to, sizeof(to), prefixes, leaf) || rename(from, to)) {
        snprintf(remove->error, sizeof(remove->error), N_("PC5 can't move the saves: %s."), strerror(errno));
        remove->failed = 1;
        return -1;
    }
    return pc5_tree_delete_begin(remove, to);
}

static int saves_by_title(const void *a, const void *b)
{
    const Pc5Saves *x = a, *y = b;
    int order = pc5_casecmp(x->title, y->title);
    if (order) return order;
    if (x->kept != y->kept) return x->kept > y->kept ? -1 : 1;   /* the newest first */
    return strcmp(x->name, y->name);
}

int pc5_saves_list(const char *root, Pc5Saves *saves, int max)
{
    char dir[PC5_PATH], path[PC5_PATH];
    DIR *folder;
    struct dirent *entry;
    int count = 0;

    if (saves_dir(root, dir, sizeof(dir)) || !(folder = opendir(dir))) return 0;
    while (count < max && (entry = readdir(folder))) {
        Pc5Info info;
        if (entry->d_name[0] == '.' || strlen(entry->d_name) >= PC5_ID ||
            pc5_format(path, sizeof(path), "%s/%s/pc5/info.txt", dir, entry->d_name) || info_read_file(path, &info))
            continue;
        Pc5Saves *one = &saves[count++];
        pc5_copy(one->name, sizeof(one->name), entry->d_name);
        pc5_copy(one->title, sizeof(one->title), info.title);
        pc5_copy(one->folder, sizeof(one->folder), info.folder);
        pc5_copy(one->exe, sizeof(one->exe), info.exe);
        one->kept = 0;
        {
            Pc5Buf text = { 0 };
            struct stat st;
            if (!pc5_format(path, sizeof(path), "%s/%s/pc5/kept.txt", dir, entry->d_name) && !pc5_read_file(path, &text, 64) &&
                !pc5_buf_terminate(&text))
                one->kept = strtoll((char *)text.data, NULL, 10);
            else if (!pc5_format(path, sizeof(path), "%s/%s", dir, entry->d_name) && !stat(path, &st))
                one->kept = (int64_t)st.st_mtime;
            pc5_buf_free(&text);
        }
    }
    closedir(folder);
    qsort(saves, (size_t)count, sizeof(saves[0]), saves_by_title);
    return count;
}

int pc5_saves_find(const char *root, const char *folder, const char *exe, char *out, size_t size)
{
    enum { MAX = 256 };
    Pc5Saves *saves = pc5_alloc(sizeof(*saves) * MAX);
    char dir[PC5_PATH];
    int found = 0, newest = -1;

    if (!saves || !folder || !folder[0] || saves_dir(root, dir, sizeof(dir))) {
        pc5_free(saves);
        return 0;
    }
    int count = pc5_saves_list(root, saves, MAX);
    for (int i = 0; i < count; i++)
        if (!pc5_casecmp(saves[i].folder, folder) && (!exe || !pc5_casecmp(saves[i].exe, exe))) {
            found++;
            if (newest < 0 || saves[i].kept > saves[newest].kept) newest = i;
        }
    if (newest >= 0 && pc5_format(out, size, "%s/%s", dir, saves[newest].name)) found = 0;
    pc5_free(saves);
    return found;
}

/* ---- updates, put in place ---------------------------------------------------------------- */

/* One path of an update's copy (staging/files/<relative>) put in the game's folder: its
 * folders made, or the game's own used in whatever case they have; a file of the game's
 * where the copy has a folder deleted, a folder of the game's where the copy has a file
 * kept beside it as <name>.pc5-old; the file renamed over the game's own (in the case the
 * game's has). A path already moved is left as it is, so this can run again. */
static int update_place(const char *staging, const char *game_dir, const char *relative, char *error, size_t size)
{
    char from[PC5_PATH], at[PC5_PATH], part[PC5_PATH], name[PC5_PATH], next[PC5_PATH];
    size_t length = strlen(relative);
    int is_dir = length && relative[length - 1] == '/';

    if (!length || pc5_format(from, sizeof(from), "%s/files/%s", staging, relative)) {
        snprintf(error, size, N_("A path in the update is too long: %s."), relative);
        return -1;
    }
    pc5_copy(at, sizeof(at), game_dir);
    pc5_copy(part, sizeof(part), relative);
    if (is_dir) part[length - 1] = 0;
    for (char *piece = part, *slash; piece; piece = slash) {
        struct stat st;
        int exists, folder;
        if ((slash = strchr(piece, '/'))) *slash++ = 0;
        folder = slash || is_dir;
        if (pc5_join(next, sizeof(next), at, piece)) goto too_long;
        exists = !lstat(next, &st);
        if (!exists && !name_in(at, piece, name, sizeof(name))) {
            if (pc5_join(next, sizeof(next), at, name)) goto too_long;
            exists = !lstat(next, &st);
        }
        if (folder) {
            if (exists && !S_ISDIR(st.st_mode)) {
                if (unlink(next)) goto failed;
                exists = 0;
            }
            if (!exists && (pc5_join(next, sizeof(next), at, piece) || (mkdir(next, 0777) && errno != EEXIST)))
                goto failed;
            pc5_copy(at, sizeof(at), next);
            continue;
        }
        if (!pc5_exists(from)) return 0;   /* moved already */
        if (exists && S_ISDIR(st.st_mode)) {
            char base[PC5_PATH], leaf[PC5_PATH], aside[PC5_PATH];
            const char *own = strrchr(next, '/') + 1;
            if (pc5_format(base, sizeof(base), "%s.pc5-old", own) || free_name(at, base, leaf, sizeof(leaf)) ||
                pc5_join(aside, sizeof(aside), at, leaf) || rename(next, aside))
                goto failed;
            exists = 0;
        }
        if (!exists && pc5_join(next, sizeof(next), at, piece)) goto too_long;
        if (rename(from, next)) goto failed;
        return 0;
    }
    return 0;
too_long:
    snprintf(error, size, N_("A path in the game is too long: %s."), relative);
    return -1;
failed:
    snprintf(error, size, N_("PC5 can't put %s in place: %s."), relative, strerror(errno));
    return -1;
}

/* The update's notes (staging/info.txt) made the game's, the copy's files (staging/files.txt)
 * added to the game's list, and its profile written again (or, when it can't be, at the
 * game's next start). */
static int update_complete(const char *root, const char *id, const char *staging, char *error, size_t size)
{
    char from[PC5_PATH], to[PC5_PATH], why[PC5_ERROR];
    Pc5Buf text = { 0 };
    int failed = pc5_format(from, sizeof(from), "%s/info.txt", staging) ||
                 pc5_format(to, sizeof(to), "%s/prefixes/%s/pc5/info.txt", root, id) ||
                 pc5_read_file(from, &text, 16384) || pc5_write_file(to, text.data, text.len);

    pc5_buf_free(&text);
    if (failed) {
        snprintf(error, size, N_("PC5 can't write its notes: %s."), strerror(errno));
        return -1;
    }
    /* The game's files: what it had and what the copy brought, once each. */
    if (!pc5_format(from, sizeof(from), "%s/files.txt", staging) && pc5_is_file(from) &&
        !pc5_format(to, sizeof(to), "%s/prefixes/%s/pc5/files.txt", root, id)) {
        Manifest old = { 0 }, copy = { 0 };
        Pc5Buf merged = { 0 };
        manifest_load(to, &old);   /* none for a game installed before PC5 1.8.0 */
        if (!manifest_load(from, &copy)) {
            size_t i = 0, j = 0;
            while (i < old.count || j < copy.count) {
                int order = i >= old.count ? 1 : j >= copy.count ? -1 : pc5_casecmp(old.names[i], copy.names[j]);
                const char *name = order <= 0 ? old.names[i] : copy.names[j];
                if (order <= 0) i++;
                if (order >= 0) j++;
                pc5_buf_puts(&merged, name);
                pc5_buf_put(&merged, "\n", 1);
            }
            if (pc5_write_file(to, merged.data, merged.len)) {
                snprintf(error, size, N_("PC5 can't write the game's list of files: %s."), strerror(errno));
                failed = 1;
            }
        }
        manifest_free(&old);
        manifest_free(&copy);
        pc5_buf_free(&merged);
        if (failed) return -1;
    }
    pc5_profile_refresh(root, id, why, sizeof(why));
    return 0;
}

/* An update left at prefixes/<name> (".updating-<id>"): 1 when it is to be deleted (its copy
 * wasn't whole, or it is now in place), -1 when it couldn't be put in place (it stays, for
 * the next start). */
static int update_recover(const char *root, const char *name)
{
    char staging[PC5_PATH], notes[PC5_PATH], files[PC5_PATH], game_dir[PC5_PATH], error[PC5_ERROR];
    const char *id = name + 10;
    Pc5Buf list = { 0 };
    Pc5Info info;

    if (pc5_format(staging, sizeof(staging), "%s/prefixes/%s", root, name) ||
        pc5_format(notes, sizeof(notes), "%s/info.txt", staging) ||
        pc5_format(files, sizeof(files), "%s/files", staging))
        return -1;
    if (info_read_file(notes, &info)) return 1;   /* not whole: the game wasn't changed */
    if (pc5_format(game_dir, sizeof(game_dir), "%s/prefixes/%s/drive_c/Games/%s", root, id, info.folder) ||
        !pc5_is_dir(game_dir))
        return 1;   /* the game is gone */
    if (pc5_is_dir(files) && walk_tree(files, &list, NULL)) {
        pc5_buf_free(&list);
        return -1;
    }
    /* A file that can't be put in place is left out, so the update always finishes. */
    for (size_t at = 0; at < list.len; at += strlen((char *)list.data + at) + 1)
        update_place(staging, game_dir, (char *)list.data + at, error, sizeof(error));
    pc5_buf_free(&list);
    return update_complete(root, id, staging, error, sizeof(error)) ? -1 : 1;
}

/* ---- resets, the moves (pc5_reset_begin) ---------------------------------------------------- */

/* PC5's notes on what a game's Windows has (pc5_game_begin's: its template's version, its DXVK,
 * the redistributables put in it, the folders they put in PATH, its DirectX cabinets looked for):
 * the old Windows', kept aside with its registry, so the next start puts all that in the new one. */
static const char *const reset_marks[] = { "template.txt", "dxvk.txt", "redist.txt", "path.txt", "dx9.txt" };
static const char *const reset_registry[] = { "system.reg", "user.reg", "userdef.reg" };

/* from (in the old Windows) moved to to (its place in the new one), the old one's over the
 * template's: all of it when the new one has nothing of that name (in any case); two folders,
 * what from holds a name at a time, the same way; a file over the template's file, or in place
 * of its folder... except that a file where the template has a folder is kept beside it, as
 * <name>.pc5-old. What was moved is gone from from, so this can run again. depth: how deep in
 * from it is (folders inside each other, at most 32). */
static int merge_move(const char *from, const char *to, int depth, char *error, size_t size)
{
    /* the paths on the heap: one set a folder deep */
    char (*p)[PC5_PATH] = pc5_alloc(sizeof(*p) * 4);
    char *target, *dir, *a, *b;
    struct stat in, at;
    Pc5Buf names = { 0 };
    int status = 0;

    if (!p) {
        snprintf(error, size, N_("Out of memory."));
        return -1;
    }
    target = p[0], dir = p[1], a = p[2], b = p[3];
    if (lstat(from, &in)) goto done;   /* moved already */
    pc5_copy(target, PC5_PATH, to);
    if (lstat(target, &at)) {
        /* Not there: the same name in another case, when the new folder has one. */
        const char *slash = strrchr(to, '/');
        pc5_copy(dir, PC5_PATH, to);
        dir[slash - to] = 0;
        if (name_in(dir, slash + 1, a, PC5_PATH) || pc5_join(target, PC5_PATH, dir, a) || lstat(target, &at)) {
            if (rename(from, to)) goto failed;
            goto done;
        }
    }
    if (S_ISDIR(in.st_mode) && S_ISDIR(at.st_mode)) {
        DIR *folder = opendir(from);
        struct dirent *entry;
        if (!folder) goto failed;
        if (depth >= 32) {
            closedir(folder);
            errno = ENAMETOOLONG;
            goto failed;
        }
        /* Its names first, then each moved: the folder isn't read while it changes. */
        while (!status && (entry = readdir(folder)))
            if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
                status = pc5_buf_put(&names, entry->d_name, strlen(entry->d_name) + 1);
        closedir(folder);
        if (status) {
            snprintf(error, size, N_("Out of memory."));
            goto done;
        }
        for (size_t i = 0; !status && i < names.len; i += strlen((char *)names.data + i) + 1) {
            const char *name = (const char *)names.data + i;
            if (pc5_join(a, PC5_PATH, from, name) || pc5_join(b, PC5_PATH, target, name)) {
                errno = ENAMETOOLONG;
                goto failed;
            }
            status = merge_move(a, b, depth + 1, error, size);
        }
        goto done;
    }
    if (S_ISDIR(at.st_mode)) {
        /* A file of the old Windows where the template has a folder: kept beside it. */
        const char *slash = strrchr(target, '/');
        pc5_copy(dir, PC5_PATH, target);
        dir[slash - target] = 0;
        if (pc5_format(a, PC5_PATH, "%s.pc5-old", slash + 1) || free_name(dir, a, b, PC5_PATH) ||
            pc5_join(a, PC5_PATH, dir, b) || rename(from, a))
            goto failed;
        goto done;
    }
    /* A folder where the template has a file: the folder, in its place. */
    if (S_ISDIR(in.st_mode) && unlink(target)) goto failed;
    if (rename(from, target)) goto failed;
    goto done;
failed:
    snprintf(error, size, N_("PC5 can't move %.150s into the new Windows: %s."), from, strerror(errno));
    status = -1;
done:
    pc5_buf_free(&names);
    pc5_free(p);
    return status;
}

/* What the old Windows (from) has and the template's (to) hasn't, moved into it: a name the
 * template has stays the template's, and in two folders of one name, what from holds the same
 * way. For Program Files: a game or program a setup put there stays, Wine's own are the template's.
 * What was moved is gone from from, so this can run again. depth as merge_move's. */
static int add_missing(const char *from, const char *to, int depth, char *error, size_t size)
{
    char (*p)[PC5_PATH] = pc5_alloc(sizeof(*p) * 3);
    Pc5Buf names = { 0 };
    struct dirent *entry;
    struct stat in, at;
    DIR *folder;
    int status = 0;

    if (!p) {
        snprintf(error, size, N_("Out of memory."));
        return -1;
    }
    if (depth >= 32 || !(folder = opendir(from))) goto done;   /* moved already, or none */
    while (!status && (entry = readdir(folder)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            status = pc5_buf_put(&names, entry->d_name, strlen(entry->d_name) + 1);
    closedir(folder);
    if (status) snprintf(error, size, N_("Out of memory."));
    for (size_t i = 0; !status && i < names.len; i += strlen((char *)names.data + i) + 1) {
        const char *name = (const char *)names.data + i;
        if (pc5_join(p[0], PC5_PATH, from, name)) continue;
        if (name_in(to, name, p[2], PC5_PATH)) {
            /* The template has nothing of that name: the old one's, whole. */
            if (pc5_join(p[1], PC5_PATH, to, name) || rename(p[0], p[1])) {
                snprintf(error, size, N_("PC5 can't move %.150s into the new Windows: %s."), p[0], strerror(errno));
                status = -1;
            }
            continue;
        }
        if (pc5_join(p[1], PC5_PATH, to, p[2]) || lstat(p[0], &in) || lstat(p[1], &at)) continue;
        if (S_ISDIR(in.st_mode) && S_ISDIR(at.st_mode)) status = add_missing(p[0], p[1], depth + 1, error, size);
    }
done:
    pc5_buf_free(&names);
    pc5_free(p);
    return status;
}

/* What is the game's and the player's moved from its old Windows (from, prefixes/<id>) into the
 * new one (to), as pc5_reset_begin says, and the old registry and PC5's notes on the old Windows
 * kept in the new one's pc5/reset-backup/. Run again, it finishes one cut short. */
static int reset_move(const char *from, const char *to, char *error, size_t size)
{
    char (*p)[PC5_PATH] = pc5_alloc(sizeof(*p) * 4);
    char *a, *b, *top, *found;
    int status = 0;

    if (!p) {
        snprintf(error, size, N_("Out of memory."));
        return -1;
    }
    a = p[0], b = p[1], top = p[2], found = p[3];
    /* The old Windows' own folder (its top), then its C: drive. */
    for (int level = 0; level < 2 && !status; level++) {
        Pc5Buf names = { 0 };
        DIR *folder;
        struct dirent *entry;
        if (level ? pc5_format(top, PC5_PATH, "%s/drive_c", from) || pc5_format(b, PC5_PATH, "%s/drive_c", to)
                  : pc5_format(top, PC5_PATH, "%s", from) || pc5_format(b, PC5_PATH, "%s", to)) {
            snprintf(error, size, N_("A path is too long."));
            status = -1;
            break;
        }
        if (!(folder = opendir(top))) continue;   /* no C: drive left: moved already, or none */
        while (!status && (entry = readdir(folder)))
            if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
                status = pc5_buf_put(&names, entry->d_name, strlen(entry->d_name) + 1);
        closedir(folder);
        if (status) snprintf(error, size, N_("Out of memory."));
        for (size_t i = 0; !status && i < names.len; i += strlen((char *)names.data + i) + 1) {
            const char *name = (const char *)names.data + i;
            int registry = 0, kept;
            for (size_t r = 0; r < sizeof(reset_registry) / sizeof(reset_registry[0]); r++)
                registry |= !strcmp(name, reset_registry[r]);
            /* The player's and the game's, always; the rest when the template has nothing of that
             * name (its Windows folder, its Program Files and its links are the template's now). */
            if (!level)
                kept = !registry && strcmp(name, "drive_c") &&
                       (!pc5_casecmp(name, "pc5") || !pc5_casecmp(name, "pc5-cache") || name_in(b, name, found, PC5_PATH));
            else
                kept = !pc5_casecmp(name, "Games") || !pc5_casecmp(name, "users") || !pc5_casecmp(name, "ProgramData") ||
                       name_in(b, name, found, PC5_PATH);
            /* Program Files: what a setup installed there (a game run from its installer) stays. */
            if (!status && !kept && level && (!pc5_casecmp(name, "Program Files") || !pc5_casecmp(name, "Program Files (x86)"))) {
                if (pc5_join(a, PC5_PATH, top, name) || pc5_join(found, PC5_PATH, b, name)) {
                    snprintf(error, size, N_("A path is too long."));
                    status = -1;
                    break;
                }
                status = add_missing(a, found, 0, error, size);
                continue;
            }
            if (status || !kept) continue;
            if (pc5_join(a, PC5_PATH, top, name) || pc5_join(found, PC5_PATH, b, name)) {
                snprintf(error, size, N_("A path is too long."));
                status = -1;
                break;
            }
            status = merge_move(a, found, 0, error, size);
        }
        pc5_buf_free(&names);
    }
    /* The old registry and PC5's notes on the old Windows, aside in the new one. */
    if (!status && (pc5_format(b, PC5_PATH, "%s/pc5/reset-backup", to) || pc5_mkdirs(b))) {
        snprintf(error, size, N_("PC5 can't keep the old registry: %s."), strerror(errno));
        status = -1;
    }
    for (size_t r = 0; !status && r < sizeof(reset_registry) / sizeof(reset_registry[0]); r++)
        if (pc5_join(a, PC5_PATH, from, reset_registry[r]) || pc5_format(found, PC5_PATH, "%s/%s", b, reset_registry[r]) ||
            (pc5_exists(a) && rename(a, found))) {
            snprintf(error, size, N_("PC5 can't keep the old registry: %s."), strerror(errno));
            status = -1;
        }
    for (size_t m = 0; !status && m < sizeof(reset_marks) / sizeof(reset_marks[0]); m++)
        if (!pc5_format(a, PC5_PATH, "%s/pc5/%s", to, reset_marks[m]) && pc5_exists(a) &&
            (pc5_format(found, PC5_PATH, "%s/%s", b, reset_marks[m]) || rename(a, found))) {
            snprintf(error, size, N_("PC5 can't keep the old registry: %s."), strerror(errno));
            status = -1;
        }
    pc5_free(p);
    return status;
}

/* The new Windows (prefixes/.resetting-<id>) put in the old one's place, the old one aside
 * first as prefixes/.reset-old-<id> (its path in old, to delete), and the reset's note deleted.
 * Run again, it finishes one cut short. */
static int reset_swap(const char *root, const char *id, char *old, size_t old_size, char *error, size_t size)
{
    char game[PC5_PATH], staging[PC5_PATH], note[PC5_PATH];

    if (pc5_format(game, sizeof(game), "%s/prefixes/%s", root, id) ||
        pc5_format(staging, sizeof(staging), "%s/prefixes/.resetting-%s", root, id) ||
        pc5_format(old, old_size, "%s/prefixes/.reset-old-%s", root, id) ||
        pc5_format(note, sizeof(note), "%s/" PC5_RESET_NOTE, game)) {
        snprintf(error, size, N_("A path is too long."));
        return -1;
    }
    if (pc5_exists(staging) && pc5_exists(game) && rename(game, old)) {
        snprintf(error, size, N_("PC5 can't move the game's folder: %s."), strerror(errno));
        return -1;
    }
    if (pc5_exists(staging) && rename(staging, game)) {
        snprintf(error, size, N_("PC5 can't put the game in place: %s."), strerror(errno));
        return -1;
    }
    unlink(note);
    return 0;
}

/* A reset left at prefixes/<name> (".resetting-<id>"): without its note its new Windows wasn't
 * whole and the game wasn't changed, so it is to be deleted; with it, it is finished. 1 with
 * what is to be deleted in out (the new Windows, or the old one), 0 when nothing is, -1 when it
 * couldn't be finished (it stays, for the next start). */
static int reset_recover(const char *root, const char *name, char *out, size_t size)
{
    char staging[PC5_PATH], note[PC5_PATH], game[PC5_PATH], error[PC5_ERROR];
    const char *id = name + 11;

    out[0] = 0;
    if (pc5_format(staging, sizeof(staging), "%s/prefixes/%s", root, name) ||
        pc5_format(note, sizeof(note), "%s/" PC5_RESET_NOTE, staging) ||
        pc5_format(game, sizeof(game), "%s/prefixes/%s", root, id))
        return -1;
    if (!pc5_exists(note)) return pc5_format(out, size, "%s", staging) ? -1 : 1;
    /* The game's Windows still where it was: the old one, what is left of the moves done now. */
    if (pc5_is_dir(game) && reset_move(game, staging, error, sizeof(error))) return -1;
    if (reset_swap(root, id, out, size, error, sizeof(error))) {
        out[0] = 0;
        return -1;
    }
    if (pc5_exists(out)) return 1;
    out[0] = 0;
    return 0;
}

/* 1 when the old Windows prefixes/<name> (".reset-old-<id>") of a reset is left to delete: the
 * new one is in its place (no ".resetting-<id>" is). The new one's note goes too. */
static int reset_old_left(const char *prefixes, const char *name)
{
    char path[PC5_PATH];

    if (strncmp(name, ".reset-old-", 11) || !name[11] ||
        pc5_format(path, sizeof(path), "%s/.resetting-%s", prefixes, name + 11) || pc5_exists(path))
        return 0;
    if (!pc5_format(path, sizeof(path), "%s/%s/" PC5_RESET_NOTE, prefixes, name + 11)) unlink(path);
    return 1;
}

/* 1 while a reset of the game's Windows (its prefix) is under way, past its note: the game is
 * in two places until it is finished (pc5_recover_step). */
static int reset_pending(const char *root, const char *prefix)
{
    char note[PC5_PATH];
    return !pc5_format(note, sizeof(note), "%s/prefixes/.resetting-%s/" PC5_RESET_NOTE, root, prefix) && pc5_exists(note);
}

int pc5_registry_damaged(const char *root, const char *prefix)
{
    static const char header[] = "WINE REGISTRY Version 2";
    char file[PC5_PATH], head[sizeof(header) - 1];
    ssize_t got = 0;
    int fd;

    if (!prefix[0] || !strcmp(prefix, "default") ||
        pc5_format(file, sizeof(file), "%s/prefixes/%s/system.reg", root, prefix) || (fd = open(file, O_RDONLY)) < 0)
        return 0;
    while ((size_t)got < sizeof(head)) {
        ssize_t n = read(fd, head + got, sizeof(head) - (size_t)got);
        if (n <= 0) break;
        got += n;
    }
    close(fd);
    return (size_t)got < sizeof(head) || memcmp(head, header, sizeof(head));
}

/* PC5's INSTALL folder (pc5_install_take_from), when it has one. */
static char take_dir[PC5_PATH];

/* An install's note that it moved a game from the INSTALL folder: where from, and its folder. */
#define TAKEN_FILE "pc5-taken.txt"
/* An install's note that it puts the game on a USB drive: its folder there, where from, and 1
 * when moved there (from the drive's PC5/INSTALL folder), 0 when copied. */
#define USB_FILE "pc5-usb.txt"

/* An install to a USB drive cut short (staging's USB_FILE): a moved game goes back to its
 * INSTALL folder, a part-made copy is set aside as PC5/.removing-<name> (pc5_recover_step
 * deletes it). */
static void unplace_usb(const char *staging)
{
    char marker[PC5_PATH], aside[PC5_PATH], base[PC5_PATH], dir[PC5_PATH], leafname[PC5_PATH];
    Pc5Buf text = { 0 };
    char *dest, *source, *moved, *end;

    if (pc5_format(marker, sizeof(marker), "%s/" USB_FILE, staging) || pc5_read_file(marker, &text, 8192) ||
        pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return;
    }
    dest = (char *)text.data;
    source = strchr(dest, '\n');
    if (source) *source++ = 0;
    moved = source ? strchr(source, '\n') : NULL;
    if (moved) *moved++ = 0;
    if (moved && (end = strchr(moved, '\n'))) *end = 0;
    if (dest[0] == '/' && pc5_exists(dest)) {
        if (moved && moved[0] == '1' && source[0] == '/' && !pc5_exists(source) && !rename(dest, source)) {
            /* back in its INSTALL folder */
        } else {
            const char *leaf = strrchr(dest, '/');
            pc5_copy(dir, sizeof(dir), dest);
            dir[leaf - dest] = 0;
            snprintf(base, sizeof(base), ".removing-%.200s", leaf + 1);
            if (!free_name(dir, base, leafname, sizeof(leafname)) && !pc5_join(aside, sizeof(aside), dir, leafname))
                (void)rename(dest, aside);
        }
    }
    pc5_buf_free(&text);
}

/* An install's folder (staging) that moved a game from the INSTALL folder (its TAKEN_FILE): the
 * game moved back. 1 when the folder can be deleted now; 0 when it was kept aside, renamed in
 * prefixes from .installing-<id> to .taken-<id>. */
static int untake(const char *staging, const char *prefixes)
{
    char marker[PC5_PATH], games[PC5_PATH], aside[PC5_PATH];
    Pc5Buf text = { 0 };
    char *source, *folder, *end;
    const char *name = strrchr(staging, '/');

    if (pc5_format(marker, sizeof(marker), "%s/" TAKEN_FILE, staging) || pc5_read_file(marker, &text, 8192) ||
        pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return 1;   /* nothing was moved */
    }
    source = (char *)text.data;
    folder = strchr(source, '\n');
    if (folder) *folder++ = 0;
    if (folder && (end = strchr(folder, '\n'))) *end = 0;
    int back = folder && folder[0] && source[0] == '/' && !pc5_exists(source) &&
               !pc5_format(games, sizeof(games), "%s/drive_c/Games/%s", staging, folder) &&
               (!pc5_exists(games) || !rename(games, source));
    pc5_buf_free(&text);
    if (back) return 1;
    if (name && !strncmp(name + 1, ".installing-", 12) &&
        !pc5_format(aside, sizeof(aside), "%s/.taken-%s", prefixes, name + 13))
        (void)rename(staging, aside);
    return 0;
}

int pc5_recover_step(const char *root, Pc5Remove *remove, int budget_ms)
{
    char path[PC5_PATH], leftover[PC5_PATH] = "";
    DIR *dir;
    struct dirent *entry;

    if (remove->top > 0 && !remove->failed) return pc5_remove_step(remove, budget_ms) || 1;
    if (remove->failed) return 0;
    /* Saves being kept when the uninstall stopped: kept, and the game's folder deleted. */
    if (!saves_dir(root, path, sizeof(path)) && (dir = opendir(path))) {
        char id[PC5_ID], profile[PC5_ID + 16], error[PC5_ERROR];
        while ((entry = readdir(dir)) && !leftover[0]) {
            if (strncmp(entry->d_name, ".keeping-", 9) || strlen(entry->d_name + 9) >= sizeof(id)) continue;
            pc5_copy(id, sizeof(id), entry->d_name + 9);
            snprintf(profile, sizeof(profile), "%s.profile", id);
            keep_finish(root, id, profile, leftover, sizeof(leftover), error, sizeof(error));
        }
        closedir(dir);
        if (leftover[0]) {
            remove->failed = 0;
            return pc5_tree_delete_begin(remove, leftover) ? 0 : 1;
        }
    }
    if (pc5_format(path, sizeof(path), "%s/prefixes", root) || !(dir = opendir(path))) return 0;
    /* An update the console stopped, before anything is deleted: put in place when its copy
     * was whole, else deleted. */
    while (!leftover[0] && (entry = readdir(dir)))
        if (!strncmp(entry->d_name, ".updating-", 10) && entry->d_name[10] && update_recover(root, entry->d_name) > 0)
            pc5_join(leftover, sizeof(leftover), path, entry->d_name);
    /* A reset of a game's Windows the console stopped: its new Windows deleted when it wasn't
     * whole (the game wasn't changed yet), else the reset finished and the old one deleted. */
    if (!leftover[0]) {
        rewinddir(dir);
        while (!leftover[0] && (entry = readdir(dir)))
            if (!strncmp(entry->d_name, ".resetting-", 11) && entry->d_name[11])
                reset_recover(root, entry->d_name, leftover, sizeof(leftover));
    }
    if (!leftover[0]) {
        rewinddir(dir);
        while ((entry = readdir(dir))) {
            if (!strncmp(entry->d_name, ".installing-", 12) || !strncmp(entry->d_name, ".removing-", 10) ||
                reset_old_left(path, entry->d_name)) {
                pc5_join(leftover, sizeof(leftover), path, entry->d_name);
                break;
            }
        }
        /* An install to a USB drive cut short: the game back in its INSTALL folder, or the
         * part-made copy there set aside to delete. */
        if (leftover[0] && !strncmp(strrchr(leftover, '/') + 1, ".installing-", 12)) unplace_usb(leftover);
        /* An install from the INSTALL folder cut short: the game goes back there first, or, when
         * it can't, the install is kept aside (.taken-<id>), never deleted with the game in it. */
        if (leftover[0] && !untake(leftover, path)) leftover[0] = 0;
    }
    if (!leftover[0]) {
        /* A PC5 game whose folder is in place but whose profile is not (the
         * install stopped between the two): its profile again. */
        rewinddir(dir);
        while ((entry = readdir(dir))) {
            char profile[PC5_PATH], error[PC5_ERROR];
            Pc5Info info;
            if (entry->d_name[0] == '.' || pc5_format(profile, sizeof(profile), "%s/profiles/%s.profile", root, entry->d_name))
                continue;
            /* Its pictures that nothing uses, before anything saves one (the library isn't shown yet). */
            char pictures[PC5_PATH];
            if (strcmp(entry->d_name, "default") && !pc5_format(pictures, sizeof(pictures), "%s/%s/pc5", path, entry->d_name))
                pc5_cover_tidy(pictures);
            if (!pc5_exists(profile) && !pc5_info_read(root, entry->d_name, &info))
                pc5_profile_refresh(root, entry->d_name, error, sizeof(error));
        }
    }
    closedir(dir);
    /* A game copied from the INSTALL folder on another drive, whose copy there wasn't deleted yet. */
    if (!leftover[0] && take_dir[0] && (dir = opendir(take_dir))) {
        while ((entry = readdir(dir)))
            if (!strncmp(entry->d_name, ".installed-", 11) && entry->d_name[11]) {
                pc5_join(leftover, sizeof(leftover), take_dir, entry->d_name);
                break;
            }
        closedir(dir);
    }
    /* On each USB drive: a game uninstalled or an install cut short (PC5/.removing-*), and a
     * game installed from its PC5/INSTALL folder whose copy there wasn't deleted yet. */
    for (int i = 0; !leftover[0] && usb_roots[i]; i++) {
        char home[PC5_PATH], drop[PC5_PATH];
        if (!pc5_format(home, sizeof(home), "%s/" PC5_USB_HOME, usb_roots[i]) && (dir = opendir(home))) {
            while ((entry = readdir(dir)))
                if (!strncmp(entry->d_name, ".removing-", 10) && entry->d_name[10]) {
                    pc5_join(leftover, sizeof(leftover), home, entry->d_name);
                    break;
                }
            closedir(dir);
        }
        if (!leftover[0] && !pc5_usb_install_dir(i, drop, sizeof(drop)) && (dir = opendir(drop))) {
            while ((entry = readdir(dir)))
                if (!strncmp(entry->d_name, ".installed-", 11) && entry->d_name[11]) {
                    pc5_join(leftover, sizeof(leftover), drop, entry->d_name);
                    break;
                }
            closedir(dir);
        }
    }
    if (!leftover[0]) return 0;
    remove->failed = 0;
    if (pc5_tree_delete_begin(remove, leftover)) return 0;
    return 1;
}

/* ---- installing --------------------------------------------------------------------------- */

uint64_t pc5_install_needs(const Pc5Folder *folder)
{
    return folder->bytes + TEMPLATE_ROOM + SPARE_ROOM;
}

double pc5_play_min_speed = 50.0;

/* The biggest file in dir, depth levels down at most, looking at no more than *budget entries. */
static void biggest_file(const char *dir, int depth, int *budget, char *out, size_t size, off_t *best)
{
    DIR *d = opendir(dir);
    struct dirent *entry;
    char path[PC5_PATH];
    struct stat st;

    if (!d) return;
    while (*budget > 0 && (entry = readdir(d))) {
        if (entry->d_name[0] == '.' || pc5_join(path, sizeof(path), dir, entry->d_name) || stat(path, &st)) continue;
        --*budget;
        if (S_ISREG(st.st_mode) && st.st_size > *best) {
            *best = st.st_size;
            pc5_copy(out, size, path);
        } else if (S_ISDIR(st.st_mode) && depth > 0) {
            biggest_file(path, depth - 1, budget, out, size, best);
        }
    }
    closedir(d);
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

double pc5_usb_read_speed(const char *folder)
{
    char file[PC5_PATH] = "";
    off_t size = 0;
    int budget = 4000;
    uint64_t want, got = 0, start, took;
    char *buffer;
    int fd;

    biggest_file(folder, 6, &budget, file, sizeof(file), &size);
    if (!file[0] || size < PC5_SPEED_SMALLEST) return 0;
    want = (uint64_t)size / 2 < PC5_SPEED_READ ? (uint64_t)size / 2 : PC5_SPEED_READ;
    if (want < PC5_SPEED_SMALLEST / 2 || (fd = open(file, O_RDONLY)) < 0) return 0;
    if (!(buffer = pc5_alloc(1 << 20))) {
        close(fd);
        return 0;
    }
    /* From its second half: the folder's reading took its headers, not this. */
    if (lseek(fd, (off_t)(((uint64_t)size - want) & ~(uint64_t)0xfffff), SEEK_SET) < 0) want = 0;
    start = now_us();
    while (got < want) {
        ssize_t n = read(fd, buffer, 1 << 20);
        if (n <= 0) break;
        got += (uint64_t)n;
    }
    took = now_us() - start;
    pc5_free(buffer);
    close(fd);
    if (got < want || !want) return 0;
    return (double)got / (1024.0 * 1024.0) / ((double)(took ? took : 1) / 1e6);
}

uint64_t pc5_install_needs_usb(const Pc5Folder *folder)
{
    (void)folder;
    return TEMPLATE_ROOM + SPARE_ROOM;
}

static int fail(Pc5Install *install, const char *format, ...) __attribute__((format(printf, 2, 3)));
static int fail(Pc5Install *install, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(install->error, sizeof(install->error), format, args);
    va_end(args);
    return -1;
}

static void close_files(Pc5Install *install)
{
    if (install->in_fd >= 0) close(install->in_fd);
    if (install->out_fd >= 0) close(install->out_fd);
    install->in_fd = install->out_fd = -1;
}

/* The template's paths in the order they are copied: folders and files,
 * then the registry, system.reg last (the marker of a whole prefix). */
static int template_paths(Pc5Install *install)
{
    char list_path[PC5_PATH];
    Pc5Buf text = { 0 };
    int has_system = 0;

    if (pc5_format(list_path, sizeof(list_path), "%s.list", install->template_prefix) ||
        pc5_read_file(list_path, &text, 4 * 1024 * 1024)) {
        pc5_buf_free(&text);
        return fail(install, N_("PC5's Windows template is missing from the app: copy the PC5 folder again."));
    }
    for (size_t i = 0; i < text.len; i++)
        if (text.data[i] == '\n' || text.data[i] == '\r') text.data[i] = 0;
    for (int pass = 0; pass < 3; pass++) {
        for (size_t at = 0; at < text.len; at += strlen((char *)text.data + at) + 1) {
            const char *line = (const char *)text.data + at;
            size_t length = strlen(line);
            if (!length || line[0] == '/' || strstr(line, "..")) continue;
            int registry = length > 4 && !strchr(line, '/') && !strcmp(line + length - 4, ".reg");
            int system = !strcmp(line, "system.reg");
            has_system |= system;
            if (pass == 0 ? registry : pass == 1 ? !registry || system : !system) continue;
            if (line[length - 1] != '/') {
                char source[PC5_PATH];
                struct stat st;
                if (!pc5_join(source, sizeof(source), install->template_prefix, line) && !stat(source, &st))
                    install->bytes_total += (uint64_t)st.st_size;
                install->files_total++;
            }
            pc5_buf_put(&install->template_list, line, length + 1);
        }
    }
    pc5_buf_free(&text);
    if (!has_system) return fail(install, N_("PC5's Windows template is damaged: copy the PC5 folder again."));
    return 0;
}

void pc5_install_take_from(const char *dir)
{
    pc5_copy(take_dir, sizeof(take_dir), dir ? dir : "");
}

/* 1 when the folder at path is in PC5's INSTALL folder and on the same drive as root's
 * prefixes: moved, not copied. */
static int in_take_dir(const char *path)
{
    size_t n = strlen(take_dir);
    if (n && !strncmp(path, take_dir, n) && path[n] == '/' && path[n + 1] && !strstr(path + n, "/..")) return 1;
    /* a USB drive's PC5/INSTALL folder (pc5_usb_install_dir) */
    char relative[PC5_PATH];
    return !pc5_usb_relative(path, relative, sizeof(relative)) &&
           !strncmp(relative, PC5_USB_HOME "/" PC5_INSTALL_FOLDER "/", sizeof(PC5_USB_HOME "/" PC5_INSTALL_FOLDER "/") - 1) &&
           relative[sizeof(PC5_USB_HOME "/" PC5_INSTALL_FOLDER "/") - 1];
}

int pc5_usb_install_dir(int index, char *out, size_t size)
{
    for (int i = 0; usb_roots[i]; i++)
        if (i == index) return pc5_format(out, size, "%s/" PC5_USB_HOME "/" PC5_INSTALL_FOLDER, usb_roots[i]);
    return -1;
}

int pc5_usb_install_root(const char *path, char *out, size_t size)
{
    for (int i = 0; usb_roots[i]; i++) {
        size_t n = strlen(usb_roots[i]);
        if (!strncmp(path, usb_roots[i], n) && (path[n] == '/' || !path[n])) return pc5_format(out, size, "%s", usb_roots[i]);
    }
    return -1;
}

static int takes(const char *path, const char *root)
{
    char prefixes[PC5_PATH];
    struct stat from, to;
    return in_take_dir(path) && !pc5_format(prefixes, sizeof(prefixes), "%s/prefixes", root) && !stat(path, &from) && !stat(prefixes, &to) &&
           from.st_dev == to.st_dev;
}

/* 1 when a and b are on the same drive. */
static int same_drive(const char *a, const char *b)
{
    struct stat sa, sb;
    return !stat(a, &sa) && !stat(b, &sb) && sa.st_dev == sb.st_dev;
}

static int install_begin(Pc5Install *install, const char *root, const char *template_prefix, const Pc5Folder *folder,
                         int exe, Pc5Image *cover, uint32_t tint, const char *cover_source, int in_place,
                         const char *usb_root)
{
    char path[PC5_PATH], exe_path[PC5_PATH + 32];
    uint64_t free_bytes = 0, needs;

    memset(install, 0, sizeof(*install));
    install->in_fd = install->out_fd = -1;
    install->phase = PC5_INSTALL_FAILED;
    install->cover = *cover;
    *cover = (Pc5Image){ 0 };
    install->tint = tint;
    if (exe < 0 || exe >= folder->exe_count || folder->problem[0])
        return fail(install, "%s", folder->problem[0] ? folder->problem : "Choose the game's program first.");
    pc5_copy(install->root, sizeof(install->root), root);
    pc5_copy(install->template_prefix, sizeof(install->template_prefix), template_prefix);
    pc5_copy(install->source, sizeof(install->source), folder->path);
    Pc5Info *info = &install->info;
    pc5_copy(info->title, sizeof(info->title), folder->name);
    pc5_copy(info->folder, sizeof(info->folder), folder->name);
    pc5_copy(info->exe, sizeof(info->exe), folder->exes[exe].path);
    info->bits = folder->exes[exe].pe.bits;
    info->api = pc5_folder_api(folder, exe);
    info->bytes = folder->bytes;
    info->files = folder->files;
    pc5_copy(info->cover, sizeof(info->cover), cover_source && cover_source[0] ? cover_source : "icon");
    install->in_place = in_place;
    if (pc5_format(path, sizeof(path), "%s/prefixes", root) || pc5_mkdirs(path))
        return fail(install, N_("PC5 can't make its folders in %s: %s."), root, strerror(errno));
    install->take = !in_place && !usb_root && takes(folder->path, root);
    /* Its Windows only, for a game played from its drive, put on a USB drive, or moved from the
     * INSTALL folder. */
    needs = in_place || usb_root || install->take ? pc5_install_needs_usb(folder) : pc5_install_needs(folder);
    if (usb_root) {
        /* On a USB drive: its folder in the drive's PC5 folder (PC5/<name>), its Windows on the
         * console; moved there at once from the drive's own PC5/INSTALL folder. */
        char home[PC5_PATH], leaf[PC5_PATH];
        uint64_t usb_free = 0;
        if (pc5_format(home, sizeof(home), "%s/" PC5_USB_HOME, usb_root) || pc5_mkdirs(home))
            return fail(install, N_("PC5 can't make its folder on the USB drive: %s."), strerror(errno));
        if (free_name(home, folder->name, leaf, sizeof(leaf)) || pc5_join(install->usb_dest, sizeof(install->usb_dest), home, leaf) ||
            pc5_format(info->usb, sizeof(info->usb), PC5_USB_HOME "/%s", leaf))
            return fail(install, N_("PC5 can't name the game's folder on the USB drive."));
        /* A folder anywhere else on that drive is moved too, at once, as from PC5/INSTALL: a copy
         * on the same drive took as long as from the console and needed the room twice. Not the
         * drive's PC5 folder itself or a folder holding it. */
        {
            size_t fl = strlen(folder->path), hl = strlen(home);
            int nested = (fl <= hl && !strncmp(folder->path, home, fl) && (home[fl] == '/' || !home[fl])) ||
                         (hl < fl && !strncmp(folder->path, home, hl) && folder->path[hl] == '/' &&
                          !in_take_dir(folder->path));
            char from_root[PC5_PATH];
            install->usb_move = !nested && same_drive(folder->path, home) &&
                                !pc5_usb_install_root(folder->path, from_root, sizeof(from_root)) &&
                                !strcmp(from_root, usb_root);
        }
        if (same_drive(folder->path, home)) {
            /* A slow port (USB 2.0) can't keep a game fed: refused, with where to plug in instead. */
            double speed = pc5_usb_read_speed(folder->path);
            if (speed > 0 && speed < pc5_play_min_speed)
                return fail(install, N_("The drive reads at %.0f MB/s here, too slow to play from (%.0f needed). Plug it "
                            "into a port on the back or the front USB-C port. Installing to the console still works."),
                            speed, pc5_play_min_speed);
        }
        if (!install->usb_move && !pc5_free_bytes(home, &usb_free) && usb_free < folder->bytes + SPARE_ROOM / 4) {
            char need[32], have[32];
            pc5_size_text(folder->bytes + SPARE_ROOM / 4, need, sizeof(need));
            pc5_size_text(usb_free, have, sizeof(have));
            return fail(install, N_("Not enough space on the USB drive: the game needs %s and it has %s free."), need, have);
        }
    }
    if (in_place && pc5_usb_relative(folder->path, info->usb, sizeof(info->usb)))
        return fail(install, N_("Only a game on a USB drive can play from it: this folder isn't on one."));
    if (in_place && take_dir[0] && !strncmp(folder->path, take_dir, strlen(take_dir)))
        return fail(install, N_("A game in PC5's INSTALL folder is installed, not played from there."));
    if (in_place) {
        /* A slow port (USB 2.0) can't keep a game fed: refused, with where to plug in instead. */
        double speed = pc5_usb_read_speed(folder->path);
        if (speed > 0 && speed < pc5_play_min_speed)
            return fail(install, N_("The drive reads at %.0f MB/s in this USB port, too slow to play from (at least "
                        "%.0f is needed). On the original PS5 the front USB-A port is the slow one: plug the drive "
                        "into a port on the back, or the front USB-C port. Install still works from this port."),
                        speed, pc5_play_min_speed);
    }
    windows_path(info->folder, info->exe, 1, exe_path, sizeof(exe_path));
    if (strlen(exe_path) >= 260) return fail(install, N_("The game's program is too deep in its folder for Windows."));
    if (pc5_format(path, sizeof(path), "%s/profiles", root) || pc5_mkdirs(path) ||
        pc5_format(path, sizeof(path), "%s/prefixes", root) || pc5_mkdirs(path))
        return fail(install, N_("PC5 can't make its folders in %s: %s."), root, strerror(errno));
    if (pc5_free_bytes(path, &free_bytes) == 0 && free_bytes < needs) {
        char need[32], have[32];
        pc5_size_text(needs, need, sizeof(need));
        pc5_size_text(free_bytes, have, sizeof(have));
        return fail(install, N_("Not enough space: the game needs %s and the console has %s free."), need, have);
    }
    if (pc5_new_id(root, folder->name, install->id, sizeof(install->id)))
        return fail(install, N_("PC5 can't name the game."));
    if (pc5_format(install->staging, sizeof(install->staging), "%s/prefixes/.installing-%s", root, install->id) ||
        mkdir(install->staging, 0777))
        return fail(install, N_("PC5 can't start the install: %s."), strerror(errno));
    if (template_paths(install)) {
        rmdir(install->staging);
        return -1;
    }
    if (!(install->chunk = pc5_alloc(CHUNK))) {
        rmdir(install->staging);
        return fail(install, N_("Out of memory."));
    }
    /* Step 1's progress: the template's bytes and files (template_paths). */
    install->phase = PC5_INSTALL_PREFIX;
    return 0;
}

int pc5_install_begin(Pc5Install *install, const char *root, const char *template_prefix, const Pc5Folder *folder,
                      int exe, Pc5Image *cover, uint32_t tint, const char *cover_source)
{
    return install_begin(install, root, template_prefix, folder, exe, cover, tint, cover_source, 0, NULL);
}

int pc5_install_begin_on_usb(Pc5Install *install, const char *root, const char *template_prefix, const Pc5Folder *folder,
                             int exe, Pc5Image *cover, uint32_t tint, const char *cover_source, const char *usb_root)
{
    if (!usb_root || !usb_root[0]) return pc5_install_begin(install, root, template_prefix, folder, exe, cover, tint, cover_source);
    return install_begin(install, root, template_prefix, folder, exe, cover, tint, cover_source, 0, usb_root);
}

/* Kept saves in the install's list (pc5_install_use_saves): a kept file, the kept user registry. */
enum { KEPT_FILE = 1, KEPT_REGISTRY = 2 };
static int registry_merge(const char *from, const char *to);

/* One template entry: a folder made or a file copied whole; with kept saves, a kept file
 * (KEPT_FILE) or the kept user registry added to the template's (KEPT_REGISTRY). */
static int prefix_entry(Pc5Install *install, const char *line)
{
    char source[PC5_PATH], target[PC5_PATH];
    const char *from = install->template_prefix;
    size_t length;
    int in, out, ok = 1;
    ssize_t got;

    if (line[0] == KEPT_REGISTRY) {
        if (pc5_join(source, sizeof(source), install->kept, line + 1) || pc5_join(target, sizeof(target), install->staging, line + 1))
            return fail(install, N_("A path in the Windows template is too long."));
        return registry_merge(source, target) ? fail(install, N_("PC5 can't put back the game's registry: %s."), strerror(errno)) : 0;
    }
    if (line[0] == KEPT_FILE) {
        from = install->kept;
        line++;
    }
    length = strlen(line);
    if (pc5_join(source, sizeof(source), from, line) ||
        (!strncmp(line, "pc5-game/", 9)
             /* kept saves: what the game made in its own folder goes back there */
             ? pc5_format(target, sizeof(target), "%s/drive_c/Games/%s/%s", install->staging, install->info.folder, line + 9)
             : pc5_join(target, sizeof(target), install->staging, line)))
        return fail(install, N_("A path in the Windows template is too long."));
    if (line[length - 1] == '/') {
        target[strlen(target) - 1] = 0;
        return pc5_mkdirs(target) ? fail(install, N_("PC5 can't make %s: %s."), line, strerror(errno)) : 0;
    }
    {
        char *slash = strrchr(target, '/');
        *slash = 0;
        if (pc5_mkdirs(target)) return fail(install, N_("PC5 can't make %s: %s."), target, strerror(errno));
        *slash = '/';
    }
    if ((in = open(source, O_RDONLY)) < 0) return fail(install, N_("PC5's Windows template is missing %s."), line);
    if ((out = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0) {
        close(in);
        return fail(install, N_("PC5 can't write %s: %s."), line, strerror(errno));
    }
    while (ok && (got = read(in, install->chunk, CHUNK)) != 0) {
        if (got < 0) { ok = 0; break; }
        for (ssize_t done = 0; ok && done < got;) {
            ssize_t put = write(out, install->chunk + done, (size_t)(got - done));
            if (put <= 0) ok = 0; else done += put;
        }
        install->bytes_done += (uint64_t)got;
    }
    close(in);
    /* Kept saves are deleted once the game is in place: their copy must be on the disk first. */
    /* So is a reset's old Windows, once the new one is in its place. */
    if (ok && (install->kept[0] || install->reset) && fsync(out)) ok = 0;
    if (close(out)) ok = 0;
    install->files_done++;
    return ok ? 0 : fail(install, N_("PC5 can't copy %s: %s."), line, errno == ENOSPC ? "the console is full" : strerror(errno));
}

/* Every folder and file of the game, in walking order. */
static int game_paths(Pc5Install *install)
{
    enum { STACK = 4096 };
    char (*stack)[PC5_PATH] = pc5_alloc(sizeof(*stack) * STACK);
    int top = 0;
    uint32_t files = 0;

    if (!stack) return fail(install, N_("Out of memory."));
    stack[top++][0] = 0;
    while (top > 0) {
        char relative[PC5_PATH], dir_path[PC5_PATH], child[PC5_PATH], full[PC5_PATH];
        DIR *dir;
        struct dirent *entry;
        struct stat st;

        memcpy(relative, stack[--top], PC5_PATH);
        if (relative[0] ? pc5_join(dir_path, sizeof(dir_path), install->source, relative)
                        : pc5_format(dir_path, sizeof(dir_path), "%s", install->source))
            continue;
        if (!(dir = opendir(dir_path))) {
            pc5_free(stack);
            return fail(install, N_("PC5 can't read %s on the USB drive: %s."), relative[0] ? relative : "the folder",
                        strerror(errno));
        }
        while ((entry = readdir(dir))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if ((relative[0] ? pc5_format(child, sizeof(child), "%s/%s", relative, entry->d_name)
                             : pc5_format(child, sizeof(child), "%s", entry->d_name)) ||
                pc5_join(full, sizeof(full), install->source, child) || lstat(full, &st))
                continue;
            if (S_ISDIR(st.st_mode)) {
                if (top < STACK) memcpy(stack[top++], child, PC5_PATH);
                pc5_buf_puts(&install->list, child);
                pc5_buf_put(&install->list, "/", 2);
            } else if (S_ISREG(st.st_mode)) {
                pc5_buf_put(&install->list, child, strlen(child) + 1);
                files++;
            }
        }
        closedir(dir);
    }
    pc5_free(stack);
    install->files_total = files;
    if (!(install->hashes = pc5_alloc(32u * (files ? files : 1)))) return fail(install, N_("Out of memory."));
    return 0;
}

static int game_target(Pc5Install *install, const char *relative, char *out, size_t size)
{
    if (install->update) return pc5_format(out, size, "%s/files%s%s", install->staging, relative[0] ? "/" : "", relative);
    if (install->usb_dest[0]) return pc5_format(out, size, "%s%s%s", install->usb_dest, relative[0] ? "/" : "", relative);
    return pc5_format(out, size, "%s/drive_c/Games/%s%s%s", install->staging, install->info.folder,
                      relative[0] ? "/" : "", relative);
}

/* ---- the copy, on threads of its own ------------------------------------------------------
 * COPY (and VERIFY, reading the copy back) is done by two threads: a reader, which reads each
 * file a CHUNK at a time into one of two pieces, and a writer, which takes each piece in turn
 * and writes it (or, verifying, only takes its SHA-256), so the USB drive, the console's storage
 * and the hashing work at once. pc5_install_step only takes their progress; a cancel or a
 * cleanup stops them, and waits for them, before anything is deleted. */

/* A piece of a file on its way from the reader to the writer: the file's first piece opens it,
 * its last (empty when the file ended on a whole CHUNK) closes it. */
typedef struct CopyPiece {
    uint8_t *data;
    size_t size;
    const char *relative;         /* in the install's list, which doesn't change while they work */
    uint32_t file;                /* its place among the files, for its SHA-256 */
    int first, last;
} CopyPiece;

struct Pc5Copier {
    Pc5Install *install;
    int verify, hash;             /* reading the copy back; taking SHA-256s (always when verifying) */
    pthread_t reader, writer;
    int started;                  /* 1 the reader, 2 the writer */
    uint8_t *spare;               /* the second piece's data (the first's is install->chunk) */
    /* under lock: */
    pthread_mutex_t lock;
    pthread_cond_t changed;
    CopyPiece pieces[2];
    int full[2];                  /* read, and not yet written */
    int read_all, written;        /* the reader, the writer done */
    int stop, failed;
    char error[PC5_ERROR];
    uint64_t bytes_done;
    uint32_t files_done;
};

static void copier_fail(Pc5Copier *cp, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void copier_fail(Pc5Copier *cp, const char *format, ...)
{
    va_list args;
    pthread_mutex_lock(&cp->lock);
    if (!cp->failed) {   /* the first why is the one said */
        va_start(args, format);
        vsnprintf(cp->error, sizeof(cp->error), format, args);
        va_end(args);
        cp->failed = 1;
    }
    cp->stop = 1;
    pthread_cond_broadcast(&cp->changed);
    pthread_mutex_unlock(&cp->lock);
}

static int copier_stopped(Pc5Copier *cp)
{
    pthread_mutex_lock(&cp->lock);
    int stop = cp->stop;
    pthread_mutex_unlock(&cp->lock);
    return stop;
}

/* The reader's piece at, once the writer is done with it; NULL when they stop. */
static CopyPiece *piece_to_fill(Pc5Copier *cp, int at)
{
    pthread_mutex_lock(&cp->lock);
    while (cp->full[at] && !cp->stop) pthread_cond_wait(&cp->changed, &cp->lock);
    CopyPiece *piece = cp->stop ? NULL : &cp->pieces[at];
    pthread_mutex_unlock(&cp->lock);
    return piece;
}

static void piece_filled(Pc5Copier *cp, int at)
{
    pthread_mutex_lock(&cp->lock);
    cp->full[at] = 1;
    pthread_cond_broadcast(&cp->changed);
    pthread_mutex_unlock(&cp->lock);
}

/* The writer's piece at, once it is read; NULL when they stop, or when everything is written. */
static CopyPiece *piece_to_write(Pc5Copier *cp, int at)
{
    pthread_mutex_lock(&cp->lock);
    while (!cp->full[at] && !cp->read_all && !cp->stop) pthread_cond_wait(&cp->changed, &cp->lock);
    CopyPiece *piece = cp->full[at] && !cp->stop ? &cp->pieces[at] : NULL;
    pthread_mutex_unlock(&cp->lock);
    return piece;
}

/* The writer is done with the piece at: the reader may fill it again, and it is counted. */
static void piece_written(Pc5Copier *cp, int at, size_t bytes, int file_done)
{
    pthread_mutex_lock(&cp->lock);
    cp->full[at] = 0;
    cp->bytes_done += bytes;
    cp->files_done += (uint32_t)file_done;
    pthread_cond_broadcast(&cp->changed);
    pthread_mutex_unlock(&cp->lock);
}

/* The reader: the list from install->at, each folder made (copying) and each file read into the
 * pieces, the source's (copying) or the copy's (verifying). */
static void *copy_reader(void *arg)
{
    Pc5Copier *cp = arg;
    Pc5Install *install = cp->install;
    uint32_t file = install->file_index;
    int at = 0;

    for (size_t next = install->at; next < install->list.len && !copier_stopped(cp);) {
        const char *relative = (const char *)install->list.data + next;
        size_t length = strlen(relative);
        char source[PC5_PATH], target[PC5_PATH];
        struct stat st;
        next += length + 1;
        if (game_target(install, relative, target, sizeof(target)) ||
            pc5_join(source, sizeof(source), install->source, relative)) {
            copier_fail(cp, N_("A path in the game is too long: %s."), relative);
            break;
        }
        if (relative[length - 1] == '/') {
            /* A folder comes before what is in it (game_paths), so it is there before the writer
             * opens a file in it. */
            target[strlen(target) - 1] = 0;
            if (!cp->verify && pc5_mkdirs(target)) {
                copier_fail(cp, N_("PC5 can't make %s: %s."), relative, strerror(errno));
                break;
            }
            continue;
        }
        int fd = open(cp->verify ? target : source, O_RDONLY);
        if (fd < 0) {
            copier_fail(cp, cp->verify ? N_("PC5 can't read back %s: %s.") : N_("PC5 can't open %s on the USB drive: %s."),
                        relative, strerror(errno));
            break;
        }
        /* Its size, so a file ends with the piece that has its last byte, without one more read
         * finding nothing (one whose size isn't known still does). */
        uint64_t size = !fstat(fd, &st) && S_ISREG(st.st_mode) ? (uint64_t)st.st_size : UINT64_MAX, read_so_far = 0;
        for (int first = 1;; first = 0) {
            CopyPiece *piece = piece_to_fill(cp, at);
            if (!piece) break;
            ssize_t got = read(fd, piece->data, CHUNK);
            if (got < 0) {
                copier_fail(cp, cp->verify ? N_("PC5 can't read back %s: %s.")
                                           : N_("The USB drive stopped answering while PC5 copied %s (%s)."),
                            relative, strerror(errno));
                break;
            }
            read_so_far += (uint64_t)got;
            piece->size = (size_t)got;
            piece->relative = relative;
            piece->file = file;
            piece->first = first;
            piece->last = !got || read_so_far >= size;
            int last = piece->last;
            piece_filled(cp, at);
            at ^= 1;
            if (last) break;
        }
        close(fd);
        file++;
    }
    pthread_mutex_lock(&cp->lock);
    cp->read_all = 1;
    pthread_cond_broadcast(&cp->changed);
    pthread_mutex_unlock(&cp->lock);
    return NULL;
}

/* Copies (or, verifying, reads back) a piece of the current file: the writer's part, the file
 * opened at its first piece and closed at its last. 0, or -1 (the why given to copier_fail). */
static int copy_piece(Pc5Copier *cp, const CopyPiece *piece, int *out, Pc5Sha256 *sha)
{
    Pc5Install *install = cp->install;
    const char *relative = piece->relative;

    if (piece->first) {
        char target[PC5_PATH];
        if (!cp->verify && (game_target(install, relative, target, sizeof(target)) ||
                            (*out = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0)) {
            copier_fail(cp, N_("PC5 can't write %s: %s."), relative, strerror(errno));
            return -1;
        }
        if (cp->hash) pc5_sha256_init(sha);
    }
    if (cp->hash) pc5_sha256_update(sha, piece->data, piece->size);
    if (!cp->verify)
        for (size_t done = 0; done < piece->size;) {
            ssize_t put = write(*out, piece->data + done, piece->size - done);
            if (put <= 0) {
                copier_fail(cp, N_("PC5 can't write %s: %s."), relative,
                            errno == ENOSPC ? "the console's storage is full" : strerror(errno));
                return -1;
            }
            done += (size_t)put;
        }
    if (!piece->last) return 0;
    if (!cp->verify) {
        /* An update's copy goes over the game's files: on the disk before it does. */
        int failed = install->update && fsync(*out);
        if (close(*out)) failed = 1;
        *out = -1;
        if (failed) {
            copier_fail(cp, N_("PC5 can't write %s: %s."), relative, strerror(errno));
            return -1;
        }
    }
    if (cp->hash && piece->file < install->files_total) {
        uint8_t digest[32];
        pc5_sha256_final(sha, digest);
        if (!cp->verify) {
            memcpy(install->hashes[piece->file], digest, 32);
        } else if (memcmp(install->hashes[piece->file], digest, 32)) {
            copier_fail(cp, N_("The copy of %s doesn't match the USB drive. The drive or its cable may be "
                               "failing; nothing was kept."), relative);
            return -1;
        }
    }
    return 0;
}

static void *copy_writer(void *arg)
{
    Pc5Copier *cp = arg;
    Pc5Sha256 sha;
    int out = -1, at = 0;

    for (CopyPiece *piece; (piece = piece_to_write(cp, at)); at ^= 1) {
        int failed = copy_piece(cp, piece, &out, &sha);
        piece_written(cp, at, failed ? 0 : piece->size, !failed && piece->last);
        if (failed) break;
    }
    if (out >= 0) close(out);
    pthread_mutex_lock(&cp->lock);
    cp->written = 1;
    pthread_cond_broadcast(&cp->changed);
    pthread_mutex_unlock(&cp->lock);
    return NULL;
}

/* The copy's threads stopped, if they haven't finished, and waited for: nothing of theirs is
 * left running or open once this returns. */
static void copier_end(Pc5Install *install)
{
    Pc5Copier *cp = install->copier;
    if (!cp) return;
    pthread_mutex_lock(&cp->lock);
    cp->stop = 1;
    pthread_cond_broadcast(&cp->changed);
    pthread_mutex_unlock(&cp->lock);
    if (cp->started & 1) pthread_join(cp->reader, NULL);
    if (cp->started & 2) pthread_join(cp->writer, NULL);
    pthread_cond_destroy(&cp->changed);
    pthread_mutex_destroy(&cp->lock);
    pc5_free(cp->spare);
    pc5_free(cp);
    install->copier = NULL;
}

static int copier_start(Pc5Install *install, int verify)
{
    Pc5Copier *cp = pc5_alloc(sizeof(*cp));
    int rc;

    if (!cp || !(cp->spare = pc5_alloc(CHUNK))) {
        pc5_free(cp);
        return fail(install, N_("Out of memory."));
    }
    cp->install = install;
    cp->verify = verify;
    cp->hash = verify || !install->no_check;
    cp->bytes_done = install->bytes_done;
    cp->files_done = install->files_done;
    cp->pieces[0].data = install->chunk;
    cp->pieces[1].data = cp->spare;
    pthread_mutex_init(&cp->lock, NULL);
    pthread_cond_init(&cp->changed, NULL);
    install->copier = cp;
    if ((rc = pc5_thread_start(&cp->reader, copy_reader, cp, 0)) == 0) cp->started |= 1;
    if (!rc && (rc = pc5_thread_start(&cp->writer, copy_writer, cp, 0)) == 0) cp->started |= 2;
    if (rc) {
        copier_end(install);
        return fail(install, N_("PC5 can't start the install: %s."), strerror(rc));
    }
    return 0;
}

/* The copy's progress into install: 0 while it goes on, 1 when it is all done, -1 when it failed
 * (why in install->error). */
static int copier_poll(Pc5Install *install)
{
    Pc5Copier *cp = install->copier;
    pthread_mutex_lock(&cp->lock);
    install->bytes_done = cp->bytes_done;
    install->files_done = cp->files_done;
    int state = cp->failed ? -1 : cp->read_all && cp->written ? 1 : 0;
    if (cp->failed) pc5_copy(install->error, sizeof(install->error), cp->error);
    pthread_mutex_unlock(&cp->lock);
    return state;
}

/* Waits until about until (pc5_now_ms's time) for the copy to be done, or to fail. */
static void copier_wait(Pc5Install *install, uint64_t until)
{
    Pc5Copier *cp = install->copier;
    uint64_t now = pc5_now_ms();
    struct timespec at;

    if (now >= until) return;
    clock_gettime(CLOCK_REALTIME, &at);
    uint64_t ns = (uint64_t)at.tv_nsec + (until - now) * 1000000u;
    at.tv_sec += (time_t)(ns / 1000000000u);
    at.tv_nsec = (long)(ns % 1000000000u);
    pthread_mutex_lock(&cp->lock);
    while (!cp->failed && !(cp->read_all && cp->written) && !pthread_cond_timedwait(&cp->changed, &cp->lock, &at)) {
    }
    pthread_mutex_unlock(&cp->lock);
}

static void start_cleanup(Pc5Install *install, int cancelled)
{
    copier_end(install);   /* the copy's threads first: nothing is deleted under them */
    close_files(install);
    /* A game moved from the INSTALL folder goes back there before anything is deleted; one that
     * can't is kept where it is, and said. */
    if (install->taken) {
        char games[PC5_PATH];
        if (!pc5_format(games, sizeof(games), "%s/drive_c/Games/%s", install->staging, install->info.folder) &&
            !rename(games, install->source)) {
            install->taken = 0;
        } else {
            snprintf(install->error, sizeof(install->error),
                     N_("The game couldn't be put back in the INSTALL folder: it is in %.180s."), games);
            install->cancelled = 0;
            install->phase = PC5_INSTALL_FAILED;
            return;
        }
    }
    if (install->usb_moved) {
        if (!rename(install->usb_dest, install->source)) {
            install->usb_moved = 0;
            install->usb_dest[0] = 0;
        } else {
            snprintf(install->error, sizeof(install->error),
                     N_("The game couldn't be put back in the INSTALL folder: it is in %.180s."), install->usb_dest);
            install->cancelled = 0;
            install->phase = PC5_INSTALL_FAILED;
            return;
        }
    }
    if (cancelled) install->error[0] = 0;
    install->cancelled = cancelled;
    if (!install->cleanup) install->cleanup = pc5_alloc(sizeof(Pc5Remove));
    if (install->cleanup) {
        memset(install->cleanup, 0, sizeof(*install->cleanup));
        pc5_tree_delete_begin(install->cleanup, install->staging);
        /* and what was copied to the USB drive */
        if (install->usb_dest[0]) pc5_tree_delete_add(install->cleanup, install->usb_dest);
    }
    install->phase = PC5_INSTALL_CLEANUP;
}

static int finish(Pc5Install *install)
{
    char path[PC5_PATH], target[PC5_PATH], text[2048], error[PC5_ERROR];

    if (pc5_format(path, sizeof(path), "%s/pc5", install->staging) || pc5_mkdirs(path))
        return fail(install, N_("PC5 can't write its notes: %s."), strerror(errno));
    if (pc5_info_text(&install->info, text, sizeof(text)) ||
        pc5_format(path, sizeof(path), "%s/pc5/info.txt", install->staging) || pc5_write_file(path, text, strlen(text)))
        return fail(install, N_("PC5 can't write its notes: %s."), strerror(errno));
    /* The game's files as copied: what else is in its folder later, the game made (kept saves).
     * None for a game played from its USB drive: its folder isn't the console's. */
    if (!install->in_place && !install->usb_dest[0]) {
        Pc5Buf files = { 0 };
        int failed = manifest_add_list(&files, &install->list) ||
                     pc5_format(path, sizeof(path), "%s/pc5/files.txt", install->staging) ||
                     pc5_write_file(path, files.data, files.len);
        pc5_buf_free(&files);
        if (failed) return fail(install, N_("PC5 can't write its notes: %s."), strerror(errno));
    }
    if (install->cover.px && (pc5_format(path, sizeof(path), "%s/pc5/cover.bin", install->staging) ||
                              pc5_cover_save(path, &install->cover, install->tint)))
        return fail(install, N_("PC5 can't save the cover: %s."), strerror(errno));
    /* Where the cover's background is, for the background fetched after the install. */
    if ((install->background[0] || install->background_appid) &&
        !pc5_format(path, sizeof(path), "%s/pc5/background.txt", install->staging) &&
        !pc5_format(text, sizeof(text), "%s\n%u\n", install->background, (unsigned)install->background_appid))
        pc5_write_file(path, text, strlen(text));
    if (pc5_format(target, sizeof(target), "%s/prefixes/%s", install->root, install->id) || rename(install->staging, target))
        return fail(install, N_("PC5 can't put the game in place: %s."), strerror(errno));
    pc5_copy(install->staging, sizeof(install->staging), target);
    install->taken = 0;   /* the game is the library's now */
    install->usb_moved = 0;
    if (!pc5_format(path, sizeof(path), "%s/" TAKEN_FILE, target)) unlink(path);
    if (!pc5_format(path, sizeof(path), "%s/" USB_FILE, target)) unlink(path);
    /* A game PC5 has a recipe for starts with its settings, before its first profile. */
    (void)pc5_recipe_apply(install->root, install->id);
    if (pc5_profile_refresh(install->root, install->id, error, sizeof(error))) {
        /* The folder is in place: the next start writes the profile again. */
        return fail(install, "%s", error);
    }
    /* The kept saves are the game's now: out of saves/ at once, deleted step by step. */
    if (install->kept[0]) {
        char prefixes[PC5_PATH], base[PC5_ID + 16], leaf[PC5_ID + 32];
        snprintf(base, sizeof(base), ".removing-saves-%s", install->id);
        if (!pc5_format(prefixes, sizeof(prefixes), "%s/prefixes", install->root) &&
            !free_name(prefixes, base, leaf, sizeof(leaf)) && !pc5_join(path, sizeof(path), prefixes, leaf) &&
            !rename(install->kept, path)) {
            if (!install->cleanup) install->cleanup = pc5_alloc(sizeof(Pc5Remove));
            if (install->cleanup) {
                memset(install->cleanup, 0, sizeof(*install->cleanup));
                if (!pc5_tree_delete_begin(install->cleanup, path)) install->tidying = 1;
            }
        }
    }
    /* Copied from the INSTALL folder on another drive: the copy there is set aside
     * (.installed-<name>, which nothing lists) and deleted, now or when PC5 next opens. */
    if (!install->in_place && in_take_dir(install->source) && pc5_exists(install->source)) {
        const char *leaf = strrchr(install->source, '/');
        char base[PC5_PATH], aside[PC5_PATH], from_dir[PC5_PATH];
        pc5_copy(from_dir, sizeof(from_dir), install->source);
        from_dir[leaf - install->source] = 0;   /* its INSTALL folder, the console's or a USB drive's */
        snprintf(base, sizeof(base), ".installed-%.200s", leaf + 1);
        if (!free_name(from_dir, base, aside, sizeof(aside)) && !pc5_join(path, sizeof(path), from_dir, aside) &&
            !rename(install->source, path) && !install->tidying) {
            if (!install->cleanup) install->cleanup = pc5_alloc(sizeof(Pc5Remove));
            if (install->cleanup) {
                memset(install->cleanup, 0, sizeof(*install->cleanup));
                if (!pc5_tree_delete_begin(install->cleanup, path)) install->tidying = 1;
            }
        }
    }
    return 0;
}

/* ---- updates, the steps -------------------------------------------------------------------- */

/* The update's next piece of putting the copy in place: its notes first, which mark the copy
 * whole, then file after file until about until; 1 when everything is in place. */
static int update_finish_step(Pc5Install *install, uint64_t until)
{
    char path[PC5_PATH], text[2048];

    if (!install->moving) {
        Pc5Buf files = { 0 };
        int failed = manifest_add_list(&files, &install->list) ||
                     pc5_format(path, sizeof(path), "%s/files.txt", install->staging) ||
                     pc5_write_file(path, files.data, files.len);
        pc5_buf_free(&files);
        /* The notes last: they mark the copy whole. */
        if (failed || pc5_info_text(&install->info, text, sizeof(text)) ||
            pc5_format(path, sizeof(path), "%s/info.txt", install->staging) || pc5_write_file(path, text, strlen(text)))
            return fail(install, N_("PC5 can't write its notes: %s."), strerror(errno));
        install->moving = 1;
        install->at = 0;
        install->files_done = 0;
    }
    while (install->at < install->list.len) {
        const char *relative = (const char *)install->list.data + install->at;
        size_t length = strlen(relative);
        char why[PC5_ERROR];
        /* A file that can't be put in place is left out (the first one's why kept), so the
         * update finishes either way. */
        if (update_place(install->staging, install->game_dir, relative, why, sizeof(why)) && !install->skipped++)
            pc5_copy(install->error, sizeof(install->error), why);
        if (relative[length - 1] != '/') install->files_done++;
        install->at += length + 1;
        if (pc5_now_ms() >= until) return 0;
    }
    if (update_complete(install->root, install->id, install->staging, install->error, sizeof(install->error)))
        return -1;
    /* What is left of the copy (its emptied folders and its notes) goes. */
    if (!install->cleanup) install->cleanup = pc5_alloc(sizeof(Pc5Remove));
    if (install->cleanup) {
        memset(install->cleanup, 0, sizeof(*install->cleanup));
        if (!pc5_tree_delete_begin(install->cleanup, install->staging)) install->tidying = 1;
    }
    return 1;
}

uint64_t pc5_update_needs(const Pc5Folder *folder)
{
    return folder->bytes + SPARE_ROOM;
}

int pc5_update_begin(Pc5Install *install, const char *root, const char *id, const Pc5Folder *folder)
{
    char path[PC5_PATH], program[PC5_PATH];
    uint64_t free_bytes = 0;
    Pc5Info old;

    memset(install, 0, sizeof(*install));
    install->in_fd = install->out_fd = -1;
    install->phase = PC5_INSTALL_FAILED;
    install->update = 1;
    pc5_copy(install->root, sizeof(install->root), root);
    pc5_copy(install->id, sizeof(install->id), id);
    pc5_copy(install->source, sizeof(install->source), folder->path);
    if (pc5_info_read(root, id, &old)) return fail(install, N_("PC5 didn't install this game, so it can't update it."));
    if (old.usb[0])
        return fail(install, N_("%s plays from its USB drive: copy the newer version over its folder %s there."), old.title,
                    old.usb);
    install->info = old;
    if (pc5_format(install->game_dir, sizeof(install->game_dir), "%s/prefixes/%s/drive_c/Games/%s", root, id, old.folder) ||
        !pc5_is_dir(install->game_dir))
        return fail(install, N_("The game's folder is missing: uninstall it and install it again."));
    /* The copy of the same game: it has the game's program. */
    if (resolve_ci(folder->path, old.exe, program, sizeof(program)) || !pc5_is_file(program))
        return fail(install, N_("This folder doesn't have %s, the program %s starts. Choose the folder of a newer copy of %s."),
                    old.exe, old.title, old.title);
    install->info.bytes = folder->bytes;
    install->info.files = folder->files;
    for (int i = 0; i < folder->exe_count; i++)
        if (!pc5_casecmp(folder->exes[i].path, old.exe) && folder->exes[i].pe.bits) {
            install->info.bits = folder->exes[i].pe.bits;
            install->info.api = pc5_folder_api(folder, i);
        }
    if (pc5_format(path, sizeof(path), "%s/prefixes", root)) return fail(install, N_("A path is too long."));
    if (pc5_free_bytes(path, &free_bytes) == 0 && free_bytes < pc5_update_needs(folder)) {
        char need[32], have[32];
        pc5_size_text(pc5_update_needs(folder), need, sizeof(need));
        pc5_size_text(free_bytes, have, sizeof(have));
        return fail(install, N_("Not enough space: the update needs %s and the console has %s free."), need, have);
    }
    if (pc5_format(install->staging, sizeof(install->staging), "%s/prefixes/.updating-%s", root, id))
        return fail(install, N_("A path is too long."));
    if (pc5_exists(install->staging)) {
        install->staging[0] = 0;   /* not this update's: left alone */
        return fail(install, N_("An earlier update of this game isn't finished: close PC5 and open it again to finish it."));
    }
    if (mkdir(install->staging, 0777)) return fail(install, N_("PC5 can't start the update: %s."), strerror(errno));
    if (!(install->chunk = pc5_alloc(CHUNK))) {
        rmdir(install->staging);
        return fail(install, N_("Out of memory."));
    }
    install->bytes_total = install->info.bytes;
    install->files_total = install->info.files;
    install->phase = PC5_INSTALL_LIST;
    return 0;
}

/* ---- resetting a game's Windows ------------------------------------------------------------- */

uint64_t pc5_reset_needs(void)
{
    return TEMPLATE_ROOM;
}

int pc5_reset_begin(Pc5Install *install, const char *root, const char *template_prefix, const Pc5Game *game,
                    const Pc5Library *library)
{
    static const char *const unfinished[] = { "%s/prefixes/.updating-%s", "%s/prefixes/.resetting-%s",
                                              "%s/prefixes/.reset-old-%s" };
    char path[PC5_PATH];
    uint64_t free_bytes = 0;

    memset(install, 0, sizeof(*install));
    install->in_fd = install->out_fd = -1;
    install->phase = PC5_INSTALL_FAILED;
    install->reset = 1;
    pc5_copy(install->root, sizeof(install->root), root);
    pc5_copy(install->template_prefix, sizeof(install->template_prefix), template_prefix);
    pc5_copy(install->id, sizeof(install->id), game->prefix);
    /* A game of PC5's in a Windows of its own: one another game shares would be reset with it. */
    if (!pc5_remove_can_keep(game, library) || pc5_info_read(root, game->prefix, &install->info))
        return fail(install, N_("PC5 didn't install this game in a Windows of its own, so its Windows can't be reset."));
    if (pc5_format(path, sizeof(path), "%s/prefixes/%s", root, game->prefix) || !pc5_is_dir(path))
        return fail(install, N_("The game's folder is missing: uninstall it and install it again."));
    for (size_t i = 0; i < sizeof(unfinished) / sizeof(unfinished[0]); i++)
        if (pc5_format(path, sizeof(path), unfinished[i], root, game->prefix) || pc5_exists(path))
            return fail(install, N_("An update or a reset of this game isn't finished: close PC5 and open it again to finish it."));
    if (pc5_format(path, sizeof(path), "%s/prefixes", root)) return fail(install, N_("A path is too long."));
    if (pc5_free_bytes(path, &free_bytes) == 0 && free_bytes < pc5_reset_needs()) {
        char need[32], have[32];
        pc5_size_text(pc5_reset_needs(), need, sizeof(need));
        pc5_size_text(free_bytes, have, sizeof(have));
        return fail(install, N_("Not enough space: a new Windows needs %s and the console has %s free."), need, have);
    }
    if (pc5_format(install->staging, sizeof(install->staging), "%s/prefixes/.resetting-%s", root, game->prefix) ||
        mkdir(install->staging, 0777))
        return fail(install, N_("PC5 can't start resetting its Windows: %s."), strerror(errno));
    if (template_paths(install)) {
        rmdir(install->staging);
        return -1;
    }
    if (!(install->chunk = pc5_alloc(CHUNK))) {
        rmdir(install->staging);
        return fail(install, N_("Out of memory."));
    }
    /* Step 1's progress: the template's bytes and files (template_paths). */
    install->phase = PC5_INSTALL_PREFIX;
    return 0;
}

/* A reset's last step, its new Windows whole: its note written, what is the game's and the
 * player's moved into it (reset_move), and it put in the old one's place (reset_swap); the old
 * one is deleted after (tidying). moving is set once the note is there: from then on it is
 * finished, now or at the next start. */
static int reset_finish(Pc5Install *install)
{
    char path[PC5_PATH], game[PC5_PATH], old[PC5_PATH], note[PC5_ID + 2];

    snprintf(note, sizeof(note), "%s\n", install->id);
    if (pc5_format(path, sizeof(path), "%s/" PC5_RESET_NOTE, install->staging) || pc5_write_file(path, note, strlen(note)))
        return fail(install, N_("PC5 can't write its notes: %s."), strerror(errno));
    install->moving = 1;
    if (pc5_format(game, sizeof(game), "%s/prefixes/%s", install->root, install->id))
        return fail(install, N_("A path is too long."));
    if (reset_move(game, install->staging, install->error, sizeof(install->error)) ||
        reset_swap(install->root, install->id, old, sizeof(old), install->error, sizeof(install->error)))
        return -1;
    pc5_copy(install->staging, sizeof(install->staging), game);   /* the game's Windows now */
    /* The old Windows, all that is left of it the template's, goes. */
    if (!install->cleanup) install->cleanup = pc5_alloc(sizeof(Pc5Remove));
    if (install->cleanup) {
        memset(install->cleanup, 0, sizeof(*install->cleanup));
        if (!pc5_tree_delete_begin(install->cleanup, old)) install->tidying = 1;
    }
    return 0;
}

/* ---- kept saves, installed ------------------------------------------------------------------- */

/* 0 when the first n characters of a are b's, in any case (ASCII). */
static int prefix_ci(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (pc5_lower((unsigned char)a[i]) != pc5_lower((unsigned char)b[i]) || !a[i]) return 1;
    return 0;
}

/* What of the kept saves goes into the game's new Windows, made from the template: its users'
 * folders and ProgramData, PC5's options for it (pc5/controls.txt) and what it made in its own
 * folder (pc5-game/). Kept saves made before 2.4.4 have a whole Windows: the rest of it stays
 * out too. The kept user registry is added to the new one's (KEPT_REGISTRY). */
static int saves_keep(const char *relative, int folder)
{
    if (!strcmp(relative, "drive_c") || !strcmp(relative, "pc5")) return folder;
    if (!pc5_casecmp(relative, "drive_c/users") || !pc5_casecmp(relative, "drive_c/ProgramData") ||
        !strcmp(relative, "pc5-game") || !strcmp(relative, "pc5/controls.txt"))
        return 1;
    return !prefix_ci(relative, "drive_c/users/", 14) || !prefix_ci(relative, "drive_c/ProgramData/", 20) ||
           !strncmp(relative, "pc5-game/", 9);
}

/* The keys of a Wine registry file (its "[key] time" lines), lower case, NUL after each. */
static int registry_keys(const Pc5Buf *text, Pc5Buf *keys)
{
    const char *at = (const char *)text->data, *end = at + text->len;
    while (at < end) {
        const char *eol = memchr(at, '\n', (size_t)(end - at)), *close;
        size_t n = (size_t)((eol ? eol : end) - at);
        if (n > 2 && at[0] == '[' && (close = memchr(at, ']', n))) {
            for (const char *c = at + 1; c < close; c++) {
                char lower = (char)pc5_lower((unsigned char)*c);
                if (pc5_buf_put(keys, &lower, 1)) return -1;
            }
            if (pc5_buf_put(keys, "", 1)) return -1;
        }
        at = eol ? eol + 1 : end;
    }
    return 0;
}

static int registry_has(const Pc5Buf *keys, const char *key, size_t n)
{
    for (size_t at = 0; at < keys->len; at += strlen((const char *)keys->data + at) + 1) {
        const char *k = (const char *)keys->data + at;
        size_t i;
        if (strlen(k) != n) continue;
        for (i = 0; i < n && k[i] == (char)pc5_lower((unsigned char)key[i]); i++)
            ;
        if (i == n) return 1;
    }
    return 0;
}

/* The game's own keys of the kept user registry (from) added to the new Windows' (to): each key
 * the new one doesn't have, but for Wine's (Software\\Wine: its settings are the new Windows').
 * A key the new one has is the template's, and stays as it is. */
static int registry_merge(const char *from, const char *to)
{
    static const char wine[] = "software\\\\wine";
    Pc5Buf kept = { 0 }, fresh = { 0 }, keys = { 0 }, add = { 0 };
    int status = 0;

    if (pc5_read_file(from, &kept, 256u << 20)) return 0;   /* none kept: nothing to add */
    if (pc5_read_file(to, &fresh, 256u << 20) || registry_keys(&fresh, &keys)) status = -1;
    for (const char *at = (const char *)kept.data, *end = at + kept.len; !status && at < end;) {
        const char *eol = memchr(at, '\n', (size_t)(end - at)), *close, *next;
        size_t n = (size_t)((eol ? eol : end) - at);
        if (!(n > 2 && at[0] == '[' && (close = memchr(at, ']', n)))) {
            at = eol ? eol + 1 : end;
            continue;
        }
        /* The key's section: its line and the values after it, up to the next key. */
        for (next = eol ? eol + 1 : end; next < end && next[0] != '['; ) {
            const char *e = memchr(next, '\n', (size_t)(end - next));
            next = e ? e + 1 : end;
        }
        size_t key = (size_t)(close - at - 1);
        int is_wine = key >= sizeof(wine) - 1 && !prefix_ci(at + 1, wine, sizeof(wine) - 1) &&
                      (key == sizeof(wine) - 1 || at[sizeof(wine)] == '\\');
        if (!is_wine && !registry_has(&keys, at + 1, key) &&
            (pc5_buf_put(&add, "\n", 1) || pc5_buf_put(&add, at, (size_t)(next - at))))
            status = -1;
        at = next;
    }
    if (!status && add.len) {
        int fd = open(to, O_WRONLY | O_APPEND);
        status = fd < 0 || write(fd, add.data, add.len) != (ssize_t)add.len || fsync(fd) ? -1 : 0;
        if (fd >= 0 && close(fd)) status = -1;
    }
    pc5_buf_free(&kept);
    pc5_buf_free(&fresh);
    pc5_buf_free(&keys);
    pc5_buf_free(&add);
    return status;
}

int pc5_install_use_saves(Pc5Install *install, const char *path)
{
    /* A game played from its USB drive: what it made in its own folder would go onto the drive. */
    if (install->in_place) return fail(install, N_("Kept saves can't be put back for a game that plays from its USB drive."));
    Pc5Buf found = { 0 }, ordered = { 0 };
    const char *list = (const char *)install->template_list.data;
    size_t split = 0;
    int failed;
    char user[PC5_PATH];

    if (install->phase != PC5_INSTALL_PREFIX || install->at) return fail(install, N_("The install has begun already."));
    failed = walk_tree(path, &found, saves_keep);
    /* The template's Windows first (template_paths: folders and files, then the registry,
     * system.reg last), the kept files after its files, the kept user registry added to its
     * before system.reg. */
    while (split < install->template_list.len) {
        const char *line = list + split;
        size_t length = strlen(line);
        if (length > 4 && !strchr(line, '/') && !strcmp(line + length - 4, ".reg")) break;
        split += length + 1;
    }
    if (!failed && split && pc5_buf_put(&ordered, list, split)) failed = 1;
    for (size_t at = 0; !failed && at < found.len; at += strlen((char *)found.data + at) + 1) {
        const char *line = (const char *)found.data + at;
        char source[PC5_PATH];
        struct stat st;
        if (pc5_buf_put(&ordered, (char[]){ KEPT_FILE }, 1) || pc5_buf_put(&ordered, line, strlen(line) + 1)) failed = 1;
        if (line[strlen(line) - 1] == '/') continue;
        if (!pc5_join(source, sizeof(source), path, line) && !stat(source, &st)) install->bytes_total += (uint64_t)st.st_size;
        install->files_total++;
    }
    for (size_t at = split; !failed && at < install->template_list.len; at += strlen(list + at) + 1) {
        if (!strcmp(list + at, "system.reg") && !pc5_format(user, sizeof(user), "%s/user.reg", path) && pc5_exists(user) &&
            pc5_buf_put(&ordered, (char[]){ KEPT_REGISTRY, 'u', 's', 'e', 'r', '.', 'r', 'e', 'g', 0 }, 10))
            failed = 1;
        if (!failed && pc5_buf_put(&ordered, list + at, strlen(list + at) + 1)) failed = 1;
    }
    pc5_buf_free(&found);
    if (failed) {
        pc5_buf_free(&ordered);
        return fail(install, N_("PC5 can't read the kept saves."));
    }
    pc5_buf_free(&install->template_list);
    install->template_list = ordered;
    pc5_copy(install->kept, sizeof(install->kept), path);
    return 0;
}

Pc5InstallPhase pc5_install_step(Pc5Install *install, int budget_ms)
{
    uint64_t until = pc5_now_ms() + (uint64_t)(budget_ms > 0 ? budget_ms : 1);

    if (install->cancel && install->phase < PC5_INSTALL_FINISH) start_cleanup(install, 1);
    while (pc5_now_ms() < until) {
        switch (install->phase) {
        case PC5_INSTALL_PREFIX:
            if (install->at >= install->template_list.len && install->in_place) {
                /* Played from its USB drive: nothing to copy, its folder linked as it finishes. */
                install->at = 0;
                install->phase = PC5_INSTALL_FINISH;
                break;
            }
            if (install->at >= install->template_list.len && install->reset) {
                /* A reset: no game to copy, what it has is moved in as it finishes. */
                install->at = 0;
                install->phase = PC5_INSTALL_FINISH;
                return install->phase;   /* shown before the moves */
            }
            if (install->at >= install->template_list.len) {
                install->at = 0;
                /* Steps 2 and 3 count the game's bytes and files. */
                install->bytes_done = 0;
                install->bytes_total = install->info.bytes;
                install->files_done = 0;
                install->files_total = install->info.files;
                install->phase = PC5_INSTALL_LIST;
                break;
            }
            if (prefix_entry(install, (const char *)install->template_list.data + install->at)) {
                start_cleanup(install, 0);
                break;
            }
            install->at += strlen((const char *)install->template_list.data + install->at) + 1;
            break;
        case PC5_INSTALL_LIST: {
            char games[PC5_PATH];
            if (game_paths(install) || game_target(install, "", games, sizeof(games)) || pc5_mkdirs(games)) {
                if (!install->error[0]) fail(install, N_("PC5 can't make the game's folder: %s."), strerror(errno));
                start_cleanup(install, 0);
                break;
            }
            install->at = 0;
            install->file_index = 0;
            if (install->usb_dest[0]) {
                /* On a USB drive: noted first (pc5_recover_step), so a cut-short install puts a
                 * moved game back in its INSTALL folder, or deletes a part-made copy. */
                char marker[PC5_PATH], note[PC5_PATH * 2 + 8];
                if (pc5_format(marker, sizeof(marker), "%s/" USB_FILE, install->staging) ||
                    pc5_format(note, sizeof(note), "%s\n%s\n%d\n", install->usb_dest, install->source, install->usb_move) ||
                    pc5_write_file(marker, note, strlen(note))) {
                    fail(install, N_("PC5 can't write its notes: %s."), strerror(errno));
                    start_cleanup(install, 0);
                    break;
                }
                if (install->usb_move && !rmdir(games) && !rename(install->source, games)) {
                    install->usb_moved = 1;
                    install->bytes_done = install->bytes_total;
                    install->files_done = install->files_total;
                    install->phase = PC5_INSTALL_FINISH;
                    return install->phase;
                }
                if (install->usb_move && pc5_mkdirs(games)) {
                    fail(install, N_("PC5 can't make the game's folder on the USB drive: %s."), strerror(errno));
                    start_cleanup(install, 0);
                    break;
                }
                install->usb_move = 0;   /* not moved: copied */
                install->phase = PC5_INSTALL_COPY;
                return install->phase;
            }
            /* From the INSTALL folder on the same drive: the folder moved in its place, at once,
             * noted first, so a cut-short install puts it back (pc5_recover_step). */
            char marker[PC5_PATH], note[PC5_PATH * 2 + 4];
            if (install->take &&
                (pc5_format(marker, sizeof(marker), "%s/" TAKEN_FILE, install->staging) ||
                 pc5_format(note, sizeof(note), "%s\n%s\n", install->source, install->info.folder) ||
                 pc5_write_file(marker, note, strlen(note))))
                install->take = 0;
            if (install->take && !rmdir(games) && !rename(install->source, games)) {
                install->taken = 1;
                install->bytes_done = install->bytes_total;
                install->files_done = install->files_total;
                install->phase = PC5_INSTALL_FINISH;
                return install->phase;
            }
            if (install->take && !pc5_format(marker, sizeof(marker), "%s/" TAKEN_FILE, install->staging))
                unlink(marker);   /* not moved after all: nothing to put back */
            if (install->take && pc5_mkdirs(games)) {
                fail(install, N_("PC5 can't make the game's folder: %s."), strerror(errno));
                start_cleanup(install, 0);
                break;
            }
            install->take = 0;   /* not moved: copied, as from a USB drive */
            install->phase = PC5_INSTALL_COPY;
            return install->phase;   /* the listing may have taken a while: show it */
        }
        case PC5_INSTALL_COPY:
        case PC5_INSTALL_VERIFY: {
            int verify = install->phase == PC5_INSTALL_VERIFY;
            /* The copy's threads do the work (copy_reader, copy_writer): started, then only
             * waited for, up to the budget, and their progress taken. */
            if (!install->copier) {
                if (copier_start(install, verify)) start_cleanup(install, 0);
                return install->phase;
            }
            int state = copier_poll(install);
            if (!state) {
                copier_wait(install, until);
                state = copier_poll(install);
            }
            if (!state) return install->phase;
            copier_end(install);
            if (state < 0) {
                start_cleanup(install, 0);
                break;
            }
            close_files(install);
            if (verify || install->no_check) {
                install->phase = PC5_INSTALL_FINISH;
            } else {
                install->phase = PC5_INSTALL_VERIFY;
                install->at = 0;
                install->file_index = 0;
                install->bytes_done = 0;
                install->bytes_total = install->info.bytes;
                install->files_done = 0;
                return install->phase;   /* shown before the copy is read back */
            }
            break;
        }
        case PC5_INSTALL_FINISH:
            if (install->update) {
                int placed = update_finish_step(install, until);
                if (placed < 0) {
                    /* Not whole yet: deleted, the game unchanged. Whole: finished at the next start. */
                    if (!install->moving) start_cleanup(install, 0);
                    else install->phase = PC5_INSTALL_FAILED;
                } else if (placed) {
                    install->phase = install->tidying ? PC5_INSTALL_CLEANUP : PC5_INSTALL_DONE;
                }
                break;
            }
            if (install->reset) {
                if (reset_finish(install)) {
                    /* Before its note the new Windows is deleted, the game as it was; after it,
                     * the reset is finished at the next start. */
                    if (!install->moving) start_cleanup(install, 0);
                    else install->phase = PC5_INSTALL_FAILED;
                    break;
                }
                install->phase = install->tidying ? PC5_INSTALL_CLEANUP : PC5_INSTALL_DONE;
                break;
            }
            if (finish(install)) {
                /* Before the rename the folder is deleted; after it the game
                 * is in place and only its profile is missing. */
                if (strstr(install->staging, "/.installing-")) start_cleanup(install, 0);
                else install->phase = PC5_INSTALL_FAILED;
                break;
            }
            install->phase = install->tidying ? PC5_INSTALL_CLEANUP : PC5_INSTALL_DONE;
            if (!install->tidying) return install->phase;
            break;
        case PC5_INSTALL_CLEANUP:
            if (!install->cleanup || !pc5_remove_step(install->cleanup, (int)(until - pc5_now_ms()) + 1)) {
                /* Tidying after the game is in place: what is left is deleted at the next start. */
                if (install->tidying) {
                    install->phase = PC5_INSTALL_DONE;
                    return install->phase;
                }
                if (install->cleanup && install->cleanup->failed && !install->error[0])
                    pc5_copy(install->error, sizeof(install->error), install->cleanup->error);
                install->phase = install->cancelled ? PC5_INSTALL_CANCELLED : PC5_INSTALL_FAILED;
            }
            break;
        default:
            return install->phase;
        }
    }
    return install->phase;
}

void pc5_install_cancel(Pc5Install *install)
{
    install->cancel = 1;
}

void pc5_install_end(Pc5Install *install)
{
    copier_end(install);   /* before the pieces' memory goes */
    close_files(install);
    pc5_buf_free(&install->template_list);
    pc5_buf_free(&install->list);
    pc5_free(install->hashes);
    pc5_free(install->chunk);
    if (install->cleanup) {
        pc5_remove_end(install->cleanup);
        pc5_free(install->cleanup);
    }
    pc5_image_free(&install->cover);
    install->hashes = NULL;
    install->chunk = NULL;
    install->cleanup = NULL;
}

/* ---- programs offered at Play ----------------------------------------------------------- */
int pc5_programs_load(const char *root, const char *id, Pc5Offered *out, int max)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    int count = 0;

    if (pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/programs.txt", root, id) || !pc5_is_file(path) ||
        pc5_read_file(path, &text, 65536) || pc5_buf_terminate(&text)) {
        pc5_buf_free(&text);
        return 0;
    }
    /* "<bits> <api> <path>" a line */
    for (char *line = (char *)text.data, *next; line && *line && count < max; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        int bits = 0, api = 0, at = 0;
        if (sscanf(line, "%d %d %n", &bits, &api, &at) < 2 || !at || !line[at] || api < 0 || api > PC5_API_D3D12) continue;
        out[count].bits = bits == 64 ? 64 : 32;
        out[count].api = (Pc5Api)api;
        pc5_copy(out[count].exe, sizeof(out[count].exe), line + at);
        count++;
    }
    pc5_buf_free(&text);
    return count;
}

int pc5_programs_toggle(const char *root, const char *id, const Pc5Offered *program)
{
    Pc5Offered list[PC5_OFFERED];
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    int count = pc5_programs_load(root, id, list, PC5_OFFERED), found = -1, status = 0;

    for (int i = 0; i < count; i++)
        if (!strcmp(list[i].exe, program->exe)) found = i;
    if (found >= 0) {
        memmove(&list[found], &list[found + 1], sizeof(list[0]) * (size_t)(count - found - 1));
        count--;
    } else {
        if (count == PC5_OFFERED) memmove(&list[0], &list[1], sizeof(list[0]) * (PC5_OFFERED - 1)), count--;
        list[count++] = *program;
    }
    for (int i = 0; i < count && !status; i++)
        status = pc5_buf_printf(&text, "%d %d %s\n", list[i].bits, (int)list[i].api, list[i].exe);
    if (!status && (pc5_format(path, sizeof(path), "%s/prefixes/%s/pc5/programs.txt", root, id) ||
                    pc5_write_file(path, text.data ? (const char *)text.data : "", text.len)))
        status = -1;
    pc5_buf_free(&text);
    return status ? -1 : found < 0;
}

/* ---- the player's own pictures, and cleaning up ----------------------------------------- */

static const char *const own_picture_dirs[] = { "covers", "backgrounds", "loading" };
enum { OWN_NAMES = 5 };
typedef struct OwnNames {
    char id[PC5_ID];
    char n[OWN_NAMES][PC5_NAME];
} OwnNames;

static void put_name(OwnNames *names, int *count, const char *name)
{
    const char *slash = name ? strrchr(name, '/') : NULL;
    if (slash) name = slash + 1;
    if (name && name[0] && *count < OWN_NAMES) pc5_copy(names->n[(*count)++], PC5_NAME, name);
}

/* The names a game's own pictures go by (pc5_cover_own's): its folder's (on the console and on
 * its USB drive), its name, its id and its prefix. */
static void own_names(const char *root, const Pc5Game *game, OwnNames *names)
{
    Pc5Info info;
    int count = 0;

    memset(names, 0, sizeof(*names));
    pc5_copy(names->id, sizeof(names->id), game->id);
    if (!pc5_info_read(root, game->id, &info)) {
        put_name(names, &count, info.folder);
        put_name(names, &count, info.usb);
    }
    put_name(names, &count, game->title);
    put_name(names, &count, game->id);
    put_name(names, &count, game->prefix);
}

/* An image's name without its kind (.jpg, .jpeg, .png, any case) in base; -1 when it isn't one,
 * or is hidden. */
static int picture_base(const char *file, char *base, size_t size)
{
    const char *dot = strrchr(file, '.');
    if (!dot || dot == file || file[0] == '.' ||
        (pc5_casecmp(dot, ".jpg") && pc5_casecmp(dot, ".jpeg") && pc5_casecmp(dot, ".png")) ||
        (size_t)(dot - file) >= size)
        return -1;
    memcpy(base, file, (size_t)(dot - file));
    base[dot - file] = 0;
    return 0;
}

static int names_have(const OwnNames *names, const char *base)
{
    for (int i = 0; i < OWN_NAMES; i++)
        if (names->n[i][0] && !pc5_casecmp(names->n[i], base)) return 1;
    return 0;
}

/* Every game's names in library but the one with skip_id (NULL: none); NULL when out of memory
 * (count 0 for an empty library). */
static OwnNames *library_names(const char *root, const Pc5Library *library, const char *skip_id, int *count)
{
    OwnNames *all = pc5_alloc(sizeof(*all) * (size_t)(library && library->count > 0 ? library->count : 1));
    *count = 0;
    if (!all) return NULL;
    for (int i = 0; library && i < library->count; i++)
        if (!skip_id || strcmp(library->games[i].id, skip_id)) own_names(root, &library->games[i], &all[(*count)++]);
    return all;
}

static int any_names_have(const OwnNames *all, int count, const char *base)
{
    for (int i = 0; i < count; i++)
        if (names_have(&all[i], base)) return 1;
    return 0;
}

/* The game's own pictures (names) that no other game (others) goes by deleted; how many. */
static int own_delete(const char *root, const OwnNames *names, const OwnNames *others, int other_count)
{
    int deleted = 0;
    for (size_t d = 0; d < sizeof(own_picture_dirs) / sizeof(own_picture_dirs[0]); d++) {
        char dir[PC5_PATH], path[PC5_PATH], base[PC5_PATH];
        struct dirent *entry;
        struct stat st;
        DIR *folder;
        Pc5Buf doomed = { 0 };
        if (pc5_format(dir, sizeof(dir), "%s/%s", root, own_picture_dirs[d]) || !(folder = opendir(dir))) continue;
        while ((entry = readdir(folder))) {
            if (picture_base(entry->d_name, base, sizeof(base)) || !names_have(names, base) ||
                any_names_have(others, other_count, base) || (d == 2 && !pc5_casecmp(base, "loading")))
                continue;
            if (pc5_buf_put(&doomed, entry->d_name, strlen(entry->d_name) + 1)) break;
        }
        closedir(folder);
        for (size_t i = 0; i < doomed.len; i += strlen((char *)doomed.data + i) + 1)
            if (!pc5_join(path, sizeof(path), dir, (char *)doomed.data + i) && !lstat(path, &st) && S_ISREG(st.st_mode) &&
                !unlink(path))
                deleted++;
        pc5_buf_free(&doomed);
    }
    return deleted;
}

int pc5_own_pictures_delete(const char *root, const Pc5Game *game, const Pc5Library *library)
{
    OwnNames names;
    int count, deleted;
    OwnNames *others = library_names(root, library, game->id, &count);
    if (!others) return 0;
    own_names(root, game, &names);
    deleted = own_delete(root, &names, others, count);
    pc5_free(others);
    return deleted;
}

int pc5_remove_begin(Pc5Remove *remove, const char *root, const Pc5Game *game, const Pc5Library *library)
{
    /* Its names before its notes go with it; its pictures only once it is uninstalled. */
    OwnNames names;
    int count;
    OwnNames *others = library_names(root, library, game->id, &count);
    own_names(root, game, &names);
    int rc = remove_begin(remove, root, game, library);
    if (!rc && others) own_delete(root, &names, others, count);
    pc5_free(others);
    return rc;
}


enum { CLEANUP_LOOK = 200000 };   /* entries looked at for sizes, at most */

/* The bytes of what path holds (path itself when it is a file), links not followed. */
static uint64_t tree_bytes(const char *path, int depth, int *budget)
{
    struct stat st;
    uint64_t bytes = 0;
    if (*budget <= 0 || lstat(path, &st)) return 0;
    (*budget)--;
    if (!S_ISDIR(st.st_mode)) return S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
    if (depth <= 0) return 0;
    DIR *dir = opendir(path);
    struct dirent *entry;
    char child[PC5_PATH];
    if (!dir) return 0;
    while ((entry = readdir(dir)) && *budget > 0)
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") && !pc5_join(child, sizeof(child), path, entry->d_name))
            bytes += tree_bytes(child, depth - 1, budget);
    closedir(dir);
    return bytes;
}

/* What is in the Temp folder at relative in base (any case), the folder itself a real one, not
 * a link, added to cleanup; the bytes added. */
static uint64_t add_temp(Pc5Cleanup *cleanup, const char *base, const char *relative, int *budget, int *failed)
{
    char dir[PC5_PATH], child[PC5_PATH];
    struct stat st;
    struct dirent *entry;
    DIR *folder;
    uint64_t bytes = 0;

    if (resolve_ci(base, relative, dir, sizeof(dir)) || lstat(dir, &st) || !S_ISDIR(st.st_mode) || !(folder = opendir(dir)))
        return 0;
    while ((entry = readdir(folder))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..") || pc5_join(child, sizeof(child), dir, entry->d_name))
            continue;
        if (pc5_buf_put(&cleanup->paths, child, strlen(child) + 1)) { *failed = 1; break; }
        bytes += tree_bytes(child, 32, budget);
    }
    closedir(folder);
    return bytes;
}

int pc5_cleanup_scan(const char *root, const Pc5Library *library, Pc5Cleanup *cleanup)
{
    int budget = CLEANUP_LOOK, failed = 0, count = 0;
    OwnNames *all = NULL;

    memset(cleanup, 0, sizeof(*cleanup));
    /* Each installed game's Windows once (games can share one), never one being worked on. */
    for (int i = 0; library && i < library->count && !failed; i++) {
        const char *prefix = library->games[i].prefix;
        char drive[PC5_PATH], users[PC5_PATH], user[PC5_PATH];
        int seen = 0;
        uint64_t bytes = 0;
        for (int j = 0; j < i; j++) seen |= !strcmp(library->games[j].prefix, prefix);
        if (seen || !prefix[0] || prefix[0] == '.' || strchr(prefix, '/') ||
            pc5_format(drive, sizeof(drive), "%s/prefixes/%s/drive_c", root, prefix) || !pc5_is_dir(drive))
            continue;
        bytes += add_temp(cleanup, drive, "windows/temp", &budget, &failed);
        if (!resolve_ci(drive, "users", users, sizeof(users))) {
            DIR *dir = opendir(users);
            struct dirent *entry;
            struct stat st;
            while (dir && !failed && (entry = readdir(dir))) {
                if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..") ||
                    pc5_join(user, sizeof(user), users, entry->d_name) || lstat(user, &st) || !S_ISDIR(st.st_mode))
                    continue;
                bytes += add_temp(cleanup, user, "Temp", &budget, &failed);
                bytes += add_temp(cleanup, user, "AppData/Local/Temp", &budget, &failed);
            }
            if (dir) closedir(dir);
        }
        if (bytes) cleanup->temp_games++;
        cleanup->temp_bytes += bytes;
    }
    /* The player's own pictures that no installed game goes by, nor one whose saves are kept. */
    if (!failed && !(all = library_names(root, library, NULL, &count))) failed = 1;
    if (!failed) {
        enum { KEPT = 256 };
        Pc5Saves *saves = pc5_alloc(sizeof(*saves) * KEPT);
        OwnNames *more = saves ? pc5_realloc(all, sizeof(*all) * (size_t)(count + KEPT)) : NULL;
        if (!saves || !more) failed = 1;
        else all = more;
        int kept = failed ? 0 : pc5_saves_list(root, saves, KEPT);
        for (int i = 0; i < kept; i++) {
            OwnNames *names = &all[count++];
            int n = 0;
            memset(names, 0, sizeof(*names));
            put_name(names, &n, saves[i].name);
            put_name(names, &n, saves[i].title);
            put_name(names, &n, saves[i].folder);
        }
        pc5_free(saves);
    }
    for (size_t d = 0; !failed && d < sizeof(own_picture_dirs) / sizeof(own_picture_dirs[0]); d++) {
        char dir[PC5_PATH], path[PC5_PATH], base[PC5_PATH];
        struct dirent *entry;
        struct stat st;
        DIR *folder;
        if (pc5_format(dir, sizeof(dir), "%s/%s", root, own_picture_dirs[d]) || !(folder = opendir(dir))) continue;
        while (!failed && (entry = readdir(folder))) {
            if (picture_base(entry->d_name, base, sizeof(base)) || (d == 2 && !pc5_casecmp(base, "loading")) ||
                any_names_have(all, count, base) || pc5_join(path, sizeof(path), dir, entry->d_name) || lstat(path, &st) ||
                !S_ISREG(st.st_mode))
                continue;
            if (pc5_buf_put(&cleanup->paths, path, strlen(path) + 1)) { failed = 1; break; }
            cleanup->pictures++;
            cleanup->picture_bytes += (uint64_t)st.st_size;
            /* The first few by name for the question, then "…". */
            char *names = cleanup->picture_names;
            size_t used = strlen(names), length = strlen(entry->d_name), room = sizeof(cleanup->picture_names);
            static const char more[] = ", \xe2\x80\xa6";
            if (strstr(names, more)) continue;
            if (used + 2 + length + sizeof(more) <= room) {
                if (used) memcpy(names + used, ", ", 2), used += 2;
                memcpy(names + used, entry->d_name, length + 1);
            } else if (used + sizeof(more) <= room) {
                memcpy(names + used, more, sizeof(more));
            }
        }
        closedir(folder);
    }
    pc5_free(all);
    cleanup->bytes = cleanup->temp_bytes + cleanup->picture_bytes;
    if (failed) {
        pc5_cleanup_end(cleanup);
        return -1;
    }
    return 0;
}

int pc5_cleanup_step(Pc5Cleanup *cleanup, int budget_ms)
{
    uint64_t until = pc5_now_ms() + (uint64_t)(budget_ms > 0 ? budget_ms : 1);
    do {
        if (cleanup->remove.top > 0 && !cleanup->remove.failed) {
            pc5_remove_step(&cleanup->remove, (int)(until > pc5_now_ms() ? until - pc5_now_ms() : 1));
            continue;
        }
        if (cleanup->remove.failed) {
            cleanup->failed++;
            cleanup->remove.failed = 0;
            cleanup->remove.top = 0;
        }
        if (cleanup->at >= cleanup->paths.len) return 0;
        const char *path = (const char *)cleanup->paths.data + cleanup->at;
        cleanup->at += strlen(path) + 1;
        if (pc5_tree_delete_begin(&cleanup->remove, path)) cleanup->failed++;
    } while (pc5_now_ms() < until);
    return cleanup->at < cleanup->paths.len || cleanup->remove.top > 0;
}

void pc5_cleanup_end(Pc5Cleanup *cleanup)
{
    pc5_buf_free(&cleanup->paths);
    pc5_remove_end(&cleanup->remove);
    cleanup->at = 0;
}
