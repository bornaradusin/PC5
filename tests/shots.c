/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Screenshots of PC5's screens, drawn by its own code on the host, with
 * made-up games (tests/make-sample-covers.py) and no network.
 *
 *   shots OUT_DIR WORK_DIR COVERS PROGRAMS FONTS
 *
 * Writes OUT_DIR/<name>.ppm for each screen. PC5_SHOTS_LANG=<code> (de, ja, pt-BR: pc5_i18n.h)
 * draws them in that language, as a console set to it shows them: the .po files in lang/ beside
 * FONTS, and for Chinese, Japanese and Korean their fonts-<code>.bin there. */
#include "pc5.h"
#include "pc5_image.h"
#include "pc5_library.h"
#include "pc5_ui.h"
#include "pc5_game.h"
#include "pc5_backgrounds.h"
#include "pc5_i18n.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *out_dir, *work, *covers, *programs, *fonts;
static char titles[64][PC5_NAME];
static int title_count;
static uint64_t now = 5000;
static Pc5Canvas canvas;

static void fmt(char *out, size_t size, const char *format, ...) __attribute__((format(printf, 3, 4)));
static void fmt(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(out, size, format, args);
    va_end(args);
}

static void put(const char *file, const char *text)
{
    char dir[PC5_PATH];
    pc5_copy(dir, sizeof(dir), file);
    *strrchr(dir, '/') = 0;
    pc5_mkdirs(dir);
    pc5_write_file(file, text, strlen(text));
}

