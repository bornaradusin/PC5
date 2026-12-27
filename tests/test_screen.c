/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's own screens on an ultrawide output (prospero-win patch 0271): the title's presenter,
 * pw_videoout_ps5.c as it is built for the console, against a pretend VideoOut. What it must
 * keep: without a 21:9 output, or without uw-patcher, all is as it ever was, 1920x1080 in
 * the title's own format. */
#include "pw_videoout_ps5.h"
#include "pw_videoout_tile.h"
#include "pw_videoout_layout.h"
#include "pw_videoout_wide.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(what) do { checks++; if (!(what)) { failed++; printf("tests/test_screen.c:%d: %s\n", __LINE__, #what); } } while (0)

/* The pretend console. */
static uint32_t told_width, told_height;    /* what VideoOut tells of the output; 0: an error */
static int refuse_wide, refuse_format, opens, closes, asks, registers;
static uint32_t set_width, set_height, on_screen_width;
static uint64_t set_format;
static const uint32_t *shown;

size_t sceKernelGetDirectMemorySize(void) { return (size_t)1 << 32; }
int sceKernelAllocateDirectMemory(int64_t a, int64_t b, size_t n, size_t align, int type, int64_t *out)
{ (void)a; (void)b; (void)n; (void)align; (void)type; *out = 1; return 0; }
int sceKernelMapDirectMemory(void **out, size_t n, int p, int f, int64_t at, size_t align)
{ (void)p; (void)f; (void)at; (void)align; return (*out = malloc(n)) ? 0 : -1; }   /* its end is guarded */
int sceKernelMunmap(void *at, size_t n) { (void)n; free(at); return 0; }
int sceKernelReleaseDirectMemory(int64_t at, size_t n) { (void)at; (void)n; return 0; }
int sceVideoOutOpen(int32_t a, int32_t b, int32_t c, const void *d) { (void)a; (void)b; (void)c; (void)d; opens++; return 7; }
int sceVideoOutClose(int32_t h) { (void)h; closes++; return 0; }
int sceVideoOutUnregisterBuffers(int32_t h, int32_t set) { (void)h; (void)set; return 0; }
int sceVideoOutSetFlipRate(int32_t h, int32_t rate) { (void)h; (void)rate; return 0; }
int sceVideoOutWaitVblank(int32_t h) { (void)h; return 0; }
int sceVideoOutIsOutputSupported(int32_t h, uint32_t m, const void *a, const void *b, const void *c)
{ (void)h; (void)m; (void)a; (void)b; (void)c; return 0; }
int sceVideoOutConfigureOutput(int32_t h, uint32_t m, const void *a, const void *b, const void *c)
{ (void)h; (void)m; (void)a; (void)b; (void)c; return 0; }
int sceVideoOutGetResolutionStatus(int32_t h, void *status)
{
    (void)h;
    if (!told_width) return -1;
    memcpy(status, (const uint32_t[]){ told_width, told_height }, 8);
    return 0;
}
void sceVideoOutSetBufferAttribute2(void *attribute, uint64_t format, uint32_t tiling, uint32_t width, uint32_t height,
                                    uint64_t a, uint32_t b, uint64_t c)
{ (void)attribute; (void)tiling; (void)a; (void)b; (void)c; set_format = format; set_width = width; set_height = height; }
int sceVideoOutRegisterBuffers2(int32_t h, int32_t set, int32_t start, void *buffers, int32_t n, void *attribute, int32_t r, void *o)
{
    (void)h; (void)set; (void)start; (void)buffers; (void)n; (void)attribute; (void)r; (void)o;
    registers++;
    if (refuse_wide && set_width != 1920) return (int)0x80290005u;
    if (refuse_format && set_format == PW_VIDEOOUT_PS5_WIDE_FORMAT) return (int)0x80290005u;
    on_screen_width = set_width;
    return 0;
}
int sceSystemServiceHideSplashScreen(void) { return 0; }
int pw_agc_ps5_open(PwAgcPs5 *agc) { (void)agc; return PW_OK; }
int pw_agc_ps5_close(PwAgcPs5 *agc) { (void)agc; return PW_OK; }
int pw_agc_ps5_copy_flip(PwAgcPs5 *agc, int h, int i, const void *from, void *to, uint32_t bytes, uint64_t arg)
{ (void)agc; (void)h; (void)i; (void)arg; memcpy(to, from, bytes); shown = to; return PW_OK; }

/* uw-patcher's answer: 0 wide: it isn't running. */
static int patcher_width, patcher_height;
static int patcher(int *width, int *height)
{
    asks++;
    if (!patcher_width) return -1;
    *width = patcher_width; *height = patcher_height;
    return 0;
}