static void save(const char *name)
{
    char file[PC5_PATH];
    FILE *f;
    fmt(file, sizeof(file), "%s/%s.ppm", out_dir, name);
    if (!(f = fopen(file, "wb"))) exit(2);
    fprintf(f, "P6\n%d %d\n255\n", canvas.w + 2 * canvas.side, canvas.h);
    for (int i = 0; i < (canvas.w + 2 * canvas.side) * canvas.h; i++) {   /* with an ultrawide screen's sides */
        uint32_t p = canvas.px[i - canvas.side];
        unsigned char rgb[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("shots: %s\n", name);
}

static int library_api = -1;   /* every game's API, or -1 for the usual mix */

/* A library of count made-up games, as PC5 would have installed them. */
static void make_library(const char *root, int count, int with_covers)
{
    char command[PC5_PATH * 2];
    fmt(command, sizeof(command), "rm -rf '%s'", root);
    if (system(command)) exit(2);
    for (int i = 0; i < count; i++) {
        static const int bits[] = { 64, 64, 32, 64, 32 };
        static const Pc5Api apis[] = { PC5_API_D3D11, PC5_API_D3D12, PC5_API_D3D9, PC5_API_VULKAN, PC5_API_OPENGL };
        Pc5Info info = { 0 };
        char id[PC5_ID], file[PC5_PATH], text[4096];
        int n = 0;
        pc5_copy(info.title, sizeof(info.title), titles[i % title_count]);
        pc5_copy(info.folder, sizeof(info.folder), info.title);
        fmt(info.exe, sizeof(info.exe), "Game.exe");
        info.bits = bits[i % 5];
        info.api = library_api >= 0 ? (Pc5Api)library_api : apis[i % 5];
        info.bytes = (uint64_t)(3 + (i * 7) % 60) * 1024 * 1024 * 1024 + (uint64_t)i * 77777777u;
        info.files = 1000 + (uint32_t)i * 37;
        for (const char *p = info.title; *p; p++)
            if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) id[n++] = (char)pc5_lower(*p);
        fmt(id + n, sizeof(id) - (size_t)n, "%d", i);
        fmt(file, sizeof(file), "%s/prefixes/%s/system.reg", root, id);
        put(file, "x");
        pc5_info_text(&info, text, sizeof(text));
        fmt(file, sizeof(file), "%s/prefixes/%s/pc5/info.txt", root, id);
        put(file, text);
        pc5_profile_text_at(id, &info, "", NULL, NULL, NULL, text, sizeof(text));
        fmt(file, sizeof(file), "%s/profiles/%s.profile", root, id);
        put(file, text);
        if (with_covers) {
            Pc5Buf png = { 0 };
            Pc5Image picture, cover;
            fmt(file, sizeof(file), "%s/cover-%02d.png", covers, i % title_count);
            pc5_read_file(file, &png, 1 << 24);
            pc5_image_decode(png.data, png.len, &picture);
            pc5_cover_compose(&picture, &cover);
            fmt(file, sizeof(file), "%s/prefixes/%s/pc5/cover.bin", root, id);
            pc5_cover_save(file, &cover, pc5_image_tint(&cover));
            pc5_image_free(&picture);
            pc5_image_free(&cover);
            pc5_buf_free(&png);
        }
    }
}

static void fake_clock(void *context, char *out, size_t size) { (void)context; pc5_copy(out, size, "14:32"); }
static void fake_play(void *context, const char *id) { (void)context; (void)id; }
/* The console's keyboard: "Neon Drift" typed at once. */
static int keyboard_open(void *context, const char *title, const char *text) { (void)context; (void)title; (void)text; return 0; }
static int keyboard_state(void *context) { (void)context; return 2; }
static int keyboard_close(void *context, char *out, size_t size) { (void)context; pc5_copy(out, size, "Neon Drift"); return 1; }
static int offline(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    (void)context; (void)url; (void)out; (void)max; (void)status;
    return -1;
}

/* Answers like the cover sources, from the sample pictures. */
static int sample_net(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    char file[PC5_PATH];
    (void)context;
    *status = 200;
    out->len = 0;
    if (strstr(url, "Game-compatibility.md"))
        return pc5_buf_puts(out,
            "| Game | How it runs | PC5 | Store and version | Controller | Settings that helped | Notes | Report or issue |\n"
            "| --- | --- | --- | --- | --- | --- | --- | --- |\n"
            "| Neon Drift | Works perfectly | 2.2.2 | Sample report (rendering fixture) | Xbox controller | Default settings (sample) | Rendering fixture only | Sample author |\n"
            "| Iron Tide | Playable with issues | 2.2.2 | Sample report (rendering fixture) | Keyboard and mouse | Sample settings | Rendering fixture only | Sample author |\n");
    if (strstr(url, "storesearch"))
        return pc5_buf_puts(out, "{\"total\":1,\"items\":[{\"type\":\"app\",\"name\":\"Neon Drift\",\"id\":901001}]}");
    if (strstr(url, "catalog.gog.com"))
        return pc5_buf_puts(out, "{\"products\":[{\"title\":\"Neon Drift\",\"coverVertical\":\"https://images.gog-statics.com/x.jpg\"}]}");
    if (strstr(url, "api.github.com"))
        return pc5_buf_puts(out, "{\"tag_name\":\"v1.1.0\",\"name\":\"PC5 1.1.0\","
                                 "\"html_url\":\"https://github.com/bornaradusin/PC5/releases/tag/v1.1.0\"}");
    if (strstr(url, "IStoreBrowseService"))   /* the asset list: its library hero, the background */
        return pc5_buf_puts(out, "{\"response\":{\"store_items\":[{\"id\":901001,\"success\":1,\"appid\":901001,"
                                 "\"assets\":{\"asset_url_format\":\"steam\\/apps\\/901001\\/${FILENAME}\","
                                 "\"library_hero\":\"library_hero.jpg\"}}]}}");
    if (strstr(url, "steam/apps/901001/library_hero.jpg")) fmt(file, sizeof(file), "%s/wide.png", covers);
    else if (strstr(url, "steam/apps/901001/library_600x900_2x.jpg")) fmt(file, sizeof(file), "%s/cover-00.png", covers);
    else if (strstr(url, "gog-statics")) fmt(file, sizeof(file), "%s/box.jpg", covers);
    else { *status = 404; return 0; }
    return pc5_read_file(file, out, max) ? -1 : 0;
}

static void step(Pc5Ui *ui, uint32_t pressed, int count)
{
    if (!strcmp(pc5_i18n_code(), "ar")) {
        uint32_t old = pressed;
        pressed &= ~(uint32_t)(PC5_KEY_LEFT | PC5_KEY_RIGHT | PC5_KEY_L1 | PC5_KEY_R1);
        pressed |= (old & PC5_KEY_LEFT ? PC5_KEY_RIGHT : 0) | (old & PC5_KEY_RIGHT ? PC5_KEY_LEFT : 0) |
                   (old & PC5_KEY_L1 ? PC5_KEY_R1 : 0) | (old & PC5_KEY_R1 ? PC5_KEY_L1 : 0);
    }
    for (int i = 0; i < count; i++) {
        Pc5Input input = { pressed, i == 0 ? pressed : 0 };
        now += 16;
        pc5_ui_update(ui, &input, now);
        pc5_ui_draw(ui, &canvas);
    }
}

static void settle(Pc5Ui *ui) { step(ui, 0, 90); }

static void until(Pc5Ui *ui, const char *screen)
{
    for (int i = 0; i < 50000 && strcmp(pc5_ui_screen(ui), screen); i++) step(ui, 0, 1);
}

static int boot_shot;   /* the next open_ui shows PC5 opening and saves it */

static Pc5Ui *open_ui(const char *root, int network)
{
    static const char *roots[3];
    static char usb[PC5_PATH], usb2[PC5_PATH], template_prefix[PC5_PATH], tiles[PC5_PATH], tile_template[PC5_PATH];
    static Pc5Platform platform;
    char file[PC5_PATH];
    Pc5UiConfig config;

    fmt(usb, sizeof(usb), "%s/usb0", work);
    fmt(usb2, sizeof(usb2), "%s/usb1", work);   /* a second drive, where a test makes it */
    roots[0] = usb;
    roots[1] = usb2;
    fmt(template_prefix, sizeof(template_prefix), "%s/app0/pc5/prefix", work);
    /* The home screen tiles' folder, and the tile's program as the app has it */
    fmt(tiles, sizeof(tiles), "%s/data/homebrew", work);
    fmt(tile_template, sizeof(tile_template), "%s/app0/pc5/forwarder/sce_module", work);
    pc5_mkdirs(tile_template);
    fmt(file, sizeof(file), "%s/libc.prx", tile_template);
    pc5_write_file(file, "libc", 4);
    fmt(tile_template, sizeof(tile_template), "%s/app0/pc5/forwarder", work);
    fmt(file, sizeof(file), "%s/eboot.bin", tile_template);
    pc5_write_file(file, "eboot", 5);
    platform = (Pc5Platform){ NULL, { NULL, network ? sample_net : offline, NULL, NULL, NULL }, fake_clock, fake_play, NULL, NULL, NULL, 0, NULL,
                              NULL, keyboard_open, keyboard_state, keyboard_close, NULL, NULL };
    config = (Pc5UiConfig){ root, template_prefix, fonts, roots, tiles, tile_template, NULL, NULL, NULL, NULL, 0, 0, boot_shot,
                            getenv("PC5_SHOTS_LANG") };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    if (boot_shot) {
        step(ui, 0, 56);   /* about 0.9 s in */
        save("00-boot");
        boot_shot = 0;
    }
    until(ui, "library");
    settle(ui);
    return ui;
}

/* The console's clock, for the logs PC5 files when it opens. */
static int64_t shot_time(void *context, int *offset_s)
{
    (void)context;
    if (offset_s) *offset_s = 0;
    return 1793000000;
}

/* PC5 opening after a game crashed: its message, then Report on GitHub. */
static void crash_shots(const char *root)
{
    static const char *roots[2];
    static char usb[PC5_PATH], template_prefix[PC5_PATH];
    char file[PC5_PATH], text[2048];
    Pc5Library library;
    Pc5Platform platform = { NULL, { NULL, offline, NULL, NULL, NULL }, fake_clock, fake_play, NULL, NULL, shot_time, 0, NULL, NULL,
                             NULL, NULL, NULL, NULL, NULL };

    make_library(root, 3, 1);
    pc5_library_load(root, &library);
    if (!library.count) return;
    fmt(file, sizeof(file), "%s/logs/next.txt", root);
    put(file, "2\n");
    fmt(text, sizeof(text), "PW_REPORT/1 build=abc profile=%s cycle=1 pid=9 time=1792999000\n"
        "REC seq=1 t=1.0 PW_WINE64 ntdll=/app0/ntdll.prx prefix=/data/prospero-win/prefixes/%s exe=C:\\Games\\%s\\Game.exe\n"
        "REC seq=2 t=1.1 PC5 system firmware=12.40 data_free=250.0GB version=" PC5_VERSION "\n"
        "REC seq=3 t=60.0 WINE wine: Unhandled page fault on read access to 0000000000000000 at address 000000014001D11A "
        "(thread 0024), handed to the program's own crash handler\n", library.games[0].id, library.games[0].id,
        library.games[0].title);
    fmt(file, sizeof(file), "%s/logs/session-0.log", root);
    put(file, text);
    fmt(usb, sizeof(usb), "%s/usb0", work);
    roots[0] = usb;
    fmt(template_prefix, sizeof(template_prefix), "%s/app0/pc5/prefix", work);
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0,
                           getenv("PC5_SHOTS_LANG") };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until(ui, "message");
    settle(ui);
    save("17-issue-crashed");
    step(ui, PC5_KEY_TRIANGLE, 1);
    settle(ui);
    save("17b-report-on-github");
    pc5_ui_destroy(ui);
}

/* Settings that worked for others: the game compatibility list's row for a game with PC5's settings
 * line, on the game's Graphics page, its question, and the same asked once at Play. */
/* A game that draws as ordinary Windows programs do: its Graphics mode, Auto (OpenGL ready)
 * or Windows only. */
static void windows_only_shots(const char *root)
{
    library_api = PC5_API_GDI;
    make_library(root, 1, 1);
    library_api = -1;
    Pc5Ui *ui = open_ui(root, 0);
    step(ui, PC5_KEY_TRIANGLE, 1);
    settle(ui);
    for (int i = 0; i < 4; i++) step(ui, PC5_KEY_DOWN, 1);   /* Controller, Create button, Mouse pointer, Graphics */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15y-game-menu-graphics-windows");
    step(ui, PC5_KEY_SQUARE, 1);           /* what each choice is */
    settle(ui);
    save("15ya-graphics-mode-windows-about");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* the Graphics mode window */
    settle(ui);
    save("15yb-graphics-mode-windows");
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Windows only */
    settle(ui);
    save("15yc-graphics-windows-only");
    pc5_ui_destroy(ui);
}

static void known_shots(const char *root)
{
    char file[PC5_PATH], text[2048];
    Pc5Library library;

    make_library(root, 3, 1);
    pc5_library_load(root, &library);
    if (!library.count) return;
    fmt(text, sizeof(text),
        "| Game | How it runs | PC5 | Store and version | Controller | Settings that helped | Notes | Report or issue |\n"
        "| --- | --- | --- | --- | --- | --- | --- | --- |\n"
        "| %s | Works perfectly | 2.2.9 | Steam | DualSense | 64-bit, draws with DirectX 11; Graphics mode WineD3D on Vulkan; "
        "Controller DualSense; Frame generation off; Memory Auto; CPU sharing on | Sample | "
        "[#1](https://github.com/bornaradusin/PC5/discussions/1) by Sample |\n", library.games[0].title);
    fmt(file, sizeof(file), "%s/compatibility.md", root);
    put(file, text);
    Pc5Ui *ui = open_ui(root, 0);
    step(ui, PC5_KEY_TRIANGLE, 1);
    settle(ui);
    for (int i = 0; i < 4; i++) step(ui, PC5_KEY_DOWN, 1);   /* Controller, Create button, Mouse pointer, Graphics */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15v-game-menu-known-settings");
    step(ui, PC5_KEY_SQUARE, 1);           /* what it is */
    settle(ui);
    save("15w-known-settings-about");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15x-known-settings-confirm");
    step(ui, PC5_KEY_BACK, 1);             /* Not now */
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_BACK, 1);
    settle(ui);
    /* At Play, asked once: the marker Not now wrote is taken away so it is asked again. */
    fmt(file, sizeof(file), "%s/prefixes/%s/pc5/known-settings.txt", root, library.games[0].id);
    unlink(file);
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15y-known-settings-at-play");
    pc5_ui_destroy(ui);
}