static uint32_t at(uint32_t x, uint32_t y)
{
    static PwVideoOutTiles tiles;
    if (tiles.width != on_screen_width) pw_videoout_tiles_init_width(&tiles, on_screen_width);   /* once a width: millions of pixels are looked at */
    return shown[pw_videoout_tiles_index(&tiles, x, y)];
}

static void console(uint32_t width, uint32_t height, int uw_width, int uw_height)
{
    told_width = width; told_height = height; patcher_width = uw_width; patcher_height = uw_height;
    opens = closes = asks = registers = 0;
}

/* A pretend libSceVideoOut in memory: its message, its table of sizes and its two switches. */
static unsigned char *library(void)
{
    static _Alignas(0x4000) unsigned char image[0x38000];
    static const uint32_t sizes[] = { 3840, 1600, 12, 3440, 1440, 12, 2560, 1080, 12, 3840, 1080, 13 };
    memset(image, 0, sizeof(image));
    strcpy((char *)image + 0x26d05, "[VideoOut] Buffer Resolution Error: %dx%d\n");
    memcpy(image + 0x26fa8, sizes, sizeof(sizes));
    return image;
}
/* Its ultrawide sizes are switched on where it is the library known, and else nothing in it changes. */
static void test_library(void)
{
    static unsigned char before[0x38000];
    unsigned char *const image = library();
    const uintptr_t base = (uintptr_t)image;
    CHECK(pw_videoout_library(base + 0x120f0, base + 0x16630, base + 0x11dc0) == base);
    CHECK(!pw_videoout_library(base + 0x120f0, base + 0x16640, base + 0x11dc0));
    CHECK(!pw_videoout_library(base + 0x120f0, base + 0x16630, base + 0x11dd0));
    CHECK(!pw_videoout_library(base + 0x12100, base + 0x16640, base + 0x11dd0));
    CHECK(!pw_videoout_library(0, 0, 0) && !pw_videoout_library(16, 16, 16) && !pw_videoout_allow(0));
    memcpy(before, image, sizeof(before));
    before[0x30084] = 1;
    CHECK(pw_videoout_allow(base) == 1 && !memcmp(before, image, sizeof(before)));
    CHECK(pw_videoout_allow(base) == 1 && !memcmp(before, image, sizeof(before)));
    size_t taken = 0;
    for (size_t i = 0; i < 41 + 48; i++) {     /* every byte looked at, changed */
        library();
        image[i < 41 ? 0x26d05 + i : 0x26fa8 + i - 41] ^= 1;
        memcpy(before, image, sizeof(before));
        taken += pw_videoout_allow(base) != 0 || memcmp(before, image, sizeof(before));
    }
    CHECK(!taken);
    for (int i = 0; i < 2; i++) {
        library();
        image[0x30084 + 4 * i] = 2;
        memcpy(before, image, sizeof(before));
        CHECK(!pw_videoout_allow(base) && !memcmp(before, image, sizeof(before)));
    }
}