/* The PIN pad: each digit of pin pressed, from its top left (keys 0-8 the digits 1-9, 10 the 0). */
static void pin_type(Pc5Ui *ui, const char *pin)
{
    for (const char *d = pin; *d; d++) {
        int key = *d == '0' ? 10 : *d - '1';
        for (int i = 0; i < 3; i++) step(ui, PC5_KEY_UP, 1);
        for (int i = 0; i < 2; i++) step(ui, PC5_KEY_LEFT, 1);
        for (int i = 0; i < key / 3; i++) step(ui, PC5_KEY_DOWN, 1);
        for (int i = 0; i < key % 3; i++) step(ui, PC5_KEY_RIGHT, 1);
        step(ui, PC5_KEY_ACCEPT, 1);
    }
}

/* Settings › Parental control: its row, a new PIN half typed, the games to lock, the PIN asked
 * again (a wrong one), a locked game at Play, and the wait after wrong PINs. */
static void parental_shots(const char *root)
{
    make_library(root, 6, 1);
    Pc5Ui *ui = open_ui(root, 0);
    step(ui, PC5_KEY_OPTIONS, 1);
    for (int i = 0; i < 6; i++) step(ui, PC5_KEY_DOWN, 1);   /* past Network */
    settle(ui);
    save("07p-settings-parental-control");
    step(ui, PC5_KEY_ACCEPT, 1);
    pin_type(ui, "13");
    settle(ui);
    save("07p1-parental-pin-setup");
    pin_type(ui, "57");
    settle(ui);
    save("07p2-parental-pin-again");
    pin_type(ui, "1357");
    step(ui, PC5_KEY_ACCEPT, 1);           /* the first game locked */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* and the third */
    settle(ui);
    save("07p3-parental-games");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* opened again: the PIN */
    pin_type(ui, "2468");
    settle(ui);
    save("07p4-parental-pin-wrong");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_OPTIONS, 1);          /* the library, on the first game */
    settle(ui);
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("07p5-parental-locked-game");
    pin_type(ui, "2468");
    pin_type(ui, "2468");
    settle(ui);
    save("07p6-parental-pin-wait");
    pc5_ui_destroy(ui);
}

/* Settings › Network › My reports: a report with the owner's reply, read on the console, and the
 * settings it suggests (the replies as PC5 keeps them, pc5_replies_save: no network here). */
static void reply_shots(const char *root)
{
    Pc5Library library;
    char file[PC5_PATH], text[2048];
    make_library(root, 3, 1);
    pc5_library_load(root, &library);
    if (!library.count) return;
    fmt(file, sizeof(file), "%s/pc5/github-issues.txt", root);
    fmt(text, sizeof(text), "1040\t0\t0\t0\t1\t0\t5\tgog-2\tAn older game\t\t-\t0\n"
        "1068\t1\t1\t0\t0\t1\t3\tsteam-1|abc\t%s: crashes or closes (reported in PC5)\t\t%s\t0\n",
        library.games[0].title, library.games[0].id);
    put(file, text);
    fmt(file, sizeof(file), "%s/pc5/github-replies/1068.txt", root);
    put(file, "3\t2\t0\t1\t1798000000\t-\tgraphics_api=wine; direct_system_calls=on; cpu_cores=6\n"
              "PC5's developer \xc2\xb7 2026-12-26\nThanks for the report! Two things to try:\n"
              "1. Set Graphics mode to Compatibility and Direct system calls On (Triangle sets both for you).\n"
              "2. Play it until it crashes, then send the log from here.\n\n"
              "\xe2\x80\xa2 The log shows a crash in d3d11.dll right after the intro movie.\n"
              "\xe2\x80\xa2 More on the settings: Settings (https://github.com/bornaradusin/PC5/wiki/Settings)\n\n"
              "PC5's issue bot \xc2\xb7 2026-12-25\nThis report needs the game's log to find the cause.");
    Pc5Ui *ui = open_ui(root, 0);
    step(ui, PC5_KEY_OPTIONS, 1);
    for (int i = 0; i < 5; i++) step(ui, PC5_KEY_DOWN, 1);   /* Network */
    step(ui, PC5_KEY_ACCEPT, 1);
    for (int i = 0; i < 6; i++) step(ui, PC5_KEY_DOWN, 1);   /* My reports */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("07n-my-reports");
    step(ui, PC5_KEY_ACCEPT, 1);           /* the reply */
    settle(ui);
    save("07n1-my-report-reply");
    step(ui, PC5_KEY_TRIANGLE, 1);         /* Try the suggested settings */
    settle(ui);
    save("07n2-my-report-try-settings");
    pc5_ui_destroy(ui);
}

/* PC5 opening after a game closed soon after starting, for a reason its log shows. */
static void early_shots(const char *root)
{
    static const char *roots[2];
    static char usb[PC5_PATH], template_prefix[PC5_PATH];
    char file[PC5_PATH], text[2048];
    Pc5Library library;
    Pc5Platform platform = { NULL, { NULL, offline, NULL, NULL, NULL }, fake_clock, fake_play, NULL, NULL, shot_time, 0, NULL, NULL,
                             NULL, NULL, NULL, NULL, NULL };

    make_library(root, 3, 1);
    pc5_library_load(root, &library);
    if (!library.count) return;
    fmt(file, sizeof(file), "%s/logs/next.txt", root);
    put(file, "2\n");
    fmt(text, sizeof(text), "PW_REPORT/1 build=abc profile=%s cycle=1 pid=9 time=1792999000\n"
        "REC seq=1 t=1.0 PW_WINE64 ntdll=/app0/ntdll.prx prefix=/data/prospero-win/prefixes/%s exe=C:\\Games\\%s\\Game.exe\n"
        "REC seq=2 t=1.1 PC5 system firmware=12.40 data_free=250.0GB version=" PC5_VERSION "\n"
        "REC seq=3 t=2.0 PW_WINE64 alive tick=60 sink_calls=49 frames_put=5 shown=1\n"
        "REC seq=4 t=4.9 WINESERVER wine-ps5: C:\\Games\\%s\\Engine\\Extras\\Redist\\en-us\\vc_redist.x64.exe is a helper: "
        "not handed off\nREC seq=5 t=5.3 PW_WINE64 session_end reason=wine-exit\n", library.games[0].id, library.games[0].id,
        library.games[0].title, library.games[0].title);
    fmt(file, sizeof(file), "%s/logs/session-0.log", root);
    put(file, text);
    fmt(usb, sizeof(usb), "%s/usb0", work);
    roots[0] = usb;
    fmt(template_prefix, sizeof(template_prefix), "%s/app0/pc5/prefix", work);
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0,
                           getenv("PC5_SHOTS_LANG") };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until(ui, "message");
    settle(ui);
    save("17c-issue-closed-early");
    pc5_ui_destroy(ui);
}

/* PC5 opening without its rights: the jailbreak's helper didn't elevate it (#1089). */
static void no_rights_shots(const char *root)
{
    static const char *roots[2];
    static char usb[PC5_PATH], template_prefix[PC5_PATH];
    Pc5Platform platform = { NULL, { NULL, offline, NULL, NULL, NULL }, fake_clock, fake_play, NULL, NULL, shot_time, 0, NULL, NULL,
                             NULL, NULL, NULL, NULL, NULL };

    make_library(root, 3, 1);
    fmt(usb, sizeof(usb), "%s/usb0", work);
    roots[0] = usb;
    fmt(template_prefix, sizeof(template_prefix), "%s/app0/pc5/prefix", work);
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0,
                           getenv("PC5_SHOTS_LANG") };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    pc5_ui_no_rights(ui);
    until(ui, "message");
    settle(ui);
    save("17d-no-rights");
    pc5_ui_destroy(ui);
}