int main(void)
{
    test_library();

    static PwVideoOutPs5 video;
    static uint32_t menu[2560 * 1080], loading[1280 * 720];
    static unsigned char used[2560 * 1152];

    /* 21:9 outputs, and none else. */
    CHECK(pw_videoout_ultrawide(3440, 1440) && pw_videoout_ultrawide(2560, 1080) && pw_videoout_ultrawide(3840, 1600) && pw_videoout_ultrawide(5120, 2160));
    CHECK(!pw_videoout_ultrawide(1920, 1080) && !pw_videoout_ultrawide(3840, 2160) && !pw_videoout_ultrawide(2560, 1440) && !pw_videoout_ultrawide(1280, 720));
    CHECK(!pw_videoout_ultrawide(3840, 1080) && !pw_videoout_ultrawide(5120, 1440) && !pw_videoout_ultrawide(0, 0) && !pw_videoout_ultrawide(3440, 0));

    /* Every pixel of the wide scanout has a place of its own, inside a frame's memory. */
    {
        static PwVideoOutTiles tiles;
        size_t twice = 0, outside = 0;
        pw_videoout_tiles_init_width(&tiles, PW_VIDEOOUT_PS5_WIDE);
        for (uint32_t y = 0; y < 1080; y++)
            for (uint32_t x = 0; x < 2560; x++) {
                const size_t i = pw_videoout_tiles_index(&tiles, x, y);
                if (i >= sizeof(used) || (i + 1) * 4 > PW_VIDEOOUT_PS5_FRAME_BYTES) outside++;
                else twice += used[i]++;
            }
        CHECK(!twice && !outside);
    }
    for (uint32_t i = 0; i < 2560 * 1080; i++) menu[i] = 0xff000000u | (i * 2654435761u >> 8);
    for (uint32_t i = 0; i < 1280 * 720; i++) loading[i] = 0xff123456u;
    const PwPresentFrame frame = { (const uint8_t *)loading, 1280, 720, 1280 * 4, PW_PRESENT_BGRX8 };
    const PwPresentView narrow = { (const uint8_t *)menu, 1920, 1080, 1920 * 4, 1920 * 1080 * 4 };
    const PwPresentView wide = { (const uint8_t *)menu, 2560, 1080, 2560 * 4, 2560 * 1080 * 4 };

    /* A 16:9 output: with nobody to ask, without uw-patcher, with it, and where VideoOut tells nothing. */
    for (int i = 0; i < 4; i++) {
        console(i == 3 ? 0 : 3840, 2160, i == 2 ? 3840 : 0, 2160);
        pw_videoout_ps5_ask(i ? patcher : NULL);
        CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.width == 1920 && registers == 1 && asks == !!i);
        CHECK(set_width == 1920 && set_height == 1080 && set_format == PW_VIDEOOUT_PS5_PIXEL_FORMAT);
        CHECK(pw_videoout_ps5_present(&video, &narrow) == PW_OK);
        CHECK(at(0, 0) == pw_videoout_rgbx(menu[0]) && at(1919, 1079) == pw_videoout_rgbx(menu[1920 * 1080 - 1]));
        CHECK(pw_videoout_ps5_present_scaled(&video, &frame, PW_PRESENT_SCALE_FIT, 0) == PW_OK && at(0, 0) == 0xff563412u);
        asks = 0;
        for (int k = 0; k < 5; k++) CHECK(pw_videoout_ps5_follow(&video, 0) == 0);
        CHECK(!asks && opens == 1);     /* nothing changed: uw-patcher isn't bothered */
        CHECK(pw_videoout_ps5_draw_width() == 1920);
        CHECK(pw_videoout_ps5_close(&video) == PW_OK);
    }

    /* Ultrawide, told by VideoOut; and by uw-patcher alone, where VideoOut tells 0x0, nothing or 16:9. */
    for (int i = 0; i < 4; i++) {
        console(i == 0 ? 3440 : i == 1 ? 0 : 1920, i == 0 ? 1440 : i == 1 ? 0 : 1080, i ? (i == 3 ? 2560 : 3440) : 0, i == 3 ? 1080 : 1440);
        CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.width == 2560 && asks == !!i && !video.allowed);   /* not its library */
        CHECK(set_width == 2560 && set_height == 1080 && set_format == PW_VIDEOOUT_PS5_WIDE_FORMAT);
        CHECK(pw_videoout_ps5_present(&video, &wide) == PW_OK);
        CHECK(at(0, 0) == menu[0] && at(2559, 1079) == menu[2560 * 1080 - 1] && at(1300, 500) == menu[500 * 2560 + 1300]);
        /* the loading screen: its own shape, in the middle */
        CHECK(pw_videoout_ps5_present_scaled(&video, &frame, PW_PRESENT_SCALE_FIT, 0) == PW_OK);
        CHECK(at(319, 540) == 0xff000000u && at(320, 540) == 0xff123456u && at(2239, 540) == 0xff123456u && at(2240, 540) == 0xff000000u);
        CHECK(pw_videoout_ps5_draw_width() == 2560);
        CHECK(pw_videoout_ps5_close(&video) == PW_OK && opens == closes);
    }

    /* The frames for the Vulkan driver are as wide, 1920x1080 where it refuses that. */
    {
        uint32_t *out = calloc(1, PW_VIDEOOUT_PS5_FRAME_BYTES);
        on_screen_width = 2560; shown = out;
        CHECK(pw_videoout_ps5_draw_scaled(&frame, PW_PRESENT_SCALE_FIT, 0, out) == PW_OK && at(0, 0) == 0xff000000u && at(320, 0) == 0xff123456u);
        pw_videoout_ps5_draw_narrow();
        on_screen_width = 1920;
        CHECK(pw_videoout_ps5_draw_scaled(&frame, PW_PRESENT_SCALE_FIT, 0, out) == PW_OK && at(0, 0) == 0xff123456u && at(1919, 1079) == 0xff123456u);
        free(out);
    }

    /* The output changes while the display is open: ultrawide for a game, and 16:9 again. */
    console(3840, 2160, 0, 0);
    CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.width == 1920);
    told_width = 3440; told_height = 1440;
    CHECK(pw_videoout_ps5_follow(&video, 0) == 1 && video.width == 2560 && opens == 2 && closes == 1);
    CHECK(pw_videoout_ps5_follow(&video, 1) == 0 && opens == 2);
    told_width = 3840; told_height = 2160;
    CHECK(pw_videoout_ps5_follow(&video, 0) == 1 && video.width == 1920);
    patcher_width = 3440; patcher_height = 1440;     /* only uw-patcher tells: seen when asked again */
    CHECK(pw_videoout_ps5_follow(&video, 0) == 0 && pw_videoout_ps5_follow(&video, 1) == 1 && video.width == 2560);
    CHECK(pw_videoout_ps5_close(&video) == PW_OK && pw_videoout_ps5_follow(&video, 1) == PW_ERR_PRECONDITION);

    /* The console takes no 2560x1080 scanout, as FW 13.40 doesn't until told to: the same wide picture squeezed
     * into a 1920x1080 one, which the output stretches back. */
    console(3840, 1607, 0, 0);
    refuse_wide = 1;
    CHECK(pw_videoout_ultrawide(3840, 1607) && pw_videoout_ultrawide(3840, 1620));
    CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.width == 2560 && video.squeezed && registers == 2);
    CHECK(video.wide_rc == (int)0x80290005u && set_width == 1920 && set_format == PW_VIDEOOUT_PS5_WIDE_FORMAT);
    {
        /* four pixels as three, over the whole picture; a flat colour stays itself */
        size_t wrong = 0;
        CHECK(pw_videoout_ps5_present(&video, &wide) == PW_OK);
        for (uint32_t y = 0; y < 1080; y++)
            for (uint32_t x = 0; x < 1920; x++) {
                const uint32_t *four = menu + y * 2560 + x / 3 * 4, k = x % 3, got = at(x, y);
                for (int s = 0; s < 24; s += 8) {
                    const uint32_t a = four[k] >> s & 255, b = four[k + 1] >> s & 255;
                    wrong += (got >> s & 255) != (a * (3 - k) + b * (k + 1) + 2) / 4;
                }
            }
        CHECK(!wrong);
        CHECK(pw_videoout_mix(0x00ffffffu, 0x00ffffffu, 3) == 0x00ffffffu && pw_videoout_mix(0, 0, 2) == 0);
        /* the loading screen in the middle: 1440 of the 1920 columns, 1920 of 2560 once stretched */
        CHECK(pw_videoout_ps5_present_scaled(&video, &frame, PW_PRESENT_SCALE_FIT, 0) == PW_OK);
        CHECK(at(239, 540) == 0xff000000u && at(240, 540) == 0xff123456u && at(1679, 540) == 0xff123456u && at(1680, 540) == 0xff000000u);
        /* a smaller picture than the menu's, in the middle too */
        const PwPresentView small = { (const uint8_t *)loading, 1280, 720, 1280 * 4, 1280 * 720 * 4 };
        CHECK(pw_videoout_ps5_present(&video, &small) == PW_OK && at(960, 540) == 0xff123456u && at(2, 540) == 0xff101018u && at(960, 2) == 0xff101018u);
        /* and for the Vulkan driver, a 1920x1080 frame in the same shape */
        uint32_t *out = calloc(1, PW_VIDEOOUT_PS5_FRAME_BYTES);
        CHECK(pw_videoout_ps5_draw_width() == 1920 && pw_videoout_ps5_draw_scaled(&frame, PW_PRESENT_SCALE_FIT, 0, out) == PW_OK);
        shown = out;
        CHECK(at(239, 9) == 0xff000000u && at(240, 9) == 0xff123456u);
        free(out);
    }
    CHECK(pw_videoout_ps5_follow(&video, 1) == 0 && pw_videoout_ps5_close(&video) == PW_OK);
    registers = 0;
    CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.squeezed && registers == 1);   /* 2560x1080 not asked again */
    told_width = 3840; told_height = 2160;
    CHECK(pw_videoout_ps5_follow(&video, 0) == 1 && video.width == 1920 && !video.squeezed && set_format == PW_VIDEOOUT_PS5_PIXEL_FORMAT);
    CHECK(pw_videoout_ps5_present(&video, &narrow) == PW_OK && at(7, 7) == pw_videoout_rgbx(menu[7 * 1920 + 7]));
    CHECK(pw_videoout_ps5_close(&video) == PW_OK);

    /* It refuses that too: 1920x1080 as ever at once, and not tried again. */
    console(3440, 1440, 0, 0);
    refuse_format = 1;
    CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.width == 1920 && registers == 2 && set_format == PW_VIDEOOUT_PS5_PIXEL_FORMAT);
    CHECK(pw_videoout_ps5_present(&video, &narrow) == PW_OK && at(5, 5) == pw_videoout_rgbx(menu[5 * 1920 + 5]));
    CHECK(pw_videoout_ps5_follow(&video, 1) == 0 && pw_videoout_ps5_close(&video) == PW_OK);
    CHECK(pw_videoout_ps5_open(&video) == PW_OK && video.width == 1920 && !video.squeezed && registers == 3 && pw_videoout_ps5_close(&video) == PW_OK);

    printf("test_screen: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