int main(int argc, char **argv)
{
    char root[PC5_PATH], file[PC5_PATH], from[PC5_PATH];
    Pc5Buf names = { 0 };
    Pc5Ui *ui;

    if (argc != 6) { fprintf(stderr, "usage: shots OUT WORK COVERS PROGRAMS FONTS\n"); return 2; }
    out_dir = argv[1]; work = argv[2]; covers = argv[3]; programs = argv[4]; fonts = argv[5];
    canvas = (Pc5Canvas){ pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    fmt(file, sizeof(file), "%s/titles.txt", covers);
    pc5_read_file(file, &names, 65536);
    for (char *line = (char *)names.data, *next; line && *line && title_count < 64; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        pc5_copy(titles[title_count++], PC5_NAME, line);
    }
    fmt(root, sizeof(root), "%s/data/prospero-win", work);

    make_library(root, 0, 1);
    boot_shot = 1;
    ui = open_ui(root, 0);
    save("01-library-empty");
    pc5_ui_destroy(ui);

    make_library(root, 1, 1);
    ui = open_ui(root, 0);
    save("02-library-1-game");
    pc5_ui_destroy(ui);

    make_library(root, 2, 1);
    ui = open_ui(root, 0);
    step(ui, PC5_KEY_RIGHT, 1);
    settle(ui);
    save("03-library-2-games");
    pc5_ui_destroy(ui);

    make_library(root, 12, 1);
    ui = open_ui(root, 0);
    for (int i = 0; i < 5; i++) { step(ui, PC5_KEY_RIGHT, 1); step(ui, 0, 4); }
    settle(ui);
    save("04-library-12-games");
    /* half way between two games, as it slides */
    step(ui, PC5_KEY_RIGHT, 1);
    step(ui, 0, 3);
    save("05-library-sliding");
    settle(ui);
    pc5_ui_destroy(ui);

    /* A game with a background of its own (Steam's library hero), mirrored on the floor. */
    {
        Pc5Library library;
        Pc5Buf data = { 0 };
        Pc5Image picture = { 0 }, background = { 0 };
        pc5_library_load(root, &library);
        fmt(file, sizeof(file), "%s/wide.png", covers);
        if (library.count && !pc5_read_file(file, &data, 1u << 24) && !pc5_image_decode(data.data, data.len, &picture) &&
            !pc5_background_compose(&picture, &background) &&
            !pc5_background_path(root, library.games[0].prefix, file, sizeof(file)))
            pc5_cover_save(file, &background, 0);
        /* and its details from Steam's store, as the worker keeps them */
        if (library.count) {
            fmt(file, sizeof(file), "%s/prefixes/%s/pc5/details.txt", root, library.games[0].prefix);
            put(file, "appid=1\ngenres=Action / Adventure / Open World\ndescription=Race through a neon city at night, "
                      "chase down rivals and own the streets.\n");
        }
        pc5_buf_free(&data);
        pc5_image_free(&picture);
        pc5_image_free(&background);
    }
    ui = open_ui(root, 0);
    settle(ui);
    save("04b-library-background");
    step(ui, PC5_KEY_DOWN, 1);
    settle(ui);
    save("04c-focus-mode");
    step(ui, PC5_KEY_UP, 1);
    pc5_ui_destroy(ui);

    make_library(root, 40, 1);
    /* The same on an ultrawide output (uw-patcher): Home, the Library tab, Settings, a game's menu. */
    {
        enum { SIDE = PC5_UI_SIDE_ULTRAWIDE, WIDE = 1920 + 2 * SIDE };
        const Pc5Canvas usual = canvas;
        uint32_t *wide = pc5_alloc((size_t)WIDE * 1080 * 4);
        if (!wide) return 1;
        ui = open_ui(root, 0);
        canvas = (Pc5Canvas){ wide + SIDE, 1920, 1080, WIDE, 0, 0, SIDE };
        pc5_ui_side(ui, SIDE);
        for (int i = 0; i < 20; i++) { step(ui, PC5_KEY_RIGHT, 1); step(ui, 0, 3); }
        settle(ui);
        save("uw-home");
        step(ui, PC5_KEY_TRIANGLE, 1);
        settle(ui);
        save("uw-game-menu");
        step(ui, PC5_KEY_BACK, 1);
        step(ui, PC5_KEY_R1, 1);
        settle(ui);
        save("uw-library-tab");
        for (int i = 0; i < 3; i++) step(ui, PC5_KEY_R1, 1);
        settle(ui);
        save("uw-settings-tab");
        pc5_ui_destroy(ui);
        canvas = usual;
        pc5_free(wide);
    }
    ui = open_ui(root, 1);   /* online: GitHub has a newer PC5 for the Updates page */
    for (int i = 0; i < 20; i++) { step(ui, PC5_KEY_RIGHT, 1); step(ui, 0, 3); }
    settle(ui);
    save("06-library-40-games");
    /* The tabs: Library, Install and Settings, then back to Home. */
    step(ui, PC5_KEY_R1, 1);
    settle(ui);
    save("06b-library-tab");
    step(ui, PC5_KEY_R1, 1);
    settle(ui);
    save("06bb-compatibility-tab");
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("06bc-compatibility-details");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_R1, 1);
    settle(ui);
    save("06c-install-tab");
    step(ui, PC5_KEY_R1, 1);
    settle(ui);
    save("06d-settings-tab");
    step(ui, PC5_KEY_L1, 1);              /* Settings to Install */
    step(ui, PC5_KEY_L1, 1);              /* Install to Compatibility */
    step(ui, PC5_KEY_L1, 1);              /* Compatibility to Library */
    step(ui, PC5_KEY_L1, 1);              /* Library to Home */
    settle(ui);
    step(ui, PC5_KEY_TRIANGLE, 1);
    settle(ui);
    save("15-game-menu");
    /* Its controller: Keyboard & mouse, its buttons, and the key picker. */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_LEFT, 1);
    settle(ui);
    save("15b-game-menu-keyboard");
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);
    for (int i = 0; i < 8; i++) step(ui, PC5_KEY_DOWN, 1);   /* Cross */
    settle(ui);
    save("15c-button-mapping");
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15d-key-picker");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_UP, 1);
    step(ui, PC5_KEY_RIGHT, 1);            /* back to the Xbox controller */
    step(ui, PC5_KEY_DOWN, 1);             /* Create button */
    settle(ui);
    save("15p-game-menu-create-button");
    step(ui, PC5_KEY_ACCEPT, 1);           /* Not sent */
    settle(ui);
    save("15q-game-menu-create-kept");
    step(ui, PC5_KEY_ACCEPT, 1);           /* and sent again */
    step(ui, PC5_KEY_DOWN, 1);             /* Mouse pointer */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Graphics */
    settle(ui);
    save("15i-game-menu-graphics");
    step(ui, PC5_KEY_ACCEPT, 1);           /* Frame generation on */
    settle(ui);
    save("15e-game-menu-frame-generation");
    step(ui, PC5_KEY_ACCEPT, 1);           /* and off again */
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_DOWN, 1);             /* Sound output */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Appearance */
    settle(ui);
    save("15j-game-menu-appearance");
    /* Media settings and backup: Cover, Background, Loading screen, Music, video and backup. */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15n-game-menu-media");
    /* Its cover: what was found, then a name typed. */
    step(ui, PC5_KEY_ACCEPT, 1);
    until(ui, "picture");
    settle(ui);
    step(ui, PC5_KEY_TRIANGLE, 1);
    until(ui, "picture");
    settle(ui);
    save("15k-cover-choose");
    step(ui, PC5_KEY_BACK, 1);
    settle(ui);
    /* Its background, from Steam's library hero. */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Background image in the submenu */
    until(ui, "picture");
    settle(ui);
    step(ui, PC5_KEY_TRIANGLE, 1);
    until(ui, "picture");
    settle(ui);
    save("15l-background-choose");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_BACK, 1);             /* Background submenu to Media settings and backup */
    settle(ui);
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Loading screen */
    settle(ui);
    save("15o-game-menu-loading");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_BACK, 1);             /* to Appearance, on Media settings and backup */
    settle(ui);
    step(ui, PC5_KEY_DOWN, 1);             /* Library music */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Home screen tile on */
    settle(ui);
    save("15f-home-tile-added");
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15g-game-menu-home-tile");
    step(ui, PC5_KEY_ACCEPT, 1);           /* and off again */
    settle(ui);
    save("15h-home-tile-removed");
    step(ui, PC5_KEY_ACCEPT, 1);
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Manage */
    settle(ui);
    save("15m-game-menu-manage");
    for (int i = 0; i < 6; i++) step(ui, PC5_KEY_DOWN, 1);   /* Direct system calls, Read data files, Game files, Update, Report a problem, Report it works */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15r-report-works");
    step(ui, PC5_KEY_BACK, 1);             /* back to Manage */
    settle(ui);
    step(ui, PC5_KEY_DOWN, 1);             /* Reset Windows */
    settle(ui);
    save("15s-game-menu-reset");
    step(ui, PC5_KEY_SQUARE, 1);           /* what it does */
    settle(ui);
    save("15t-reset-about");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("15u-reset-confirm");
    step(ui, PC5_KEY_BACK, 1);             /* Cancel: back to Manage, nothing changed */
    settle(ui);
    step(ui, PC5_KEY_TRIANGLE, 1);
    step(ui, PC5_KEY_OPTIONS, 1);
    settle(ui);
    save("07-settings");
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* In games */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_DOWN, 1);
    settle(ui);
    save("07b-settings-in-games");
    step(ui, PC5_KEY_LEFT, 1);             /* triggers: rumble + resistance */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_LEFT, 1);             /* trigger rumble: 75 % */
    settle(ui);
    save("07d-settings-trigger-strengths");
    for (int i = 0; i < 3; i++) step(ui, PC5_KEY_DOWN, 1);   /* Resistance, 120 Hz, Programs a game starts */
    settle(ui);
    save("07da-settings-other-programs");
    step(ui, PC5_KEY_ACCEPT, 1);           /* on */
    settle(ui);
    save("07db-settings-other-programs-on");
    step(ui, PC5_KEY_ACCEPT, 1);           /* and off again */
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_DOWN, 1);             /* Overlay */
    step(ui, PC5_KEY_ACCEPT, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Show FPS on */
    for (int i = 0; i < 5; i++) {          /* and every line after it */
        step(ui, PC5_KEY_DOWN, 1);
        step(ui, PC5_KEY_ACCEPT, 1);
    }
    settle(ui);
    save("07e-settings-overlay");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_DOWN, 1);             /* File manager */
    step(ui, PC5_KEY_DOWN, 1);             /* System */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("07c-settings-system");
    step(ui, PC5_KEY_DOWN, 1);             /* Startup sound volume */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_DOWN, 1);             /* Picture sources */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("07f-settings-picture-sources");
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_BACK, 1);
    step(ui, PC5_KEY_DOWN, 1);             /* Network */
    step(ui, PC5_KEY_DOWN, 1);             /* Parental control */
    step(ui, PC5_KEY_DOWN, 1);             /* About */
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("08-about");
    step(ui, PC5_KEY_BACK, 1);
    for (int i = 0; i < 7; i++) step(ui, PC5_KEY_UP, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Game maintenance */
    settle(ui);
    save("07g-settings-maintenance");
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_DOWN, 1);             /* Check copied games: Off */
    settle(ui);
    save("07g1-settings-check-copies");
    step(ui, PC5_KEY_RIGHT, 1);            /* Big games only */
    settle(ui);
    save("07g2-settings-check-copies-big");
    step(ui, PC5_KEY_RIGHT, 1);            /* Always */
    settle(ui);
    save("07g3-settings-check-copies-always");
    step(ui, PC5_KEY_RIGHT, 1);            /* Off again */
    /* Compatibility is a top-level tab; the old Settings shortcut is gone. */
    step(ui, PC5_KEY_L1, 1);             /* Install */
    step(ui, PC5_KEY_L1, 1);             /* Compatibility */
    settle(ui);
    save("07h-compatibility-list");
    step(ui, PC5_KEY_R1, 1);             /* Install */
    step(ui, PC5_KEY_R1, 1);             /* Settings */
    step(ui, PC5_KEY_ACCEPT, 1);         /* Game maintenance */
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);         /* Uninstall game */
    settle(ui);
    for (int i = 0; i < 3; i++) { step(ui, PC5_KEY_DOWN, 1); step(ui, 0, 2); }
    settle(ui);
    save("13-uninstall-list");
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("14-uninstall-confirm");
    pc5_ui_destroy(ui);

    /* Installing: a USB drive with a game folder (a real program and 600 MB of data). */
    make_library(root, 6, 1);
    {
        static char chunk[1 << 20];
        fmt(file, sizeof(file), "%s/usb0/Neon Drift/NeonDrift.exe", work);
        fmt(from, sizeof(from), "%s/game64.exe", programs);
        {
            Pc5Buf exe = { 0 };
            pc5_read_file(from, &exe, 1 << 24);
            char dir[PC5_PATH];
            pc5_copy(dir, sizeof(dir), file);
            *strrchr(dir, '/') = 0;
            pc5_mkdirs(dir);
            pc5_write_file(file, exe.data, exe.len);
            pc5_buf_free(&exe);
        }
        fmt(file, sizeof(file), "%s/usb0/Neon Drift/data", work);
        pc5_mkdirs(file);
        fmt(file, sizeof(file), "%s/usb0/Neon Drift/data/world.pak", work);
        FILE *f = fopen(file, "wb");
        for (int i = 0; f && i < 600; i++) { memset(chunk, i, sizeof(chunk)); fwrite(chunk, 1, sizeof(chunk), f); }
        if (f) fclose(f);
        fmt(file, sizeof(file), "%s/usb0/Hollow Peaks/bin/HollowPeaks.exe", work);
        fmt(from, sizeof(from), "%s/game32.exe", programs);
        {
            Pc5Buf exe = { 0 };
            pc5_read_file(from, &exe, 1 << 24);
            char dir[PC5_PATH];
            pc5_copy(dir, sizeof(dir), file);
            *strrchr(dir, '/') = 0;
            pc5_mkdirs(dir);
            pc5_write_file(file, exe.data, exe.len);
            pc5_buf_free(&exe);
        }
        /* A file of another Steam fix beside it: Install says so (10-install-review). */
        fmt(file, sizeof(file), "%s/usb0/Neon Drift/OnlineFix.ini", work);
        put(file, "[Main]\n");
        /* The app's Windows template: a few files stand in for it. */
        fmt(file, sizeof(file), "%s/app0/pc5/prefix/system.reg", work);
        put(file, "system");
        fmt(file, sizeof(file), "%s/app0/pc5/prefix/drive_c/windows/system32/kernel32.dll", work);
        put(file, "k");
        fmt(file, sizeof(file), "%s/app0/pc5/prefix.list", work);
        put(file, "drive_c/\ndrive_c/windows/system32/kernel32.dll\nsystem.reg\n");
    }
    ui = open_ui(root, 1);
    step(ui, PC5_KEY_OPTIONS, 1);
    step(ui, PC5_KEY_ACCEPT, 1);           /* Game maintenance */
    step(ui, PC5_KEY_ACCEPT, 1);           /* Install games from USB */
    until(ui, "sources");
    step(ui, PC5_KEY_SQUARE, 1);
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_SQUARE, 1);
    settle(ui);
    save("09-install-usb-folders");
    step(ui, PC5_KEY_OPTIONS, 1);
    until(ui, "install-where");
    settle(ui);
    save("09a-install-where");
    /* A second USB drive: right goes to the games' own drive, then to the other one. */
    {
        char second[PC5_PATH];
        fmt(second, sizeof(second), "%s/usb1", work);
        pc5_mkdirs(second);
        step(ui, PC5_KEY_BACK, 1);
        step(ui, PC5_KEY_OPTIONS, 1);
        until(ui, "install-where");
        step(ui, PC5_KEY_RIGHT, 1);
        step(ui, PC5_KEY_RIGHT, 1);
        settle(ui);
        save("09a2-install-where-second-drive");
        step(ui, PC5_KEY_LEFT, 1);
        step(ui, PC5_KEY_LEFT, 1);         /* back to the console */
        rmdir(second);
    }
    step(ui, PC5_KEY_ACCEPT, 1);           /* the console */
    until(ui, "queue");
    settle(ui);
    save("09b-install-queue");
    step(ui, PC5_KEY_DOWN, 1);
    step(ui, PC5_KEY_ACCEPT, 1);
    settle(ui);
    save("10-install-review");
    step(ui, PC5_KEY_ACCEPT, 1);
    step(ui, PC5_KEY_OPTIONS, 1);
    until(ui, "install");
    /* catch it copying */
    for (int i = 0; i < 400 && (!strcmp(pc5_ui_screen(ui), "install") ? 1 : 0); i++) {
        step(ui, 0, 1);
        if (i == 60) save("11-installing");
    }
    until(ui, "message");
    settle(ui);
    save("12-installed");
    pc5_ui_destroy(ui);

    /* The loading screen, as a game starts. */
    {
        Pc5GameSession game;
        const Pc5GameOps none = { 0 };
        const uint32_t *frame = NULL;
        char app[PC5_PATH];
        fmt(app, sizeof(app), "%s/app0", work);
        fmt(file, sizeof(file), "%s/pc5/fonts.bin", app);
        {
            Pc5Buf atlas = { 0 };
            pc5_read_file(fonts, &atlas, 64u << 20);
            pc5_write_file(file, atlas.data, atlas.len);
            pc5_buf_free(&atlas);
        }
        pc5_game_begin(&game, &none, root, app, "", "Grand Theft Auto IV");
        const char *language = getenv("PC5_SHOTS_LANG");
        if (language && pc5_language_find(language) >= 0) {
            char source[PC5_PATH], directory[PC5_PATH]; Pc5Buf translation = { 0 };
            pc5_copy(directory, sizeof(directory), fonts);
            char *slash = strrchr(directory, '/');
            if (slash) *slash = 0;
            fmt(source, sizeof(source), "%s/lang/%s.po", directory, language);
            fmt(file, sizeof(file), "%s/pc5/lang/%s.po", app, language);
            if (!pc5_read_file(source, &translation, 2u << 20)) put(file, "");
            if (translation.data) pc5_write_file(file, translation.data, translation.len);
            pc5_buf_free(&translation);
            pc5_game_loading_setup(&game, language, "Grand Theft Auto IV");
        }
        for (uint64_t t = 0; t < 3000; t += 50) {
            const uint32_t *next = pc5_game_loading(&game, 1000 + t);
            if (next) frame = next;
        }
        if (frame) {
            /* 1280x720 to the screen's 1920x1080, as the title shows it */
            for (int y = 0; y < 1080; y++)
                for (int x = 0; x < 1920; x++) canvas.px[(size_t)y * 1920 + (size_t)x] = frame[(y * 2 / 3) * PC5_MATRIX_WIDTH + x * 2 / 3];
            save("16-loading-game");
        }
        pc5_game_end(&game, -1);
    }
    crash_shots(root);
    early_shots(root);
    no_rights_shots(root);
    known_shots(root);
    windows_only_shots(root);
    parental_shots(root);
    reply_shots(root);
    pc5_free(canvas.px);
    pc5_buf_free(&names);
    return 0;
}
