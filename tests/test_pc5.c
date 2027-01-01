/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's host tests: the title's code on real files, against prospero-win's own
 * profile parser and library loader.
 *
 *   test_pc5 WORK_DIR FIXTURES PROGRAMS COVERS
 *
 * PROGRAMS holds tests/make-test-programs.py's Windows programs, COVERS
 * tests/make-sample-covers.py's pictures. */
#include "pc5.h"
#include "pc5_appearance.h"
#include "pc5_backgrounds.h"
#include "pc5_cover.h"
#include "pc5_files.h"
#include "pc5_textdoc.h"
#include "pc5_ftp.h"
void pc5_ftp_host_init(void);   /* tests/pc5_ftp_host.c */
void pc5_web_host_init(void);   /* the same */
#include "pc5_game.h"
#include "pc5_home.h"
#include "pc5_i18n.h"
#include "pc5_image.h"
#include "pc5_json.h"
#include "pc5_library.h"
#include "pc5_logs.h"
#include "pc5_cab.h"
#include "pc5_child_wire.h"
#include "pc5_msi.h"
#include "pc5_qr.h"
#include "pc5_report.h"
#include "pc5_play.h"
#include "pc5_pe.h"
#include "pc5_settings.h"
#include "pc5_source.h"
#include "pc5_ui.h"
#include "pc5_web.h"
#include "pc5_sound.h"
#include "pc5_steam.h"
#include "pc5_gog.h"
#include "pc5_epic.h"
#include "pc5_steam_base.h"
#include "mbedtls/aes.h"
#include "mbedtls/sha1.h"
#include "pc5_tile.h"
#include "pc5_dds.h"
#include "pc5_update.h"
#include "pc5_upgrade.h"
#include "pc5_identity.h"
#include "pc5_inno.h"
#include "pc5_zip.h"
#include "pc5_gamezip.h"
#include "pc5_parental.h"

#include "pw_game_profile.h"
#include "pw_wine_library.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* The test template's system.reg: Wine's header, then its name. */
#define TEMPLATE_SYSTEM_REG "WINE REGISTRY Version 2\nsystem.reg"

static int failures, checks;
static const char *work, *fixtures, *programs, *covers;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static void run(const char *command)
{
    if (system(command) != 0) { fprintf(stderr, "setup failed: %s\n", command); exit(2); }
}

static void path(char *out, size_t size, const char *format, ...) __attribute__((format(printf, 3, 4)));
static void path(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(out, size, format, args);
    va_end(args);
}

static void write_text(const char *file, const char *text)
{
    char dir[PC5_PATH];
    pc5_copy(dir, sizeof(dir), file);
    *strrchr(dir, '/') = 0;
    pc5_mkdirs(dir);
    if (pc5_write_file(file, text, strlen(text))) { fprintf(stderr, "can't write %s\n", file); exit(2); }
}

static void copy_file(const char *from, const char *to)
{
    char command[3 * PC5_PATH];
    char dir[PC5_PATH];
    pc5_copy(dir, sizeof(dir), to);
    *strrchr(dir, '/') = 0;
    pc5_mkdirs(dir);
    snprintf(command, sizeof(command), "cp '%s' '%s'", from, to);
    run(command);
}

static int file_is(const char *file, const char *text);
static int file_holds_text(const char *file, const char *text);
static void write_png(const char *file, int w, int h, uint32_t color);
static void save_shot(const Pc5Canvas *c, const char *name);

static int same_files(const char *a, const char *b)
{
    Pc5Buf x = { 0 }, y = { 0 };
    int same = !pc5_read_file(a, &x, 1u << 30) && !pc5_read_file(b, &y, 1u << 30) && x.len == y.len &&
               !memcmp(x.data, y.data, x.len);
    pc5_buf_free(&x);
    pc5_buf_free(&y);
    return same;
}

/* ---- SHA-256 ----------------------------------------------------------------------------- */

static void hex(const uint8_t *digest, char *out)
{
    for (int i = 0; i < 32; i++) sprintf(out + 2 * i, "%02x", digest[i]);
}

static void test_sha256(void)
{
    Pc5Sha256 sha;
    uint8_t digest[32];
    char text[65];
    static char million[1000000];

    pc5_sha256_init(&sha);
    pc5_sha256_final(&sha, digest);
    hex(digest, text);
    CHECK(!strcmp(text, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "empty: %s", text);
    pc5_sha256_init(&sha);
    pc5_sha256_update(&sha, "abc", 3);
    pc5_sha256_final(&sha, digest);
    hex(digest, text);
    CHECK(!strcmp(text, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "abc: %s", text);
    memset(million, 'a', sizeof(million));
    pc5_sha256_init(&sha);
    for (int i = 0; i < 1000000; i += 777) pc5_sha256_update(&sha, million + i, 1000000 - i < 777 ? 1000000 - i : 777);
    pc5_sha256_final(&sha, digest);
    hex(digest, text);
    CHECK(!strcmp(text, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "million a: %s", text);
    /* The CPU's SHA instructions (where this CPU has them) give what the C gives, for any length
     * and any way of handing the data over. */
    {
        int ni = pc5_sha256_way(1), same = 1;
        uint32_t seed = 12345;
        for (int i = 0; i < (int)sizeof(million); i++) million[i] = (char)((seed = seed * 1103515245u + 12345u) >> 16);
        for (int round = 0; round < 40 && same; round++) {
            size_t length = (size_t)(round * 25013) % sizeof(million), step = 1 + (size_t)(round * 37) % 300;
            uint8_t ways[2][32];
            for (int way = 0; way < 2; way++) {
                pc5_sha256_way(way);
                pc5_sha256_init(&sha);
                for (size_t at = 0; at < length; at += step) pc5_sha256_update(&sha, million + at, length - at < step ? length - at : step);
                pc5_sha256_final(&sha, ways[way]);
            }
            same = !memcmp(ways[0], ways[1], 32);
        }
        pc5_sha256_way(-1);
        CHECK(same, "SHA-256 with the CPU's instructions (%s here) as with the C", ni ? "used" : "not there, so the C");
    }
}

/* ---- JSON ------------------------------------------------------------------------------------- */

static void test_json(void)
{
    char file[PC5_PATH], text[600];
    Pc5Buf data = { 0 };
    Pc5Json json;
    const char *tricky = "{\"a\":[1,2,{\"b\":\"x\\u00e9\\\"y\\/z\"}],\"c\":true,\"d\":null,\"e\":-1.5e2,\"f\":\"\\ud83c\\udfae\"}";

    CHECK(!pc5_json_parse(&json, tricky, strlen(tricky), 100), "tricky parses");
    uint32_t b = pc5_json_get(&json, pc5_json_item(&json, pc5_json_get(&json, 0, "a"), 2), "b");
    pc5_json_text(&json, b, text, sizeof(text));
    CHECK(!strcmp(text, "x\xc3\xa9\"y/z"), "escapes: %s", text);
    CHECK(pc5_json_number(&json, pc5_json_get(&json, 0, "e"), 0) == -150.0, "number");
    pc5_json_text(&json, pc5_json_get(&json, 0, "f"), text, sizeof(text));
    CHECK(!strcmp(text, "\xf0\x9f\x8e\xae"), "surrogate pair");
    CHECK(!pc5_json_get(&json, 0, "missing") && !pc5_json_item(&json, pc5_json_get(&json, 0, "a"), 3), "absent");
    pc5_json_free(&json);
    CHECK(pc5_json_parse(&json, "{\"a\":1,}", 8, 10), "trailing comma refused");
    CHECK(pc5_json_parse(&json, "[1 2]", 5, 10), "missing comma refused");
    CHECK(pc5_json_parse(&json, "{\"a\":\"b", 7, 10), "open string refused");
    CHECK(pc5_json_parse(&json, "[[[[[[1]]]]]]", 13, 3), "token limit");

    /* An answer handed on with its JSON (results_call): its text is read after the buffer it came
     * in is freed, which crashed PC5 on every console linked to GitHub (#1040). */
    CHECK(!pc5_buf_puts(&data, "{\"items\":[{\"key\":\"steam-1|x\",\"issue\":7}]}") && !pc5_json_take(&json, &data, 100),
          "an answer taken");
    CHECK(!data.data && !data.len, "the answer is the JSON's");
    pc5_buf_free(&data);
    uint32_t item = pc5_json_item(&json, pc5_json_get(&json, 0, "items"), 0);
    pc5_json_text(&json, pc5_json_get(&json, item, "key"), text, sizeof(text));
    CHECK(!strcmp(text, "steam-1|x"), "read after the buffer is freed: %s", text);
    pc5_json_free(&json);
    CHECK(!json.text && !json.kept.data, "the answer freed with its JSON");
    CHECK(!pc5_buf_puts(&data, "{\"items\":") && pc5_json_take(&json, &data, 100) && !data.data, "a cut answer refused");
    CHECK(pc5_json_take(&json, &data, 100), "no answer refused");

    path(file, sizeof(file), "%s/gog-catalog.json", fixtures);
    CHECK(!pc5_read_file(file, &data, 1 << 20), "gog fixture");
    CHECK(!pc5_json_parse(&json, (char *)data.data, data.len, 10000), "gog parses");
    uint32_t product = pc5_json_item(&json, pc5_json_get(&json, 0, "products"), 0);
    pc5_json_text(&json, pc5_json_get(&json, product, "coverVertical"), text, sizeof(text));
    CHECK(!strcmp(text, "https://images.gog-statics.com/e19cac8a80476f260cc9477d54230e406107f2f61a983239af4a79f3aa84a5cc.jpg"),
          "gog cover: %s", text);
    pc5_json_free(&json);
    pc5_buf_free(&data);
}

/* ---- names and the cover search --------------------------------------------------------------- */

static void test_names(void)
{
    /* Text for and from the console's keyboard (UTF-16), every kind of character there and back. */
    {
        uint16_t wide[16];
        char back[64];
        const char *text = "A\xc3\xa9\xe2\x82\xac\xf0\x9f\x8e\xae";   /* A, e acute, the euro, a game controller */
        CHECK(pc5_utf16_from_utf8(wide, 16, text) == 5 && wide[0] == 'A' && wide[1] == 0xe9 && wide[2] == 0x20ac &&
                  wide[3] == 0xd83c && wide[4] == 0xdfae && !wide[5],
              "UTF-16: %04x %04x %04x %04x %04x", wide[0], wide[1], wide[2], wide[3], wide[4]);
        pc5_utf8_from_utf16(back, sizeof(back), wide);
        CHECK(!strcmp(back, text), "and back");
        CHECK(pc5_utf16_from_utf8(wide, 4, text) == 3 && wide[2] == 0x20ac && !wide[3], "cut to fit, not in a pair");
        CHECK(pc5_utf16_from_utf8(wide, 16, "\xff\xc3x") == 3 && wide[0] == 0xfffd && wide[1] == 0xfffd && wide[2] == 'x',
              "a broken byte is U+FFFD");
        CHECK(pc5_utf16_from_utf8(wide, 16, "\xc0\xaf") == 1 && wide[0] == 0xfffd, "an overlong form too");
        uint16_t lone[] = { 'a', 0xd800, 'b', 0 };
        pc5_utf8_from_utf16(back, sizeof(back), lone);
        CHECK(!strcmp(back, "a\xef\xbf\xbd" "b"), "a lone surrogate is U+FFFD");
        uint16_t euro[] = { 'x', 0x20ac, 0 };
        pc5_utf8_from_utf16(back, 4, euro);
        CHECK(!strcmp(back, "x"), "cut before a character that doesn't fit: %s", back);
    }
    char q[3][PC5_NAME];
    Pc5CoverHint hint = { .folder = "Neon.Drift.Complete.Edition.v1.2.0-GOG", .product = "Neon Drift: Complete Edition",
                          .program = "NeonDrift" };
    int n = pc5_cover_queries(&hint, q);

    CHECK(n == 3, "three queries, got %d", n);
    CHECK(n > 0 && !strcmp(q[0], "Neon Drift: Complete Edition"), "product first: %s", q[0]);
    CHECK(n > 1 && !strcmp(q[1], "Neon Drift Complete Edition"), "folder cleaned: %s", n > 1 ? q[1] : "");
    CHECK(n > 2 && !strcmp(q[2], "Neon Drift"), "program split: %s", n > 2 ? q[2] : "");
    /* A scene or repack release's name: its group, version and tags out, edition words kept. */
    Pc5CoverHint scene = { .folder = "Dynasty.Warriors.Origins.v1.0.1.1-P2P" };
    n = pc5_cover_queries(&scene, q);
    CHECK(n == 1 && !strcmp(q[0], "Dynasty Warriors Origins"), "a release's group out: %s", n ? q[0] : "");
    Pc5CoverHint repack = { .folder = "Elden Ring - Deluxe Edition [FitGirl Repack] MULTi12 Build.12345 incl DLC" };
    n = pc5_cover_queries(&repack, q);
    CHECK(n == 1 && !strcmp(q[0], "Elden Ring Deluxe Edition"), "a repack's tags out, the edition kept: %s", n ? q[0] : "");
    Pc5CoverHint codex = { .folder = "Some_Game-CODEX", .name = "Some Game: The Real Name" };
    n = pc5_cover_queries(&codex, q);
    CHECK(n == 2 && !strcmp(q[0], "Some Game: The Real Name") && !strcmp(q[1], "Some Game"),
          "the store's name first, then the folder's: %s / %s", n ? q[0] : "", n > 1 ? q[1] : "");
    Pc5CoverHint unity = { .folder = "HalfLife2", .product = "Unity", .program = "hl2" };
    n = pc5_cover_queries(&unity, q);
    CHECK(n >= 1 && !strcmp(q[0], "Half Life 2"), "an engine's name is skipped: %s", q[0]);
    CHECK(pc5_cover_similarity("Grand Theft Auto IV", "Grand Theft Auto IV: The Complete Edition") >= 95, "editions ignored");
    CHECK(pc5_cover_similarity("GTA IV", "Grand Theft Auto IV") >= 90, "initials: %d", pc5_cover_similarity("GTA IV", "Grand Theft Auto IV"));
    CHECK(pc5_cover_similarity("Neon Drift", "The Witcher 2: Assassins of Kings") < 20, "unrelated");
    CHECK(pc5_cover_similarity("Neon Drift", "Neon Drift 2") >= 60 &&
          pc5_cover_similarity("Neon Drift", "Neon Drift 2") < pc5_cover_similarity("Neon Drift", "Neon Drift"),
          "a sequel scores lower");
    char encoded[64];
    pc5_url_encode("Dust & Dawn: 2", encoded, sizeof(encoded));
    CHECK(!strcmp(encoded, "Dust%20%26%20Dawn%3A%202"), "url encode: %s", encoded);
}

typedef struct FakeNet {
    int offline;
    int requests;
    char last[1024];
    const char *release;     /* GitHub's answer about the newest PC5, or NULL: none published */
    /* the release's zip, for downloads */
    char zip[PC5_PATH];
    int download_status;     /* 0: 200 */
    int corrupt;             /* one byte of the download changed */
    uint64_t gate_bytes;     /* the download waits there while gate is set */
    volatile int gate, at_gate;
    int downloads;
    /* the release's update zip, and how often each zip was downloaded */
    char update_zip[PC5_PATH];
    int zip_downloads, update_downloads;
    /* SteamGridDB: the Authorization asked with last, how many requests it had, and a status
     * it answers everything with (0: as asked) */
    char authorization[128];
    int griddb_requests, griddb_status;
    int no_steam_heroes;     /* Steam has no library hero for any game */
} FakeNet;

/* One request at a time, as the console's network takes them (pc5_net.c): PC5 asks GitHub on
 * a thread of its own as it opens, while the screens may ask for a cover. */
static pthread_mutex_t fake_net_lock = PTHREAD_MUTEX_INITIALIZER;
static int fake_get_unlocked(void *context, const char *url, Pc5Buf *out, size_t max, int *status);

static int fake_get(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    pthread_mutex_lock(&fake_net_lock);
    int rc = fake_get_unlocked(context, url, out, max, status);
    pthread_mutex_unlock(&fake_net_lock);
    return rc;
}

static int fake_get_unlocked(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    FakeNet *net = context;
    char file[PC5_PATH] = "";

    net->requests++;
    pc5_copy(net->last, sizeof(net->last), url);
    out->len = 0;
    if (net->offline) return -1;
    *status = 200;
    if (net->no_steam_heroes && (strstr(url, "library_hero") || strstr(url, "IStoreBrowseService"))) {
        *status = 404;
        return 0;
    }
    if (!strcmp(url, PC5_RELEASES_API) || !strcmp(url, PC5_RELEASES_LIST_API)) {
        if (!net->release) { *status = 404; return pc5_buf_puts(out, "{\"message\":\"Not Found\"}"); }
        return pc5_buf_puts(out, net->release);
    }
    if (!strncmp(url, "https://store.steampowered.com/api/storesearch/?term=", 53)) {
        if (strstr(url, "Neon")) path(file, sizeof(file), "%s/steam-search.json", fixtures);
        else return pc5_buf_puts(out, "{\"total\":0,\"items\":[]}");
    } else if (!strncmp(url, "https://catalog.gog.com/v1/catalog?query=like:", 46)) {
        path(file, sizeof(file), "%s/gog-catalog.json", fixtures);
    } else if (!strncmp(url, "https://www.steamgriddb.com/", 27)) {
        *status = 401;   /* the API without its key */
        return pc5_buf_puts(out, "{\"success\":false,\"errors\":[\"Authentication required\"]}");
    } else if (!strncmp(url, "https://cdn2.steamgriddb.com/grid/", 34)) {
        path(file, sizeof(file), "%s/cover-04.png", covers);
    } else if (!strncmp(url, "https://cdn2.steamgriddb.com/hero/", 34)) {
        path(file, sizeof(file), "%s/wide.png", covers);
    } else if (!strncmp(url, "https://www.pcgamingwiki.com/w/api.php?", 39)) {
        if (!strstr(url, "generator=search") || !strstr(url, "rvslots=main") || !strstr(url, "formatversion=2")) {
            *status = 400;
            return 0;
        }
        path(file, sizeof(file), "%s/pcgamingwiki.json", fixtures);
    } else if (!strcmp(url, "https://www.pcgamingwiki.com/wiki/Special:FilePath/Neon%20Drift%20cover.jpg")) {
        path(file, sizeof(file), "%s/cover-02.png", covers);
    } else if (!strncmp(url, "https://www.wikidata.org/w/api.php?action=wbsearchentities&", 59)) {
        path(file, sizeof(file), "%s/wikidata-search.json", fixtures);
    } else if (!strncmp(url, "https://www.wikidata.org/w/api.php?action=wbgetentities&", 56)) {
        if (!strstr(url, "ids=Q900111%7CQ900222%7CQ900333") || !strstr(url, "props=claims%7Clabels")) { *status = 400; return 0; }
        path(file, sizeof(file), "%s/wikidata-entities.json", fixtures);
    } else if (!strcmp(url, "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/901003/library_600x900_2x.jpg")) {
        path(file, sizeof(file), "%s/cover-03.png", covers);
    } else if (!strncmp(url, "https://api.steampowered.com/IStoreBrowseService/GetItems/v1/?input_json=", 73)) {
        path(file, sizeof(file), "%s/steam-items.json", fixtures);
    } else if (!strcmp(url, "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/901001/0a1b2c3d/library_600x900_2x.jpg?t=1700000000")) {
        path(file, sizeof(file), "%s/cover-00.png", covers);
    } else if (!strcmp(url, "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/901002/library_600x900_2x.jpg")) {
        path(file, sizeof(file), "%s/cover-01.png", covers);
    } else if (!strcmp(url, "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/901001/library_hero.jpg?t=1700000000")) {
        path(file, sizeof(file), "%s/wide.png", covers);   /* the hero, by the name the asset list gives */
    } else if (strstr(url, "images.gog-statics.com")) {
        path(file, sizeof(file), "%s/box.jpg", covers);
    } else {
        *status = 404;   /* e.g. the plain library picture of a newer app */
        return 0;
    }
    if (pc5_read_file(file, out, max)) { *status = 500; return 0; }
    return 0;
}

#define TEST_GRIDDB_KEY "0123456789abcdef0123456789abcdef"

/* SteamGridDB's API, which wants "Bearer <key>": its search, and the grids and heroes of the
 * made-up game 5001 (Steam app 901001). */
static int fake_get_authorized_unlocked(void *context, const char *url, const char *authorization, Pc5Buf *out,
                                        size_t max, int *status);

static int fake_get_authorized(void *context, const char *url, const char *authorization, Pc5Buf *out, size_t max,
                               int *status)
{
    pthread_mutex_lock(&fake_net_lock);
    int rc = fake_get_authorized_unlocked(context, url, authorization, out, max, status);
    pthread_mutex_unlock(&fake_net_lock);
    return rc;
}

static int fake_get_authorized_unlocked(void *context, const char *url, const char *authorization, Pc5Buf *out,
                                        size_t max, int *status)
{
    FakeNet *net = context;
    char file[PC5_PATH] = "";
    const char *api = "https://www.steamgriddb.com/api/v2/", *plain =
        "&types=static&mimes=image%2Fpng%2Cimage%2Fjpeg&nsfw=false&humor=false&epilepsy=false";

    if (strncmp(url, api, strlen(api))) return fake_get_unlocked(context, url, out, max, status);   /* the key goes nowhere else */
    net->requests++;
    net->griddb_requests++;
    pc5_copy(net->last, sizeof(net->last), url);
    pc5_copy(net->authorization, sizeof(net->authorization), authorization);
    out->len = 0;
    if (net->offline) return -1;
    url += strlen(api);
    if (strcmp(authorization, "Bearer " TEST_GRIDDB_KEY)) {
        *status = 401;
        return pc5_buf_puts(out, "{\"success\":false,\"errors\":[\"Invalid API key\"]}");
    }
    if (net->griddb_status) {
        *status = net->griddb_status;
        return pc5_buf_puts(out, "not json");
    }
    *status = 200;
    if (!strncmp(url, "search/autocomplete/", 20)) {
        if (!strncmp(url + 20, "Neon", 4)) path(file, sizeof(file), "%s/griddb-search.json", fixtures);
        else return pc5_buf_puts(out, "{\"success\":true,\"data\":[]}");
    } else if ((!strncmp(url, "grids/steam/901001?", 19) || !strncmp(url, "grids/game/5001?", 16)) &&
               strstr(url, "?dimensions=600x900%2C660x930&") && strstr(url, plain)) {
        path(file, sizeof(file), "%s/griddb-grids.json", fixtures);
    } else if ((!strncmp(url, "grids/steam/901001?", 19) || !strncmp(url, "grids/game/5001?", 16)) &&
               strstr(url, "?dimensions=512x512%2C1024x1024&") && strstr(url, plain)) {
        path(file, sizeof(file), "%s/griddb-squares.json", fixtures);
    } else if ((!strncmp(url, "heroes/steam/901001?", 20) || !strncmp(url, "heroes/game/5001?", 17)) &&
               strstr(url, "?dimensions=1920x620%2C3840x1240&") && strstr(url, plain)) {
        path(file, sizeof(file), "%s/griddb-heroes.json", fixtures);
    } else {
        *status = 404;
        return pc5_buf_puts(out, "{\"success\":false,\"errors\":[\"Game not found\"]}");
    }
    if (pc5_read_file(file, out, max)) { *status = 500; return 0; }
    return 0;
}

#define TEST_ZIP_URL "https://github.com/bornaradusin/PC5/releases/download/v99.0.0/PPSA11018.zip"
#define TEST_UPDATE_URL "https://github.com/bornaradusin/PC5/releases/download/v99.0.0/PPSA11018-update.zip"

/* GitHub's download of the release's zip or update zip: a piece at a time, as pc5_net_download gives it. */
static int fake_download(void *context, const char *url, const Pc5Sink *sink, int *status)
{
    FakeNet *net = context;
    Pc5Buf zip = { 0 };
    int result = 0;

    net->downloads++;
    *status = 0;
    if (net->offline) return -1;
    const char *file = !strcmp(url, TEST_ZIP_URL) ? net->zip : !strcmp(url, TEST_UPDATE_URL) ? net->update_zip : NULL;
    if (file == net->zip) net->zip_downloads++;
    if (file && file == net->update_zip) net->update_downloads++;
    if (!file || !file[0] || pc5_read_file(file, &zip, 64u << 20)) { *status = 404; return 0; }
    *status = net->download_status ? net->download_status : 200;
    if (*status != 200) goto out;
    if (net->corrupt && zip.len > 400) zip.data[zip.len / 3] ^= 0x5a;
    if (sink->begin && sink->begin(sink->context, zip.len)) { result = -1; goto out; }
    for (size_t at = 0; at < zip.len;) {
        if (net->gate && net->gate_bytes && at >= net->gate_bytes) {
            net->at_gate = 1;
            while (net->gate) usleep(1000);
        }
        if (sink->stop && sink->stop(sink->context)) { result = -1; goto out; }
        size_t n = zip.len - at < 7000 ? zip.len - at : 7000;
        if (net->gate && at < net->gate_bytes && n > net->gate_bytes - at) n = (size_t)(net->gate_bytes - at);   /* up to the gate */
        if (sink->write(sink->context, zip.data + at, n)) { result = -1; goto out; }
        at += n;
    }
out:
    pc5_buf_free(&zip);
    return result;
}

/* Square pictures for a game's tile: Steam to know the game, then SteamGridDB's square grids
 * alone, each a choice with its icon; nothing without a key. */
static void test_icon_search(void)
{
    FakeNet net = { 0 };
    Pc5Http http = { &net, fake_get, NULL, fake_get_authorized, NULL };
    Pc5CoverSearch *search = pc5_alloc(sizeof(*search));
    Pc5CoverHint hint = { .folder = "NeonDrift", .product = "Neon Drift: Complete Edition", .program = "NeonDrift",
                          .icons = 1 };
    Pc5Image icon = { 0 };
    int icons = 0, first = -1;

    pc5_cover_search_start(search, &hint);
    while (pc5_cover_search_step(search, &http)) {}
    for (int i = 0; i < search->count; i++) icons += search->choices[i].icon[0] != 0;
    CHECK(!icons && net.griddb_requests == 0, "no key: no square pictures, SteamGridDB not asked");

    pc5_copy(hint.steamgriddb_key, sizeof(hint.steamgriddb_key), TEST_GRIDDB_KEY);
    net.requests = net.griddb_requests = 0;
    pc5_cover_search_start(search, &hint);
    while (pc5_cover_search_step(search, &http)) {}
    icons = 0;
    for (int i = 0; i < search->count; i++) {
        const Pc5CoverChoice *choice = &search->choices[i];
        CHECK(strcmp(choice->source, "GOG") && strcmp(choice->source, "PCGamingWiki") && strcmp(choice->source, "Wikidata"),
              "only Steam and SteamGridDB asked: %s", choice->source);
        if (!choice->icon[0]) continue;
        icons++;
        if (first < 0) first = i;
        CHECK(!strcmp(choice->source, "SteamGridDB") && !strcmp(choice->icon, choice->url) &&
              !strstr(choice->icon, "notsquare"), "a square one: %s", choice->icon);
    }
    CHECK(icons == 2 && net.griddb_requests == 1 && strstr(net.last, "dimensions=512x512%2C1024x1024"),
          "two square pictures in one request: %d %d %s", icons, net.griddb_requests, net.last);
    CHECK(first == 0 && strstr(search->choices[0].icon, "91sq1024"), "SteamGridDB's best first, ahead of Steam's covers");
    CHECK(!pc5_icon_fetch(&search->choices[first], &http, &icon) && icon.w == PC5_ICON_SIZE && icon.h == PC5_ICON_SIZE,
          "made a tile picture: %dx%d", icon.w, icon.h);
    pc5_image_free(&icon);
    {
        Pc5CoverChoice none = { .source = "Steam", .url = "https://example.invalid/cover.jpg" };
        CHECK(pc5_icon_fetch(&none, &http, &icon) == -1 && !icon.px, "a choice without a square picture: none");
    }
    pc5_free(search);
}

static void test_cover_search(void)
{
    FakeNet net = { 0 };
    Pc5Http http = { &net, fake_get, NULL, fake_get_authorized, NULL };
    Pc5CoverSearch search;
    Pc5CoverHint hint = { .folder = "NeonDrift", .product = "Neon Drift: Complete Edition", .program = "NeonDrift" };
    Pc5Image cover;

    pc5_cover_search_start(&search, &hint);
    int steps = 0;
    while (pc5_cover_search_step(&search, &http) && steps < 20) steps++;
    CHECK(search.answered >= 3, "sources answered: %d", search.answered);
    CHECK(search.count >= 3, "choices: %d", search.count);
    CHECK(search.count && !strcmp(search.choices[0].source, "Steam") && search.choices[0].steam_appid == 901001,
          "Steam's exact game first: %s %u", search.choices[0].source, search.choices[0].steam_appid);
    int has_witcher = 0, has_soundtrack = 0;
    for (int i = 0; i < search.count; i++) {
        has_witcher |= strstr(search.choices[i].title, "Witcher") != NULL;
        has_soundtrack |= strstr(search.choices[i].title, "Soundtrack") != NULL;
        CHECK(strcmp(search.choices[i].source, "SteamGridDB"), "SteamGridDB without a key");
        CHECK(!strstr(search.choices[i].url, "wikipedia") && !strstr(search.choices[i].url, "wikimedia"),
              "no picture from Wikipedia: %s", search.choices[i].url);
    }
    CHECK(net.griddb_requests == 0 && search.griddb_status == 0, "SteamGridDB not asked without a key");
    CHECK(!has_witcher, "an unrelated GOG game was kept");
    CHECK(!has_soundtrack, "an unrelated Steam app was kept");
    /* The plain library picture is missing (newer app): the asset list gives the real one. */
    CHECK(!pc5_cover_fetch(&search.choices[0], &http, &cover), "Steam cover through GetItems");
    CHECK(cover.w == PC5_COVER_WIDTH && cover.h == PC5_COVER_HEIGHT, "cover size %dx%d", cover.w, cover.h);
    CHECK(strstr(net.last, "0a1b2c3d/library_600x900_2x.jpg"), "fetched the hashed name: %s", net.last);
    pc5_image_free(&cover);

    /* A wide picture sits whole on a blurred copy of itself. */
    {
        Pc5CoverChoice wide = { .source = "SteamGridDB", .url = "https://cdn2.steamgriddb.com/hero/82small.jpg" };
        CHECK(!pc5_cover_fetch(&wide, &http, &cover), "a wide picture");
        /* top rows are the darkened blur, the middle the picture */
        uint32_t top = cover.px ? cover.px[5 * cover.w + cover.w / 2] : 0xffffffffu;
        CHECK(((top >> 16) & 255) < 200 && ((top >> 8) & 255) < 200, "blurred and darkened above");
        pc5_image_free(&cover);
    }

    /* SteamGridDB, with a key: by the Steam app Steam's search found (no search of its own),
     * its covers after Steam's and before GOG's, each with a background, 1920x620 first. */
    {
        Pc5CoverHint keyed = hint;
        int first = -1, gog = -1, steam = -1, griddb = 0;
        pc5_copy(keyed.steamgriddb_key, sizeof(keyed.steamgriddb_key), TEST_GRIDDB_KEY);
        net.griddb_requests = 0;
        pc5_cover_search_start(&search, &keyed);
        while (pc5_cover_search_step(&search, &http)) {}
        for (int i = 0; i < search.count; i++) {
            const Pc5CoverChoice *choice = &search.choices[i];
            if (!strcmp(choice->source, "SteamGridDB")) {
                griddb++;
                if (first < 0) first = i;
                CHECK(!strcmp(choice->title, search.choices[0].title) && choice->steam_appid == 901001 &&
                      !strncmp(choice->url, "https://cdn2.steamgriddb.com/grid/", 34), "SteamGridDB's cover: %s %s",
                      choice->title, choice->url);
                CHECK(!strncmp(choice->background, "https://cdn2.steamgriddb.com/hero/", 34), "with a background: %s",
                      choice->background);
            }
            if (!strcmp(choice->source, "GOG") && gog < 0) gog = i;
            if (!strcmp(choice->source, "Steam") && steam < 0) steam = i;
        }
        CHECK(griddb == 3 && net.griddb_requests == 2 && search.griddb_status == 200 &&
              !strcmp(net.authorization, "Bearer " TEST_GRIDDB_KEY), "3 covers in 2 requests: %d, %d, %s", griddb,
              net.griddb_requests, net.authorization);
        CHECK(steam == 0 && first > steam && (gog < 0 || first < gog), "Steam, SteamGridDB, GOG: %d %d %d", steam, first, gog);
        CHECK(first >= 0 && strstr(search.choices[first].url, "/71a2b3.png") &&
              strstr(search.choices[first].background, "/82small.jpg"), "the best first, its 1920x620 background");
        if (first >= 0) {
            CHECK(!pc5_cover_fetch(&search.choices[first], &http, &cover), "SteamGridDB's picture");
            CHECK(cover.w == PC5_COVER_WIDTH && cover.h == PC5_COVER_HEIGHT, "made a cover: %dx%d", cover.w, cover.h);
            pc5_image_free(&cover);
            Pc5Image background = { 0 };
            CHECK(!pc5_background_fetch(search.choices[first].background, 0, &http, &background) &&
                  background.w == 960 && background.h == 540, "and its background: %dx%d", background.w, background.h);
            pc5_image_free(&background);
        }

        /* Steam turned off: SteamGridDB's own search, its best match (not the sequel). */
        keyed.off = PC5_PICTURES_STEAM;
        net.griddb_requests = 0;
        pc5_cover_search_start(&search, &keyed);
        while (pc5_cover_search_step(&search, &http)) {}
        griddb = 0;
        for (int i = 0; i < search.count; i++) griddb += !strcmp(search.choices[i].source, "SteamGridDB");
        CHECK(griddb == 3 && net.griddb_requests == 3 && search.griddb_game == 5001 && !search.griddb_app &&
              !strcmp(search.griddb_title, "Neon Drift"), "by name: %d covers, %d requests, game %u", griddb,
              net.griddb_requests, (unsigned)search.griddb_game);

        /* A key refused, too many requests, an answer that isn't JSON, no network: the other
         * sources' covers all the same. */
        static const int answers[] = { 401, 429, 200, 500 };
        for (int a = 0; a < 4; a++) {
            Pc5CoverHint other = hint;
            pc5_copy(other.steamgriddb_key, sizeof(other.steamgriddb_key), a ? TEST_GRIDDB_KEY : "not-the-key");
            net.griddb_status = a ? answers[a] : 0;
            pc5_cover_search_start(&search, &other);
            while (pc5_cover_search_step(&search, &http)) {}
            griddb = 0;
            for (int i = 0; i < search.count; i++) griddb += !strcmp(search.choices[i].source, "SteamGridDB");
            CHECK(!griddb && search.count >= 3 && !strcmp(search.choices[0].source, "Steam") &&
                  search.griddb_status == answers[a], "SteamGridDB answering %d: %d choices, status %d", answers[a],
                  search.count, search.griddb_status);
            net.griddb_status = 0;
        }
        /* Off in the settings: not asked, key or not. */
        keyed.off = PC5_PICTURES_STEAMGRIDDB;
        net.griddb_requests = 0;
        pc5_cover_search_start(&search, &keyed);
        while (pc5_cover_search_step(&search, &http)) {}
        CHECK(!net.griddb_requests, "SteamGridDB off: not asked");
        /* No way to send a key (a platform without it): left out. */
        Pc5Http plain = { &net, fake_get, NULL, NULL, NULL };
        keyed.off = 0;
        pc5_cover_search_start(&search, &keyed);
        while (pc5_cover_search_step(&search, &plain)) {}
        griddb = 0;
        for (int i = 0; i < search.count; i++) griddb += !strcmp(search.choices[i].source, "SteamGridDB");
        CHECK(!griddb && search.count >= 3, "no authorized GET: SteamGridDB left out, the others there");
    }

    /* PCGamingWiki: the page's infobox cover, its Steam app's hero the background; Wikidata:
     * its items' Steam apps, an app Steam's search found already once. */
    {
        int pcgw = -1, wikidata = -1, steam = 0;
        for (int i = 0; i < search.count; i++) {
            if (!strcmp(search.choices[i].source, "PCGamingWiki")) pcgw = i;
            if (!strcmp(search.choices[i].source, "Wikidata")) wikidata = i;
            steam += strstr(search.choices[i].url, "/901001/library_600x900_2x.jpg") != NULL;
            CHECK(!strstr(search.choices[i].title, "Road Kings"), "an unrelated PCGamingWiki page kept");
        }
        CHECK(pcgw >= 0 && !strcmp(search.choices[pcgw].title, "Neon Drift") &&
              !strcmp(search.choices[pcgw].url, "https://www.pcgamingwiki.com/wiki/Special:FilePath/Neon%20Drift%20cover.jpg") &&
              search.choices[pcgw].steam_appid == 901001 && strstr(search.choices[pcgw].background, "/901001/library_hero.jpg"),
              "PCGamingWiki's cover: %s", pcgw >= 0 ? search.choices[pcgw].url : "none");
        CHECK(wikidata >= 0 && search.choices[wikidata].steam_appid == 901003 &&
              !strcmp(search.choices[wikidata].title, "Neon Drift: Overdrive"), "Wikidata's other app");
        CHECK(steam == 1, "one choice for one Steam picture: %d", steam);
        if (pcgw >= 0) {
            CHECK(!pc5_cover_fetch(&search.choices[pcgw], &http, &cover), "PCGamingWiki's picture");
            pc5_image_free(&cover);
        }
        if (wikidata >= 0) {
            CHECK(!pc5_cover_fetch(&search.choices[wikidata], &http, &cover), "Wikidata's app's picture");
            pc5_image_free(&cover);
        }
    }

    /* Sources turned off aren't asked. */
    {
        Pc5CoverHint some = hint;
        some.off = PC5_PICTURES_STEAM | PC5_PICTURES_PCGAMINGWIKI | PC5_PICTURES_WIKIDATA;   /* SteamGridDB: no key */
        net.requests = 0;
        pc5_cover_search_start(&search, &some);
        while (pc5_cover_search_step(&search, &http)) {}
        int others = 0;
        for (int i = 0; i < search.count; i++) others += strcmp(search.choices[i].source, "GOG") != 0;
        CHECK(net.requests == 1 && strstr(net.last, "https://catalog.gog.com/") && !others,
              "only GOG: %d requests, %d others, %s", net.requests, others, net.last);
        some.off = (1u << PC5_PICTURE_SOURCES) - 1;
        some.steam_appid = 901002;
        net.requests = 0;
        pc5_cover_search_start(&search, &some);
        while (pc5_cover_search_step(&search, &http)) {}
        CHECK(net.requests == 0 && search.count == 0 && search.answered, "all off: nothing asked, nothing found, done");
        CHECK(!strcmp(pc5_picture_source_name(1), "SteamGridDB") && !strcmp(pc5_picture_source_key(1), "steamgriddb") &&
              !strcmp(pc5_picture_source_name(3), "PCGamingWiki") && !strcmp(pc5_picture_source_key(4), "wikidata") &&
              !pc5_picture_source_name(5)[0], "the sources' names");
    }

    /* A steam_appid.txt is taken at its word. */
    Pc5CoverHint known = { .folder = "Whatever", .steam_appid = 901002 };
    pc5_cover_search_start(&search, &known);
    while (pc5_cover_search_step(&search, &http)) {}
    CHECK(search.count && search.choices[0].steam_appid == 901002 && search.choices[0].score == 1000, "appid first");

    /* Offline: nothing answers, nothing is chosen. */
    net.offline = 1;
    pc5_cover_search_start(&search, &hint);
    while (pc5_cover_search_step(&search, &http)) {}
    CHECK(search.count == 0 && search.answered == 0, "offline: %d choices %d answered", search.count, search.answered);
}

/* ---- PE files --------------------------------------------------------------------------------- */

static void test_pe(void)
{
    char file[PC5_PATH];
    Pc5PeInfo pe;
    Pc5Image icon;

    {
        /* An Unreal Engine 5 program that loads Direct3D 12 itself. */
        char ue[PC5_PATH], other[PC5_PATH];
        path(ue, sizeof(ue), "%s/ue5/Game/Binaries/Win64/Game-Win64-Shipping.exe", work);
        write_text(ue, "MZ ... D3D12RHI d3d12.dll ...");
        path(other, sizeof(other), "%s/ue5/Game-Win64-Shipping.exe", work);
        write_text(other, "MZ ... D3D12RHI d3d12.dll ...");
        CHECK(pc5_pe_unreal_d3d12(ue, PC5_IMPORT_D3D11) && pc5_pe_unreal_d3d12(ue, PC5_IMPORT_DXGI),
              "an Unreal program naming d3d12.dll draws with Direct3D 12");
        CHECK(!pc5_pe_unreal_d3d12(ue, PC5_IMPORT_D3D12 | PC5_IMPORT_D3D11) && !pc5_pe_unreal_d3d12(ue, PC5_IMPORT_D3D9) &&
              !pc5_pe_unreal_d3d12(other, PC5_IMPORT_D3D11), "not one importing it, a Direct3D 9 one, or one elsewhere");
        CHECK(pc5_pe_unreal_d3d12("Game\\Binaries\\Win64\\missing.exe", PC5_IMPORT_D3D11) == 0, "nor a missing one");
        write_text(ue, "MZ ... d3d11.dll only ...");
        CHECK(!pc5_pe_unreal_d3d12(ue, PC5_IMPORT_D3D11), "nor one that doesn't name it");
        CHECK(pc5_pe_unreal_d3d12("Marvels SpiderMan Remastered/Spider-Man.exe", PC5_IMPORT_D3D11) &&
                  pc5_pe_unreal_d3d12("C:\\Games\\Miles\\MilesMorales.EXE", PC5_IMPORT_DXGI) &&
                  !pc5_pe_unreal_d3d12("Spider-Man.exe", PC5_IMPORT_D3D9) && !pc5_pe_unreal_d3d12("Other/Spider.exe", PC5_IMPORT_D3D11),
              "Nixxes' Direct3D 12 ports by their program's name, outside Unreal too");
        /* Marvel's Spider-Man Remastered installed before 2.1.4: at Play, its program's own
         * imports name only Vulkan (vulkan-1.dll), and Auto gave it Wine's d3d12 beside DXVK's
         * dxgi ("D3D12 not supported"). */
        CHECK(pc5_pe_unreal_d3d12("Marvels SpiderMan Remastered/Spider-Man.exe", PC5_IMPORT_VULKAN) &&
                  pc5_pe_unreal_d3d12("C:\\Games\\Miles\\MilesMorales.exe", 0) &&
                  !pc5_pe_unreal_d3d12("Other/Game.exe", PC5_IMPORT_VULKAN) && !pc5_pe_unreal_d3d12(ue, PC5_IMPORT_VULKAN),
              "Spider-Man by its name whatever its own imports name, no other program without Direct3D");
        /* Resident Evil 4 (2023): its protected program shows only dxgi.dll; with its engine's
         * data beside it, Direct3D 12. Not the 2007 port's RE4.exe (Direct3D 9, no such data),
         * nor a re4.exe without the data. */
        {
            char re4[PC5_PATH], pak[PC5_PATH], lone[PC5_PATH];
            path(re4, sizeof(re4), "%s/re4-2023/re4.exe", work);
            write_text(re4, "MZ ... dxgi.dll ...");
            path(pak, sizeof(pak), "%s/re4-2023/RE_CHUNK_000.PAK", work);
            write_text(pak, "chunk");
            path(lone, sizeof(lone), "%s/re4-2007/RE4.exe", work);
            write_text(lone, "MZ ... d3d9.dll ...");
            CHECK(pc5_pe_unreal_d3d12(re4, PC5_IMPORT_DXGI) && pc5_pe_unreal_d3d12(re4, 0) &&
                      !pc5_pe_unreal_d3d12(re4, PC5_IMPORT_D3D9) && !pc5_pe_unreal_d3d12(lone, PC5_IMPORT_DXGI) &&
                      !pc5_pe_unreal_d3d12(lone, PC5_IMPORT_D3D9),
                  "Resident Evil 4 (2023) by its name and its engine's data, not the 2007 port");
            /* Resident Evil Village (#861): same RE Engine dynamic Direct3D 12 load. */
            char re8[PC5_PATH], re8_pak[PC5_PATH], re8_lone[PC5_PATH];
            path(re8, sizeof(re8), "%s/re8-village/re8.exe", work);
            write_text(re8, "MZ ... dxgi.dll ...");
            path(re8_pak, sizeof(re8_pak), "%s/re8-village/re_chunk_000.pak", work);
            write_text(re8_pak, "chunk");
            path(re8_lone, sizeof(re8_lone), "%s/re8-empty/re8.exe", work);
            write_text(re8_lone, "MZ ... dxgi.dll ...");
            CHECK(pc5_pe_unreal_d3d12(re8, PC5_IMPORT_DXGI) && pc5_pe_unreal_d3d12(re8, 0) &&
                      !pc5_pe_unreal_d3d12(re8, PC5_IMPORT_D3D9) && !pc5_pe_unreal_d3d12(re8_lone, PC5_IMPORT_DXGI),
                  "Resident Evil Village (#861) by re8.exe and re_chunk_000.pak");
            /* Resident Evil Requiem (#915): same RE Engine dynamic Direct3D 12 load. */
            char re9[PC5_PATH], re9_pak[PC5_PATH];
            path(re9, sizeof(re9), "%s/re9-requiem/re9.exe", work);
            write_text(re9, "MZ ... dxgi.dll ...");
            path(re9_pak, sizeof(re9_pak), "%s/re9-requiem/re_chunk_000.pak", work);
            write_text(re9_pak, "chunk");
            CHECK(pc5_pe_unreal_d3d12(re9, PC5_IMPORT_DXGI) && pc5_pe_unreal_d3d12(re9, 0) &&
                      !pc5_pe_unreal_d3d12(re9, PC5_IMPORT_D3D9),
                  "Resident Evil Requiem (#915) by re9.exe and re_chunk_000.pak");
        }
        /* Red Dead Redemption 2 (#874): Microsoft's Direct3D 12 for Windows 7 beside it
         * (12on7\D3D12.DLL), whatever its imports show short of Direct3D 12; not a program
         * with only the folder, nor one elsewhere. */
        {
            char rdr2[PC5_PATH], on7[PC5_PATH], bare[PC5_PATH], bare_dir[PC5_PATH];
            path(rdr2, sizeof(rdr2), "%s/rdr2/RDR2.exe", work);
            write_text(rdr2, "MZ ... d3d9.dll vulkan-1.dll ...");
            path(on7, sizeof(on7), "%s/rdr2/12on7/D3D12.DLL", work);
            write_text(on7, "MZ");
            path(bare, sizeof(bare), "%s/rdr2-bare/RDR2.exe", work);
            write_text(bare, "MZ ... d3d9.dll vulkan-1.dll ...");
            path(bare_dir, sizeof(bare_dir), "%s/rdr2-bare/12on7/readme.txt", work);
            write_text(bare_dir, "no dll");
            CHECK(pc5_pe_unreal_d3d12(rdr2, PC5_IMPORT_D3D9 | PC5_IMPORT_VULKAN) && pc5_pe_unreal_d3d12(rdr2, PC5_IMPORT_DXGI) &&
                      pc5_pe_unreal_d3d12(rdr2, 0) && !pc5_pe_unreal_d3d12(rdr2, PC5_IMPORT_D3D12 | PC5_IMPORT_D3D9) &&
                      !pc5_pe_unreal_d3d12(bare, PC5_IMPORT_D3D9) && !pc5_pe_unreal_d3d12(bare, PC5_IMPORT_DXGI),
                  "a program with 12on7\\D3D12.dll beside it draws with Direct3D 12 (#874)");
            CHECK(pc5_api_from_imports(pc5_pe_unreal_d3d12(rdr2, PC5_IMPORT_D3D9 | PC5_IMPORT_VULKAN)
                                           ? PC5_IMPORT_D3D9 | PC5_IMPORT_VULKAN | PC5_IMPORT_D3D12
                                           : PC5_IMPORT_D3D9 | PC5_IMPORT_VULKAN) == PC5_API_D3D12,
                  "and so is installed as Direct3D 12 (VKD3D-Proton)");
        }
        /* Another folder of Binaries (Gears Tactics' Steam), but not a 32-bit one's, Binaries
         * itself or a folder only ending in it. */
        char store[PC5_PATH];
        const char *const places[] = { "Binaries/Steam/GearsTactics.exe", "Binaries/Win32/Game.exe", "Binaries/Game.exe",
                                       "MyBinaries/Steam/Game.exe" };
        for (int i = 0; i < 4; i++) {
            path(store, sizeof(store), "%s/ue4/GearGame/%s", work, places[i]);
            write_text(store, "MZ ... D3D12RHI d3d12.dll ...");
            CHECK(pc5_pe_unreal_d3d12(store, PC5_IMPORT_D3D11) == (i == 0), "Unreal in %s", places[i]);
        }
        /* One that doesn't name it where PC5 looks (Gears of War: E-Day's) but ships the
         * Direct3D 12 Agility SDK: its D3D12 folder beside it, any case. */
        char sdk[PC5_PATH];
        path(sdk, sizeof(sdk), "%s/ue5/Game/Binaries/Win64/d3d12/D3D12Core.DLL", work);
        write_text(sdk, "MZ");
        CHECK(pc5_pe_unreal_d3d12(ue, PC5_IMPORT_DXGI), "one with the Agility SDK's D3D12 folder");
        CHECK(!pc5_pe_unreal_d3d12(other, PC5_IMPORT_DXGI), "not outside Binaries\\Win64");
        unlink(sdk);
        /* in its x64 folder, as Gears of War: E-Day ships it */
        path(sdk, sizeof(sdk), "%s/ue5/Game/Binaries/Win64/d3d12/x64/D3D12Core.dll", work);
        write_text(sdk, "MZ");
        CHECK(pc5_pe_unreal_d3d12(ue, PC5_IMPORT_DXGI), "one with D3D12\\x64\\D3D12Core.dll");
        unlink(sdk);
        /* or its export in the program (a real PE file, made by MinGW) */
        char agility[PC5_PATH];
        path(file, sizeof(file), "%s/agility.exe", programs);
        path(agility, sizeof(agility), "%s/ue5/Game/Binaries/Win64/Agility-Win64-Shipping.exe", work);
        copy_file(file, agility);
        CHECK(!pc5_pe_read(agility, &pe) && pe.imports == PC5_IMPORT_DXGI && pc5_pe_unreal_d3d12(agility, pe.imports),
              "one exporting D3D12SDKVersion: %#x", (unsigned)pe.imports);
        path(file, sizeof(file), "%s/game64.exe", programs);
        path(agility, sizeof(agility), "%s/ue5/Game/Binaries/Win64/Plain-Win64-Shipping.exe", work);
        copy_file(file, agility);
        CHECK(!pc5_pe_unreal_d3d12(agility, PC5_IMPORT_D3D11), "and not a Direct3D 11 program without it");
        /* A Godot game: the engine's name in its program, or its data beside it. */
        char godot[PC5_PATH], pck[PC5_PATH];
        path(godot, sizeof(godot), "%s/godot/Mega Game 1.0.exe", work);
        write_text(godot, "MZ ... Godot Engine v4.7.stable ...");
        CHECK(pc5_pe_godot(godot), "a Godot game's program");
        write_text(godot, "MZ ... nothing of the engine ...");
        CHECK(!pc5_pe_godot(godot), "not another program");
        path(pck, sizeof(pck), "%s/godot/Mega Game 1.0.pck", work);
        write_text(pck, "GDPC");
        CHECK(pc5_pe_godot(godot), "a program with its .pck beside it");
        CHECK(!pc5_pe_godot(ue), "nor an Unreal one");
        CHECK(pc5_pe_draws_opengl(godot), "a Godot game draws with OpenGL");
        /* A bgfx program with its OpenGL context code: OpenGL, whatever it names. */
        char bgfx[PC5_PATH];
        path(bgfx, sizeof(bgfx), "%s/bgfx/game.exe", work);
        write_text(bgfx, "MZ ... d3d11.dll d3d12.dll opengl32.dll ... src\\glcontext_wgl.cpp ...");
        CHECK(pc5_pe_draws_opengl(bgfx), "a bgfx program set up for OpenGL");
        write_text(bgfx, "MZ ... d3d11.dll d3d12.dll ... src\\renderer_d3d11.cpp ...");
        CHECK(!pc5_pe_draws_opengl(bgfx), "not a bgfx program without OpenGL");
        CHECK(!pc5_pe_draws_opengl(ue), "nor an Unreal one");
        /* Unreal Engine's Media Foundation video player in a game's program (its module's name in
         * UTF-16): DXVK's d3d11.shareDevice for that game alone, read once per size and time. */
        {
            static const uint8_t named[] = { 'M', 'Z', 0, 0, 'W', 0, 'm', 0, 'f', 0, 'M', 0, 'e', 0, 'd', 0, 'i', 0, 'a', 0, 0, 0 };
            char player[PC5_PATH], plain[PC5_PATH], elsewhere[PC5_PATH], marker[PC5_PATH];
            path(player, sizeof(player), "%s/ue-media/prefixes/thaum/drive_c/Games/T/T/Binaries/Win64/T-Win64-Shipping.exe", work);
            write_text(player, "");
            CHECK(!pc5_write_file(player, named, sizeof(named)), "the player's program written");
            CHECK(pc5_pe_unreal_media_player(player), "an Unreal game with its Media Foundation player");
            CHECK(!pc5_pe_unreal_media_player(ue), "not an Unreal game without it");
            path(plain, sizeof(plain), "%s/ue-media/prefixes/plain/drive_c/Games/P/Binaries/Win64/P-Win64-Shipping.exe", work);
            write_text(plain, "MZ ... WmfMedia, but not as the engine names it ...");
            CHECK(!pc5_pe_unreal_media_player(plain), "not the name in ASCII");
            char root_dir[PC5_PATH];
            path(root_dir, sizeof(root_dir), "%s/ue-media", work);
            path(marker, sizeof(marker), "%s/prefixes/thaum/pc5/media-player.txt", root_dir);
            write_text(marker, "");   /* its prefix's pc5 folder, as an installed game has */
            const char *options = pc5_program_dxvk(root_dir, "thaum", player);
            CHECK(options && !strcmp(options, "d3d11.shareDevice = True"), "d3d11.shareDevice for it: %s", options ? options : "none");
            path(marker, sizeof(marker), "%s/prefixes/thaum/pc5/media-player.txt", root_dir);
            CHECK(file_holds_text(marker, " 1\n"), "what was found, kept");
            CHECK(pc5_program_dxvk(root_dir, "thaum", player) != NULL, "and read from there");
            CHECK(pc5_program_dxvk(root_dir, "plain", plain) == NULL, "nothing for an Unreal game without the player");
            path(elsewhere, sizeof(elsewhere), "%s/ue-media/prefixes/other/drive_c/Games/O/game.exe", work);
            write_text(elsewhere, "");
            CHECK(!pc5_write_file(elsewhere, named, sizeof(named)), "a program elsewhere written");
            CHECK(pc5_program_dxvk(root_dir, "other", elsewhere) == NULL, "nothing for a program outside Binaries\\Win64, not read");
            path(marker, sizeof(marker), "%s/prefixes/other/pc5/media-player.txt", root_dir);
            CHECK(!pc5_exists(marker), "and no note of it");
            /* A game built with its modules apart: the player is a DLL in the engine's plugin folder
             * (its folders' case as the game has them), the program's own text without its name. */
            char modular[PC5_PATH], plugin[PC5_PATH];
            path(modular, sizeof(modular), "%s/ue-media/prefixes/mod/drive_c/Games/M/Mod/Binaries/Win64/Mod-Win64-Shipping.exe", work);
            write_text(modular, "MZ ... no player named here ...");
            CHECK(pc5_program_dxvk(root_dir, "mod", modular) == NULL, "nothing for a modular game without the player's DLL");
            path(plugin, sizeof(plugin),
                 "%s/ue-media/prefixes/mod/drive_c/Games/M/engine/Plugins/media/WMFMedia/Binaries/Win64/Mod-WmfMedia-Win64-Shipping.dll", work);
            write_text(plugin, "MZ");
            write_text(modular, "MZ ... no player named here, the program changed ...");
            options = pc5_program_dxvk(root_dir, "mod", modular);
            CHECK(options && !strcmp(options, "d3d11.shareDevice = True"), "d3d11.shareDevice for a modular game with the player's DLL: %s",
                  options ? options : "none");
        }
    }
    path(file, sizeof(file), "%s/game64.exe", programs);
    CHECK(!pc5_pe_read(file, &pe), "game64 reads");
    CHECK(pe.bits == 64 && pe.gui && !pe.dll, "game64: bits %d gui %d", pe.bits, pe.gui);
    CHECK(pe.imports & PC5_IMPORT_D3D11, "game64 imports d3d11");
    CHECK(!strcmp(pe.product, "Neon Drift: Complete Edition"), "product: '%s'", pe.product);
    CHECK(!strcmp(pe.description, "Neon Drift game client"), "description: '%s'", pe.description);
    CHECK(!pc5_pe_icon(file, &icon) && icon.w == 256 && icon.h == 256, "icon %dx%d", icon.w, icon.h);
    if (icon.px) {
        uint32_t middle = icon.px[128 * 256 + 128], corner = icon.px[0];
        CHECK((middle >> 24) == 255 && ((middle >> 16) & 255) > 200, "icon middle %08x", middle);
        CHECK((corner >> 24) == 0, "icon corner see-through %08x", corner);
    }
    pc5_image_free(&icon);
    path(file, sizeof(file), "%s/game32.exe", programs);
    CHECK(!pc5_pe_read(file, &pe) && pe.bits == 32 && (pe.imports & PC5_IMPORT_D3D9), "game32 d3d9");
    CHECK(pc5_pe_icon(file, &icon), "game32 has no icon");
    path(file, sizeof(file), "%s/engine.dll", programs);
    CHECK(!pc5_pe_read(file, &pe) && pe.dll && (pe.imports & PC5_IMPORT_D3D12) && (pe.imports & PC5_IMPORT_DXGI), "engine d3d12");
    path(file, sizeof(file), "%s/gl32.exe", programs);
    CHECK(!pc5_pe_read(file, &pe) && pc5_api_from_imports(pe.imports) == PC5_API_OPENGL, "gl32 opengl");
    path(file, sizeof(file), "%s/tool.exe", programs);
    CHECK(!pc5_pe_read(file, &pe) && !pe.gui, "tool is a console program");
    path(file, sizeof(file), "%s/steam-search.json", fixtures);
    CHECK(pc5_pe_read(file, &pe), "a text file is no program");
    CHECK(pc5_api_from_imports(PC5_IMPORT_D3D11 | PC5_IMPORT_D3D12 | PC5_IMPORT_DXGI) == PC5_API_D3D12, "12 over 11");
}

/* ---- a USB drive ------------------------------------------------------------------------------- */

static char usb[PC5_PATH];

/* The drive: two games at the top, one in Games/, a folder with no program and the drive's own folders. */
static void make_usb(void)
{
    char file[PC5_PATH], from[PC5_PATH];

    path(usb, sizeof(usb), "%s/usb0", work);
    path(file, sizeof(file), "%s/NeonDrift/NeonDrift.exe", usb);
    path(from, sizeof(from), "%s/game64.exe", programs);
    copy_file(from, file);
    path(file, sizeof(file), "%s/NeonDrift/unins000.exe", usb);
    copy_file(from, file);
    path(file, sizeof(file), "%s/NeonDrift/_CommonRedist/vcredist/vc_redist.x64.exe", usb);
    copy_file(from, file);
    path(file, sizeof(file), "%s/NeonDrift/data/level1.pak", usb);
    write_text(file, "level one data\n");
    path(file, sizeof(file), "%s/NeonDrift/data/sub/deep/textures.pak", usb);
    {
        static char big[3 * 1024 * 1024 + 123];
        for (size_t i = 0; i < sizeof(big); i++) big[i] = (char)(i * 7 + (i >> 9));
        char dir[PC5_PATH];
        pc5_copy(dir, sizeof(dir), file);
        *strrchr(dir, '/') = 0;
        pc5_mkdirs(dir);
        pc5_write_file(file, big, sizeof(big));
    }
    path(file, sizeof(file), "%s/NeonDrift/launch.txt", usb);
    write_text(file, "# options\n  -windowed -lang en  \n");
    path(file, sizeof(file), "%s/NeonDrift/steam_appid.txt", usb);
    write_text(file, "901001\n");
    /* An engine game: a small starter and the real program beside an engine library. */
    path(file, sizeof(file), "%s/Games/Orbital Nine/Orbital Nine.exe", usb);
    path(from, sizeof(from), "%s/launcher.exe", programs);
    copy_file(from, file);
    path(file, sizeof(file), "%s/Games/Orbital Nine/Binaries/Win64/OrbitalNine-Win64-Shipping.exe", usb);
    copy_file(from, file);
    path(file, sizeof(file), "%s/Games/Orbital Nine/Binaries/Win64/engine.dll", usb);
    path(from, sizeof(from), "%s/engine.dll", programs);
    copy_file(from, file);
    /* An old OpenGL game. */
    path(file, sizeof(file), "%s/Starfall/bin/gl32.exe", usb);
    path(from, sizeof(from), "%s/gl32.exe", programs);
    copy_file(from, file);
    path(file, sizeof(file), "%s/Music/song.mp3", usb);
    write_text(file, "not a game");
    path(file, sizeof(file), "%s/System Volume Information/IndexerVolumeGuid", usb);
    write_text(file, "x");
}

/* PS5 apps on a drive (PC5 itself in homebrew, other homebrew, a game's dump) aren't looked
 * through for games: they never hold one, and going through them took minutes. */
static void test_sources_skip_apps(void)
{
    char drive[PC5_PATH], file[PC5_PATH];
    Pc5Source sources[8];

    path(drive, sizeof(drive), "%s/apps-drive", work);
    path(file, sizeof(file), "rm -rf '%s'", drive);
    run(file);
    path(file, sizeof(file), "%s/homebrew/PPSA11018/sce_sys/param.json", drive);
    write_text(file, "{}");
    path(file, sizeof(file), "%s/homebrew/PPSA11018/win/wine/winecfg.exe", drive);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/PPSA12345-app/sce_sys/param.json", drive);
    write_text(file, "{}");
    path(file, sizeof(file), "%s/PPSA12345-app/tools/setup.exe", drive);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/Lantern Road/Lantern.exe", drive);
    write_text(file, "MZ");
    const char *roots[] = { drive, NULL };
    int n = pc5_source_scan(roots, sources, 8);
    CHECK(n == 1 && !strcmp(sources[0].name, "Lantern Road"), "only the game: %d %s", n, n ? sources[0].name : "");
}

static void test_sources(void)
{
    const char *roots[] = { usb, "/nonexistent/usb1", NULL };
    Pc5Source sources[16];
    Pc5Folder folder;
    char dir[PC5_PATH];
    int n = pc5_source_scan(roots, sources, 16);

    CHECK(n == 3, "three game folders, got %d", n);
    if (n == 3) {
        CHECK(!strcmp(sources[0].name, "NeonDrift") && !strcmp(sources[1].name, "Orbital Nine") &&
              !strcmp(sources[2].name, "Starfall"), "sorted: %s %s %s", sources[0].name, sources[1].name, sources[2].name);
    }
    path(dir, sizeof(dir), "%s/NeonDrift", usb);
    CHECK(!pc5_folder_inspect(dir, "NeonDrift", &folder), "inspect");
    CHECK(!folder.problem[0], "no problem: %s", folder.problem);
    CHECK(folder.exe_count >= 1 && !strcmp(folder.exes[0].path, "NeonDrift.exe"), "the game first: %s",
          folder.exe_count ? folder.exes[0].path : "");
    for (int i = 0; i < folder.exe_count; i++)
        CHECK(!strstr(folder.exes[i].path, "vc_redist") && (i > 0 || !strstr(folder.exes[i].path, "unins")),
              "helpers not offered first: %s", folder.exes[i].path);
    CHECK(folder.files == 7, "files: %u", (unsigned)folder.files);
    CHECK(folder.steam_appid == 901001, "appid %u", (unsigned)folder.steam_appid);
    CHECK(pc5_folder_api(&folder, 0) == PC5_API_D3D11, "d3d11");
    path(dir, sizeof(dir), "%s/Games/Orbital Nine", usb);
    CHECK(!pc5_folder_inspect(dir, "Orbital Nine", &folder), "inspect engine game");
    CHECK(folder.exe_count == 2 && strstr(folder.exes[0].path, "-Shipping"), "the shipping program first: %s",
          folder.exe_count ? folder.exes[0].path : "");
    CHECK(!folder.not_store[0], "no other Steam fix's files: %s", folder.not_store);
    {
        char fix[PC5_PATH];
        path(fix, sizeof(fix), "%s/Games/Orbital Nine/Binaries/Win64/onlinefix64.dll", usb);
        write_text(fix, "MZ");
        CHECK(!pc5_folder_inspect(dir, "Orbital Nine", &folder) && !strcmp(folder.not_store, "OnlineFix64.dll"),
              "another Steam fix's file, said at Install: %s", folder.not_store);
        unlink(fix);
        CHECK(!pc5_folder_inspect(dir, "Orbital Nine", &folder), "inspect engine game again");
    }
    CHECK(pc5_folder_api(&folder, 0) == PC5_API_D3D12, "the engine library's d3d12");
    path(dir, sizeof(dir), "%s/Music", usb);
    CHECK(!pc5_folder_inspect(dir, "Music", &folder) && folder.problem[0], "no program: %s", folder.problem);
    /* A 64-bit starter beside the 32-bit game it starts (as PlayGTAIV.exe beside GTAIV.exe): the game. */
    {
        char file[PC5_PATH], from[PC5_PATH];
        path(file, sizeof(file), "%s/stubs/Liberty Town/PlayLibertyTown.exe", work);
        path(from, sizeof(from), "%s/game64.exe", programs);
        copy_file(from, file);
        path(file, sizeof(file), "%s/stubs/Liberty Town/LibertyTown.exe", work);
        path(from, sizeof(from), "%s/game32.exe", programs);
        copy_file(from, file);
        path(dir, sizeof(dir), "%s/stubs/Liberty Town", work);
        CHECK(!pc5_folder_inspect(dir, "Liberty Town", &folder) && folder.exe_count == 2 &&
              !strcmp(folder.exes[0].path, "LibertyTown.exe"), "the game, not its starter: %s",
              folder.exe_count ? folder.exes[0].path : "");
    }
    /* A game whose name holds a helper's word (Crashlands), beside a real crash reporter. */
    {
        char file[PC5_PATH], from[PC5_PATH];
        path(from, sizeof(from), "%s/game64.exe", programs);
        path(file, sizeof(file), "%s/stubs/Crashlands 2/Crashlands2.exe", work);
        copy_file(from, file);
        path(dir, sizeof(dir), "%s/stubs/Crashlands 2", work);
        CHECK(!pc5_folder_inspect(dir, "Crashlands 2", &folder) && !folder.problem[0] && folder.exe_count == 1 &&
              !strcmp(folder.exes[0].path, "Crashlands2.exe"), "a game named Crash…: %s %s", folder.problem,
              folder.exe_count ? folder.exes[0].path : "");
        path(file, sizeof(file), "%s/stubs/Crashlands 2/UnityCrashHandler64.exe", work);
        copy_file(from, file);
        CHECK(!pc5_folder_inspect(dir, "Crashlands 2", &folder) && !folder.problem[0] &&
              !strcmp(folder.exes[0].path, "Crashlands2.exe"), "the game before its crash handler: %s",
              folder.exe_count ? folder.exes[0].path : "");
        /* A server or a tool named after the game is still one (Terraria's TerrariaServer.exe, from
         * Playden's compatibility notes); Unreal's lighting tool beside the game (A Story About My Uncle's
         * UnrealLightmass.exe) and Easy Anti-Cheat's starter (ARMORED CORE VI) aren't the game either. */
        {
            char from32[PC5_PATH];
            path(from32, sizeof(from32), "%s/game32.exe", programs);
            path(file, sizeof(file), "%s/stubs/Terraria/TerrariaServer.exe", work);
            copy_file(from, file);
            path(file, sizeof(file), "%s/stubs/Terraria/Terraria.exe", work);
            copy_file(from32, file);
            path(dir, sizeof(dir), "%s/stubs/Terraria", work);
            CHECK(!pc5_folder_inspect(dir, "Terraria", &folder) && !strcmp(folder.exes[0].path, "Terraria.exe"),
                  "the game, not its server named after it: %s", folder.exe_count ? folder.exes[0].path : "");
            path(file, sizeof(file), "%s/stubs/A Story About My Uncle/Binaries/Win32/UnrealLightmass.exe", work);
            copy_file(from, file);
            path(file, sizeof(file), "%s/stubs/A Story About My Uncle/Binaries/Win32/ASAMU.exe", work);
            copy_file(from32, file);
            path(dir, sizeof(dir), "%s/stubs/A Story About My Uncle", work);
            CHECK(!pc5_folder_inspect(dir, "A Story About My Uncle", &folder) &&
                      !strcmp(folder.exes[0].path, "Binaries/Win32/ASAMU.exe"),
                  "the game, not Unreal's lighting tool: %s", folder.exe_count ? folder.exes[0].path : "");
            path(file, sizeof(file), "%s/stubs/Armored/start_protected_game.exe", work);
            copy_file(from, file);
            path(file, sizeof(file), "%s/stubs/Armored/Game/armoredcore6.exe", work);
            copy_file(from32, file);
            path(dir, sizeof(dir), "%s/stubs/Armored", work);
            CHECK(!pc5_folder_inspect(dir, "Armored", &folder) && !strcmp(folder.exes[0].path, "Game/armoredcore6.exe"),
                  "the game, not Easy Anti-Cheat's starter: %s", folder.exe_count ? folder.exes[0].path : "");
        }
        /* A folder's only program is the game, a helper's word in its name or not; an installer isn't. */
        path(file, sizeof(file), "%s/stubs/Wreck/ServerQuest.exe", work);
        copy_file(from, file);
        path(dir, sizeof(dir), "%s/stubs/Wreck", work);
        CHECK(!pc5_folder_inspect(dir, "Wreck", &folder) && !folder.problem[0] && folder.exe_count == 1,
              "the only program: %s", folder.problem);
        path(file, sizeof(file), "%s/stubs/Installer only/setup.exe", work);
        copy_file(from, file);
        path(dir, sizeof(dir), "%s/stubs/Installer only", work);
        CHECK(!pc5_folder_inspect(dir, "Installer only", &folder) && strstr(folder.problem, "only has installers"),
              "an installer alone isn't a game: %s", folder.problem);
        /* A game's settings tool named like an installer (Brian Lara International Cricket 2007's
         * HardwareSetup.exe): Change program offers it, after the game; the redistributables'
         * installers it doesn't. */
        path(file, sizeof(file), "%s/stubs/Cricket/ICC2007.exe", work);
        copy_file(from, file);
        path(file, sizeof(file), "%s/stubs/Cricket/HardwareSetup.exe", work);
        copy_file(from, file);
        path(file, sizeof(file), "%s/stubs/Cricket/_CommonRedist/DirectX/DXSETUP.exe", work);
        copy_file(from, file);
        path(dir, sizeof(dir), "%s/stubs/Cricket", work);
        CHECK(!pc5_folder_inspect(dir, "Cricket", &folder) && !folder.problem[0] && folder.exe_count == 2 &&
              !strcmp(folder.exes[0].path, "ICC2007.exe") && !strcmp(folder.exes[1].path, "HardwareSetup.exe"),
              "the game, then its settings tool: %d %s %s", folder.exe_count, folder.exe_count ? folder.exes[0].path : "",
              folder.exe_count > 1 ? folder.exes[1].path : "");
        /* A settings tool named like the game and bigger than its small program (Far Cry's
         * Bin32\FarCryConfigurator.exe beside Bin32\FarCry.exe): the game first. */
        path(file, sizeof(file), "%s/stubs/Far Cry/Bin32/FarCry.exe", work);
        copy_file(from, file);
        path(file, sizeof(file), "%s/stubs/Far Cry/Bin32/FarCryConfigurator.exe", work);
        copy_file(from, file);
        {
            FILE *grow = fopen(file, "ab");
            for (int i = 0; grow && i < 3 * 1024; i++) {
                static const char kilobyte[1024];
                fwrite(kilobyte, 1, sizeof(kilobyte), grow);
            }
            if (grow) fclose(grow);
        }
        path(dir, sizeof(dir), "%s/stubs/Far Cry", work);
        CHECK(!pc5_folder_inspect(dir, "Far Cry", &folder) && folder.exe_count == 2 &&
              !strcmp(folder.exes[0].path, "Bin32/FarCry.exe") && !strcmp(folder.exes[1].path, "Bin32/FarCryConfigurator.exe"),
              "the game before its settings tool: %s", folder.exe_count ? folder.exes[0].path : "");
    }
    /* A game that starts from a batch file: read as cmd.exe would, its program found whatever
     * the case of its name, offered first when it is the folder's one way to start. */
    {
        char file[PC5_PATH], from[PC5_PATH];
        Pc5Batch batch;
        int game = -1, windowed = -1, setup = -1, readme = -1;
        path(from, sizeof(from), "%s/game64.exe", programs);
        path(file, sizeof(file), "%s/stubs/Witch Tale/Binaries/Win64/WitchTale.exe", work);
        copy_file(from, file);
        path(file, sizeof(file), "%s/stubs/Witch Tale/Launch.bat", work);
        write_text(file, "\xef\xbb\xbf@echo off\r\n:: starts the game\r\ncd /d \"%~dp0\"\r\nset GAME=Binaries\\Win64\r\n"
                         "if exist \"%GAME%\\WitchTale.exe\" (\r\n"
                         "  start \"\" /d \"%GAME%\" \"%GAME%\\witchtale.exe\" -dx12 -log=\"%LOCALAPPDATA%\\WitchTale\\log.txt\" %* >nul 2>&1\r\n"
                         ")\r\nexit\r\n");
        path(file, sizeof(file), "%s/stubs/Witch Tale/Windowed.bat", work);
        write_text(file, "@cd /d \"%~dp0Binaries\\Win64\" && WitchTale -windowed ^& pause\n");
        path(file, sizeof(file), "%s/stubs/Witch Tale/Safe Mode.bat", work);
        write_text(file, "start /min \"\" \"Binaries\\Win64\\WitchTale.exe\" %~1 %x:~0,3% -a ^\r\n-b\t\"x\ty\"\r\n\x1a"
                         "start other.exe\r\n");
        path(file, sizeof(file), "%s/stubs/Witch Tale/Setup.bat", work);
        write_text(file, "Binaries\\Win64\\WitchTale.exe -install\n");
        path(file, sizeof(file), "%s/stubs/Witch Tale/Readme.bat", work);
        write_text(file, "notepad readme.txt\nstart C:\\windows\\system32\\cmd.exe\nstart ..\\Other\\x.exe\n");
        path(dir, sizeof(dir), "%s/stubs/Witch Tale", work);
        CHECK(!pc5_folder_inspect(dir, "Witch Tale", &folder) && !folder.problem[0], "inspect a batch game: %s", folder.problem);
        for (int i = 0; i < folder.exe_count; i++) {
            if (!strcmp(folder.exes[i].path, "Binaries/Win64/WitchTale.exe")) game = i;
            if (!strcmp(folder.exes[i].path, "Windowed.bat")) windowed = i;
            if (!strcmp(folder.exes[i].path, "Setup.bat")) setup = i;
            if (!strcmp(folder.exes[i].path, "Readme.bat")) readme = i;
        }
        CHECK(folder.exe_count && !strcmp(folder.exes[0].path, "Launch.bat"), "its batch file first: %s",
              folder.exe_count ? folder.exes[0].path : "");
        CHECK(folder.exe_count && folder.exes[0].pe.bits == 64 && pc5_folder_api(&folder, 0) == PC5_API_D3D11,
              "with its program's bits and drawing");
        /* Setup.bat, named as an installer is, last (Change program offers it); Readme.bat starts
         * none of the game's programs. */
        CHECK(game > 0 && windowed > game && setup > windowed && setup == folder.exe_count - 1 && readme < 0,
              "the others after it: %d %d %d %d", game, windowed, setup, readme);
        CHECK(!pc5_batch_read(dir, "Launch.bat", &batch) && !strcmp(batch.exe, "Binaries/Win64/WitchTale.exe") &&
              !strcmp(batch.cwd, "Binaries/Win64") &&
              !strcmp(batch.arguments, "-dx12 -log=\"C:\\users\\prospero\\AppData\\Local\\WitchTale\\log.txt\""),
              "Launch.bat: %s | %s | %s", batch.exe, batch.cwd, batch.arguments);
        CHECK(!pc5_batch_read(dir, "Windowed.bat", &batch) && !strcmp(batch.exe, "Binaries/Win64/WitchTale.exe") &&
              !strcmp(batch.cwd, "Binaries/Win64") && !strcmp(batch.arguments, "-windowed & pause"),
              "Windowed.bat: %s | %s | %s", batch.exe, batch.cwd, batch.arguments);
        CHECK(pc5_batch_read(dir, "Readme.bat", &batch) == -1, "nothing of the game's started: nothing");
        CHECK(!pc5_batch_read(dir, "Safe Mode.bat", &batch) && !strcmp(batch.exe, "Binaries/Win64/WitchTale.exe") &&
              !strcmp(batch.arguments, "%x:~0,3% -a -b \"x y\""),
              "start's title after its switches, ^ carrying a line on, no tabs, Ctrl-Z the end: %s | %s", batch.exe,
              batch.arguments);
    }
}

/* ---- the library: installing and uninstalling -------------------------------------------------- */

static char root[PC5_PATH], template_prefix[PC5_PATH];

static void make_template(void)
{
    char file[PC5_PATH];
    static const char *const files[] = { "drive_c/windows/system32/kernel32.dll", "drive_c/windows/syswow64/d3d9.dll",
                                         "drive_c/users/prospero/Documents/.keep", "dosdevices/.pw-symlinks",
                                         "drive_c/Program Files (x86)/Common Files/wine.txt",
                                         "user.reg", "userdef.reg", "system.reg" };
    Pc5Buf list = { 0 };

    path(template_prefix, sizeof(template_prefix), "%s/app0/pc5/prefix", work);
    pc5_buf_puts(&list, "drive_c/\ndrive_c/Games/\ndrive_c/users/prospero/Saved Games/\n");
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        path(file, sizeof(file), "%s/%s", template_prefix, files[i]);
        /* system.reg starts with Wine's header, as the real template's does (#1134). */
        write_text(file, strcmp(files[i], "system.reg") ? files[i] : TEMPLATE_SYSTEM_REG);
        pc5_buf_printf(&list, "%s\n", files[i]);
    }
    path(file, sizeof(file), "%s.list", template_prefix);
    pc5_write_file(file, list.data, list.len);
    pc5_buf_free(&list);
}

/* Kept saves the next install_folder makes the game's Windows from (pc5_install_use_saves), or NULL. */
static const char *install_saves;
/* install_folder's install not checked (Check copied games off); whether it read the copy back. */
static int install_unchecked, install_verified;

static Pc5InstallPhase install_folder(const char *name, int cancel_after_copy_steps, int corrupt, char *id, size_t id_size)
{
    Pc5Folder folder;
    Pc5Install install;
    Pc5Image cover;
    char dir[PC5_PATH], file[PC5_PATH];
    Pc5InstallPhase phase;
    int steps = 0;

    path(dir, sizeof(dir), "%s/%s", usb, name);
    if (pc5_folder_inspect(dir, name, &folder)) { path(dir, sizeof(dir), "%s/Games/%s", usb, name); pc5_folder_inspect(dir, name, &folder); }
    path(file, sizeof(file), "%s/cover-03.png", covers);
    {
        Pc5Buf png = { 0 };
        Pc5Image picture;
        pc5_read_file(file, &png, 1 << 24);
        pc5_image_decode(png.data, png.len, &picture);
        pc5_cover_compose(&picture, &cover);
        pc5_image_free(&picture);
        pc5_buf_free(&png);
    }
    if (pc5_install_begin(&install, root, template_prefix, &folder, 0, &cover, 0xff336699u, "Steam:Test")) {
        fprintf(stderr, "install_begin: %s\n", install.error);
        pc5_install_end(&install);
        return PC5_INSTALL_FAILED;
    }
    /* Step 1 counts the template's files and bytes; steps 2 and 3 the game's. */
    if (install_saves) CHECK(!pc5_install_use_saves(&install, install_saves), "saves used: %s", install.error);
    else CHECK(install.files_total == 8 && install.bytes_total > 0, "step 1's progress: %u files", (unsigned)install.files_total);
    pc5_copy(install.background, sizeof(install.background), "https://images.gog-statics.com/background.jpg");
    install.background_appid = 901001;
    install.no_check = install_unchecked;
    install_verified = 0;
    if (id) pc5_copy(id, id_size, install.id);
    do {
        phase = pc5_install_step(&install, 1);
        steps++;
        install_verified |= phase == PC5_INSTALL_VERIFY;
        /* Copying and checking, a step after another: on a fast machine all of it may take only a step or two. */
        if (cancel_after_copy_steps && (phase == PC5_INSTALL_COPY || phase == PC5_INSTALL_VERIFY) && --cancel_after_copy_steps == 0)
            pc5_install_cancel(&install);
        /* The copy of level1.pak spoilt once it is whole and before it is read back. A step is
         * a millisecond's work and the files come in the order the drive lists them, so the
         * first step of checking may already have read it back: it is spoilt while the files
         * are still copied (the other files, the 3 MB one among them, take more than a step). */
        if (corrupt && (phase == PC5_INSTALL_COPY || phase == PC5_INSTALL_VERIFY)) {
            char copy[PC5_PATH];
            path(copy, sizeof(copy), "%s/drive_c/Games/%s/data/level1.pak", install.staging, name);
            if (file_is(copy, "level one data\n")) {
                write_text(copy, "LEVEL ONE DATA\n");
                corrupt = 0;
            }
        }
    } while (phase < PC5_INSTALL_DONE && steps < 100000);
    if (phase != PC5_INSTALL_DONE && install.error[0]) fprintf(stderr, "(install ended: %s)\n", install.error);
    pc5_install_end(&install);
    return phase;
}

static int count_entries(const char *dir, const char *prefix)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;
    if (!d) return -1;
    while ((e = readdir(d))) n += !strncmp(e->d_name, prefix, strlen(prefix));
    closedir(d);
    return n;
}

/* A DXVK game's profile sets Wine's own Direct3D (its DirectDraw, a hardware check) on Vulkan, as
 * there is no OpenGL for it: [debug] env WINE_D3D_CONFIG=renderer=vulkan, and nothing else. */
static int wine_d3d_vulkan(const PwGameProfile *profile)
{
    return profile->debug_env_count == 1 && !strcmp(profile->debug_env[0].name, "WINE_D3D_CONFIG") &&
           !strcmp(profile->debug_env[0].value, "renderer=vulkan");
}

/* PC5's INSTALL folder: a game put there is moved into the library, not copied; one whose
 * install is cut short after the move goes back there. */
static void install_from(const char *dir, const char *root2, Pc5Install *install, int stop_when_taken, int copy)
{
    Pc5Folder folder;
    Pc5Image cover = { 0 };
    CHECK(!pc5_folder_inspect(dir, "NeonDrift", &folder), "the INSTALL folder's game read");
    CHECK(!pc5_install_begin(install, root2, template_prefix, &folder, 0, &cover, 0xff336699u, "icon"), "begun: %s",
          install->error);
    if (copy) install->take = 0;   /* as on another drive */
    for (int i = 0; i < 100000; i++) {
        Pc5InstallPhase phase = pc5_install_step(install, 5);
        if (phase == PC5_INSTALL_DONE || phase == PC5_INSTALL_FAILED || phase == PC5_INSTALL_CANCELLED) break;
        if (stop_when_taken && install->taken) break;
    }
}

static void test_install_folder(void)
{
    char take[PC5_PATH], root2[PC5_PATH], game[PC5_PATH], file[PC5_PATH], from[PC5_PATH];
    Pc5Install install;

    path(take, sizeof(take), "%s/take-app/INSTALL", work);
    path(root2, sizeof(root2), "%s/take-data/prospero-win", work);
    path(file, sizeof(file), "rm -rf '%s/take-app' '%s/take-data' && mkdir -p '%s' '%s/profiles' && cp -r '%s/NeonDrift' '%s/'",
         work, work, take, root2, usb, take);
    run(file);
    path(game, sizeof(game), "%s/NeonDrift", take);
    pc5_install_take_from(take);

    install_from(game, root2, &install, 0, 0);
    CHECK(install.phase == PC5_INSTALL_DONE && install.take, "installed by moving it: %s", install.error);
    path(file, sizeof(file), "%s/prefixes/neondrift/drive_c/Games/NeonDrift/data/level1.pak", root2);
    path(from, sizeof(from), "%s/NeonDrift/data/level1.pak", usb);
    CHECK(same_files(file, from), "its files in the library");
    CHECK(!pc5_exists(game), "and no longer in the INSTALL folder");
    path(file, sizeof(file), "%s/prefixes/neondrift/pc5-taken.txt", root2);
    CHECK(!pc5_exists(file), "no note left");
    path(file, sizeof(file), "%s/prefixes/neondrift/pc5/files.txt", root2);
    CHECK(pc5_exists(file), "its files listed, as a copied game's are");
    pc5_install_end(&install);

    /* Cut short after the move (the console turned off): put back at the next start. */
    path(file, sizeof(file), "cp -r '%s/NeonDrift' '%s/'", usb, take);
    run(file);
    install_from(game, root2, &install, 1, 0);
    CHECK(install.taken && !pc5_exists(game), "moved in, then cut short");
    {
        Pc5Remove remove = { 0 };
        int steps = 0;
        while (pc5_recover_step(root2, &remove, 50) && steps++ < 1000) {}
        pc5_remove_end(&remove);
    }
    path(file, sizeof(file), "%s/data/level1.pak", game);
    CHECK(same_files(file, from), "back in the INSTALL folder, whole");
    {
        char prefixes[PC5_PATH];
        path(prefixes, sizeof(prefixes), "%s/prefixes", root2);
        CHECK(count_entries(prefixes, ".installing-") == 0 && count_entries(prefixes, ".taken-") == 0, "nothing left");
    }
    pc5_install_end(&install);

    /* Stopped once moved: the move is the whole copy, so it finishes. */
    install_from(game, root2, &install, 1, 0);
    CHECK(install.taken, "moved in");
    pc5_install_cancel(&install);
    for (int i = 0; i < 10000; i++) {
        Pc5InstallPhase phase = pc5_install_step(&install, 5);
        if (phase == PC5_INSTALL_DONE || phase == PC5_INSTALL_FAILED || phase == PC5_INSTALL_CANCELLED) break;
    }
    CHECK(install.phase == PC5_INSTALL_DONE && !pc5_exists(game), "stopped once moved: installed all the same");
    pc5_install_end(&install);

    /* On another drive: copied, then its copy in the INSTALL folder deleted. */
    path(file, sizeof(file), "cp -r '%s/NeonDrift' '%s/' && rm -rf '%s/prefixes/neondrift' '%s/profiles/neondrift.profile'",
         usb, take, root2, root2);
    run(file);
    install_from(game, root2, &install, 0, 1);
    path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/NeonDrift/data/level1.pak", root2, install.id);
    path(from, sizeof(from), "%s/NeonDrift/data/level1.pak", usb);
    CHECK(install.phase == PC5_INSTALL_DONE && !install.take && same_files(file, from), "copied from the INSTALL folder: %s",
          install.error);
    CHECK(!pc5_exists(game) && count_entries(take, ".installed-") == 0, "and gone from the INSTALL folder");
    pc5_install_end(&install);
    /* Its copy set aside but not yet deleted (PC5 closed): deleted as PC5 opens. */
    path(file, sizeof(file), "cp -r '%s/NeonDrift' '%s/.installed-NeonDrift'", usb, take);
    run(file);
    {
        Pc5Remove remove = { 0 };
        int steps = 0;
        while (pc5_recover_step(root2, &remove, 50) && steps++ < 1000) {}
        pc5_remove_end(&remove);
    }
    CHECK(count_entries(take, ".installed-") == 0, "a copy set aside, deleted at the next start");

    /* A game elsewhere (a USB drive) is copied, as before. */
    path(from, sizeof(from), "%s/NeonDrift", usb);
    install_from(from, root2, &install, 0, 0);
    CHECK(install.phase == PC5_INSTALL_DONE && !install.take && pc5_is_dir(from), "from a USB drive: copied");
    pc5_install_end(&install);
    pc5_install_take_from(NULL);
}

static void test_install(void)
{
    char id[PC5_ID], file[PC5_PATH], other[PC5_PATH], prefixes[PC5_PATH];
    Pc5Library library;
    Pc5Info info;
    PwWineLibrary *pw = pc5_alloc(sizeof(*pw));

    path(root, sizeof(root), "%s/data/prospero-win", work);
    path(prefixes, sizeof(prefixes), "%s/prefixes", root);
    make_template();
    /* An index, as prospero-win's docs describe: PC5 keeps it up to date. */
    path(file, sizeof(file), "%s/profiles/profiles.lst", root);
    write_text(file, "");

    CHECK(install_folder("NeonDrift", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE, "install");
    CHECK(!strcmp(id, "neondrift"), "id: %s", id);
    /* Every file, byte for byte; the source untouched. */
    static const char *const game_files[] = { "NeonDrift.exe", "unins000.exe", "data/level1.pak",
                                              "data/sub/deep/textures.pak", "_CommonRedist/vcredist/vc_redist.x64.exe",
                                              "launch.txt", "steam_appid.txt" };
    for (size_t i = 0; i < sizeof(game_files) / sizeof(game_files[0]); i++) {
        path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/%s", prefixes, game_files[i]);
        path(other, sizeof(other), "%s/NeonDrift/%s", usb, game_files[i]);
        CHECK(same_files(file, other), "copied: %s", game_files[i]);
    }
    path(file, sizeof(file), "%s/neondrift/system.reg", prefixes);
    CHECK(pc5_is_file(file), "its Windows");
    path(file, sizeof(file), "%s/neondrift/drive_c/users/prospero/Saved Games", prefixes);
    CHECK(pc5_is_dir(file), "the template's folders");
    CHECK(count_entries(prefixes, ".installing-") == 0, "no staging left");
    CHECK(!pc5_info_read(root, "neondrift", &info) && info.bits == 64 && info.api == PC5_API_D3D11 &&
          !strcmp(info.exe, "NeonDrift.exe") && info.files == 7, "notes");
    {
        Pc5Image cover;
        uint32_t tint = 0;
        path(file, sizeof(file), "%s/neondrift/pc5/cover.bin", prefixes);
        CHECK(!pc5_cover_load(file, &cover, &tint) && cover.w == PC5_COVER_WIDTH && tint == 0xff336699u, "cover saved");
        CHECK(pc5_cover_current(file), "a cover that fills its frame");
        pc5_image_free(&cover);
        path(file, sizeof(file), "%s/neondrift/pc5/background.txt", prefixes);
        CHECK(file_is(file, "https://images.gog-statics.com/background.jpg\n901001\n"), "the cover's background kept");
        path(file, sizeof(file), "%s/neondrift/pc5/cover-original.jpg", prefixes);
        CHECK(!pc5_exists(file), "only the cover kept, not the picture downloaded");
    }
    /* prospero-win reads the profile PC5 wrote, with the options from launch.txt. */
    pw_wine_library_load(pw, root);
    const PwGameProfile *profile = pw_wine_library_find(pw, "neondrift");
    CHECK(profile != NULL, "prospero-win finds the game (count %u, first status %d)", pw->count, pw->count ? pw->entries[0].status : 0);
    if (profile) {
        CHECK(!strcmp(profile->app.executable, "C:\\Games\\NeonDrift\\NeonDrift.exe"), "exe: %s", profile->app.executable);
        CHECK(!strcmp(profile->app.working_directory, "C:\\Games\\NeonDrift"), "cwd: %s", profile->app.working_directory);
        CHECK(!strcmp(profile->app.arguments, "-windowed -lang en"), "arguments: '%s'", profile->app.arguments);
        CHECK(profile->app.architecture == PW_APP_ARCH_PE64 && profile->app.graphics == PW_APP_GRAPHICS_DXVK, "pe64 dxvk");
        CHECK(!strcmp(profile->app.prefix, "neondrift"), "own prefix");
        /* A Direct3D 11 game: DXVK as prospero-win's profiles have it, Wine's own d3d12. */
        CHECK(!strcmp(profile->app.dll_overrides, "d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core,amd_ags_x64=b"), "overrides: %s",
              profile->app.dll_overrides);
        CHECK(!profile->display.show_fps, "no fps counter");
    }
    path(file, sizeof(file), "%s/profiles/profiles.lst", root);
    {
        Pc5Buf text = { 0 };
        pc5_read_file(file, &text, 4096);
        CHECK(text.len && strstr((char *)text.data, "neondrift.profile\n"), "index has the game");
        pc5_buf_free(&text);
    }
    /* A Direct3D 12 game gets VKD3D-Proton, as does one whose launch options ask for it. */
    {
        Pc5Info twelve = info, gl = info;
        static char text[4096];
        twelve.api = PC5_API_D3D12;
        CHECK(!pc5_profile_text_at("twelve", &twelve, "", NULL, NULL, NULL, text, sizeof(text)) &&
              strstr(text, "dll_overrides = d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64=b\n"), "d3d12 overrides");
        gl.api = PC5_API_OPENGL;
        CHECK(!pc5_profile_text_at("godot12", &gl, "--rendering-driver d3d12", NULL, NULL, NULL, text, sizeof(text)) &&
              strstr(text, "graphics = dxvk\n") &&
              strstr(text, "dll_overrides = d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64=b\n"),
              "godot --rendering-driver d3d12 gets VKD3D-Proton");
        CHECK(!pc5_profile_text_at("dx12flag", &info, "-dx12", NULL, NULL, NULL, text, sizeof(text)) &&
              strstr(text, "dll_overrides = d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64=b\n"),
              "-dx12 flag gets VKD3D-Proton");
        CHECK(!pc5_profile_text_at("godotgl", &gl, "--rendering-driver opengl3", NULL, NULL, NULL, text, sizeof(text)) &&
              strstr(text, "graphics = opengl\n") &&
              strstr(text, "d3d12,d3d12core,amd_ags_x64=b\n"),
              "godot opengl3 stays on opengl");
    }
    /* Changed launch options take effect at the next start. */
    path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/launch.txt", prefixes);
    write_text(file, "-fullscreen\n");
    {
        char error[PC5_ERROR];
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.arguments, "-fullscreen"), "new options");
    }
    /* A game from GOG without launch.txt: the arguments GOG starts its program with, when it is
     * the .info's primary task (Sam & Max's seasons share a Launcher.exe that needs -S2, #994). */
    {
        char error[PC5_ERROR], info_file[PC5_PATH], launch[PC5_PATH];
        path(launch, sizeof(launch), "%s/neondrift/drive_c/Games/NeonDrift/launch.txt", prefixes);
        unlink(launch);
        path(info_file, sizeof(info_file), "%s/neondrift/drive_c/Games/NeonDrift/goggame-1207659064.info", prefixes);
        write_text(info_file, "{ \"gameId\" : \"1207659064\", \"playTasks\" : [ { \"isPrimary\" : true, \"type\" : "
                              "\"FileTask\", \"path\" : \"neondrift.exe\", \"workingDir\" : \"\", \"arguments\" : \"-S2\" } ] }\n");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh with GOG's note");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.arguments, "-S2"), "GOG's arguments: '%s'", profile ? profile->app.arguments : "");
        write_text(launch, "-fullscreen\n");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh with launch.txt");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.arguments, "-fullscreen"), "launch.txt first: '%s'",
              profile ? profile->app.arguments : "");
        unlink(launch);
        write_text(info_file, "{ \"gameId\" : \"1207659064\", \"playTasks\" : [ { \"isPrimary\" : true, \"type\" : "
                              "\"FileTask\", \"path\" : \"Other.exe\", \"arguments\" : \"-S2\" } ] }\n");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh, another program GOG's");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !profile->app.arguments[0], "not for another program: '%s'", profile ? profile->app.arguments : "");
        unlink(info_file);
        write_text(launch, "-fullscreen\n");
    }
    /* A Godot 4 game that crashed in OpenGL (#1037): Direct3D 12 from its next start, its options
     * first (Godot gives the game what follows "--"), with VKD3D-Proton; launch.txt as it was. Not
     * when its launch options name a drawing, nor once Direct3D 12 didn't start either. */
    {
        char error[PC5_ERROR], launch[PC5_PATH], godot[PC5_PATH];
        Pc5Buf kept = { 0 };
        path(launch, sizeof(launch), "%s/neondrift/drive_c/Games/NeonDrift/launch.txt", prefixes);
        path(godot, sizeof(godot), "%s/neondrift/pc5/godot.txt", prefixes);
        CHECK(pc5_godot_drawing(root, "neondrift") == PC5_GODOT_AS_IT_IS, "a game's drawing as it is at first");
        CHECK(!pc5_godot_drawing_set(root, "neondrift", PC5_GODOT_D3D12) &&
                  pc5_godot_drawing(root, "neondrift") == PC5_GODOT_D3D12, "Direct3D 12 kept");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh, Direct3D 12 for Godot");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.arguments, PC5_GODOT_D3D12_OPTIONS " -fullscreen") &&
                  strstr(profile->app.dll_overrides, "d3d12,d3d12core,dxgi=n"),
              "Godot's Direct3D 12 options first, VKD3D-Proton: '%s' %s", profile ? profile->app.arguments : "",
              profile ? profile->app.dll_overrides : "");
        CHECK(!pc5_read_file(launch, &kept, 4096) && kept.len == 12 && !memcmp(kept.data, "-fullscreen\n", 12),
              "launch.txt left as it was");
        pc5_buf_free(&kept);
        write_text(launch, "--rendering-method gl_compatibility\n");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh, a drawing of the player's");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.arguments, "--rendering-method gl_compatibility"), "the player's drawing: '%s'",
              profile ? profile->app.arguments : "");
        write_text(launch, "-fullscreen\n");
        CHECK(!pc5_godot_drawing_set(root, "neondrift", PC5_GODOT_OPENGL_AGAIN) &&
                  pc5_godot_drawing(root, "neondrift") == PC5_GODOT_OPENGL_AGAIN, "OpenGL again kept");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh, OpenGL again");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.arguments, "-fullscreen"), "no Direct3D 12 then: '%s'",
              profile ? profile->app.arguments : "");
        CHECK(!pc5_godot_drawing_set(root, "neondrift", PC5_GODOT_AS_IT_IS) && !pc5_exists(godot) &&
                  pc5_godot_drawing(root, "neondrift") == PC5_GODOT_AS_IT_IS, "as it is: no file");
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh, as it is");
    }
    /* The game's own Microsoft DLLs go first (native, then builtin), in name order, the
     * others Wine's; a Resolution of 4K or 1440p is the game's desktop. */
    path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/MSVCP140.dll", prefixes);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/d3dcompiler_47.dll", prefixes);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/xinput1_3.dll", prefixes);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/d3dx9.dll", prefixes);
    write_text(file, "MZ");
    {
        char error[PC5_ERROR], own[256];
        Pc5Controls controls;
        path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift", prefixes);
        CHECK(pc5_own_dlls(file, own, sizeof(own)) == 2 && !strcmp(own, "d3dcompiler_47,msvcp140"), "own DLLs: %s", own);
        pc5_controls_load(root, "neondrift", &controls);
        controls.resolution = 2;
        pc5_controls_save(root, "neondrift", &controls);
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "refresh again");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.dll_overrides,
                                 "d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core,amd_ags_x64=b;d3dcompiler_47,msvcp140=n,b"),
              "overrides with its own DLLs: %s", profile ? profile->app.dll_overrides : "");
        CHECK(profile && profile->display.width == 3840 && profile->display.height == 2160, "4K desktop");
        controls.resolution = 1;
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->display.width == 2560 && profile->display.height == 1440, "1440p desktop");
        controls.resolution = 3;
        pc5_controls_save(root, "neondrift", &controls);
        controls.resolution = 0;
        pc5_controls_load(root, "neondrift", &controls);
        CHECK(controls.resolution == 3, "Resolution 3440x1440 read back: %d", controls.resolution);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->display.width == 3440 && profile->display.height == 1440 &&
              profile->display.scaling == PW_GAME_SCALING_FIT, "ultrawide desktop, its own shape");
        controls.resolution = 0;
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->display.width == 1920 && profile->display.scaling == PW_GAME_SCALING_FIT,
              "and 1080p again, its own shape");
        controls.resolution = 4;
        pc5_controls_save(root, "neondrift", &controls);
        controls.resolution = 0;
        pc5_controls_load(root, "neondrift", &controls);
        CHECK(controls.resolution == 4 && !strcmp(pc5_resolution_key(&controls), "2560x1080"),
              "Resolution 2560x1080 read back: %d", controls.resolution);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->display.width == 2560 && profile->display.height == 1080 &&
              profile->display.scaling == PW_GAME_SCALING_FIT, "2560x1080 desktop, its own shape");
        controls.resolution = 0;
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        controls.stretch = 1;
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->display.scaling == PW_GAME_SCALING_STRETCH, "Aspect ratio Stretch: stretched");
        controls.stretch = 0;
        CHECK(profile && !profile->runtime.thread_scheduling, "CPU sharing off: the console's own scheduling");
        controls.cpu_sharing = 1;
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->runtime.thread_scheduling, "CPU sharing on: prospero-win's thread scheduling");
        controls.mode = PC5_PAD_KEYBOARD;   /* after the keyboard's [input] lines too */
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->runtime.thread_scheduling && profile->input.mode == PW_GAME_INPUT_KEYBOARD,
              "CPU sharing with the keyboard and mouse");
        controls.mode = PC5_PAD_XBOX;
        controls.cpu_sharing = 0;
        pc5_controls_save(root, "neondrift", &controls);
        pc5_profile_refresh(root, "neondrift", error, sizeof(error));
    }
    /* A game drawn without Vulkan stays at 1080p, whatever its Resolution says. */
    {
        Pc5Info flat = info;
        Pc5Controls controls;
        static char text[4096];
        pc5_controls_default(&controls);
        controls.resolution = 2;
        flat.api = PC5_API_DDRAW;
        CHECK(!pc5_profile_text_at("flat", &flat, "", &controls, NULL, NULL, text, sizeof(text)) && strstr(text, "desktop = 1920x1080\n"),
              "DirectDraw at 1080p");
        CHECK(strstr(text, "graphics = opengl\n") != NULL, "DirectDraw through Wine's Direct3D on Zink");
        /* 2D only: no OpenGL, WineD3D without 3D, shown as plain Windows drawing (Heroes IV). */
        controls.graphics = PC5_GRAPHICS_WINE_2D;
        CHECK(!pc5_profile_text_at("flat", &flat, "", &controls, NULL, NULL, text, sizeof(text)) &&
              strstr(text, "graphics = gdi\n") && strstr(text, "env = WINE_D3D_CONFIG=renderer=no3d") &&
              !strstr(text, "renderer=vulkan"), "DirectDraw in 2D only: %s", text);
        flat.api = PC5_API_D3D9;
        CHECK(!pc5_profile_text_at("flat", &flat, "", &controls, NULL, NULL, text, sizeof(text)) &&
              !strstr(text, "no3d") && strstr(text, "graphics = dxvk\n"), "2D only is DirectDraw's alone: Auto");
        controls.graphics = PC5_GRAPHICS_AUTO;
        flat.api = PC5_API_GDI;
        CHECK(!pc5_profile_text_at("flat", &flat, "", &controls, NULL, NULL, text, sizeof(text)) && strstr(text, "graphics = opengl\n"),
              "plain Windows drawing has OpenGL ready: %s", text);
        controls.graphics = PC5_GRAPHICS_WINDOWS_ONLY;
        CHECK(!pc5_profile_text_at("flat", &flat, "", &controls, NULL, NULL, text, sizeof(text)) && strstr(text, "graphics = gdi\n"),
              "Windows only: plain Windows drawing without OpenGL");
        {
            Pc5Graphics choices[PC5_GRAPHICS_COUNT];
            int n = pc5_graphics_choices(PC5_API_GDI, choices);
            CHECK(n == 2 && choices[0] == PC5_GRAPHICS_AUTO && choices[1] == PC5_GRAPHICS_WINDOWS_ONLY &&
                  pc5_graphics_choices(PC5_API_D3D9, choices) == 3 && choices[2] != PC5_GRAPHICS_WINDOWS_ONLY,
                  "Windows only is a plain Windows game's alone");
        }
        flat.api = PC5_API_D3D9;
        CHECK(!pc5_profile_text_at("flat", &flat, "", &controls, NULL, NULL, text, sizeof(text)) && strstr(text, "graphics = dxvk\n"),
              "a Direct3D game set to Windows only (not offered): Auto");
        controls.graphics = PC5_GRAPHICS_AUTO;
    }
    /* Overrides stay within prospero-win's 256 characters: whole names only. */
    {
        static char text[4096], many[400];
        snprintf(many, sizeof(many), "%s", "api-ms-win-crt-conio-l1-1-0,api-ms-win-crt-heap-l1-1-0,api-ms-win-crt-locale-l1-1-0,"
                 "api-ms-win-crt-math-l1-1-0,api-ms-win-crt-runtime-l1-1-0,api-ms-win-crt-stdio-l1-1-0,"
                 "api-ms-win-crt-time-l1-1-0,msvcp140,vcruntime140");
        CHECK(!pc5_profile_text_at("many", &info, "", NULL, many, NULL, text, sizeof(text)), "long list");
        char *line = strstr(text, "dll_overrides = "), *end = line ? strchr(line, '\n') : NULL;
        CHECK(line && end && end - line - 16 <= 256 && !memcmp(end - 4, "=n,b", 4) && *(end - 5) != ',', "cut at a name: %.*s",
              line && end ? (int)(end - line) : 0, line ? line : "");
    }

    /* A launcher's hand-off: Wine's file names the program it started; PC5 writes the
     * profile for it, its arguments and working folder, once, and an ordinary start writes
     * the game's own program again. */
    {
        char error[PC5_ERROR], handoff[PC5_PATH], dir[PC5_PATH];
        CHECK(!pc5_handoff_env(root, "neondrift", handoff, sizeof(handoff), dir, sizeof(dir)) &&
              strstr(handoff, "/prefixes/neondrift/pc5/handoff.txt") && !strcmp(dir, "C:\\Games\\NeonDrift\\"),
              "the hand-off's file and folder: %s %s", handoff, dir);
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 0, "no hand-off: nothing done");
        path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/bin/Real Game.exe", prefixes);
        write_text(file, "MZ");
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Real Game.exe\n"
                            "\"C:\\Games\\NeonDrift\\bin\\Real Game.exe\" -token \"a b\" -fast  \nC:\\Games\\NeonDrift\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "a hand-off taken: %s", error);
        CHECK(!pc5_exists(handoff), "its file taken");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.executable, "C:\\Games\\NeonDrift\\bin\\Real Game.exe") &&
              !strcmp(profile->app.arguments, "-token \"a b\" -fast") &&
              !strcmp(profile->app.working_directory, "C:\\Games\\NeonDrift"),
              "the profile starts it: %s | %s | %s", profile ? profile->app.executable : "",
              profile ? profile->app.arguments : "", profile ? profile->app.working_directory : "");
        /* The launcher, for the program's start: from an older Wine (three lines), its path in
         * its profile; taken once. */
        {
            Pc5HandoffParent parent;
            const char *slash;
            CHECK(pc5_handoff_parent(root, "neondrift", &parent) == 1 && !strncmp(parent.path, "C:\\Games\\NeonDrift\\", 19) &&
                  (slash = strrchr(parent.path, '\\')) && !strcmp(parent.name, slash + 1) && !parent.command[0] &&
                  !parent.dir[0], "the launcher from its profile: %s | %s", parent.name, parent.path);
            CHECK(pc5_handoff_parent(root, "neondrift", &parent) == 0 && !parent.name[0], "the launcher taken");
        }
        /* Outside the game's folder, or not there: refused, the profile as it was. */
        write_text(handoff, "C:\\windows\\system32\\notepad.exe\nnotepad.exe\nC:\\windows\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == -1 && strstr(error, "isn't one of the game's"),
              "outside the folder: %s", error);
        write_text(handoff, "C:\\Games\\NeonDrift\\..\\Other\\x.exe\nx.exe\nC:\\\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == -1, "no climbing out");
        write_text(handoff, "C:\\Games\\NeonDrift\\Missing.exe\nMissing.exe\nC:\\Games\\NeonDrift\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == -1, "a program that isn't there");
        /* Different letter casing on a case-sensitive filesystem (e.g. Cloudheim #932). */
        write_text(handoff, "C:\\Games\\NeonDrift\\BIN\\real game.EXE\nRealGame\nC:\\users\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "second in a row (case-insensitive): %s", error);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.executable, "C:\\Games\\NeonDrift\\bin\\Real Game.exe") &&
              !strcmp(profile->app.working_directory, "C:\\Games\\NeonDrift\\bin") && !profile->app.arguments[0],
              "its own folder (resolved casing): %s | %s", profile ? profile->app.executable : "",
              profile ? profile->app.working_directory : "");
        /* Three in a row are the most: a launcher and a game that keep starting each other stop. */
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Real Game.exe\nx\nC:\\Games\\NeonDrift\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "third in a row");
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Real Game.exe\nx\nC:\\Games\\NeonDrift\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == -1 && strstr(error, "kept starting"),
              "a fourth refused: %s", error);
        /* An ordinary start: the game's own program, and the count starts again. */
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "ordinary start");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strstr(profile->app.executable, "Real Game"), "its own program again: %s",
              profile ? profile->app.executable : "");
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Real Game.exe\nx\nC:\\Games\\NeonDrift\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "a new chain");
        /* Wine's own words on the launcher, after the program's: its path, command line and
         * working folder, as the program will see it. */
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Real Game.exe\nx\nC:\\Games\\NeonDrift\n"
                            "C:\\Games\\NeonDrift\\Launcher.exe\n\"C:\\Games\\NeonDrift\\Launcher.exe\" -silent\n"
                            "C:\\Games\\NeonDrift\\\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "a hand-off with its launcher: %s", error);
        {
            Pc5HandoffParent parent;
            CHECK(pc5_handoff_parent(root, "neondrift", &parent) == 1 && !strcmp(parent.name, "Launcher.exe") &&
                  !strcmp(parent.path, "C:\\Games\\NeonDrift\\Launcher.exe") &&
                  !strcmp(parent.command, "\"C:\\Games\\NeonDrift\\Launcher.exe\" -silent") &&
                  !strcmp(parent.dir, "C:\\Games\\NeonDrift\\"),
                  "the launcher as Wine gave it: %s | %s | %s | %s", parent.name, parent.path, parent.command, parent.dir);
        }
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "and back");
        path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/bin/Real Game.exe", prefixes);
        unlink(file);
        /* The program handed to starts with its own bits and drawing, not the launcher's (this
         * game's is 64-bit Direct3D 11): a 32-bit OpenGL one, then a 32-bit Direct3D 9 one. */
        path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/bin/Old Game.exe", prefixes);
        path(other, sizeof(other), "%s/gl32.exe", programs);
        copy_file(other, file);
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Old Game.exe\nOld Game.exe\nC:\\Games\\NeonDrift\\bin\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "to a 32-bit OpenGL program: %s", error);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->app.architecture == PW_APP_ARCH_PE32 && profile->app.graphics == PW_APP_GRAPHICS_ZINK,
              "it starts 32-bit with Zink: arch=%d graphics=%d", profile ? (int)profile->app.architecture : -1,
              profile ? (int)profile->app.graphics : -1);
        path(other, sizeof(other), "%s/game32.exe", programs);
        copy_file(other, file);
        write_text(handoff, "C:\\Games\\NeonDrift\\bin\\Old Game.exe\nOld Game.exe\nC:\\Games\\NeonDrift\\bin\n");
        CHECK(pc5_handoff_take(root, "neondrift", error, sizeof(error)) == 1, "to a 32-bit Direct3D 9 program: %s", error);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->app.architecture == PW_APP_ARCH_PE32 && profile->app.graphics == PW_APP_GRAPHICS_DXVK,
              "it starts 32-bit with DXVK: arch=%d graphics=%d", profile ? (int)profile->app.architecture : -1,
              profile ? (int)profile->app.graphics : -1);
        CHECK(!pc5_info_read(root, "neondrift", &info) && info.bits == 64 && info.api == PC5_API_D3D11,
              "the game's notes unchanged: %d %d", info.bits, (int)info.api);
        CHECK(!pc5_profile_refresh(root, "neondrift", error, sizeof(error)), "an ordinary start");
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->app.architecture == PW_APP_ARCH_PE64 && profile->app.graphics == PW_APP_GRAPHICS_DXVK,
              "the game's own 64-bit program again");
        unlink(file);
    }
    /* A hand-off in a game played from a drive (an Unreal launcher at the top starting its game
     * three folders down, #1073): taken while the game's drive is among the drives looked at, and
     * refused when it isn't. Extended storage is among them by default, in the game's own process
     * too, where only the default is set. */
    {
        char error[PC5_ERROR], drive[PC5_PATH], handoff[PC5_PATH], dir[PC5_PATH], rel[PC5_PATH], lroot[PC5_PATH];
        PwWineLibrary *lib = pc5_alloc(sizeof(*lib));
        path(lroot, sizeof(lroot), "%s/handoff-ext/prospero-win", work);
        path(file, sizeof(file), "%s/profiles", lroot);
        pc5_mkdirs(file);
        const char *usb_roots[] = { drive, NULL };
        path(drive, sizeof(drive), "%s/handoff-ext/drive", work);
        path(file, sizeof(file), "%s/PC5/LILIES/Lilies.exe", drive);
        write_text(file, "MZ");
        path(file, sizeof(file), "%s/PC5/LILIES/Lilies/Binaries/Win64/LiliesSteam-Win64-Shipping.exe", drive);
        write_text(file, "MZ");
        path(file, sizeof(file), "%s/prefixes/lilies/system.reg", lroot);
        write_text(file, "WINE REGISTRY Version 2\n");
        path(file, sizeof(file), "%s/prefixes/lilies/pc5/info.txt", lroot);
        write_text(file, "title = Lilies\nfolder = LILIES\nexe = Lilies.exe\nbits = 64\napi = d3d12\n"
                         "bytes = 0\nfiles = 0\ncover = \nusb = PC5/LILIES\n");
        static const char handed[] = "C:\\Games\\LILIES\\Lilies\\Binaries\\Win64\\LiliesSteam-Win64-Shipping.exe\n"
                                     "\"C:\\Games\\LILIES\\Lilies\\Binaries\\Win64\\LiliesSteam-Win64-Shipping.exe\" Lilies \n"
                                     "C:\\Games\\LILIES\n";
        CHECK(!pc5_handoff_env(lroot, "lilies", handoff, sizeof(handoff), dir, sizeof(dir)), "the hand-off's file");
        write_text(handoff, handed);
        CHECK(pc5_handoff_take(lroot, "lilies", error, sizeof(error)) == -1 && strstr(error, "isn't one of the game's"),
              "its drive not looked at: refused: %s", error);
        pc5_usb_roots(usb_roots);
        write_text(handoff, handed);
        CHECK(pc5_handoff_take(lroot, "lilies", error, sizeof(error)) == 1, "its drive looked at: taken: %s", error);
        if (lib) pw_wine_library_load(lib, lroot);
        profile = lib ? pw_wine_library_find(lib, "lilies") : NULL;
        CHECK(profile && !strcmp(profile->app.executable, "C:\\Games\\LILIES\\Lilies\\Binaries\\Win64\\LiliesSteam-Win64-Shipping.exe") &&
              !strcmp(profile->app.arguments, "Lilies"),
              "the game's program and its argument: %s | %s", profile ? profile->app.executable : "",
              profile ? profile->app.arguments : "");
        pc5_usb_roots(NULL);
        CHECK(!pc5_usb_relative("/mnt/ext0/PC5/LILIES", rel, sizeof(rel)) && !strcmp(rel, "PC5/LILIES") &&
              !pc5_usb_relative("/mnt/ext1/PC5/LILIES", rel, sizeof(rel)) && !pc5_usb_relative("/mnt/usb7/PC5", rel, sizeof(rel)),
              "extended storage among the drives by default");
        CHECK(pc5_usb_relative("/mnt/ext2/PC5", rel, sizeof(rel)) && pc5_usb_relative("/data/PC5", rel, sizeof(rel)),
              "and nothing else");
        pc5_free(lib);
        path(dir, sizeof(dir), "rm -rf '%s/handoff-ext'", work);
        run(dir);
    }
    /* A batch file chosen as the game's program: the profile starts the program it starts,
     * with its options, then launch.txt's, in its folder. */
    {
        char error[PC5_ERROR], game_dir[PC5_PATH], program[PC5_PATH];
        static Pc5Folder copy;
        int batch = -1, own = -1;
        path(file, sizeof(file), "%s/neondrift/drive_c/Games/NeonDrift/Start Game.cmd", prefixes);
        write_text(file, "@echo off\nrem from a repack\npushd \"%~dp0data\"\nset OPTS=-windowed -lang en\n"
                         "\"%~dp0NeonDrift\" %OPTS%\npopd\n");
        path(game_dir, sizeof(game_dir), "%s/neondrift/drive_c/Games/NeonDrift", prefixes);
        CHECK(!pc5_folder_inspect(game_dir, "NeonDrift", &copy), "inspect the copy");
        for (int i = 0; i < copy.exe_count; i++) {
            if (!strcmp(copy.exes[i].path, "Start Game.cmd")) batch = i;
            if (!strcmp(copy.exes[i].path, "NeonDrift.exe")) own = i;
        }
        CHECK(batch == 0 && own > 0, "the batch file first: %d %d", batch, own);
        CHECK(batch >= 0 && !pc5_game_set_program(root, "neondrift", &copy, batch, error, sizeof(error)), "batch: %s", error);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && !strcmp(profile->app.executable, "C:\\Games\\NeonDrift\\NeonDrift.exe") &&
              !strcmp(profile->app.arguments, "-windowed -lang en -fullscreen") &&
              !strcmp(profile->app.working_directory, "C:\\Games\\NeonDrift\\data"),
              "its program, options and folder: %s | %s | %s", profile ? profile->app.executable : "",
              profile ? profile->app.arguments : "", profile ? profile->app.working_directory : "");
        CHECK(!pc5_game_program(root, "neondrift", program, sizeof(program)) && strstr(program, "/NeonDrift/NeonDrift.exe"),
              "the program it starts: %s", program);
        /* A batch file that no longer starts one of the game's programs: refused, said why. */
        write_text(file, "echo nothing\n");
        CHECK(pc5_profile_refresh(root, "neondrift", error, sizeof(error)) == -1 &&
              strstr(error, "doesn't start any of the game's programs"), "said why: %s", error);
        CHECK(own >= 0 && !pc5_game_set_program(root, "neondrift", &copy, own, error, sizeof(error)), "back: %s", error);
        unlink(file);
    }

    /* More games: an engine game (a second id from the same name isn't needed), an OpenGL one. */
    CHECK(install_folder("Orbital Nine", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE && !strcmp(id, "orbital-nine"), "engine game %s", id);
    CHECK(install_folder("Starfall", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE, "opengl game");
    pw_wine_library_load(pw, root);
    profile = pw_wine_library_find(pw, "starfall");
    CHECK(profile && profile->app.graphics == PW_APP_GRAPHICS_ZINK && profile->app.architecture == PW_APP_ARCH_PE32,
          "starfall: opengl pe32");
    profile = pw_wine_library_find(pw, "orbital-nine");
    CHECK(profile && strstr(profile->app.executable, "OrbitalNine-Win64-Shipping.exe"), "orbital: %s",
          profile ? profile->app.executable : "-");
    CHECK(profile && !profile->winedebug[0], "the title's Wine log channels");
    /* Unreal's starter chosen as the program (<Name>.exe beside Engine): its game's -Shipping program
     * is started in its place, the starter's check for Visual C++ and its installer skipped. */
    {
        char why[PC5_ERROR], file[PC5_PATH], from[PC5_PATH], notes[4096];
        Pc5Info info, before;
        CHECK(!pc5_info_read(root, "orbital-nine", &info), "orbital's notes");
        before = info;
        path(file, sizeof(file), "%s/prefixes/orbital-nine/drive_c/Games/Orbital Nine/Rover.exe", root);
        write_text(file, "MZ");
        path(file, sizeof(file), "%s/prefixes/orbital-nine/drive_c/Games/Orbital Nine/Engine/Binaries/ThirdParty/x.txt", root);
        write_text(file, "x");
        path(file, sizeof(file), "%s/prefixes/orbital-nine/drive_c/Games/Orbital Nine/rover/Binaries/Win64/Rover-Win64-Shipping.exe",
             root);
        path(from, sizeof(from), "%s/launcher.exe", programs);
        copy_file(from, file);
        pc5_copy(info.exe, sizeof(info.exe), "Rover.exe");
        path(file, sizeof(file), "%s/prefixes/orbital-nine/pc5/info.txt", root);
        CHECK(!pc5_info_text(&info, notes, sizeof(notes)) && !pc5_write_file(file, notes, strlen(notes)), "the starter chosen");
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && strstr(profile->app.executable, "rover\\Binaries\\Win64\\Rover-Win64-Shipping.exe"),
              "the starter's game: %s", profile ? profile->app.executable : "-");
        /* Without its game's program beside it, the starter is what starts. */
        path(file, sizeof(file), "%s/prefixes/orbital-nine/drive_c/Games/Orbital Nine/rover/Binaries/Win64/Rover-Win64-Shipping.exe",
             root);
        unlink(file);
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && strstr(profile->app.executable, "Orbital Nine\\Rover.exe"), "no game beside it: %s",
              profile ? profile->app.executable : "-");
        path(file, sizeof(file), "%s/prefixes/orbital-nine/pc5/info.txt", root);
        CHECK(!pc5_info_text(&before, notes, sizeof(notes)) && !pc5_write_file(file, notes, strlen(notes)), "orbital as it was");
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
    }
    /* The player's channels for one game (winedebug.txt), for a report: in its profile while the file is there. */
    {
        char why[PC5_ERROR], debug[PC5_PATH];
        path(debug, sizeof(debug), "%s/prefixes/orbital-nine/pc5/winedebug.txt", root);
        write_text(debug, "# for issue 84\n\n  err+all,+loaddll,+process,+seh,+mmdevapi  \r\nwarn+all\n");
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && !strcmp(profile->winedebug, "err+all,+loaddll,+process,+seh,+mmdevapi"), "its channels: %s",
              profile ? profile->winedebug : "-");
        write_text(debug, "+seh; rm -rf /\n");
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && !profile->winedebug[0], "anything but channels is left out");
        unlink(debug);
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && !profile->winedebug[0], "gone with the file");
        /* Graphics API, a Direct3D 12 game: Wine's VKD3D (all of Direct3D Wine's own, drawn with Vulkan);
         * WineD3D on Vulkan isn't one of its choices, so it starts as Auto. */
        Pc5Controls k;
        pc5_controls_load(root, "orbital-nine", &k);
        k.graphics = PC5_GRAPHICS_WINE;
        pc5_controls_save(root, "orbital-nine", &k);
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && profile->app.graphics == PW_APP_GRAPHICS_DXVK &&
              strstr(profile->app.dll_overrides, "d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core,amd_ags_x64=b") &&
              wine_d3d_vulkan(profile), "Wine's VKD3D: Wine's DLLs: %s", profile ? profile->app.dll_overrides : "-");
        k.graphics = PC5_GRAPHICS_WINE_VULKAN;
        pc5_controls_save(root, "orbital-nine", &k);
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && strstr(profile->app.dll_overrides, "d3d12,d3d12core,dxgi=n") && wine_d3d_vulkan(profile),
              "not a Direct3D 12 choice: Auto (VKD3D-Proton)");
        k.graphics = PC5_GRAPHICS_AUTO;
        pc5_controls_save(root, "orbital-nine", &k);
        CHECK(!pc5_profile_refresh(root, "orbital-nine", why, sizeof(why)), "refreshed: %s", why);
        /* A Direct3D 11 game: WineD3D on OpenGL (Zink), then on Vulkan, its winedebug.txt in the same [debug]. */
        char neon_debug[PC5_PATH];
        path(neon_debug, sizeof(neon_debug), "%s/prefixes/neondrift/pc5/winedebug.txt", root);
        pc5_controls_load(root, "neondrift", &k);
        k.graphics = PC5_GRAPHICS_WINE;
        pc5_controls_save(root, "neondrift", &k);
        CHECK(!pc5_profile_refresh(root, "neondrift", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->app.graphics == PW_APP_GRAPHICS_ZINK &&
              strstr(profile->app.dll_overrides, "d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core,amd_ags_x64=b") &&
              !profile->debug_env_count, "WineD3D: Wine's DLLs, on OpenGL: %s", profile ? profile->app.dll_overrides : "-");
        k.graphics = PC5_GRAPHICS_WINE_VULKAN;
        pc5_controls_save(root, "neondrift", &k);
        write_text(neon_debug, "+d3d\n");
        CHECK(!pc5_profile_refresh(root, "neondrift", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->app.graphics == PW_APP_GRAPHICS_DXVK &&
              strstr(profile->app.dll_overrides, "dxgi,d3d12,d3d12core,amd_ags_x64=b") && profile->debug_env_count == 1 &&
              !strcmp(profile->debug_env[0].name, "WINE_D3D_CONFIG") &&
              !strcmp(profile->debug_env[0].value, "renderer=vulkan") && !strcmp(profile->winedebug, "+d3d"),
              "WineD3D on Vulkan, with the game's channels: %s %s", profile ? profile->app.dll_overrides : "-",
              profile ? profile->winedebug : "-");
        unlink(neon_debug);
        k.graphics = PC5_GRAPHICS_AUTO;
        pc5_controls_save(root, "neondrift", &k);
        CHECK(!pc5_profile_refresh(root, "neondrift", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "neondrift");
        CHECK(profile && profile->app.graphics == PW_APP_GRAPHICS_DXVK &&
              strstr(profile->app.dll_overrides, "dxgi=n") && wine_d3d_vulkan(profile),
              "Auto: DXVK again, Wine's own Direct3D (DirectDraw, a hardware check) on Vulkan");
        /* An OpenGL game has no choice: what is saved for it is left out. */
        pc5_controls_load(root, "starfall", &k);
        k.graphics = PC5_GRAPHICS_WINE_VULKAN;
        pc5_controls_save(root, "starfall", &k);
        CHECK(!pc5_profile_refresh(root, "starfall", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "starfall");
        /* (a 32-bit game: told at most 2 GB of video memory, Video memory's Auto) */
        CHECK(profile && profile->app.graphics == PW_APP_GRAPHICS_ZINK && profile->debug_env_count == 1 &&
              !strcmp(profile->debug_env[0].name, "WINE_D3D_CONFIG") &&
              !strcmp(profile->debug_env[0].value, "VideoMemorySize=2048"), "OpenGL: as it was, 2 GB of video memory told: %s",
              profile && profile->debug_env_count ? profile->debug_env[0].value : "-");
        /* Video memory: Full: told all of it. */
        k.graphics = PC5_GRAPHICS_AUTO;
        k.video_memory_full = 1;
        pc5_controls_save(root, "starfall", &k);
        CHECK(!pc5_profile_refresh(root, "starfall", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "starfall");
        CHECK(profile && !profile->debug_env_count, "Video memory: Full: nothing told");
        {
            Pc5Controls back;
            pc5_controls_load(root, "starfall", &back);
            CHECK(back.video_memory_full == 1, "kept in its controls");
        }
        /* 6 GB: kept, and Wine's own Direct3D is told nothing (it's DXVK's dxgi's). */
        k.video_memory_full = 0;
        k.video_memory_mb = 6144;
        pc5_controls_save(root, "starfall", &k);
        {
            Pc5Controls back;
            pc5_controls_load(root, "starfall", &back);
            CHECK(back.video_memory_mb == 6144 && !back.video_memory_full, "6 GB kept in its controls");
        }
        /* A smaller size chosen: told that (a 32-bit game, 1 GB). */
        k.video_memory_mb = 1024;
        pc5_controls_save(root, "starfall", &k);
        CHECK(!pc5_profile_refresh(root, "starfall", why, sizeof(why)), "refreshed: %s", why);
        pw_wine_library_load(pw, root);
        profile = pw_wine_library_find(pw, "starfall");
        CHECK(profile && profile->debug_env_count && strstr(profile->debug_env[0].value, "VideoMemorySize=1024"),
              "1 GB told: %s", profile && profile->debug_env_count ? profile->debug_env[0].value : "-");
        {
            Pc5Controls back;
            pc5_controls_load(root, "starfall", &back);
            CHECK(back.video_memory_mb == 1024 && !strcmp(pc5_video_memory_key(&back), "1gb"), "1 GB kept in its controls");
            CHECK(pc5_video_memory_level(&back, 1) == 1, "the second of a 32-bit game's sizes");
            pc5_video_memory_set(&back, 1, 3);
            CHECK(back.video_memory_mb == 3072 && !back.video_memory_full, "then 3 GB");
            pc5_video_memory_set(&back, 1, 4);
            CHECK(back.video_memory_full && !back.video_memory_mb, "then Maximum");
            pc5_video_memory_set(&back, 0, 0);
            CHECK(back.video_memory_mb == 2048 && !back.video_memory_full, "a 64-bit game's least: 2 GB");
        }
        k.video_memory_mb = 0;
        k.video_memory_full = 0;
        pc5_controls_save(root, "starfall", &k);
        CHECK(!pc5_profile_refresh(root, "starfall", why, sizeof(why)), "refreshed: %s", why);
    }
    /* The player's own mapping: saved from one game, a new game starts with it, and it can be put
     * on a game that has its own; the rest of a game's controls stay its own. */
    {
        Pc5Controls mine, fresh, other;
        CHECK(!pc5_controls_mapping_exists(root), "no mapping of the player's yet");
        pc5_controls_default(&mine);
        mine.stick[0] = PC5_STICK_POINTER;
        mine.stick[1] = PC5_STICK_KEYS;
        mine.speed = 7;
        mine.slow_button = 2;
        mine.slow_percent = 30;
        mine.key[0] = (uint8_t)(pc5_key_count - 1);
        mine.mode = PC5_PAD_KEYBOARD;
        CHECK(!pc5_controls_mapping_save(root, &mine) && pc5_controls_mapping_exists(root), "saved as the player's mapping");
        CHECK(pc5_controls_load(root, "never-set-up", &fresh) && fresh.stick[0] == PC5_STICK_POINTER && fresh.speed == 7 &&
              fresh.slow_button == 2 && fresh.slow_percent == 30 && fresh.key[0] == pc5_key_count - 1 &&
              fresh.mode == PC5_PAD_XBOX, "a new game starts with it (its mode its own)");
        pc5_controls_default(&other);
        other.cpu_sharing = 1;
        CHECK(!pc5_controls_mapping_load(root, &other) && other.speed == 7 && other.cpu_sharing == 1 &&
              other.key[0] == pc5_key_count - 1, "put on a game: the mapping only");
        char mapping[PC5_PATH];
        path(mapping, sizeof(mapping), "%s/pc5/mapping.txt", root);
        unlink(mapping);
    }
    /* The choices each kind of game has, and their names. */
    {
        Pc5Graphics choices[PC5_GRAPHICS_COUNT];
        CHECK(pc5_graphics_choices(PC5_API_D3D11, choices) == 3 && choices[1] == PC5_GRAPHICS_WINE_VULKAN &&
              choices[2] == PC5_GRAPHICS_WINE, "Direct3D 11: Auto, Alternative (WineD3D on Vulkan), Compatibility (WineD3D)");
        CHECK(pc5_graphics_choices(PC5_API_D3D12, choices) == 2 && choices[1] == PC5_GRAPHICS_WINE &&
              !strcmp(pc5_graphics_name(PC5_GRAPHICS_WINE, PC5_API_D3D12), "Alternative") &&
              !strcmp(pc5_graphics_tech_name(PC5_GRAPHICS_WINE, PC5_API_D3D12), "Wine's VKD3D"), "Direct3D 12: Auto, Alternative (Wine's VKD3D)");
        CHECK(pc5_graphics_choices(PC5_API_DDRAW, choices) == 3 && choices[1] == PC5_GRAPHICS_WINE_VULKAN &&
              choices[2] == PC5_GRAPHICS_WINE_2D, "DirectDraw: Auto (WineD3D already), WineD3D on Vulkan, 2D only");
        CHECK(!pc5_graphics_choices(PC5_API_OPENGL, choices) && !pc5_graphics_choices(PC5_API_VULKAN, choices),
              "OpenGL, Vulkan: none");
        CHECK(pc5_graphics_choices(PC5_API_GDI, choices) == 2 &&
              !strcmp(pc5_graphics_name(PC5_GRAPHICS_WINDOWS_ONLY, PC5_API_GDI), "Windows only") &&
              !strcmp(pc5_graphics_tech_name(PC5_GRAPHICS_WINDOWS_ONLY, PC5_API_GDI), "Windows only"),
              "plain drawing: Auto, Windows only");
        CHECK(!strcmp(pc5_graphics_name(PC5_GRAPHICS_WINE_VULKAN, PC5_API_D3D9), "Alternative") &&
              !strcmp(pc5_graphics_name(PC5_GRAPHICS_WINE, PC5_API_D3D9), "Compatibility (slow)") &&
              !strcmp(pc5_graphics_name(PC5_GRAPHICS_WINE_2D, PC5_API_DDRAW), "2D only") &&
              !strcmp(pc5_graphics_name(PC5_GRAPHICS_AUTO, PC5_API_D3D9), "Auto"), "the menu's names");
        CHECK(!strcmp(pc5_graphics_tech_name(PC5_GRAPHICS_WINE_VULKAN, PC5_API_D3D9), "WineD3D on Vulkan") &&
              !strcmp(pc5_graphics_tech_name(PC5_GRAPHICS_WINE, PC5_API_D3D9), "WineD3D") &&
              !strcmp(pc5_graphics_tech_name(PC5_GRAPHICS_WINE_2D, PC5_API_DDRAW), "WineD3D 2D only"), "the logs' names");
    }
    /* Installing the same folder again makes a second game, never a second copy over the first. */
    CHECK(install_folder("NeonDrift", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE && !strcmp(id, "neondrift-2"), "second: %s", id);

    /* Cancelled: nothing stays. */
    CHECK(install_folder("NeonDrift", 1, 0, id, sizeof(id)) == PC5_INSTALL_CANCELLED, "cancel");
    path(file, sizeof(file), "%s/profiles/%s.profile", root, id);
    CHECK(!pc5_exists(file), "no profile after cancel");
    CHECK(count_entries(prefixes, ".installing-") == 0, "no staging after cancel");
    /* A copy that doesn't match: refused, nothing stays. */
    CHECK(install_folder("NeonDrift", 0, 1, id, sizeof(id)) == PC5_INSTALL_FAILED, "verify catches a bad copy");
    path(file, sizeof(file), "%s/%s", prefixes, id);
    CHECK(!pc5_exists(file) && count_entries(prefixes, ".installing-") == 0, "nothing kept after a bad copy");
    CHECK(install_verified, "read back as it is checked");
    /* Check copied games off: copied, never read back; then uninstalled, so the library is as it was. */
    install_unchecked = 1;
    CHECK(install_folder("NeonDrift", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE && !install_verified, "not checked: %s", id);
    install_unchecked = 0;
    {
        char copy[PC5_PATH], from[PC5_PATH];
        path(copy, sizeof(copy), "%s/%s/drive_c/Games/NeonDrift/data/level1.pak", prefixes, id);
        path(from, sizeof(from), "%s/NeonDrift/data/level1.pak", usb);
        CHECK(same_files(copy, from), "copied whole all the same");
        Pc5Remove remove = { 0 };
        int at = !pc5_library_load(root, &library) ? pc5_library_find(&library, id) : -1, steps = 0;
        CHECK(at >= 0 && !pc5_remove_begin(&remove, root, &library.games[at], &library), "unchecked game uninstalled");
        while (at >= 0 && pc5_remove_step(&remove, 50) && steps++ < 1000) {}
        pc5_remove_end(&remove);
    }

    /* The library as PC5 shows it. */
    CHECK(!pc5_library_load(root, &library), "library");
    CHECK(library.count == 4, "four games: %d", library.count);
    int neon = pc5_library_find(&library, "neondrift");
    CHECK(neon >= 0 && library.games[neon].pc5 && library.games[neon].playable, "neondrift playable");
    CHECK(neon >= 0 && strstr(library.games[neon].detail, "64-bit \xc2\xb7 DirectX 11 \xc2\xb7 "), "detail: %s",
          neon >= 0 ? library.games[neon].detail : "");
    pc5_free(pw);
}

static void test_uninstall(void)
{
    char file[PC5_PATH], prefixes[PC5_PATH], usb_file[PC5_PATH];
    Pc5Library library;
    Pc5Remove remove;

    path(prefixes, sizeof(prefixes), "%s/prefixes", root);
    /* A save, made after installing; logs of this game and another. */
    path(file, sizeof(file), "%s/neondrift/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", prefixes);
    write_text(file, "save");
    path(file, sizeof(file), "%s/logs/session-1.log", root);
    write_text(file, "PW_REPORT/1 build=x profile=neondrift cycle=1 pid=1 time=1\nline\n");
    path(file, sizeof(file), "%s/logs/session-2.log", root);
    write_text(file, "PW_REPORT/1 build=x profile=starfall cycle=1 pid=1 time=1\nline\n");
    /* A game PC5 didn't install, sharing nothing. */
    path(file, sizeof(file), "%s/profiles/handmade.profile", root);
    write_text(file, "[application]\nid = handmade\nname = Hand Made\nexecutable = C:\\hm.exe\nworking_directory = C:\\\n"
                     "prefix = default\nruntime = wine-wow64\narchitecture = pe32\ngraphics = gdi\n");
    path(file, sizeof(file), "%s/prefix/system.reg", root);
    write_text(file, "shared");

    pc5_library_load(root, &library);
    int i = pc5_library_find(&library, "neondrift");
    CHECK(i >= 0, "found");
    CHECK(!pc5_remove_begin(&remove, root, &library.games[i], &library), "remove begins");
    /* At once: out of the library, its folder moved aside. */
    path(file, sizeof(file), "%s/profiles/neondrift.profile", root);
    CHECK(!pc5_exists(file), "profile gone at once");
    path(file, sizeof(file), "%s/neondrift", prefixes);
    CHECK(!pc5_exists(file) && count_entries(prefixes, ".removing-neondrift") == 1, "moved aside");
    while (pc5_remove_step(&remove, 1)) {}
    CHECK(remove.done && !remove.failed, "removed (%s)", remove.error);
    pc5_remove_end(&remove);
    CHECK(count_entries(prefixes, ".removing-") == 0, "nothing left");
    path(file, sizeof(file), "%s/logs/session-1.log", root);
    CHECK(!pc5_exists(file), "its log deleted");
    path(file, sizeof(file), "%s/logs/session-2.log", root);
    CHECK(pc5_exists(file), "another game's log kept");
    path(file, sizeof(file), "%s/neondrift-2/system.reg", prefixes);
    CHECK(pc5_exists(file), "the second copy is another game and stays");
    path(usb_file, sizeof(usb_file), "%s/NeonDrift/NeonDrift.exe", usb);
    CHECK(pc5_is_file(usb_file), "USB untouched");
    path(file, sizeof(file), "%s/profiles/profiles.lst", root);
    {
        Pc5Buf text = { 0 };
        pc5_read_file(file, &text, 4096);
        CHECK(!strstr((char *)text.data, "neondrift.profile\n") && strstr((char *)text.data, "neondrift-2.profile\n"),
              "index updated: %s", (char *)text.data);
        pc5_buf_free(&text);
        /* The hand-made game isn't in the index; put it there so prospero-win offers it. */
        write_text(file, "neondrift-2.profile\norbital-nine.profile\nstarfall.profile\nhandmade.profile\n");
    }

    /* The default prefix is shared: uninstalling that game keeps it. */
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, "handmade");
    CHECK(i >= 0 && !library.games[i].pc5, "hand-made game listed");
    if (i >= 0) {
        CHECK(!pc5_remove_begin(&remove, root, &library.games[i], &library) && remove.done, "profile only");
        pc5_remove_end(&remove);
    }
    path(file, sizeof(file), "%s/prefix/system.reg", root);
    CHECK(pc5_exists(file), "shared prefix kept");

    /* A PC5 game whose profile can't be read: uninstalling it deletes its folder too. */
    {
        Pc5Info info = { "Broken Game", "Broken", "Broken.exe", 64, PC5_API_D3D11, 5, 1, "", "" };
        char text[1024];
        path(file, sizeof(file), "%s/broken/system.reg", prefixes);
        write_text(file, "registry");
        path(file, sizeof(file), "%s/broken/drive_c/Games/Broken/data.pak", prefixes);
        write_text(file, "a big file");
        CHECK(!pc5_info_text(&info, text, sizeof(text)), "its info");
        path(file, sizeof(file), "%s/broken/pc5/info.txt", prefixes);
        write_text(file, text);
        path(file, sizeof(file), "%s/profiles/broken.profile", root);
        write_text(file, "[application]\nid = broken\nname = Broken Game\nlaunch_options = -x\n");
        path(file, sizeof(file), "%s/profiles/profiles.lst", root);
        write_text(file, "neondrift-2.profile\norbital-nine.profile\nstarfall.profile\nbroken.profile\n");
        pc5_library_load(root, &library);
        i = pc5_library_find(&library, "broken");
        CHECK(i >= 0 && library.games[i].problem[0] && !library.games[i].playable &&
              !strcmp(library.games[i].prefix, "broken") && !strcmp(library.games[i].title, "Broken Game"),
              "listed with its problem and its folder: %s", i >= 0 ? library.games[i].prefix : "-");
        if (i >= 0) {
            CHECK(!pc5_remove_begin(&remove, root, &library.games[i], &library), "broken one begins");
            while (pc5_remove_step(&remove, 1)) {}
            CHECK(remove.done && !remove.failed, "broken one removed (%s)", remove.error);
            pc5_remove_end(&remove);
        }
        path(file, sizeof(file), "%s/broken", prefixes);
        CHECK(!pc5_exists(file) && count_entries(prefixes, ".removing-") == 0, "its folder deleted");
        path(file, sizeof(file), "%s/profiles/broken.profile", root);
        CHECK(!pc5_exists(file), "its profile deleted");
    }

    /* Cut short: the folder moved aside but not deleted; and an install's staging. */
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, "neondrift-2");
    CHECK(i >= 0 && !pc5_remove_begin(&remove, root, &library.games[i], &library), "second begins");
    pc5_remove_end(&remove);
    path(file, sizeof(file), "%s/.installing-ghost/drive_c/x.dat", prefixes);
    write_text(file, "half");
    /* and a PC5 game whose profile went missing */
    path(file, sizeof(file), "%s/profiles/starfall.profile", root);
    unlink(file);
    pc5_library_load(root, &library);
    CHECK(library.leftovers == 2, "two leftovers: %d", library.leftovers);
    memset(&remove, 0, sizeof(remove));
    int rounds = 0;
    while (pc5_recover_step(root, &remove, 1) && rounds < 100000) rounds++;
    pc5_remove_end(&remove);
    CHECK(count_entries(prefixes, ".removing-") == 0 && count_entries(prefixes, ".installing-") == 0, "leftovers finished");
    CHECK(pc5_exists(file), "lost profile written again");
    pc5_library_load(root, &library);
    CHECK(library.count == 2 && pc5_library_find(&library, "starfall") >= 0 && pc5_library_find(&library, "orbital-nine") >= 0,
          "two games left: %d", library.count);
}

/* A newer copy of a game over its folder: its saves and settings stay. */
static void test_game_update(void)
{
    char kept_root[PC5_PATH], id[PC5_ID], game[PC5_PATH], newer[PC5_PATH], file[PC5_PATH], other[PC5_PATH];
    char prefixes[PC5_PATH];
    Pc5Folder folder;
    Pc5Install install;
    Pc5InstallPhase phase;
    Pc5Info info;
    Pc5Remove remove;
    int steps;

    pc5_copy(kept_root, sizeof(kept_root), root);
    path(root, sizeof(root), "%s/data-update/prospero-win", work);
    path(prefixes, sizeof(prefixes), "%s/prefixes", root);
    CHECK(install_folder("NeonDrift", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE, "update: installed");
    path(game, sizeof(game), "%s/%s/drive_c/Games/NeonDrift", prefixes, id);
    /* What the game made itself in its folder, and the player's settings there. */
    path(file, sizeof(file), "%s/save/slot1.sav", game);
    write_text(file, "my save");
    path(file, sizeof(file), "%s/settings.ini", game);
    write_text(file, "fov=90");
    /* The newer copy: a level changed in a folder named in another case, one added, a new
     * folder; the uninstaller and the redistributables gone. */
    path(newer, sizeof(newer), "%s/NeonDrift v2", usb);
    path(file, sizeof(file), "%s/NeonDrift/NeonDrift.exe", usb);
    path(other, sizeof(other), "%s/NeonDrift.exe", newer);
    copy_file(file, other);
    path(file, sizeof(file), "%s/DATA/LEVEL1.pak", newer);
    write_text(file, "LEVEL ONE v2\n");
    path(file, sizeof(file), "%s/DATA/level2.pak", newer);
    write_text(file, "LEVEL TWO\n");
    path(file, sizeof(file), "%s/bonus/extra.txt", newer);
    write_text(file, "new");
    CHECK(!pc5_folder_inspect(newer, "NeonDrift v2", &folder), "newer copy read");
    CHECK(!pc5_update_begin(&install, root, id, &folder), "update begins: %s", install.error);
    steps = 0;
    do phase = pc5_install_step(&install, 1);
    while (phase < PC5_INSTALL_DONE && ++steps < 100000);
    CHECK(phase == PC5_INSTALL_DONE, "updated: %d %s", (int)phase, install.error);
    pc5_install_end(&install);
    path(file, sizeof(file), "%s/data/level1.pak", game);
    CHECK(file_is(file, "LEVEL ONE v2\n"), "a file replaced, in the case the game had");
    path(file, sizeof(file), "%s/DATA", game);
    CHECK(!pc5_exists(file), "no second folder in another case");
    path(file, sizeof(file), "%s/data/level2.pak", game);
    CHECK(file_is(file, "LEVEL TWO\n"), "a file added to the game's folder");
    path(file, sizeof(file), "%s/bonus/extra.txt", game);
    CHECK(file_is(file, "new"), "a new folder");
    path(file, sizeof(file), "%s/save/slot1.sav", game);
    CHECK(file_is(file, "my save"), "the game's own save stays");
    path(file, sizeof(file), "%s/settings.ini", game);
    CHECK(file_is(file, "fov=90"), "its settings stay");
    path(file, sizeof(file), "%s/unins000.exe", game);
    CHECK(pc5_is_file(file), "a file the copy doesn't have stays");
    CHECK(count_entries(prefixes, ".updating-") == 0, "no copy left");
    CHECK(!pc5_info_read(root, id, &info) && info.files == folder.files && info.bytes == folder.bytes &&
          !strcmp(info.folder, "NeonDrift") && !strcmp(info.exe, "NeonDrift.exe"), "notes updated: %u files", (unsigned)info.files);
    path(file, sizeof(file), "%s/profiles/%s.profile", root, id);
    CHECK(pc5_is_file(file), "its profile");
    {
        Pc5Buf text = { 0 };
        path(file, sizeof(file), "%s/%s/pc5/files.txt", prefixes, id);
        pc5_read_file(file, &text, 1 << 20);
        pc5_buf_terminate(&text);
        CHECK(text.data && strstr((char *)text.data, "bonus/extra.txt\n") && strstr((char *)text.data, "unins000.exe\n") &&
              strstr((char *)text.data, "data/level1.pak\n") && !strstr((char *)text.data, "DATA/LEVEL1.pak") &&
              !strstr((char *)text.data, "save/slot1.sav"), "the game's files: the old and the copy's, once each");
        pc5_buf_free(&text);
    }
    /* An unfinished update goes with the game; its id isn't given out while it is there. */
    {
        char ghost[PC5_ID];
        path(file, sizeof(file), "%s/.updating-ghost/files/x.dat", prefixes);
        write_text(file, "x");
        CHECK(!pc5_new_id(root, "Ghost", ghost, sizeof(ghost)) && !strcmp(ghost, "ghost-2"), "id: %s", ghost);
        path(file, sizeof(file), "%s/.updating-ghost", prefixes);
        char command[2 * PC5_PATH];
        snprintf(command, sizeof(command), "rm -rf '%s'", file);
        run(command);
    }

    /* A folder without the game's program: refused, nothing made. */
    {
        Pc5Folder wrong;
        path(file, sizeof(file), "%s/NeonDrift/NeonDrift.exe", usb);
        path(other, sizeof(other), "%s/Not It/Other.exe", usb);
        copy_file(file, other);
        path(other, sizeof(other), "%s/Not It", usb);
        CHECK(!pc5_folder_inspect(other, "Not It", &wrong), "other folder read");
        CHECK(pc5_update_begin(&install, root, id, &wrong) && strstr(install.error, "NeonDrift.exe"),
              "refused: %s", install.error);
        pc5_install_end(&install);
        CHECK(count_entries(prefixes, ".updating-") == 0, "nothing made");
        char command[PC5_PATH + 32];
        snprintf(command, sizeof(command), "rm -rf '%s/Not It'", usb);
        run(command);
    }

    /* Stopped while copying: the game as it was. */
    path(file, sizeof(file), "%s/DATA/LEVEL1.pak", newer);
    write_text(file, "LEVEL ONE v3\n");
    CHECK(!pc5_update_begin(&install, root, id, &folder), "second update begins");
    steps = 0;
    do {
        phase = pc5_install_step(&install, 1);
        if (phase == PC5_INSTALL_COPY) pc5_install_cancel(&install);
    } while (phase < PC5_INSTALL_DONE && ++steps < 100000);
    CHECK(phase == PC5_INSTALL_CANCELLED, "stopped: %d", (int)phase);
    pc5_install_end(&install);
    path(file, sizeof(file), "%s/data/level1.pak", game);
    CHECK(file_is(file, "LEVEL ONE v2\n") && count_entries(prefixes, ".updating-") == 0, "unchanged, nothing left");

    /* Cut short: a copy that wasn't whole is deleted at the next start; a whole one (its notes
     * written) is put in place then. */
    path(file, sizeof(file), "%s/.updating-%s/files/data/level1.pak", prefixes, id);
    write_text(file, "HALF");
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    path(file, sizeof(file), "%s/data/level1.pak", game);
    CHECK(file_is(file, "LEVEL ONE v2\n") && count_entries(prefixes, ".updating-") == 0, "a half copy deleted");
    {
        char text[2048];
        Pc5Info whole = info;
        whole.files = 99;
        path(file, sizeof(file), "%s/.updating-%s/files/Data/Level1.pak", prefixes, id);
        write_text(file, "LEVEL ONE v3\n");
        path(file, sizeof(file), "%s/.updating-%s/files/data/sub", prefixes, id);
        pc5_mkdirs(file);
        pc5_info_text(&whole, text, sizeof(text));
        path(file, sizeof(file), "%s/.updating-%s/info.txt", prefixes, id);
        write_text(file, text);
    }
    Pc5Library library;
    pc5_library_load(root, &library);
    CHECK(library.leftovers == 1, "a leftover: %d", library.leftovers);
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    path(file, sizeof(file), "%s/data/level1.pak", game);
    CHECK(file_is(file, "LEVEL ONE v3\n") && count_entries(prefixes, ".updating-") == 0, "a whole copy put in place");
    CHECK(!pc5_info_read(root, id, &info) && info.files == 99, "its notes too: %u", (unsigned)info.files);
    pc5_copy(root, sizeof(root), kept_root);
}

/* Playing from a USB drive reads a little of the game's biggest file first: a drive too slow
 * (a USB 2.0 port) is refused, saying why and where to plug it in; a game with no big file
 * isn't timed. A game in PC5's INSTALL folder is never played from there. */
static void test_play_speed(void)
{
    char drive[PC5_PATH], dir[PC5_PATH], file[PC5_PATH], kept_root[PC5_PATH];
    Pc5Folder folder;
    Pc5Install install;
    Pc5Image cover = { 0 };

    pc5_copy(kept_root, sizeof(kept_root), root);
    path(root, sizeof(root), "%s/data-speed/prospero-win", work);
    path(drive, sizeof(drive), "%s/speed-drive", work);
    path(file, sizeof(file), "rm -rf '%s' '%s/data-speed' && mkdir -p '%s/Big/data' && cp '%s/NeonDrift/NeonDrift.exe' "
         "'%s/Big/' && head -c 20000000 /dev/urandom > '%s/Big/data/big.pak'", drive, work, drive, usb, drive, drive);
    run(file);
    path(dir, sizeof(dir), "%s/Big", drive);
    double speed = pc5_usb_read_speed(dir);
    CHECK(speed > 0, "a big file is timed: %.0f MB/s", speed);
    path(file, sizeof(file), "%s/NeonDrift", usb);
    CHECK(pc5_usb_read_speed(file) == 0, "a small game isn't");
    const char *roots[] = { drive, NULL };
    pc5_usb_roots(roots);
    CHECK(!pc5_folder_inspect(dir, "Big", &folder), "read");
    /* Installed on the drive it is on, in a slow port: refused, saying why and where instead. */
    double kept = pc5_play_min_speed;
    pc5_play_min_speed = 1e9;
    CHECK(pc5_install_begin_on_usb(&install, root, template_prefix, &folder, 0, &cover, 0, "icon", drive) &&
              strstr(install.error, "too slow to play from") && strstr(install.error, "on the back") &&
              strstr(install.error, "Installing to the console still works"),
          "too slow: refused, saying why: %s", install.error);
    pc5_install_end(&install);
    pc5_play_min_speed = kept;
    CHECK(!pc5_install_begin_on_usb(&install, root, template_prefix, &folder, 0, &cover, 0, "icon", drive), "fast enough: %s",
          install.error);
    pc5_install_cancel(&install);
    while (pc5_install_step(&install, 5) < PC5_INSTALL_DONE) {}
    pc5_install_end(&install);
    pc5_usb_roots(NULL);
    pc5_copy(root, sizeof(root), kept_root);
}

/* Runs an install to its end: its last phase, and whether anything was copied. */
static Pc5InstallPhase install_run(Pc5Install *install, int *copied)
{
    Pc5InstallPhase phase;
    int steps = 0;
    *copied = 0;
    do {
        phase = pc5_install_step(install, 1);
        *copied |= phase == PC5_INSTALL_COPY || phase == PC5_INSTALL_VERIFY;
    } while (phase < PC5_INSTALL_DONE && ++steps < 200000);
    return phase;
}

/* A game installed on a USB drive: its folder in the drive's PC5 folder, only its Windows on the
 * console, its folder there a link to the drive's, found on whichever drive it is in; moved
 * there from the drive's PC5/INSTALL folder; deleted from there when uninstalled. */
static void test_usb_play(void)
{
    char kept_root[PC5_PATH], prefixes[PC5_PATH], file[PC5_PATH], dir[PC5_PATH], other[PC5_PATH], error[PC5_ERROR];
    char game_usb[PC5_PATH], second[PC5_PATH], drop[PC5_PATH], id[PC5_ID];
    Pc5Folder folder;
    Pc5Install install;
    Pc5Image cover = { 0 };
    Pc5Info info;
    Pc5Library library;
    Pc5Remove remove;
    Pc5InstallPhase phase;
    int copied, i;

    pc5_copy(kept_root, sizeof(kept_root), root);
    path(root, sizeof(root), "%s/data-usb/prospero-win", work);
    path(prefixes, sizeof(prefixes), "%s/prefixes", root);
    path(second, sizeof(second), "%s/usb-second", work);
    pc5_mkdirs(second);
    const char *roots[] = { usb, second, NULL };
    pc5_usb_roots(roots);

    path(dir, sizeof(dir), "%s/NeonDrift", usb);
    CHECK(!pc5_folder_inspect(dir, "NeonDrift", &folder), "the game's folder on the drive");
    CHECK(!pc5_usb_relative(dir, file, sizeof(file)) && !strcmp(file, "NeonDrift"), "its place on the drive: %s", file);
    CHECK(pc5_usb_relative(work, file, sizeof(file)), "a folder elsewhere isn't on a drive");
    CHECK(!pc5_usb_install_root(dir, file, sizeof(file)) && !strcmp(file, usb), "the drive it is on: %s", file);
    CHECK(!pc5_usb_install_dir(1, file, sizeof(file)) && !strcmp(strrchr(file, '/') - 3, "PC5/INSTALL"),
          "a drive's INSTALL folder: %s", file);
    CHECK(pc5_install_needs_usb(&folder) < pc5_install_needs(&folder) - folder.bytes + 1, "it needs room for its Windows only");
    /* From a folder of the player's own on the same drive (here a copy in games/): moved into the
     * drive's PC5 folder at once, not copied. */
    path(file, sizeof(file), "mkdir -p '%s/games' && cp -r '%s/NeonDrift' '%s/games/'", usb, usb, usb);
    run(file);
    path(dir, sizeof(dir), "%s/games/NeonDrift", usb);
    CHECK(!pc5_folder_inspect(dir, "NeonDrift", &folder), "the game's folder in games/ on the drive");
    CHECK(!pc5_install_begin_on_usb(&install, root, template_prefix, &folder, 0, &cover, 0xff336699u, "icon", usb),
          "installing it on the drive begins: %s", install.error);
    phase = install_run(&install, &copied);
    CHECK(phase == PC5_INSTALL_DONE && !copied, "done, moved on the drive: %d %s", (int)phase, install.error);
    CHECK(!pc5_exists(dir), "out of games/: moved, not copied");
    pc5_copy(id, sizeof(id), install.id);
    pc5_install_end(&install);

    CHECK(!pc5_info_read(root, id, &info) && !strcmp(info.usb, "PC5/NeonDrift"), "its notes say where: %s", info.usb);
    path(game_usb, sizeof(game_usb), "%s/PC5/NeonDrift", usb);
    path(file, sizeof(file), "%s/data/level1.pak", game_usb);
    CHECK(file_is(file, "level one data\n"), "the game in the drive's PC5 folder");
    path(file, sizeof(file), "%s/NeonDrift/NeonDrift.exe", usb);
    CHECK(pc5_is_file(file), "and the drive's other copy as it was");
    path(file, sizeof(file), "%s/%s/drive_c/Games/NeonDrift", prefixes, id);
    CHECK(!pc5_exists(file), "no copy of the game on the console");
    path(file, sizeof(file), "%s/%s/drive_c/Games/.pw-symlinks", prefixes, id);
    {
        char line[PC5_PATH + 32];
        snprintf(line, sizeof(line), "NeonDrift\t%s\n", game_usb);
        CHECK(file_is(file, line), "its folder linked to the drive's");
    }
    CHECK(!pc5_game_folder(root, id, dir, sizeof(dir)) && !strcmp(dir, game_usb), "PC5 reads it on the drive: %s", dir);
    path(file, sizeof(file), "%s/profiles/%s.profile", root, id);
    CHECK(file_holds_text(file, "executable = C:\\Games\\NeonDrift\\"), "its profile starts it in C:\\Games");
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && library.games[i].usb && !strncmp(library.games[i].detail, "USB \xc2\xb7 ", 5),
          "the library says USB: %s", i >= 0 ? library.games[i].detail : "-");

    /* The drive in another port: found there, the link follows; another link of Wine's kept. */
    path(file, sizeof(file), "%s/%s/drive_c/Games/.pw-symlinks", prefixes, id);
    {
        Pc5Buf old = { 0 };
        pc5_read_file(file, &old, 4096);
        pc5_buf_puts(&old, "Saved\t/dev/null\n");
        pc5_write_file(file, old.data, old.len);
        pc5_buf_free(&old);
    }
    path(other, sizeof(other), "%s/PC5", second);
    pc5_mkdirs(other);
    path(other, sizeof(other), "%s/PC5/NeonDrift", second);
    CHECK(!rename(game_usb, other), "the drive moved");
    CHECK(!pc5_profile_refresh(root, id, error, sizeof(error)), "starts from the other port: %s", error);
    {
        char line[PC5_PATH + 64];
        snprintf(line, sizeof(line), "Saved\t/dev/null\nNeonDrift\t%s\n", other);
        CHECK(file_is(file, line), "linked to it there, Wine's own link kept");
    }
    /* Unplugged: a sentence to plug it in, not a start. */
    path(dir, sizeof(dir), "%s/unplugged", work);
    CHECK(!rename(other, dir), "unplugged");
    CHECK(pc5_profile_refresh(root, id, error, sizeof(error)) && strstr(error, "Plug in the USB drive with NeonDrift"),
          "plug it in: %s", error);
    CHECK(!rename(dir, game_usb), "plugged back");
    CHECK(!pc5_profile_refresh(root, id, error, sizeof(error)), "starts again: %s", error);

    /* Reset Windows: its link to the drive (and Wine's other one) moved into the new Windows, the
     * drive not touched. */
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && !pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library), "reset begins: %s",
          install.error);
    phase = install_run(&install, &copied);
    CHECK(phase == PC5_INSTALL_DONE && !copied, "reset: %d %s", (int)phase, install.error);
    pc5_install_end(&install);
    {
        char line[PC5_PATH + 64];
        snprintf(line, sizeof(line), "Saved\t/dev/null\nNeonDrift\t%s\n", game_usb);
        CHECK(file_is(file, line), "its links kept");
    }
    path(dir, sizeof(dir), "%s/data/level1.pak", game_usb);
    CHECK(file_is(dir, "level one data\n") && !pc5_profile_refresh(root, id, error, sizeof(error)),
          "the game on the drive as it was, and it starts: %s", error);

    /* Updating it is copying over its folder on the drive. */
    path(dir, sizeof(dir), "%s/NeonDrift", usb);
    pc5_folder_inspect(dir, "NeonDrift", &folder);
    CHECK(pc5_update_begin(&install, root, id, &folder) && strstr(install.error, "USB drive"),
          "no update from PC5: %s", install.error);
    pc5_install_end(&install);

    /* Uninstalled with its saves kept: the saves on the console, its folder on the drive deleted. */
    path(file, sizeof(file), "%s/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", prefixes, id);
    write_text(file, "my save");
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && !pc5_remove_keep_saves(&remove, root, &library.games[i], &library), "kept: %s", remove.error);
    while (pc5_remove_step(&remove, 1)) {}
    pc5_remove_end(&remove);
    path(file, sizeof(file), "%s/saves/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", root, id);
    CHECK(file_is(file, "my save"), "its save kept");
    CHECK(!pc5_exists(game_usb), "its folder on the drive deleted");
    path(file, sizeof(file), "%s/NeonDrift/data/level1.pak", usb);
    CHECK(file_is(file, "level one data\n"), "the folder it came from untouched");

    /* From the drive's PC5/INSTALL folder to the same drive: moved, at once, and out of INSTALL. */
    pc5_usb_install_dir(0, drop, sizeof(drop));
    path(file, sizeof(file), "mkdir -p '%s' && cp -r '%s/NeonDrift' '%s/'", drop, usb, drop);
    run(file);
    path(dir, sizeof(dir), "%s/NeonDrift", drop);
    CHECK(!pc5_folder_inspect(dir, "NeonDrift", &folder), "read in the drive's INSTALL folder");
    CHECK(!pc5_install_begin_on_usb(&install, root, template_prefix, &folder, 0, &cover, 0, "icon", usb), "begins: %s",
          install.error);
    phase = install_run(&install, &copied);
    CHECK(phase == PC5_INSTALL_DONE && !copied, "moved, not copied: %d %s", (int)phase, install.error);
    pc5_copy(id, sizeof(id), install.id);
    pc5_install_end(&install);
    CHECK(!pc5_exists(dir), "out of the INSTALL folder");
    path(file, sizeof(file), "%s/data/level1.pak", game_usb);
    CHECK(file_is(file, "level one data\n"), "in the drive's PC5 folder");
    /* Uninstalled for good: its folder on the drive goes with it. */
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && !pc5_remove_begin(&remove, root, &library.games[i], &library), "uninstalled: %s", remove.error);
    while (pc5_remove_step(&remove, 1)) {}
    pc5_remove_end(&remove);
    CHECK(!pc5_exists(game_usb), "its folder on the drive deleted");

    /* From the drive's INSTALL folder to the console: copied, then out of INSTALL. */
    path(file, sizeof(file), "cp -r '%s/NeonDrift' '%s/'", usb, drop);
    run(file);
    CHECK(!pc5_folder_inspect(dir, "NeonDrift", &folder), "read again");
    CHECK(!pc5_install_begin_on_usb(&install, root, template_prefix, &folder, 0, &cover, 0, "icon", NULL), "to the console: %s",
          install.error);
    phase = install_run(&install, &copied);
    CHECK(phase == PC5_INSTALL_DONE, "on the console (moved here, on one drive): %d %s", (int)phase, install.error);
    pc5_copy(id, sizeof(id), install.id);
    pc5_install_end(&install);
    CHECK(!pc5_exists(dir), "and out of the drive's INSTALL folder");
    path(file, sizeof(file), "%s/%s/drive_c/Games/NeonDrift/data/level1.pak", prefixes, id);
    CHECK(file_is(file, "level one data\n"), "on the console");

    /* Cancelled while it copies to another drive (on the same drive it would be moved at once):
     * nothing left there. */
    path(dir, sizeof(dir), "%s/NeonDrift", usb);
    pc5_folder_inspect(dir, "NeonDrift", &folder);
    CHECK(!pc5_install_begin_on_usb(&install, root, template_prefix, &folder, 0, &cover, 0, "icon", second), "begins: %s",
          install.error);
    while ((phase = pc5_install_step(&install, 1)) < PC5_INSTALL_COPY) {}
    pc5_install_cancel(&install);
    while ((phase = pc5_install_step(&install, 5)) < PC5_INSTALL_DONE) {}
    CHECK(phase == PC5_INSTALL_CANCELLED, "cancelled: %d", (int)phase);
    pc5_install_end(&install);
    path(file, sizeof(file), "%s/PC5/NeonDrift", second);
    CHECK(!pc5_exists(file) && pc5_is_dir(dir), "no part-made copy on the other drive, the game where it was");

    /* Left over on a drive (unplugged mid-delete): deleted when PC5 next opens. */
    path(file, sizeof(file), "%s/PC5/.removing-Old/data/a.pak", usb);
    write_text(file, "x");
    memset(&remove, 0, sizeof(remove));
    for (int k = 0; k < 1000 && pc5_recover_step(root, &remove, 5); k++) {}
    pc5_remove_end(&remove);
    path(file, sizeof(file), "%s/PC5/.removing-Old", usb);
    CHECK(!pc5_exists(file), "a leftover on the drive deleted");

    pc5_usb_roots(NULL);
    pc5_copy(root, sizeof(root), kept_root);
}

/* Uninstalling with the saves kept, and installing the game again with them. */
static void test_keep_saves(void)
{
    char kept_root[PC5_PATH], id[PC5_ID], again[PC5_ID], prefixes[PC5_PATH], file[PC5_PATH], kept[PC5_PATH];
    Pc5Library library;
    Pc5Remove remove;
    Pc5Saves saves[4];
    int steps, i;

    pc5_copy(kept_root, sizeof(kept_root), root);
    path(root, sizeof(root), "%s/data-saves/prospero-win", work);
    path(prefixes, sizeof(prefixes), "%s/prefixes", root);
    CHECK(install_folder("NeonDrift", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE, "saves: installed");
    path(file, sizeof(file), "%s/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", prefixes, id);
    write_text(file, "my save");
    path(file, sizeof(file), "%s/%s/user.reg", prefixes, id);
    write_text(file, "WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n"
                     "[Software\\\\Wine\\\\Direct3D] 1700000000\n\"renderer\"=\"gl\"\n\n"
                     "[Software\\\\NeonDrift\\\\Game] 1700000000\n#time=1\n\"Slot\"=dword:00000001\n");
    path(file, sizeof(file), "%s/%s/drive_c/ProgramData/NeonDrift/profile.dat", prefixes, id);
    write_text(file, "a profile");
    path(file, sizeof(file), "%s/%s/pc5-cache/radv/cache.bin", prefixes, id);
    write_text(file, "shaders");
    path(file, sizeof(file), "%s/%s/pc5/controls.txt", prefixes, id);
    write_text(file, "mode = keyboard\n");
    /* Its pictures (the install saved its cover and background.txt), and the player's own cover elsewhere. */
    path(file, sizeof(file), "%s/%s/pc5/background.bin", prefixes, id);
    write_text(file, "background");
    path(file, sizeof(file), "%s/%s/pc5/background-tries.txt", prefixes, id);
    write_text(file, "1\n");
    path(file, sizeof(file), "%s/covers/NeonDrift.png", root);
    write_text(file, "the player's picture");
    path(file, sizeof(file), "%s/%s/pc5/cover.bin", prefixes, id);
    CHECK(pc5_is_file(file), "a cover to delete");
    path(file, sizeof(file), "%s/%s/pc5/background.txt", prefixes, id);
    CHECK(pc5_is_file(file), "and where its background is");
    /* A save the game keeps beside its program, and an unfinished update of it. */
    path(file, sizeof(file), "%s/%s/drive_c/Games/NeonDrift/save/slot2.sav", prefixes, id);
    write_text(file, "in its folder");
    path(file, sizeof(file), "%s/.updating-%s/files/x.dat", prefixes, id);
    write_text(file, "x");
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && pc5_remove_can_keep(&library.games[i], &library), "its saves can be kept");
    CHECK(i >= 0 && !pc5_remove_keep_saves(&remove, root, &library.games[i], &library), "keeping begins: %s", remove.error);
    path(file, sizeof(file), "%s/profiles/%s.profile", root, id);
    CHECK(!pc5_exists(file), "out of the library at once");
    path(file, sizeof(file), "%s/%s", prefixes, id);
    CHECK(!pc5_exists(file), "its folder moved");
    path(file, sizeof(file), "%s/saves/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", root, id);
    CHECK(file_is(file, "my save"), "the save kept");
    path(file, sizeof(file), "%s/saves/%s/drive_c/Games", root, id);
    CHECK(!pc5_exists(file), "without the game");
    {
        /* Only the saves: Windows itself, the shader cache and the rest of the registry go. */
        static const char *const gone[] = { "drive_c/windows", "drive_c/Program Files (x86)", "dosdevices", "pc5-cache",
                                            "system.reg", "userdef.reg" };
        int left = 0;
        for (size_t g = 0; g < sizeof(gone) / sizeof(gone[0]); g++) {
            path(file, sizeof(file), "%s/saves/%s/%s", root, id, gone[g]);
            left += pc5_exists(file);
        }
        CHECK(!left, "only its saves kept: %d left", left);
        path(file, sizeof(file), "%s/saves/%s/drive_c/ProgramData/NeonDrift/profile.dat", root, id);
        CHECK(file_is(file, "a profile"), "ProgramData kept");
    }
    path(file, sizeof(file), "%s/saves/%s/pc5-game/save/slot2.sav", root, id);
    CHECK(file_is(file, "in its folder"), "the save in the game's folder kept");
    path(file, sizeof(file), "%s/saves/%s/pc5-game/NeonDrift.exe", root, id);
    CHECK(!pc5_exists(file), "the game's own files not");
    {
        static const char *const pictures[] = { "cover.bin", "background.bin", "background.txt", "background-tries.txt" };
        int left = 0;
        for (int p = 0; p < 4; p++) {
            path(file, sizeof(file), "%s/saves/%s/pc5/%s", root, id, pictures[p]);
            left += pc5_exists(file);
        }
        path(file, sizeof(file), "%s/saves/%s/pc5/controls.txt", root, id);
        CHECK(!left && pc5_is_file(file), "its pictures deleted with the game, its options kept: %d left", left);
        path(file, sizeof(file), "%s/covers/NeonDrift.png", root);
        CHECK(file_is(file, "the player's picture"), "the player's own picture stays");
    }
    CHECK(count_entries(prefixes, ".updating-") == 0 && count_entries(prefixes, ".removing-update-") == 1,
          "the unfinished update goes with the game");
    while (pc5_remove_step(&remove, 1)) {}
    CHECK(remove.done && !remove.failed, "the game deleted: %s", remove.error);
    pc5_remove_end(&remove);
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    CHECK(count_entries(prefixes, ".removing-") == 0, "nothing left");
    CHECK(pc5_saves_list(root, saves, 4) == 1 && !strcmp(saves[0].title, "NeonDrift") && !strcmp(saves[0].name, id),
          "listed: %s", saves[0].title);
    pc5_library_load(root, &library);
    CHECK(pc5_library_find(&library, id) < 0, "not a game any more");

    /* Installed again: found by the folder's name in any case, and the Windows made from them. */
    CHECK(pc5_saves_find(root, "neondrift", "neondrift.EXE", kept, sizeof(kept)) == 1 && strstr(kept, "/saves/"),
          "found: %s", kept);
    CHECK(pc5_saves_find(root, "Starfall", NULL, file, sizeof(file)) == 0, "not another game's");
    CHECK(pc5_saves_find(root, "NeonDrift", "Other.exe", file, sizeof(file)) == 0, "not another program's");
    install_saves = kept;
    CHECK(install_folder("NeonDrift", 0, 0, again, sizeof(again)) == PC5_INSTALL_DONE, "installed with the saves");
    install_saves = NULL;
    path(file, sizeof(file), "%s/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", prefixes, again);
    CHECK(file_is(file, "my save"), "the save is back");
    path(file, sizeof(file), "%s/%s/user.reg", prefixes, again);
    CHECK(file_is(file, "user.reg\n[Software\\\\NeonDrift\\\\Game] 1700000000\n#time=1\n\"Slot\"=dword:00000001\n"),
          "the game's own keys are back in the new Windows' registry, Wine's are the new one's");
    path(file, sizeof(file), "%s/%s/drive_c/windows/system32/kernel32.dll", prefixes, again);
    CHECK(file_is(file, "drive_c/windows/system32/kernel32.dll"), "a new Windows from the template");
    path(file, sizeof(file), "%s/%s/drive_c/ProgramData/NeonDrift/profile.dat", prefixes, again);
    CHECK(file_is(file, "a profile"), "ProgramData is back");
    path(file, sizeof(file), "%s/%s/pc5/controls.txt", prefixes, again);
    CHECK(file_is(file, "mode = keyboard\n"), "the options are back");
    path(file, sizeof(file), "%s/%s/drive_c/Games/NeonDrift/NeonDrift.exe", prefixes, again);
    CHECK(pc5_is_file(file), "with the game");
    path(file, sizeof(file), "%s/%s/drive_c/Games/NeonDrift/save/slot2.sav", prefixes, again);
    CHECK(file_is(file, "in its folder"), "the save in its folder is back");
    path(file, sizeof(file), "%s/%s/pc5-game", prefixes, again);
    CHECK(!pc5_exists(file), "not left in its Windows");
    CHECK(pc5_saves_list(root, saves, 4) == 0 && count_entries(prefixes, ".removing-") == 0, "the kept saves are used up");

    /* Keeping cut short after the move: finished at the next start. */
    path(file, sizeof(file), "%s/%s", prefixes, again);
    path(kept, sizeof(kept), "%s/saves/.keeping-%s", root, again);
    CHECK(!rename(file, kept), "moved as the uninstall does");
    pc5_library_load(root, &library);
    CHECK(library.leftovers == 1, "a leftover: %d", library.leftovers);
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    path(file, sizeof(file), "%s/profiles/%s.profile", root, again);
    CHECK(!pc5_exists(file) && count_entries(prefixes, ".removing-") == 0, "finished");
    path(file, sizeof(file), "%s/saves", root);
    CHECK(count_entries(file, ".keeping-") == 0 && pc5_saves_list(root, saves, 4) == 1, "kept");
    path(file, sizeof(file), "%s/saves/%s/drive_c/Games", root, saves[0].name);
    CHECK(!pc5_exists(file), "without the game");

    /* Two sets of the same game's saves: the newest is the one put back, and listed first. */
    {
        char command[3 * PC5_PATH], newest[PC5_NAME];
        pc5_copy(newest, sizeof(newest), saves[0].name);
        snprintf(command, sizeof(command), "cp -a '%s/saves/%s' '%s/saves/older'", root, newest, root);
        run(command);
        path(file, sizeof(file), "%s/saves/older/pc5/kept.txt", root);
        write_text(file, "1000\n");
        CHECK(pc5_saves_find(root, "NeonDrift", "NeonDrift.exe", kept, sizeof(kept)) == 2 &&
              !strcmp(strrchr(kept, '/') + 1, newest), "the newest of two: %s", kept);
        CHECK(pc5_saves_list(root, saves, 4) == 2 && !strcmp(saves[0].name, newest) && !strcmp(saves[1].name, "older") &&
              saves[1].kept == 1000, "listed newest first");
    }

    /* Kept saves deleted. */
    for (int k = 0; k < 2; k++) {
        CHECK(!pc5_saves_delete_begin(&remove, root, saves[k].name), "deleting begins: %s", remove.error);
        while (pc5_remove_step(&remove, 1)) {}
        CHECK(remove.done && !remove.failed, "deleted");
        pc5_remove_end(&remove);
    }
    CHECK(pc5_saves_list(root, saves, 4) == 0 && count_entries(prefixes, ".removing-") == 0, "none left");
    pc5_copy(root, sizeof(root), kept_root);
}

/* The inode of a file, or 0 (below, with the upgrade's checks): a file moved is the same one, a
 * file copied isn't. */
static ino_t inode_of(const char *file);

/* What a reset finds in a game's old Windows: the player's saves and settings, PC5's, and the
 * old Windows' own files (a damaged one, one that shouldn't be there, the registry). */
static void reset_fill(const char *game)
{
    static const char *const files[][2] = {
        { "drive_c/users/prospero/AppData/Roaming/NeonDrift/options.ini", "my options" },
        { "drive_c/users/prospero/Documents/NeonDrift/slot1.sav", "my save" },
        { "drive_c/users/prospero/Saved Games/NeonDrift/slot2.sav", "my other save" },
        { "drive_c/users/prospero/Documents/.keep", "the player's own" },
        { "drive_c/ProgramData/NeonDrift/licence.dat", "its licence" },
        { "drive_c/NeonSaves/slot3.sav", "a folder of its own on C:" },
        { "pc5/controls.txt", "mode = keyboard\n" },
        { "pc5/template.txt", "2.2.7\n" },
        { "pc5/dxvk.txt", "old dxvk\n" },
        { "pc5-cache/radv/cache.bin", "shaders" },
        { "drive_c/windows/system32/kernel32.dll", "damaged" },
        { "drive_c/windows/system32/stray.dll", "shouldn't be there" },
        /* A game its setup put in Program Files (the template has one), and Wine's own there, old. */
        { "drive_c/Program Files (x86)/Old Studio/Old Game/game.exe", "a game a setup installed" },
        { "drive_c/Program Files (x86)/Common Files/wine.txt", "an old Wine's" },
        { "system.reg", "the old registry" },
        { "user.reg", "the game's settings" },
    };
    char file[PC5_PATH];
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        path(file, sizeof(file), "%s/%s", game, files[i][0]);
        write_text(file, files[i][1]);
    }
}

/* What a reset leaves: the game's files the same ones, the saves and PC5's settings as they
 * were, the template's Windows and registry, the old registry kept, nothing left over. */
static void reset_check(const char *game, ino_t program, const char *how)
{
    static const char *const kept[][2] = {
        { "drive_c/users/prospero/AppData/Roaming/NeonDrift/options.ini", "my options" },
        { "drive_c/users/prospero/Documents/NeonDrift/slot1.sav", "my save" },
        { "drive_c/users/prospero/Saved Games/NeonDrift/slot2.sav", "my other save" },
        { "drive_c/users/prospero/Documents/.keep", "the player's own" },
        { "drive_c/ProgramData/NeonDrift/licence.dat", "its licence" },
        { "drive_c/NeonSaves/slot3.sav", "a folder of its own on C:" },
        { "pc5/controls.txt", "mode = keyboard\n" },
        { "pc5-cache/radv/cache.bin", "shaders" },
        { "drive_c/Games/NeonDrift/data/level1.pak", "level one data\n" },
        { "drive_c/Program Files (x86)/Old Studio/Old Game/game.exe", "a game a setup installed" },
        { "drive_c/Program Files (x86)/Common Files/wine.txt", "drive_c/Program Files (x86)/Common Files/wine.txt" },
        { "drive_c/windows/system32/kernel32.dll", "drive_c/windows/system32/kernel32.dll" },
        { "system.reg", TEMPLATE_SYSTEM_REG },
        { "user.reg", "user.reg" },
        { "userdef.reg", "userdef.reg" },
        { "pc5/reset-backup/system.reg", "the old registry" },
        { "pc5/reset-backup/user.reg", "the game's settings" },
        { "pc5/reset-backup/userdef.reg", "userdef.reg" },
        { "pc5/reset-backup/template.txt", "2.2.7\n" },
        { "pc5/reset-backup/dxvk.txt", "old dxvk\n" },
    };
    char file[PC5_PATH], prefixes[PC5_PATH];
    int wrong = 0;
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) {
        path(file, sizeof(file), "%s/%s", game, kept[i][0]);
        if (!file_is(file, kept[i][1])) {
            fprintf(stderr, "(%s: %s isn't what it should be)\n", how, kept[i][0]);
            wrong++;
        }
    }
    CHECK(!wrong, "%s: the saves, settings and game kept, the Windows and registry the template's", how);
    path(file, sizeof(file), "%s/drive_c/Games/NeonDrift/data/level1.pak", game);
    CHECK(inode_of(file) == program, "%s: the game's files moved, not copied", how);
    static const char *const gone[] = { "drive_c/windows/system32/stray.dll", "pc5/template.txt", "pc5/dxvk.txt",
                                        PC5_RESET_NOTE };
    for (size_t i = 0; i < sizeof(gone) / sizeof(gone[0]); i++) {
        path(file, sizeof(file), "%s/%s", game, gone[i]);
        CHECK(!pc5_exists(file), "%s: %s gone from the new Windows", how, gone[i]);
    }
    path(prefixes, sizeof(prefixes), "%s/..", game);
    CHECK(count_entries(prefixes, ".resetting-") == 0 && count_entries(prefixes, ".reset-old-") == 0, "%s: nothing left", how);
}

/* Reset Windows: a new Windows from the template, the game's files, saves and settings moved into
 * it; cut short at each step, finished or undone at the next start; refused when it can't be. */
static void test_reset(void)
{
    char kept_root[PC5_PATH], id[PC5_ID], prefixes[PC5_PATH], game[PC5_PATH], file[PC5_PATH], staging[PC5_PATH];
    Pc5Library library;
    Pc5Install install;
    Pc5Remove remove;
    Pc5InstallPhase phase;
    ino_t program;
    int i, steps;

    pc5_copy(kept_root, sizeof(kept_root), root);
    path(root, sizeof(root), "%s/data-reset/prospero-win", work);
    path(prefixes, sizeof(prefixes), "%s/prefixes", root);
    CHECK(install_folder("NeonDrift", 0, 0, id, sizeof(id)) == PC5_INSTALL_DONE, "reset: installed");
    path(game, sizeof(game), "%s/%s", prefixes, id);
    path(staging, sizeof(staging), "%s/.resetting-%s", prefixes, id);
    reset_fill(game);
    path(file, sizeof(file), "%s/drive_c/Games/NeonDrift/data/level1.pak", game);
    program = inode_of(file);

    /* Reset, start to end. */
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && !pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library), "reset begins: %s",
          install.error);
    CHECK(install.files_total == 8 && install.bytes_total > 0 && !strcmp(install.info.title, "NeonDrift"),
          "step 1's progress: the template's %u files", (unsigned)install.files_total);
    steps = 0;
    int saw_finish = 0;
    do {
        phase = pc5_install_step(&install, 1);
        saw_finish |= phase == PC5_INSTALL_FINISH;
    } while (phase < PC5_INSTALL_DONE && ++steps < 100000);
    CHECK(phase == PC5_INSTALL_DONE && saw_finish, "reset: %d %s", (int)phase, install.error);
    pc5_install_end(&install);
    reset_check(game, program, "reset");
    path(file, sizeof(file), "%s/profiles/%s.profile", root, id);
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(pc5_exists(file) && i >= 0 && library.games[i].playable && library.games[i].pc5, "still in the library, playable");
    /* A registry Wine can't read (#1134): told apart from Wine's, which starts with its header. */
    path(file, sizeof(file), "%s/system.reg", game);
    write_text(file, "WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n");
    CHECK(!pc5_registry_damaged(root, id), "Wine's registry isn't damaged");
    write_text(file, "");
    CHECK(pc5_registry_damaged(root, id), "an empty system.reg is damaged");
    write_text(file, "WINE REG");
    CHECK(pc5_registry_damaged(root, id), "a system.reg cut short is damaged");
    write_text(file, "\x01\x02 damaged bytes, not a registry at all");
    CHECK(pc5_registry_damaged(root, id), "a system.reg of other bytes is damaged");
    CHECK(!pc5_registry_damaged(root, "default") && !pc5_registry_damaged(root, "no-such-game"),
          "the shared Windows and a game without a system.reg aren't");
    write_text(file, TEMPLATE_SYSTEM_REG);

    /* Stopped while its new Windows is made: deleted, the game as it was. */
    reset_fill(game);
    CHECK(!pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library), "begins again: %s", install.error);
    pc5_install_cancel(&install);
    while ((phase = pc5_install_step(&install, 5)) < PC5_INSTALL_DONE) {}
    CHECK(phase == PC5_INSTALL_CANCELLED && !pc5_exists(staging), "stopped: %d", (int)phase);
    pc5_install_end(&install);
    path(file, sizeof(file), "%s/system.reg", game);
    CHECK(file_is(file, "the old registry"), "the game's Windows as it was");

    /* Cut short (the console turned off) while its new Windows is made, before its note: the
     * new Windows is deleted at the next start, the game as it was. */
    CHECK(!pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library), "begins again: %s", install.error);
    phase = pc5_install_step(&install, 1);   /* part of it, or all: its note comes after */
    pc5_install_end(&install);
    CHECK(pc5_is_dir(staging) && phase <= PC5_INSTALL_FINISH, "a new Windows made, without its note: %d", (int)phase);
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(library.leftovers == 1 && i >= 0 && library.games[i].playable, "a leftover, the game still playable");
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    CHECK(!pc5_exists(staging), "deleted at the next start");
    CHECK(file_is(file, "the old registry"), "the game's Windows as it was");
    path(file, sizeof(file), "%s/drive_c/users/prospero/Documents/NeonDrift/slot1.sav", game);
    CHECK(file_is(file, "my save"), "its save where it was");

    /* Cut short after its note, with the game's files moved and its saves not yet: finished at the
     * next start. Meanwhile the game doesn't start. */
    CHECK(!pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library), "begins again: %s", install.error);
    while ((phase = pc5_install_step(&install, 1)) == PC5_INSTALL_PREFIX) {}
    CHECK(phase == PC5_INSTALL_FINISH, "the new Windows whole: %d %s", (int)phase, install.error);
    pc5_install_end(&install);
    {
        char note[PC5_PATH], from[PC5_PATH], to[PC5_PATH];
        path(note, sizeof(note), "%s/" PC5_RESET_NOTE, staging);
        write_text(note, "neondrift\n");
        path(from, sizeof(from), "%s/drive_c/Games", game);
        path(to, sizeof(to), "%s/drive_c/Games", staging);
        CHECK(!rename(from, to), "the game's files moved, as the reset does first");
    }
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && !library.games[i].playable && strstr(library.games[i].problem, "Resetting"),
          "not playable until it is finished: %s", i >= 0 ? library.games[i].problem : "-");
    CHECK(pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library) && strstr(install.error, "isn't finished") &&
          pc5_is_dir(staging), "no second reset meanwhile: %s", install.error);
    pc5_install_end(&install);
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    reset_check(game, program, "finished at the next start");
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(i >= 0 && library.games[i].playable && !library.leftovers, "playable again");

    /* Cut short right after its note, nothing moved yet: finished at the next start. */
    reset_fill(game);
    path(file, sizeof(file), "%s/pc5/reset-backup", game);
    {
        char command[2 * PC5_PATH];
        snprintf(command, sizeof(command), "rm -rf '%s'", file);
        run(command);
    }
    CHECK(!pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library), "begins again: %s", install.error);
    while ((phase = pc5_install_step(&install, 1)) == PC5_INSTALL_PREFIX) {}
    pc5_install_end(&install);
    path(file, sizeof(file), "%s/" PC5_RESET_NOTE, staging);
    write_text(file, "neondrift\n");
    pc5_library_load(root, &library);
    CHECK(library.leftovers == 1, "the reset is a leftover: %d", library.leftovers);
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    reset_check(game, program, "with its note, all moves left to the next start");

    /* Cut short once the new Windows is in place, while the old one is deleted: deleted at the
     * next start, with the new one's note. */
    path(file, sizeof(file), "%s/.reset-old-%s/drive_c/windows/system32/kernel32.dll", prefixes, id);
    write_text(file, "the old Windows");
    path(file, sizeof(file), "%s/" PC5_RESET_NOTE, game);
    write_text(file, "neondrift\n");
    memset(&remove, 0, sizeof(remove));
    steps = 0;
    while (pc5_recover_step(root, &remove, 1) && ++steps < 100000) {}
    pc5_remove_end(&remove);
    reset_check(game, program, "the old Windows deleted at the next start");

    /* Refused, nothing changed: an update not finished, a game not PC5's own. */
    path(file, sizeof(file), "%s/.updating-%s", prefixes, id);
    pc5_mkdirs(file);
    pc5_library_load(root, &library);
    i = pc5_library_find(&library, id);
    CHECK(pc5_reset_begin(&install, root, template_prefix, &library.games[i], &library) && !pc5_exists(staging),
          "not while an update isn't finished: %s", install.error);
    pc5_install_end(&install);
    rmdir(file);
    {
        Pc5Game other = library.games[i];
        other.pc5 = 0;
        CHECK(pc5_reset_begin(&install, root, template_prefix, &other, &library) && strstr(install.error, "Windows of its own"),
              "not a game PC5 didn't install: %s", install.error);
        pc5_install_end(&install);
    }
    pc5_copy(root, sizeof(root), kept_root);
}

/* ---- the screens, driven like a pad ------------------------------------------------------------ */

typedef struct FakeConsole {
    char played[PC5_ID];
    int plays;
    char told[256];
    int notifications;
    int restarts;
    char sound[64];
    int sounds, sound_volume;
    /* the on-screen keyboard: opened how often, its title and starting text, and what is typed
     * (cancelled when typed is NULL) */
    int keyboards;
    char keyboard_title[96], keyboard_start[PC5_NAME];
    const char *typed;
} FakeConsole;

static int fake_keyboard_open_text(void *context, const char *title, const char *text)
{
    FakeConsole *console = context;
    console->keyboards++;
    pc5_copy(console->keyboard_title, sizeof(console->keyboard_title), title);
    pc5_copy(console->keyboard_start, sizeof(console->keyboard_start), text);
    return 0;
}

static int fake_keyboard_state_text(void *context) { (void)context; return 2; }

/* The screens' log: how often it named SteamGridDB's key as refused, and how often it showed
 * the key itself (never). */
#define TEST_WRONG_KEY "not-the-key-but-secret"
static int key_refused_lines, key_shown_lines;
static int files_cut_lines;

static void fake_log(void *context, const char *line)
{
    (void)context;
    files_cut_lines += !strncmp(line, "PC5 files cut ", 14);
    key_refused_lines += strstr(line, "SteamGridDB refused the key") != NULL;
    key_shown_lines += strstr(line, TEST_WRONG_KEY) != NULL || strstr(line, TEST_GRIDDB_KEY) != NULL;
}

static int fake_keyboard_close_text(void *context, char *out, size_t size)
{
    FakeConsole *console = context;
    pc5_copy(out, size, console->typed ? console->typed : "");
    return console->typed != NULL;
}

static void fake_sound(void *context, const char *name, int volume)
{
    FakeConsole *console = context;
    pc5_copy(console->sound, sizeof(console->sound), name);
    console->sound_volume = volume;
    console->sounds++;
}

static void fake_restart(void *context)
{
    FakeConsole *console = context;
    console->restarts++;
}

static void fake_notify(void *context, const char *text)
{
    FakeConsole *console = context;
    pc5_copy(console->told, sizeof(console->told), text);
    console->notifications++;
}

static int64_t fake_time(void *context, int *offset_s)
{
    (void)context;
    if (offset_s) *offset_s = 3600;
    return 1792700000;
}

static void fake_clock(void *context, char *out, size_t size) { (void)context; pc5_copy(out, size, "14:32"); }
static void fake_play(void *context, const char *id)
{
    FakeConsole *console = context;
    pc5_copy(console->played, sizeof(console->played), id);
    console->plays++;
}

static uint64_t clock_ms = 1000;

static void frames(Pc5Ui *ui, uint32_t held, uint32_t pressed, int count, Pc5Canvas *canvas)
{
    for (int i = 0; i < count; i++) {
        Pc5Input input = { held | pressed, i == 0 ? pressed : 0 };
        clock_ms += 16;
        if (pc5_ui_update(ui, &input, clock_ms)) pc5_ui_draw(ui, canvas);
    }
}

static void press(Pc5Ui *ui, uint32_t key, Pc5Canvas *canvas)
{
    frames(ui, 0, key, 1, canvas);
    frames(ui, 0, 0, 3, canvas);
}

static void until_screen(Pc5Ui *ui, const char *name, Pc5Canvas *canvas)
{
    for (int i = 0; i < 20000 && strcmp(pc5_ui_screen(ui), name); i++) frames(ui, 0, 0, 1, canvas);
}

/* With a USB drive plugged in, an install asks where the game goes: the console, chosen first. */
static void where_console(Pc5Ui *ui, Pc5Canvas *canvas)
{
    if (!strcmp(pc5_ui_screen(ui), "install-where")) {
        frames(ui, 0, 0, 25, canvas);
        press(ui, PC5_KEY_ACCEPT, canvas);
    }
}

/* How many texts were cut short (with "…") pressing key (0: none) and drawing again. */
static int cuts_after(Pc5Ui *ui, uint32_t key, Pc5Canvas *canvas)
{
    pc5_text_cuts = 0;
    if (key) press(ui, key, canvas);
    pc5_ui_draw(ui, canvas);
    return pc5_text_cuts;
}

/* Every row of a drawer page, from the top, chosen in turn (each with its description) and,
 * sideways, with its value changed both ways: no text cut short. It ends on the last row. */
static void rows_uncut(Pc5Ui *ui, Pc5Canvas *canvas, const char *where, int sideways)
{
    for (int i = 0; i < 12; i++) press(ui, PC5_KEY_UP, canvas);
    for (int i = 0; i < 12; i++) {
        int cut = cuts_after(ui, 0, canvas);
        if (sideways) cut += cuts_after(ui, PC5_KEY_RIGHT, canvas) + cuts_after(ui, PC5_KEY_LEFT, canvas);
        CHECK(!cut, "%s, row %d: no text cut short (%d)", where, i, cut);
        press(ui, PC5_KEY_DOWN, canvas);
    }
}

/* ---- a game's controller ----------------------------------------------------------------------------- */

static void test_controls(void)
{
    char dir[PC5_PATH], file[PC5_PATH], text[2048];
    Pc5Controls k, back;
    PwGameInput input;

    path(dir, sizeof(dir), "%s/controls-root", work);
    CHECK(pc5_controls_load(dir, "game", &k) == -1 && k.mode == PC5_PAD_XBOX && k.stick[0] == PC5_STICK_KEYS &&
              k.stick[1] == PC5_STICK_POINTER && k.speed == 4 && pc5_controls_pixels(&k) == 1200,
          "the default: the Xbox controller, W A S D and the pointer for keyboard and mouse");
    CHECK(!strcmp(pc5_keys[k.key[0]].name, "space") && !strcmp(pc5_keys[k.key[7]].name, "mouse_left") &&
              !strcmp(pc5_keys[k.key[17]].name, "w") && !strcmp(pc5_keys[k.key[20]].name, "d") &&
              !strcmp(pc5_keys[pc5_key_count - 1].name, "none"),
          "default keys");
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && !strcmp(text, "[input]\nmode = xinput\n"), "xbox: %s", text);
    k.mode = PC5_PAD_DUALSENSE;
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && !strcmp(text, "[input]\nmode = dualsense\n"), "dualsense: %s", text);
    /* Xbox + DualSense (#739): both at once, which prospero-win reads as its own mode, and kept by name. */
    k.mode = PC5_PAD_XBOX_DUALSENSE;
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && !strcmp(text, "[input]\nmode = xinput_dualsense\n"),
          "xbox + dualsense: %s", text);
    pw_game_input_init(&input);
    CHECK(pw_game_input_parse((const uint8_t *)text, strlen(text), &input) == 0 &&
              input.mode == PW_GAME_INPUT_XINPUT_DUALSENSE,
          "prospero-win reads Xbox + DualSense");
    CHECK(!pc5_controls_save(dir, "both", &k) && !pc5_controls_load(dir, "both", &back) &&
              back.mode == PC5_PAD_XBOX_DUALSENSE && !strcmp(pc5_pad_mode_name(back.mode), "Xbox + DualSense"),
          "Xbox + DualSense saved and read back");
    k.mode = PC5_PAD_KEYBOARD;
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && strstr(text, "mode = keyboard\nmouse = right_stick\nmouse_speed = 1200\n") &&
              strstr(text, "cross = space\n") && strstr(text, "left_stick_up = w\n") && !strstr(text, "right_stick_up"),
          "keyboard: %s", text);
    {
        char small[40];
        CHECK(pc5_controls_input(&k, small, sizeof(small)) == -1, "too small");
    }
    /* What prospero-win makes of it. */
    pw_game_input_init(&input);
    CHECK(pw_game_input_parse((const uint8_t *)text, strlen(text), &input) == 0 && input.mode == PW_GAME_INPUT_KEYBOARD &&
              input.mouse == PW_GAME_STICK_RIGHT && input.bindings[17].code == 'W' && input.bindings[6].kind == PW_GAME_BIND_MOUSE,
          "prospero-win reads the keyboard layout");
    /* Every key's name is one prospero-win takes. */
    for (int i = 0; i < pc5_key_count; i++) {
        char line[64];
        PwGameInput one;
        pw_game_input_init(&one);
        snprintf(line, sizeof(line), "[input]\ncross = %s\n", pc5_keys[i].name);
        CHECK(pw_game_input_parse((const uint8_t *)line, strlen(line), &one) == 0, "key %s", pc5_keys[i].name);
    }
    /* Kept and read back; one pointer at a time. */
    k.stick[0] = PC5_STICK_NOTHING;
    k.speed = 9;
    k.key[3] = 5;
    CHECK(!pc5_controls_save(dir, "game", &k) && !pc5_controls_load(dir, "game", &back) && !memcmp(&k, &back, sizeof(k)),
          "saved and read back");
    pc5_controls_next_stick(&back, 0, 1);           /* nothing -> keys */
    CHECK(back.stick[0] == PC5_STICK_KEYS, "nothing, then keys");
    pc5_controls_next_stick(&back, 0, 1);           /* keys -> pointer: the right stick sends keys */
    CHECK(back.stick[0] == PC5_STICK_POINTER && back.stick[1] == PC5_STICK_KEYS, "one pointer");
    CHECK(!pc5_controls_input(&back, text, sizeof(text)) && strstr(text, "mouse = left_stick\n") &&
              strstr(text, "right_stick_left = left\n") && !strstr(text, "left_stick_up"),
          "the left stick the pointer: %s", text);
    pc5_controls_next_stick(&back, 1, -1);          /* keys -> nothing */
    CHECK(back.stick[1] == PC5_STICK_NOTHING, "back to nothing");
    /* A file with two pointers, a bad speed and keys PC5 doesn't know keeps the defaults for them. */
    path(file, sizeof(file), "%s/prefixes/odd/pc5/controls.txt", dir);
    write_text(file, "mode = keyboard\nleft_stick = pointer\nright_stick = pointer\npointer_speed = 11\n"
                     "cross = warp\ncircle = f13\nsquare = m\nwhat = a\n");
    CHECK(!pc5_controls_load(dir, "odd", &back) && back.mode == PC5_PAD_KEYBOARD && back.stick[0] == PC5_STICK_KEYS &&
              back.stick[1] == PC5_STICK_POINTER && back.speed == 4 && !strcmp(pc5_keys[back.key[0]].name, "space") &&
              !strcmp(pc5_keys[back.key[1]].name, "ctrl") && !strcmp(pc5_keys[back.key[2]].name, "m"),
          "an odd file");
    /* The slow pointer button: none by default; one chosen reaches prospero-win, which slows the pointer
     * while it is held and sends nothing else for it. The wheel as two keys. */
    pc5_controls_default(&k);
    CHECK(k.slow_button == -1 && k.slow_percent == 50, "no slow button by default");
    k.mode = PC5_PAD_KEYBOARD;
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && !strstr(text, "mouse_slow"), "none: not written");
    pc5_controls_next_slow(&k, 1);
    CHECK(k.slow_button == 0, "then Cross");
    pc5_controls_next_slow(&k, -1);
    pc5_controls_next_slow(&k, -1);
    CHECK(k.slow_button == PC5_BUTTONS - 1, "back round to the touchpad");
    k.slow_button = 6;   /* L2 */
    k.slow_percent = 70;
    k.key[4] = (uint8_t)3;   /* L1: Wheel up */
    CHECK(!strcmp(pc5_keys[3].name, "mouse_wheel_up") && !strcmp(pc5_keys[4].name, "mouse_wheel_down"), "the wheel's keys");
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && strstr(text, "mouse_slow = l2\nmouse_slow_percent = 70\n") &&
              strstr(text, "l1 = mouse_wheel_up\n"), "written: %s", text);
    pw_game_input_init(&input);
    CHECK(pw_game_input_parse((const uint8_t *)text, strlen(text), &input) == 0 && input.slow_mask == 0x100u &&
              input.slow_percent == 70 && input.bindings[4].kind == PW_GAME_BIND_WHEEL && input.bindings[4].code == 0,
          "prospero-win reads them");
    CHECK(!pc5_controls_save(dir, "slow", &k) && !pc5_controls_load(dir, "slow", &back) && back.slow_button == 6 &&
              back.slow_percent == 70 && back.key[4] == 3, "kept and read back");
    k.stick[1] = PC5_STICK_KEYS;   /* no pointer: no slow button */
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && !strstr(text, "mouse_slow"), "no pointer: not written");
    CHECK(!strcmp(pc5_control_name(0), "Cross") && !strcmp(pc5_control_name(24), "Right stick right") &&
              !strcmp(pc5_control_name(25), "Touchpad left half") && !strcmp(pc5_control_name(31), "Two-finger click") &&
              !strcmp(pc5_control_name(32), "") && !strcmp(pc5_pad_mode_name(PC5_PAD_DUALSENSE), "DualSense"),
          "names");
    /* The touchpad: one button by default, as before (nothing more written); its halves and swipes, or a
     * mouse; a two-finger click only when it is a key (else PC5's on-screen keyboard). */
    pc5_controls_default(&k);
    k.mode = PC5_PAD_KEYBOARD;
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && !strstr(text, "touchpad_mode") && !strstr(text, "touch_left") &&
              !strstr(text, "two_finger") && strstr(text, "touchpad = enter\n"), "touchpad: one button: %s", text);
    k.touch_mode = 1;
    k.key[PC5_TOUCH_FIRST + 2] = (uint8_t)3;   /* swipe up: wheel up */
    k.key[PC5_TWO_FINGER] = k.key[14];         /* two fingers: Escape, as OPTIONS */
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && strstr(text, "touchpad_mode = zones\n") &&
              strstr(text, "touch_left = enter\n") && strstr(text, "touch_right = escape\n") &&
              strstr(text, "swipe_up = mouse_wheel_up\n") && strstr(text, "swipe_down = none\n") &&
              strstr(text, "two_finger = escape\n"), "touchpad: halves and swipes: %s", text);
    pw_game_input_init(&input);
    CHECK(pw_game_input_parse((const uint8_t *)text, strlen(text), &input) == 0 && input.touch_mode == PW_GAME_TOUCH_ZONES &&
              input.touch[0].kind == PW_GAME_BIND_KEY && input.touch[0].code == 0x0d &&
              input.touch[2].kind == PW_GAME_BIND_WHEEL && input.touch[3].kind == PW_GAME_BIND_NONE &&
              input.touch[6].kind == PW_GAME_BIND_KEY && input.touch[6].code == 0x1b, "prospero-win reads the touchpad's");
    CHECK(!pc5_controls_save(dir, "touch", &k) && !pc5_controls_load(dir, "touch", &back) && back.touch_mode == 1 &&
              back.key[PC5_TOUCH_FIRST + 2] == 3 && back.key[PC5_TWO_FINGER] == k.key[14], "the touchpad kept and read back");
    CHECK(!pc5_controls_mapping_save(dir, &k), "saved as my mapping");
    pc5_controls_default(&back);
    CHECK(!pc5_controls_mapping_load(dir, &back) && back.touch_mode == 1 && back.key[PC5_TWO_FINGER] == k.key[14],
          "my mapping has the touchpad's");
    k.touch_mode = 2;
    CHECK(!pc5_controls_input(&k, text, sizeof(text)) && strstr(text, "touchpad_mode = mouse\n") &&
              !strstr(text, "touch_left") && strstr(text, "touchpad = enter\n"), "touchpad: mouse: %s", text);
    CHECK(!strcmp(pc5_touch_mode_name(1), "Halves and swipes") && !strcmp(pc5_touch_mode_name(7), "One button"),
          "the touchpad's names");
}

/* ---- settings, updates, logs, covers ---------------------------------------------------------- */

/* api_keys.txt: made when there is none, read as NAME=value lines, never a key PC5 can't send. */
/* Games PC5 knows by their program's name: GTA IV's options and DXVK settings. */
/* Recipes: a game PC5 knows starts with its settings when it is installed; a game it doesn't
 * know, and a game with settings of its own, keep theirs (pc5_recipe_apply). */
static void test_recipes(void)
{
    char base[PC5_PATH], file[PC5_PATH], text[2048];
    Pc5Info info;
    struct { const char *id, *folder, *exe, *beside, *settings, *expect, *recipe; } games[] = {
        { "heroes-iv", "Heroes of Might and Magic IV", "HEROES4.EXE", NULL, NULL, "graphics_api = wine_2d\n",
          "Heroes of Might and Magic IV" },
        { "heroes-lower", "Heroes", "bin/heroes4.exe", NULL, NULL, "graphics_api = wine_2d\n", "Heroes of Might and Magic IV" },
        { "re3-hd", "Resident Evil 3", "ResidentEvil3.exe", "BIO3HD.ASI", NULL, "graphics_api = wine_vulkan\n",
          "Resident Evil 3 with the Seamless HD mod" },
        { "re3-plain", "Resident Evil 3 plain", "ResidentEvil3.exe", NULL, NULL, NULL, NULL },
        { "heroes-own", "Heroes own", "HEROES4.EXE", NULL, "graphics_api = wine_vulkan\n", "graphics_api = wine_vulkan\n",
          "Heroes of Might and Magic IV" },
        /* #1084: the Xbox controller, Direct system calls and 6 processors; a player's own kept. */
        { "fh6", "ForzaHorizon6", "ForzaHorizon6.exe", NULL, NULL, "mode = xinput\n", "Forza Horizon 6" },
        { "fh6-own", "ForzaHorizon6 own", "forzahorizon6.exe", NULL, "mode = dualsense\n", "mode = dualsense\n", "Forza Horizon 6" },
    };

    path(base, sizeof(base), "%s/recipes", work);
    for (size_t g = 0; g < sizeof(games) / sizeof(games[0]); g++) {
        memset(&info, 0, sizeof(info));
        pc5_copy(info.title, sizeof(info.title), games[g].folder);
        pc5_copy(info.folder, sizeof(info.folder), games[g].folder);
        pc5_copy(info.exe, sizeof(info.exe), games[g].exe);
        info.bits = 32;
        info.api = PC5_API_DDRAW;
        CHECK(!pc5_info_text(&info, text, sizeof(text)), "%s: its notes", games[g].id);
        path(file, sizeof(file), "%s/prefixes/%s/pc5/info.txt", base, games[g].id);
        write_text(file, text);
        path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/%s", base, games[g].id, games[g].folder, games[g].exe);
        write_text(file, "MZ");
        if (games[g].beside) {
            char *slash = strrchr(file, '/');
            snprintf(slash + 1, sizeof(file) - (size_t)(slash + 1 - file), "%s", games[g].beside);
            write_text(file, "asi");
        }
        path(file, sizeof(file), "%s/prefixes/%s/pc5/controls.txt", base, games[g].id);
        if (games[g].settings) write_text(file, games[g].settings);
        int applied = pc5_recipe_apply(base, games[g].id);
        CHECK(applied == (games[g].recipe ? 1 : 0), "%s: a recipe or none (%d)", games[g].id, applied);
        if (games[g].expect)
            CHECK(file_holds_text(file, games[g].expect), "%s: started with %s", games[g].id, games[g].expect);
        else
            CHECK(!pc5_exists(file), "%s: no recipe, no settings written", games[g].id);
        path(file, sizeof(file), "%s/prefixes/%s/pc5/recipe.txt", base, games[g].id);
        CHECK(games[g].recipe ? file_holds_text(file, games[g].recipe) : !pc5_exists(file), "%s: recipe.txt", games[g].id);
    }
    path(file, sizeof(file), "%s/prefixes/fh6/pc5/controls.txt", base);
    CHECK(file_holds_text(file, "direct_system_calls = on\n") && file_holds_text(file, "cpu_cores = 6\n"),
          "Forza Horizon 6: Direct system calls on and 6 processors too");
    path(file, sizeof(file), "%s/prefixes/fh6-own/pc5/controls.txt", base);
    CHECK(!file_holds_text(file, "direct_system_calls = on"), "Forza Horizon 6 with settings of its own: theirs only");
    CHECK(!pc5_recipe_name("Game.exe", NULL) && !pc5_recipe_name(NULL, NULL), "no recipe for another game");
    /* A recipe's launch options: launch.txt beside the program, unless the game has one. */
    {
        const char *ids[] = { "stretcher", "stretcher-own" };
        for (int k = 0; k < 2; k++) {
            memset(&info, 0, sizeof(info));
            pc5_copy(info.title, sizeof(info.title), "STRETCHER.MEN");
            pc5_copy(info.folder, sizeof(info.folder), ids[k]);
            pc5_copy(info.exe, sizeof(info.exe), "Stretcher/Binaries/Win64/StretcherMen.exe");
            info.bits = 64;
            info.api = PC5_API_D3D12;
            pc5_info_text(&info, text, sizeof(text));
            path(file, sizeof(file), "%s/prefixes/%s/pc5/info.txt", base, ids[k]);
            write_text(file, text);
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/%s", base, ids[k], ids[k], info.exe);
            write_text(file, "MZ");
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/Stretcher/Binaries/Win64/launch.txt", base, ids[k], ids[k]);
            if (k) write_text(file, "-windowed\n");
            CHECK(pc5_recipe_apply(base, ids[k]) == 1, "%s: its recipe", ids[k]);
            CHECK(file_is(file, k ? "-windowed\n" : "-dx11\n"), "%s: launch.txt %s", ids[k], k ? "kept" : "from the recipe");
            path(file, sizeof(file), "%s/prefixes/%s/pc5/controls.txt", base, ids[k]);
            CHECK(!pc5_exists(file), "%s: no settings in its recipe, none written", ids[k]);
        }
    }
    /* A web game (NW.js): nw.dll beside the program gets the one-process launch options, unless
     * the game already has a launch.txt of its own. */
    {
        const char *ids[] = { "webgame", "webgame-own" };
        for (int k = 0; k < 2; k++) {
            memset(&info, 0, sizeof(info));
            pc5_copy(info.title, sizeof(info.title), "Web Game");
            pc5_copy(info.folder, sizeof(info.folder), ids[k]);
            pc5_copy(info.exe, sizeof(info.exe), "Game.exe");
            info.bits = 64;
            info.api = PC5_API_D3D11;
            pc5_info_text(&info, text, sizeof(text));
            path(file, sizeof(file), "%s/prefixes/%s/pc5/info.txt", base, ids[k]);
            write_text(file, text);
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/Game.exe", base, ids[k], ids[k]);
            write_text(file, "MZ");
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/nw.dll", base, ids[k], ids[k]);
            write_text(file, "MZ");
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/launch.txt", base, ids[k], ids[k]);
            if (k) write_text(file, "--foo\n");
            CHECK(pc5_recipe_apply(base, ids[k]) == 1, "%s: detected as a web game", ids[k]);
            CHECK(file_is(file, k ? "--foo\n" : "--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox\n"),
                  "%s: launch.txt %s", ids[k], k ? "kept" : "the one-process flags");
            path(file, sizeof(file), "%s/prefixes/%s/pc5/recipe.txt", base, ids[k]);
            CHECK(file_holds_text(file, "Web game (NW.js)"), "%s: recipe.txt names the web game", ids[k]);
        }
    }
    /* An Electron game (#693 Noreya): the game in resources/app.asar or resources/app, Chromium's
     * files beside the program, gets the same flags; resources/app.asar alone isn't enough. */
    {
        const char *ids[] = { "electron-asar", "electron-folder", "not-electron" };
        for (int k = 0; k < 3; k++) {
            memset(&info, 0, sizeof(info));
            pc5_copy(info.title, sizeof(info.title), "Electron Game");
            pc5_copy(info.folder, sizeof(info.folder), ids[k]);
            pc5_copy(info.exe, sizeof(info.exe), "Electron Game.exe");
            info.bits = 64;
            info.api = PC5_API_D3D11;
            pc5_info_text(&info, text, sizeof(text));
            path(file, sizeof(file), "%s/prefixes/%s/pc5/info.txt", base, ids[k]);
            write_text(file, text);
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/Electron Game.exe", base, ids[k], ids[k]);
            write_text(file, "MZ");
            if (k == 1)
                path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/resources/app/package.json", base, ids[k], ids[k]);
            else
                path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/resources/app.asar", base, ids[k], ids[k]);
            write_text(file, "{}");
            if (k < 2) {
                path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/%s", base, ids[k], ids[k],
                     k ? "chrome_100_percent.pak" : "icudtl.dat");
                write_text(file, "x");
            }
            path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/launch.txt", base, ids[k], ids[k]);
            if (k < 2) {
                CHECK(pc5_recipe_apply(base, ids[k]) == 1, "%s: detected as a web game", ids[k]);
                CHECK(file_is(file, "--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox\n"),
                      "%s: launch.txt the one-process flags", ids[k]);
                path(file, sizeof(file), "%s/prefixes/%s/pc5/recipe.txt", base, ids[k]);
                CHECK(file_holds_text(file, "Web game (Electron)"), "%s: recipe.txt names the Electron game", ids[k]);
            } else {
                CHECK(pc5_recipe_apply(base, ids[k]) == 0 && !pc5_exists(file), "%s: not a web game, no launch.txt", ids[k]);
            }
        }
    }
}

static void test_known_games(void)
{
    char text[256];

    pc5_known_arguments("GTAIV/GTAIV.exe", "1920x1080", text, sizeof(text));
    CHECK(!strcmp(text, "-availablevidmem 1536 -nomemrestrict -norestrictions -refreshrate 60 -fullscreen "
                        "-width 1920 -height 1080"),
          "GTA IV's options at 1080p: %s", text);
    pc5_known_arguments("gtaiv.EXE", "2560x1440", text, sizeof(text));
    CHECK(strstr(text, "-width 2560 -height 1440") != NULL, "by name in any case, at the desktop's size: %s", text);
    pc5_known_arguments("GTAIV/PlayGTAIV.exe", "1920x1080", text, sizeof(text));
    CHECK(!text[0], "its launcher stub isn't the game: %s", text);
    pc5_known_arguments("Other/Game.exe", "1920x1080", text, sizeof(text));
    CHECK(!text[0], "a game PC5 doesn't know: no options");
    pc5_known_arguments("GTAIV.exe", "1920x1080", text, 16);
    CHECK(!text[0], "options that don't fit: none rather than cut short");
    CHECK(pc5_known_dxvk("Games/GTAIV/GTAIV.exe") && !strcmp(pc5_known_dxvk("Games/GTAIV/GTAIV.exe"),
                                                                 "d3d9.weakRenderTargetFlushHint = True"),
          "GTA IV's DXVK option");
    CHECK(!pc5_known_dxvk("Game.exe") && !pc5_known_dxvk(NULL), "no DXVK options for another game");
    CHECK(pc5_known_dxvk("Games/Max Payne 3/maxpayne3.exe") &&
              !strcmp(pc5_known_dxvk("Games/Max Payne 3/maxpayne3.exe"), "d3d11.cachedDynamicResources = vi"),
          "Max Payne 3's DXVK option, its name in any case (#262)");
    {
        char arguments[64] = "x";
        pc5_known_arguments("Games/Max Payne 3/MaxPayne3.exe", "1920x1080", arguments, sizeof(arguments));
        CHECK(!arguments[0], "and no launch options: %s", arguments);
    }
}

static void test_api_keys(void)
{
    char dir[PC5_PATH], file[PC5_PATH], key[96];
    struct stat st;

    path(dir, sizeof(dir), "%s/api-keys", work);
    pc5_mkdirs(dir);
    path(file, sizeof(file), "%s/api_keys.txt", dir);
    unlink(file);
    CHECK(pc5_api_key(dir, PC5_STEAMGRIDDB_KEY, key, sizeof(key)) && !key[0], "no file: no key");
    Pc5Buf text = { 0 };
    CHECK(!pc5_read_file(file, &text, 4096) && !pc5_buf_terminate(&text) &&
          strstr((char *)text.data, "\nSTEAMGRIDDB_API_KEY=\n") && strstr((char *)text.data, "# "), "made, explained, empty");
    pc5_buf_free(&text);
    CHECK(!stat(file, &st) && (st.st_mode & 077) == 0, "readable by its owner only: %o", (unsigned)(st.st_mode & 0777));
    CHECK(pc5_api_key(dir, PC5_STEAMGRIDDB_KEY, key, sizeof(key)) && !key[0], "made empty: still no key");
    write_text(file, "# STEAMGRIDDB_API_KEY=commented\n\n  OTHER_API_KEY = other\r\n"
                     "  STEAMGRIDDB_API_KEY =   abc123def  \r\nSTEAMGRIDDB_API_KEY_OLD=old\n");
    CHECK(!pc5_api_key(dir, PC5_STEAMGRIDDB_KEY, key, sizeof(key)) && !strcmp(key, "abc123def"), "spaces trimmed: '%s'", key);
    CHECK(!pc5_api_key(dir, "OTHER_API_KEY", key, sizeof(key)) && !strcmp(key, "other"), "another key: '%s'", key);
    write_text(file, "STEAMGRIDDB_API_KEY=two words\nSTEAMGRIDDB_API_KEY\n");
    CHECK(pc5_api_key(dir, PC5_STEAMGRIDDB_KEY, key, sizeof(key)) && !key[0], "a key with a space is no key");
    write_text(file, "STEAMGRIDDB_API_KEY=\nSTEAMGRIDDB_API_KEY=later\n");
    CHECK(!pc5_api_key(dir, PC5_STEAMGRIDDB_KEY, key, sizeof(key)) && !strcmp(key, "later"), "the first that is one: %s", key);
    char small[4];
    write_text(file, "STEAMGRIDDB_API_KEY=toolong\n");
    CHECK(pc5_api_key(dir, PC5_STEAMGRIDDB_KEY, small, sizeof(small)) && !small[0], "too long for out: none");
}

static void test_settings(void)
{
    char dir[PC5_PATH], file[PC5_PATH];
    Pc5Settings set, back;

    path(dir, sizeof(dir), "%s/settings-root", work);
    pc5_mkdirs(dir);
    CHECK(pc5_settings_load(dir, &set) == -1 && !set.fps && !set.frame_time && !set.cpu_usage && !set.cpu_temperature &&
          !set.soc_temperature && !set.memory && !pc5_game_overlay_lines(&set) && set.vibration == 100 &&
          set.check_updates && !set.keep_logs && !strcmp(set.startup_sound, "cheap chinese speaker") &&
          set.startup_volume == 100 &&
          set.fps_corner == PC5_CORNER_TOP_RIGHT && set.light_bar == PC5_LIGHT_GAME && set.triggers == PC5_TRIGGERS_OFF &&
          set.trigger_rumble == 100 && set.trigger_resistance == 50,
          "defaults without a file");
    set.fps = 1;
    set.cpu_usage = 1;
    set.soc_temperature = 1;
    set.fps_corner = PC5_CORNER_BOTTOM_LEFT;
    set.vibration = 0;
    set.light_bar = PC5_LIGHT_SCREEN;
    set.triggers = PC5_TRIGGERS_BOTH;
    set.trigger_rumble = 25;
    set.trigger_resistance = 75;
    set.check_updates = 0;
    set.keep_logs = 1;
    pc5_copy(set.startup_sound, sizeof(set.startup_sound), "Chime Two");
    set.startup_volume = 40;
    CHECK(!set.pictures_off, "every picture source on by default");
    set.pictures_off = PC5_PICTURES_GOG | PC5_PICTURES_WIKIDATA;
    CHECK(set.copy_check == PC5_CHECK_OFF, "copies not checked by default");
    set.copy_check = PC5_CHECK_BIG;
    CHECK(set.compatibility_tab == 1, "the compatibility tab is shown by default");
    set.compatibility_tab = 0;
    CHECK(!pc5_settings_save(dir, &set), "saved");
    CHECK(!pc5_settings_load(dir, &back) && !memcmp(&set, &back, sizeof(set)), "read back the same");
    path(file, sizeof(file), "%s/pc5/settings.txt", dir);
    write_text(file, "fps = maybe\nfps_corner = middle\nnonsense line\nvibration = off\nlight_bar = console\n"
                     "trigger_rumble = 30\ntrigger_resistance = 0\ntriggers = both\n");
    CHECK(!pc5_settings_load(dir, &back) && !back.fps && back.fps_corner == PC5_CORNER_TOP_RIGHT && !back.vibration &&
          back.light_bar == PC5_LIGHT_CONSOLE && back.trigger_rumble == 100 && back.trigger_resistance == 50 &&
          back.triggers == PC5_TRIGGERS_BOTH, "what it doesn't know gives the default");
    /* Wikipedia, a source until 1.9.2, is a line PC5 doesn't know now. */
    write_text(file, "pictures_steam = maybe\npictures_steamgriddb = off\npictures_wikipedia = off\npictures_bing = off\n");
    CHECK(!pc5_settings_load(dir, &back) && back.pictures_off == PC5_PICTURES_STEAMGRIDDB, "picture sources: %#x",
          (unsigned)back.pictures_off);
    /* "share_results" is gone (results are always shared): an old "off" is ignored, not an error,
     * and the rest of the file still loads. */
    write_text(file, "share_results = off\ncompatibility_tab = off\n");
    CHECK(!pc5_settings_load(dir, &back) && back.compatibility_tab == 0, "an old share_results line is ignored");
    write_text(file, "check_copies = always\n");
    CHECK(!pc5_settings_load(dir, &back) && back.copy_check == PC5_CHECK_ALWAYS, "copies checked always");
    write_text(file, "check_copies = sometimes\n");
    CHECK(!pc5_settings_load(dir, &back) && back.copy_check == PC5_CHECK_OFF, "an unknown check is the default");
    CHECK(!pc5_copy_checked(PC5_CHECK_OFF, 1ull << 40) && pc5_copy_checked(PC5_CHECK_ALWAYS, 1) &&
          !pc5_copy_checked(PC5_CHECK_BIG, (uint64_t)PC5_CHECK_BIG_GB << 30) &&
          pc5_copy_checked(PC5_CHECK_BIG, ((uint64_t)PC5_CHECK_BIG_GB << 30) + 1), "big games only: over %d GB", PC5_CHECK_BIG_GB);
    write_text(file, "startup_volume = 70\n");
    CHECK(!pc5_settings_load(dir, &back) && back.startup_volume == 70, "startup volume read: %d", back.startup_volume);
    write_text(file, "startup_volume = 0\nstartup_volume = 105\nstartup_volume = 55\nstartup_volume = 7x\n");
    CHECK(!pc5_settings_load(dir, &back) && back.startup_volume == 100, "a startup volume off its steps is the default: %d",
          back.startup_volume);
    CHECK(pc5_volume_next(100, 1) == 10 && pc5_volume_next(10, -1) == 100 && pc5_volume_next(50, -1) == 40 &&
          pc5_volume_next(90, 1) == 100, "the startup volume's steps go round");
    write_text(file, "vibration = on\n");
    CHECK(!pc5_settings_load(dir, &back) && back.vibration == 100, "an earlier PC5's vibration = on is 100 %%");
    write_text(file, "startup_sound = PC5\n");
    CHECK(!pc5_settings_load(dir, &back) && !strcmp(back.startup_sound, "cheap chinese speaker"),
          "1.8.0's own sound, gone, is the default: %s", back.startup_sound);
    write_text(file, "startup_sound = on\n");
    CHECK(!pc5_settings_load(dir, &back) && !strcmp(back.startup_sound, "cheap chinese speaker"), "1.7.0's on too");
    write_text(file, "fps = on\noverlay_size = large\n");
    CHECK(!pc5_settings_load(dir, &back) && back.overlay_size == PC5_OVERLAY_LARGE && !pc5_settings_save(dir, &back) &&
          !pc5_settings_load(dir, &back) && back.overlay_size == PC5_OVERLAY_LARGE &&
          pc5_game_overlay_lines(&back) == (PW_PC5_HUD_FPS | PW_PC5_HUD_LARGE), "Size: Large, read and saved");
    write_text(file, "fps = on\noverlay_size = extra-large\n");
    CHECK(!pc5_settings_load(dir, &back) && back.overlay_size == PC5_OVERLAY_EXTRA_LARGE && !pc5_settings_save(dir, &back) &&
          file_holds_text(file, "overlay_size = extra-large\n") &&
          pc5_game_overlay_lines(&back) == (PW_PC5_HUD_FPS | PW_PC5_HUD_DOUBLE) &&
          !strcmp(pc5_overlay_size_name(back.overlay_size), "Extra large"), "Size: Extra large, read and saved");
    write_text(file, "fps = on\noverlay_size = giant\n");
    CHECK(!pc5_settings_load(dir, &back) && back.overlay_size == PC5_OVERLAY_NORMAL, "a size PC5 doesn't know: Normal");
    back.fps = 0;
    CHECK(!pc5_game_overlay_lines(&back), "no line: no overlay, large or not");
    write_text(file, "vibration = 75\ntrigger_rumble = 50\n");
    CHECK(!pc5_settings_load(dir, &back) && back.vibration == 75 && back.trigger_rumble == 50, "strengths read");
    write_text(file, "frame_time = on\ncpu_usage = on\ncpu_temperature = on\nsoc_temperature = yes\nmemory = on\n");
    CHECK(!pc5_settings_load(dir, &back) && !back.fps && back.frame_time && back.cpu_usage && back.cpu_temperature &&
          !back.soc_temperature && back.memory &&
          pc5_game_overlay_lines(&back) == (PW_PC5_HUD_FRAME_TIME | PW_PC5_HUD_CPU | PW_PC5_HUD_CPU_TEMP | PW_PC5_HUD_MEMORY),
          "the overlay's lines read, each on its own: %#x", pc5_game_overlay_lines(&back));
    CHECK(pc5_strength_next(100, 0, 1) == 0 && pc5_strength_next(0, 0, -1) == 100 && pc5_strength_next(25, 25, -1) == 100 &&
          pc5_strength_next(100, 25, 1) == 25 && pc5_strength_next(50, 25, 1) == 75 && pc5_strength_next(50, 0, -1) == 25,
          "strength steps");
    CHECK(!strcmp(pc5_corner_name(PC5_CORNER_BOTTOM_RIGHT), "Bottom right"), "corner name");
    CHECK(!strcmp(pc5_triggers_name(PC5_TRIGGERS_BOTH), "Rumble + resistance"), "triggers name");
}

static void test_update(void)
{
    FakeNet net = { 0 };
    Pc5Http http = { &net, fake_get, NULL, fake_get_authorized, NULL };
    Pc5Update update;
    Pc5UpdateMemory memory, back;
    char dir[PC5_PATH];

    CHECK(pc5_version_compare("1.0.0", "1.0.0") == 0 && pc5_version_compare("v1.0.1", "1.0.0") > 0 &&
          pc5_version_compare("1.10", "1.9.4") > 0 && pc5_version_compare("1.0", "1.0.0") == 0 &&
          pc5_version_compare("0.9.9", "v1.0.0") < 0, "versions");
    CHECK(pc5_version_compare("2.3.1-programs-test", "2.3.0") > 0 &&
          pc5_version_compare("v2.3.1", "2.3.1-programs-test") > 0 &&
          pc5_version_compare("2.3.1-programs-test2", "2.3.1-programs-test") > 0 &&
          pc5_version_compare("2.3.1-programs-test", "2.3.1-programs-test1") == 0 &&
          pc5_version_compare("2.3.1-programs-test", "2.3.1-programs-test") == 0 &&
          pc5_version_compare("2.3.2", "2.3.1-programs-test3") > 0, "test versions come before their release");
    {
        /* A program a game starts (pc5_child_wire.h): the bootstrap and a start's arguments
         * come back as they went, and what doesn't fit or isn't one is refused. */
        static uint8_t boot[PC5_CHILD_MAX_BOOT + sizeof(Pc5ChildBootHeader)];
        static Pc5ChildBoot got;
        static const char *argv[] = { "wine", "C:\\game\\vcredist_x86.exe", "/q", NULL };
        static const char *envp[] = { "WINEPREFIX=/data/prospero-win/prefixes/x", "PW_CHILD=1", NULL };
        static const char *many[PC5_CHILD_MAX_ARGS + 2];
        const uint8_t token[PC5_CHILD_TOKEN] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
        size_t size = pc5_child_boot_encode(boot, sizeof(boot), token, 0, "/data/prospero-win/run/c1-1.sock",
                                            "/mnt/sandbox/PPSA11018_000/app0", "/mnt/sandbox/PPSA11018_000/app0/ntdll.prx",
                                            argv, envp);
        Pc5ChildBootHeader header;
        memcpy(&header, boot, sizeof(header));
        CHECK(size > sizeof(header) && pc5_child_boot_payload_size(&header) == size - sizeof(header) &&
              !pc5_child_boot_decode(&header, (const char *)boot + sizeof(header), size - sizeof(header), &got) &&
              got.argc == 3 && got.envc == 2 && !strcmp(got.argv[1], argv[1]) && !strcmp(got.argv[2], "/q") &&
              !got.argv[3] && !strcmp(got.envp[1], "PW_CHILD=1") && !got.envp[2] &&
              !strcmp(got.socket_path, "/data/prospero-win/run/c1-1.sock") && !memcmp(got.token, token, sizeof(token)),
              "a started program's bootstrap");
        CHECK(pc5_child_boot_decode(&header, (const char *)boot + sizeof(header), size - sizeof(header) - 1, &got) &&
              !pc5_child_boot_encode(boot, sizeof(header) + 20, token, 0, "/s", "/a", "/n", argv, envp),
              "a cut or too large bootstrap");
        for (unsigned i = 0; i <= PC5_CHILD_MAX_ARGS; i++) many[i] = "x";
        CHECK(!pc5_child_boot_encode(boot, sizeof(boot), token, 0, "/s", "/a", "/n", many, envp),
              "more arguments than a bootstrap takes");
        header.magic ^= 1;
        CHECK(!pc5_child_boot_payload_size(&header), "not a bootstrap");

        uint8_t args[4096];
        const char *a[PC5_CHILD_MAX_ARGS + 1], *e[PC5_CHILD_MAX_ENV + 1];
        size = pc5_child_args_encode(args, sizeof(args), argv, envp);
        CHECK(size && !pc5_child_args_decode(args, size, a, PC5_CHILD_MAX_ARGS, e, PC5_CHILD_MAX_ENV) &&
              !strcmp(a[2], "/q") && !a[3] && !strcmp(e[0], envp[0]) && !e[2] &&
              pc5_child_args_decode(args, size - 1, a, PC5_CHILD_MAX_ARGS, e, PC5_CHILD_MAX_ENV),
              "a start's arguments");
        Pc5ChildFrame frame;
        pc5_child_frame(&frame, PC5_CHILD_SPAWNED, 0, 1234, 0);
        CHECK(pc5_child_frame_valid(&frame) && (frame.kind = 77, !pc5_child_frame_valid(&frame)), "control frames");
    }
    pc5_update_check(&http, "1.0.0", &update);
    CHECK(update.state == PC5_UPDATE_NONE && !strcmp(net.last, PC5_RELEASES_API), "no release yet: %d", (int)update.state);
    net.release = "{\"tag_name\":\"v1.1.0\",\"name\":\"PC5 1.1.0\",\"draft\":false,"
                  "\"html_url\":\"https://github.com/bornaradusin/PC5/releases/tag/v1.1.0\",\"body\":\"New: \\\"x\\\"\"}";
    pc5_update_check(&http, "1.0.0", &update);
    CHECK(update.state == PC5_UPDATE_AVAILABLE && !strcmp(update.version, "1.1.0") && !strcmp(update.name, "PC5 1.1.0") &&
          strstr(update.url, "/releases/tag/v1.1.0"), "a newer one: %d %s", (int)update.state, update.version);
    net.release = "{\"tag_name\":\"v1.0.0\",\"html_url\":\"https://example.com/evil\"}";
    pc5_update_check(&http, "1.0.0", &update);
    CHECK(update.state == PC5_UPDATE_CURRENT && !strcmp(update.url, PC5_RELEASES_PAGE), "the newest, and only GitHub links");
    net.release = "not json";
    pc5_update_check(&http, "1.0.0", &update);
    CHECK(update.state == PC5_UPDATE_FAILED, "a broken answer");
    /* Test versions too: the newest of the list by version, a pre-release among them. */
    pc5_update_track(1);
    net.release = "[{\"tag_name\":\"v1.0.1\",\"prerelease\":false,\"html_url\":\"https://github.com/bornaradusin/PC5/releases/tag/v1.0.1\"},"
                  "{\"tag_name\":\"v1.1.0\",\"prerelease\":true,\"name\":\"PC5 1.1.0 test\","
                  "\"html_url\":\"https://github.com/bornaradusin/PC5/releases/tag/v1.1.0\"}]";
    pc5_update_check(&http, "1.0.0", &update);
    CHECK(update.state == PC5_UPDATE_AVAILABLE && !strcmp(update.version, "1.1.0") && !strcmp(net.last, PC5_RELEASES_LIST_API),
          "a test version: %d %s %s", (int)update.state, update.version, net.last);
    pc5_update_track(0);
    net.release = "not json";
    net.offline = 1;
    pc5_update_check(&http, "1.0.0", &update);
    CHECK(update.state == PC5_UPDATE_FAILED, "offline");
    path(dir, sizeof(dir), "%s/update-root", work);
    pc5_mkdirs(dir);
    pc5_update_load(dir, &memory);
    CHECK(!memory.checked && !memory.told[0] && memory.last.state == PC5_UPDATE_UNKNOWN, "nothing remembered yet");
    memory.checked = 1792691250;
    pc5_copy(memory.told, sizeof(memory.told), "9.0.0");
    memory.last.state = PC5_UPDATE_AVAILABLE;
    pc5_copy(memory.last.version, sizeof(memory.last.version), "9.0.0");
    CHECK(!pc5_update_save(dir, &memory), "remembered");
    pc5_update_load(dir, &back);
    CHECK(back.checked == memory.checked && !strcmp(back.told, "9.0.0") && back.last.state == PC5_UPDATE_AVAILABLE &&
          !strcmp(back.last.version, "9.0.0"), "read back");
}


/* ---- PC5 updating itself ------------------------------------------------------------------- */

/* A release's JSON with its zip and, when update_size isn't 0, its update zip at update_url:
 * a digest "" leaves it out. */
/* The release the update zip holds the changes since, as the notes say it (from 1.9.8's
 * releases), and as its label said it (1.9.7's release); NULL: neither says. */
static const char *update_from = PC5_VERSION;
static const char *update_label = NULL;

static void release_json_with(char *out, size_t size, const char *tag, uint64_t zip_size, const char *digest,
                              uint64_t update_size, const char *update_digest, const char *update_url)
{
    char extra[120] = "", update[1024] = "", update_extra[200] = "", body[200] = "";
    if (digest && digest[0]) snprintf(extra, sizeof(extra), ",\"digest\":\"sha256:%s\"", digest);
    if (update_digest && update_digest[0])
        snprintf(update_extra, sizeof(update_extra), ",\"digest\":\"sha256:%s\"", update_digest);
    if (update_label) {
        size_t n = strlen(update_extra);
        snprintf(update_extra + n, sizeof(update_extra) - n, ",\"label\":\"%s\"", update_label);
    }
    if (update_size && update_from)
        snprintf(body, sizeof(body), ",\"body\":\"Notes.\\n\\n<!-- pc5-update-from: %s -->\\n\"", update_from);
    if (update_size)
        snprintf(update, sizeof(update), ",{\"name\":\"PPSA11018-update.zip\",\"size\":%llu%s,\"browser_download_url\":\"%s\"}",
                 (unsigned long long)update_size, update_extra, update_url);
    snprintf(out, size,
             "{\"tag_name\":\"%s\",\"name\":\"PC5\",\"html_url\":\"https://github.com/bornaradusin/PC5/releases/tag/%s\"%s,"
             "\"assets\":[{\"name\":\"SHA256SUMS\",\"size\":10,\"browser_download_url\":\"https://github.com/x/y\"},"
             "{\"name\":\"PPSA11018.zip\",\"size\":%llu,\"uploader\":{\"login\":\"x\"}%s,"
             "\"browser_download_url\":\"" TEST_ZIP_URL "\"}%s]}",
             tag, tag, body, (unsigned long long)zip_size, extra, update);
}

/* A release's JSON with its zip: digest "" leaves it out. */
static void release_json(char *out, size_t size, const char *tag, uint64_t zip_size, const char *digest)
{
    release_json_with(out, size, tag, zip_size, digest, 0, NULL, NULL);
}

static void file_sha256(const char *file, char *out)
{
    Pc5Buf data = { 0 };
    Pc5Sha256 sha;
    uint8_t digest[32];
    pc5_read_file(file, &data, 64u << 20);
    pc5_sha256_init(&sha);
    pc5_sha256_update(&sha, data.data, data.len);
    pc5_sha256_final(&sha, digest);
    hex(digest, out);
    pc5_buf_free(&data);
}

/* 1 when file has text somewhere in it. */
static int file_holds_text(const char *file, const char *text)
{
    Pc5Buf data = { 0 };
    int holds = !pc5_read_file(file, &data, 1u << 20) && !pc5_buf_terminate(&data) && strstr((char *)data.data, text);
    pc5_buf_free(&data);
    return holds;
}

static int file_is(const char *file, const char *text)
{
    Pc5Buf data = { 0 };
    int same = !pc5_read_file(file, &data, 1u << 20) && data.len == strlen(text) && !memcmp(data.data, text, data.len);
    pc5_buf_free(&data);
    return same;
}

static const char *const new_files[][2] = {
    { "eboot.bin", "PC5 NEW EBOOT\n" },
    { "sce_sys/param.json", "{\"titleId\":\"PPSA11018\",\"contentVersion\":\"99.000.000\"}" },
    { "sce_sys/icon0.png", "new icon" },
    { "pc5/fonts.bin", "new fonts" },
    { "LICENSE", "new licence" },
    { "win/wine/lib/empty.txt", "" },
    /* a folder, and one whose name goes on past it with a byte above 0x7f (sorted after '/') */
    { "pc5/data/a.bin", "a" },
    { "pc5/data\xc3\xa9/b.bin", "b" },
};

/* A file's size and CRC-32 as the update's journal gives them. */
static void mark_of(const char *text, char *out, size_t size)
{
    snprintf(out, size, "%zu %08x", strlen(text), (unsigned)pc5_crc32(text, strlen(text)));
}

/* The large file's bytes: half that deflates well, half that hardly does. */
static uint8_t big_byte(size_t i)
{
    if (i < 150000) return (uint8_t)((i * 7 + (i >> 11)) % 61);
    uint32_t x = (uint32_t)i * 0x9e3779b1u;
    x ^= x >> 15;
    x *= 0x85ebca77u;
    x ^= x >> 13;
    return (uint8_t)(x >> 24);
}

/* The release's zip as pc5_zip writes it, with a large file that deflates. */
static void make_release_zip(const char *file, const char *extra_name)
{
    Pc5Zip zip;
    char name[PC5_PATH];
    uint8_t *big = pc5_alloc(300000);
    for (size_t i = 0; i < 300000; i++) big[i] = big_byte(i);
    CHECK(!pc5_zip_open(&zip, file), "a zip to update with");
    for (size_t i = 0; i < sizeof(new_files) / sizeof(new_files[0]); i++) {
        path(name, sizeof(name), "PPSA11018/%s", new_files[i][0]);
        pc5_zip_add(&zip, name, new_files[i][1], strlen(new_files[i][1]), 1792700000);
    }
    pc5_zip_add(&zip, "PPSA11018/win/wine/lib/big.bin", big, 300000, 1792700000);
    if (extra_name) pc5_zip_add(&zip, extra_name, "x", 1, 1792700000);
    CHECK(!pc5_zip_close(&zip), "the zip written");
    pc5_free(big);
}

/* An installed PC5 at folder, the same as the running app at app. */
static void make_installed(const char *app, const char *folder)
{
    char command[3 * PC5_PATH];
    snprintf(command, sizeof(command), "rm -rf '%s' && mkdir -p '%s' && cp -r '%s/.' '%s/'", folder, folder, app, folder);
    run(command);
    char file[PC5_PATH];
    path(file, sizeof(file), "%s/notes.txt", folder);
    write_text(file, "mine");
}

static void wait_upgrade(Pc5Upgrade *upgrade)
{
    for (int i = 0; i < 20000 && pc5_upgrade_busy(upgrade); i++) usleep(1000);
}

static void test_upgrade(void)
{
    char base[PC5_PATH], app[PC5_PATH], data[PC5_PATH], usb0[PC5_PATH], folder[PC5_PATH], user[PC5_PATH],
        zip[PC5_PATH], file[PC5_PATH], found[PC5_PATH], digest[65], json[2048], unpacked[PC5_PATH], error[PC5_ERROR];
    FakeNet net = { 0 };
    static Pc5Upgrade upgrade;
    Pc5Update update;

    path(base, sizeof(base), "%s/upgrade", work);
    path(app, sizeof(app), "%s/app0", base);
    path(data, sizeof(data), "%s/data", base);
    path(usb0, sizeof(usb0), "%s/usb0", base);
    path(folder, sizeof(folder), "%s/homebrew/PPSA11018", usb0);
    path(user, sizeof(user), "%s/user", base);
    path(zip, sizeof(zip), "%s/release/PPSA11018.zip", base);
    const char *drives[] = { data, usb0, NULL };
    Pc5UpgradeConfig config = { { &net, fake_get, fake_download, fake_get_authorized, NULL }, app, NULL, drives, user, NULL, NULL };

    /* The running PC5, its installed folder, and two that aren't it. */
    path(file, sizeof(file), "%s/eboot.bin", app);
    write_text(file, "PC5 OLD EBOOT\n");
    path(file, sizeof(file), "%s/sce_sys/param.json", app);
    write_text(file, "{\"titleId\":\"PPSA11018\",\"contentVersion\":\"01.007.000\"}");
    path(file, sizeof(file), "%s/pc5/fonts.bin", app);
    write_text(file, "old fonts");
    path(file, sizeof(file), "%s/LICENSE", app);
    write_text(file, "old licence");
    path(file, sizeof(file), "%s/old-only.txt", app);
    write_text(file, "only in the old version");
    path(file, sizeof(file), "%s/homebrew/Other/eboot.bin", usb0);
    write_text(file, "PC5 OLD EBOOT\n");
    path(file, sizeof(file), "%s/homebrew/Other/sce_sys/param.json", usb0);
    write_text(file, "{\"titleId\":\"PPSA99999\"}");
    path(file, sizeof(file), "%s/PC5-copy/eboot.bin", usb0);
    write_text(file, "PC5 SOME OTHER EBOOT\n");
    path(file, sizeof(file), "%s/PC5-copy/sce_sys/param.json", usb0);
    write_text(file, "{\"titleId\":\"PPSA11018\"}");
    path(file, sizeof(file), "%s/appmeta/PPSA11018/icon0.png", user);
    write_text(file, "old icon");
    path(file, sizeof(file), "%s/app/PPSA11018/sce_sys/param.json", user);
    write_text(file, "old param");
    path(file, sizeof(file), "%s/app/PPSA11018/icon0.png", user);
    write_text(file, "old icon");
    pc5_mkdirs(data);
    make_installed(app, folder);
    path(file, sizeof(file), "%s/release", base);
    pc5_mkdirs(file);
    make_release_zip(zip, NULL);
    pc5_copy(net.zip, sizeof(net.zip), zip);
    file_sha256(zip, digest);
    struct stat st;
    stat(zip, &st);

    /* The release's zip, as the update check reads it. */
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size, digest);
    net.release = json;
    pc5_update_check(&config.http, PC5_VERSION, &update);
    CHECK(update.state == PC5_UPDATE_AVAILABLE && !strcmp(update.asset_url, TEST_ZIP_URL) &&
          update.asset_size == (uint64_t)st.st_size && !strcmp(update.asset_sha256, digest),
          "the release's zip: %s %llu %s", update.asset_url, (unsigned long long)update.asset_size, update.asset_sha256);
    {
        char other[2048];
        snprintf(other, sizeof(other), "{\"tag_name\":\"v99.0.0\",\"assets\":[{\"name\":\"PPSA11018.zip\",\"size\":5,"
                 "\"digest\":\"md5:abc\",\"browser_download_url\":\"https://example.com/PPSA11018.zip\"}]}");
        net.release = other;
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(update.state == PC5_UPDATE_AVAILABLE && !update.asset_url[0], "a zip somewhere other than GitHub is ignored");
        /* The update zip beside it, read the same way. */
        release_json_with(other, sizeof(other), "v99.0.0", (uint64_t)st.st_size, digest, 1234, digest, TEST_UPDATE_URL);
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(!strcmp(update.asset_url, TEST_ZIP_URL) && !strcmp(update.delta_url, TEST_UPDATE_URL) &&
              update.delta_size == 1234 && !strcmp(update.delta_sha256, digest), "both zips: %s %llu %s", update.delta_url,
              (unsigned long long)update.delta_size, update.delta_sha256);
        release_json_with(other, sizeof(other), "v99.0.0", (uint64_t)st.st_size, digest, 1234, "",
                          "https://example.com/PPSA11018-update.zip");
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(!strcmp(update.asset_url, TEST_ZIP_URL) && !update.delta_url[0] && !update.delta_size,
              "an update zip somewhere other than GitHub is ignored: %s", update.delta_url);
        release_json_with(other, sizeof(other), "v99.0.0", (uint64_t)st.st_size, digest, 1234, "", TEST_UPDATE_URL);
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(!strcmp(update.delta_url, TEST_UPDATE_URL) && !update.delta_sha256[0], "one without a digest has none");
        /* The notes name the release it holds the changes since: only for that one. */
        CHECK(!strcmp(update.delta_from, PC5_VERSION) && pc5_update_small(&update, PC5_VERSION) &&
              !pc5_update_small(&update, "1.0.0"), "made from this PC5: %s", update.delta_from);
        update_from = "v1.0.0";
        release_json_with(other, sizeof(other), "v99.0.0", (uint64_t)st.st_size, digest, 1234, "", TEST_UPDATE_URL);
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(!strcmp(update.delta_from, "1.0.0") && !pc5_update_small(&update, PC5_VERSION) &&
              pc5_update_small(&update, "1.0.0"), "made from another: %s", update.delta_from);
        /* 1.9.7's release said it with the update zip's label instead. */
        update_from = NULL;
        update_label = "from 1.0.0";
        release_json_with(other, sizeof(other), "v99.0.0", (uint64_t)st.st_size, digest, 1234, "", TEST_UPDATE_URL);
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(!strcmp(update.delta_from, "1.0.0"), "a label as 1.9.7's release has it: %s", update.delta_from);
        update_label = "PPSA11018-update.zip";
        release_json_with(other, sizeof(other), "v99.0.0", (uint64_t)st.st_size, digest, 1234, "", TEST_UPDATE_URL);
        pc5_update_check(&config.http, PC5_VERSION, &update);
        CHECK(!update.delta_from[0] && !pc5_update_small(&update, PC5_VERSION), "neither says: %s", update.delta_from);
        update_label = NULL;
        update_from = PC5_VERSION;
        net.release = json;
    }

    /* PC5's folder: the one whose eboot is the running one's, and a PC5 title. */
    char other[PC5_PATH];
    CHECK(!pc5_upgrade_find(&config, found, sizeof(found), other, sizeof(other)) && !strcmp(found, folder),
          "PC5's folder: %s", found);
    /* A copy of PC5 named like the work folder, at the top of a drive: not PC5's folder, and
     * not PC5's work folder either (no marker), so nothing deletes it. */
    {
        char copy[PC5_PATH], command[4 * PC5_PATH];
        path(copy, sizeof(copy), "%s/pc5-update", usb0);
        snprintf(command, sizeof(command), "cp -r '%s' '%s'", folder, copy);
        run(command);
        CHECK(!pc5_upgrade_find(&config, found, sizeof(found), other, sizeof(other)) && !strcmp(found, folder),
              "a pc5-update folder isn't PC5's: %s", found);
        CHECK(!pc5_upgrade_tidy(&config, NULL, 0) && pc5_is_dir(copy), "and nothing deletes it");
        upgrade.config = config;
        pc5_upgrade_run(&upgrade);
        CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "work folder") && pc5_is_dir(copy),
              "nor the update: %s", upgrade.error);
        snprintf(command, sizeof(command), "rm -rf '%s'", copy);
        run(command);
        /* Two of them: PC5 doesn't guess. */
        path(copy, sizeof(copy), "%s/homebrew/PC5-backup", data);
        snprintf(command, sizeof(command), "mkdir -p '%s/homebrew' && cp -r '%s' '%s'", data, folder, copy);
        run(command);
        CHECK(pc5_upgrade_find(&config, found, sizeof(found), other, sizeof(other)) == -2 && !strcmp(found, copy) &&
              !strcmp(other, folder), "PC5 twice: %s %s", found, other);
        pc5_upgrade_run(&upgrade);
        CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "more than once"),
              "nothing updated: %s", upgrade.error);
        snprintf(command, sizeof(command), "rm -rf '%s'", copy);
        run(command);
    }

    /* What the zip holds, and only that. */
    path(unpacked, sizeof(unpacked), "%s/unpacked", base);
    {
        atomic_uint_fast64_t done = 0, total = 0;
        uint64_t expected = 300000;
        for (size_t i = 0; i < sizeof(new_files) / sizeof(new_files[0]); i++) expected += strlen(new_files[i][1]);
        Pc5Buf names = { 0 };
        CHECK(!pc5_unzip(zip, "PPSA11018/", unpacked, &done, &total, NULL, UINT64_MAX, &names, error, sizeof(error)) &&
              atomic_load(&done) == atomic_load(&total) && atomic_load(&total) == expected,
              "unzipped: %s %llu", error, (unsigned long long)atomic_load(&total));
        CHECK(pc5_buf_terminate(&names) == 0 && strstr((char *)names.data, "eboot.bin\t14\n") &&
              strstr((char *)names.data, "win/wine/lib/big.bin\t300000\n") && !strstr((char *)names.data, "PPSA11018"),
              "its names: %.80s", names.data ? (char *)names.data : "");
        pc5_buf_free(&names);
        CHECK(pc5_unzip(zip, "PPSA11018", unpacked, NULL, NULL, NULL, UINT64_MAX, NULL, error, sizeof(error)),
              "a prefix that isn't a folder");
        path(file, sizeof(file), "%s/eboot.bin", unpacked);
        CHECK(file_is(file, "PC5 NEW EBOOT\n"), "a file unzipped");
        path(file, sizeof(file), "%s/win/wine/lib/empty.txt", unpacked);
        CHECK(pc5_is_file(file) && file_is(file, ""), "an empty file");
        Pc5Buf big = { 0 };
        path(file, sizeof(file), "%s/win/wine/lib/big.bin", unpacked);
        int same = !pc5_read_file(file, &big, 1u << 20) && big.len == 300000;
        for (size_t i = 0; same && i < big.len; i++) same = big.data[i] == big_byte(i);
        CHECK(same, "a deflated file intact");
        pc5_buf_free(&big);
        struct stat mode;
        CHECK(!stat(file, &mode) && (mode.st_mode & 0777) == 0777, "made 0777: %o", (unsigned)(mode.st_mode & 0777));
        CHECK(pc5_unzip(zip, "PPSA11018/", unpacked, NULL, NULL, NULL, 1000, NULL, error, sizeof(error)) && strstr(error, "room"),
              "not without room: %s", error);
    }
    {
        char bad[PC5_PATH], escaped[PC5_PATH];
        path(bad, sizeof(bad), "%s/release/bad.zip", base);
        path(escaped, sizeof(escaped), "%s/evil.txt", base);
        make_release_zip(bad, "PPSA11018/../../evil.txt");
        CHECK(pc5_unzip(bad, "PPSA11018/", unpacked, NULL, NULL, NULL, UINT64_MAX, NULL, error, sizeof(error)) &&
              strstr(error, "won't unpack") && !pc5_exists(escaped), "a name leaving the folder: %s", error);
        make_release_zip(bad, "Other/x.txt");
        CHECK(pc5_unzip(bad, "PPSA11018/", unpacked, NULL, NULL, NULL, UINT64_MAX, NULL, error, sizeof(error)), "outside PPSA11018/");
        /* As Python's zipfile writes one (tools/make-app.py): folders listed, files stored and deflated. */
        char command[4 * PC5_PATH];
        snprintf(command, sizeof(command), "python3 -c \"import zipfile, sys\n"
                 "z = zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED, compresslevel=6)\n"
                 "z.writestr('PPSA11018/', '')\nz.writestr('PPSA11018/pc5/', '')\n"
                 "z.writestr(zipfile.ZipInfo('PPSA11018/stored.txt'), 'stored ' * 50)\n"
                 "z.writestr('PPSA11018/pc5/deflated.txt', 'deflated ' * 5000)\nz.close()\" '%s'", bad);
        run(command);
        char python[PC5_PATH];
        path(python, sizeof(python), "%s/python", base);
        CHECK(!pc5_unzip(bad, "PPSA11018/", python, NULL, NULL, NULL, UINT64_MAX, NULL, error, sizeof(error)), "Python's zip: %s", error);
        path(file, sizeof(file), "%s/pc5/deflated.txt", python);
        Pc5Buf text = { 0 };
        CHECK(!pc5_read_file(file, &text, 1u << 20) && text.len == 45000 && !memcmp(text.data, "deflated deflated", 17),
              "its deflated file");
        pc5_buf_free(&text);
        path(file, sizeof(file), "%s/stored.txt", python);
        CHECK(pc5_is_file(file), "its stored file");
        /* A damaged byte: the CRC-32 (or the deflate data) says so. */
        Pc5Buf copy = { 0 };
        pc5_read_file(zip, &copy, 64u << 20);
        copy.data[copy.len / 3] ^= 0x5a;
        pc5_write_file(bad, copy.data, copy.len);
        pc5_buf_free(&copy);
        CHECK(pc5_unzip(bad, "PPSA11018/", python, NULL, NULL, NULL, UINT64_MAX, NULL, error, sizeof(error)) &&
              (strstr(error, "damaged") || strstr(error, "can read")), "damaged: %s", error);
    }

    /* The update: downloaded, checked, unpacked, in place; the player's files at the top stay,
     * what the release's folders no longer have goes. */
    path(file, sizeof(file), "%s/pc5/stale.txt", folder);
    write_text(file, "from an older PC5");
    path(file, sizeof(file), "%s/win/wine/lib/stale-folder/x.dll", folder);
    write_text(file, "from an older PC5");
    path(file, sizeof(file), "%s/mystuff/keep.txt", folder);
    write_text(file, "mine too");
    path(file, sizeof(file), "%s/pc5/data", folder);
    write_text(file, "a file where the release has a folder");
    /* A folder at the top where the release has a file: the player's place, so PC5 stops
     * before anything moves. */
    path(file, sizeof(file), "%s/LICENSE", folder);
    unlink(file);
    path(file, sizeof(file), "%s/LICENSE/mine.txt", folder);
    write_text(file, "a player's file");
    upgrade.config = config;
    pc5_upgrade_run(&upgrade);
    path(found, sizeof(found), "%s/eboot.bin", folder);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "Move it") && !upgrade.partial &&
          file_is(found, "PC5 OLD EBOOT\n") && file_is(file, "a player's file"), "a folder in the way at the top: %s",
          upgrade.error);
    path(found, sizeof(found), "%s/pc5-update", usb0);
    CHECK(!pc5_exists(found), "and nothing kept");
    {
        char command[3 * PC5_PATH];
        snprintf(command, sizeof(command), "rm -rf '%s/LICENSE'", folder);
        run(command);
    }
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_DONE && !strcmp(upgrade.version, "99.0.0") &&
          !strcmp(upgrade.folder, folder), "updated: %d %s", atomic_load(&upgrade.step), upgrade.error);
    path(file, sizeof(file), "%s/eboot.bin", folder);
    CHECK(file_is(file, "PC5 NEW EBOOT\n"), "the new eboot in PC5's folder");
    path(file, sizeof(file), "%s/pc5/fonts.bin", folder);
    CHECK(file_is(file, "new fonts"), "the new pc5 folder");
    path(file, sizeof(file), "%s/notes.txt", folder);
    CHECK(file_is(file, "mine"), "a file of the player's stays");
    path(file, sizeof(file), "%s/old-only.txt", folder);
    CHECK(pc5_is_file(file), "a file the new version doesn't have stays");
    path(file, sizeof(file), "%s/win/wine/lib/big.bin", folder);
    CHECK(pc5_is_file(file), "folders in place");
    path(file, sizeof(file), "%s/pc5/stale.txt", folder);
    CHECK(!pc5_exists(file), "a file the release's pc5 folder no longer has is gone");
    path(file, sizeof(file), "%s/win/wine/lib/stale-folder", folder);
    CHECK(!pc5_exists(file), "and a folder deep in it");
    path(file, sizeof(file), "%s/mystuff/keep.txt", folder);
    CHECK(file_is(file, "mine too"), "a folder of the player's at the top stays");
    path(file, sizeof(file), "%s/sce_module", folder);
    CHECK(!pc5_exists(file), "nothing made that the release doesn't have");
    path(file, sizeof(file), "%s/pc5/data/a.bin", folder);
    CHECK(file_is(file, "a"), "a file in a folder's place moved away, and the folder's file kept");
    path(file, sizeof(file), "%s/pc5-update", usb0);
    CHECK(!pc5_exists(file), "the work folder deleted");
    path(file, sizeof(file), "%s/appmeta/PPSA11018/icon0.png", user);
    CHECK(file_is(file, "new icon"), "the console's copy of the icon");
    path(file, sizeof(file), "%s/appmeta/PPSA11018/param.json", user);
    CHECK(file_is(file, new_files[1][1]), "and of param.json");
    path(file, sizeof(file), "%s/app/PPSA11018/sce_sys/param.json", user);
    CHECK(file_is(file, new_files[1][1]), "the registered sce_sys");
    path(file, sizeof(file), "%s/app/PPSA11018/icon0.png", user);
    CHECK(file_is(file, "new icon"), "the registered icon");
    path(file, sizeof(file), "%s/homebrew/Other/eboot.bin", usb0);
    CHECK(file_is(file, "PC5 OLD EBOOT\n"), "another title's folder untouched");

    /* Its eboot isn't the running one's any more: no folder to update. */
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "folder wasn't found"),
          "no folder: %s", upgrade.error);

    /* Downloads that aren't right change nothing. */
    make_installed(app, folder);
    path(file, sizeof(file), "%s/eboot.bin", folder);
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size,
                 "0000000000000000000000000000000000000000000000000000000000000000");
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "checksum") &&
          file_is(file, "PC5 OLD EBOOT\n"), "a wrong checksum: %s", upgrade.error);
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size, "");
    net.corrupt = 1;
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && (strstr(upgrade.error, "damaged") || strstr(upgrade.error, "can read")) &&
          file_is(file, "PC5 OLD EBOOT\n"), "damaged on the way, no checksum listed: %s", upgrade.error);
    net.corrupt = 0;
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size + 1, digest);
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && file_is(file, "PC5 OLD EBOOT\n"), "the wrong size: %s",
          upgrade.error);
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size, digest);
    net.download_status = 404;
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "HTTP 404"), "not found: %s", upgrade.error);
    net.download_status = 0;
    release_json(json, sizeof(json), "v1.0.0", (uint64_t)st.st_size, digest);
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "newest"), "nothing newer: %s",
          upgrade.error);
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size, digest);
    path(found, sizeof(found), "%s/pc5-update", usb0);
    CHECK(!pc5_exists(found), "nothing left behind");

    /* Stopped while downloading, on the worker thread. */
    net.gate = 1;
    net.gate_bytes = 14000;
    net.at_gate = 0;
    CHECK(!pc5_upgrade_start(&upgrade, &config), "the worker started");
    for (int i = 0; i < 20000 && !net.at_gate; i++) usleep(1000);
    CHECK(net.at_gate && atomic_load(&upgrade.step) == PC5_UPGRADE_DOWNLOADING && atomic_load(&upgrade.done) == 14000 &&
          pc5_upgrade_busy(&upgrade), "downloading: %d %llu", atomic_load(&upgrade.step),
          (unsigned long long)atomic_load(&upgrade.done));
    pc5_upgrade_cancel(&upgrade);
    net.gate = 0;
    wait_upgrade(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_CANCELLED && file_is(file, "PC5 OLD EBOOT\n") && !pc5_exists(found),
          "stopped: %d %s", atomic_load(&upgrade.step), upgrade.error);

    /* The console stopped part way through putting files in place: the next start finishes it,
     * even when the drive comes back with another number (usb0 then, usb1 now). */
    {
        char work[PC5_PATH], usb1[PC5_PATH], moved[PC5_PATH], finished[32], command[4 * PC5_PATH], old_mark[48],
            new_mark[48], text[1024];
        path(work, sizeof(work), "%s/pc5-update", usb0);
        path(file, sizeof(file), "%s/pc5-update.txt", work);
        write_text(file, "PC5's update work folder.\n");
        path(file, sizeof(file), "%s/files.txt", work);
        snprintf(text, sizeof(text), "eboot.bin\t16\npc5/fonts.bin\t11\nLICENSE\t11\nsce_sys/param.json\t%zu\n"
                 "sce_sys/icon0.png\t10\n", strlen(new_files[1][1]));
        write_text(file, text);
        mark_of("PC5 OLD EBOOT\n", old_mark, sizeof(old_mark));
        mark_of("PC5 NEWER EBOOT\n", new_mark, sizeof(new_mark));
        snprintf(text, sizeof(text), "homebrew/PPSA11018\n98.0.0\n%s\n%s\n", old_mark, new_mark);
        path(file, sizeof(file), "%s/replacing.txt", work);
        write_text(file, text);
        path(file, sizeof(file), "%s/new/PPSA11018/eboot.bin", work);
        write_text(file, "PC5 NEWER EBOOT\n");
        path(file, sizeof(file), "%s/new/PPSA11018/sce_sys/icon0.png", work);
        write_text(file, "newer icon");
        /* fonts.bin, LICENSE and param.json were in place already; the eboot not yet. */
        path(file, sizeof(file), "%s/pc5/fonts.bin", folder);
        write_text(file, "newer fonts");
        /* A new update waits for it. */
        upgrade.config = config;
        atomic_store(&upgrade.cancel, 0);
        pc5_upgrade_run(&upgrade);
        path(file, sizeof(file), "%s/replacing.txt", work);
        CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && strstr(upgrade.error, "isn't finished") &&
              pc5_is_file(file), "an unfinished update isn't thrown away: %s", upgrade.error);
        path(usb1, sizeof(usb1), "%s/usb1", base);
        snprintf(command, sizeof(command), "mv '%s' '%s'", usb0, usb1);
        run(command);
        const char *later[] = { data, usb1, NULL };
        Pc5UpgradeConfig next = config;
        next.drives = later;
        CHECK(pc5_upgrade_tidy(&next, finished, sizeof(finished)) == 1 && !strcmp(finished, "98.0.0"),
              "finished as PC5 opens, the eboot last: %s", finished);
        path(moved, sizeof(moved), "%s/homebrew/PPSA11018/eboot.bin", usb1);
        CHECK(file_is(moved, "PC5 NEWER EBOOT\n"), "the new eboot put in place");
        path(moved, sizeof(moved), "%s/homebrew/PPSA11018/pc5/fonts.bin", usb1);
        CHECK(file_is(moved, "newer fonts"), "what was in place stays");
        path(moved, sizeof(moved), "%s/pc5-update", usb1);
        CHECK(!pc5_exists(moved), "then the work folder deleted");
        path(moved, sizeof(moved), "%s/appmeta/PPSA11018/icon0.png", user);
        CHECK(file_is(moved, "newer icon"), "and the console's copies brought up to date");
        /* A journal it can't finish: everything kept for the next try. */
        path(work, sizeof(work), "%s/pc5-update", usb1);
        path(file, sizeof(file), "%s/pc5-update.txt", work);
        write_text(file, "PC5's update work folder.\n");
        path(file, sizeof(file), "%s/files.txt", work);
        write_text(file, "eboot.bin\t21\nmissing.txt\t3\n");
        mark_of("PC5 NEWER EBOOT\n", old_mark, sizeof(old_mark));
        mark_of("PC5 EVEN NEWER EBOOT\n", new_mark, sizeof(new_mark));
        snprintf(text, sizeof(text), "homebrew/PPSA11018\n98.0.1\n%s\n%s\n", old_mark, new_mark);
        path(file, sizeof(file), "%s/replacing.txt", work);
        write_text(file, text);
        path(file, sizeof(file), "%s/new/PPSA11018/eboot.bin", work);
        write_text(file, "PC5 EVEN NEWER EBOOT\n");
        CHECK(!pc5_upgrade_tidy(&next, finished, sizeof(finished)) && pc5_is_file(file), "kept when it can't finish");
        path(moved, sizeof(moved), "%s/homebrew/PPSA11018/eboot.bin", usb1);
        CHECK(file_is(moved, "PC5 NEWER EBOOT\n"), "and the eboot not replaced before the rest");
        /* PC5 installed again meanwhile (its eboot neither the old nor the new): the update is dropped. */
        write_text(moved, "PC5 INSTALLED BY HAND\n");
        CHECK(!pc5_upgrade_tidy(&next, finished, sizeof(finished)) && !pc5_exists(work) &&
              file_is(moved, "PC5 INSTALLED BY HAND\n"), "a PC5 installed again isn't touched");
        /* What a finished update set aside (work-old-<n>, its marker in it) and a restart cut
         * short is deleted on a thread when PC5 starts; a folder without the marker stays. */
        {
            char aside[1024], stranger[1024], inner[1100];
            path(aside, sizeof(aside), "%s-old-3", work);
            path(inner, sizeof(inner), "%s/new/PPSA11018/big.bin", aside);
            write_text(inner, "left by an update\n");
            path(inner, sizeof(inner), "%s/pc5-update.txt", aside);
            write_text(inner, "PC5's update work folder.\n");
            path(stranger, sizeof(stranger), "%s-old-9/keep.txt", work);
            write_text(stranger, "not PC5's\n");
            CHECK(!pc5_upgrade_tidy(&next, finished, sizeof(finished)), "nothing to finish");
            for (int i = 0; i < 400 && pc5_exists(aside); i++) usleep(5000);
            CHECK(!pc5_exists(aside) && pc5_is_file(stranger), "set aside: deleted, and a stranger kept");
            path(stranger, sizeof(stranger), "%s-old-9", work);
            snprintf(command, sizeof(command), "rm -rf '%s'", stranger);
            run(command);
        }
        snprintf(command, sizeof(command), "mv '%s' '%s'", usb1, usb0);
        run(command);
    }
}

/* ---- updating with the update zip ------------------------------------------------------------- */

/* A release's files, and the list of them (pc5/manifest.txt) as tools/make-app.py writes it. */
typedef struct DeltaFile {
    const char *name, *text;
} DeltaFile;

static const DeltaFile old_release[] = {
    { "LICENSE", "licence v1" },
    { "eboot.bin", "PC5 OLD EBOOT\n" },
    { "pc5/fonts.bin", "the fonts" },
    { "pc5/stale.txt", "only in the old release" },
    { "sce_sys/param.json", "{\"titleId\":\"PPSA11018\",\"contentVersion\":\"01.009.000\"}" },
    { "win/wine/changed.dll", "old dll" },
    { "win/wine/same.dll", "the same dll" },
};
static const DeltaFile new_release[] = {
    { "LICENSE", "licence v2" },                       /* changed, the same size */
    { "eboot.bin", "PC5 DELTA EBOOT\n" },
    { "pc5/added.txt", "a new file" },
    { "pc5/fonts.bin", "the fonts" },
    { "sce_sys/param.json", "{\"titleId\":\"PPSA11018\",\"contentVersion\":\"01.009.000\"}" },
    { "win/wine/changed.dll", "a new dll" },
    { "win/wine/same.dll", "the same dll" },
};
/* What the update zip holds besides the list: what differs from the old release. */
static const char *const delta_names[] = { "LICENSE", "eboot.bin", "pc5/added.txt", "win/wine/changed.dll" };

static void text_sha256(const char *text, char *out)
{
    Pc5Sha256 sha;
    uint8_t digest[32];
    pc5_sha256_init(&sha);
    pc5_sha256_update(&sha, text, strlen(text));
    pc5_sha256_final(&sha, digest);
    hex(digest, out);
}

static void manifest_text(const DeltaFile *files, size_t count, char *out, size_t size)
{
    size_t at = (size_t)snprintf(out, size, "# PC5's files: name, size and SHA-256 of each.\n");
    for (size_t i = 0; i < count && at < size; i++) {
        char sha[65];
        text_sha256(files[i].text, sha);
        at += (size_t)snprintf(out + at, size - at, "%s\t%zu\t%s\n", files[i].name, strlen(files[i].text), sha);
    }
}

/* The new release's zip: every file (only: the update zip's, NULL for all), the list, and extra. */
static void make_delta_zip(const char *file, const char *const *only, size_t only_count, const char *changed_name,
                           const char *changed_text, const char *extra_name)
{
    Pc5Zip zip;
    char name[PC5_PATH], manifest[4096];
    CHECK(!pc5_zip_open(&zip, file), "a zip to update with");
    for (size_t i = 0; i < sizeof(new_release) / sizeof(new_release[0]); i++) {
        int take = !only;
        for (size_t j = 0; only && j < only_count; j++) take |= !strcmp(only[j], new_release[i].name);
        if (!take) continue;
        const char *text = changed_name && !strcmp(changed_name, new_release[i].name) ? changed_text : new_release[i].text;
        path(name, sizeof(name), "PPSA11018/%s", new_release[i].name);
        pc5_zip_add(&zip, name, text, strlen(text), 1792700000);
    }
    manifest_text(new_release, sizeof(new_release) / sizeof(new_release[0]), manifest, sizeof(manifest));
    pc5_zip_add(&zip, "PPSA11018/pc5/manifest.txt", manifest, strlen(manifest), 1792700000);
    if (extra_name) pc5_zip_add(&zip, extra_name, "extra", 5, 1792700000);
    CHECK(!pc5_zip_close(&zip), "the zip written");
}

/* Lines the updater logged, for what it says it did. */
static char delta_log[16384];
static char delta_trap[PC5_PATH];   /* set: the trash's place taken once the update zip is checked */
static void delta_note(void *context, const char *line)
{
    (void)context;
    size_t at = strlen(delta_log);
    snprintf(delta_log + at, sizeof(delta_log) - at, "%s\n", line);
    if (delta_trap[0] && strstr(line, "PC5 update the update zip holds")) write_text(delta_trap, "in the trash's way");
}

static ino_t inode_of(const char *file)
{
    struct stat st;
    return stat(file, &st) ? 0 : st.st_ino;
}

static void test_upgrade_delta(void)
{
    char base[PC5_PATH], app[PC5_PATH], data[PC5_PATH], usb0[PC5_PATH], folder[PC5_PATH], file[PC5_PATH],
        full[PC5_PATH], small[PC5_PATH], bad[PC5_PATH], full_digest[65], small_digest[65], json[4096],
        manifest[4096], command[3 * PC5_PATH];
    FakeNet net = { 0 };
    static Pc5Upgrade upgrade;
    struct stat full_st, small_st;
    const size_t delta_count = sizeof(delta_names) / sizeof(delta_names[0]);

    path(base, sizeof(base), "%s/delta", work);
    path(app, sizeof(app), "%s/app0", base);
    path(data, sizeof(data), "%s/data", base);
    path(usb0, sizeof(usb0), "%s/usb0", base);
    path(folder, sizeof(folder), "%s/homebrew/PPSA11018", usb0);
    path(full, sizeof(full), "%s/release/PPSA11018.zip", base);
    path(small, sizeof(small), "%s/release/PPSA11018-update.zip", base);
    path(bad, sizeof(bad), "%s/release/bad-update.zip", base);
    const char *drives[] = { data, usb0, NULL };
    Pc5UpgradeConfig config = { { &net, fake_get, fake_download, fake_get_authorized, NULL }, app, NULL, drives, NULL, delta_note, NULL };

    /* The running PC5 is the old release, with its list. */
    for (size_t i = 0; i < sizeof(old_release) / sizeof(old_release[0]); i++) {
        path(file, sizeof(file), "%s/%s", app, old_release[i].name);
        write_text(file, old_release[i].text);
    }
    manifest_text(old_release, sizeof(old_release) / sizeof(old_release[0]), manifest, sizeof(manifest));
    path(file, sizeof(file), "%s/pc5/manifest.txt", app);
    write_text(file, manifest);
    pc5_mkdirs(data);
    path(file, sizeof(file), "%s/release", base);
    pc5_mkdirs(file);
    make_delta_zip(full, NULL, 0, NULL, NULL, NULL);
    make_delta_zip(small, delta_names, delta_count, NULL, NULL, NULL);
    file_sha256(full, full_digest);
    file_sha256(small, small_digest);
    stat(full, &full_st);
    stat(small, &small_st);
    release_json_with(json, sizeof(json), "v99.0.0", (uint64_t)full_st.st_size, full_digest, (uint64_t)small_st.st_size,
                      small_digest, TEST_UPDATE_URL);
    net.release = json;
    pc5_copy(net.zip, sizeof(net.zip), full);
    pc5_copy(net.update_zip, sizeof(net.update_zip), small);
    upgrade.config = config;

    /* The update zip and the files on the console make the new release: only it is downloaded. */
    make_installed(app, folder);
    char same[PC5_PATH], fonts[PC5_PATH];
    path(same, sizeof(same), "%s/win/wine/same.dll", folder);
    path(fonts, sizeof(fonts), "%s/pc5/fonts.bin", folder);
    ino_t same_inode = inode_of(same), fonts_inode = inode_of(fonts);
    path(file, sizeof(file), "%s/mystuff/keep.txt", folder);
    write_text(file, "mine too");
    delta_log[0] = 0;
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_DONE && net.update_downloads == 1 && net.zip_downloads == 0,
          "updated from the update zip alone: %d %s (%d %d)", atomic_load(&upgrade.step), upgrade.error,
          net.update_downloads, net.zip_downloads);
    CHECK(strstr(delta_log, "PC5 update using PPSA11018-update.zip size=") && !strstr(delta_log, "using PPSA11018.zip"),
          "the log names the zip used: %s", delta_log);
    {
        /* Only the folders it changed are flushed, not every one of the release's. */
        const char *at = strstr(delta_log, "flushed=");
        unsigned flushed = 0, of = 0;
        CHECK(at && sscanf(at, "flushed=%u of %u", &flushed, &of) == 2 && flushed < of,
              "only the folders it changed flushed: %s", at ? at : delta_log);
    }
    for (size_t i = 0; i < sizeof(new_release) / sizeof(new_release[0]); i++) {
        path(file, sizeof(file), "%s/%s", folder, new_release[i].name);
        CHECK(file_is(file, new_release[i].text), "the new release's %s in place", new_release[i].name);
    }
    CHECK(inode_of(same) == same_inode && inode_of(fonts) == fonts_inode, "the unchanged files untouched");
    manifest_text(new_release, sizeof(new_release) / sizeof(new_release[0]), manifest, sizeof(manifest));
    path(file, sizeof(file), "%s/pc5/manifest.txt", folder);
    CHECK(file_is(file, manifest), "the new list in place");
    path(file, sizeof(file), "%s/pc5/stale.txt", folder);
    CHECK(!pc5_exists(file), "a file the new release doesn't have is gone");
    path(file, sizeof(file), "%s/notes.txt", folder);
    CHECK(file_is(file, "mine"), "the player's file at the top stays");
    path(file, sizeof(file), "%s/mystuff/keep.txt", folder);
    CHECK(file_is(file, "mine too"), "and the player's folder");
    path(file, sizeof(file), "%s/pc5-update", usb0);
    CHECK(!pc5_exists(file), "the work folder deleted");

    /* Each way the update zip can't be used: the whole app instead, which updates as before. */
    for (int kind = 0; kind < 5; kind++) {
        static const char *const what[] = { "no installed list", "an installed file of another size",
                                            "the lists differ for a file the update zip hasn't",
                                            "a file in the update zip that isn't the list's",
                                            "a file in the update zip the list doesn't have" };
        make_installed(app, folder);
        pc5_copy(net.update_zip, sizeof(net.update_zip), small);
        if (kind == 0) {
            path(file, sizeof(file), "%s/pc5/manifest.txt", folder);
            unlink(file);
        } else if (kind == 1) {
            write_text(same, "the same dll, longer");
        } else if (kind == 2) {
            /* the console's list says same.dll is other bytes than the new release's */
            Pc5Buf text = { 0 };
            char sha[65], *at;
            path(file, sizeof(file), "%s/pc5/manifest.txt", folder);
            pc5_read_file(file, &text, 1u << 20);
            text_sha256("the same dll", sha);
            if ((at = strstr((char *)text.data, sha))) memset(at, '0', 64);
            pc5_write_file(file, text.data, text.len);
            pc5_buf_free(&text);
        } else {
            if (kind == 3) make_delta_zip(bad, delta_names, delta_count, "LICENSE", "licence v3", NULL);
            else make_delta_zip(bad, delta_names, delta_count, NULL, NULL, "PPSA11018/pc5/extra.txt");
            struct stat bad_st;
            char bad_digest[65];
            stat(bad, &bad_st);
            file_sha256(bad, bad_digest);
            release_json_with(json, sizeof(json), "v99.0.0", (uint64_t)full_st.st_size, full_digest,
                              (uint64_t)bad_st.st_size, bad_digest, TEST_UPDATE_URL);
            pc5_copy(net.update_zip, sizeof(net.update_zip), bad);
        }
        net.zip_downloads = net.update_downloads = 0;
        delta_log[0] = 0;
        pc5_upgrade_run(&upgrade);
        path(file, sizeof(file), "%s/eboot.bin", folder);
        CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_DONE && file_is(file, "PC5 DELTA EBOOT\n") &&
              net.zip_downloads == 1 && net.update_downloads == (kind == 0 ? 0 : 1),
              "%s: the whole app: %d %s (%d %d)", what[kind], atomic_load(&upgrade.step), upgrade.error,
              net.update_downloads, net.zip_downloads);
        CHECK(file_is(same, "the same dll") && file_is(fonts, "the fonts"), "%s: every file the new one's", what[kind]);
        path(file, sizeof(file), "%s/pc5/manifest.txt", folder);
        CHECK(file_is(file, manifest), "%s: the new list", what[kind]);
        CHECK(strstr(delta_log, "PC5 update using PPSA11018.zip size=") &&
              (kind == 0 || strstr(delta_log, "can't use the update zip")), "%s: said why: %s", what[kind], delta_log);
        release_json_with(json, sizeof(json), "v99.0.0", (uint64_t)full_st.st_size, full_digest,
                          (uint64_t)small_st.st_size, small_digest, TEST_UPDATE_URL);
    }
    pc5_copy(net.update_zip, sizeof(net.update_zip), small);

    /* More than one release behind (the update zip holds the changes since another): the
     * whole app at once, the update zip not downloaded. */
    make_installed(app, folder);
    update_from = "1.0.0";
    release_json_with(json, sizeof(json), "v99.0.0", (uint64_t)full_st.st_size, full_digest,
                      (uint64_t)small_st.st_size, small_digest, TEST_UPDATE_URL);
    net.zip_downloads = net.update_downloads = 0;
    delta_log[0] = 0;
    pc5_upgrade_run(&upgrade);
    path(file, sizeof(file), "%s/eboot.bin", folder);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_DONE && file_is(file, "PC5 DELTA EBOOT\n") &&
              net.zip_downloads == 1 && net.update_downloads == 0 && strstr(delta_log, "the changes since 1.0.0"),
          "more than one release behind: the whole app only: %d %s (%d %d) %s", atomic_load(&upgrade.step), upgrade.error,
          net.update_downloads, net.zip_downloads, delta_log);
    update_from = PC5_VERSION;
    release_json_with(json, sizeof(json), "v99.0.0", (uint64_t)full_st.st_size, full_digest,
                      (uint64_t)small_st.st_size, small_digest, TEST_UPDATE_URL);

    /* A download of the update zip that fails only falls back. */
    make_installed(app, folder);
    net.zip_downloads = net.update_downloads = 0;
    net.update_zip[0] = 0;   /* GitHub answers 404 */
    pc5_upgrade_run(&upgrade);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_DONE && net.zip_downloads == 1 && net.update_downloads == 1,
          "the update zip not found: the whole app: %s", upgrade.error);
    pc5_copy(net.update_zip, sizeof(net.update_zip), small);

    /* Stopped while the update zip downloads: stopped, not the whole app. */
    make_installed(app, folder);
    net.zip_downloads = net.update_downloads = 0;
    net.gate = 1;
    net.gate_bytes = 100;
    net.at_gate = 0;
    CHECK(!pc5_upgrade_start(&upgrade, &config), "the worker started");
    for (int i = 0; i < 20000 && !net.at_gate; i++) usleep(1000);
    pc5_upgrade_cancel(&upgrade);
    net.gate = 0;
    wait_upgrade(&upgrade);
    path(file, sizeof(file), "%s/eboot.bin", folder);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_CANCELLED && net.zip_downloads == 0 && file_is(file, "PC5 OLD EBOOT\n"),
          "stopped while the update zip downloads: %d %s", atomic_load(&upgrade.step), upgrade.error);
    net.gate_bytes = 0;

    /* The console stopped while files from the update zip were being put in place (here: the
     * trash's place taken once the zip is checked, so a file in a new file's way can't go):
     * the next start finishes it, the unchanged files counted as in place. */
    make_installed(app, folder);
    upgrade.config = config;
    atomic_store(&upgrade.cancel, 0);
    snprintf(command, sizeof(command), "rm -f '%s/win/wine/changed.dll' && mkdir -p '%s/win/wine/changed.dll/sub'", folder,
             folder);
    run(command);
    path(delta_trap, sizeof(delta_trap), "%s/pc5-update/old", usb0);
    pc5_upgrade_run(&upgrade);
    delta_trap[0] = 0;
    path(file, sizeof(file), "%s/eboot.bin", folder);
    char journal[PC5_PATH], licence[PC5_PATH], finished[32];
    path(journal, sizeof(journal), "%s/pc5-update/replacing.txt", usb0);
    path(licence, sizeof(licence), "%s/LICENSE", folder);
    CHECK(atomic_load(&upgrade.step) == PC5_UPGRADE_FAILED && upgrade.partial && pc5_is_file(journal) &&
          file_is(file, "PC5 OLD EBOOT\n") && file_is(licence, "licence v2"),
          "stopped part way: %d %s", atomic_load(&upgrade.step), upgrade.error);
    path(file, sizeof(file), "%s/pc5-update/old", usb0);
    unlink(file);
    CHECK(pc5_upgrade_tidy(&config, finished, sizeof(finished)) == 1 && !strcmp(finished, "99.0.0"),
          "finished as PC5 opens: %s", finished);
    for (size_t i = 0; i < sizeof(new_release) / sizeof(new_release[0]); i++) {
        path(file, sizeof(file), "%s/%s", folder, new_release[i].name);
        CHECK(file_is(file, new_release[i].text), "then the new release's %s in place", new_release[i].name);
    }
    path(file, sizeof(file), "%s/pc5/manifest.txt", folder);
    CHECK(file_is(file, manifest), "and its list");
    path(file, sizeof(file), "%s/pc5/stale.txt", folder);
    CHECK(!pc5_exists(file), "and the stale file gone");
    path(file, sizeof(file), "%s/pc5-update", usb0);
    CHECK(!pc5_exists(file), "and the work folder");
}

static void test_sound(void)
{
    uint8_t wav[44 + 8];
    Pc5Sound sound;
    const int16_t samples[4] = { 1000, -1000, 32767, -32768 };
    memcpy(wav, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\x80\xbb\0\0\0\x77\x01\0\x02\0\x10\0data\x08\0\0\0", 44);
    memcpy(wav + 44, samples, 8);
    CHECK(!pc5_sound_from_wav(wav, sizeof(wav), &sound) && sound.frames == 4 && sound.samples[2] == 32767 &&
          sound.samples[3] == -32768, "a mono WAV: %zu", sound.frames);
    pc5_sound_free(&sound);
    wav[22] = 2;   /* stereo: two frames, mixed */
    CHECK(!pc5_sound_from_wav(wav, sizeof(wav), &sound) && sound.frames == 2 && sound.samples[0] == 0 &&
          sound.samples[1] == 0, "a stereo WAV, mixed to one: %d %d", sound.frames ? sound.samples[0] : -1,
          sound.frames > 1 ? sound.samples[1] : -1);
    pc5_sound_free(&sound);
    wav[22] = 1;
    wav[24] = 0xc0;   /* 24000 Hz: each sample twice, in between halfway */
    wav[25] = 0x5d;
    CHECK(!pc5_sound_from_wav(wav, sizeof(wav), &sound) && sound.frames == 8 && sound.samples[0] == 1000 &&
          sound.samples[1] == 0 && sound.samples[2] == -1000, "made 48 kHz: %zu %d %d %d", sound.frames,
          sound.frames ? sound.samples[0] : 0, sound.frames > 1 ? sound.samples[1] : 0, sound.frames > 2 ? sound.samples[2] : 0);
    pc5_sound_free(&sound);
    wav[24] = 0x80;   /* 48000 again */
    wav[25] = 0xbb;
    wav[34] = 24;     /* 24-bit: the first frame's bytes e8 03 18, its top 16 bits 0x1803 */
    CHECK(!pc5_sound_from_wav(wav, sizeof(wav), &sound) && sound.frames == 2 && sound.samples[0] == 0x1803,
          "24-bit: %d", sound.frames ? sound.samples[0] : 0);
    pc5_sound_free(&sound);
    {
        /* 32-bit float, one frame of 0.5 */
        uint8_t f[44 + 4];
        float half = 0.5f;
        memcpy(f, wav, 44);
        f[20] = 3;
        f[34] = 32;
        f[40] = 4;
        memcpy(f + 44, &half, 4);
        CHECK(!pc5_sound_from_wav(f, sizeof(f), &sound) && sound.frames == 1 && sound.samples[0] == 16383, "float: %d",
              sound.frames ? sound.samples[0] : 0);
        pc5_sound_free(&sound);
    }
    wav[34] = 12;
    CHECK(pc5_sound_from_wav(wav, sizeof(wav), &sound) && !sound.samples, "12-bit isn't read");
    CHECK(pc5_sound_from_wav((const uint8_t *)"RIFF", 4, &sound), "not a WAV");
    /* The sounds to choose from, and their files: the player's of a name first. */
    {
        char app[PC5_PATH], own[PC5_PATH], file[PC5_PATH];
        Pc5SoundList list;
        path(app, sizeof(app), "%s/sounds-app", work);
        path(own, sizeof(own), "%s/sounds-root", work);
        path(file, sizeof(file), "%s/pc5/sounds/PC5.wav", app);
        write_text(file, "app");
        path(file, sizeof(file), "%s/pc5/sounds/Retro Beep.WAV", app);
        write_text(file, "app");
        path(file, sizeof(file), "%s/sounds/pc5.wav", own);
        write_text(file, "own");
        path(file, sizeof(file), "%s/sounds/Mine.wav", own);
        write_text(file, "own");
        path(file, sizeof(file), "%s/sounds/notes.txt", own);
        write_text(file, "not a sound");
        pc5_sound_list(app, own, &list);
        CHECK(list.count == 3 && !strcmp(list.name[0], "Mine") && !strcmp(list.name[1], "PC5") &&
              !strcmp(list.name[2], "Retro Beep"), "the list: %d %s", list.count, list.count ? list.name[0] : "");
        CHECK(!pc5_sound_path(app, own, "PC5", file, sizeof(file)) && file_is(file, "own"), "the player's of a name first");
        CHECK(!pc5_sound_path(app, own, "retro beep", file, sizeof(file)) && file_is(file, "app"), "any case");
        CHECK(pc5_sound_path(app, own, "Gone", file, sizeof(file)) && pc5_sound_path(app, own, "../x", file, sizeof(file)),
              "none of that name");
    }
    /* The app's own, each read, the default among them. */
    static const char *const own[] = { "Beeper - Push", "Cha-Ching", "System Activated", "cheap chinese speaker", "fahh",
                                       "funny message tone", "rizz" };
    for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
        char file[PC5_PATH];
        Pc5Buf data = { 0 };
        path(file, sizeof(file), "%s/../../art/sounds/%s.wav", fixtures, own[i]);
        CHECK(!pc5_read_file(file, &data, 64u << 20) && !pc5_sound_from_wav(data.data, data.len, &sound) &&
              sound.frames > 4800 && sound.frames <= 48000 * PC5_SOUND_SECONDS, "art/sounds/%s.wav: %zu frames", own[i],
              sound.frames);
        pc5_sound_free(&sound);
        pc5_buf_free(&data);
    }
    CHECK(!strcmp(PC5_SOUND_DEFAULT, "cheap chinese speaker"), "the default is one of them");
}


/* ---- the games' backgrounds --------------------------------------------------------------------- */

static void test_backgrounds(void)
{
    char base[PC5_PATH], file[PC5_PATH], own[PC5_PATH];
    FakeNet net = { 0 };
    Pc5Http http = { &net, fake_get, NULL, fake_get_authorized, NULL };
    Pc5Image picture = { 0 }, background = { 0 };
    static Pc5Backgrounds b;
    uint32_t tint;

    /* A wide picture made 16:9, filling it. */
    CHECK(!pc5_image_new(&picture, 3840, 1240), "a hero picture");
    for (int i = 0; i < 3840 * 1240; i++) picture.px[i] = 0xff204060u;
    CHECK(!pc5_background_compose(&picture, &background) && background.w == PC5_BACKGROUND_WIDTH &&
          background.h == PC5_BACKGROUND_HEIGHT && background.px[0] == 0xff204060u, "16:9 at 960x540");
    pc5_image_free(&picture);
    pc5_image_free(&background);
    /* Steam's hero, by its plain name or (here) the asset list's; GOG's background. */
    CHECK(!pc5_background_fetch(NULL, 901001, &http, &background) && background.w == 960, "Steam's hero from the asset list");
    pc5_image_free(&background);
    CHECK(!pc5_background_fetch("https://images.gog-statics.com/x.jpg", 0, &http, &background), "GOG's background");
    pc5_image_free(&background);
    CHECK(pc5_background_fetch("https://example.com/none.jpg", 0, &http, &background), "none there");
    {
        Pc5CoverSearch search;
        Pc5CoverHint hint = { 0 };
        pc5_copy(hint.folder, sizeof(hint.folder), "Neon Drift");
        pc5_cover_search_start(&search, &hint);
        while (pc5_cover_search_step(&search, &http)) {
        }
        int steam = 0;
        for (int i = 0; i < search.count; i++)
            if (!strcmp(search.choices[i].source, "Steam") && strstr(search.choices[i].background, "/library_hero.jpg")) steam = 1;
        CHECK(steam, "a Steam choice comes with its hero");
    }

    /* The worker: three games, one with the player's own picture, one found on Steam, one nowhere. */
    path(base, sizeof(base), "%s/backgrounds-root", work);
    Pc5BackgroundGame *games = pc5_alloc(sizeof(*games) * 3);
    const char *const titles[3] = { "Own Picture", "Neon Drift", "Zzzq Nothing" };
    for (int i = 0; i < 3; i++) {
        snprintf(games[i].id, sizeof(games[i].id), "game%d", i);
        snprintf(games[i].prefix, sizeof(games[i].prefix), "game%d", i);
        pc5_copy(games[i].title, sizeof(games[i].title), titles[i]);
        pc5_copy(games[i].hint.folder, sizeof(games[i].hint.folder), titles[i]);
        path(file, sizeof(file), "%s/prefixes/game%d/system.reg", base, i);
        write_text(file, "registry");
    }
    path(own, sizeof(own), "%s/backgrounds/own picture.png", base);
    {
        char dir[PC5_PATH];
        path(dir, sizeof(dir), "%s/backgrounds", base);
        pc5_mkdirs(dir);
        write_png(own, 64, 36, 0xff11aa33u);
    }
    CHECK(pc5_background_needed(base, &games[0]) && pc5_background_needed(base, &games[1]), "all need one");
    memset(&b, 0, sizeof(b));
    pc5_copy(b.root, sizeof(b.root), base);
    b.http = http;
    b.games = games;
    b.count = 3;
    pc5_backgrounds_run(&b);
    path(file, sizeof(file), "%s/prefixes/game0/pc5/background.bin", base);
    CHECK(!pc5_cover_load(file, &background, &tint) && background.w == 960 && background.px[0] == 0xff11aa33u,
          "the player's own picture");
    pc5_image_free(&background);
    path(file, sizeof(file), "%s/prefixes/game1/pc5/background.bin", base);
    CHECK(!pc5_cover_load(file, &background, &tint) && background.w == 960, "found on Steam");
    pc5_image_free(&background);
    path(file, sizeof(file), "%s/prefixes/game2/pc5/background-none.txt", base);
    CHECK(pc5_is_file(file) && !pc5_background_needed(base, &games[2]), "none anywhere: not asked again");
    CHECK(atomic_load(&b.generation) == 2, "two saved: %u", atomic_load(&b.generation));
    CHECK(!pc5_background_needed(base, &games[0]) && !pc5_background_needed(base, &games[1]), "done");
    /* A picture of the player's for the game with none: used at the next look. */
    path(own, sizeof(own), "%s/backgrounds/game2.jpg", base);
    write_png(own, 32, 18, 0xff3344ffu);   /* a PNG named .jpg: read for what it is */
    CHECK(pc5_background_needed(base, &games[2]), "the player's picture is looked at");
    /* Every source turned off: nothing asked and no note (looked for again once one is on). */
    {
        Pc5Backgrounds quiet;
        Pc5BackgroundGame *off = pc5_alloc(sizeof(*off));
        pc5_copy(off->id, sizeof(off->id), "game9");
        pc5_copy(off->prefix, sizeof(off->prefix), "game9");
        pc5_copy(off->title, sizeof(off->title), "Neon Drift");
        pc5_copy(off->hint.folder, sizeof(off->hint.folder), "Neon Drift");
        off->hint.off = (1u << PC5_PICTURE_SOURCES) - 1;
        path(file, sizeof(file), "%s/prefixes/game9/system.reg", base);
        write_text(file, "registry");
        memset(&quiet, 0, sizeof(quiet));
        pc5_copy(quiet.root, sizeof(quiet.root), base);
        quiet.http = http;
        quiet.games = off;
        quiet.count = 1;
        int asked = net.requests;
        pc5_backgrounds_run(&quiet);
        path(file, sizeof(file), "%s/prefixes/game9/pc5/background-none.txt", base);
        CHECK(net.requests == asked && !pc5_exists(file) && pc5_background_needed(base, off), "all off: nothing asked, no note");
        pc5_free(off);
    }
    /* On a thread, as the screens start it. */
    CHECK(!pc5_backgrounds_start(&b, games, 3), "the worker started");
    pc5_backgrounds_end(&b, 0);
    path(file, sizeof(file), "%s/prefixes/game2/pc5/background.bin", base);
    CHECK(!pc5_cover_load(file, &background, &tint) && background.px[0] == 0xff3344ffu, "and used");
    pc5_image_free(&background);
    path(file, sizeof(file), "%s/prefixes/game2/pc5/background-none.txt", base);
    CHECK(!pc5_exists(file), "its none note gone");
    /* None chosen in Appearance after the player's picture: it stays none. (The games went with
     * the worker: game2 again.) */
    {
        char saved[PC5_PATH];
        struct timespec old[2] = { { 1700000000, 0 }, { 1700000000, 0 } };
        Pc5BackgroundGame again = { 0 };
        pc5_copy(again.id, sizeof(again.id), "game2");
        pc5_copy(again.prefix, sizeof(again.prefix), "game2");
        path(saved, sizeof(saved), "%s/prefixes/game2/pc5/background.bin", base);
        unlink(saved);
        write_text(file, "none\n");
        CHECK(!utimensat(AT_FDCWD, own, old, 0) && !pc5_background_needed(base, &again), "None chosen: kept");
        write_png(own, 32, 18, 0xff3344ffu);   /* a newer picture of the player's: used again */
        CHECK(pc5_background_needed(base, &again), "a newer picture: looked at");
        unlink(own);
    }
    /* A game whose Windows went (uninstalled while the worker looked): nothing made for it. */
    {
        Pc5BackgroundGame *gone = pc5_alloc(sizeof(*gone));   /* games went with the worker */
        pc5_copy(gone->title, sizeof(gone->title), "Neon Drift");
        pc5_copy(gone->hint.folder, sizeof(gone->hint.folder), "Neon Drift");
        snprintf(gone->prefix, sizeof(gone->prefix), "gone");
        snprintf(gone->id, sizeof(gone->id), "gone");
        memset(&b, 0, sizeof(b));
        pc5_copy(b.root, sizeof(b.root), base);
        b.http = http;
        b.games = gone;
        b.count = 1;
        pc5_backgrounds_run(&b);
        pc5_free(gone);
        path(file, sizeof(file), "%s/prefixes/gone", base);
        CHECK(!pc5_exists(file) && atomic_load(&b.generation) == 0, "no folder made for a game that is gone");
    }
    /* Steam has the game's cover but no background: SteamGridDB's, with a key; without one, none
     * yet (looked for again, as Steam's could be fetched another time). */
    for (int keyed = 1; keyed >= 0; keyed--) {
        Pc5BackgroundGame *one = pc5_alloc(sizeof(*one));
        memset(one, 0, sizeof(*one));
        pc5_copy(one->title, sizeof(one->title), "Neon Drift");
        pc5_copy(one->hint.folder, sizeof(one->hint.folder), "Neon Drift");
        if (keyed) pc5_copy(one->hint.steamgriddb_key, sizeof(one->hint.steamgriddb_key), TEST_GRIDDB_KEY);
        snprintf(one->prefix, sizeof(one->prefix), "griddb%d", keyed);
        snprintf(one->id, sizeof(one->id), "griddb%d", keyed);
        path(file, sizeof(file), "%s/prefixes/griddb%d/system.reg", base, keyed);
        write_text(file, "registry");
        memset(&b, 0, sizeof(b));
        pc5_copy(b.root, sizeof(b.root), base);
        net.no_steam_heroes = 1;
        b.http = http;
        b.games = one;
        b.count = 1;
        pc5_backgrounds_run(&b);
        net.no_steam_heroes = 0;
        pc5_free(one);
        path(file, sizeof(file), "%s/prefixes/griddb%d/pc5/background.bin", base, keyed);
        if (keyed) {
            CHECK(!pc5_cover_load(file, &background, &tint) && background.w == 960 && strstr(net.last, "cdn2.steamgriddb.com/hero/"),
                  "SteamGridDB's background for a game Steam has none for: %s", net.last);
            pc5_image_free(&background);
        } else {
            CHECK(!pc5_exists(file), "none without a key");
        }
    }
}

/* The library with the chosen game's background behind it. */
static void test_background_screen(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, NULL, fake_notify, fake_time, 0,
                             NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Library library;
    Pc5Image red = { 0 };
    char file[PC5_PATH];

    pc5_library_load(root, &library);
    CHECK(library.count > 0, "a game for a background");
    if (!library.count || !canvas.px) { pc5_free(canvas.px); return; }
    pc5_image_new(&red, PC5_BACKGROUND_WIDTH, PC5_BACKGROUND_HEIGHT);
    for (int i = 0; i < red.w * red.h; i++) red.px[i] = 0xffcc2222u;
    pc5_background_path(root, library.games[0].prefix, file, sizeof(file));
    pc5_cover_save(file, &red, 0);
    pc5_image_free(&red);
    {
        Pc5UpdateMemory memory;
        memset(&memory, 0, sizeof(memory));
        memory.checked = 1792700000;   /* no update check now */
        pc5_update_save(root, &memory);
    }
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    for (int i = 0; i < 12; i++) press(ui, PC5_KEY_LEFT, &canvas);   /* the first game */
    frames(ui, 0, 0, 60, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "library-background");
    uint32_t p = canvas.px[300 * 1920 + 1500];   /* right of the game's name, above the covers */
    int r = (int)(p >> 16 & 255), g = (int)(p >> 8 & 255);
    CHECK(r > 50 && r > g + 30, "the background behind the library: %08x", p);
    pc5_ui_destroy(ui);
    unlink(file);
    pc5_free(canvas.px);
}

/* PC5 on an ultrawide output (pc5_ui_side): its sides are drawn, the Library tab has more
 * covers in a row, and back on 16:9 every pixel is as it was. */
static void test_ultrawide_screen(const char *fonts)
{
    enum { SIDE = PC5_UI_SIDE_ULTRAWIDE, WIDE = 1920 + 2 * SIDE };
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, NULL, fake_notify, fake_time, 0,
                             NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    uint32_t *px = pc5_alloc((size_t)WIDE * 1080 * 4), *before = pc5_alloc(1920u * 1080u * 4u);
    Pc5Canvas canvas = { px, 1920, 1080, 1920, 0, 0, 0 }, wide = { px + SIDE, 1920, 1080, WIDE, 0, 0, SIDE };
    Pc5UpdateMemory memory;

    memset(&memory, 0, sizeof(memory));
    memory.checked = 1792700000;   /* no update check now */
    pc5_update_save(root, &memory);
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    CHECK(px && before && ui, "memory for an ultrawide screen");
    if (!px || !before || !ui) return;
    until_screen(ui, "library", &canvas);
    for (int i = 0; i < 12; i++) press(ui, PC5_KEY_LEFT, &canvas);
    frames(ui, 0, 0, 90, &canvas);
    pc5_ui_draw(ui, &canvas);
    memcpy(before, px, 1920u * 1080u * 4u);

    pc5_ui_side(ui, SIDE);
    CHECK(pc5_ui_update(ui, &(Pc5Input){ 0, 0 }, clock_ms += 16), "drawn again as the output changes");
    frames(ui, 0, 0, 90, &wide);
    memset(px, 0, (size_t)WIDE * 1080 * 4);
    pc5_ui_draw(ui, &wide);
    size_t empty = 0, bright_left = 0, bright_right = 0;
    for (size_t i = 0; i < (size_t)WIDE * 1080; i++) empty += px[i] >> 24 != 255;
    CHECK(!empty, "every pixel of the ultrawide screen drawn: %zu not", empty);
    for (int y = 40; y < 100; y++)
        for (int x = 0; x < SIDE; x++) {
            bright_left += (px[(size_t)y * WIDE + (size_t)x] & 255) > 200;
            bright_right += (px[(size_t)y * WIDE + (size_t)(WIDE - 1 - x)] & 255) > 200;
        }
    CHECK(bright_left > 100 && bright_right > 100, "the tabs and the clock at the screen's edges: %zu %zu", bright_left, bright_right);
    /* Below the covers on the left there is only the background, at its darkest. */
    size_t specks = 0;
    for (int y = 960; y < 1070; y++)
        for (int x = 0; x < 600; x++) {
            uint32_t p = px[(size_t)y * WIDE + (size_t)x];
            specks += (p & 255) > 90 || (p >> 8 & 255) > 90 || (p >> 16 & 255) > 90;
        }
    CHECK(!specks, "the background is whole on the ultrawide screen's left: %zu specks", specks);
    save_shot(&(Pc5Canvas){ px, WIDE, 1080, WIDE, 0, 0, 0 }, "ultrawide-home");

    /* A canvas without the sides (a frame before the output is followed) is safe. */
    pc5_ui_draw(ui, &canvas);
    pc5_ui_side(ui, SIDE);      /* the same again: nothing */
    pc5_ui_side(ui, 0);
    frames(ui, 0, 0, 90, &canvas);
    pc5_ui_draw(ui, &canvas);
    CHECK(!memcmp(before, px, 1920u * 1080u * 4u), "on a 16:9 output again, the same picture as before");

    /* The Library tab, a row further down: seven covers on 16:9, nine on an ultrawide screen. */
    pc5_ui_side(ui, SIDE);
    press(ui, PC5_KEY_R1, &wide);
    for (int i = 0; i < 3; i++) { press(ui, PC5_KEY_DOWN, &wide); press(ui, PC5_KEY_RIGHT, &wide); }
    frames(ui, 0, 0, 60, &wide);
    pc5_ui_draw(ui, &wide);
    save_shot(&(Pc5Canvas){ px, WIDE, 1080, WIDE, 0, 0, 0 }, "ultrawide-library");
    press(ui, PC5_KEY_L1, &wide);
    press(ui, PC5_KEY_TRIANGLE, &wide);
    frames(ui, 0, 0, 60, &wide);
    pc5_ui_draw(ui, &wide);
    save_shot(&(Pc5Canvas){ px, WIDE, 1080, WIDE, 0, 0, 0 }, "ultrawide-game-menu");
    pc5_ui_destroy(ui);
    pc5_free(before);
    pc5_free(px);
}

/* The names in a zip's directory, one per line (its central directory, read as unzip does). */
/* One file's text in a zip PC5 wrote (stored or deflated), into out (0-terminated): 0, or -1. */
static int zip_text(const char *file, const char *wanted, char *out, size_t size)
{
    Pc5Buf zip = { 0 };
    int status = -1;
    out[0] = 0;
    if (pc5_read_file(file, &zip, 64u << 20) || zip.len < 22) { pc5_buf_free(&zip); return -1; }
    const uint8_t *z = zip.data, *end = z + zip.len - 22;
    while (end > z && !(end[0] == 0x50 && end[1] == 0x4b && end[2] == 5 && end[3] == 6)) end--;
    uint32_t count = end[10] | end[11] << 8, at = end[16] | end[17] << 8 | end[18] << 16 | (uint32_t)end[19] << 24;
    for (uint32_t i = 0; i < count && at + 46 <= zip.len; i++) {
        const uint8_t *c = z + at;
        uint32_t name = c[28] | c[29] << 8, extra = c[30] | c[31] << 8, comment = c[32] | c[33] << 8;
        uint32_t method = c[10] | c[11] << 8, packed = c[20] | c[21] << 8 | c[22] << 16 | (uint32_t)c[23] << 24;
        uint32_t plain = c[24] | c[25] << 8 | c[26] << 16 | (uint32_t)c[27] << 24;
        uint32_t local = c[42] | c[43] << 8 | c[44] << 16 | (uint32_t)c[45] << 24;
        if (at + 46 + name > zip.len) break;
        if (name == strlen(wanted) && !memcmp(c + 46, wanted, name) && local + 30 <= zip.len && plain < size) {
            const uint8_t *l = z + local;
            uint32_t data = local + 30 + (uint32_t)(l[26] | l[27] << 8) + (uint32_t)(l[28] | l[29] << 8);
            if (data + packed <= zip.len) {
                if (method == 0) { memcpy(out, z + data, plain); status = 0; }
                else if (method == 8 && pc5_inflate(z + data, packed, NULL, 0, (uint8_t *)out, plain) == (long)plain) status = 0;
                out[status ? 0 : plain] = 0;
            }
            break;
        }
        at += 46 + name + extra + comment;
    }
    pc5_buf_free(&zip);
    return status;
}

static int zip_names(const char *file, char *out, size_t size)
{
    Pc5Buf zip = { 0 };
    size_t n = 0;
    out[0] = 0;
    if (pc5_read_file(file, &zip, 64u << 20) || zip.len < 22) { pc5_buf_free(&zip); return -1; }
    const uint8_t *z = zip.data, *end = z + zip.len - 22;
    while (end > z && !(end[0] == 0x50 && end[1] == 0x4b && end[2] == 5 && end[3] == 6)) end--;
    uint32_t count = end[10] | end[11] << 8, at = end[16] | end[17] << 8 | end[18] << 16 | (uint32_t)end[19] << 24;
    for (uint32_t i = 0; i < count && at + 46 <= zip.len; i++) {
        const uint8_t *c = z + at;
        uint32_t name = c[28] | c[29] << 8, extra = c[30] | c[31] << 8, comment = c[32] | c[33] << 8;
        if (c[0] != 0x50 || c[1] != 0x4b || c[2] != 1 || c[3] != 2 || at + 46 + name > zip.len || n + name + 2 > size) break;
        memcpy(out + n, c + 46, name);
        n += name;
        out[n++] = '\n';
        out[n] = 0;
        at += 46 + name + extra + comment;
    }
    pc5_buf_free(&zip);
    return 0;
}

static void test_zip(void)
{
    char file[PC5_PATH], names[512];
    Pc5Zip zip;
    static uint8_t noise[3000], text[40000];
    for (size_t i = 0; i < sizeof(noise); i++) noise[i] = (uint8_t)((i * 2654435761u) >> 13);
    for (size_t i = 0; i < sizeof(text); i++) text[i] = (uint8_t)"PC5 log line, repeated.\n"[i % 24];
    CHECK(pc5_crc32("123456789", 9) == 0xcbf43926u, "CRC-32 of the check string");
    path(file, sizeof(file), "%s/zip-test.zip", work);
    CHECK(!pc5_zip_open(&zip, file), "zip opened");
    CHECK(!pc5_zip_add(&zip, "text.log", text, sizeof(text), 1792700000) &&
          !pc5_zip_add(&zip, "game/users/prospero/noise.dmp", noise, sizeof(noise), 1792700000) &&
          !pc5_zip_add(&zip, "empty.txt", "", 0, 0) && !pc5_zip_add(&zip, "k\xc3\xa4ytt\xc3\xa4j\xc3\xa4.txt", "x", 1, 1792700000),
          "four files added");
    CHECK(!pc5_zip_close(&zip) && pc5_is_file(file), "zip written (tests/test.sh opens it with Python)");
    path(names, sizeof(names), "%s/zip-test.zip.part", work);
    CHECK(!pc5_exists(names), "no part left behind");
    CHECK(!zip_names(file, names, sizeof(names)) && strstr(names, "text.log\n") && strstr(names, "noise.dmp\n"),
          "its directory: %s", names);
    struct stat st;
    CHECK(!stat(file, &st) && st.st_size < 4000 + 2000, "the log line deflated: %lld bytes", (long long)st.st_size);
    path(file, sizeof(file), "%s/no-such-dir/x.zip", work);
    CHECK(pc5_zip_open(&zip, file) == -1, "a zip that can't be written");
}

static void log_file(const char *dir, const char *name, const char *profile, long long time, const char *body)
{
    char file[PC5_PATH], text[4096];
    snprintf(text, sizeof(text), "PW_REPORT/1 build=abc profile=%s cycle=2 pid=276 time=%lld\n%s", profile, time, body);
    path(file, sizeof(file), "%s/%s", dir, name);
    write_text(file, text);
}

static void file_at(const char *file, const char *text, long long time)
{
    char dir[PC5_PATH];
    pc5_copy(dir, sizeof(dir), file);
    *strrchr(dir, '/') = 0;
    pc5_mkdirs(dir);
    write_text(file, text);
    struct timeval at[2] = { { (time_t)time, 0 }, { (time_t)time, 0 } };
    utimes(file, at);
}

/* A report's settings line (Report it works) on a game's controls: what it says, the rest the game's. */
static void test_controls_from_report(void)
{
    Pc5Controls k;
    pc5_controls_default(&k);
    k.speed = 3;
    int n = pc5_controls_from_report("Thanks! 64-bit, draws with DirectX 11; Graphics mode WineD3D on Vulkan; Controller "
                                     "DualSense; Frame generation on; Memory 4 GB; CPU sharing on; Steam emulator off; "
                                     "Sound 5.1; and -dx11 in launch.txt", PC5_API_D3D11, &k);
    CHECK(n > 0 && k.graphics == PC5_GRAPHICS_WINE_VULKAN && k.mode == PC5_PAD_DUALSENSE && k.frame_generation == 1 &&
          k.memory_4gb && k.cpu_sharing && k.steam_off && k.surround == 1 && k.speed == 3,
          "the report's settings: %d %d %d %d", n, (int)k.graphics, (int)k.mode, k.surround);
    /* A Direct3D 12 game's Wine's VKD3D; a choice the game doesn't have stays as it was. */
    pc5_controls_default(&k);
    CHECK(pc5_controls_from_report("64-bit, draws with DirectX 12; Graphics mode Wine's VKD3D; Controller Xbox controller; "
                                   "Frame generation 40 -> 120 (MihawkGen); Memory Auto; CPU sharing off", PC5_API_D3D12, &k) > 0 &&
          k.graphics == PC5_GRAPHICS_WINE && k.frame_generation == 2 && !k.steam_off && !k.surround, "Direct3D 12's");
    pc5_controls_default(&k);
    pc5_controls_from_report("Graphics mode WineD3D 2D only; Controller Keyboard & mouse", PC5_API_D3D11, &k);
    CHECK(k.graphics == PC5_GRAPHICS_AUTO && k.mode == PC5_PAD_KEYBOARD, "2D only isn't a Direct3D 11 game's");
    pc5_controls_default(&k);
    CHECK(!pc5_controls_from_report("Set the resolution to 720p in the game", PC5_API_D3D11, &k), "no settings line");
}

/* What a game's log shows, for about.txt (pc5_log_notes): each of the problems reports had. */
static void test_log_notes(void)
{
    const char *text =
        "PW_REPORT/1 build=abc profile=game cycle=2 pid=276 time=1792700000\n"
        "REC seq=1 t=10.000 PW_WINE64 pc5 locale=tr_TR.UTF-8 shader_cache=/data/x\n"
        "REC seq=2 t=10.100 PC5 tile game=game app=/data/homebrew/PPSA11018\n"
        "REC seq=3 t=10.200 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\Game\\\\Game.exe\" at 0000000140000000: native\n"
        "REC seq=4 t=10.300 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\windows\\\\system32\\\\d3d11.dll\" at 00006FFFF0000000: native\n"
        "REC seq=5 t=10.310 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\windows\\\\system32\\\\wined3d.dll\" at 00006FFFE0000000: builtin\n"
        "REC seq=6 t=10.320 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\Game\\\\D3D9.dll\" at 00006FFFD0000000: native\n"
        "REC seq=7 t=10.330 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\windows\\\\system32\\\\d3d11.dll\" at 00006FFFF0000000: native\n"
        "REC seq=8 t=10.400 WINE info:  DXVK: 2.6.2\n"
        "REC seq=9 t=10.500 WINE 0024:err:module:import_dll Library mfc140u.dll (which is needed by L\"C:\\\\Games\\\\Game\\\\Effects.dll\") not found\n"
        "REC seq=10 t=10.600 WINE 0024:err:environ:run_wineboot failed to start wineboot c00000bb\n"
        "REC seq=11 t=10.700 WINE 0024:err:virtual:map_file_into_view failed\n"
        "REC seq=12 t=10.710 WINE 0030:err:virtual:map_file_into_view failed\n"
        "REC seq=13 t=10.800 WINE 0024:trace:process:NtCreateUserProcess L\"\\\\??\\\\C:\\\\windows\\\\system32\\\\wineboot.exe\" image L\"C:\\\\windows\\\\system32\\\\wineboot.exe\" cmdline L\"x\"\n"
        "REC seq=14 t=10.810 WINE 0024:trace:process:NtCreateUserProcess process creation is not supported on PS5\n"
        "REC seq=15 t=10.900 WINE 0024:trace:process:NtCreateUserProcess L\"\\\\??\\\\Z:\\\\x\\\\Real.exe\" image L\"Z:\\\\mnt\\\\usb0\\\\Game\\\\Real.exe\" cmdline L\"x\"\n"
        "REC seq=16 t=10.910 WINE 0024:trace:process:NtCreateUserProcess process creation is not supported on PS5\n"
        "REC seq=16 t=10.920 WINE 0024:trace:process:NtCreateUserProcess L\"\\\\??\\\\c:\\\\windows\\\\system32\\\\cmd.exe\" image L\"c:\\\\windows\\\\system32\\\\cmd.exe\" cmdline L\"x\"\n"
        "REC seq=16 t=10.930 WINE 0024:trace:process:NtCreateUserProcess process creation is not supported on PS5\n"
        "REC seq=17 t=11.000 WINESERVER wine-ps5: C:\\Games\\Game\\UnityCrashHandler64.exe is a helper: not handed off\n"
        "REC seq=18 t=11.100 WINE wine-ps5: hand-off to C:\\Games\\Game\\Game2.exe: this program ends and the title starts it\n"
        "REC seq=19 t=11.200 WINESERVER wine-ps5: can't map error 55\n"
        "REC seq=20 t=11.300 STDOUT Could not allocate memory: System out of memory!\n"
        "REC seq=21 t=11.310 STDOUT Could not allocate memory: System out of memory!\n"
        "REC seq=21 t=11.400 WINE warn:  D3D11Device::OpenSharedResourceGeneric: Handle not found: 0x7d900054\n"
        "REC seq=21 t=11.430 WINE warn:  D3D11Device::OpenSharedResourceGeneric: Handle not found: 0x7d900048\n"
        "REC seq=22 t=20.000 PW_WINE64 memory flexible_free=314368K dmem=2487776K dmem_peak=2487776K dmem_failures=0\n"
        "REC seq=23 t=30.000 PW_WINE64 memory flexible_free=258048K dmem=5949712K dmem_peak=5969040K dmem_failures=2\n"
        "REC seq=24 t=40.000 PW_WINE64 alive tick=60 sink_calls=1 frames_put=1 shown=5 rejected=0 last=1920x1080 inputs=2 "
        "refused=0 vk_shown=300 vk_busy=0 audio=100 audible=40 peak=3\n"
        "REC seq=25 t=95.000 WINE wine: Unhandled exception 0xc0000094 in thread 24 at address 0000000140001234 (thread 0024), "
        "handed to the program's own crash handler\n";
    Pc5Buf out = { 0 };
    pc5_log_notes(text, strlen(text), &out);
    pc5_buf_puts(&out, "");
    const char *notes = out.data ? (const char *)out.data : "";
    CHECK(strstr(notes, "\nWhat the log shows:\n  It ran for 1 min 25 s.\n"), "how long it ran: %s", notes);
    CHECK(strstr(notes, "  Its crash was an integer division by zero.\n") &&
              strstr(notes, "  The crash address is 0x1234 past the start of C:\\Games\\Game\\Game.exe, the nearest module below it.\n"),
          "the crash, what it was and where: %s", notes);
    CHECK(strstr(notes, "  A DLL it needs isn't there: mfc140u.dll, needed by C:\\Games\\Game\\Effects.dll.\n"),
          "a missing DLL (Resident Evil 2's mfc140u.dll): %s", notes);
    CHECK(strstr(notes, "  It started Real.exe: it couldn't start, the console runs one program at a time.\n") &&
              strstr(notes, "  It started UnityCrashHandler64.exe: a helper PC5 leaves out.\n") &&
              strstr(notes, "  It started Game2.exe: handed over, PC5 started it in the game's place.\n") &&
              strstr(notes, "  It started cmd.exe: it couldn't start, the console runs one program at a time.\n") &&
              !strstr(notes, "wineboot"),
          "the programs it started, Wine's own left out: %s", notes);
    CHECK(strstr(notes, "  Drawing: d3d11.dll (native), wined3d.dll (builtin), d3d9.dll (the game's own: C:\\Games\\Game\\D3D9.dll); "
                        "DXVK 2.6.2.\n"),
          "what it drew with, a library of the game's own named: %s", notes);
    CHECK(strstr(notes, "  The game said: Could not allocate memory: System out of memory! (and more like it)\n"),
          "what the game said of memory (Silica's Unity): %s", notes);
    CHECK(strstr(notes, "  Pictures one of its Direct3D 11 devices shared couldn't be opened by another (2 times): its videos may "
                        "show green; its devices don't share one Vulkan device (d3d11.shareDevice).\n"),
          "pictures shared between two devices that couldn't be opened (green videos, The Thaumaturge): %s", notes);
    {
        const char *shared =
            "PW_REPORT/1 build=abc profile=game cycle=2 pid=276 time=1792700000\n"
            "REC seq=1 t=10.000 WINE info:  D3D11: A video device shares a Direct3D 11 device's Vulkan device, for textures shared within the process\n"
            "REC seq=2 t=10.100 WINE warn:  D3D11Device::OpenSharedResourceGeneric: Handle not found: 0x7d900054\n";
        Pc5Buf more = { 0 };
        pc5_log_notes(shared, strlen(shared), &more);
        pc5_buf_puts(&more, "");
        CHECK(more.data && strstr((const char *)more.data, "(1 times): its videos may show green; its devices don't share"),
              "a video device's sharing (Ruined King's) isn't the game's devices sharing: %s", more.data ? (const char *)more.data : "");
        pc5_buf_free(&more);
        shared = "PW_REPORT/1 build=abc profile=game cycle=2 pid=276 time=1792700000\n"
                 "REC seq=1 t=10.000 WINE info:  D3D11: A device shares a Direct3D 11 device's Vulkan device, for textures shared within the process\n"
                 "REC seq=2 t=10.100 WINE warn:  D3D11Device::OpenSharedResourceGeneric: Handle not found: 0x7d900054\n";
        pc5_log_notes(shared, strlen(shared), &more);
        pc5_buf_puts(&more, "");
        CHECK(more.data && strstr((const char *)more.data, "may show green, though its devices share one Vulkan device.\n"),
              "and green though its devices share one: %s", more.data ? (const char *)more.data : "");
        pc5_buf_free(&more);
    }
    CHECK(strstr(notes, "  Memory: flexible memory free at least 252 MB, direct memory in use at most 5829 MB, "
                        "2 direct memory requests refused.\n"),
          "the memory: %s", notes);
    CHECK(strstr(notes, "  At its last check: pictures shown 5 (Vulkan 300), the last 1920x1080; sound blocks 100, 40 of them audible.\n"),
          "the picture and sound: %s", notes);
    CHECK(strstr(notes, "  (Those count what Windows drew and PC5's loading screen, not the pictures the game drew itself: "
                        "those show as \"swapchain presents\" and in its fps.)\n"),
          "a game drawing with Direct3D: its own pictures aren't in those counts (#745, #747): %s", notes);
    CHECK(strstr(notes, "  The language it was given: tr_TR.UTF-8.\n") &&
              strstr(notes, "  Started from its tile on the console's home screen.\n"),
          "its language (Bastion's) and how it was started: %s", notes);
    CHECK(strstr(notes, "  Wine's errors (those every start has left out):\n    err:virtual:map_file_into_view failed (2 times)\n"
                        "    wine-ps5: can't map error 55\n") &&
              !strstr(notes, "run_wineboot") && !strstr(notes, "err:module:import_dll"),
          "Wine's unusual errors, the most seen first: %s", notes);
    pc5_buf_free(&out);
    /* A folder Wine wrote in \xxxx escapes (Korean, Chinese): its name as its letters. */
    {
        const char *korean = "REC seq=1 t=1.0 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\\\c751\\c11d\\\\nw.dll\" at 0000000076000000: native\n"
                             "REC seq=2 t=2.0 WINE wine: Unhandled exception 0x80000003 in thread cc at address 0000000076000010 (thread 00cc)\n";
        pc5_log_notes(korean, strlen(korean), &out);
        pc5_buf_puts(&out, "");
        CHECK(out.data && strstr((const char *)out.data, "C:\\Games\\\xec\x9d\x91\xec\x84\x9d\\nw.dll"),
              "a Korean folder's name as its letters: %s", out.data ? (const char *)out.data : "");
        pc5_buf_free(&out);
    }
    /* A page fault at address 0 is a null pointer; a log with nothing to say adds only how it started. */
    const char *fault = "REC seq=1 t=1.0 WINE wine: Unhandled page fault on read access to 0000000000000000 at address 0000000140003C1D\n";
    pc5_log_notes(fault, strlen(fault), &out);
    pc5_buf_puts(&out, "");
    CHECK(out.data && strstr((const char *)out.data, "  Its crash was a page fault near address 0: a null pointer.\n") &&
              strstr((const char *)out.data, "  Started from PC5's library.\n") && !strstr((const char *)out.data, "crash address"),
          "a null pointer, no module named without a module list: %s", out.data ? (const char *)out.data : "");
    pc5_buf_free(&out);
}

/* A fake generator, for the console's id. */
static int play_random(void *data, size_t size)
{
    memset(data, 0xab, size);
    return 0;
}

static int play_posted, play_answer;
static int play_post(void *context, const char *url, const void *body, size_t size, int *status)
{
    (void)context;
    (void)url;
    (void)body;
    (void)size;
    play_posted++;
    *status = play_answer;
    return 0;
}

static void test_play(void)
{
    char text[4096], root_dir[PC5_PATH], id[33], again[33], report_path[PC5_PATH];
    Pc5LogIssue issue;
    Pc5PlayResult result;
    Pc5Buf report = { 0 };
    Pc5Json json;
    const char *head =
        "PW_REPORT/1 build=abc profile=dirt3 cycle=2 pid=1 time=1792700000\n"
        "REC seq=1 t=100.000 PW_WINE64 profile id=dirt3 prefix=/data/prospero-win/prefixes/dirt3 desktop=1920x1080 "
        "scaling=0 view=window show_fps=0 input=ok preset=- mode=xbox mouse=0\n"
        "REC seq=2 t=100.100 PW_WINE64 ntdll=/app0/ntdll.prx prefix=/data/prospero-win/prefixes/dirt3 "
        "exe=C:\\Games\\DiRT 3\\dirt3_game.exe\n"
        "REC seq=3 t=100.200 PC5 system firmware=12.70 firmware_version=0x13090001 version=2.6.3-test9\n"
        "REC seq=4 t=100.300 PC5 game fps=0 overlay=0 vibration=100 frame_generation=0 fps_cap=0 cpu_cores=4\n";

    /* Played: input and drawing in 12 minutes, closed. */
    snprintf(text, sizeof(text), "%s"
             "REC seq=5 t=400.000 PW_WINE64 play s=300 input_min=4 frame_min=5 frames=18000\n"
             "REC seq=6 t=900.000 PW_WINE64 play s=780 input_min=12 frame_min=13 frames=46000\n"
             "REC seq=7 t=901.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.tracked, "a game's session");
    CHECK(result.level == PC5_PLAY_IS_PLAYABLE && result.end == PC5_PLAY_CLOSED && result.seconds == 780 &&
          result.input_minutes == 12 && result.frame_minutes == 13 && result.frames == 46000,
          "playable: %d %d", (int)result.level, (int)result.end);
    CHECK(!strcmp(result.version, "2.6.3-test9") && !strcmp(result.firmware, "12.70") && !strcmp(result.mode, "xbox") &&
          !strcmp(result.settings, "fps=0 overlay=0 vibration=100 frame_generation=0 fps_cap=0 cpu_cores=4"),
          "its details: %s|%s|%s|%s", result.version, result.firmware, result.mode, result.settings);
    /* At the menu: drawing, little input. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=400.000 PW_WINE64 play s=300 input_min=1 frame_min=5 frames=18000\n"
             "REC seq=6 t=401.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.level == PC5_PLAY_MENU, "the menu");
    /* A crash, with Wine's line, after its first frames. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=130.000 PW_WINE64 play s=30 input_min=0 frame_min=1 frames=900\n"
             "REC seq=6 t=131.000 WINE wine: Unhandled page fault on read access to 0000002C at address 7985D308\n"
             "REC seq=7 t=132.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.level == PC5_PLAY_BOOTS &&
          result.end == PC5_PLAY_CRASHED, "a crash: %d %d", (int)result.level, (int)result.end);
    /* Stopped without its end line or a crash (the PS button): unknown, not a failure. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=400.000 PW_WINE64 play s=300 input_min=5 frame_min=5 frames=18000\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.end == PC5_PLAY_UNKNOWN, "unknown: %d",
          (int)result.end);
    /* Played, but the picture stood still: not playable. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=900.000 PW_WINE64 play s=780 input_min=12 frame_min=13 frames=46000 picture_min=1\n"
             "REC seq=6 t=901.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.pictured && result.level == PC5_PLAY_MENU,
          "a still picture: %d", (int)result.level);
    snprintf(text, sizeof(text), "%sREC seq=5 t=900.000 PW_WINE64 play s=780 input_min=12 frame_min=13 frames=46000 picture_min=11\n"
             "REC seq=6 t=901.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.level == PC5_PLAY_IS_PLAYABLE, "a moving one");
    /* The console stopped it for a fault: a crash, though the log has no end line. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=400.000 PW_WINE64 play s=300 input_min=5 frame_min=5 frames=18000\n"
             "REC seq=6 t=400.500 PW_WINE64 fault signal=0xb addr=0x0\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.faulted && result.end == PC5_PLAY_CRASHED,
          "a fault: %d", (int)result.end);
    /* No exception, but the program ended with an access violation: a crash. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=400.000 PW_WINE64 play s=300 input_min=5 frame_min=5 frames=18000\n"
             "REC seq=6 t=400.500 WINE wine-ps5: process exit code=0xc0000005\n"
             "REC seq=7 t=401.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.exited && result.exit_code == 0xc0000005u &&
          result.end == PC5_PLAY_CRASHED, "an error exit code: %d", (int)result.end);
    snprintf(text, sizeof(text), "%sREC seq=5 t=400.000 PW_WINE64 play s=300 input_min=5 frame_min=5 frames=18000\n"
             "REC seq=6 t=400.500 WINE wine-ps5: process exit code=0x00000000\n"
             "REC seq=7 t=401.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && result.end == PC5_PLAY_CLOSED, "exit code 0: closed");
    /* No play lines: an older PC5's log, not reported. */
    snprintf(text, sizeof(text), "%sREC seq=6 t=401.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_read(text, strlen(text), &issue, &result) && !result.tracked && result.level == PC5_PLAY_NONE,
          "untracked");

    /* Paths out. */
    {
        char log[] = "open C:\\Games\\DiRT 3\\data\\x.pak, L\"C:\\\\Games\\\\DiRT 3\\\\y\" "
                     "/data/prospero-win/prefixes/dirt3/drive_c /data/prospero-win/pc5 /mnt/usb0/Games/a "
                     "/mnt/ext1/b /mnt/sandbox/PCWN00005_000/app0/ntdll.prx c:\\games\\dirt 3\\z";
        size_t n = pc5_play_strip_paths(log, strlen(log), "C:\\Games\\DiRT 3", "/data/prospero-win/prefixes/dirt3",
                                        "/data/prospero-win");
        log[n] = 0;
        CHECK(!strcmp(log, "open <GAME_DIR>\\data\\x.pak, L\"<GAME_DIR>\\\\y\" <PREFIX>/drive_c <ROOT>/pc5 <USB>/Games/a "
                           "<EXT>/b <APP>/ntdll.prx <GAME_DIR>\\z"),
              "paths: %s", log);
    }

    /* The console's id, kept. */
    path(root_dir, sizeof(root_dir), "%s/play", work);
    CHECK(!pc5_mkdirs(root_dir), "its root");
    CHECK(!pc5_play_console_id(root_dir, play_random, id) && !strcmp(id, "abababababababababababababababab"), "an id: %s", id);
    CHECK(!pc5_play_console_id(root_dir, NULL, again) && !strcmp(id, again), "the same id");

    /* The report: JSON with what it says. */
    snprintf(text, sizeof(text), "%sREC seq=5 t=400.000 PW_WINE64 play s=300 input_min=1 frame_min=5 frames=18000\n"
             "REC seq=6 t=401.000 PW_WINE64 session_end reason=wine-exit\n", head);
    pc5_log_classify(text, strlen(text), &issue);
    CHECK(!pc5_play_note(root_dir, text, strlen(text), &issue, play_random), "queued");
    CHECK(pc5_play_waiting(root_dir) == 1, "one waiting");
    path(report_path, sizeof(report_path), "%s/pc5/results/001792700000-dirt3.json", root_dir);
    CHECK(!pc5_read_file(report_path, &report, 1u << 20) && report.data, "the report");
    if (report.data && !pc5_json_parse(&json, (const char *)report.data, report.len, 4096)) {
        char value[256];
        uint32_t game = pc5_json_get(&json, 0, "game"), result_token = pc5_json_get(&json, 0, "result"),
                 settings = pc5_json_get(&json, 0, "settings");
        CHECK(!pc5_json_text(&json, pc5_json_get(&json, 0, "console"), value, sizeof(value)) && !strcmp(value, id),
              "console: %s", value);
        CHECK(!pc5_json_text(&json, pc5_json_get(&json, game, "id"), value, sizeof(value)) && !strcmp(value, "dirt3"), "id");
        CHECK(!pc5_json_text(&json, pc5_json_get(&json, game, "exe"), value, sizeof(value)) &&
              !strcmp(value, "dirt3_game.exe"), "exe: %s", value);
        CHECK(!pc5_json_text(&json, pc5_json_get(&json, result_token, "level"), value, sizeof(value)) &&
              !strcmp(value, "menu"), "level: %s", value);
        CHECK(!pc5_json_text(&json, pc5_json_get(&json, settings, "cpu_cores"), value, sizeof(value)) &&
              !strcmp(value, "4"), "setting: %s", value);
        CHECK(!pc5_json_text(&json, pc5_json_get(&json, 0, "log"), value, sizeof(value)) || 1, "log");
        pc5_json_free(&json);
    } else {
        CHECK(0, "the report parses");
    }
    CHECK(report.data && !strstr((const char *)report.data, "prospero-win/prefixes") &&
          !strstr((const char *)report.data, "DiRT 3\\\\dirt3_game"), "no paths: %s", report.data ? (const char *)report.data : "");
    pc5_buf_free(&report);
    /* Report: the waiting one marked, still JSON; none waiting for another game. */
    CHECK(!pc5_play_flag(root_dir, "dirt3") && pc5_play_flag(root_dir, "other") == 1, "flagged");
    CHECK(!pc5_read_file(report_path, &report, 1u << 20) && report.data &&
          strstr((const char *)report.data, "\"reported\":true ,") && !pc5_json_parse(&json, (const char *)report.data, report.len, 4096),
          "flagged JSON");
    if (report.data) pc5_json_free(&json);
    pc5_buf_free(&report);
    /* The linked account. */
    {
        char login[64];
        pc5_play_account(root_dir, login, sizeof(login));
        CHECK(!login[0], "none linked");
        CHECK(!pc5_play_account_set(root_dir, "octo-cat"), "linked");
        pc5_play_account(root_dir, login, sizeof(login));
        CHECK(!strcmp(login, "octo-cat"), "its name: %s", login);
        CHECK(!pc5_play_account_set(root_dir, ""), "unlinked");
        pc5_play_account(root_dir, login, sizeof(login));
        CHECK(!login[0], "gone: %s", login);
    }

    /* Sent: a busy server keeps it, one that took it deletes it. */
    play_answer = 503;
    CHECK(pc5_play_send(root_dir, "https://x.invalid/r", play_post, NULL) == 0 && pc5_play_waiting(root_dir) == 1,
          "kept for later");
    play_answer = 201;
    CHECK(pc5_play_send(root_dir, "https://x.invalid/r", play_post, NULL) == 1 && pc5_play_waiting(root_dir) == 0,
          "sent");
    /* No more than PC5_PLAY_QUEUE wait. */
    for (int i = 0; i < PC5_PLAY_QUEUE + 3; i++) {
        snprintf(text, sizeof(text), "PW_REPORT/1 build=abc profile=dirt3 cycle=2 pid=1 time=%d\n"
                 "REC seq=5 t=400.000 PW_WINE64 play s=300 input_min=1 frame_min=5 frames=18000\n", 1000 + i);
        pc5_log_classify(text, strlen(text), &issue);
        CHECK(!pc5_play_note(root_dir, text, strlen(text), &issue, play_random), "queued %d", i);
    }
    CHECK(pc5_play_waiting(root_dir) == PC5_PLAY_QUEUE, "at most: %d", pc5_play_waiting(root_dir));
    pc5_play_forget(root_dir);
    CHECK(pc5_play_waiting(root_dir) == 0, "forgotten");
}

/* The console's kernel messages with a session's log (pc5_logs.h): each reading adds only
 * what came after the last one, a note before what came after the session ended, and a
 * mark where the console's buffer went round. */
static void test_kmsg(void)
{
    char logs[PC5_PATH], file[PC5_PATH];
    Pc5Buf now = { 0 }, got = { 0 }, wrap = { 0 };

    path(logs, sizeof(logs), "%s/kmsg-logs", work);
    CHECK(!pc5_mkdirs(logs), "kmsg logs");
    path(file, sizeof(file), "%s/session-3.kernel.log", logs);
    pc5_buf_puts(&now, "boot line\nold line\n");
    CHECK(!pc5_kmsg_record(logs, 3, 1, &now, NULL), "kmsg fresh");
    pc5_buf_puts(&now, "game started\n");
    CHECK(!pc5_kmsg_record(logs, 3, 0, &now, NULL), "kmsg new");
    CHECK(!pc5_kmsg_record(logs, 3, 0, &now, NULL), "kmsg nothing new");
    pc5_buf_puts(&now, "pid 77 (eboot.bin) killed: out of memory\n");
    CHECK(!pc5_kmsg_record(logs, 3, 0, &now, "--- after"), "kmsg after the end");
    CHECK(!pc5_read_file(file, &got, 1 << 20), "kmsg read");
    CHECK(got.data && strstr((char *)got.data, "game started\n--- after\npid 77 (eboot.bin) killed") &&
              !strstr((char *)got.data, "old line") && !strstr((char *)got.data, "started\ngame started"),
          "kmsg text: %s", got.data ? (char *)got.data : "");
    pc5_buf_puts(&wrap, "entirely new text\n");
    CHECK(!pc5_kmsg_record(logs, 3, 0, &wrap, NULL), "kmsg wrapped");
    got.len = 0;
    CHECK(!pc5_read_file(file, &got, 1 << 20) && strstr((char *)got.data, "went round)\nentirely new text\n"),
          "kmsg gap: %s", got.data ? (char *)got.data : "");
    pc5_buf_free(&now);
    pc5_buf_free(&got);
    pc5_buf_free(&wrap);
}

static void test_logs(void)
{
    char root_dir[PC5_PATH], logs[PC5_PATH], file[PC5_PATH], names[4096], drive[PC5_PATH];
    const long long now = 1792700000;
    Pc5LogIssue issue;
    const char *crash =
        "REC seq=1 t=100.000 PW_WINE64 args argc=3 mode=game profile=gtaiv\n"
        "REC seq=2 t=100.100 PW_WINE64 profile id=gtaiv prefix=/data/prospero-win/prefixes/gtaiv desktop=1920x1080\n"
        "REC seq=3 t=100.200 PW_WINE64 ntdll=/app0/ntdll.prx prefix=/data/prospero-win/prefixes/gtaiv exe=C:\\Games\\GTA IV\\GTAIV.exe\n"
        "REC seq=4 t=100.300 PC5 system firmware=12.40 data_free=200GB\n"
        "REC seq=5 t=100.350 PW_WINE64 arguments words=2 line=-dx11 -nointro\n"
        "REC seq=5 t=100.400 WINE wine: Unhandled page fault on read access to 0000002C at address 7985D308 (thread 0024), starting debugger...\n"
        "REC seq=6 t=130.500 PW_WINE64 session_end reason=wine-exit\n";
    const char *played =
        "REC seq=1 t=100.000 PW_WINE64 args argc=3 mode=game profile=blur\n"
        "REC seq=2 t=130.000 PW_WINE64 display released to vulkan close=ok shown=0\n"
        "REC seq=3 t=900.000 PW_WINE64 alive tick=46800 sink_calls=1 frames_put=2 shown=0 rejected=0 vk_shown=40000\n"
        "REC seq=4 t=901.000 PW_WINE64 session_end reason=wine-exit\n";
    const char *quick =
        "REC seq=1 t=100.000 PW_WINE64 args argc=3 mode=game profile=quick\n"
        "REC seq=2 t=104.000 PW_WINE64 alive tick=60 sink_calls=1 frames_put=0 shown=0 rejected=0 vk_shown=0\n"
        "REC seq=3 t=105.000 PW_WINE64 session_end reason=wine-exit\n";
    const char *pc5_fine =
        "REC seq=1 t=10.000 PC5 start version=1.0.0\nREC seq=2 t=50.000 PC5 play id=blur\n"
        "REC seq=3 t=50.100 PW_WINE64 session_end reason=pc5\n";
    const char *pc5_problem =
        "REC seq=1 t=10.000 PC5 start version=1.0.0\n"
        "REC seq=2 t=20.000 PC5 problem install Blur: Not enough space\n";
    const char *handed =
        "REC seq=1 t=10.000 WINE wine: Unhandled page fault on read access to 0000000000000000 at address 000000014001D11A "
        "(thread 0024), handed to the program's own crash handler\n"
        "REC seq=2 t=12.000 PW_WINE64 alive tick=60 sink_calls=1 frames_put=2 shown=1\n";

    char text[4096];
#define CLASSIFY(profile, body) (snprintf(text, sizeof(text), "PW_REPORT/1 build=abc profile=%s cycle=2 pid=1 time=5\n%s", \
                                          profile, body), pc5_log_classify(text, strlen(text), &issue))
    CHECK(CLASSIFY("gtaiv", crash) == PC5_LOG_GAME_CRASHED, "a crash");
    CHECK(!strcmp(issue.profile, "gtaiv") && issue.time == 5 && strstr(issue.detail, "Unhandled page fault"),
          "its line: %s", issue.detail);
    CHECK(!strcmp(issue.prefix, "/data/prospero-win/prefixes/gtaiv") && !strcmp(issue.exe, "C:\\Games\\GTA IV\\GTAIV.exe") &&
          !strcmp(issue.firmware, "12.40") && issue.closed && issue.ended == 35,
          "where it ran: %s %s %s %d %lld", issue.prefix, issue.exe, issue.firmware, issue.closed, (long long)issue.ended);
    CHECK(!strcmp(issue.arguments, "-dx11 -nointro"), "its launch options: %s", issue.arguments);
    CHECK(CLASSIFY("grim", handed) == PC5_LOG_GAME_CRASHED && !issue.closed, "a crash the game's own handler took");
    CHECK(CLASSIFY("launcher", crash) == PC5_LOG_FINE, "PC5's own session isn't a game's");
    CHECK(CLASSIFY("blur", played) == PC5_LOG_FINE, "a game played");
    CHECK(CLASSIFY("quick", quick) == PC5_LOG_NO_PICTURE, "closed before any picture");
    CHECK(CLASSIFY("wc3", "REC seq=1 t=2420.012 PW_WINE64 run status=0\nREC seq=2 t=2420.420 PW_WINE64 exit sink_calls=51\n"
                          "REC seq=3 t=2420.449 PW_WINE64 restart to=wc3 cycle=1 reason=handoff eboot=/app0/eboot.bin\n") ==
              PC5_LOG_FINE, "a launcher that handed off to the game it started");
    CHECK(CLASSIFY("launcher", pc5_fine) == PC5_LOG_FINE, "PC5 starting a game");
    CHECK(CLASSIFY("quick", "REC seq=1 t=1.0 PW_WINE64 close requested by=combo\nREC seq=2 t=7.0 PW_WINE64 close timeout: "
                            "leaving the game\n") == PC5_LOG_FINE, "closed by the player, ended when it didn't close");
    CHECK(CLASSIFY("launcher", pc5_problem) == PC5_LOG_PC5_PROBLEM && !strcmp(issue.detail, "install Blur: Not enough space"),
          "PC5's problem: %s", issue.detail);
    /* #1089: a store's download that failed is a problem of PC5's session, kept as an issue zip */
    CHECK(CLASSIFY("launcher", "REC seq=1 t=10.000 PC5 start version=1.0.0\n"
                               "REC seq=2 t=90.000 PC5 Epic download app=Sugar\n"
                               "REC seq=3 t=95.000 PC5 problem epic download Sugar: Big/Pack.pak failed Epic's SHA-1 check.\n"
                               "REC seq=4 t=99.000 PW_WINE64 session_end reason=pc5\n") == PC5_LOG_PC5_PROBLEM &&
              !strcmp(issue.detail, "epic download Sugar: Big/Pack.pak failed Epic's SHA-1 check."),
          "a failed Epic download: %s", issue.detail);
    CHECK(!strcmp(pc5_log_problem_text(PC5_LOG_GAME_CRASHED), "stopped with an error"), "a problem in words");
    /* Causes a player can act on: an installer it tried to start (RV There Yet's starter), files of a
     * copy that aren't the game's, OpenGL that never started. */
    {
        char cause[260];
        CHECK(CLASSIFY("rv", "REC seq=1 t=100.0 PW_WINE64 alive tick=60 sink_calls=49 frames_put=5 shown=1\n"
                             "REC seq=2 t=103.9 WINESERVER wine-ps5: C:\\Games\\RV\\Engine\\Extras\\Redist\\en-us\\vc_redist.x64.exe is "
                             "a helper: not handed off\nREC seq=3 t=104.3 PW_WINE64 session_end reason=wine-exit\n") ==
                  PC5_LOG_CLOSED_EARLY && issue.cause == PC5_CAUSE_INSTALLER && !strcmp(issue.cause_what, "vc_redist.x64.exe"),
              "an installer: %d %d %s", (int)issue.problem, (int)issue.cause, issue.cause_what);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(strstr(cause, "vc_redist.x64.exe, an installer"), "in words: %s", cause);
        CHECK(CLASSIFY("avp", "REC seq=1 t=1.0 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\AvP\\\\steam_api_o.dll\" "
                              "at 3B400000: native\nREC seq=2 t=3.0 PW_WINE64 alive tick=180 sink_calls=106 frames_put=0 shown=0 "
                              "vk_shown=0\nREC seq=3 t=3.6 PW_WINE64 session_end reason=wine-exit\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_COPY_FILES && !strcmp(issue.cause_what, "steam_api_o.dll"),
              "a copy's files: %d %s", (int)issue.cause, issue.cause_what);
        CHECK(CLASSIFY("aitd", "REC seq=1 t=1.0 WINESERVER Mesa: error: GL User Error: glClear called without a rendering "
                               "context\nREC seq=2 t=1.1 PW_WINE64 session_end reason=wine-exit\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_NO_OPENGL, "no OpenGL context");
        CHECK(CLASSIFY("blur", played) == PC5_LOG_FINE && issue.cause == PC5_CAUSE_NONE, "a game played: no cause");
        CHECK(CLASSIFY("cinderia", "REC seq=1 t=1.0 WINESERVER wine-ps5: C:\\Games\\Cinderia\\UnityCrashHandler64.exe is a helper: "
                                   "not handed off\nREC seq=2 t=2.0 PW_WINE64 alive tick=60 sink_calls=1 frames_put=2 shown=1\n"
                                   "REC seq=3 t=3.0 PW_WINE64 session_end reason=wine-exit\n") == PC5_LOG_FINE &&
                  issue.cause == PC5_CAUSE_NONE, "Unity's crash handler is no installer: %d", (int)issue.cause);
        CHECK(CLASSIFY("launcher", "REC seq=1 t=1.0 WINESERVER wine-ps5: C:\\x\\setup.exe is a helper: not handed off\n") ==
                  PC5_LOG_FINE && issue.cause == PC5_CAUSE_NONE, "PC5's own session has none");
        /* A DLL the program can't load without (Kenshi's mfc100u.dll, #566), and one of the other
         * kind beside a 64-bit game (Resident Evil 2's mfc140u.dll, 32-bit, #454). */
        CHECK(CLASSIFY("kenshi", "REC seq=1 t=1.0 WINE 0024:err:module:import_dll Library mfc100u.dll (which is needed by "
                                 "L\"C:\\\\Games\\\\Kenshi\\\\Kenshi\\\\kenshi_x64.exe\") not found\nREC seq=2 t=1.0 WINE "
                                 "0024:err:module:loader_init Importing dlls for L\"C:\\\\Games\\\\Kenshi\\\\Kenshi\\\\"
                                 "kenshi_x64.exe\" failed, status c0000135\nREC seq=3 t=1.1 PW_WINE64 session_end "
                                 "reason=wine-exit\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_MISSING_DLL && !strcmp(issue.cause_what, "mfc100u.dll"),
              "a DLL it can't start without: %d %d %s", (int)issue.problem, (int)issue.cause, issue.cause_what);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(strstr(cause, "mfc100u.dll, from Microsoft Visual C++ 2010's MFC"), "in words: %s", cause);
        CHECK(CLASSIFY("gord", "REC seq=1 t=1.0 WINE 0024:err:module:import_dll Library mfc140u.dll (which is needed by "
                               "L\"C:\\\\Games\\\\Gord\\\\CChromaEditorLibrary64.dll\") not found\nREC seq=2 t=2.0 "
                               "PW_WINE64 alive tick=60 sink_calls=1 frames_put=2 shown=1\n") == PC5_LOG_FINE &&
                  issue.cause == PC5_CAUSE_NONE, "a DLL only an extra needed, the game playing: no cause (Gord, #455)");
        CHECK(CLASSIFY("re2", "REC seq=1 t=1.0 PW_WINE64 alive tick=60 sink_calls=1 frames_put=2 shown=1\nREC seq=2 t=9.0 WINE "
                              "00f8:err:module:import_dll Loading library mfc140u.dll (which is needed by L\"C:\\\\Games\\\\"
                              "RE2\\\\ISACEffect.dll\") failed (error c000007b).\nREC seq=3 t=9.5 WINE wine: Unhandled page "
                              "fault on read access to 0000000000000000 at address 00000001421DE60C (thread 0098)\n") ==
                  PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_WRONG_DLL && !strcmp(issue.cause_what, "mfc140u.dll"),
              "a DLL of the other kind: %d %d %s", (int)issue.problem, (int)issue.cause, issue.cause_what);
        char from[40];
        pc5_dll_from("MFC140U.DLL", from, sizeof(from));
        CHECK(!strcmp(from, "Microsoft Visual C++ 2015-2022's MFC"), "MFC 14: %s", from);
        pc5_dll_from("mfcm90u.dll", from, sizeof(from));
        CHECK(!strcmp(from, "Microsoft Visual C++ 2008's MFC"), "MFC 9's managed part: %s", from);
        pc5_dll_from("mfc1400.dll", from, sizeof(from));
        CHECK(!from[0], "no such MFC: %s", from);
        pc5_dll_from("d3dx9_43.dll", from, sizeof(from));
        CHECK(!from[0], "not MFC: %s", from);
        /* A game's own files in a report: their IDs for the player's machine and account blanked,
         * the rest as it was. */
        {
            char crash[] = "<MachineId>4D15193D43C82D1F</MachineId>\n<LoginId>4d15193d</LoginId>\n"
                           "<ErrorMessage>EXCEPTION_ACCESS_VIOLATION</ErrorMessage>\n"
                           "{\"session_id\":\"7aa3ae0b-e768\",\"user_id\": \"ab12\",\"level\":3,\"device_id\":null}";
            pc5_logs_scrub_ids((unsigned char *)crash, strlen(crash));
            CHECK(!strcmp(crash, "<MachineId>0000000000000000</MachineId>\n<LoginId>00000000</LoginId>\n"
                                 "<ErrorMessage>EXCEPTION_ACCESS_VIOLATION</ErrorMessage>\n"
                                 "{\"session_id\":\"0000000000000\",\"user_id\": \"0000\",\"level\":3,\"device_id\":null}"),
                  "the IDs blanked, the crash itself kept: %s", crash);
            char net[] = "PC5 web 192.168.1.20:8125 at 10.0.0.7, gw 172.20.3.4, cgnat 100.70.1.2; public 8.8.8.8 "
                         "and 172.32.1.1; Windows 10.0.19041.1; 1192.168.1.20; Authorization: Bearer abc.DEF-123 ok";
            pc5_logs_scrub_ids((unsigned char *)net, strlen(net));
            CHECK(!strcmp(net, "PC5 web 192.168.x.xx:8125 at 10.0.x.x, gw 172.20.x.x, cgnat 100.70.x.x; public 8.8.8.8 "
                               "and 172.32.1.1; Windows 10.0.19041.1; 1192.168.1.20; Authorization: Bearer 00000000000 ok"),
                  "the home network's addresses' last two numbers and a bearer token blanked, the rest kept: %s", net);
        }
        /* A .NET game that needs Managed DirectX, which Wine Mono doesn't have (Ceville, #737). */
        CHECK(CLASSIFY("ceville", "REC seq=1 t=1.0 WINE System.TypeLoadException: Could not load type of field "
                                  "'Ceville.MainForm:video' (0) due to: Could not load file or assembly "
                                  "'Microsoft.DirectX.AudioVideoPlayback, Version=1.0.2902.0, Culture=neutral, "
                                  "PublicKeyToken=31bf3856ad364e35' or one of its dependencies.\nREC seq=2 t=1.1 PW_WINE64 "
                                  "session_end reason=wine-exit\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_MISSING_DLL && !strcmp(issue.cause_what, "Microsoft.DirectX.AudioVideoPlayback.dll"),
              "Managed DirectX it can't start without (#737): %d %d %s", (int)issue.problem, (int)issue.cause, issue.cause_what);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(strstr(cause, "Microsoft.DirectX.AudioVideoPlayback.dll, from Managed DirectX 1.1"), "in words: %s", cause);
        /* Copy protection that can't run on the console, named when the game failed: an anti-cheat
         * (no copy runs) and a store's app it needs running (Assassin's Creed Unity's Ubisoft Connect,
         * #767); a game that ran with it is fine. */
        static char more_text[1024];
        CHECK(CLASSIFY("eac", "REC seq=1 t=1.0 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\Game\\\\"
                              "EasyAntiCheat\\\\EasyAntiCheat_EOS.dll\" at 0000000180000000: native\nREC seq=2 t=2.0 WINE "
                              "wine: Unhandled exception 0xc0000005 in thread 24 at address 0000000180001234 (thread 0024)\n") ==
                  PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_ANTI_CHEAT && !strcmp(issue.cause_what, "Easy Anti-Cheat"),
              "an anti-cheat: %d %d %s", (int)issue.problem, (int)issue.cause, issue.cause_what);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(!strncmp(cause, "anti-cheat: it runs Easy Anti-Cheat", 35), "in words, with its label first: %s", cause);
        CHECK(CLASSIFY("battleye", "REC seq=1 t=1.0 WINE 0024:trace:process:NtCreateUserProcess L\"\\\\??\\\\C:\\\\Games\\\\G\\\\"
                                   "G_BE.exe\" image L\"C:\\\\Games\\\\G\\\\BattlEye\\\\BEService_x64.exe\" cmdline L\"x\"\n"
                                   "REC seq=2 t=1.1 PW_WINE64 session_end reason=wine-exit\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_ANTI_CHEAT && !strcmp(issue.cause_what, "BattlEye"),
              "an anti-cheat it started: %d %s", (int)issue.cause, issue.cause_what);
        static const char unity[] = "REC seq=100 t=2220.6 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\Assassins "
                                    "Creed Unity\\\\uplay_r1_loader64.dll\" at 00000013FEF20000: native\n";
        snprintf(more_text, sizeof(more_text), "%sREC seq=101 t=2221.0 PW_WINE64 session_end reason=wine-exit\n", unity);
        CHECK(CLASSIFY("cnwt", "REC seq=1 t=1.0 PW_WINE64 alive tick=60 sink_calls=1 frames_put=2 shown=1\n"
                               "REC seq=2 t=600.0 STDOUT [ScePthread/System] Internal Memory is running out.\n"
                               "REC seq=3 t=600.1 WINESERVER libc++abi: terminating due to uncaught exception of type "
                               "std::bad_alloc: std::bad_alloc\n"
                               "REC seq=4 t=600.2 PW_WINE64 restart to=launcher cycle=7 reason=wine-exit\n") == PC5_LOG_CRASHED &&
                  issue.cause == PC5_CAUSE_OUT_OF_MEMORY,
              "the console out of memory (#773): %d %d", (int)issue.problem, (int)issue.cause);
        CHECK(CLASSIFY("ffrs", "REC seq=1 t=1.0 WINE wine-ps5: kstuff SUD enable rc=52 caps=0 allow=800000000+0x48000\n"
                               "REC seq=2 t=3.0 WINE 0024:err:wgl:internal_context_create Failed\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_NO_SUD,
              "Direct system calls with a kstuff that can't (#903): %d %d", (int)issue.problem, (int)issue.cause);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(!strncmp(cause, "no SUD: Direct system calls is on", 33), "in words: %s", cause);
        CHECK(CLASSIFY("ffrs", "REC seq=1 t=1.0 WINE wine-ps5: kstuff SUD enable rc=0 caps=0x3 allow=800000000+0x48000\n"
                               "REC seq=2 t=3.0 WINE 0024:err:wgl:internal_context_create Failed\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_NONE,
              "and none with one that can: %d", (int)issue.cause);
        CHECK(CLASSIFY("astl", "REC seq=1 t=1.0 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\ASTLIBRA\\\\"
                               "steam_api64.dll\" at 00000013FE680000: native\n"
                               "REC seq=2 t=1.2 WINE 0024:err:module:loader_init \"steam_api64.dll\" failed to initialize, aborting\n"
                               "REC seq=3 t=1.3 WINESERVER wine-ps5: process exit code=0xc0000005\n") == PC5_LOG_NO_PICTURE &&
                  issue.cause == PC5_CAUSE_STEAM_LIBRARY && !strcmp(issue.cause_what, "steam_api64.dll"),
              "its Steam library crashed as it loaded (#1003): %d %d %s", (int)issue.problem, (int)issue.cause,
              issue.cause_what);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(!strncmp(cause, "Steam library crashed: steam_api64.dll crashed", 46), "in words: %s", cause);
        CHECK(CLASSIFY("astl", "REC seq=1 t=1.2 WINE 0024:err:module:loader_init \"d3dx9_43.dll\" failed to initialize, aborting\n") ==
                      PC5_LOG_NO_PICTURE && issue.cause == PC5_CAUSE_NONE,
              "another library's isn't: %d", (int)issue.cause);
        CHECK(CLASSIFY("acu", more_text) == PC5_LOG_NO_PICTURE && issue.cause == PC5_CAUSE_STORE_APP &&
                  !strcmp(issue.cause_what, "Ubisoft Connect"),
              "a store's app it needs (#767): %d %d %s", (int)issue.problem, (int)issue.cause, issue.cause_what);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(!strncmp(cause, "needs store app: it needs Ubisoft Connect running", 49), "in words: %s", cause);
        snprintf(more_text, sizeof(more_text), "%sREC seq=101 t=2221.0 PW_WINE64 alive tick=60 sink_calls=1 frames_put=2 shown=1\n"
                 "REC seq=102 t=2400.0 PW_WINE64 session_end reason=wine-exit\n", unity);
        CHECK(CLASSIFY("acu", more_text) == PC5_LOG_FINE && issue.cause == PC5_CAUSE_NONE,
              "a game that ran with it is fine: %d %d", (int)issue.problem, (int)issue.cause);
        (void)CLASSIFY("activation", "REC seq=1 t=1.0 WINE 0024:trace:loaddll:build_module Loaded L\"C:\\\\Games\\\\G\\\\"
                                     "MyActivation.dll\" at 0000000180000000: native\nREC seq=2 t=1.1 PW_WINE64 session_end "
                                     "reason=wine-exit\n");
        CHECK(issue.cause == PC5_CAUSE_NONE, "a game's own DLL with such a word in its name isn't one: %d", (int)issue.cause);
        (void)CLASSIFY("xml", "REC seq=1 t=1.0 WINE Could not load file or assembly 'Game.XmlSerializers, Version=1.0.0.0' or "
                              "one of its dependencies.\nREC seq=2 t=1.1 PW_WINE64 session_end reason=wine-exit\n");
        CHECK(issue.cause == PC5_CAUSE_NONE, "an assembly a game goes on without isn't a cause: %d", (int)issue.cause);
        /* A Godot 4 game that crashed in Mesa's OpenGL (Mortal Kombat Platinum, #1037): Direct3D 12 by
         * launch options; not when they already ask for a driver, nor for Godot 3 (no Direct3D 12). */
        static const char godot_crash[] =
            "REC seq=194 t=2906.1 STDOUT Godot Engine v4.7.2.stable.official.ed1daf0bf - https://godotengine.org\n"
            "REC seq=261 t=2912.8 WINE wine: Unhandled page fault on read access to 0000000000000070 at address "
            "00000013F46C6967 (thread 007c), handed to the program's own crash handler\n"
            "REC seq=263 t=2912.8 WINE wine: crash report: at L\"libgallium_wgl.dll\"+0x626967\n";
        CHECK(CLASSIFY("mkp", godot_crash) == PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_GODOT_OPENGL,
              "a Godot 4 game's OpenGL crash (#1037): %d %d", (int)issue.problem, (int)issue.cause);
        pc5_log_cause_text(&issue, cause, sizeof(cause));
        CHECK(!strncmp(cause, "Godot's OpenGL crashed", 22) && strstr(cause, "--rendering-driver d3d12"), "in words: %s", cause);
        snprintf(more_text, sizeof(more_text), "REC seq=20 t=2905.0 PW_WINE64 arguments words=4 line=--rendering-method "
                 "forward_plus --rendering-driver vulkan\n%s", godot_crash);
        CHECK(CLASSIFY("mkp", more_text) == PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_NONE,
              "not when its launch options name a driver: %d", (int)issue.cause);
        snprintf(more_text, sizeof(more_text), "REC seq=1 t=1.0 STDOUT Godot Engine v3.5.stable\n%s", strchr(godot_crash, '\n') + 1);
        CHECK(CLASSIFY("g3", more_text) == PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_NONE,
              "nor for Godot 3: %d", (int)issue.cause);
        snprintf(more_text, sizeof(more_text), "REC seq=1 t=1.0 STDOUT Godot Engine v4.2.2.stable\n%s", strchr(godot_crash, '\n') + 1);
        CHECK(CLASSIFY("g42", more_text) == PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_NONE && !issue.godot4,
              "nor for Godot 4.2, which has no Direct3D 12: %d", (int)issue.cause);
        snprintf(more_text, sizeof(more_text), "REC seq=20 t=2905.0 PW_WINE64 arguments words=2 line=--rendering-method "
                 "gl_compatibility\n%s", godot_crash);
        CHECK(CLASSIFY("mkp", more_text) == PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_NONE,
              "nor when they name a rendering method: %d", (int)issue.cause);
        /* What a session changes of how PC5 starts it: Direct3D 12 after the OpenGL crash ... */
        (void)CLASSIFY("mkp", godot_crash);
        CHECK(issue.godot4 && pc5_godot_after(&issue, PC5_GODOT_AS_IT_IS) == PC5_GODOT_D3D12, "an OpenGL crash: Direct3D 12");
        CHECK(pc5_godot_after(&issue, PC5_GODOT_OPENGL_AGAIN) == PC5_GODOT_OPENGL_AGAIN, "not again once it didn't start");
        /* ... OpenGL again when Direct3D 12 as PC5 gave it crashed before showing anything ... */
        snprintf(more_text, sizeof(more_text),
                 "REC seq=20 t=10.0 PW_WINE64 arguments words=4 line=" PC5_GODOT_D3D12_OPTIONS "\n"
                 "REC seq=21 t=10.1 PC5 Godot: d3d12 after an OpenGL crash\n"
                 "REC seq=22 t=10.5 STDOUT Godot Engine v4.7.2.stable.official\n"
                 "REC seq=23 t=14.0 WINE wine: Unhandled page fault on read access to 0000000000000000 at address "
                 "00000013F46C6967 (thread 007c)\n");
        CHECK(CLASSIFY("mkp", more_text) == PC5_LOG_GAME_CRASHED && issue.cause == PC5_CAUSE_NONE &&
                  pc5_godot_after(&issue, PC5_GODOT_D3D12) == PC5_GODOT_OPENGL_AGAIN,
              "Direct3D 12 that didn't start: OpenGL again (%d %d)", (int)issue.problem, (int)issue.cause);
        CHECK(pc5_godot_after(&issue, PC5_GODOT_AS_IT_IS) == PC5_GODOT_AS_IT_IS, "only Direct3D 12 PC5 gave it");
        /* ... but not for a crash after it showed the game for minutes, nor one of the player's options. */
        snprintf(more_text, sizeof(more_text),
                 "REC seq=20 t=10.0 PW_WINE64 arguments words=4 line=" PC5_GODOT_D3D12_OPTIONS "\n"
                 "REC seq=22 t=10.5 STDOUT Godot Engine v4.7.2.stable.official\n"
                 "REC seq=30 t=20.0 PW_WINE64 alive frames=1 shown=600 vk_shown=600\n"
                 "REC seq=40 t=400.0 WINE wine: Unhandled page fault on read access to 0000000000000000 at address "
                 "00000013F46C6967 (thread 007c)\n");
        CHECK(CLASSIFY("mkp", more_text) == PC5_LOG_GAME_CRASHED && issue.shown &&
                  pc5_godot_after(&issue, PC5_GODOT_D3D12) == PC5_GODOT_D3D12,
              "a crash after minutes of Direct3D 12 keeps it");
        snprintf(more_text, sizeof(more_text),
                 "REC seq=20 t=10.0 PW_WINE64 arguments words=2 line=--rendering-driver d3d12\n"
                 "REC seq=23 t=14.0 WINE wine: Unhandled page fault on read access to 0000000000000000 at address "
                 "00000013F46C6967 (thread 007c)\n");
        CHECK(CLASSIFY("mkp", more_text) == PC5_LOG_GAME_CRASHED &&
                  pc5_godot_after(&issue, PC5_GODOT_D3D12) == PC5_GODOT_D3D12, "the player's own Direct3D 12 isn't PC5's");
        /* A direct system call with Direct system calls off: the console's kernel messages say so,
         * for the process the log's first line names (Persona 4 Arena Ultimax, #1038). */
        {
            static const char sud_off[] = "REC seq=71 t=2512.8 WINE wine-ps5: kstuff SUD off: the game's Direct system calls "
                                          "option is off\nREC seq=173 t=2514.1 WINE wine-ps5: sgdt at 144055dfb emulated\n";
            static const char kernel[] = "--- read when PC5 opened again\n"
                                         "PPRBUG-22859: the process pid=1 directly issued a syscall 54 at 0x1491608a6\n"
                                         "# exception: 0xa002030a (SYSTEM_ILLEGAL_FUNCTION_CALL)\n";
            CHECK(CLASSIFY("p4u2", sud_off) == PC5_LOG_NO_PICTURE && issue.cause == PC5_CAUSE_NONE, "the log alone: %d %d",
                  (int)issue.problem, (int)issue.cause);
            pc5_log_kernel_cause(text, strlen(text), kernel, strlen(kernel), &issue);
            CHECK(issue.cause == PC5_CAUSE_DIRECT_CALLS, "with the kernel's messages: %d", (int)issue.cause);
            pc5_log_cause_text(&issue, cause, sizeof(cause));
            CHECK(!strncmp(cause, "direct system calls: ", 21) && strstr(cause, "kstuff-ng with SUD"), "in words: %s", cause);
            CLASSIFY("p4u2", sud_off);
            pc5_log_kernel_cause(text, strlen(text), kernel + 31, 30, &issue);
            CHECK(issue.cause == PC5_CAUSE_NONE, "not without the kernel's line: %d", (int)issue.cause);
            static const char other[] = "PPRBUG-22859: the process pid=12 directly issued a syscall 54 at 0x1\n";
            CLASSIFY("p4u2", sud_off);
            pc5_log_kernel_cause(text, strlen(text), other, strlen(other), &issue);
            CHECK(issue.cause == PC5_CAUSE_NONE, "nor for another process: %d", (int)issue.cause);
            CLASSIFY("p4u2", "REC seq=71 t=2512.8 WINE wine-ps5: kstuff SUD enable rc=0 caps=0x3\n");
            pc5_log_kernel_cause(text, strlen(text), kernel, strlen(kernel), &issue);
            CHECK(issue.cause == PC5_CAUSE_NONE, "nor with Direct system calls on: %d", (int)issue.cause);
        }
    }
    /* The firmware a report names: the kernel's own, with the number libkernel answered beside it. */
    CHECK(CLASSIFY("gtaiv", "REC seq=1 t=1.0 PC5 system firmware=13.60 firmware_version=0x13590001 reported=13.59 "
                            "data_free=1.0GB version=1.8.3\n") != PC5_LOG_PC5_PROBLEM && !strcmp(issue.firmware, "13.60"),
          "the kernel's firmware: %s", issue.firmware);
#undef CLASSIFY
    {
        char firmware[16];
        CHECK(!pc5_firmware_from_kernel("FreeBSD 11.0-RELEASE #1 r229358/releases/13.60: Thu Sep 10 2026\n"
                                        "    builder@ps5:/build\n", firmware, sizeof(firmware)) &&
              !strcmp(firmware, "13.60"), "kern.version's release: %s", firmware);
        CHECK(!pc5_firmware_from_kernel("r1/releases/9.00", firmware, sizeof(firmware)) && !strcmp(firmware, "9.00"),
              "at the end of the text, one digit before the point: %s", firmware);
        CHECK(!pc5_firmware_from_kernel("r1/releases/09.60:", firmware, sizeof(firmware)) && !strcmp(firmware, "9.60"),
              "a leading zero, as libkernel's number reads: %s", firmware);
        CHECK(!pc5_firmware_from_kernel("releases/ releases/x releases/12.4000 releases/12.40", firmware, sizeof(firmware)) &&
              !strcmp(firmware, "12.40"), "the first one that is a version: %s", firmware);
        CHECK(pc5_firmware_from_kernel("FreeBSD 11.0 r1/head", firmware, sizeof(firmware)) &&
              pc5_firmware_from_kernel("releases/13", firmware, sizeof(firmware)) &&
              pc5_firmware_from_kernel("releases/13.60.1", firmware, sizeof(firmware)) &&
              pc5_firmware_from_kernel("", firmware, sizeof(firmware)), "no release named");
    }

    path(root_dir, sizeof(root_dir), "%s/logs-root", work);
    path(logs, sizeof(logs), "%s/logs", root_dir);
    pc5_mkdirs(logs);
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "2\n");                                     /* session 1 is the one running */
    /* A long session whose crash came early: the crash in its own part, the game's crash
     * handler logging on after it. Every part repeats the session's first line, the time it
     * began among it. */
    log_file(logs, "session-0.crash.log", "gtaiv", now - 600, crash);
    log_file(logs, "session-0.log", "gtaiv", now - 600, "REC seq=7 t=130.600 WINE its crash handler waits\n");
    log_file(logs, "session-0.previous.log", "gtaiv", now - 600, "REC seq=1 t=1.0 earlier\n");
    log_file(logs, "session-0.start.log", "gtaiv", now - 600, "REC seq=1 t=1.0 how it began\n");
    /* What GTA IV wrote while it ran (its session: now - 600 for 30 seconds), and what it didn't. */
    path(drive, sizeof(drive), "%s/prefixes/gtaiv/drive_c", root_dir);
    path(file, sizeof(file), "%s/users/prospero/Documents/Rockstar Games/GTA IV/log.txt", drive);
    file_at(file, "GTA IV's own log\n", now - 590);
    path(file, sizeof(file), "%s/users/prospero/AppData/Local/Temp/1234/crash.xml", drive);
    file_at(file, "<crashreport/>\n", now - 575);
    /* A game's log larger than PC5 keeps: how it began and how it ended (Cinderia's Player.log
     * named its graphics at its start). */
    {
        size_t big = 3u << 20;
        char *text = malloc(big + 1);
        memset(text, 'x', big);
        memcpy(text, "BEGIN\n", 6);
        memcpy(text + big - 4, "END\n", 4);
        text[big] = 0;
        path(file, sizeof(file), "%s/users/prospero/AppData/LocalLow/Studio/Game/Player.log", drive);
        file_at(file, text, now - 585);
        free(text);
    }
    path(file, sizeof(file), "%s/users/prospero/Documents/Rockstar Games/GTA IV/old.log", drive);
    file_at(file, "from yesterday\n", now - 86400);
    path(file, sizeof(file), "%s/users/prospero/Documents/Rockstar Games/GTA IV/save.dat", drive);
    file_at(file, "a save\n", now - 590);
    path(file, sizeof(file), "%s/Games/GTA IV/crash.dmp", drive);
    file_at(file, "MDMP", now - 580);
    path(file, sizeof(file), "%s/Games/Other/other.log", drive);
    file_at(file, "another game's\n", now - 590);
    /* What PC5 saw of Steam when it started (pc5_steam_check_keep): in about.txt. */
    path(file, sizeof(file), "%s/prefixes/gtaiv/pc5/steam-check.txt", root_dir);
    write_text(file, "  App ID the emulator has: none (no steam_appid.txt in the game's folder)\n");
    /* A long session: its newest part alone looks like a game that closed within a
     * minute without a picture; how it began says otherwise. */
    log_file(logs, "session-2.start.log", "longplay", now - 4000, "REC seq=1 t=1.0 display released to vulkan\n");
    log_file(logs, "session-2.log", "longplay", now - 4000, "REC seq=900 t=5000.0 PW_WINE64 alive\n"
             "REC seq=901 t=5010.0 PW_WINE64 session_end reason=wine-exit\n");
    log_file(logs, "session-7.start.log", "blur", now - 3050, "REC seq=1 t=1.0 began\n");
    log_file(logs, "session-1.log", "launcher", now - 10, pc5_fine);
    log_file(logs, "session-7.log", "blur", now - 3000, played);
    log_file(logs, "session-6.log", "launcher", now - 3100, pc5_fine);
    log_file(logs, "session-5.log", "quick", now - 2000, quick);
    log_file(logs, "session-4.log", "launcher", now - 1000, pc5_problem);
    log_file(logs, "session-3.log", "launcher", now - 500, "REC seq=1 t=1.0 PC5 start version=1.0.0\n");
    path(file, sizeof(file), "%s/pc5/crash-3.txt", root_dir);
    write_text(file, "signal 11\n");
    log_file(logs, "issue-2026-10-01_10-00_old.log", "old", now - 20 * 86400, crash);
    log_file(logs, "log-2026-10-20_10-00_blur.zip", "blur", now - 5 * 86400, "an older one of Blur's that went well\n");
    {
        struct timeval old[2] = { { (time_t)(now - 10 * 86400), 0 }, { (time_t)(now - 10 * 86400), 0 } };
        path(file, sizeof(file), "%s/issue-2026-10-01_10-00_old.log", logs);
        utimes(file, old);
    }
    {
        /* The running session's log, for the web page before PC5 closes (#1133). */
        Pc5Buf now_log = { 0 };
        CHECK(!pc5_logs_current(root_dir, &now_log) && pc5_buf_terminate(&now_log) == 0 &&
                  strstr((char *)now_log.data, "profile=launcher") && strstr((char *)now_log.data, "time=") ,
              "the running session's log");
        pc5_buf_free(&now_log);
    }
    int issues = pc5_logs_tidy(root_dir, 0, now, 3600, &issue);
    CHECK(issues == 4, "four sessions with a problem: %d", issues);
    path(file, sizeof(file), "%s/session-1.log", logs);
    CHECK(pc5_is_file(file), "the running session stays");
    path(file, sizeof(file), "%s/session-7.log", logs);
    CHECK(!pc5_exists(file), "a game that went well: its session filed");
    path(file, sizeof(file), "%s/session-7.start.log", logs);
    CHECK(!pc5_exists(file), "with how it began");
    path(file, sizeof(file), "%s/log-2026-10-22_20-22_blur.zip", logs);
    CHECK(pc5_is_file(file), "kept as the game's newest log, though it went well");
    CHECK(!zip_names(file, names, sizeof(names)) && strstr(names, "log-2026-10-22_20-22_blur.log\n") &&
          strstr(names, "log-2026-10-22_20-22_blur-start.log\n") && strstr(names, "about.txt\n"), "its parts: %s", names);
    path(file, sizeof(file), "%s/log-2026-10-20_10-00_blur.zip", logs);
    CHECK(!pc5_exists(file), "Blur's older one that went well: deleted");
    path(file, sizeof(file), "%s/log-2026-10-22_20-06_longplay.zip", logs);
    CHECK(pc5_is_file(file), "a long session read from how it began: went well, kept as the newest");
    path(file, sizeof(file), "%s/session-6.log", logs);
    CHECK(!pc5_exists(file), "PC5 that went well: deleted");
    CHECK(count_entries(logs, "log-") == 2, "only games' logs that went well: %d", count_entries(logs, "log-"));
    path(file, sizeof(file), "%s/issue-2026-10-01_10-00_old.log", logs);
    CHECK(!pc5_exists(file), "older than a week: deleted");
    path(file, sizeof(file), "%s/pc5/crash-3.txt", root_dir);
    CHECK(!pc5_exists(file), "the crash marker is used once");
    CHECK(count_entries(logs, "issue-") == 4 && count_entries(logs, "session-") == 1, "kept as one zip each: %d",
          count_entries(logs, "issue-"));
    CHECK(issue.problem == PC5_LOG_CRASHED && strstr(issue.file, "/logs/issue-") && strstr(issue.file, "_launcher.zip"),
          "the newest: %d %s", (int)issue.problem, issue.file);
    path(file, sizeof(file), "%s/issue-2026-10-22_21-03_gtaiv.zip", logs);   /* local time: UTC+1 */
    CHECK(pc5_is_file(file), "the crash kept with the game's name and when it began");
    CHECK(!zip_names(file, names, sizeof(names)) && strstr(names, "issue-2026-10-22_21-03_gtaiv.log\n") &&
          strstr(names, "issue-2026-10-22_21-03_gtaiv-earlier.log\n") && strstr(names, "issue-2026-10-22_21-03_gtaiv-start.log\n") &&
          strstr(names, "issue-2026-10-22_21-03_gtaiv-crash.log\n") && strstr(names, "about.txt\n"),
          "with its parts, the one with the crash among them: %s", names);
    CHECK(strstr(names, "game/users/prospero/Documents/Rockstar Games/GTA IV/log.txt\n") &&
          strstr(names, "game/users/prospero/AppData/Local/Temp/1234/crash.xml\n") && strstr(names, "game/Games/GTA IV/crash.dmp\n"),
          "and the game's own log, crash report and dump: %s", names);
    {
        static char about[64 * 1024];
        CHECK(!zip_text(file, "about.txt", about, sizeof(about)) &&
                  strstr(about, "\nSteam, as PC5 saw it when the game started:\n"
                                "  App ID the emulator has: none (no steam_appid.txt in the game's folder)\n"),
              "about.txt says what PC5 saw of Steam: %s", about);
        CHECK(strstr(about, "\nLaunch options: "), "and the launch options it was given: %s", about);
        CHECK(strstr(about, "\nWhat the log shows:\n") && strstr(about, "  Its crash was a page fault near address 0: a null pointer.\n"),
              "and what its log shows: %s", about);
        CHECK(strstr(about, "Player.log (") && strstr(about, ", its first 256 KB and last 1.75 MB)\n"), "a big log's start and end: %s", about);
        static char player[(2u << 20) + 256];
        CHECK(!zip_text(file, "game/users/prospero/AppData/LocalLow/Studio/Game/Player.log", player, sizeof(player)) &&
                  !strncmp(player, "BEGIN\n", 6) && strstr(player, "\n[... PC5 left out ") &&
                  strlen(player) > (2u << 20) && strlen(player) < (2u << 20) + 128 && !strcmp(player + strlen(player) - 4, "END\n"),
              "its first 256 KB and last 1.75 MB kept: %zu", strlen(player));
    }
    CHECK(!strstr(names, "old.log") && !strstr(names, "save.dat") && !strstr(names, "other.log"),
          "not what it wrote another time, a save, or another game's");
    path(file, sizeof(file), "%s/session-0.start.log", logs);
    CHECK(!pc5_exists(file), "its session's parts are in the zip, not beside it");
    path(file, sizeof(file), "%s/session-0.crash.log", logs);
    CHECK(!pc5_exists(file), "the crash's part too");
    CHECK(!pc5_logs_newest(root_dir, "gtaiv", file, sizeof(file)) && strstr(file, "issue-2026-10-22_21-03_gtaiv.zip"),
          "GTA IV's newest log: %s", file);
    CHECK(!pc5_logs_newest(root_dir, "blur", file, sizeof(file)) && strstr(file, "log-2026-10-22_20-22_blur.zip"),
          "Blur's: %s", file);
    CHECK(pc5_logs_newest(root_dir, "nothing", file, sizeof(file)) == -1, "none for a game never played");
    /* Keep all: one that went well is kept too, as log-..., PC5's own among them. */
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "3\n");
    log_file(logs, "session-0.log", "blur", now - 100, played);
    CHECK(pc5_logs_tidy(root_dir, 1, now, 0, NULL) == 0 && count_entries(logs, "log-") == 4, "keep all: %d",
          count_entries(logs, "log-"));   /* both of Blur's, longplay's and PC5's session before it */
    /* The console's kernel messages kept with a session say what its log can't: a direct system
     * call with Direct system calls off, in about.txt and the problem PC5 shows (#1038). */
    path(root_dir, sizeof(root_dir), "%s/logs-root-kernel", work);
    path(logs, sizeof(logs), "%s/logs", root_dir);
    pc5_mkdirs(logs);
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "2\n");
    log_file(logs, "session-0.log", "p4u2", now - 600,
             "REC seq=71 t=2512.8 WINE wine-ps5: kstuff SUD off: the game's Direct system calls option is off\n"
             "REC seq=173 t=2514.1 WINE wine-ps5: sgdt at 144055dfb emulated\n");
    path(file, sizeof(file), "%s/session-0.kernel.log", logs);
    write_text(file, "PPRBUG-22859: the process pid=276 directly issued a syscall 54 at 0x1491608a6\n");
    CHECK(pc5_logs_tidy(root_dir, 0, now, 0, &issue) == 1 && issue.cause == PC5_CAUSE_DIRECT_CALLS,
          "a direct system call from the kernel's messages: %d", (int)issue.cause);
    {
        static char about[64 * 1024];
        CHECK(!pc5_logs_newest(root_dir, "p4u2", file, sizeof(file)) && !zip_text(file, "about.txt", about, sizeof(about)) &&
                  strstr(about, "\nLikely cause: direct system calls: "),
              "in about.txt: %s", about);
    }
    /* A Godot 4 game whose OpenGL crashed (#1037): PC5 starts it with Direct3D 12 from then on,
     * and says so; when that doesn't start either, with OpenGL again, once. */
    path(root_dir, sizeof(root_dir), "%s/logs-root-godot", work);
    path(logs, sizeof(logs), "%s/logs", root_dir);
    pc5_mkdirs(logs);
    path(file, sizeof(file), "%s/prefixes/mkp/pc5", root_dir);
    pc5_mkdirs(file);
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "4\n");
    log_file(logs, "session-0.log", "mkp", now - 900,
             "REC seq=194 t=2906.1 STDOUT Godot Engine v4.7.2.stable.official.ed1daf0bf - https://godotengine.org\n"
             "REC seq=261 t=2912.8 WINE wine: Unhandled page fault on read access to 0000000000000070 at address "
             "00000013F46C6967 (thread 007c), handed to the program's own crash handler\n"
             "REC seq=263 t=2912.8 WINE wine: crash report: at L\"libgallium_wgl.dll\"+0x626967\n");
    CHECK(pc5_logs_tidy(root_dir, 0, now, 0, &issue) == 1 && issue.cause == PC5_CAUSE_GODOT_OPENGL &&
              pc5_godot_drawing(root_dir, "mkp") == PC5_GODOT_D3D12,
          "an OpenGL crash: Direct3D 12 from now on (%d)", (int)issue.cause);
    {
        static char about[64 * 1024];
        CHECK(!pc5_logs_newest(root_dir, "mkp", file, sizeof(file)) && !zip_text(file, "about.txt", about, sizeof(about)) &&
                  strstr(about, "\nLikely cause: Godot's OpenGL crashed: ") && strstr(about, "Direct3D 12 from now on"),
              "in about.txt: %s", about);
    }
    log_file(logs, "session-1.log", "mkp", now - 600,
             "REC seq=20 t=10.0 PW_WINE64 arguments words=4 line=" PC5_GODOT_D3D12_OPTIONS "\n"
             "REC seq=21 t=10.1 PC5 Godot: d3d12 after an OpenGL crash\n"
             "REC seq=22 t=10.5 STDOUT Godot Engine v4.7.2.stable.official\n"
             "REC seq=23 t=14.0 WINE wine: Unhandled page fault on read access to 0000000000000000 at address "
             "00000013F46C6967 (thread 007c)\n");
    CHECK(pc5_logs_tidy(root_dir, 0, now, 0, &issue) == 1 && issue.cause == PC5_CAUSE_GODOT_D3D12 &&
              pc5_godot_drawing(root_dir, "mkp") == PC5_GODOT_OPENGL_AGAIN,
          "Direct3D 12 didn't start: OpenGL again (%d)", (int)issue.cause);
    {
        static char about[64 * 1024];
        CHECK(!pc5_logs_newest(root_dir, "mkp", file, sizeof(file)) && !zip_text(file, "about.txt", about, sizeof(about)) &&
                  strstr(about, "\nLikely cause: Godot's Direct3D 12 didn't start: ") &&
                  strstr(about, "  PC5 Godot: d3d12 after an OpenGL crash.\n"),
              "in about.txt: %s", about);
    }
    log_file(logs, "session-2.log", "mkp", now - 300,
             "REC seq=21 t=10.1 PC5 Godot: OpenGL again, as d3d12 didn't start either\n"
             "REC seq=194 t=2906.1 STDOUT Godot Engine v4.7.2.stable.official\n"
             "REC seq=263 t=2912.8 WINE wine: Unhandled page fault on read access to 0000000000000070 at address "
             "00000013F46C6967 (thread 007c)\nREC seq=264 t=2912.8 WINE wine: crash report: at L\"libgallium_wgl.dll\"+0x626967\n");
    CHECK(pc5_logs_tidy(root_dir, 0, now, 0, &issue) == 1 && issue.cause == PC5_CAUSE_GODOT_D3D12 &&
              pc5_godot_drawing(root_dir, "mkp") == PC5_GODOT_OPENGL_AGAIN,
          "OpenGL's crash again: no going back and forth (%d)", (int)issue.cause);
    /* A crash from before the update (#1037): an earlier PC5 kept its log, without godot.txt. PC5
     * reads it at the game's next start and starts it with Direct3D 12 then: no crash more. */
    path(root_dir, sizeof(root_dir), "%s/logs-root-godot-before", work);
    path(logs, sizeof(logs), "%s/logs", root_dir);
    pc5_mkdirs(logs);
    static const char *const before_ids[] = { "mkb", "g42", "own", "fine" };
    for (int i = 0; i < 4; i++) {
        path(file, sizeof(file), "%s/prefixes/%s/pc5", root_dir, before_ids[i]);
        pc5_mkdirs(file);
    }
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "5\n");
    static const char godot_before[] =
        "REC seq=194 t=2906.1 STDOUT Godot Engine v4.7.2.stable.official.ed1daf0bf - https://godotengine.org\n"
        "REC seq=261 t=2912.8 WINE wine: Unhandled page fault on read access to 0000000000000070 at address "
        "00000013F46C6967 (thread 007c), handed to the program's own crash handler\n"
        "REC seq=263 t=2912.8 WINE wine: crash report: at L\"libgallium_wgl.dll\"+0x626967\n";
    log_file(logs, "session-0.log", "mkb", now - 1200, godot_before);
    log_file(logs, "session-1.log", "g42", now - 1100,
             "REC seq=194 t=2906.1 STDOUT Godot Engine v4.2.2.stable.official\n"
             "REC seq=261 t=2912.8 WINE wine: Unhandled page fault on read access to 0000000000000070 at address "
             "00000013F46C6967 (thread 007c)\nREC seq=263 t=2912.8 WINE wine: crash report: at L\"libgallium_wgl.dll\"+0x626967\n");
    static char own_text[1024];
    snprintf(own_text, sizeof(own_text), "REC seq=20 t=2905.0 PW_WINE64 arguments words=2 line=--rendering-method "
             "gl_compatibility\n%s", godot_before);
    log_file(logs, "session-2.log", "own", now - 1000, own_text);
    log_file(logs, "session-3.log", "fine", now - 900, godot_before);
    CHECK(pc5_logs_tidy(root_dir, 0, now, 0, &issue) == 4, "four crashes kept");
    /* As an earlier PC5 left them: their logs, and no godot.txt. */
    for (int i = 0; i < 4; i++) CHECK(!pc5_godot_drawing_set(root_dir, before_ids[i], PC5_GODOT_AS_IT_IS), "no godot.txt");
    /* "fine" played well since, in OpenGL: that newer log is the one PC5 reads. */
    log_file(logs, "session-4.log", "fine", now - 300,
             "REC seq=1 t=100.000 PW_WINE64 args argc=3 mode=game profile=fine\n"
             "REC seq=2 t=101.000 STDOUT Godot Engine v4.7.2.stable.official\n"
             "REC seq=3 t=900.000 PW_WINE64 alive tick=46800 sink_calls=1 frames_put=2 shown=0 rejected=0 vk_shown=40000\n"
             "REC seq=4 t=901.000 PW_WINE64 session_end reason=wine-exit\n");
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "6\n");
    CHECK(pc5_logs_tidy(root_dir, 0, now, 0, &issue) == 0, "a session that went well");
    CHECK(pc5_godot_earlier(root_dir, "mkb") == 1 && pc5_godot_drawing(root_dir, "mkb") == PC5_GODOT_D3D12,
          "a Godot OpenGL crash from before the update: Direct3D 12 at this start");
    {
        char godot[PC5_PATH];
        Pc5Buf kept = { 0 };
        path(godot, sizeof(godot), "%s/prefixes/mkb/pc5/godot.txt", root_dir);
        CHECK(!pc5_read_file(godot, &kept, 4096) && pc5_buf_put(&kept, "", 1) == 0 &&
                  strstr((const char *)kept.data, "its log from before: issue-") && strstr((const char *)kept.data, "\nd3d12\n"),
              "godot.txt names the log: %s", kept.data ? (const char *)kept.data : "");
        pc5_buf_free(&kept);
    }
    CHECK(pc5_godot_earlier(root_dir, "mkb") == 0 && pc5_godot_drawing(root_dir, "mkb") == PC5_GODOT_D3D12,
          "once decided, it isn't read again");
    CHECK(!pc5_godot_drawing_set(root_dir, "mkb", PC5_GODOT_OPENGL_AGAIN) && pc5_godot_earlier(root_dir, "mkb") == 0 &&
              pc5_godot_drawing(root_dir, "mkb") == PC5_GODOT_OPENGL_AGAIN,
          "OpenGL again stays: no going back and forth");
    CHECK(pc5_godot_earlier(root_dir, "g42") == 0 && pc5_godot_drawing(root_dir, "g42") == PC5_GODOT_AS_IT_IS,
          "not Godot 4.2, which has no Direct3D 12");
    CHECK(pc5_godot_earlier(root_dir, "own") == 0 && pc5_godot_drawing(root_dir, "own") == PC5_GODOT_AS_IT_IS,
          "not when the player's options named a drawing");
    CHECK(pc5_godot_earlier(root_dir, "fine") == 0 && pc5_godot_drawing(root_dir, "fine") == PC5_GODOT_AS_IT_IS,
          "not a game that crashed in OpenGL before but went well since");
    CHECK(pc5_godot_earlier(root_dir, "nothing") == 0 && pc5_godot_drawing(root_dir, "nothing") == PC5_GODOT_AS_IT_IS,
          "not a game without logs");
}

static void test_cover_fill(void)
{
    Pc5Image wide, cover;
    CHECK(!pc5_image_new(&wide, 900, 400), "picture");
    for (size_t i = 0; i < 900u * 400u; i++) wide.px[i] = 0xff3366ccu;
    CHECK(!pc5_cover_compose(&wide, &cover) && cover.w == PC5_COVER_WIDTH && cover.h == PC5_COVER_HEIGHT, "composed");
    int bands = 0;
    for (int y = 0; y < cover.h; y += 7)
        for (int x = 0; x < cover.w; x += 7) {
            uint32_t p = cover.px[(size_t)y * (size_t)cover.w + (size_t)x];
            int dr = (int)((p >> 16) & 255) - 0x33, dg = (int)((p >> 8) & 255) - 0x66, db = (int)(p & 255) - 0xcc;
            bands += abs(dr) > 2 || abs(dg) > 2 || abs(db) > 2;
        }
    CHECK(!bands, "a wide picture fills the cover: %d pixels differ", bands);
    pc5_image_free(&wide);
    pc5_image_free(&cover);
}

/* ---- in a game: the controller, the loading screen, the counter -------------------------------- */

static struct {
    uint32_t light;
    int lights, resets, cursors;
    Pc5Trigger l2, r2;
    int triggers;
    uint32_t cursor_image[64 * 64];
    uint32_t cursor_x, cursor_y;
    int magnify_calls, magnified, magnify_rc;
    int handle;                   /* the controller the last light bar or triggers call went to */
} pad_seen;

static struct { int calls, result, result_120, width, height, hz120, calls_120; } hdmi_seen;
static int fake_hdmi_ultrawide(int width, int height, int hz120)
{
    hdmi_seen.calls++;
    hdmi_seen.width = width;
    hdmi_seen.height = height;
    hdmi_seen.hz120 = hz120;
    if (hz120) hdmi_seen.calls_120++;
    return hz120 ? hdmi_seen.result_120 : hdmi_seen.result;
}

static int fake_light(int handle, uint32_t rgb) { pad_seen.handle = handle; pad_seen.light = rgb; pad_seen.lights++; return 0; }
static int fake_light_reset(int handle) { pad_seen.handle = handle; pad_seen.resets++; return 0; }
static int fake_triggers(int handle, const Pc5Trigger *l2, const Pc5Trigger *r2)
{
    pad_seen.handle = handle;
    pad_seen.l2 = *l2;
    pad_seen.r2 = *r2;
    pad_seen.triggers++;
    return 0;
}
static int fake_cursor(int videoout, const uint32_t *image, uint32_t x, uint32_t y)
{
    (void)videoout;
    if (image) memcpy(pad_seen.cursor_image, image, sizeof(pad_seen.cursor_image));
    pad_seen.cursor_x = x;
    pad_seen.cursor_y = y;
    pad_seen.cursors++;
    return 0;
}
static int fake_cursor_magnify(int videoout, int on)
{
    (void)videoout;
    pad_seen.magnify_calls++;
    pad_seen.magnified = on;
    return pad_seen.magnify_rc;
}

/* The overlay's numbers: a process that has used 4 of 16 CPUs since, a
 * CPU at 61 degrees, a chip whose sensor can't be read, 5.1 of 12.5 GiB. */
static struct { uint64_t cpu_us; int soc_rc; int memory_rc; } measured;
static uint64_t fake_cpu_time_us(void) { return measured.cpu_us; }
static unsigned fake_cpu_count(void) { return 16; }
/* The console's own counts: 4 CPUs, CPU 2 the busiest; ticks added between samples. */
static struct { uint64_t busy[4], total[4]; unsigned count; } console_ticks;
static unsigned fake_cpu_ticks(uint64_t *busy, uint64_t *total, unsigned most)
{
    unsigned count = console_ticks.count < most ? console_ticks.count : most;
    memcpy(busy, console_ticks.busy, count * sizeof(*busy));
    memcpy(total, console_ticks.total, count * sizeof(*total));
    return count;
}
/* The title's threads: a game thread, a graphics thread and an idle one, times added between samples. */
static Pc5ThreadTime fake_threads[3] = { { 101, 0, 0, "" }, { 102, 3, 0, "dxvk-cs" }, { 103, 5, 0, "idle" } };
static unsigned fake_thread_times(Pc5ThreadTime *out, unsigned most)
{
    unsigned count = most < 3 ? most : 3;
    memcpy(out, fake_threads, count * sizeof(*out));
    return count;
}
static char thread_line[300];
static void fake_thread_log(const char *line)
{
    if (strstr(line, "PC5 threads=")) snprintf(thread_line, sizeof(thread_line), "%s", line);
}
static int fake_temperature(int sensor, int *celsius)
{
    if (sensor) return measured.soc_rc;
    *celsius = 61;
    return 0;
}
static int fake_memory(uint64_t *used, uint64_t *total)
{
    *used = ((uint64_t)51 << 30) / 10;
    *total = ((uint64_t)125 << 30) / 10;
    return measured.memory_rc;
}

/* The on-screen keyboard: what the console's keyboard is doing, and what PC5 asked of it. */
static struct {
    int opens, closes, open_rc, state, accept;
    uint32_t capacity;
    uint16_t *buffer;
    char log[512];
} ime_seen;
static int fake_keyboard_open(uint16_t *buffer, uint32_t capacity)
{
    ime_seen.opens++;
    ime_seen.buffer = buffer;
    ime_seen.capacity = capacity;
    if (!ime_seen.open_rc) ime_seen.state = 1;
    return ime_seen.open_rc;
}
static int fake_keyboard_state(void) { return ime_seen.state; }
static int fake_keyboard_close(void)
{
    ime_seen.closes++;
    ime_seen.state = 0;
    return ime_seen.accept;
}
static void fake_keyboard_log(const char *line)
{
    size_t used = strlen(ime_seen.log);
    snprintf(ime_seen.log + used, sizeof(ime_seen.log) - used, "%s\n", line);
}

/* The touchpad clicked with two fingers opens the keyboard, the click stays the
 * keyboard's until released, and accepted text is typed once, in parts. */
static void test_keyboard(void)
{
    enum { CROSS = 0x4000u, TOUCHPAD = 0x100000u };
    const Pc5GameOps ops = { .log = fake_keyboard_log, .keyboard_open = fake_keyboard_open,
                             .keyboard_state = fake_keyboard_state, .keyboard_close = fake_keyboard_close };
    Pc5GameSession game;
    size_t count = 0;
    const uint16_t *text;

    memset(&game, 0, sizeof(game));
    game.ops = ops;
    memset(&ime_seen, 0, sizeof(ime_seen));
    CHECK(pc5_game_keyboard(&game, TOUCHPAD, TOUCHPAD, 0, 1) == 0 && !ime_seen.opens, "a one-finger click is the game's");
    pc5_game_keyboard(&game, 0, 0, TOUCHPAD, 0);
    CHECK(pc5_game_keyboard(&game, TOUCHPAD | CROSS, CROSS, 0, 2) == 0 && !ime_seen.opens, "and so is Cross with two fingers down");
    pc5_game_keyboard(&game, 0, 0, TOUCHPAD | CROSS, 0);
    CHECK(pc5_game_keyboard(&game, TOUCHPAD, TOUCHPAD, 0, 2) == TOUCHPAD && ime_seen.opens == 1 &&
          ime_seen.capacity == PC5_KEYBOARD_TEXT && game.keyboard_open, "a two-finger click: the keyboard opens");
    CHECK(pc5_game_keyboard(&game, TOUCHPAD, 0, 0, 2) == TOUCHPAD, "the click is hidden while held");
    CHECK(pc5_game_keyboard(&game, 0, 0, TOUCHPAD, 0) == TOUCHPAD, "and its release too");
    CHECK(pc5_game_keyboard(&game, 0, 0, 0, 0) == 0 && ime_seen.closes == 0, "then nothing is hidden, the keyboard still open");
    text = pc5_game_keyboard_text(&game, &count);
    CHECK(count == 0, "no text while it is open");
    /* Accepted: "Né😀" (a surrogate pair at the end) */
    static const uint16_t typed[] = { 'N', 0x00e9, 0xd83d, 0xde00, 0 };
    memcpy(ime_seen.buffer, typed, sizeof(typed));
    ime_seen.state = 2;
    ime_seen.accept = 1;
    CHECK(pc5_game_keyboard(&game, 0, 0, 0, 0) == 0 && ime_seen.closes == 1 && !game.keyboard_open, "done: closed once");
    text = pc5_game_keyboard_text(&game, &count);
    CHECK(count == 4 && text[0] == 'N' && text[1] == 0x00e9 && text[3] == 0xde00, "its text, unit by unit: %zu", count);
    pc5_game_keyboard_typed(&game, 3);
    text = pc5_game_keyboard_text(&game, &count);
    CHECK(count == 1 && text[0] == 0xde00, "typed in parts: %zu left", count);
    pc5_game_keyboard_typed(&game, 5);
    text = pc5_game_keyboard_text(&game, &count);
    CHECK(count == 0, "then none");
    pc5_game_keyboard(&game, 0, 0, 0, 0);
    CHECK(ime_seen.closes == 1, "a closed keyboard isn't closed again");
    /* Cancelled: nothing to type. */
    pc5_game_keyboard(&game, TOUCHPAD, TOUCHPAD, 0, 2);
    ime_seen.buffer[0] = 'x';
    ime_seen.state = 2;
    ime_seen.accept = 0;
    pc5_game_keyboard(&game, 0, 0, TOUCHPAD, 0);
    text = pc5_game_keyboard_text(&game, &count);
    CHECK(ime_seen.opens == 2 && ime_seen.closes == 2 && count == 0, "cancelled: nothing typed");
    /* Refused: the click is still the keyboard's, nothing stays open. */
    ime_seen.open_rc = -5;
    CHECK(pc5_game_keyboard(&game, TOUCHPAD, TOUCHPAD, 0, 2) == TOUCHPAD && !game.keyboard_open &&
          ime_seen.opens == 3, "refused: not open");
    CHECK(strstr(ime_seen.log, "PC5 keyboard open rc=0") && strstr(ime_seen.log, "4 characters to type") &&
          strstr(ime_seen.log, "typed 4 characters") && strstr(ime_seen.log, "cancelled") &&
          strstr(ime_seen.log, "refused rc=0xfffffffb"), "the log says each: %s", ime_seen.log);
    /* A game that ends with the keyboard open closes it. */
    ime_seen.open_rc = 0;
    pc5_game_keyboard(&game, 0, 0, TOUCHPAD, 0);
    pc5_game_keyboard(&game, TOUCHPAD, TOUCHPAD, 0, 2);
    pc5_game_end(&game, -1);
    CHECK(ime_seen.closes == 3 && !game.keyboard_open, "the game's end closes it");
    /* No keyboard on this console: the click stays the game's. */
    pc5_game_keyboard(&game, 0, 0, TOUCHPAD, 0);
    game.ops.keyboard_open = NULL;
    CHECK(pc5_game_keyboard(&game, TOUCHPAD, TOUCHPAD, 0, 2) == 0, "without a keyboard, nothing is taken");
    /* The Create button kept from the game (its Create button option): hidden whenever it is
     * held, pressed or released, the touchpad still the game's. */
    pc5_game_keyboard(&game, 0, 0, TOUCHPAD, 0);
    CHECK(pc5_game_keyboard(&game, 0x1u, 0x1u, 0, 0) == 0, "Create is the game's by default");
    game.create_kept = 1;
    CHECK(pc5_game_keyboard(&game, 0x1u | TOUCHPAD, 0x1u, 0, 1) == 0x1u, "kept: Create hidden, the touchpad not");
    CHECK(pc5_game_keyboard(&game, 0, 0, 0x1u, 0) == 0x1u, "and its release too");
}

/* A program that loads Direct3D or Vulkan itself names it in its data: found in ASCII or
 * UTF-16, any case; an installed game noted as drawing with Windows gets its API on its
 * next start. */
static void test_named_libraries(void)
{
    char root[PC5_PATH], from[PC5_PATH], exe[PC5_PATH], file[PC5_PATH], error[PC5_ERROR];
    static char text[4096];
    static const uint8_t wide[] = { 'V', 0, 'u', 0, 'L', 0, 'k', 0, 'A', 0, 'n', 0, '-', 0, '1', 0, '.', 0, 'D', 0, 'L', 0, 'L', 0 };
    Pc5Info info;
    FILE *out;

    path(from, sizeof(from), "%s/launcher.exe", programs);
    CHECK(!(pc5_pe_named_libraries(from) & PC5_IMPORT_DRAWING), "a plain program names none");
    path(root, sizeof(root), "%s/named-root", work);
    path(exe, sizeof(exe), "%s/prefixes/flat/drive_c/Games/Flat/Flat.exe", root);
    copy_file(from, exe);
    if ((out = fopen(exe, "ab"))) {
        fwrite(wide, 1, sizeof(wide), out);
        fclose(out);
    }
    CHECK(pc5_pe_named_libraries(exe) == PC5_IMPORT_VULKAN, "Vulkan in UTF-16: %#x", pc5_pe_named_libraries(exe));
    if ((out = fopen(exe, "ab"))) {
        fwrite("xx\0D3D11.dll", 1, 12, out);
        fclose(out);
    }
    CHECK(pc5_pe_named_libraries(exe) == (PC5_IMPORT_VULKAN | PC5_IMPORT_D3D11), "and D3D11 in ASCII");
    memset(&info, 0, sizeof(info));
    pc5_copy(info.title, sizeof(info.title), "Flat");
    pc5_copy(info.folder, sizeof(info.folder), "Flat");
    pc5_copy(info.exe, sizeof(info.exe), "Flat.exe");
    info.bits = 64;
    info.api = PC5_API_GDI;
    pc5_info_text(&info, text, sizeof(text));
    path(file, sizeof(file), "%s/prefixes/flat/pc5/info.txt", root);
    write_text(file, text);
    path(file, sizeof(file), "%s/profiles/index.txt", root);
    write_text(file, "");
    CHECK(!pc5_profile_refresh(root, "flat", error, sizeof(error)), "refreshed: %s", error);
    CHECK(!pc5_info_read(root, "flat", &info) && info.api == PC5_API_D3D11, "its API kept in its notes: %d", (int)info.api);
    path(file, sizeof(file), "%s/profiles/flat.profile", root);
    {
        Pc5Buf profile = { 0 };
        CHECK(!pc5_read_file(file, &profile, 16384) && !pc5_buf_terminate(&profile) &&
              strstr((char *)profile.data, "graphics = dxvk\n"), "drawn through DXVK now");
        pc5_buf_free(&profile);
    }
    /* A program that names nothing it draws with beside an engine library importing D3DX
     * (d3dx9_43.dll), which loads d3d9.dll itself (WRC Powerslide's Engine.dll): Direct3D 9. */
    {
        char engine[PC5_PATH];
        Pc5PeInfo pe;
        path(engine, sizeof(engine), "%s/d3dx.dll", programs);
        CHECK(!pc5_pe_read(engine, &pe) && pe.dll && (pe.imports & PC5_IMPORT_D3DX9) && !(pe.imports & PC5_IMPORT_DRAWING),
              "D3DX imported, not counted as drawing: %#x", pe.imports);
        CHECK(pc5_pe_d3dx_drawing(PC5_IMPORT_D3DX9) == PC5_IMPORT_D3D9 &&
                  pc5_pe_d3dx_drawing(PC5_IMPORT_D3DX11 | PC5_IMPORT_D3DX9) == (PC5_IMPORT_D3D11 | PC5_IMPORT_D3D9) &&
                  pc5_pe_d3dx_drawing(PC5_IMPORT_D3DX9 | PC5_IMPORT_OPENGL) == 0 && pc5_pe_d3dx_drawing(0) == 0,
              "D3DX's Direct3D only when nothing else draws");
        path(file, sizeof(file), "%s/prefixes/rally/drive_c/Games/Rally/Rally.exe", root);
        copy_file(from, file);
        path(file, sizeof(file), "%s/prefixes/rally/drive_c/Games/Rally/Engine.dll", root);
        copy_file(engine, file);
        memset(&info, 0, sizeof(info));
        pc5_copy(info.title, sizeof(info.title), "Rally");
        pc5_copy(info.folder, sizeof(info.folder), "Rally");
        pc5_copy(info.exe, sizeof(info.exe), "Rally.exe");
        info.bits = 32;
        info.api = PC5_API_GDI;
        pc5_info_text(&info, text, sizeof(text));
        path(file, sizeof(file), "%s/prefixes/rally/pc5/info.txt", root);
        write_text(file, text);
        CHECK(!pc5_profile_refresh(root, "rally", error, sizeof(error)), "refreshed: %s", error);
        CHECK(!pc5_info_read(root, "rally", &info) && info.api == PC5_API_D3D9, "an installed one: Direct3D 9, kept: %d", (int)info.api);
        /* With an OpenGL framework beside it (FNA's): the framework's OpenGL. */
        path(file, sizeof(file), "%s/prefixes/framed/drive_c/Games/Framed/Framed.exe", root);
        copy_file(from, file);
        path(file, sizeof(file), "%s/prefixes/framed/drive_c/Games/Framed/Engine.dll", root);
        copy_file(engine, file);
        path(file, sizeof(file), "%s/prefixes/framed/drive_c/Games/Framed/FNA.dll", root);
        copy_file(from, file);
        pc5_copy(info.title, sizeof(info.title), "Framed");
        pc5_copy(info.folder, sizeof(info.folder), "Framed");
        pc5_copy(info.exe, sizeof(info.exe), "Framed.exe");
        info.api = PC5_API_GDI;
        pc5_info_text(&info, text, sizeof(text));
        path(file, sizeof(file), "%s/prefixes/framed/pc5/info.txt", root);
        write_text(file, text);
        CHECK(!pc5_profile_refresh(root, "framed", error, sizeof(error)) && !pc5_info_read(root, "framed", &info) &&
                  info.api == PC5_API_OPENGL,
              "beside an OpenGL framework: OpenGL, not D3DX's Direct3D: %d", (int)info.api);
    }
}

/* A Java game: a launcher that imports nothing it draws with, a Java runtime beside it. It
 * draws with OpenGL, at install and for one installed before; one made with jpackage gets
 * its app folder in PATH (WINEPATH) so it doesn't start itself again. */
static void test_java(void)
{
    char root[PC5_PATH], from[PC5_PATH], file[PC5_PATH], dir[PC5_PATH], error[PC5_ERROR], winepath[PC5_PATH];
    static char text[4096];
    Pc5Folder *folder = pc5_alloc(sizeof(*folder));
    Pc5Info info;

    if (!folder) return;
    path(from, sizeof(from), "%s/launcher.exe", programs);
    path(dir, sizeof(dir), "%s/stubs/Pixel Dungeon", work);
    path(file, sizeof(file), "%s/Pixel Dungeon.exe", dir);
    copy_file(from, file);
    CHECK(!pc5_folder_inspect(dir, "Pixel Dungeon", folder) && folder->exe_count && !folder->exes[0].java &&
          pc5_folder_api(folder, 0) == PC5_API_GDI, "without a runtime: Windows' own drawing");
    CHECK(!pc5_java_beside(dir), "no runtime beside it");
    path(file, sizeof(file), "%s/Runtime/BIN/Server/JVM.dll", dir);
    copy_file(from, file);
    CHECK(pc5_java_beside(dir), "a runtime beside it, names in any case");
    CHECK(!pc5_folder_inspect(dir, "Pixel Dungeon", folder) && folder->exe_count && folder->exes[0].java &&
          !strcmp(folder->exes[0].path, "Pixel Dungeon.exe") && pc5_folder_api(folder, 0) == PC5_API_OPENGL,
          "with one: OpenGL (%s, %d)", folder->exe_count ? folder->exes[0].path : "", (int)pc5_folder_api(folder, 0));
    /* A runtime elsewhere in the folder (a tool's) isn't the game's: not beside its program. */
    {
        char other[PC5_PATH];
        path(other, sizeof(other), "%s/stubs/Tooled", work);
        path(file, sizeof(file), "%s/Tooled.exe", other);
        copy_file(from, file);
        path(file, sizeof(file), "%s/tools/editor/jre64/bin/server/jvm.dll", other);
        copy_file(from, file);
        CHECK(!pc5_folder_inspect(other, "Tooled", folder) && folder->exe_count && !folder->exes[0].java &&
              pc5_folder_api(folder, 0) == PC5_API_GDI, "a tool's runtime: not a Java game");
    }
    /* A library beside the program that draws comes first, at install and at start. */
    {
        char beside[PC5_PATH], engine[PC5_PATH];
        path(beside, sizeof(beside), "%s/stubs/Engined", work);
        path(file, sizeof(file), "%s/Engined.exe", beside);
        copy_file(from, file);
        path(engine, sizeof(engine), "%s/engine.dll", programs);
        path(file, sizeof(file), "%s/engine.dll", beside);
        copy_file(engine, file);
        path(file, sizeof(file), "%s/jre/bin/server/jvm.dll", beside);
        copy_file(from, file);
        CHECK(!pc5_folder_inspect(beside, "Engined", folder) && folder->exe_count && folder->exes[0].java &&
              pc5_folder_api(folder, 0) == PC5_API_D3D12, "its library's Direct3D 12 first: %d", (int)pc5_folder_api(folder, 0));
        CHECK(pc5_dll_imports_in(beside) & PC5_IMPORT_D3D12, "the library's imports");
    }
    /* A library beside the program that imports D3DX and loads its Direct3D itself (WRC
     * Powerslide's Engine.dll): that Direct3D. Elsewhere in the folder (a tool's), it isn't. */
    {
        char rally[PC5_PATH], engine[PC5_PATH];
        path(engine, sizeof(engine), "%s/d3dx.dll", programs);
        path(rally, sizeof(rally), "%s/stubs/Rally", work);
        path(file, sizeof(file), "%s/Rally.exe", rally);
        copy_file(from, file);
        path(file, sizeof(file), "%s/tools/editor/Engine.dll", rally);
        copy_file(engine, file);
        CHECK(!pc5_folder_inspect(rally, "Rally", folder) && folder->exe_count && pc5_folder_api(folder, 0) == PC5_API_GDI,
              "D3DX in a tool's folder: Windows' own drawing: %d", (int)pc5_folder_api(folder, 0));
        path(file, sizeof(file), "%s/Engine.dll", rally);
        copy_file(engine, file);
        CHECK(!pc5_folder_inspect(rally, "Rally", folder) && folder->exe_count && pc5_folder_api(folder, 0) == PC5_API_D3D9,
              "D3DX beside it: Direct3D 9: %d", (int)pc5_folder_api(folder, 0));
    }
    /* A .NET game on FNA (Bastion's) or MonoGame's OpenGL build: SDL2 loads OpenGL at run
     * time, so nothing imports it. FNA3D beside FNA, or MonoGame's Direct3D build (SharpDX),
     * isn't. */
    {
        char fna[PC5_PATH];
        path(fna, sizeof(fna), "%s/stubs/Framed", work);
        path(file, sizeof(file), "%s/Framed.exe", fna);
        copy_file(from, file);
        path(file, sizeof(file), "%s/fna.DLL", fna);
        copy_file(from, file);
        CHECK(pc5_gl_framework_beside(fna) && !pc5_folder_inspect(fna, "Framed", folder) && folder->exe_count &&
              folder->exes[0].gl_framework && pc5_folder_api(folder, 0) == PC5_API_OPENGL, "FNA: OpenGL");
        path(file, sizeof(file), "%s/FNA3D.dll", fna);
        copy_file(from, file);
        CHECK(!pc5_gl_framework_beside(fna), "FNA with FNA3D: its own choice");
        path(fna, sizeof(fna), "%s/stubs/MonoGamed", work);
        path(file, sizeof(file), "%s/MonoGame.Framework.dll", fna);
        copy_file(from, file);
        CHECK(!pc5_gl_framework_beside(fna), "MonoGame without SDL2: not its OpenGL build");
        path(file, sizeof(file), "%s/SDL2.dll", fna);
        copy_file(from, file);
        CHECK(pc5_gl_framework_beside(fna), "MonoGame with SDL2: OpenGL");
        path(file, sizeof(file), "%s/SharpDX.Direct3D11.dll", fna);
        copy_file(from, file);
        CHECK(!pc5_gl_framework_beside(fna), "MonoGame with SharpDX: Direct3D");
    }
    pc5_free(folder);

    path(root, sizeof(root), "%s/java-root", work);
    path(file, sizeof(file), "%s/prefixes/pixel/drive_c/Games/Pixel Dungeon/Pixel Dungeon.exe", root);
    copy_file(from, file);
    path(file, sizeof(file), "%s/prefixes/pixel/drive_c/Games/Pixel Dungeon/jre/bin/client/jvm.dll", root);
    copy_file(from, file);
    memset(&info, 0, sizeof(info));
    pc5_copy(info.title, sizeof(info.title), "Pixel Dungeon");
    pc5_copy(info.folder, sizeof(info.folder), "Pixel Dungeon");
    pc5_copy(info.exe, sizeof(info.exe), "Pixel Dungeon.exe");
    info.bits = 64;
    info.api = PC5_API_D3D9;   /* what its runtime's libraries import */
    pc5_info_text(&info, text, sizeof(text));
    path(file, sizeof(file), "%s/prefixes/pixel/pc5/info.txt", root);
    write_text(file, text);
    path(file, sizeof(file), "%s/profiles/index.txt", root);
    write_text(file, "");
    CHECK(pc5_game_winepath(root, "pixel", winepath, sizeof(winepath)) == -1 && !winepath[0], "not made with jpackage");
    CHECK(!pc5_profile_refresh(root, "pixel", error, sizeof(error)), "refreshed: %s", error);
    CHECK(!pc5_info_read(root, "pixel", &info) && info.api == PC5_API_OPENGL, "OpenGL kept in its notes: %d", (int)info.api);
    path(file, sizeof(file), "%s/profiles/pixel.profile", root);
    {
        Pc5Buf profile = { 0 };
        CHECK(!pc5_read_file(file, &profile, 16384) && !pc5_buf_terminate(&profile) &&
              strstr((char *)profile.data, "graphics = opengl\n"), "drawn through OpenGL now");
        pc5_buf_free(&profile);
    }
    /* With a library beside it that draws, it isn't switched. */
    {
        char engine[PC5_PATH];
        Pc5Info drawn;
        path(file, sizeof(file), "%s/prefixes/engined/drive_c/Games/Engined/Engined.exe", root);
        copy_file(from, file);
        path(engine, sizeof(engine), "%s/engine.dll", programs);
        path(file, sizeof(file), "%s/prefixes/engined/drive_c/Games/Engined/engine.dll", root);
        copy_file(engine, file);
        path(file, sizeof(file), "%s/prefixes/engined/drive_c/Games/Engined/jre/bin/server/jvm.dll", root);
        copy_file(from, file);
        memset(&drawn, 0, sizeof(drawn));
        pc5_copy(drawn.title, sizeof(drawn.title), "Engined");
        pc5_copy(drawn.folder, sizeof(drawn.folder), "Engined");
        pc5_copy(drawn.exe, sizeof(drawn.exe), "Engined.exe");
        drawn.bits = 64;
        drawn.api = PC5_API_D3D12;
        pc5_info_text(&drawn, text, sizeof(text));
        path(file, sizeof(file), "%s/prefixes/engined/pc5/info.txt", root);
        write_text(file, text);
        CHECK(!pc5_profile_refresh(root, "engined", error, sizeof(error)) && !pc5_info_read(root, "engined", &drawn) &&
              drawn.api == PC5_API_D3D12, "its library's Direct3D 12 kept: %d", (int)drawn.api);
    }
    path(file, sizeof(file), "%s/prefixes/pixel/drive_c/Games/Pixel Dungeon/App/pixel dungeon.CFG", root);
    write_text(file, "[Application]\napp.mainclass=com.example.Main\n");
    CHECK(!pc5_game_winepath(root, "pixel", winepath, sizeof(winepath)) &&
          !strcmp(winepath, "C:\\Games\\Pixel Dungeon\\app"), "jpackage's app folder: %s", winepath);

    /* env.txt: the game's own settings in its environment, never what Wine or PC5 set. */
    {
        char names[256];
        unsetenv("MEMORIES_NO_MONITOR");
        unsetenv("GAME_LOG");
        CHECK(pc5_game_env(root, "pixel", names, sizeof(names)) == 0 && !names[0], "no env.txt: nothing");
        path(file, sizeof(file), "%s/prefixes/pixel/pc5/env.txt", root);
        write_text(file, "# the game's own\nMEMORIES_NO_MONITOR=1\n  GAME_LOG = C:\\logs\\a b.txt  \r\n\n"
                         "WINEDEBUG=+all\nPW_LARGE_ADDRESS_AWARE=1\nLD_PRELOAD=x\nPath=C:\\\n9LIVES=1\nBAD-NAME=1\nno equals\n");
        CHECK(pc5_game_env(root, "pixel", names, sizeof(names)) == 2 && !strcmp(names, "MEMORIES_NO_MONITOR,GAME_LOG"),
              "two set: %s", names);
        CHECK(getenv("MEMORIES_NO_MONITOR") && !strcmp(getenv("MEMORIES_NO_MONITOR"), "1") && getenv("GAME_LOG") &&
              !strcmp(getenv("GAME_LOG"), "C:\\logs\\a b.txt"), "with their values, spaces around them left out");
        CHECK(!getenv("PW_LARGE_ADDRESS_AWARE") || strcmp(getenv("PW_LARGE_ADDRESS_AWARE"), "1"), "never what PC5 sets");
        CHECK(!pc5_game_env_name_ok("WineDllOverrides") && !pc5_game_env_name_ok("pw_x") && !pc5_game_env_name_ok("PATH") &&
              pc5_game_env_name_ok("SteamAppId") && pc5_game_env_name_ok("_X1") &&
              pc5_game_env_name_ok("PW_NATIVE_PROFILE") && pc5_game_env_name_ok("PW_VK_RADV_PROFILE") &&
              pc5_game_env_name_ok("WINE_PS5_SYNC_SPIN_US") && pc5_game_env_name_ok("WINE_PS5_READ_AHEAD") &&
              !pc5_game_env_name_ok("WINEDEBUG") &&
              !pc5_game_env_name_ok("PW_VK_BATCH"), "the names it takes");
        CHECK(pc5_game_env_name_ok("WINE_PS5_HIGH_FREE_GIB") && !pc5_game_env_name_ok("WINE_PS5_HIGH_FREE"),
              "the high area left to a program's own addresses (gtav-recomp, #779)");
        CHECK(pc5_game_env_name_ok("WINE_PS5_HEAP_FLEXIBLE"), "a game may keep Wine's heap out of direct memory");
        CHECK(pc5_game_env_name_ok("WINE_HEAP_DELAY_FREE") && !pc5_game_env_name_ok("WINE_HEAP_DELAY"),
              "a game may keep freed memory back before it is used again (#866)");
        CHECK(pc5_game_env_name_ok("WINE_PS5_DEMAND_COMMIT"), "a game may turn demand-commit on or off (DiRT 3)");
        unsetenv("MEMORIES_NO_MONITOR");
        unsetenv("GAME_LOG");
        unlink(file);
    }
}

/* A game started from a batch file runs with the bits of the program the batch file starts,
 * whatever its notes say. */
static void test_batch_bits(void)
{
    char root[PC5_PATH], from[PC5_PATH], file[PC5_PATH], error[PC5_ERROR];
    static char text[4096];
    Pc5Info info;
    Pc5Buf profile = { 0 };

    path(root, sizeof(root), "%s/batch-root", work);
    path(from, sizeof(from), "%s/game64.exe", programs);
    path(file, sizeof(file), "%s/prefixes/hunt/drive_c/Games/Hunt/System/Win64_AMD64/Engine.exe", root);
    copy_file(from, file);
    path(from, sizeof(from), "%s/game32.exe", programs);
    path(file, sizeof(file), "%s/prefixes/hunt/drive_c/Games/Hunt/System/Engine.exe", root);
    copy_file(from, file);
    path(file, sizeof(file), "%s/prefixes/hunt/drive_c/Games/Hunt/Hunt.bat", root);
    write_text(file, "@echo off\r\nstart \"\" \"System\\Win64_AMD64\\Engine.exe\" -game\r\n");
    memset(&info, 0, sizeof(info));
    pc5_copy(info.title, sizeof(info.title), "Hunt");
    pc5_copy(info.folder, sizeof(info.folder), "Hunt");
    pc5_copy(info.exe, sizeof(info.exe), "Hunt.bat");
    info.bits = 32;   /* the 32-bit program's, chosen before */
    info.api = PC5_API_D3D9;
    pc5_info_text(&info, text, sizeof(text));
    path(file, sizeof(file), "%s/prefixes/hunt/pc5/info.txt", root);
    write_text(file, text);
    path(file, sizeof(file), "%s/profiles/index.txt", root);
    write_text(file, "");
    CHECK(!pc5_profile_refresh(root, "hunt", error, sizeof(error)), "refreshed: %s", error);
    path(file, sizeof(file), "%s/profiles/hunt.profile", root);
    CHECK(!pc5_read_file(file, &profile, 16384) && !pc5_buf_terminate(&profile) &&
          strstr((char *)profile.data, "executable = C:\\Games\\Hunt\\System\\Win64_AMD64\\Engine.exe\n") &&
          strstr((char *)profile.data, "architecture = pe64\n"), "the 64-bit program it starts, as 64-bit:\n%s",
          profile.data ? (char *)profile.data : "");
    pc5_buf_free(&profile);
}

/* A game's prefix from before winegstreamer gets its registrations once. */
/* An installed game's DXVK follows the app's: replaced once when the app names another. */
/* .NET: what an older game's prefix lacks, the runtime's path, and the runtime's one copy. */
/* A 32-bit .NET program as small as one can be: a CLR header whose metadata names version. */
static void write_clr_program(const char *file, const char *version)
{
    uint8_t pe[0x400] = { 0 };
    uint8_t *opt = pe + 64 + 24, *sec = opt + 224, *cor = pe + 0x200, *md = pe + 0x248;
    size_t n = strlen(version);
    pe[0] = 'M', pe[1] = 'Z', pe[0x3c] = 64;
    memcpy(pe + 64, "PE\0\0", 4);
    pe[68] = 0x4c, pe[69] = 0x01;            /* i386 */
    pe[70] = 1;                              /* one section */
    pe[84] = 224;                            /* optional header's size */
    pe[86] = 0x02, pe[87] = 0x01;            /* a 32-bit program */
    opt[0] = 0x0b, opt[1] = 0x01;            /* PE32 */
    opt[30] = 0x40;                          /* image base 0x400000 */
    opt[33] = 0x10, opt[37] = 0x02;          /* sections aligned 0x1000, the file 0x200 */
    opt[68] = 2;                             /* a window program */
    opt[92] = 16;                            /* 16 directories */
    opt[96 + 14 * 8 + 1] = 0x10, opt[96 + 14 * 8 + 4] = 72;   /* the CLR header at 0x1000 */
    memcpy(sec, ".text", 5);
    sec[9] = 0x02, sec[13] = 0x10, sec[17] = 0x02, sec[21] = 0x02;   /* 0x200 at 0x1000, from 0x200 */
    cor[0] = 72, cor[4] = 2, cor[6] = 5;
    cor[8] = 0x48, cor[9] = 0x10, cor[12] = 0x40;   /* metadata at 0x1048 */
    memcpy(md, "BSJB", 4);
    md[4] = 1, md[6] = 1, md[12] = (uint8_t)((n + 4) & ~3u);
    memcpy(md + 16, version, n);
    FILE *f = fopen(file, "wb");
    CHECK(f && fwrite(pe, 1, sizeof(pe), f) == sizeof(pe) && !fclose(f), "wrote %s", file);
}

static void test_dotnet(void)
{
    /* pc5_pe_dotnet_version and pc5_dotnet_config: a .NET program without a config gets one with
     * its own version, so Wine's .NET loader doesn't map the whole program to read it */
    {
        char game_dir[PC5_PATH], exe[PC5_PATH], cfg[PC5_PATH], version[64], native[PC5_PATH];
        path(game_dir, sizeof(game_dir), "%s/clr-game", work);
        path(exe, sizeof(exe), "%s/BlossomTales.exe", game_dir);
        write_text(exe, "");
        write_clr_program(exe, "v4.0.30319");
        CHECK(!pc5_pe_dotnet_version(exe, version, sizeof(version)) && !strcmp(version, "v4.0.30319"),
              "the version from its CLR header: %s", version);
        path(native, sizeof(native), "%s/dotnet.exe", programs);
        CHECK(pc5_pe_dotnet_version(native, version, sizeof(version)) == -1, "a program only importing mscoree has none");
        CHECK(pc5_dotnet_config(native, version, sizeof(version)) == 0, "so no config for it");
        CHECK(pc5_dotnet_config(exe, version, sizeof(version)) == 1, "a config written");
        path(cfg, sizeof(cfg), "%s/BlossomTales.exe.config", game_dir);
        CHECK(file_holds_text(cfg, "<supportedRuntime version=\"v4.0.30319\"/>") && file_holds_text(cfg, "<startup>"),
              "naming its version");
        CHECK(pc5_dotnet_config(exe, version, sizeof(version)) == 0, "once");
        unlink(cfg);
        path(cfg, sizeof(cfg), "%s/BLOSSOMTALES.EXE.CONFIG", game_dir);
        write_text(cfg, "<configuration/>");
        CHECK(pc5_dotnet_config(exe, version, sizeof(version)) == 0 && file_is(cfg, "<configuration/>"),
              "its own config, in any case, left as it is");
        write_clr_program(exe, "v4.0.30319 beta");
        unlink(cfg);
        CHECK(pc5_dotnet_config(exe, version, sizeof(version)) == 0, "a version that isn't one: nothing written");
        write_clr_program(exe, "v2.0.50727");
        CHECK(pc5_dotnet_config(exe, version, sizeof(version)) == 1 && !strcmp(version, "v2.0.50727"), "an older .NET's");
    }

    char root[PC5_PATH], app[PC5_PATH], file[PC5_PATH], program[PC5_PATH];
    Pc5Buf text = { 0 };
    Pc5Runtime runtime;

    path(root, sizeof(root), "%s/dotnet-root", work);
    path(app, sizeof(app), "%s/dotnet-app", work);
    path(file, sizeof(file), "%s/prefixes/game/system.reg", root);
    write_text(file, "WINE REGISTRY Version 2\n");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    write_text(file, "WINE REGISTRY Version 2\n");
    CHECK(pc5_prefix_dotnet(root, "game", app) == 0, "an app without Wine Mono: nothing done");
    path(file, sizeof(file), "%s/pc5/mono-version.txt", app);
    write_text(file, "11.3.0\n");
    path(file, sizeof(file), "%s/pc5/prefix.list", app);
    write_text(file, "drive_c/windows/\ndrive_c/windows/Microsoft.NET/\ndrive_c/windows/Microsoft.NET/Framework/\n"
                     "drive_c/windows/Microsoft.NET/Framework/fusion.dll\ndrive_c/windows/system32/kernel32.dll\n");
    path(file, sizeof(file), "%s/pc5/prefix/drive_c/windows/Microsoft.NET/Framework/fusion.dll", app);
    write_text(file, "fusion");
    path(file, sizeof(file), "%s/pc5/prefix-dotnet.reg", app);
    write_text(file, "\n[Software\\\\Microsoft\\\\NET Framework Setup\\\\NDP\\\\v4\\\\Full] 1792921398\n\"Install\"=dword:00000001\n");
    CHECK(pc5_prefix_dotnet(root, "game", app) == 1, "an older game's prefix gets .NET");
    path(file, sizeof(file), "%s/prefixes/game/system.reg", root);
    CHECK(!pc5_read_file(file, &text, 4096) && !pc5_buf_terminate(&text) &&
          strstr((char *)text.data, "NDP\\\\v4\\\\Full] 1792921398\n\"Install\""), "its registry");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/Microsoft.NET/Framework/fusion.dll", root);
    CHECK(pc5_is_file(file), "its files");
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/system32/kernel32.dll", root);
    CHECK(!pc5_exists(file), "and nothing else of the template");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    CHECK(!pc5_read_file(file, &text, 4096) && !pc5_buf_terminate(&text) &&
          strstr((char *)text.data, "[Software\\\\Wine\\\\Mono]\n\"RuntimePath\"=\"Z:\\\\") &&
          strstr((char *)text.data, "dotnet-root\\\\pc5\\\\mono-11.3.0\\\\mono-2.0\"\n"), "the runtime's path: %s",
          text.len ? (char *)text.data : "");
    pc5_buf_free(&text);
    CHECK(pc5_prefix_dotnet(root, "game", app) == 0, "only once");
    path(file, sizeof(file), "%s/pc5/mono-version.txt", app);
    write_text(file, "11.4.0\n");
    CHECK(pc5_prefix_dotnet(root, "game", app) == 1, "a new version: the new path");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    CHECK(!pc5_read_file(file, &text, 4096) && !pc5_buf_terminate(&text) && strstr((char *)text.data, "mono-11.4.0"),
          "the new path");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/game/system.reg", root);
    {
        int times = 0;
        if (!pc5_read_file(file, &text, 4096) && !pc5_buf_terminate(&text))
            for (const char *at = (char *)text.data; (at = strstr(at, "NDP")); at++) times++;
        CHECK(times == 1, "the registry once: %d", times);
        pc5_buf_free(&text);
    }
    CHECK(pc5_prefix_dotnet(root, "default", app) == 0, "the default prefix is left alone");

    /* Fonts: the names Windows' fonts have, added once to an older prefix's user.reg. */
    CHECK(pc5_prefix_fonts(root, "game", app) == 0, "an app without the fonts: nothing done");
    path(file, sizeof(file), "%s/pc5/prefix-fonts.reg", app);
    write_text(file, "\n[Software\\\\Wine\\\\Fonts\\\\Replacements] 1792921398\n#time=1dc4\n"
                     "\"Arial\"=\"Liberation Sans\"\n\"MS Gothic\"=\"Droid Sans Fallback\"\n");
    CHECK(pc5_prefix_fonts(root, "game", app) == 1, "an older game's prefix gets the font names");
    CHECK(pc5_prefix_fonts(root, "game", app) == 0, "only once");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    {
        int times = 0;
        if (!pc5_read_file(file, &text, 8192) && !pc5_buf_terminate(&text))
            for (const char *at = (char *)text.data; (at = strstr(at, "Fonts\\\\Replacements]")); at++) times++;
        CHECK(times == 1 && strstr((char *)text.data, "\"MS Gothic\"=\"Droid Sans Fallback\"\n") &&
              strstr((char *)text.data, "mono-11.4.0"), "the names once, after what it had: %d", times);
        pc5_buf_free(&text);
    }
    CHECK(pc5_prefix_fonts(root, "missing", app) == -1, "no prefix: nothing done");
    /* Arial's files: Liberation Sans in C:\Windows\Fonts under Arial's names, once; the
     * player's own Arial stays. */
    {
        char font[PC5_PATH];
        CHECK(pc5_prefix_arial(root, "game", app) == 0, "no Windows yet: nothing done");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/windows", root);
        pc5_mkdirs(file);
        CHECK(pc5_prefix_arial(root, "game", app) == 0, "an app without Liberation: nothing done");
        path(file, sizeof(file), "%s/win/wine/share/wine/fonts", app);
        pc5_mkdirs(file);
        static const char *const liberation[] = { "Regular", "Bold", "Italic", "BoldItalic" };
        for (int i = 0; i < 4; i++) {
            path(font, sizeof(font), "%s/win/wine/share/wine/fonts/LiberationSans-%s.ttf", app, liberation[i]);
            write_text(font, liberation[i]);
        }
        path(font, sizeof(font), "%s/prefixes/game/drive_c/windows/Fonts", root);
        pc5_mkdirs(font);
        path(font, sizeof(font), "%s/prefixes/game/drive_c/windows/Fonts/arialbd.ttf", root);
        write_text(font, "the player's own");
        CHECK(pc5_prefix_arial(root, "game", app) == 3, "three added beside the player's own");
        CHECK(pc5_prefix_arial(root, "game", app) == 0, "only once");
        CHECK(file_is(font, "the player's own"), "the player's own Arial Bold stays");
        path(font, sizeof(font), "%s/prefixes/game/drive_c/windows/Fonts/arial.ttf", root);
        CHECK(file_is(font, "Regular"), "arial.ttf is Liberation Sans");
        path(font, sizeof(font), "%s/prefixes/game/drive_c/windows/Fonts/arialbi.ttf", root);
        CHECK(file_is(font, "BoldItalic"), "arialbi.ttf is Liberation Sans Bold Italic");
    }

    /* Windows versions: Splinter Cell: Conviction's program told it runs on Windows 7, once. */
    CHECK(pc5_prefix_versions(root, "game") == 1, "an older game's prefix gets the Windows versions");
    CHECK(pc5_prefix_versions(root, "game") == 0, "only once");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    {
        int times = 0;
        if (!pc5_read_file(file, &text, 8192) && !pc5_buf_terminate(&text))
            for (const char *at = (char *)text.data; (at = strstr(at, "AppDefaults\\\\Conviction_game.exe]")); at++) times++;
        CHECK(times == 1 && strstr((char *)text.data,
                                   "\n[Software\\\\Wine\\\\AppDefaults\\\\Conviction_game.exe]\n\"Version\"=\"win7\"\n") &&
              strstr((char *)text.data, "\"MS Gothic\"=\"Droid Sans Fallback\"\n"), "Windows 7 for it, once, after what it had: %d",
              times);
        pc5_buf_free(&text);
    }
    CHECK(pc5_prefix_versions(root, "missing") == 0, "no Windows yet: nothing done, done at its next start");

    /* The processor's keys wineboot makes on a PC: one a processor, its name (Unity's
     * SystemInfo.processorType: Shadow Gambit's video settings needed it), once. */
    path(file, sizeof(file), "%s/prefixes/game/system.reg", root);
    if (!pc5_is_file(file)) write_text(file, "WINE REGISTRY Version 2\n");
    CHECK(pc5_prefix_hardware(root, "game", "AMD Test 8-Core Processor", 2) == 1, "the processor's keys added");
    CHECK(pc5_prefix_hardware(root, "game", "", 2) == 0, "only once");
    CHECK(!pc5_read_file(file, &text, 1u << 20) && !pc5_buf_terminate(&text) &&
              strstr((char *)text.data, "\n[Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\1]\n") &&
              strstr((char *)text.data, "\"ProcessorNameString\"=\"AMD Test 8-Core Processor\"\n") &&
              strstr((char *)text.data, "\"Identifier\"=\"AMD64 Family ") &&
              !strstr((char *)text.data, "CentralProcessor\\\\2]"),
          "two processors, named");
    pc5_buf_free(&text);
    CHECK(pc5_prefix_hardware(root, "missing", "", 2) == 0, "no Windows yet: nothing done");

    /* Installer keys: Pro Evolution Soccer 6 (or its settings.exe) gets its folder and the
     * languages it has, once, and never a CD key; another game nothing. */
    {
        char program[PC5_PATH];
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Other/game.exe", root);
        write_text(file, "MZ");
        CHECK(pc5_prefix_installs(root, "game", file) == 0, "a game that needs no keys: nothing done");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Pro Evolution Soccer 6/pes6.EXE", root);
        write_text(file, "MZ");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Pro Evolution Soccer 6/dat/e_text.afs", root);
        write_text(file, "afs");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Pro Evolution Soccer 6/dat/g_text.afs", root);
        write_text(file, "afs");
        path(program, sizeof(program), "%s/prefixes/game/drive_c/Games/Pro Evolution Soccer 6/settings.exe", root);
        write_text(program, "MZ");
        CHECK(pc5_prefix_installs(root, "game", program) == 1, "its settings program gets the keys");
        CHECK(pc5_prefix_installs(root, "game", program) == 0, "only once");
        path(file, sizeof(file), "%s/prefixes/game/system.reg", root);
        int times = 0;
        if (!pc5_read_file(file, &text, 16384) && !pc5_buf_terminate(&text))
            for (const char *at = (char *)text.data; (at = strstr(at, "KONAMIPES6\\\\PES6]")); at++) times++;
        CHECK(times == 2 &&
                  strstr((char *)text.data, "\n[Software\\\\Wow6432Node\\\\KONAMIPES6\\\\PES6]\n"
                                            "\"installdir\"=\"C:\\\\Games\\\\Pro Evolution Soccer 6\\\\\"\n"
                                            "\"lang_e\"=dword:00000001\n\"lang_f\"=dword:00000000\n"
                                            "\"lang_g\"=dword:00000001\n") &&
                  strstr((char *)text.data, "\n[Software\\\\KONAMIPES6\\\\PES6\\\\1.0]\n") &&
                  strstr((char *)text.data, "NDP") && !strstr((char *)text.data, "\"code\""),
              "the folder and its languages, both views, once, after what it had, no key: %d", times);
        pc5_buf_free(&text);
        CHECK(pc5_prefix_installs(root, "default", program) == 0, "the default prefix is left alone");
        CHECK(pc5_prefix_installs(root, "missing", program) == 0, "no Windows yet: nothing done");

        /* A web game's settings beside its program that a start left cut short, put back as shipped
         * (Noreya's save.json, #693); a whole one, and another game's, left alone. */
        path(program, sizeof(program), "%s/prefixes/noreya/drive_c/Games/Noreya/Noreya The Gold Project.exe", root);
        write_text(program, "MZ");
        path(file, sizeof(file), "%s/prefixes/noreya/drive_c/Games/Noreya/resources/app.asar", root);
        write_text(file, "asar");
        path(file, sizeof(file), "%s/prefixes/noreya/drive_c/Games/Noreya/save.json", root);
        write_text(file, " \n");
        CHECK(pc5_prefix_web_settings(program) == 1 && file_is(file, "{\"fullscreen\":true}"), "Noreya's save.json put back");
        path(file, sizeof(file), "%s/prefixes/noreya/drive_c/Games/Noreya/save.json.pc5-broken", root);
        CHECK(file_is(file, " \n"), "the broken one kept");
        path(file, sizeof(file), "%s/prefixes/noreya/drive_c/Games/Noreya/save.json", root);
        write_text(file, "{\"fullscreen\":false}");
        CHECK(pc5_prefix_web_settings(program) == 0 && file_is(file, "{\"fullscreen\":false}"), "a whole one left alone");
        write_text(file, "{\"fullscr");
        CHECK(pc5_prefix_web_settings(program) == 1 && file_is(file, "{\"fullscreen\":true}"), "one cut short put back too");
        path(file, sizeof(file), "%s/prefixes/noreya/drive_c/Games/Noreya/resources/app.asar", root);
        unlink(file);
        path(file, sizeof(file), "%s/prefixes/noreya/drive_c/Games/Noreya/save.json", root);
        write_text(file, "");
        CHECK(pc5_prefix_web_settings(program) == 0 && file_is(file, ""), "not a web game: left alone");

        /* Project Zomboid 42's launcher config (#1109): ZGC, which needs memory Wine here doesn't
         * give, changed to G1, the config as shipped kept; once changed, left alone; another
         * game's left alone. */
        {
            static const char shipped[] = "{\n\t\"vmArgs\": [\n\t\t\"-Xmx3072m\"\n\t],\n\t\"windows\": {\n\t\t\"vmArgs\": "
                                          "[\n\t\t\t\"-XX:+UseZGC\"\n\t\t]\n\t}\n}\n";
            static const char changed[] = "{\n\t\"vmArgs\": [\n\t\t\"-Xmx3072m\"\n\t],\n\t\"windows\": {\n\t\t\"vmArgs\": "
                                          "[\n\t\t\t\"-XX:+UseG1GC\"\n\t\t]\n\t}\n}\n";
            path(program, sizeof(program), "%s/prefixes/zomboid/drive_c/Games/ProjectZomboid/ProjectZomboid64.exe", root);
            write_text(program, "MZ");
            path(file, sizeof(file), "%s/prefixes/zomboid/drive_c/Games/ProjectZomboid/ProjectZomboid64.json", root);
            write_text(file, shipped);
            CHECK(pc5_prefix_java_options(program) == 1 && file_is(file, changed), "Project Zomboid's ZGC changed to G1");
            path(file, sizeof(file), "%s/prefixes/zomboid/drive_c/Games/ProjectZomboid/ProjectZomboid64.json.pc5-original", root);
            CHECK(file_is(file, shipped), "the config as shipped kept");
            path(file, sizeof(file), "%s/prefixes/zomboid/drive_c/Games/ProjectZomboid/ProjectZomboid64.json", root);
            CHECK(pc5_prefix_java_options(program) == 0 && file_is(file, changed), "then left alone");
            path(program, sizeof(program), "%s/prefixes/zomboid/drive_c/Games/ProjectZomboid/Other.exe", root);
            write_text(program, "MZ");
            write_text(file, shipped);
            CHECK(pc5_prefix_java_options(program) == 0 && file_is(file, shipped), "another program: left alone");
        }

        /* A game's own settings, so it doesn't start its setup program (Brian Lara International
         * Cricket 2007's HardwareSetup.exe, #96): written once, and a player's own kept. */
        path(file, sizeof(file), "%s/prefixes/cricket/system.reg", root);
        write_text(file, "WINE REGISTRY Version 2\n");
        path(program, sizeof(program), "%s/prefixes/cricket/drive_c/Games/BLIC 2007/icc2007.exe", root);
        write_text(program, "MZ");
        path(file, sizeof(file), "%s/prefixes/cricket/drive_c/Games/BLIC 2007/DATA/movies/Sting.wmv", root);
        write_text(file, "film");
        path(file, sizeof(file), "%s/prefixes/cricket/drive_c/Games/BLIC 2007/DATA/movies/match.wmv", root);
        write_text(file, "film");
        CHECK(pc5_prefix_installs(root, "cricket", program) == 1, "the cricket game gets its settings");
        path(file, sizeof(file), "%s/prefixes/cricket/drive_c/Games/BLIC 2007/DATA/movies/Sting.wmv.pc5-skip", root);
        CHECK(pc5_is_file(file), "its intro film that hangs set aside, its name in any case");
        path(file, sizeof(file), "%s/prefixes/cricket/drive_c/Games/BLIC 2007/DATA/movies/match.wmv", root);
        CHECK(pc5_is_file(file), "another film kept");
        path(file, sizeof(file), "%s/prefixes/cricket/system.reg", root);
        CHECK(pc5_prefix_installs(root, "cricket", program) == 0, "only once");
        CHECK(!pc5_read_file(file, &text, 16384) && !pc5_buf_terminate(&text) &&
                  strstr((char *)text.data, "\n[Software\\\\Wow6432Node\\\\Codemasters\\\\International Cricket 2007]\n"
                                            "\"Audio Mode\"=dword:00000001\n") &&
                  strstr((char *)text.data, "\"Display Width\"=dword:00000780\n\"Fullscreen\"=dword:00000000\n") &&
                  strstr((char *)text.data, "\n[Software\\\\Codemasters\\\\International Cricket 2007]\n"),
              "its seven settings, both views: %s", text.data ? (char *)text.data : "");
        pc5_buf_free(&text);
        path(file, sizeof(file), "%s/prefixes/cricket2/system.reg", root);
        write_text(file, "WINE REGISTRY Version 2\n\n[Software\\\\Wow6432Node\\\\Codemasters\\\\International Cricket 2007]\n"
                         "\"Display Width\"=dword:00000a00\n");
        path(program, sizeof(program), "%s/prefixes/cricket2/drive_c/Games/BLIC 2007/ICC2007.exe", root);
        write_text(program, "MZ");
        CHECK(pc5_prefix_installs(root, "cricket2", program) == 0 && file_holds_text(file, "dword:00000a00") &&
                  !file_holds_text(file, "dword:00000780"),
              "a player's own settings kept");

        /* Played from a USB drive: Windows sees its folder as C:\Games\<folder> all the same. */
        char drive[PC5_PATH];
        const char *usb_roots[] = { drive, NULL };
        path(drive, sizeof(drive), "%s/installs-usb", work);
        path(file, sizeof(file), "%s/PC5/PES6/bin/PES6.exe", drive);
        write_text(file, "MZ");
        path(file, sizeof(file), "%s/PC5/PES6/bin/dat/f_text.afs", drive);
        write_text(file, "afs");
        path(file, sizeof(file), "%s/prefixes/usbpes/system.reg", root);
        write_text(file, "WINE REGISTRY Version 2\n");
        path(file, sizeof(file), "%s/prefixes/usbpes/pc5/info.txt", root);
        write_text(file, "title = Pro Evolution Soccer 6\nfolder = PES6\nexe = bin/PES6.exe\nbits = 32\napi = d3d9\n"
                         "bytes = 0\nfiles = 0\ncover = \nusb = PC5/PES6\n");
        pc5_usb_roots(usb_roots);
        path(program, sizeof(program), "%s/PC5/PES6/bin/PES6.exe", drive);
        CHECK(pc5_prefix_installs(root, "usbpes", program) == 1, "a game played from a USB drive gets the keys too");
        path(file, sizeof(file), "%s/prefixes/usbpes/system.reg", root);
        CHECK(!pc5_read_file(file, &text, 16384) && !pc5_buf_terminate(&text) &&
                  strstr((char *)text.data, "\"installdir\"=\"C:\\\\Games\\\\PES6\\\\bin\\\\\"\n"
                                            "\"lang_e\"=dword:00000000\n\"lang_f\"=dword:00000001\n"),
              "its folder as Windows sees it, and its language: %s", text.data ? (char *)text.data : "");
        pc5_buf_free(&text);
        path(program, sizeof(program), "%s/elsewhere/PES6.exe", drive);
        write_text(program, "MZ");
        CHECK(pc5_prefix_installs(root, "usbpes", program) == 0, "a program outside the game's folder: nothing");
        pc5_usb_roots(NULL);
    }

    /* An Infinity Engine game's [Alias] paths (Icewind Dale II's icewind2.ini) still naming the
     * folder it was installed in on a PC: each that doesn't exist put where the same folder is in
     * the copy, once, the ini as it was kept; a disc's drive whose folder the copy lacks, another
     * section's line, and a relative path stay. */
    {
        char program[PC5_PATH], ini[PC5_PATH];
        static const char before[] =
            "[Program Options]\r\nVolume=100\r\n[Alias]\r\n"
            "HD0:=C:\\Program Files\\Black Isle\\Icewind Dale II\\\r\n"
            "CD1:=C:\\Program Files\\Black Isle\\Icewind Dale II\\Data\\\r\n"
            "CD2:=C:\\Program Files\\Black Isle\\Icewind Dale II\\CD2\\;E:\\CD2\\\r\n"
            "CD3:=F:\\CD3\\\r\n"
            "CD4:=C:\\Games\\Icewind Dale II\r\n"
            "[Keymap]\r\nHD0:=C:\\elsewhere\\\r\n";
        static const char after[] =
            "[Program Options]\r\nVolume=100\r\n[Alias]\r\n"
            "HD0:=C:\\Games\\Icewind Dale II\\\r\n"
            "CD1:=C:\\Games\\Icewind Dale II\\Data\\\r\n"
            "CD2:=C:\\Games\\Icewind Dale II\\CD2\\;C:\\Games\\Icewind Dale II\\CD2\\\r\n"
            "CD3:=F:\\CD3\\\r\n"
            "CD4:=C:\\Games\\Icewind Dale II\r\n"
            "[Keymap]\r\nHD0:=C:\\elsewhere\\\r\n";
        path(program, sizeof(program), "%s/prefixes/game/drive_c/Games/Icewind Dale II/IWD2.exe", root);
        write_text(program, "MZ");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Icewind Dale II/data/2DA.bif", root);
        write_text(file, "BIFF");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Icewind Dale II/cd2/Data/AR6100.bif", root);
        write_text(file, "BIFF");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Icewind Dale II/Keymap.ini", root);
        write_text(file, "[Keymap]\r\nHD0:=C:\\nowhere\\\r\n");
        path(ini, sizeof(ini), "%s/prefixes/game/drive_c/Games/Icewind Dale II/icewind2.ini", root);
        write_text(ini, before);
        CHECK(pc5_prefix_infinity_aliases(root, "game", program, NULL) == 1, "the [Alias] paths put on the copy");
        CHECK(file_holds_text(ini, after), "each path where its folder is in the copy, the rest as it was");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Icewind Dale II/icewind2.ini.pc5-old", root);
        CHECK(file_holds_text(file, before), "the ini as it was, kept");
        {
            Pc5Buf shown = { 0 };
            CHECK(pc5_prefix_infinity_aliases(root, "game", program, &shown) == 0 && !pc5_buf_terminate(&shown) &&
                      !strcmp((const char *)shown.data, "icewind2.ini: HD0:=C:\\Games\\Icewind Dale II\\, "
                                                         "CD1:=C:\\Games\\Icewind Dale II\\Data\\, "
                                                         "CD2:=C:\\Games\\Icewind Dale II\\CD2\\;C:\\Games\\Icewind Dale II\\CD2\\, "
                                                         "CD3:=F:\\CD3\\, CD4:=C:\\Games\\Icewind Dale II"),
                  "only once, its paths for the log: %s", shown.data ? (const char *)shown.data : "");
            pc5_buf_free(&shown);
        }
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Icewind Dale II/Keymap.ini", root);
        CHECK(file_holds_text(file, "HD0:=C:\\nowhere\\"), "an ini without [Alias] left alone");
        write_text(ini, "[Alias]\nHD0:=.\\\nCD1:=.\\data\\\n");
        CHECK(pc5_prefix_infinity_aliases(root, "game", program, NULL) == 0 && file_holds_text(ini, "HD0:=.\\\nCD1:=.\\data\\\n"),
              "relative paths left alone");
        CHECK(pc5_prefix_infinity_aliases(root, "default", program, NULL) == 0, "the default prefix is left alone");
        /* Installed on a PC's D:, no \ after HD0, a tab an editor left after it (#746). */
        write_text(ini, "[Alias]\r\nHD0:=D:\\Icewind Dale II\t\r\nCD1:=D:\\Icewind Dale II\\Data\\\r\n"
                        "CD2:=D:\\Icewind Dale II\\CD2\\;F:\\CD2\\\r\nCD3:=F:\\CD3\\\r\n");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/Games/Icewind Dale II/icewind2.ini.pc5-old", root);
        unlink(file);
        CHECK(pc5_prefix_infinity_aliases(root, "game", program, NULL) == 1 &&
                  file_holds_text(ini, "[Alias]\r\nHD0:=C:\\Games\\Icewind Dale II\r\nCD1:=C:\\Games\\Icewind Dale II\\Data\\\r\n"
                                       "CD2:=C:\\Games\\Icewind Dale II\\CD2\\;C:\\Games\\Icewind Dale II\\CD2\\\r\n"
                                       "CD3:=F:\\CD3\\\r\n"),
              "a copy installed on D: put on the console's copy too (#746)");
        CHECK(!strcmp(pc5_prefix_infinity_aliases_why(), "F:\\CD3: C:\\Games\\Icewind Dale II\\CD3\\ isn't there either"),
              "and why the one left was left, for the log: %s", pc5_prefix_infinity_aliases_why());
    }

    /* An Electron game's files an earlier start left cut short (Riverfront Rumble #750, Noreya #693):
     * a GPU cache whose index is only its header emptied, a whole one kept; an empty .json moved
     * aside in a Chromium profile, one with something in it kept. */
    {
        char app[PC5_PATH], *index = malloc(368 + 4 * 0x10000 + 1);
        path(app, sizeof(app), "%s/prefixes/game/drive_c/users/prospero/AppData/Roaming/Riverfront Rumble", root);
        memset(index, 'a', 368 + 4 * 0x10000);
        memcpy(index, "\xc3\xca\x03\xc1", 4);
        index[368] = 0;
        path(file, sizeof(file), "%s/GPUCache/index", app);
        write_text(file, index);
        path(file, sizeof(file), "%s/GPUCache/data_0", app);
        write_text(file, "block");
        index[368] = 'a';
        index[368 + 4 * 0x10000] = 0;
        path(file, sizeof(file), "%s/Cache/Cache_Data/index", app);
        write_text(file, index);
        free(index);
        /* A whole cache has its block files beside the index, each with its 8192-byte header. */
        {
            char *block = malloc(8193);
            memset(block, 'a', 8192);
            memcpy(block, "\xc3\xca\x04\xc1", 4);
            block[8192] = 0;
            for (int i = 0; i < 4; i++) {
                path(file, sizeof(file), "%s/Cache/Cache_Data/data_%d", app, i);
                write_text(file, block);
            }
            free(block);
        }
        path(file, sizeof(file), "%s/Local State", app);
        write_text(file, "{}");
        path(file, sizeof(file), "%s/config.json", app);
        write_text(file, "");
        path(file, sizeof(file), "%s/settings.json", app);
        write_text(file, "{\"volume\":1}");
        CHECK(pc5_prefix_web_files(root, "game") == 2, "the cache cut short and the empty .json");
        path(file, sizeof(file), "%s/GPUCache/index", app);
        CHECK(!pc5_exists(file), "the cache cut short emptied");
        path(file, sizeof(file), "%s/GPUCache/data_0", app);
        CHECK(!pc5_exists(file), "all of it");
        path(file, sizeof(file), "%s/Cache/Cache_Data/index", app);
        CHECK(pc5_is_file(file), "a whole cache, two folders down, kept");
        path(file, sizeof(file), "%s/config.json.pc5-empty", app);
        CHECK(pc5_is_file(file), "the empty .json moved aside");
        path(file, sizeof(file), "%s/settings.json", app);
        CHECK(file_holds_text(file, "volume"), "one with something in it kept");
        CHECK(pc5_prefix_web_files(root, "game") == 0, "and nothing the next time");
    }

    /* The runtime: copied once, for a .NET program only. */
    path(file, sizeof(file), "%s/pc5/mono.list", app);
    write_text(file, "mono-2.0/\nmono-2.0/bin/\nmono-2.0/bin/libmono-2.0-x86_64.dll\nmono-2.0/lib/mono/4.5/mscorlib.dll\n");
    path(file, sizeof(file), "%s/pc5/mono/mono-2.0/bin/libmono-2.0-x86_64.dll", app);
    write_text(file, "libmono");
    path(file, sizeof(file), "%s/pc5/mono/mono-2.0/lib/mono/4.5/mscorlib.dll", app);
    write_text(file, "mscorlib");
    path(program, sizeof(program), "%s/game64.exe", programs);
    CHECK(pc5_runtime_begin(&runtime, root, app, program) == 0, "not a .NET program: nothing to copy");
    {
        /* A native program with a .NET DLL beside it (an Unreal Engine game's speech wrapper). */
        char beside[PC5_PATH], from[PC5_PATH];
        path(beside, sizeof(beside), "%s/beside-dotnet/Game-Win64-Shipping.exe", work);
        path(from, sizeof(from), "%s/game64.exe", programs);
        write_text(beside, "");
        copy_file(from, beside);
        path(file, sizeof(file), "%s/beside-dotnet/SpeechSynthWrapper.dll", work);
        path(from, sizeof(from), "%s/dotnet.exe", programs);
        copy_file(from, file);
        CHECK(pc5_runtime_begin(&runtime, root, app, beside) == 1, "a .NET DLL beside a native program: the runtime too");
        pc5_runtime_end(&runtime);
        unlink(file);
        CHECK(pc5_runtime_begin(&runtime, root, app, beside) == 0, "and without it, nothing");
    }
    path(program, sizeof(program), "%s/dotnet.exe", programs);
    CHECK(pc5_runtime_begin(&runtime, root, app, program) == 1 && runtime.total == 4, "a .NET program: %u entries",
          (unsigned)runtime.total);
    int step = 0, steps = 0;
    while (!(step = pc5_runtime_step(&runtime, 1)) && steps < 100) steps++;
    pc5_runtime_end(&runtime);
    path(file, sizeof(file), "%s/pc5/mono-11.4.0/mono-2.0/lib/mono/4.5/mscorlib.dll", root);
    CHECK(step == 1 && runtime.done == 4 && !pc5_read_file(file, &text, 4096) && text.len == 8, "copied: %d %u", step,
          (unsigned)runtime.done);
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/pc5/mono-11.4.0/.complete", root);
    CHECK(pc5_is_file(file), "and marked whole");
    CHECK(pc5_runtime_begin(&runtime, root, app, program) == 0, "once");
    path(file, sizeof(file), "%s/pc5/mono-11.4.0/.complete", root);
    unlink(file);
    path(file, sizeof(file), "%s/pc5/mono/mono-2.0/bin/libmono-2.0-x86_64.dll", app);
    unlink(file);
    CHECK(pc5_runtime_begin(&runtime, root, app, program) == 1, "a copy cut short is made again");
    while (!(step = pc5_runtime_step(&runtime, 1)) && steps < 200) steps++;
    pc5_runtime_end(&runtime);
    CHECK(step == -1 && strstr(runtime.error, "has no libmono-2.0-x86_64.dll") && strstr(runtime.error, "PPSA11018"),
          "a file missing from the app is named, not taken for a full console: %s", runtime.error);
}

/* A game's Windows from an older PC5 gets the system DLLs the template has since gained. */
static void test_prefix_system(void)
{
    char root_dir[PC5_PATH], app[PC5_PATH], file[PC5_PATH];
    Pc5Buf text = { 0 };
    static const char *const listed[] = { "drive_c/windows/system32/kept.dll", "drive_c/windows/system32/ntdll.dll",
                                          "drive_c/windows/syswow64/winegstreamer.dll",
                                          "drive_c/windows/system32/winegstreamer.dll", "drive_c/windows/system32/sub/deep.dll",
                                          "drive_c/windows/system32/notes.txt", "drive_c/users/prospero/x.dll" };
    char old_builtin[96], new_builtin[96];

    memset(old_builtin, 0, sizeof(old_builtin));
    memcpy(old_builtin, "MZ", 2);
    memcpy(old_builtin + 64, "Wine builtin DLL old", 20);
    memset(new_builtin, 0, sizeof(new_builtin));
    memcpy(new_builtin, "MZ", 2);
    memcpy(new_builtin + 64, "Wine builtin DLL new", 20);

    path(root_dir, sizeof(root_dir), "%s/system-root", work);
    path(app, sizeof(app), "%s/system-app", work);
    for (size_t i = 0; i < sizeof(listed) / sizeof(listed[0]); i++) {
        path(file, sizeof(file), "%s/pc5/prefix/%s", app, listed[i]);
        if (!strcmp(listed[i], "drive_c/windows/system32/ntdll.dll")) {
            char dir[PC5_PATH];
            pc5_copy(dir, sizeof(dir), file);
            *strrchr(dir, '/') = 0;
            pc5_mkdirs(dir);
            pc5_write_file(file, new_builtin, sizeof(new_builtin));
        } else {
            write_text(file, "from the template");
        }
        pc5_buf_printf(&text, "%s\n", listed[i]);
    }
    path(file, sizeof(file), "%s/pc5/prefix.list", app);
    pc5_write_file(file, text.data, text.len);
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/system32/kept.dll", root_dir);
    write_text(file, "the game's own");
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/system32/ntdll.dll", root_dir);
    pc5_write_file(file, old_builtin, sizeof(old_builtin));
    CHECK(pc5_prefix_system(root_dir, "old", app) == 3, "the two decoders added and stale builtin refreshed");
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/system32/ntdll.dll", root_dir);
    CHECK(!pc5_read_file(file, &text, 4096) && text.len == sizeof(new_builtin) &&
          !memcmp(text.data, new_builtin, sizeof(new_builtin)), "stale Wine builtin DLL refreshed");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/syswow64/winegstreamer.dll", root_dir);
    CHECK(!pc5_read_file(file, &text, 4096) && text.len == 17, "the 32-bit one");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/system32/kept.dll", root_dir);
    CHECK(!pc5_read_file(file, &text, 4096) && text.len == 14, "what it had stays as it was");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/system32/sub/deep.dll", root_dir);
    CHECK(!pc5_exists(file), "only the folders' own DLLs");
    path(file, sizeof(file), "%s/prefixes/old/drive_c/users/prospero/x.dll", root_dir);
    CHECK(!pc5_exists(file), "nothing outside system32 and syswow64");
    path(file, sizeof(file), "%s/prefixes/old/pc5/template.txt", root_dir);
    CHECK(!pc5_read_file(file, &text, 4096) && !strncmp((char *)text.data, PC5_VERSION, strlen(PC5_VERSION)), "noted");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/old/drive_c/windows/syswow64/winegstreamer.dll", root_dir);
    unlink(file);
    CHECK(pc5_prefix_system(root_dir, "old", app) == 0 && !pc5_exists(file), "once for each PC5 version");
    CHECK(pc5_prefix_system(root_dir, "default", app) == 0, "not the default prefix");
}

static void test_prefix_dxvk(void)
{
    char root[PC5_PATH], app[PC5_PATH], file[PC5_PATH];
    static const char *const dlls[] = { "d3d8", "d3d9", "d3d10core", "d3d11", "dxgi", "d3d12", "d3d12core" };
    Pc5Buf text = { 0 };

    path(root, sizeof(root), "%s/dxvk-root", work);
    path(app, sizeof(app), "%s/dxvk-app", work);
    for (int f = 0; f < 2; f++)
        for (int d = 0; d < 7; d++) {
            char data[64];
            snprintf(data, sizeof(data), "old %s %d", dlls[d], f);
            path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/%s/%s.dll", root, f ? "syswow64" : "system32", dlls[d]);
            if (!(f == 1 && d == 0)) write_text(file, data);   /* a Windows without the 32-bit d3d8.dll */
            snprintf(data, sizeof(data), "new %s %d", dlls[d], f);
            path(file, sizeof(file), "%s/pc5/prefix/drive_c/windows/%s/%s.dll", app, f ? "syswow64" : "system32", dlls[d]);
            write_text(file, data);
        }
    CHECK(pc5_prefix_dxvk(root, "game", app) == 0, "an app that doesn't name its DXVK: nothing done");
    path(file, sizeof(file), "%s/pc5/dxvk.txt", app);
    write_text(file, "2.6.2-prospero2-pc5\n");
    CHECK(pc5_prefix_dxvk(root, "game", app) == 1, "replaced");
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/syswow64/d3d11.dll", root);
    CHECK(!pc5_read_file(file, &text, 4096) && text.len == 11 && !memcmp(text.data, "new d3d11 1", 11), "the app's DLL");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/system32/d3d12core.dll", root);
    CHECK(!pc5_read_file(file, &text, 4096) && text.len == 15 && !memcmp(text.data, "new d3d12core 0", 15),
          "and VKD3D-Proton's");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/syswow64/d3d8.dll", root);
    CHECK(!pc5_exists(file), "none added where the game's Windows had none");
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/system32/d3d11.dll.pc5-part", root);
    CHECK(!pc5_exists(file), "nothing half-written left");
    path(file, sizeof(file), "%s/prefixes/game/pc5/dxvk.txt", root);
    CHECK(!pc5_read_file(file, &text, 4096) && text.len == 20 && !memcmp(text.data, "2.6.2-prospero2-pc5\n", 20), "noted");
    pc5_buf_free(&text);
    /* once: a DLL changed by hand afterwards stays */
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/system32/d3d9.dll", root);
    write_text(file, "the player's");
    CHECK(pc5_prefix_dxvk(root, "game", app) == 0 && pc5_read_file(file, &text, 4096) == 0 && text.len == 12, "only once");
    pc5_buf_free(&text);
    CHECK(pc5_prefix_dxvk(root, "default", app) == 0, "the default prefix is left alone");
    /* an app missing one of its DLLs: not done, and tried again */
    path(file, sizeof(file), "%s/pc5/dxvk.txt", app);
    write_text(file, "next\n");
    path(file, sizeof(file), "%s/pc5/prefix/drive_c/windows/system32/dxgi.dll", app);
    unlink(file);
    CHECK(pc5_prefix_dxvk(root, "game", app) == -1, "a missing DLL fails");
    path(file, sizeof(file), "%s/prefixes/game/pc5/dxvk.txt", root);
    CHECK(!pc5_read_file(file, &text, 4096) && !memcmp(text.data, "2.6.2", 5), "and isn't noted");
    pc5_buf_free(&text);

    /* pc5_prefix_dx9: user-supplied d3dx9 and d3dcompiler DLLs copied and registered in user.reg */
    CHECK(pc5_prefix_dx9(root, "game") == 0, "no pc5/dx9 folder yet: nothing done");
    path(file, sizeof(file), "%s/pc5/dx9/syswow64/D3DX9_34.DLL", root);
    write_text(file, "dx9-34-x86");
    path(file, sizeof(file), "%s/pc5/dx9/syswow64/d3d9.dll", root);
    write_text(file, "not-a-helper");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    write_text(file, "WINE REGISTRY Version 2\n");
    CHECK(pc5_prefix_dx9(root, "game") == 2, "copied d3dx9_34.dll and registered override");
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/syswow64/d3dx9_34.dll", root);
    CHECK(file_is(file, "dx9-34-x86"), "d3dx9_34.dll copied in lower case");
    path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/syswow64/d3d9.dll", root);
    CHECK(!file_is(file, "not-a-helper"), "non-helper d3d9.dll ignored");
    path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
    CHECK(file_holds_text(file, "\"d3dx9_34\"=\"native,builtin\""), "override added to user.reg");
    CHECK(pc5_prefix_dx9(root, "game") == 0, "idempotent on second call");
    CHECK(pc5_prefix_dx9(root, "default") == 0, "default prefix untouched");

    /* pc5_prefix_xact: Microsoft's XACT from pc5/dx9 for Saints Row 2 alone; never every game's */
    {
        char missing[160], sr2[PC5_PATH];
        path(sr2, sizeof(sr2), "%s/prefixes/game/drive_c/Games/Saints Row 2/SR2_pc.exe", root);
        CHECK(pc5_prefix_xact(root, "game", sr2, missing, sizeof(missing)) == -2 &&
                  !strcmp(missing, "xactengine3_2.dll, xaudio2_2.dll"),
              "Saints Row 2 without Microsoft's XACT in pc5/dx9: both named missing (%s)", missing);
        path(file, sizeof(file), "%s/pc5/dx9/syswow64/XACTENGINE3_2.DLL", root);
        write_text(file, "xact-32");
        path(file, sizeof(file), "%s/pc5/dx9/syswow64/xaudio2_2.dll", root);
        write_text(file, "xaudio-22");
        CHECK(pc5_prefix_dx9(root, "game") == 0, "XACT in pc5/dx9 isn't given to every game");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/syswow64/xaudio2_2.dll", root);
        CHECK(!pc5_is_file(file), "so no game gets it there");
        CHECK(pc5_prefix_xact(root, "game", "/data/Games/Other/game.exe", missing, sizeof(missing)) == 0 && !pc5_is_file(file),
              "nor another game");
        CHECK(pc5_prefix_xact(root, "game", sr2, missing, sizeof(missing)) == 4 && file_is(file, "xaudio-22"),
              "Saints Row 2: both copied and registered");
        path(file, sizeof(file), "%s/prefixes/game/drive_c/windows/syswow64/xactengine3_2.dll", root);
        CHECK(file_is(file, "xact-32"), "in lower case");
        path(file, sizeof(file), "%s/prefixes/game/user.reg", root);
        CHECK(file_holds_text(file, "\"xactengine3_2\"=\"native,builtin\"") &&
                  file_holds_text(file, "\"xaudio2_2\"=\"native,builtin\""),
              "Microsoft's before Wine's, in its prefix");
        CHECK(pc5_prefix_xact(root, "game", sr2, missing, sizeof(missing)) == 0, "once");
        CHECK(pc5_prefix_xact(root, "default", sr2, missing, sizeof(missing)) == 0, "default prefix untouched");
    }

    /* pc5_prefix_dx9_cabs: a game's DirectX cabinets looked for on its first start only */
    char program[PC5_PATH], other[PC5_PATH];
    path(program, sizeof(program), "%s/dx9-games/Ninja/bin/ninja.exe", work);
    path(other, sizeof(other), "%s/dx9-games/Ninja/bin/launcher.exe", work);
    write_text(program, "MZ");
    write_text(other, "MZ");
    path(file, sizeof(file), "%s/prefixes/game/pc5/dx9.txt", root);
    CHECK(pc5_prefix_dx9_cabs(root, "game", program) == 0 && file_holds_text(file, program),
          "a game without cabinets: none, and noted as looked for");
    path(file, sizeof(file), "%s/dx9-games/Ninja/_CommonRedist/DirectX/Jun2010/Jun2010_d3dx9_43_x86.cab", work);
    write_text(file, "not a cabinet");
    CHECK(pc5_prefix_dx9_cabs(root, "game", program) == 0, "not looked for again at the next start");
    path(file, sizeof(file), "%s/prefixes/game/pc5/dx9.txt", root);
    CHECK(pc5_prefix_dx9_cabs(root, "game", other) == -1 && file_holds_text(file, program),
          "another program looks again; a cabinet it can't read fails and isn't noted");
    CHECK(pc5_prefix_dx9_cabs(root, "game", other) == -1, "so it's tried again at the next start");
    path(file, sizeof(file), "%s/dx9-games/Ninja/_CommonRedist/DirectX/Jun2010/Jun2010_d3dx9_43_x86.cab", work);
    unlink(file);
    path(file, sizeof(file), "%s/prefixes/game/pc5/dx9.txt", root);
    CHECK(pc5_prefix_dx9_cabs(root, "game", other) == 0 && file_holds_text(file, other), "and noted once it can be");
    CHECK(pc5_prefix_dx9_cabs(root, "default", program) == 0, "default prefix untouched");
}

static void test_prefix_media(void)
{
    char root[PC5_PATH], app[PC5_PATH], file[PC5_PATH], big[200000];
    static const char fragment[] = "\n[Software\\\\Classes\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}"
                                   "\\\\InprocServer32] 1792812437\n@=\"C:\\\\windows\\\\system32\\\\winegstreamer.dll\"\n";
    Pc5Buf text = { 0 };

    path(root, sizeof(root), "%s/media-root", work);
    path(app, sizeof(app), "%s/media-app", work);
    path(file, sizeof(file), "%s/prefixes/old/system.reg", root);
    write_text(file, "WINE REGISTRY Version 2\n\n[Software\\\\Wine] 1\n");
    CHECK(pc5_prefix_media(root, "old", app) == -1, "no fragment in the app: nothing done");
    path(file, sizeof(file), "%s/pc5/prefix-media.reg", app);
    write_text(file, fragment);
    CHECK(pc5_prefix_media(root, "old", app) == 1, "an old prefix gets the registrations");
    path(file, sizeof(file), "%s/prefixes/old/system.reg", root);
    CHECK(!pc5_read_file(file, &text, 1u << 20) && text.len == strlen("WINE REGISTRY Version 2\n\n[Software\\\\Wine] 1\n") + strlen(fragment)
          && !memcmp(text.data + text.len - strlen(fragment), fragment, strlen(fragment)), "appended at the end");
    pc5_buf_free(&text);
    CHECK(pc5_prefix_media(root, "old", app) == 0, "and only once");
    /* The default prefix, and a name that spans two reads of a large file. */
    memset(big, 'x', sizeof(big));
    memcpy(big + 65536 - 5, "winegstreamer.dll", 17);
    big[sizeof(big) - 1] = 0;
    path(file, sizeof(file), "%s/prefix/system.reg", root);
    write_text(file, big);
    CHECK(pc5_prefix_media(root, "default", app) == 0, "found across two reads");
    CHECK(pc5_prefix_media(root, "missing", app) == -1, "no prefix: nothing done");
}

/* A picture of one colour, as a PNG file. */
static void write_png(const char *file, int w, int h, uint32_t color)
{
    Pc5Image image = { 0 };
    Pc5Buf png = { 0 };
    char dir[PC5_PATH];

    pc5_copy(dir, sizeof(dir), file);
    *strrchr(dir, '/') = 0;
    pc5_mkdirs(dir);
    if (!pc5_image_new(&image, w, h)) {
        for (int i = 0; i < w * h; i++) image.px[i] = color;
        if (!pc5_image_png(&image, &png)) pc5_write_file(file, png.data, png.len);
    }
    pc5_image_free(&image);
    pc5_buf_free(&png);
}

/* The forwarder program a tile is made from, as the app carries it. */
static void make_tile_template(char *dir, size_t size)
{
    char file[PC5_PATH];
    path(dir, size, "%s/app/pc5/forwarder", work);
    path(file, sizeof(file), "%s/eboot.bin", dir);
    write_text(file, "forwarder program");
    path(file, sizeof(file), "%s/sce_module/libc.prx", dir);
    write_text(file, "its libc");
}

static int has_text(const char *file, const char *text)
{
    Pc5Buf buf = { 0 };
    int found = !pc5_read_file(file, &buf, 1u << 20) && !pc5_buf_terminate(&buf) && strstr((char *)buf.data, text);
    pc5_buf_free(&buf);
    return found;
}

/* A game's home screen tile: made in the PS5 Forwarder Format, found again,
 * kept when made twice, taken away; another app's tile left alone. */
static void test_home(void)
{
    char root[PC5_PATH], tiles[PC5_PATH], template_dir[PC5_PATH], file[PC5_PATH], id[PC5_HOME_ID], again[PC5_HOME_ID];
    char error[PC5_ERROR] = "", missing[PC5_PATH];
    Pc5Image cover = { 0 }, icon = { 0 };
    Pc5Buf png = { 0 };

    path(root, sizeof(root), "%s/home-root", work);
    path(tiles, sizeof(tiles), "%s/homebrew", work);
    make_tile_template(template_dir, sizeof(template_dir));
    /* The game's cover: blue at the top, orange below. */
    if (!pc5_image_new(&cover, PC5_COVER_WIDTH, PC5_COVER_HEIGHT)) {
        for (int y = 0; y < PC5_COVER_HEIGHT; y++)
            for (int x = 0; x < PC5_COVER_WIDTH; x++)
                cover.px[y * PC5_COVER_WIDTH + x] = y < PC5_COVER_HEIGHT / 2 ? 0xff2050e0u : 0xffe08020u;
        path(file, sizeof(file), "%s/prefixes/neon/pc5/cover.bin", root);
        path(missing, sizeof(missing), "%s/prefixes/neon/pc5", root);
        pc5_mkdirs(missing);
        pc5_cover_save(file, &cover, 0xff2050e0u);
    }
    pc5_image_free(&cover);

    CHECK(!pc5_home_find(tiles, "neon", id) && !id[0], "no tile yet");
    CHECK(!pc5_home_add(tiles, template_dir, root, "neon", "neon", "Neon Drift", id, error, sizeof(error)),
          "tile made: %s", error);
    CHECK(strlen(id) == 9 && !strncmp(id, "PPSA99", 6) && atoi(id + 4) >= 99200 && atoi(id + 4) <= 99899,
          "in the forwarders' range: %s", id);
    path(file, sizeof(file), "%s/%s/eboot.bin", tiles, id);
    CHECK(has_text(file, "forwarder program"), "the forwarder program, byte for byte");
    path(file, sizeof(file), "%s/%s/sce_module/libc.prx", tiles, id);
    CHECK(has_text(file, "its libc"), "and its libc");
    path(file, sizeof(file), "%s/%s/forwarder.json", tiles, id);
    CHECK(has_text(file, "\"target\": \"" PC5_TITLE_ID "\"") && has_text(file, "\"--rom\"") &&
          has_text(file, "\"neon\"") && has_text(file, "\"--exit-after-game\"") &&
          has_text(file, "\"format\": \"ps5-forwarder/1\"") && has_text(file, "PC5 " PC5_VERSION),
          "it starts PC5 with the game, closing after it");
    path(file, sizeof(file), "%s/%s/sce_sys/param.json", tiles, id);
    CHECK(has_text(file, "\"titleName\": \"Neon Drift\"") && has_text(file, id) &&
          has_text(file, "PS5FORWARDER0000"), "named after the game");
    path(file, sizeof(file), "%s/%s/sce_sys/icon0.png", tiles, id);
    CHECK(!pc5_read_file(file, &png, 4u << 20) && !pc5_image_decode(png.data, png.len, &icon) && icon.w == 512 &&
          icon.h == 512, "a 512 x 512 PNG picture: %dx%d", icon.w, icon.h);
    if (icon.px) {
        uint32_t top = icon.px[100 * 512 + 256], bottom = icon.px[400 * 512 + 256], edge = icon.px[256 * 512 + 4];
        CHECK((top & 0xff) > 0xc0 && ((top >> 16) & 0xff) < 0x40, "the cover in front, its blue top: %08x", top);
        CHECK(((bottom >> 16) & 0xff) > 0xc0, "its orange bottom: %08x", bottom);
        CHECK(((edge >> 16) & 0xff) < 0xa0 && (edge & 0xff) < 0xa0, "a dimmed copy behind: %08x", edge);
    }
    pc5_image_free(&icon);
    pc5_buf_free(&png);
    CHECK(pc5_home_find(tiles, "neon", again) && !strcmp(again, id), "found again: %s", again);
    CHECK(!pc5_home_find(tiles, "neo", again), "only that game's");
    CHECK(!pc5_home_add(tiles, template_dir, root, "neon", "neon", "Neon Drift", again, error, sizeof(error)) &&
          !strcmp(again, id), "made twice: the same tile");
    /* Another app's tile for a game of the same name is left alone. */
    path(file, sizeof(file), "%s/PPSA99300/forwarder.json", tiles);
    write_text(file, "{\"format\": \"ps5-forwarder/1\", \"target\": \"PPSA99008\", \"args\": [\"--rom\", \"neon\"]}");
    path(file, sizeof(file), "%s/PPSA99300/eboot.bin", tiles);
    write_text(file, "x");
    /* A game without a cover gets a plain picture. */
    CHECK(!pc5_home_add(tiles, template_dir, root, "plain", "plain", "Plain", again, error, sizeof(error)) &&
          strcmp(again, id), "a game without a cover: its own tile %s", again);
    CHECK(pc5_home_remove(tiles, "neon") == 1, "taken away");
    CHECK(!pc5_home_find(tiles, "neon", again), "gone");
    path(file, sizeof(file), "%s/%s", tiles, id);
    CHECK(!pc5_exists(file), "its folder deleted");
    path(file, sizeof(file), "%s/PPSA99300/forwarder.json", tiles);
    CHECK(pc5_exists(file), "another app's tile stays");
    CHECK(pc5_home_remove(tiles, "neon") == 0 && pc5_home_remove(tiles, "plain") == 1, "each game's own");
    path(missing, sizeof(missing), "%s/nowhere", work);
    CHECK(pc5_home_add(tiles, missing, root, "neon", "neon", "Neon Drift", id, error, sizeof(error)) == -1 &&
          strstr(error, "pc5/forwarder") && !id[0], "no tile program: %s", error);
}

/* A PC5 game in root as an install leaves it, without its profile when profile is 0. */
static void make_tile_game(const char *root, const char *id, const char *title, const char *program, int profile)
{
    Pc5Info info = { "", "", "", 64, PC5_API_D3D11, 5, 1, "", "" };
    char file[PC5_PATH], from[PC5_PATH], text[2048], error[PC5_ERROR];

    pc5_copy(info.title, sizeof(info.title), title);
    pc5_copy(info.folder, sizeof(info.folder), title);
    snprintf(info.exe, sizeof(info.exe), "%s.exe", id);
    path(file, sizeof(file), "%s/profiles", root);
    pc5_mkdirs(file);
    path(file, sizeof(file), "%s/prefixes/%s/system.reg", root, id);
    write_text(file, "WINE REGISTRY Version 2\n");
    path(file, sizeof(file), "%s/prefixes/%s/user.reg", root, id);
    write_text(file, "WINE REGISTRY Version 2\n");
    pc5_info_text(&info, text, sizeof(text));
    path(file, sizeof(file), "%s/prefixes/%s/pc5/info.txt", root, id);
    write_text(file, text);
    path(from, sizeof(from), "%s/%s", programs, program);
    path(file, sizeof(file), "%s/prefixes/%s/drive_c/Games/%s/%s.exe", root, id, title, id);
    copy_file(from, file);
    if (profile) CHECK(!pc5_profile_refresh(root, id, error, sizeof(error)), "%s's profile: %s", id, error);
}

/* A tile's game readied without PC5's screens: its tile file read, what a stopped
 * install left finished, the game found, .NET copied, its profile written again. */
static void test_tile(void)
{
    char app[PC5_PATH], root[PC5_PATH], file[PC5_PATH], game[PC5_ID], error[PC5_ERROR];
    Pc5TilePrep *prep = pc5_alloc(sizeof(*prep));
    Pc5Buf text = { 0 };
    int step, steps;

    path(app, sizeof(app), "%s/tile-app", work);
    path(root, sizeof(root), "%s/tile-root", work);
    pc5_mkdirs(app);

    /* The tile file. */
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == 0 && !game[0], "PC5 itself: not a tile");
    path(file, sizeof(file), "%s/pc5-tile.json", app);
    write_text(file, "{\n  \"format\": \"pc5-tile/1\",\n  \"game\": \"tilegame\",\n  \"pc5\": \"1.9.6\"\n}\n");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == 1 && !strcmp(game, "tilegame"), "a tile: %s", game);
    write_text(file, "{\"format\": \"pc5-tile/2\", \"game\": \"tilegame\"}");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == -1 && !game[0] && strstr(error, "doesn't know"),
          "another format: %s", error);
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": \"../tilegame\"}");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == -1 && !game[0], "not a profile id: %s", error);
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": \"TileGame\"}");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == -1, "upper case isn't an id");
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": 7}");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == -1, "a number isn't an id");
    write_text(file, "{\"format\": \"pc5-tile/1\"}");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == -1 && strstr(error, "which game"), "no game: %s", error);
    write_text(file, "not json");
    CHECK(pc5_tile_read(app, game, error, sizeof(error)) == -1 && strstr(error, "can't be read"), "not JSON: %s", error);

    /* A game whose install stopped before its profile was written, and a stopped install's
     * staging folder: both finished before the game starts. */
    make_tile_game(root, "tilegame", "Tile Game", "game64.exe", 0);
    path(file, sizeof(file), "%s/prefixes/.installing-other/drive_c/big.pak", root);
    write_text(file, "half a game");
    pc5_tile_prepare_begin(prep, root, app, "tilegame");
    for (steps = 0; !(step = pc5_tile_prepare_step(prep, 5)) && steps < 1000; steps++) {}
    CHECK(step == 1, "readied: %d %s", step, prep->error);
    CHECK(!strcmp(prep->title, "Tile Game") && prep->found && prep->pc5 && !prep->copying, "its name: %s", prep->title);
    CHECK(pc5_tile_prepare_step(prep, 5) == 1, "ready stays ready");
    pc5_tile_prepare_end(prep);
    path(file, sizeof(file), "%s/profiles/tilegame.profile", root);
    CHECK(!pc5_read_file(file, &text, 64 * 1024) && !pc5_buf_terminate(&text) &&
          strstr((char *)text.data, "id = tilegame") && strstr((char *)text.data, "TileGame.exe") == NULL &&
          strstr((char *)text.data, "tilegame.exe"), "its profile written: %s", text.len ? (char *)text.data : "");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/prefixes/.installing-other", root);
    CHECK(!pc5_exists(file), "the stopped install cleared");
    path(file, sizeof(file), "%s/pc5/last.txt", root);
    CHECK(!pc5_read_file(file, &text, 256) && text.len == 8 && !memcmp(text.data, "tilegame", 8), "the last game played");
    pc5_buf_free(&text);

    /* A Steam game started from its tile: the Steam emulator put in place as from PC5's library
     * (Alien Breed: a tile start skipped it, and the game closed at once), and what it met of
     * Steam kept for a report. */
    {
        char emulator[PC5_PATH], put[PC5_PATH];
        path(emulator, sizeof(emulator), "%s/pc5/steam/steam_api64.dll", app);
        path(file, sizeof(file), "%s/engine.dll", programs);
        copy_file(file, emulator);
        make_tile_game(root, "tilesteam", "Tile Steam", "steam64.exe", 0);
        pc5_tile_prepare_begin(prep, root, app, "tilesteam");
        for (steps = 0; !(step = pc5_tile_prepare_step(prep, 5)) && steps < 1000; steps++) {}
        CHECK(step == 1, "a Steam game readied: %d %s", step, prep->error);
        pc5_tile_prepare_end(prep);
        path(put, sizeof(put), "%s/prefixes/tilesteam/drive_c/Games/Tile Steam/steam_api64.dll", root);
        CHECK(same_files(put, emulator), "the Steam emulator beside its program");
        path(file, sizeof(file), "%s/prefixes/tilesteam/pc5/steam-check.txt", root);
        CHECK(file_holds_text(file, "PC5's Steam emulator, put there"), "what it met of Steam kept");
    }

    /* Its controls changed in PC5 since: the profile follows at the tile's next start. */
    {
        Pc5Controls controls;
        pc5_controls_load(root, "tilegame", &controls);
        controls.mode = PC5_PAD_KEYBOARD;
        CHECK(!pc5_controls_save(root, "tilegame", &controls), "controls saved");
        pc5_tile_prepare_begin(prep, root, app, "tilegame");
        while (!(step = pc5_tile_prepare_step(prep, 5))) {}
        pc5_tile_prepare_end(prep);
        path(file, sizeof(file), "%s/profiles/tilegame.profile", root);
        CHECK(step == 1 && !pc5_read_file(file, &text, 64 * 1024) && !pc5_buf_terminate(&text) &&
              strstr((char *)text.data, "mode = keyboard"), "the new controller mode: %s",
              text.len ? (char *)text.data : "");
        pc5_buf_free(&text);
    }

    /* Its game uninstalled: the reason PC5's screens give. */
    pc5_tile_prepare_begin(prep, root, app, "gone");
    while (!(step = pc5_tile_prepare_step(prep, 5))) {}
    CHECK(step == -1 && strstr(prep->error, "isn't in PC5 any more") && !strcmp(prep->title, "gone") && !prep->found,
          "a game no longer there: %s", prep->error);
    CHECK(pc5_tile_prepare_step(prep, 5) == -1, "and stays so");
    pc5_tile_prepare_end(prep);
    /* Its Windows folder gone. */
    make_tile_game(root, "broken", "Broken", "game64.exe", 1);
    path(file, sizeof(file), "%s/prefixes/broken/system.reg", root);
    unlink(file);
    pc5_tile_prepare_begin(prep, root, app, "broken");
    while (!(step = pc5_tile_prepare_step(prep, 5))) {}
    CHECK(step == -1 && strstr(prep->error, "Windows folder is missing") && !strcmp(prep->title, "Broken"),
          "a game that can't start: %s", prep->error);
    pc5_tile_prepare_end(prep);

    /* A .NET game started the first time: Wine Mono's runtime copied from the tile's app. */
    make_tile_game(root, "dotgame", "Dot Game", "dotnet.exe", 1);
    path(file, sizeof(file), "%s/pc5/mono-version.txt", app);
    write_text(file, "11.3.0\n");
    path(file, sizeof(file), "%s/pc5/mono.list", app);
    write_text(file, "mono-2.0/\nmono-2.0/bin/\nmono-2.0/bin/libmono-2.0-x86_64.dll\n");
    path(file, sizeof(file), "%s/pc5/mono/mono-2.0/bin/libmono-2.0-x86_64.dll", app);
    write_text(file, "libmono");
    pc5_tile_prepare_begin(prep, root, app, "dotgame");
    for (steps = 0; !(step = pc5_tile_prepare_step(prep, 1)) && steps < 1000; steps++) {}
    pc5_tile_prepare_end(prep);
    path(file, sizeof(file), "%s/pc5/mono-11.3.0/.complete", root);
    CHECK(step == 1 && pc5_is_file(file), "its runtime copied: %d %s", step, prep->error);
    /* The app's runtime incomplete: why, before Wine is started. */
    path(file, sizeof(file), "%s/pc5/mono-11.3.0", root);
    {
        Pc5Remove remove = { 0 };
        pc5_tree_delete_begin(&remove, file);
        while (pc5_remove_step(&remove, 5)) {}
        pc5_remove_end(&remove);
    }
    path(file, sizeof(file), "%s/pc5/mono/mono-2.0/bin/libmono-2.0-x86_64.dll", app);
    unlink(file);
    pc5_tile_prepare_begin(prep, root, app, "dotgame");
    while (!(step = pc5_tile_prepare_step(prep, 5))) {}
    CHECK(step == -1 && strstr(prep->error, ".NET runtime"), "a runtime file missing: %s", prep->error);
    pc5_tile_prepare_end(prep);
    pc5_free(prep);
}

/* Where needle is in data, or NULL. */
static const uint8_t *find_bytes(const void *data, size_t size, const void *needle, size_t n)
{
    const uint8_t *d = data;
    for (size_t i = 0; n && i + n <= size; i++)
        if (!memcmp(d + i, needle, n)) return d + i;
    return NULL;
}

/* A made-up lapy.elf with PC5's ID where the real one has it: two inlined compares and
 * its log line's name. */
static size_t fake_lapy(uint8_t *out, size_t size)
{
    static const uint8_t compare_a[] = { 0x48, 0xb8, 'P', 'P', 'S', 'A', '1', '1', '0', '1', 0x0f, 0xb7, 0x8d, 0x18,
                                         0xff, 0xff, 0xff, 0x48, 0x33, 0x85, 0x10, 0xff, 0xff, 0xff, 0xbb, 0x04, 0, 0,
                                         0, 0x48, 0x83, 0xf1, '8', 0x48, 0x09, 0xc1 };
    static const uint8_t compare_b[] = { 0x48, 0xb9, 'P', 'P', 'S', 'A', '1', '1', '0', '1', 0x0f, 0xb7, 0x55, 0xb8,
                                         0x48, 0x33, 0x4d, 0xb0, 0x31, 0xc0, 0x48, 0x83, 0xf2, '8', 0x48, 0x09, 0xca };
    static const char name[] = "LAPYOWN\0PPSA11018\0Unknown kernel";
    size_t n = 0;
    memset(out, 0xcc, size);
    memcpy(out, "\x7f" "ELF", 4);
    n = 64;
    memcpy(out + n, compare_a, sizeof(compare_a)), n += sizeof(compare_a) + 40;
    memcpy(out + n, compare_b, sizeof(compare_b)), n += sizeof(compare_b) + 40;
    memcpy(out + n, name, sizeof(name)), n += sizeof(name) + 16;
    return n;
}

/* The home screen's background as the shell reads it: a DDS of BC7 mode 6 blocks. */
static void test_dds(void)
{
    uint32_t pixels[8 * 4];
    uint8_t out[148 + 2 * 16];

    for (int i = 0; i < 8 * 4; i++) pixels[i] = i < 4 * 4 ? 0xff102030u : 0xffc08040u;   /* two blocks... */
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 8; x++) pixels[y * 8 + x] = x < 4 ? 0xff102030u : 0xffc08040u;
    CHECK(pc5_dds_size(8, 4) == sizeof(out), "size: %zu", pc5_dds_size(8, 4));
    CHECK(!pc5_dds_bc7(pixels, 8, 4, 8, out) && !memcmp(out, "DDS ", 4) && out[4] == 124 && out[12] == 4 && out[16] == 8 &&
          !memcmp(out + 84, "DX10", 4) && out[128] == 98 && out[132] == 3 && out[140] == 1 && out[144] == 1,
          "a DX10 header, BC7_UNORM, one 2D surface, alpha straight");
    CHECK((out[148] & 0x7f) == 0x40 && (out[164] & 0x7f) == 0x40, "mode 6 blocks: %02x %02x", out[148], out[164]);
    CHECK(memcmp(out + 148, out + 164, 16), "each block its own colour");
    CHECK(pc5_dds_bc7(pixels, 6, 4, 8, out) == -1 && pc5_dds_bc7(pixels, 8, 3, 8, out) == -1 &&
          pc5_dds_bc7(pixels, 8, 4, 4, out) == -1, "sides of 4s only, a whole row");
}

/* A log line kept, for the checks. */
static void test_log_line(void *context, const char *line)
{
    snprintf((char *)context, PC5_PATH + 200, "%s", line);
}

/* Making a game's tile as an app of its own that runs from PC5's folder: only what the
 * console starts in it, PC5's folder named as its runtime; made again in place; refreshed
 * when PC5's program changes; taken away leaving PC5 whole. */
static void test_tile_make(void)
{
    char pc5[PC5_PATH], tiles[PC5_PATH], root[PC5_PATH], file[PC5_PATH], other[PC5_PATH], id[16], again[16],
         game[PC5_ID], runtime[PC5_PATH], error[PC5_ERROR];
    uint8_t *lapy = pc5_alloc(4096), *copy = pc5_alloc(4096);
    size_t lapy_size = fake_lapy(lapy, 4096);
    Pc5Buf text = { 0 }, param = { 0 };
    struct stat a, b;

    /* The helper's ID changed where the console's helper checks it. */
    memcpy(copy, lapy, lapy_size);
    CHECK(!pc5_tile_lapy_patch(copy, lapy_size, "PPSA99437", error, sizeof(error)), "patched: %s", error);
    CHECK(!find_bytes(copy, lapy_size, "PPSA1101", 8) && find_bytes(copy, lapy_size, "PPSA9943", 8) &&
          find_bytes(copy, lapy_size, "PPSA99437\0", 10), "every PPSA11018 now PPSA99437");
    {
        const uint8_t *x = find_bytes(copy, lapy_size, "\x48\x83\xf1", 3), *y = find_bytes(copy, lapy_size, "\x48\x83\xf2", 3);
        CHECK(x && y && x[3] == '7' && y[3] == '7', "and the ninth character's compares");
        size_t changed = 0;
        for (size_t i = 0; i < lapy_size; i++) changed += copy[i] != lapy[i];
        CHECK(changed == 15, "15 bytes changed: %zu", changed);
    }
    memcpy(copy, lapy, lapy_size);
    CHECK(pc5_tile_lapy_patch(copy, lapy_size, "CUSA99437", error, sizeof(error)) == -1, "a tile's ID is PPSA");
    CHECK(pc5_tile_lapy_patch(copy, lapy_size, "PPSA9943", error, sizeof(error)) == -1, "and nine characters");
    copy[lapy_size - 40] = 'X';
    memcpy(copy + 64 + 9, "9", 1);
    CHECK(pc5_tile_lapy_patch(copy, lapy_size, "PPSA99437", error, sizeof(error)) == -1 && strstr(error, "isn't the one"),
          "another helper: %s", error);

    /* PC5's own param.json, the tile's. */
    path(file, sizeof(file), "%s/../../sce_sys/param.json", fixtures);
    CHECK(!pc5_read_file(file, &text, 64 * 1024), "PC5's param.json");
    CHECK(!pc5_tile_param((const char *)text.data, text.len, "PPSA99437", "Neon \"Drift\" \\ II", &param) &&
          strstr((char *)param.data, "\"titleId\": \"PPSA99437\"") && strstr((char *)param.data, "\"conceptId\": \"99437\"") &&
          strstr((char *)param.data, "\"contentId\": \"UP0000-PPSA99437_00-PC5TILE000000000\"") &&
          strstr((char *)param.data, "\"titleName\": \"Neon \\\"Drift\\\" \\\\ II\"") &&
          !strstr((char *)param.data, "11018") && strstr((char *)param.data, "\"attribute3\": 524352"),
          "the tile's: %s", param.len ? (char *)param.data : "");
    pc5_buf_free(&param);
    CHECK(pc5_tile_param("{\"titleId\": \"PPSA11018\"}", 24, "PPSA99437", "x", &param) == -1, "not a whole param.json");

    /* PC5's folder as installed. */
    path(tiles, sizeof(tiles), "%s/tile-drive/homebrew", work);
    path(pc5, sizeof(pc5), "%s/PPSA11018", tiles);
    path(root, sizeof(root), "%s/tile-drive/prospero-win", work);
    path(file, sizeof(file), "%s/eboot.bin", pc5);
    write_text(file, "PC5's program");
    path(file, sizeof(file), "%s/sce_module/libc.prx", pc5);
    write_text(file, "its libc");
    path(file, sizeof(file), "%s/win/wine/lib/wine/x86_64-unix/ntdll.prx", pc5);
    write_text(file, "Wine");
    path(file, sizeof(file), "%s/pc5/fonts.bin", pc5);
    write_text(file, "fonts");
    path(file, sizeof(file), "%s/sce_sys", pc5);
    pc5_mkdirs(file);
    path(file, sizeof(file), "%s/sce_sys/param.json", pc5);
    CHECK(!pc5_write_file(file, text.data, text.len), "PC5's param.json in its folder");
    path(file, sizeof(file), "%s/sce_sys/pic0.dds", pc5);
    write_text(file, "PC5's background");
    path(file, sizeof(file), "%s/lapy.elf", pc5);
    pc5_write_file(file, lapy, lapy_size);
    path(file, sizeof(file), "%s/profiles", root);
    pc5_mkdirs(file);
    pc5_buf_free(&text);

    Pc5TileMake make = { tiles, pc5, root, "neon", "neon", "Neon Drift", NULL };
    CHECK(pc5_tile_make(&make, id, error, sizeof(error)) == PC5_TILE_MADE && strlen(id) == 9 && !strncmp(id, "PPSA99", 6),
          "made: %s %s", id, error);
    path(file, sizeof(file), "%s/%s/eboot.bin", tiles, id);
    CHECK(!stat(file, &a) && (a.st_mode & 0111) && !pc5_read_file(file, &text, 64) && text.len == 13 &&
          !memcmp(text.data, "PC5's program", 13), "PC5's program in it, runnable");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/%s/sce_module/libc.prx", tiles, id);
    CHECK(!stat(file, &a) && (a.st_mode & 0111), "and its libc");
    path(file, sizeof(file), "%s/%s/win", tiles, id);
    path(other, sizeof(other), "%s/%s/pc5", tiles, id);
    CHECK(!pc5_exists(file) && !pc5_exists(other), "no Wine and no PC5 files in it: they are PC5's folder's");
    /* No background of its own: PC5's behind its tile. */
    path(file, sizeof(file), "%s/%s/sce_sys/pic0.dds", tiles, id);
    CHECK(!pc5_read_file(file, &text, 64) && text.len == 16 && !memcmp(text.data, "PC5's background", 16),
          "PC5's background behind it");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/%s/lapy.elf", tiles, id);
    CHECK(!stat(file, &a) && (a.st_mode & 0111) && !pc5_read_file(file, &text, 8192) && find_bytes(text.data, text.len, id, 9) &&
          !find_bytes(text.data, text.len, "PPSA1101", 8), "its own lapy.elf, for its ID");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/lapy.elf", pc5);
    CHECK(!pc5_read_file(file, &text, 8192) && text.len == lapy_size && !memcmp(text.data, lapy, lapy_size),
          "PC5's lapy.elf untouched");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/%s/sce_sys/param.json", tiles, id);
    CHECK(!pc5_read_file(file, &text, 64 * 1024) && !pc5_buf_terminate(&text) && strstr((char *)text.data, id) &&
          strstr((char *)text.data, "\"titleName\": \"Neon Drift\""), "its param.json, the game's name");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/%s/sce_sys/icon0.png", tiles, id);
    {
        Pc5Image icon = { 0 };
        CHECK(!pc5_read_file(file, &text, 4u << 20) && !pc5_image_decode(text.data, text.len, &icon) && icon.w == 512,
              "its own picture");
        pc5_image_free(&icon);
        pc5_buf_free(&text);
    }
    path(file, sizeof(file), "%s/%s", tiles, id);
    CHECK(pc5_tile_read_all(file, game, runtime, sizeof(runtime), error, sizeof(error)) == 1 && !strcmp(game, "neon") &&
          !strcmp(runtime, pc5), "its game and its runtime, PC5's folder: %s %s", game, runtime);
    CHECK(pc5_home_find(tiles, "neon", again) && !strcmp(again, id), "found as the game's tile");
    CHECK(count_entries(tiles, ".staging-") == 0, "nothing staged left");

    /* A tile's file naming its runtime: an absolute path, or none at all (a hand-made copy). */
    path(other, sizeof(other), "%s/tile-files", work);
    path(file, sizeof(file), "%s/pc5-tile.json", other);
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": \"neon\"}");
    CHECK(pc5_tile_read_all(other, game, runtime, sizeof(runtime), error, sizeof(error)) == 1 && !runtime[0],
          "no runtime: in the tile");
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": \"neon\", \"runtime\": \"data/homebrew/PPSA11018\"}");
    CHECK(pc5_tile_read_all(other, game, runtime, sizeof(runtime), error, sizeof(error)) == -1 && strstr(error, "where PC5"),
          "a relative runtime: %s", error);
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": \"neon\", \"runtime\": \"/data/homebrew/../x\"}");
    CHECK(pc5_tile_read_all(other, game, runtime, sizeof(runtime), error, sizeof(error)) == -1, "no .. in it");
    write_text(file, "{\"format\": \"pc5-tile/1\", \"game\": \"neon\", \"runtime\": \"/data/My \\\"PC5\\\"\"}");
    CHECK(pc5_tile_read_all(other, game, runtime, sizeof(runtime), error, sizeof(error)) == 1 &&
          !strcmp(runtime, "/data/My \"PC5\""), "quotes in it: %s", runtime);

    /* Made again: the same ID. */
    CHECK(pc5_tile_make(&make, again, error, sizeof(error)) == PC5_TILE_MADE && !strcmp(again, id), "made again: %s", error);

    /* PC5 updated: the tile gets its new program; one already current is left. */
    CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL) == 0, "current: nothing to do");
    path(file, sizeof(file), "%s/eboot.bin", pc5);
    write_text(file, "PC5's new program");
    {
        char line[PC5_PATH + 200] = "";
        CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, test_log_line, line) == 1 && strstr(line, "PC5 tile refreshed") &&
              strstr(line, id) && strstr(line, "program=1 art=0"), "refreshed: %s", line);
    }
    path(file, sizeof(file), "%s/%s/eboot.bin", tiles, id);
    CHECK(!pc5_read_file(file, &text, 64) && text.len == 17 && !memcmp(text.data, "PC5's new program", 17),
          "its new program");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/%s/sce_sys/param.json", tiles, id);
    CHECK(pc5_exists(file), "its name and picture kept");
    CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL) == 0, "and current again");

    /* Its art: the game's background behind its tile, 1920x1080 and a 4K BC7 DDS, and its tile
     * picture in front; the console's copies of a registered tile too. */
    {
        char user[PC5_PATH], dir[PC5_PATH];
        Pc5Image background = { 0 }, picture = { 0 };
        path(user, sizeof(user), "%s/tile-user", work);
        path(dir, sizeof(dir), "%s/appmeta/%s", user, id);
        pc5_mkdirs(dir);
        path(dir, sizeof(dir), "%s/app/%s/sce_sys", user, id);
        pc5_mkdirs(dir);
        CHECK(!pc5_image_new(&background, PC5_BACKGROUND_WIDTH, PC5_BACKGROUND_HEIGHT), "a background");
        for (int i = 0; background.px && i < background.w * background.h; i++) background.px[i] = 0xff3060c0u;
        path(file, sizeof(file), "%s/prefixes/neon/pc5", root);
        pc5_mkdirs(file);
        path(file, sizeof(file), "%s/prefixes/neon/pc5/background.bin", root);
        CHECK(!pc5_cover_save(file, &background, 0), "saved as PC5 keeps it");
        CHECK(!pc5_image_new(&picture, PC5_ICON_SIZE, PC5_ICON_SIZE), "a tile picture");
        for (int i = 0; picture.px && i < picture.w * picture.h; i++) picture.px[i] = 0xffe02040u;
        path(file, sizeof(file), "%s/prefixes/neon/pc5/icon.bin", root);
        CHECK(!pc5_cover_save(file, &picture, 0), "saved as PC5 keeps it");
        pc5_image_free(&background);
        pc5_image_free(&picture);
        /* Newer than the tile's art: the refresh makes it again (the files' times, a second apart). */
        path(file, sizeof(file), "%s/%s/sce_sys/icon0.png", tiles, id);
        {
            struct timespec old[2] = { { 1000000000, 0 }, { 1000000000, 0 } };
            utimensat(AT_FDCWD, file, old, 0);
        }
        char line[PC5_PATH + 200] = "";
        CHECK(pc5_tile_refresh(tiles, pc5, root, user, test_log_line, line) == 1 && strstr(line, "program=0 art=1"),
              "its art again: %s", line);
        Pc5Image shown = { 0 };
        CHECK(!pc5_read_file(file, &text, 4u << 20) && !pc5_image_decode(text.data, text.len, &shown) &&
              shown.w == 512 && (shown.px[256 * 512 + 256] & 0xffffffu) == 0xe02040u,
              "its tile picture in front: %06x", shown.px ? (unsigned)(shown.px[256 * 512 + 256] & 0xffffffu) : 0);
        pc5_image_free(&shown);
        pc5_buf_free(&text);
        path(file, sizeof(file), "%s/%s/sce_sys/pic0.png", tiles, id);
        CHECK(!pc5_read_file(file, &text, 8u << 20) && !pc5_image_decode(text.data, text.len, &shown) &&
              shown.w == 1920 && shown.h == 1080 && (shown.px[540 * 1920 + 960] & 0xffffffu) == 0x3060c0u,
              "the game's background behind it, 1920x1080: %dx%d", shown.w, shown.h);
        pc5_image_free(&shown);
        pc5_buf_free(&text);
        path(file, sizeof(file), "%s/%s/sce_sys/pic0.dds", tiles, id);
        path(other, sizeof(other), "%s/%s/sce_sys/pic1.dds", tiles, id);
        {
            Pc5Buf dds = { 0 };
            CHECK(!pc5_read_file(file, &text, 16u << 20) && text.len == pc5_dds_size(3840, 2160) &&
                  !memcmp(text.data, "DDS ", 4) && text.data[128] == 98 && !pc5_read_file(other, &dds, 16u << 20) &&
                  dds.len == text.len && !memcmp(dds.data, text.data, text.len), "and as 4K BC7 DDS, both: %zu", text.len);
            pc5_buf_free(&dds);
        }
        pc5_buf_free(&text);
        path(file, sizeof(file), "%s/appmeta/%s/icon0.png", user, id);
        path(other, sizeof(other), "%s/app/%s/sce_sys/pic0.dds", user, id);
        CHECK(pc5_is_file(file) && pc5_is_file(other), "the console's copies too");
        CHECK(pc5_tile_refresh(tiles, pc5, root, user, NULL, NULL) == 0, "and nothing to do after");
    }

    /* PC5 without its helper: nothing made, nothing left. */
    path(file, sizeof(file), "%s/lapy.elf", pc5);
    path(other, sizeof(other), "%s/lapy.elf.kept", pc5);
    rename(file, other);
    Pc5TileMake second = { tiles, pc5, root, "plain", "plain", "Plain", NULL };
    CHECK(pc5_tile_make(&second, again, error, sizeof(error)) == PC5_TILE_FAILED && !again[0] && strstr(error, "lapy.elf"),
          "no helper: %s", error);
    CHECK(!pc5_home_find(tiles, "plain", again), "no tile for it");
    CHECK(count_entries(tiles, ".staging-") == 0, "nothing staged left after it");
    rename(other, file);
    Pc5TileMake relative = { tiles, "homebrew/PPSA11018", root, "plain", "plain", "Plain", NULL };
    CHECK(pc5_tile_make(&relative, again, error, sizeof(error)) == PC5_TILE_FAILED, "PC5's folder as an absolute path only");

    /* A refresh cut short after its other files (here: the helper, gone): the tile keeps its old
     * program, so the next refresh does it all again. */
    path(file, sizeof(file), "%s/eboot.bin", pc5);
    write_text(file, "PC5's third program");
    path(file, sizeof(file), "%s/lapy.elf", pc5);
    path(other, sizeof(other), "%s/lapy.elf.kept", pc5);
    rename(file, other);
    CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL) == 0, "the helper gone: not refreshed");
    path(file, sizeof(file), "%s/%s/eboot.bin", tiles, id);
    CHECK(!pc5_read_file(file, &text, 64) && text.len == 17 && !memcmp(text.data, "PC5's new program", 17),
          "its old program kept, not half new");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/lapy.elf", pc5);
    rename(other, file);
    CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL) == 1, "and done whole the next time");
    path(file, sizeof(file), "%s/%s/eboot.bin", tiles, id);
    CHECK(!pc5_read_file(file, &text, 64) && text.len == 19 && !memcmp(text.data, "PC5's third program", 19),
          "its new program then");
    pc5_buf_free(&text);
    path(file, sizeof(file), "%s/%s/pc5-tile.json", tiles, id);
    CHECK(!pc5_read_file(file, &text, 4096) && !pc5_buf_terminate(&text) && strstr((char *)text.data, "\"prefix\": \"neon\""),
          "its game's prefix named: %s", text.len ? (char *)text.data : "");
    pc5_buf_free(&text);

    /* A second PC5 (a test build in another folder): its tiles stay its own while it is there,
     * and come to this one once it is gone. */
    {
        char second_pc5[PC5_PATH], from[PC5_PATH], to[PC5_PATH];
        static const char *const files[] = { "eboot.bin", "sce_module/libc.prx", "lapy.elf", "sce_sys/param.json" };
        path(second_pc5, sizeof(second_pc5), "%s/PPSA11018-test", tiles);
        for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
            path(from, sizeof(from), "%s/%s", pc5, files[i]);
            path(to, sizeof(to), "%s/%s", second_pc5, files[i]);
            copy_file(from, to);
        }
        path(to, sizeof(to), "%s/eboot.bin", second_pc5);
        write_text(to, "the test build");
        CHECK(pc5_tile_refresh(tiles, second_pc5, root, NULL, NULL, NULL) == 0, "the test build leaves this PC5's tile");
        path(file, sizeof(file), "%s/%s", tiles, id);
        CHECK(pc5_tile_read_all(file, game, runtime, sizeof(runtime), error, sizeof(error)) == 1 && !strcmp(runtime, pc5),
              "still this PC5's: %s", runtime);
        path(from, sizeof(from), "%s/eboot.bin", pc5);
        path(to, sizeof(to), "%s/eboot.bin.away", pc5);
        rename(from, to);
        CHECK(pc5_tile_refresh(tiles, second_pc5, root, NULL, NULL, NULL) == 1, "this PC5 gone: the test build's now");
        CHECK(pc5_tile_read_all(file, game, runtime, sizeof(runtime), error, sizeof(error)) == 1 &&
              !strcmp(runtime, second_pc5), "its runtime the test build: %s", runtime);
        rename(to, from);
        CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL) == 0, "back: the test build's while it is there");
        path(to, sizeof(to), "rm -rf '%s'", second_pc5);
        run(to);
        CHECK(pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL) == 1, "and this PC5's again once it is gone");
    }

    /* Left by a PC5 stopped part way: a staged tile and an old one put aside, deleted. */
    path(file, sizeof(file), "%s/.staging-PPSA99777/eboot.bin", tiles);
    write_text(file, "half a tile");
    path(file, sizeof(file), "%s/.old-PPSA99778/eboot.bin", tiles);
    write_text(file, "an old tile");
    pc5_tile_refresh(tiles, pc5, root, NULL, NULL, NULL);
    CHECK(count_entries(tiles, ".staging-") == 0 && count_entries(tiles, ".old-") == 0, "leftovers deleted");

    /* A new tile's ID is none the console has registered, and its art goes only into its own
     * folder: another app's registration under /user is left alone. */
    {
        char user[PC5_PATH], dir[PC5_PATH], made_id[16];
        path(user, sizeof(user), "%s/tile-user-new", work);
        for (int n = 99201; n < 99900; n += 2) {   /* every odd one registered by another app */
            path(dir, sizeof(dir), "%s/app/PPSA%05d/sce_sys", user, n);
            pc5_mkdirs(dir);
            path(dir, sizeof(dir), "%s/appmeta/PPSA%05d", user, n);
            pc5_mkdirs(dir);
        }
        int registered = 0;
        for (int round = 0; round < 20; round++) {
            Pc5TileMake fresh = { tiles, pc5, root, "fresh", "fresh", "Fresh", user };
            made_id[0] = 0;
            if (pc5_tile_make(&fresh, made_id, error, sizeof(error)) != PC5_TILE_MADE) { registered = 1; break; }
            registered |= (made_id[8] - '0') % 2 == 1;
            path(dir, sizeof(dir), "%s/app/%s/sce_sys/icon0.png", user, made_id);
            registered |= pc5_exists(dir);
            pc5_home_remove(tiles, "fresh");
        }
        CHECK(!registered, "20 new tiles: never a registered app's ID, no art under /user: %s %s", made_id, error);
        path(dir, sizeof(dir), "%s/app/PPSA99201/sce_sys/icon0.png", user);
        CHECK(!pc5_exists(dir), "another app's registration untouched");
        path(dir, sizeof(dir), "rm -rf '%s'", user);
        run(dir);
    }

    /* A PC5 folder whose path is longer than a tile's eboot holds: refused, nothing made. */
    {
        char long_pc5[PC5_PATH];
        Pc5TileMake far = { tiles, long_pc5, root, "plain", "plain", "Plain", NULL };
        int n = snprintf(long_pc5, sizeof(long_pc5), "%s/", work);
        while (n < PC5_TILE_RUNTIME + 4) long_pc5[n++] = 'x';
        long_pc5[n] = 0;
        CHECK(pc5_tile_make(&far, again, error, sizeof(error)) == PC5_TILE_FAILED && strstr(error, "too long"),
              "too long a path: %s", error);
        CHECK(count_entries(tiles, ".staging-") == 0, "nothing staged left");
    }

    /* Taken away: the tile goes, PC5 stays. */
    CHECK(pc5_home_remove(tiles, "neon") == 1, "taken away");
    path(file, sizeof(file), "%s/%s", tiles, id);
    CHECK(!pc5_exists(file), "its folder gone");
    path(file, sizeof(file), "%s/win/wine/lib/wine/x86_64-unix/ntdll.prx", pc5);
    CHECK(!stat(file, &b) && pc5_is_file(file), "PC5's Wine whole");
    path(file, sizeof(file), "%s/eboot.bin", pc5);
    CHECK(pc5_is_file(file), "and its program");
    pc5_free(lapy);
    pc5_free(copy);
}

/* The player's own covers: a cover.jpg/.png at the top of a game's folder,
 * offered before anything online; one in a folder of pictures by name. */
static void test_own_covers(void)
{
    char dir[PC5_PATH], file[PC5_PATH], found[PC5_PATH];
    Pc5Folder *folder = pc5_alloc(sizeof(*folder));
    Pc5CoverHint hint = { 0 };
    Pc5CoverSearch *search = pc5_alloc(sizeof(*search));
    Pc5Image cover = { 0 };

    path(dir, sizeof(dir), "%s/own/Hollow Knight", work);
    path(file, sizeof(file), "%s/COVER.PNG", dir);
    write_png(file, 300, 450, 0xff33aa55u);
    path(file, sizeof(file), "%s/sub/cover.png", dir);
    write_png(file, 10, 10, 0xff000000u);
    pc5_folder_inspect(dir, "Hollow Knight", folder);
    path(file, sizeof(file), "%s/COVER.PNG", dir);
    CHECK(!strcmp(folder->picture, file), "the picture at the top, whatever its case: %s", folder->picture);
    pc5_copy(hint.folder, sizeof(hint.folder), "Hollow Knight");
    pc5_copy(hint.picture, sizeof(hint.picture), folder->picture);
    pc5_cover_search_start(search, &hint);
    CHECK(search->count == 1 && !strcmp(search->choices[0].source, "your picture") && search->answered,
          "offered first: %d %s", search->count, search->choices[0].source);
    hint.picture_only = 1;
    pc5_cover_search_start(search, &hint);
    CHECK(!pc5_cover_search_step(search, NULL) && search->count == 1, "nothing asked online when it's all there is");
    CHECK(!pc5_cover_fetch(&search->choices[0], NULL, &cover) && cover.w == PC5_COVER_WIDTH,
          "read from its file and made a cover");
    if (cover.px) CHECK(cover.px[cover.w * cover.h / 2 + cover.w / 2] == 0xff33aa55u, "its colour: %08x",
                        cover.px[cover.w * cover.h / 2 + cover.w / 2]);
    pc5_image_free(&cover);
    /* A folder of covers, by name, without regard to case or picture kind. */
    path(dir, sizeof(dir), "%s/own/covers", work);
    path(file, sizeof(file), "%s/hollow knight.JPEG", dir);
    write_text(file, "not checked here");
    path(file, sizeof(file), "%s/Hollow.png", dir);
    write_text(file, "another game");
    {
        const char *const names[] = { "", "Hollow Knight", "hollow-knight", NULL };
        CHECK(!pc5_cover_own(dir, names, found, sizeof(found)) && strstr(found, "hollow knight.JPEG"), "found: %s", found);
    }
    {
        const char *const names[] = { "Silksong", NULL };
        CHECK(pc5_cover_own(dir, names, found, sizeof(found)) == -1, "none for another game");
    }
    pc5_free(folder);
    pc5_free(search);
}


/* pc5_game_early_loading's frames: how many, and how red the first and last are at a point. */
static int early_frames, early_waits, early_first_red, early_last_red;
static void early_show(const uint32_t *pixels, void *context)
{
    int red = (int)(pixels[360 * PC5_MATRIX_WIDTH + 200] >> 16 & 255);
    (void)context;
    if (!early_frames++) early_first_red = red;
    early_last_red = red;
}
static void early_wait(uint32_t ms)
{
    (void)ms;
    early_waits++;
}

static void test_game(const char *fonts_path)
{
    char game_root[PC5_PATH], app[PC5_PATH], file[PC5_PATH];
    const Pc5GameOps ops = { .hdmi_ultrawide = fake_hdmi_ultrawide, .light_bar = fake_light, .light_bar_reset = fake_light_reset, .triggers = fake_triggers,
                             .cursor = fake_cursor, .cursor_magnify = fake_cursor_magnify, .cpu_time_us = fake_cpu_time_us, .cpu_count = fake_cpu_count,
                             .temperature = fake_temperature, .memory = fake_memory };
    Pc5GameSession game;
    Pc5Settings set;
    uint8_t large, small;

    path(game_root, sizeof(game_root), "%s/game-root", work);
    path(app, sizeof(app), "%s/game-app", work);
    path(file, sizeof(file), "%s/pc5/fonts.bin", app);
    copy_file(fonts_path, file);
    /* The game's cover, with its colour in the header. */
    {
        Pc5Image cover;
        pc5_image_new(&cover, 4, 6);
        path(file, sizeof(file), "%s/prefixes/liberty/pc5", game_root);
        pc5_mkdirs(file);
        path(file, sizeof(file), "%s/prefixes/liberty/pc5/cover.bin", game_root);
        pc5_cover_save(file, &cover, 0xff203040u);
        pc5_image_free(&cover);
    }
    pc5_settings_default(&set);
    set.triggers = PC5_TRIGGERS_RUMBLE;
    set.fps = 1;
    set.fps_corner = PC5_CORNER_BOTTOM_RIGHT;
    pc5_settings_save(game_root, &set);
    memset(&pad_seen, 0, sizeof(pad_seen));
    pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
    CHECK(game.cover_tint == 0x203040u && game.settings.triggers == PC5_TRIGGERS_RUMBLE, "settings and colour: %06x",
          (unsigned)game.cover_tint);
    CHECK(!game.frame_generation && !getenv("PW_PC5_FRAMEGEN"), "no frame generation by default");
    CHECK(getenv("WINE_PS5_CURSOR_IDLE_MS") && !strcmp(getenv("WINE_PS5_CURSOR_IDLE_MS"), "0") &&
          getenv("WINE_PS5_KEYBOARD") && !strcmp(getenv("WINE_PS5_KEYBOARD"), "us"),
          "the pointer never hides by default, and the keyboard is the US one with no console language");
    {
        Pc5Controls controls, again;
        pc5_controls_load(game_root, "liberty", &controls);
        controls.frame_generation = 1;
        CHECK(!pc5_controls_save(game_root, "liberty", &controls) && !pc5_controls_load(game_root, "liberty", &again) &&
              again.frame_generation == 1, "Frame generation is kept with the game");
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        const char *env = getenv("PW_PC5_FRAMEGEN");
        CHECK(game.frame_generation && env && !strcmp(env, "1"), "a game with Frame generation on tells libvulkan.prx");
        controls.frame_generation = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!game.frame_generation && !getenv("PW_PC5_FRAMEGEN"), "and off again");
        /* 40 -> 120 (MihawkGen), kept as "mihawkgen": at 60 Hz PC5's own 30 -> 60 instead */
        controls.frame_generation = 2;
        CHECK(!pc5_controls_save(game_root, "liberty", &controls) && !pc5_controls_load(game_root, "liberty", &again) &&
              again.frame_generation == 2, "40 -> 120 is kept with the game");
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("PW_PC5_FRAMEGEN");
        CHECK(!getenv("PW_FRAMEGEN") && env && !strcmp(env, "1"), "40 -> 120 at 60 Hz is PC5's own 30 -> 60");
        {
            Pc5Settings high;
            pc5_settings_load(game_root, &high);
            high.high_refresh = 1;
            pc5_settings_save(game_root, &high);
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            env = getenv("PW_FRAMEGEN");
            CHECK(env && !strcmp(env, "3") && !getenv("PW_PC5_FRAMEGEN"), "40 -> 120 with 120 Hz output: MihawkGen, alone");
            high.high_refresh = 0;
            pc5_settings_save(game_root, &high);
        }
        controls.frame_generation = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        /* Frame rate cap: off by default, its rate for RADV, none with frame generation on */
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("PW_PC5_FPS_CAP"), "no frame rate cap by default");
        controls.fps_cap = 30;
        CHECK(!pc5_controls_save(game_root, "liberty", &controls) && !pc5_controls_load(game_root, "liberty", &again) &&
              again.fps_cap == 30, "the frame rate cap is kept with the game");
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("PW_PC5_FPS_CAP");
        CHECK(env && !strcmp(env, "30"), "a capped game tells RADV its rate");
        controls.frame_generation = 1;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("PW_PC5_FPS_CAP"), "and no cap with frame generation on");
        controls.frame_generation = 0;
        controls.fps_cap = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        /* 120 Hz output: off by default, on from Settings, "1" for RADV and the title */
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("PW_PC5_HIGH_REFRESH");
        CHECK(!getenv("PW_FRAMEGEN") && env && !strcmp(env, "0"), "60 Hz by default");
        {
            Pc5Settings high;
            pc5_settings_load(game_root, &high);
            high.high_refresh = 1;
            pc5_settings_save(game_root, &high);
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            env = getenv("PW_PC5_HIGH_REFRESH");
            CHECK(game.settings.high_refresh && env && !strcmp(env, "1"), "120 Hz output on");
            /* Resolution 3440x1440 asks for that HDMI mode; refused, all is as without it */
            CHECK(!hdmi_seen.calls && !getenv("PW_PC5_HDMI_UW"), "no HDMI mode asked for a 16:9 game");
            /* Resolution 3440x1440 or 2560x1080 with 120 Hz output on: 119.88 Hz first (modes 84
             * and 83); refused, 59.94 Hz (modes 81 and 80) with 120 Hz off; refused too, 16:9
             * with 120 Hz kept. */
            static const struct { int resolution; const char *size; int width, height; } ultrawide_cases[] = {
                { 3, "3440x1440", 3440, 1440 }, { 4, "2560x1080", 2560, 1080 },
            };
            for (size_t c = 0; c < sizeof(ultrawide_cases) / sizeof(ultrawide_cases[0]); c++) {
                controls.resolution = ultrawide_cases[c].resolution;
                pc5_controls_save(game_root, "liberty", &controls);
                int before = hdmi_seen.calls;
                hdmi_seen.result_120 = (int)0x802a000b;
                hdmi_seen.result = (int)0x802a000b;
                pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
                env = getenv("PW_PC5_HIGH_REFRESH");
                CHECK(hdmi_seen.calls == before + 2 && hdmi_seen.width == ultrawide_cases[c].width &&
                      hdmi_seen.height == ultrawide_cases[c].height && !hdmi_seen.hz120 &&
                      !getenv("PW_PC5_HDMI_UW") && env && !strcmp(env, "1"),
                      "%s refused at 119.88 and 59.94 Hz: 16:9, its 120 Hz kept", ultrawide_cases[c].size);
                hdmi_seen.result = 0;
                pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
                env = getenv("PW_PC5_HIGH_REFRESH");
                CHECK(hdmi_seen.calls == before + 4 && !hdmi_seen.hz120 && env && !strcmp(env, "0"),
                      "%s refused at 119.88 Hz, accepted at 59.94 Hz: 60 Hz", ultrawide_cases[c].size);
                env = getenv("PW_PC5_HDMI_UW");
                CHECK(env && !strcmp(env, ultrawide_cases[c].size), "and RADV is told %s", ultrawide_cases[c].size);
                hdmi_seen.result_120 = 0;
                pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
                env = getenv("PW_PC5_HIGH_REFRESH");
                CHECK(hdmi_seen.calls == before + 5 && hdmi_seen.hz120 && env && !strcmp(env, "1"),
                      "%s accepted at 119.88 Hz: 120 Hz kept", ultrawide_cases[c].size);
                env = getenv("PW_PC5_HDMI_UW");
                CHECK(env && !strcmp(env, ultrawide_cases[c].size), "and RADV is told %s", ultrawide_cases[c].size);
            }
            /* 120 Hz output off: 59.94 Hz directly, no 119.88 Hz asked */
            high.high_refresh = 0;
            pc5_settings_save(game_root, &high);
            {
                int before = hdmi_seen.calls, before_120 = hdmi_seen.calls_120;
                pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
                env = getenv("PW_PC5_HDMI_UW");
                CHECK(hdmi_seen.calls == before + 1 && hdmi_seen.calls_120 == before_120 && !hdmi_seen.hz120 &&
                      env && !strcmp(env, "2560x1080") && !strcmp(getenv("PW_PC5_HIGH_REFRESH"), "0"),
                      "2560x1080 at 59.94 Hz only, with 120 Hz output off");
            }
            controls.resolution = 0;
            pc5_controls_save(game_root, "liberty", &controls);
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            CHECK(!getenv("PW_PC5_HDMI_UW"), "and not for the next 16:9 game");
            high.high_refresh = 0;
            pc5_settings_save(game_root, &high);
        }
        /* A game's language is PC5's (Settings › Language): the console's while that is System
         * default (the title takes it, PW_PC5_LOCALE empty), else the chosen one's (Bastion in
         * English on a Turkish console, which it has no text for). */
        env = getenv("PW_PC5_LOCALE");
        CHECK(env && !env[0], "the console's language with System default");
        {
            Pc5Settings chosen;
            pc5_settings_load(game_root, &chosen);
            pc5_copy(chosen.language, sizeof(chosen.language), "en");
            pc5_settings_save(game_root, &chosen);
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            env = getenv("PW_PC5_LOCALE");
            CHECK(env && !strcmp(env, "en_US.UTF-8"), "PC5 in English: the game too: %s", env ? env : "-");
            pc5_copy(chosen.language, sizeof(chosen.language), "zh-Hant");
            pc5_settings_save(game_root, &chosen);
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            env = getenv("PW_PC5_LOCALE");
            CHECK(env && !strcmp(env, "zh_TW.UTF-8"), "PC5 in Traditional Chinese: the game too: %s", env ? env : "-");
            chosen.language[0] = 0;
            pc5_settings_save(game_root, &chosen);
        }
        /* A 32-bit game's Memory, which Wine reads (patch 0921): Auto by default, 4 GB only
         * for a program whose large-address flag asks for it, as on Windows; 4 GB for any. */
        env = getenv("PW_LARGE_ADDRESS_AWARE");
        CHECK(env && !strcmp(env, "0"), "Auto by default: as Windows");
        controls.memory_4gb = 1;
        CHECK(!pc5_controls_save(game_root, "liberty", &controls) && !pc5_controls_load(game_root, "liberty", &again) &&
              again.memory_4gb == 1, "Memory is kept with the game");
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("PW_LARGE_ADDRESS_AWARE"), "a game set to 4 GB tells Wine");
        controls.memory_4gb = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("PW_LARGE_ADDRESS_AWARE");
        CHECK(env && !strcmp(env, "0"), "and Auto again");
        {
            /* A game saved before 1.9.8 said 4gb whether chosen or not (then the default): Auto. */
            char saved[PC5_PATH];
            path(saved, sizeof(saved), "%s/prefixes/liberty/pc5/controls.txt", game_root);
            write_text(saved, "mode = xinput\nmemory_32bit = 4gb\n");
            CHECK(!pc5_controls_load(game_root, "liberty", &again) && !again.memory_4gb, "an old 4gb is Auto now");
            write_text(saved, "mode = xinput\nmemory = 4gb\n");
            CHECK(!pc5_controls_load(game_root, "liberty", &again) && again.memory_4gb, "4 GB chosen stays");
            pc5_controls_save(game_root, "liberty", &controls);
        }
        /* CPU sharing reaches Wine's server for any game, its profile written by PC5 or not. */
        CHECK(!getenv("WINE_PS5_SCHED"), "the console's scheduling by default");
        controls.cpu_sharing = 1;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("WINE_PS5_SCHED");
        CHECK(env && !strcmp(env, "1"), "CPU sharing on tells Wine");
        controls.cpu_sharing = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("WINE_PS5_SCHED"), "and off again");
        /* Direct system calls (kstuff's SUD) only for a game whose Manage page says so. */
        CHECK(!getenv("WINE_PS5_SUD"), "no direct system calls by default");
        controls.direct_syscalls = 1;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("WINE_PS5_SUD");
        CHECK(env && !strcmp(env, "1"), "Direct system calls on tells Wine");
        controls.direct_syscalls = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("WINE_PS5_SUD"), "and off again");
        /* Read data files: Off by default, On tells Wine. */
        CHECK(!getenv("WINE_PS5_READ_VIEWS"), "data files mapped by default");
        controls.read_files = 1;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("WINE_PS5_READ_VIEWS");
        CHECK(env && !strcmp(env, "1"), "Read data files On tells Wine");
        controls.read_files = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("WINE_PS5_READ_VIEWS"), "and Off doesn't");
        /* CPU cores: unset (All) by default, 4/6/8 set CPU_TOPOLOGY for Wine. */
        CHECK(!getenv("CPU_TOPOLOGY") && !getenv("WINE_CPU_TOPOLOGY"), "all CPU cores by default");
        controls.cpu_cores = 4;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("CPU_TOPOLOGY");
        CHECK(env && !strcmp(env, "4:0,1,2,3"), "4 CPU cores sets CPU_TOPOLOGY: %s", env ? env : "(none)");
        controls.cpu_cores = 6;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("CPU_TOPOLOGY");
        CHECK(env && !strcmp(env, "6:0,1,2,3,4,5"), "6 CPU cores sets CPU_TOPOLOGY: %s", env ? env : "(none)");
        controls.cpu_cores = 8;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("CPU_TOPOLOGY");
        CHECK(env && !strcmp(env, "8:0,1,2,3,4,5,6,7"), "8 CPU cores sets CPU_TOPOLOGY: %s", env ? env : "(none)");
        controls.cpu_cores = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        CHECK(!getenv("CPU_TOPOLOGY"), "and All unsets CPU_TOPOLOGY again");
        /* Bionic Commando Rearmed (#1078) divides by zero with more than 8 processors: All gives
         * it 4, and a number the player chose is kept. */
        {
            Pc5Info bionic;
            Pc5Controls mine;
            char text[2048];
            memset(&bionic, 0, sizeof(bionic));
            pc5_copy(bionic.title, sizeof(bionic.title), "Bionic Commando Rearmed");
            pc5_copy(bionic.folder, sizeof(bionic.folder), "Bionic Commando Rearmed");
            pc5_copy(bionic.exe, sizeof(bionic.exe), "Bionic Commando - Rearmed/bcr.exe");
            bionic.bits = 32;
            bionic.api = PC5_API_D3D9;
            CHECK(!pc5_info_text(&bionic, text, sizeof(text)), "Bionic Commando Rearmed: its notes");
            path(file, sizeof(file), "%s/prefixes/bionic/pc5/info.txt", game_root);
            write_text(file, text);
            path(file, sizeof(file), "%s/prefixes/bionic/drive_c/Games/Bionic Commando Rearmed/Bionic Commando - Rearmed/bcr.exe",
                 game_root);
            write_text(file, "MZ");
            pc5_game_begin(&game, &ops, game_root, app, "bionic", "Bionic Commando Rearmed");
            env = getenv("CPU_TOPOLOGY");
            CHECK(env && !strcmp(env, "4:0,1,2,3"), "Bionic Commando Rearmed sees 4 processors: %s", env ? env : "(none)");
            pc5_controls_load(game_root, "bionic", &mine);
            mine.cpu_cores = 8;
            pc5_controls_save(game_root, "bionic", &mine);
            pc5_game_begin(&game, &ops, game_root, app, "bionic", "Bionic Commando Rearmed");
            env = getenv("CPU_TOPOLOGY");
            CHECK(env && !strcmp(env, "8:0,1,2,3,4,5,6,7"), "and the 8 its player chose: %s", env ? env : "(none)");
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            CHECK(!getenv("CPU_TOPOLOGY"), "another game sees them all");
        }
        /* Sound output: the speakers the game is offered, stereo by default. */
        env = getenv("WINE_PS5_SPEAKERS");
        CHECK(env && !strcmp(env, "2"), "stereo by default: %s", env ? env : "(none)");
        for (int surround = 1; surround <= 2; surround++) {
            controls.surround = surround;
            pc5_controls_save(game_root, "liberty", &controls);
            CHECK(!pc5_controls_load(game_root, "liberty", &again) && again.surround == surround, "Sound output %d kept", surround);
            pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
            env = getenv("WINE_PS5_SPEAKERS");
            CHECK(env && !strcmp(env, surround == 2 ? "8" : "6"), "%s tells Wine: %s", surround == 2 ? "7.1" : "5.1",
                  env ? env : "(none)");
        }
        controls.surround = 0;
        pc5_controls_save(game_root, "liberty", &controls);
        pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
        env = getenv("WINE_PS5_SPEAKERS");
        CHECK(env && !strcmp(env, "2"), "and stereo again");
    }

    /* The light bar: the cover's colour, brought up to a light bar's brightness, once. */
    pc5_game_pad(&game, 7, 1000, 0);
    CHECK(pad_seen.lights == 1 && pad_seen.light == 0x73ace6u, "light bar: %06x", (unsigned)pad_seen.light);
    pc5_game_pad(&game, 7, 1200, 0);
    CHECK(pad_seen.lights == 1, "not again while it stays");
    /* The rumble reaches the motors, and the triggers follow it. */
    pc5_game_rumble(&game, 7, 65535, 0, &large, &small);
    CHECK(large == 255 && small == 0, "motors");
    CHECK(pad_seen.triggers == 1 && pad_seen.l2.mode == PC5_TRIGGER_VIBRATION && pad_seen.l2.amplitude == 8 &&
          pad_seen.r2.mode == PC5_TRIGGER_VIBRATION, "triggers vibrate: %d %d", (int)pad_seen.l2.mode, pad_seen.l2.amplitude);
    pc5_game_rumble(&game, 7, 0, 0, &large, &small);
    CHECK(pad_seen.triggers == 2 && pad_seen.l2.mode == PC5_TRIGGER_OFF, "and stop with it");
    /* The triggers' rumble at 25 %: at most 2 of 8. */
    game.settings.trigger_rumble = 25;
    pc5_game_rumble(&game, 7, 65535, 65535, &large, &small);
    CHECK(pad_seen.triggers == 3 && pad_seen.l2.amplitude == 2, "trigger rumble at 25 %%: %d", pad_seen.l2.amplitude);
    pc5_game_rumble(&game, 7, 600, 0, &large, &small);
    CHECK(pad_seen.triggers == 4 && pad_seen.l2.amplitude == 1, "a faint rumble is the faintest buzz: %d",
          pad_seen.l2.amplitude);
    game.settings.trigger_rumble = 100;
    pc5_game_rumble(&game, 7, 32768, 0, &large, &small);
    CHECK(pad_seen.l2.amplitude == 5, "half the speed at 100 %%: %d", pad_seen.l2.amplitude);
    pc5_game_rumble(&game, 7, 0, 0, &large, &small);
    /* Vibration at 50 %, then off: the motors at half, then nothing. */
    game.settings.vibration = 50;
    pc5_game_rumble(&game, 7, 65535, 40000, &large, &small);
    CHECK(large == 127 && small == 78, "vibration at 50 %%: %d %d", large, small);
    {
        /* Players 2 to 4: the same strength, and the triggers stay player 1's. */
        int triggers = pad_seen.triggers;
        pc5_game_player_rumble(&game, 65535, 40000, &large, &small);
        CHECK(large == 127 && small == 78 && pad_seen.triggers == triggers, "player 2's motors at 50 %%: %d %d",
              large, small);
    }
    game.settings.vibration = 0;
    pc5_game_rumble(&game, 7, 40000, 40000, &large, &small);
    CHECK(!large && !small, "vibration off");
    pc5_game_rumble(&game, 7, 0, 0, &large, &small);
    /* The screen's colour, when the light bar follows it: it fades over. */
    game.settings.light_bar = PC5_LIGHT_SCREEN;
    for (int i = 0; i < 40; i++) pc5_game_pad(&game, 7, 2000 + 100u * (unsigned)i, 0xff003300u);
    CHECK(pad_seen.light == 0x00e600u, "the screen's colour: %06x", (unsigned)pad_seen.light);
    /* The counter over the title's frames: once a second, in its corner. */
    pc5_game_hud(&game, 3, 0, 10000);
    pc5_game_hud(&game, 3, 60, 11000);
    CHECK(pad_seen.cursors == 1 && pad_seen.cursor_x == 1920 - 64 - 24 && pad_seen.cursor_y == 1080 - 40 - 24,
          "counter at %u,%u", pad_seen.cursor_x, pad_seen.cursor_y);
    {
        int lit = 0;
        for (int i = 0; i < 64 * 40; i++) lit += pad_seen.cursor_image[i] == 0xffffffffu;
        CHECK(lit > 100 && !pad_seen.cursor_image[63 * 64], "its digits drawn, the bottom clear: %d", lit);
    }
    /* The whole overlay: what PC5 measures once a second, a line each;
     * the chip's sensor can't be read, so its line is left out. */
    {
        PwPc5HudStats stats;
        game.settings.frame_time = game.settings.cpu_usage = game.settings.cpu_temperature = 1;
        game.settings.soc_temperature = game.settings.memory = 1;
        measured.cpu_us = 1000000;
        measured.soc_rc = (int)0x80020002u;
        game.stats_at = 0;
        CHECK(pc5_game_overlay_sample(&game, 50000, &stats) && stats.cpu_percent == -1 && stats.cpu_celsius == 61 &&
              stats.soc_celsius == -1 && stats.memory_total == ((uint64_t)125 << 30) / 10,
              "first sample: cpu %d%% cpu %d soc %d", stats.cpu_percent, stats.cpu_celsius, stats.soc_celsius);
        CHECK(!pc5_game_overlay_sample(&game, 50500, &stats), "not twice a second");
        measured.cpu_us += 4000000;     /* 4 CPUs' worth in a second, of 16 */
        CHECK(pc5_game_overlay_sample(&game, 51000, &stats) && stats.cpu_percent == 25, "cpu %d%%", stats.cpu_percent);
        CHECK(stats.gpu_percent == -1 && stats.cpu_top_percent == -1, "the title knows no GPU, nor the console's CPUs");
        /* The console's own counts, when it gives them, in place of the process's: all its
         * CPUs' work, and the busiest one's for the log. */
        {
            game.ops.cpu_ticks = fake_cpu_ticks;
            console_ticks.count = 4;
            for (int i = 0; i < 4; i++) console_ticks.busy[i] = 100, console_ticks.total[i] = 1000;
            game.stats_at = 0;
            CHECK(pc5_game_overlay_sample(&game, 51000, &stats) && stats.cpu_percent == -1,
                  "the console's first counts: no number yet (%d%%)", stats.cpu_percent);
            uint64_t added[4] = { 10, 20, 100, 30 };   /* busy ticks of 100 each: 40% in all, 100% the busiest */
            for (int i = 0; i < 4; i++) console_ticks.busy[i] += added[i], console_ticks.total[i] += 100;
            measured.cpu_us += 16000000;            /* the process's would say 100% */
            CHECK(pc5_game_overlay_sample(&game, 52000, &stats) && stats.cpu_percent == 40 && stats.cpu_top_percent == 100,
                  "the console's CPUs: %d%%, the busiest %d%%", stats.cpu_percent, stats.cpu_top_percent);
            console_ticks.count = 0;                /* refused: the process's again */
            game.stats_cpu_us = measured.cpu_us;
            measured.cpu_us += 4000000;
            CHECK(pc5_game_overlay_sample(&game, 53000, &stats) && stats.cpu_percent == 25 && stats.cpu_top_percent == -1,
                  "the console gives none: the process's, %d%%", stats.cpu_percent);
            game.ops.cpu_ticks = NULL;
        }
        /* The busiest threads, for the log: each as a share of one CPU since the last sample. */
        {
            void (*was_log)(const char *) = game.ops.log;
            game.ops.thread_times = fake_thread_times;
            game.ops.log = fake_thread_log;
            game.stats_at = 0;
            (void)pc5_game_overlay_sample(&game, 60000, &stats);
            CHECK(!thread_line[0], "no line from the first sample: %s", thread_line);
            fake_threads[0].runtime_us += 950000, fake_threads[1].runtime_us += 400000, fake_threads[2].runtime_us += 1000;
            (void)pc5_game_overlay_sample(&game, 61000, &stats);
            CHECK(strstr(thread_line, "PC5 threads=3 busiest ?/101:95%@0 dxvk-cs/102:40%@3 idle/103:0%@5") != NULL,
                  "the busiest threads: %s", thread_line);
            game.ops.thread_times = NULL;
            game.ops.log = was_log;
        }
        /* The GPU's line (libvulkan.prx measures it) after the CPU's, and with seven lines
         * the box keeps to the image: 61 rows. */
        {
            PwPc5HudStats seven = { .lines = PW_PC5_HUD_ALL, .fps = 60, .frame_us = 16667, .cpu_percent = 31,
                                    .gpu_percent = 97, .cpu_celsius = 50, .soc_celsius = 45,
                                    .memory_used = (uint64_t)5 << 30, .memory_total = (uint64_t)12 << 30 };
            uint32_t image[64 * 64];
            const char *label = "";
            char value[24];
            CHECK(pw_pc5_hud_line(&seven, PW_PC5_HUD_GPU, &label, value, sizeof(value)) && !strcmp(label, "GPU") &&
                  !strcmp(value, "97%"), "the GPU line: %s %s", label, value);
            CHECK(pw_pc5_hud_draw_lines(image, &seven) == 61 && !image[61 * 64 + 32] && image[60 * 64 + 32],
                  "seven lines: a box 61 high");
            seven.gpu_percent = -1;
            CHECK(pw_pc5_hud_draw_lines(image, &seven) == 4 + 6 * 9 - 2 + 4, "GPU unknown: six lines as before");
            seven.gpu_percent = 97;
            seven.lines = PW_PC5_HUD_ALL | PW_PC5_HUD_LARGE;
            CHECK(pw_pc5_hud_draw_stats(image, &seven) == 2 + 2 * PW_PC5_HUD_LARGE_PITCH + 2, "large: two of seven");
        }
        measured.memory_rc = -1;
        CHECK(pc5_game_overlay_sample(&game, 52000, &stats) && !stats.memory_total, "memory unknown: left out");
        measured.memory_rc = 0;
        game.hud_second_at = 0;
        pad_seen.cursors = 0;
        pc5_game_hud(&game, 3, 0, 60000);
        pc5_game_hud(&game, 3, 30, 61000);
        /* FPS, MS, CPU, CPU temperature, RAM: 5 lines, a box 51 high */
        CHECK(pad_seen.cursors == 1 && pad_seen.cursor_x == 1920 - 64 - 24 && pad_seen.cursor_y == 1080 - 51 - 24,
              "overlay at %u,%u", pad_seen.cursor_x, pad_seen.cursor_y);
        int white = 0, label = 0;
        for (int i = 0; i < 64 * 64; i++) {
            white += pad_seen.cursor_image[i] == 0xffffffffu;
            label += pad_seen.cursor_image[i] == 0xff9aa3afu;
        }
        CHECK(white > 150 && label > 100 && !pad_seen.cursor_image[60 * 64 + 32], "its lines drawn: %d %d", white, label);
        int normal_labels = label;
        /* Large: two of the five lines at a time, their values twice the size, the next two every 3
         * seconds, then RAM alone, then the first two again. */
        game.settings.overlay_size = PC5_OVERLAY_LARGE;
        uint32_t first[64 * 64];
        int large_white = 0, turned = 0;
        for (int second = 0; second < 9; second++) {
            pad_seen.cursors = 0;
            pc5_game_hud(&game, 3, 120 + (uint64_t)second * 30, 64000 + (uint64_t)second * 1000);
            if (!pad_seen.cursors) continue;
            int page = (int)(game.hud_seconds / 3 % 3);
            CHECK(pad_seen.cursor_y == 1080 - (page == 2 ? 34 : 64) - 24, "large, page %d: a box %u high", page,
                  1080 - 24 - pad_seen.cursor_y);
            if (second == 1) memcpy(first, pad_seen.cursor_image, sizeof(first));
            else if (memcmp(first, pad_seen.cursor_image, sizeof(first))) turned = 1;
            if (second == 1)
                for (int i = 0; i < 64 * 64; i++) large_white += pad_seen.cursor_image[i] == 0xffffffffu;
        }
        CHECK(large_white > white * 2 / 3 && turned, "large values drawn (%d white pixels for two lines, %d for five), "
              "taking turns: %d", large_white, white, turned);
        CHECK(pc5_game_overlay_lines(&game.settings) & PW_PC5_HUD_LARGE, "the large flag goes with the lines");
        CHECK(!pad_seen.magnify_calls, "Large: the cursor isn't magnified");
        /* Extra large: every line at once (not two taking turns), the cursor magnified once (twice
         * the size by the display), placed by its 128x128 in the corner; refused, placed again by
         * its own size, and not asked again. */
        game.settings.overlay_size = PC5_OVERLAY_EXTRA_LARGE;
        pad_seen.cursors = 0;
        for (int second = 9; second < 12; second++) pc5_game_hud(&game, 3, 120 + (uint64_t)second * 30, 64000 + (uint64_t)second * 1000);
        CHECK(pad_seen.magnify_calls == 1 && pad_seen.magnified == 1 && pad_seen.cursor_x == 1920 - 128 - 24,
              "extra large: magnified once, at %u,%u", pad_seen.cursor_x, pad_seen.cursor_y);
        {
            int labels = 0;
            for (int i = 0; i < 64 * 64; i++) labels += pad_seen.cursor_image[i] == 0xff9aa3afu;
            CHECK(1080 - 24 - pad_seen.cursor_y == 2 * 51 && labels == normal_labels,
                  "extra large: the five lines of Normal, twice the height: %u, %d label pixels of %d",
                  1080 - 24 - pad_seen.cursor_y, labels, normal_labels);
        }
        CHECK(!(pc5_game_overlay_lines(&game.settings) & PW_PC5_HUD_LARGE), "extra large: no taking turns");
        game.settings.overlay_size = PC5_OVERLAY_LARGE;
        pc5_game_hud(&game, 3, 120 + 12 * 30, 64000 + 12 * 1000);
        CHECK(pad_seen.magnify_calls == 2 && pad_seen.magnified == 0 && pad_seen.cursor_x == 1920 - 64 - 24,
              "back to Large: its own size again");
        game.hud_magnified = 0;
        pad_seen.magnify_rc = -1;
        game.settings.overlay_size = PC5_OVERLAY_EXTRA_LARGE;
        pc5_game_hud(&game, 3, 120 + 13 * 30, 64000 + 13 * 1000);
        pc5_game_hud(&game, 3, 120 + 14 * 30, 64000 + 14 * 1000);
        CHECK(pad_seen.magnify_calls == 3 && pad_seen.cursor_x == 1920 - 64 - 24 && game.hud_magnify_refused,
              "refused: asked once, placed by its own size: %d %u", pad_seen.magnify_calls, pad_seen.cursor_x);
        pad_seen.magnify_rc = 0;
        game.hud_magnify_refused = 0;
        game.settings.overlay_size = PC5_OVERLAY_NORMAL;
        game.settings.fps = game.settings.frame_time = game.settings.cpu_usage = game.settings.memory = 0;
        game.settings.cpu_temperature = 0;   /* the chip alone, which can't be read: nothing shown */
        pad_seen.cursors = 0;
        pc5_game_hud(&game, 3, 60, 62000);
        CHECK(pad_seen.cursors == 1 && pad_seen.cursor_x == 0 && pad_seen.cursor_y == 0, "hidden while it has no line");
        game.settings.soc_temperature = 0;
        pad_seen.cursors = 0;
        pc5_game_hud(&game, 3, 90, 63000);
        CHECK(!pad_seen.cursors, "off");
        game.settings.fps = 1;
    }
    /* The loading screen: a frame every 33 ms, the picture, "LAUNCHING GAME" and a circle spinning; no name. */
    const uint32_t *frame = NULL;
    for (uint64_t t = 0; t < 2000; t += 33) {
        const uint32_t *next = pc5_game_loading(&game, 20000 + t);
        if (next) frame = next;
    }
    CHECK(frame != NULL && !game.matrix_failed, "loading frames");
    if (frame) {
        int blue = 0, words = 0, name = 0, arc = 0;
        for (int i = 0; i < PC5_MATRIX_WIDTH * PC5_MATRIX_HEIGHT; i++) {
            uint32_t p = frame[i], r = (p >> 16) & 255, b = p & 255;
            blue += b > 120 && b > r * 2;
        }
        for (int y = 655; y < 690; y++)   /* the words, left of the circle in the corner */
            for (int x = 900; x < 1200; x++) words += (frame[y * PC5_MATRIX_WIDTH + x] >> 8 & 0xff) > 170;
        for (int y = 330; y < 380; y++)   /* where the matrix put the game's name: the picture's computer now */
            for (int x = 400; x < 880; x++) {
                uint32_t p = frame[y * PC5_MATRIX_WIDTH + x];
                name += (p >> 16 & 255) > 200 && (p >> 8 & 255) > 200 && (p & 255) > 200;
            }
        for (int y = 656; y < 688; y++)   /* the circle, in the bottom right corner */
            for (int x = 1212; x < 1244; x++) {
                uint32_t p = frame[y * PC5_MATRIX_WIDTH + x];
                arc += (p & 255) > 200 && (p >> 16 & 255) < 90;
            }
        CHECK(blue > 20000 && words > 100 && name < 50, "the picture %d, the words %d, no name %d", blue, words, name);
        CHECK(arc > 10, "the circle's turning part: %d", arc);
    }
    pc5_game_loading_done(&game);
    CHECK(pc5_game_loading(&game, 40000) == NULL, "none after the first picture");
    /* The player's own loading picture (loading/<the game's name>.png), filling the frame. */
    {
        Pc5GameSession own;
        char dir[PC5_PATH], file[PC5_PATH], found[PC5_PATH];
        Pc5Image red = { 320, 240, NULL };
        Pc5Buf png = { 0 };
        const uint32_t *shown = NULL;
        path(dir, sizeof(dir), "%s/loading", game_root);
        mkdir(dir, 0755);
        CHECK(pc5_loading_own(game_root, "", "Liberty", "Liberty Town", "liberty", found, sizeof(found)) == -1,
              "no picture of the player's: the built-in one");
        red.px = malloc((size_t)red.w * red.h * 4);
        for (int i = 0; red.px && i < red.w * red.h; i++) red.px[i] = 0xffd01010u;
        CHECK(red.px && !pc5_image_png(&red, &png), "a picture to use");
        free(red.px);
        path(file, sizeof(file), "%s/loading/Liberty Town.png", game_root);
        pc5_write_file(file, png.data, png.len);
        path(file, sizeof(file), "%s/loading/loading.png", game_root);
        pc5_write_file(file, png.data, png.len);
        pc5_buf_free(&png);
        CHECK(!pc5_loading_own(game_root, "", "Liberty", "Liberty Town", "liberty", found, sizeof(found)) &&
              strstr(found, "Liberty Town.png"), "the game's own before every game's: %s", found);
        CHECK(!pc5_loading_own(game_root, "", "", "Vice", "vice", found, sizeof(found)) && strstr(found, "loading.png"),
              "every game's for the others: %s", found);
        memset(&own, 0, sizeof(own));
        own.ops = game.ops;
        pc5_copy(own.app, sizeof(own.app), game.app);
        pc5_copy(own.root, sizeof(own.root), game_root);
        pc5_copy(own.title, sizeof(own.title), "Liberty Town");
        for (uint64_t t = 0; t < 400; t += 33) {
            const uint32_t *next = pc5_game_loading(&own, 30000 + t);
            if (next) shown = next;
        }
        int reds = 0;
        for (int i = 0; shown && i < PC5_MATRIX_WIDTH * PC5_MATRIX_HEIGHT; i += 97)
            reds += (shown[i] >> 16 & 255) > 150 && (shown[i] & 255) < 60;
        CHECK(shown && reds > 8500, "the player's picture fills the frame: %d", reds);
        pc5_game_loading_done(&own);

        /* As soon as the game's process can draw: the same picture, fading in from black, then
         * freed; the game's own loading screen then carries on at once. */
        early_frames = early_waits = 0;
        early_first_red = early_last_red = 0;
        CHECK(!pc5_game_early_loading(game_root, game.app, "liberty", "Liberty Town", "", "Liberty", 500, early_show, NULL,
                                      early_wait),
              "the early loading screen shown");
        CHECK(early_frames >= 15 && early_frames <= 17 && early_waits == early_frames - 1,
              "half a second of frames: %d, %d waits", early_frames, early_waits);
        CHECK(early_first_red < 20 && early_last_red > 150, "from black to the player's picture: %d to %d", early_first_red,
              early_last_red);
        CHECK(pc5_game_early_loading(game_root, "", "liberty", "Liberty Town", "", "", 500, early_show, NULL, early_wait) == -1,
              "none without PC5's folder");
        memset(&own, 0, sizeof(own));
        own.ops = game.ops;
        pc5_copy(own.app, sizeof(own.app), game.app);
        pc5_copy(own.root, sizeof(own.root), game_root);
        pc5_copy(own.title, sizeof(own.title), "Liberty Town");
        pc5_game_shown_before(&own);
        shown = pc5_game_loading(&own, 50000);
        CHECK(shown && (shown[360 * PC5_MATRIX_WIDTH + 200] >> 16 & 255) > 150, "the game's own at once, not from black");
        pc5_game_loading_done(&own);
    }
    pc5_game_end(&game, 7);
    CHECK(pad_seen.resets == 1 && pad_seen.l2.mode == PC5_TRIGGER_OFF, "the controller as the console had it");

    /* Resistance: set once, at the first tick. */
    set.triggers = PC5_TRIGGERS_RESISTANCE;
    set.light_bar = PC5_LIGHT_CONSOLE;
    pc5_settings_save(game_root, &set);
    memset(&pad_seen, 0, sizeof(pad_seen));
    pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
    pc5_game_pad(&game, 7, 1000, 0);
    pc5_game_pad(&game, 7, 2000, 0);
    CHECK(pad_seen.triggers == 1 && pad_seen.l2.mode == PC5_TRIGGER_FEEDBACK && pad_seen.l2.strength == 4 && !pad_seen.lights,
          "resistance at 50 %% (4 of 8), and the console's light bar left alone: %d", pad_seen.l2.strength);
    pc5_game_rumble(&game, 7, 65535, 65535, &large, &small);
    CHECK(pad_seen.triggers == 1, "resistance alone doesn't follow the rumble");
    pc5_game_end(&game, 7);

    /* Rumble + resistance: they push back, vibrate while the game rumbles, then push back again. */
    set.triggers = PC5_TRIGGERS_BOTH;
    set.trigger_resistance = 100;
    set.trigger_rumble = 50;
    pc5_settings_save(game_root, &set);
    memset(&pad_seen, 0, sizeof(pad_seen));
    pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
    pc5_game_pad(&game, 7, 1000, 0);
    CHECK(pad_seen.triggers == 1 && pad_seen.l2.mode == PC5_TRIGGER_FEEDBACK && pad_seen.l2.strength == 8,
          "both: resistance at 100 %%: %d", pad_seen.l2.strength);
    pc5_game_rumble(&game, 7, 65535, 0, &large, &small);
    CHECK(pad_seen.triggers == 2 && pad_seen.l2.mode == PC5_TRIGGER_VIBRATION && pad_seen.l2.amplitude == 4,
          "both: vibrate at 50 %% while it rumbles: %d", pad_seen.l2.amplitude);
    pc5_game_pad(&game, 7, 1100, 0);
    CHECK(pad_seen.triggers == 2, "the resistance waits for the rumble to stop");
    pc5_game_rumble(&game, 7, 0, 0, &large, &small);
    pc5_game_pad(&game, 7, 1200, 0);
    CHECK(pad_seen.triggers == 3 && pad_seen.l2.mode == PC5_TRIGGER_FEEDBACK && pad_seen.r2.strength == 8,
          "both: back to pushing back");
    pc5_game_end(&game, 7);
    CHECK(pad_seen.l2.mode == PC5_TRIGGER_OFF, "off at the end");
    /* Before the first tick: the rumble isn't overwritten by the resistance. */
    memset(&pad_seen, 0, sizeof(pad_seen));
    pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
    pc5_game_rumble(&game, 7, 65535, 0, &large, &small);
    pc5_game_pad(&game, 7, 1000, 0);
    CHECK(pad_seen.triggers == 1 && pad_seen.l2.mode == PC5_TRIGGER_VIBRATION, "a rumble before the first tick stays");
    pc5_game_end(&game, 7);

    /* DualSense mode: the game's motors at Vibration's strength, PC5's light bar and triggers until the
     * game sets its own, then the game's. */
    set.light_bar = PC5_LIGHT_GAME;
    set.vibration = 50;
    pc5_settings_save(game_root, &set);
    memset(&pad_seen, 0, sizeof(pad_seen));
    pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
    pc5_game_pad(&game, 7, 1000, 0);
    CHECK(pad_seen.triggers == 1 && pad_seen.l2.mode == PC5_TRIGGER_FEEDBACK && pad_seen.lights == 1,
          "dualsense: PC5's resistance and light bar first");
    {
        Pc5PadOutput out;
        memset(&out, 0, sizeof(out));
        out.set = PC5_OUTPUT_MOTORS;
        out.large = 200;
        pc5_game_output(&game, 7, &out, &large, &small);
        CHECK(large == 100 && !small && pad_seen.triggers == 2 && pad_seen.l2.mode == PC5_TRIGGER_VIBRATION,
              "dualsense: the motors at 50 %%, the triggers follow them: %d", large);
        out.large = 0;
        pc5_game_output(&game, 7, &out, &large, &small);
        pc5_game_pad(&game, 7, 1100, 0);
        CHECK(pad_seen.triggers == 3 && pad_seen.l2.mode == PC5_TRIGGER_FEEDBACK, "dualsense: back to resistance");
        out.set |= PC5_OUTPUT_LIGHT;
        out.light = 0x102030;
        pc5_game_output(&game, 7, &out, &large, &small);
        CHECK(pad_seen.lights == 2 && pad_seen.light == 0x102030, "dualsense: the game's light bar: %06x",
              (unsigned)pad_seen.light);
        pc5_game_output(&game, 7, &out, &large, &small);
        pc5_game_pad(&game, 7, 1300, 0);
        pc5_game_pad(&game, 7, 1500, 0xff00ff00u);
        CHECK(pad_seen.lights == 2, "dualsense: kept, and PC5's light bar stops");
        out.set |= PC5_OUTPUT_TRIGGERS;
        out.trigger[1].mode = PC5_TRIGGER_GAME;
        out.trigger[1].effect = 2;
        out.trigger[1].data[0] = 2;
        out.trigger[1].data[1] = 5;
        out.trigger[1].data[2] = 8;
        pc5_game_output(&game, 7, &out, &large, &small);
        CHECK(pad_seen.triggers == 4 && pad_seen.r2.mode == PC5_TRIGGER_GAME && pad_seen.r2.effect == 2 &&
              pad_seen.r2.data[1] == 5 && pad_seen.l2.mode == PC5_TRIGGER_OFF, "dualsense: the game's trigger effects");
        pc5_game_output(&game, 7, &out, &large, &small);
        CHECK(pad_seen.triggers == 4, "dualsense: not sent again while they stay");
        out.large = 255;
        out.small = 255;
        pc5_game_output(&game, 7, &out, &large, &small);
        pc5_game_pad(&game, 7, 1700, 0);
        CHECK(large == 127 && small == 127 && pad_seen.triggers == 4,
              "dualsense: the rumble no longer moves the triggers, nor does the resistance come back");
        out.trigger[1].data[1] = 6;
        pc5_game_output(&game, 7, &out, &large, &small);
        CHECK(pad_seen.triggers == 5 && pad_seen.r2.data[1] == 6, "dualsense: a new effect is sent");
    }
    pc5_game_end(&game, 7);
    CHECK(pad_seen.resets == 1 && pad_seen.r2.mode == PC5_TRIGGER_OFF && pad_seen.triggers == 6,
          "dualsense: the controller as the console had it at the end");

    /* DualSense mode, players 2 to 4 (#1013): what the game asks of each one's DualSense goes to
     * their controller only, and PC5's own light bar and triggers stay player 1's. */
    memset(&pad_seen, 0, sizeof(pad_seen));
    pc5_game_begin(&game, &ops, game_root, app, "liberty", "Liberty Town");
    {
        Pc5PadOutput out;
        memset(&out, 0, sizeof(out));
        out.set = PC5_OUTPUT_MOTORS;
        out.large = 200;
        out.small = 255;
        pc5_game_player_output(&game, 1, 21, &out, &large, &small);
        CHECK(large == 100 && small == 127 && !pad_seen.lights && !pad_seen.triggers,
              "player 2: the motors at 50 %%, and the triggers don't follow them: %d %d", large, small);
        out.set |= PC5_OUTPUT_LIGHT;
        out.light = 0x0000ff;
        pc5_game_player_output(&game, 1, 21, &out, &large, &small);
        CHECK(pad_seen.lights == 1 && pad_seen.light == 0x0000ff && pad_seen.handle == 21,
              "player 2: the game's light bar on their controller");
        pc5_game_player_output(&game, 1, 21, &out, &large, &small);
        CHECK(pad_seen.lights == 1, "player 2: not sent again while it stays");
        out.light = 0xff0000;
        pc5_game_player_output(&game, 2, 31, &out, &large, &small);
        CHECK(pad_seen.lights == 2 && pad_seen.light == 0xff0000 && pad_seen.handle == 31,
              "player 3: a light bar of their own");
        CHECK(!game.game_light && game.player_out[1].light == 0x0000ff, "player 1's is left alone");
        out.set |= PC5_OUTPUT_TRIGGERS;
        out.trigger[0].mode = PC5_TRIGGER_GAME;
        out.trigger[0].effect = 1;
        out.trigger[0].data[0] = 3;
        pc5_game_player_output(&game, 3, 41, &out, &large, &small);
        CHECK(pad_seen.triggers == 1 && pad_seen.handle == 41 && pad_seen.l2.mode == PC5_TRIGGER_GAME &&
              pad_seen.l2.data[0] == 3 && !game.game_triggers, "player 4: the game's trigger effects");
        pc5_game_player_output(&game, 3, 41, &out, &large, &small);
        CHECK(pad_seen.triggers == 1, "player 4: not sent again while they stay");
        pc5_game_player_output(&game, 0, 7, &out, &large, &small);
        pc5_game_player_output(&game, 4, 51, &out, &large, &small);
        CHECK(pad_seen.triggers == 1 && pad_seen.lights == 3, "a place out of 1 to 3 changes nothing");
        /* A player leaves: what the game set on their controller goes back to the console's. */
        pc5_game_player_left(&game, 3, 41);
        CHECK(pad_seen.triggers == 2 && pad_seen.l2.mode == PC5_TRIGGER_OFF && pad_seen.resets == 1 &&
              pad_seen.handle == 41, "player 4 left: their triggers off and light bar reset");
        pc5_game_player_left(&game, 3, 41);
        CHECK(pad_seen.triggers == 2 && pad_seen.resets == 1, "nothing to put back twice");
        pc5_game_player_output(&game, 3, 42, &out, &large, &small);
        CHECK(pad_seen.triggers == 3 && pad_seen.handle == 42, "the next player there gets the game's afresh");
    }
    pc5_game_end(&game, 7);
}

/* What controls.txt says, as one string. */
static int controls_has(const char *id, const char *line)
{
    char file[PC5_PATH];
    Pc5Buf text = { 0 };
    int found;
    path(file, sizeof(file), "%s/prefixes/%s/pc5/controls.txt", root, id);
    pc5_read_file(file, &text, 16 * 1024);
    found = text.len && strstr((char *)text.data, line) != NULL;
    pc5_buf_free(&text);
    return found;
}

/* A game's controller from its menu: the four modes, Button mapping and the key picker. The
 * library shows the engine game (orbital-nine). */
static void test_controller_screens(Pc5Ui *ui, Pc5Canvas *canvas)
{
    press(ui, PC5_KEY_TRIANGLE, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "its menu again: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_RIGHT, canvas);
    CHECK(controls_has("orbital-nine", "mode = dualsense\n"), "Controller: DualSense");
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(controls_has("orbital-nine", "mode = xinput_dualsense\n"), "then Xbox + DualSense (#739)");
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(controls_has("orbital-nine", "mode = keyboard\n"), "then Keyboard & mouse");
    press(ui, PC5_KEY_LEFT, canvas);
    press(ui, PC5_KEY_LEFT, canvas);
    press(ui, PC5_KEY_LEFT, canvas);
    press(ui, PC5_KEY_LEFT, canvas);
    CHECK(controls_has("orbital-nine", "mode = keyboard\n"), "round the four, both ways");
    /* Button mapping, which only Keyboard & mouse has. */
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "buttons"), "button mapping: %s", pc5_ui_screen(ui));
    /* The left stick's up (W) through the key picker: one to the right is X. */
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "keys"), "key picker: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_RIGHT, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "buttons") && controls_has("orbital-nine", "left_stick_up = x\n"), "W became X");
    /* Back from the picker changes nothing; Square sends nothing; left and right step through keys. */
    press(ui, PC5_KEY_ACCEPT, canvas);
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_BACK, canvas);
    CHECK(controls_has("orbital-nine", "left_stick_up = x\n"), "picker left unchanged");
    press(ui, PC5_KEY_SQUARE, canvas);
    CHECK(controls_has("orbital-nine", "left_stick_up = none\n"), "Square: nothing");
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_LEFT, canvas);
    CHECK(controls_has("orbital-nine", "left_stick_down = r\n"), "S stepped back to R");
    /* The left stick becomes the pointer: the right one sends keys then. */
    press(ui, PC5_KEY_UP, canvas);
    press(ui, PC5_KEY_UP, canvas);
    press(ui, PC5_KEY_RIGHT, canvas);
    CHECK(controls_has("orbital-nine", "left_stick = pointer\n") && controls_has("orbital-nine", "right_stick = keys\n"),
          "one pointer at a time");
    /* Pointer speed, a row below the right stick's four keys. */
    for (int i = 0; i < 6; i++) press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_RIGHT, canvas);
    CHECK(controls_has("orbital-nine", "pointer_speed = 5\n"), "faster pointer");
    /* The slow pointer button below it, then how much slower once there is one. */
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_RIGHT, canvas);
    CHECK(controls_has("orbital-nine", "slow_button = cross\n"), "slow button: Cross");
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(controls_has("orbital-nine", "slow_percent = 60\n"), "slower by 60 %%");
    /* Reset to default, above Save as my mapping (the last row while there is no mapping of the
     * player's yet). */
    for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_UP, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(controls_has("orbital-nine", "mode = keyboard\n") && controls_has("orbital-nine", "left_stick = keys\n") &&
              controls_has("orbital-nine", "right_stick = pointer\n") && controls_has("orbital-nine", "left_stick_up = w\n") &&
              controls_has("orbital-nine", "pointer_speed = 4\n") && controls_has("orbital-nine", "slow_button = none\n"),
          "reset: the default layout, still Keyboard & mouse");
    /* The touchpad's click (two rows up, above Two-finger click) sends nothing, the last key, found down
     * the picker's column. */
    press(ui, PC5_KEY_UP, canvas);
    press(ui, PC5_KEY_UP, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    for (int i = 0; i < 5; i++) press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(controls_has("orbital-nine", "touchpad = none\n"), "touchpad: nothing");
    /* Save as my mapping: kept for every game, said so, and Use my mapping offered below it. */
    {
        char mapping[PC5_PATH];
        path(mapping, sizeof(mapping), "%s/pc5/mapping.txt", root);
        for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, canvas);
        press(ui, PC5_KEY_ACCEPT, canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message") && file_holds_text(mapping, "touchpad = none\n"),
              "saved as the player's mapping: %s", pc5_ui_screen(ui));
        frames(ui, 0, 0, 30, canvas);
        press(ui, PC5_KEY_ACCEPT, canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "buttons"), "back on Button mapping: %s", pc5_ui_screen(ui));
        unlink(mapping);
    }
    press(ui, PC5_KEY_BACK, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "back to the menu: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, canvas);
    {
        char error[PC5_ERROR];
        PwWineLibrary *pw = pc5_alloc(sizeof(*pw));
        CHECK(!pc5_profile_refresh(root, "orbital-nine", error, sizeof(error)), "profile written");
        pw_wine_library_load(pw, root);
        const PwGameProfile *profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile != NULL, "prospero-win reads it");
        if (profile) {
            const PwGameInput *in = &profile->input;
            CHECK(in->mode == PW_GAME_INPUT_KEYBOARD && in->mouse == PW_GAME_STICK_RIGHT && in->mouse_speed == 1200,
                  "keyboard, the right stick the pointer: mode %d mouse %d speed %u", (int)in->mode, (int)in->mouse,
                  in->mouse_speed);
            CHECK(in->bindings[0].kind == PW_GAME_BIND_KEY && in->bindings[0].code == 0x20, "Cross: space");
            CHECK(in->bindings[7].kind == PW_GAME_BIND_MOUSE && in->bindings[7].code == 0, "R2: left click");
            CHECK(in->bindings[17].kind == PW_GAME_BIND_KEY && in->bindings[17].code == 'W', "left stick up: W");
            CHECK(in->bindings[21].kind == PW_GAME_BIND_UNSET, "the pointer's stick sends no keys");
            CHECK(in->bindings[16].kind == PW_GAME_BIND_NONE, "the touchpad sends nothing: %d", (int)in->bindings[16].kind);
        }
        pc5_free(pw);
    }
    /* Back to the Xbox controller, as the tests after this expect. */
    press(ui, PC5_KEY_TRIANGLE, canvas);
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_RIGHT, canvas);
    CHECK(controls_has("orbital-nine", "mode = xinput\n"), "the Xbox controller again");
    press(ui, PC5_KEY_BACK, canvas);
}

/* PC5 started from a home screen tile: the tile's game starts at once, and a
 * game no longer there says so. The player's own picture in the covers folder
 * becomes an installed game's cover when PC5 opens. */
static void test_tile_start(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, NULL, fake_notify, fake_time, 0, NULL, NULL,
                             NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Library library;
    char file[PC5_PATH], tiles[PC5_PATH], tile_template[PC5_PATH];

    path(tiles, sizeof(tiles), "%s/screens-homebrew", work);
    make_tile_template(tile_template, sizeof(tile_template));
    pc5_library_load(root, &library);
    CHECK(library.count > 0, "games to start");
    if (!library.count) return;
    {
        Pc5UiConfig config = { root, template_prefix, fonts, roots, tiles, tile_template, library.games[0].id, NULL, NULL, NULL, 0, 0, 0, NULL };
        Pc5Ui *ui = pc5_ui_create(&config, &platform);
        for (int i = 0; i < 2000 && !console.plays; i++) frames(ui, 0, 0, 1, &canvas);
        CHECK(console.plays == 1 && !strcmp(console.played, library.games[0].id), "the tile's game started: %d %s",
              console.plays, console.played);
        pc5_ui_destroy(ui);
    }
    {
        Pc5UiConfig config = { root, template_prefix, fonts, roots, tiles, tile_template, "not-installed", NULL, NULL, NULL, 0, 0, 0, NULL };
        Pc5Ui *ui = pc5_ui_create(&config, &platform);
        until_screen(ui, "message", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message") && console.plays == 1, "a game no longer there: %s",
              pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "then the library: %s", pc5_ui_screen(ui));
        pc5_ui_destroy(ui);
    }
    /* PC5 without its rights (the jailbreak's helper didn't elevate it, #1089: helper_errno=54 on
     * 14.40): said as the library shows, once, not "PC5's INSTALL folder isn't there". */
    {
        Pc5UiConfig config = { root, template_prefix, fonts, roots, tiles, tile_template, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
        Pc5Ui *ui = pc5_ui_create(&config, &platform);
        pc5_ui_no_rights(ui);
        until_screen(ui, "message", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "no rights: said as PC5 opens: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "no rights: then the library: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_OPTIONS, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "no rights: settings: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_BACK, &canvas);
        frames(ui, 0, 0, 30, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "no rights: said only once: %s", pc5_ui_screen(ui));
        pc5_ui_destroy(ui);
    }
    /* An installed game's cover from the covers folder, by the game's name. */
    {
        Pc5Image cover = { 0 };
        uint32_t tint = 0;
        char saved[PC5_PATH];
        struct timeval later[2];
        /* What an earlier PC5 kept (the picture as downloaded) and a save cut short: gone as PC5 opens. */
        char leftover[3][PC5_PATH];
        static const char *const leftovers[] = { "cover-original.jpg", "cover.bin.part", "background.bin.part" };
        for (int i = 0; i < 3; i++) {
            path(leftover[i], sizeof(leftover[i]), "%s/prefixes/%s/pc5/%s", root, library.games[0].prefix, leftovers[i]);
            write_text(leftover[i], "left over");
        }
        path(file, sizeof(file), "%s/covers/%s.png", root, library.games[0].title);
        write_png(file, 400, 600, 0xff8844ccu);
        /* newer than the cover it replaces */
        gettimeofday(&later[0], NULL);
        later[0].tv_sec += 60;
        later[1] = later[0];
        utimes(file, later);
        Pc5UiConfig config = { root, template_prefix, fonts, roots, tiles, tile_template, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
        Pc5Ui *ui = pc5_ui_create(&config, &platform);
        until_screen(ui, "library", &canvas);
        CHECK(!pc5_exists(leftover[0]) && !pc5_exists(leftover[1]) && !pc5_exists(leftover[2]),
              "what nothing uses deleted as PC5 opens");
        path(saved, sizeof(saved), "%s/prefixes/%s/pc5/cover.bin", root, library.games[0].prefix);
        CHECK(!pc5_cover_load(saved, &cover, &tint) && cover.px &&
              cover.px[cover.w * cover.h / 2 + cover.w / 2] == 0xff8844ccu, "the player's picture is its cover");
        pc5_image_free(&cover);
        path(saved, sizeof(saved), "%s/prefixes/%s/pc5/cover-original.png", root, library.games[0].prefix);
        CHECK(!pc5_exists(saved), "not kept as it was: only the cover is");
        pc5_ui_destroy(ui);
        /* once: the next start leaves it */
        ui = pc5_ui_create(&config, &platform);
        until_screen(ui, "library", &canvas);
        pc5_ui_destroy(ui);
    }
    pc5_free(canvas.px);
}

/* Parental control's file (pc5_parental.h): the PIN kept as a salted hash, the games locked,
 * and the wait after wrong PINs. */
static int counting_random(void *data, size_t size)
{
    static uint8_t next = 1;
    for (size_t i = 0; i < size; i++) ((uint8_t *)data)[i] = next++;
    return 0;
}

static int no_random(void *data, size_t size) { (void)data; (void)size; return -1; }

static void test_parental(void)
{
    char dir[PC5_PATH], file[PC5_PATH];
    Pc5Parental *p = pc5_alloc(sizeof(*p)), *q = pc5_alloc(sizeof(*q));
    Pc5Buf text = { 0 };

    path(dir, sizeof(dir), "%s/parental", work);
    path(file, sizeof(file), "%s/" PC5_PARENTAL_FILE, dir);
    CHECK(pc5_parental_load(dir, p) == -1 && !p->on && !p->lock_count, "no file: off");
    CHECK(!pc5_parental_locked(p, "neon-drift"), "off: nothing locked");
    CHECK(pc5_pin_valid("0123") && !pc5_pin_valid("123") && !pc5_pin_valid("12345") && !pc5_pin_valid("12a4") &&
          !pc5_pin_valid(NULL), "a PIN is 4 digits");
    CHECK(pc5_parental_set_pin(p, "12a4", counting_random) && !p->on, "not 4 digits: refused");
    CHECK(pc5_parental_set_pin(p, "2468", no_random) && !p->on, "no random bytes: refused");
    CHECK(!pc5_parental_set_pin(p, "2468", counting_random) && p->on, "a PIN set: on");
    CHECK(pc5_parental_check(p, "2468") && !pc5_parental_check(p, "2469") && !pc5_parental_check(p, "") &&
          !pc5_parental_check(p, "24681"), "the PIN is right, others wrong");
    CHECK(!pc5_parental_lock(p, "neon-drift", 1) && !pc5_parental_lock(p, "iron-tide", 1) && !pc5_parental_lock(p, "neon-drift", 1) &&
          p->lock_count == 2, "two games locked, once each: %d", p->lock_count);
    CHECK(pc5_parental_locked(p, "neon-drift") && !pc5_parental_locked(p, "orbital-nine"), "locked or not");
    CHECK(!pc5_parental_save(dir, p) && !pc5_read_file(file, &text, 65536), "written");
    CHECK(text.data && strstr((char *)text.data, "pin = ") && !strstr((char *)text.data, "2468") &&
          strstr((char *)text.data, "lock = neon-drift\n") && strstr((char *)text.data, "lock = iron-tide\n"),
          "the PIN only as a hash; the games by id: %s", text.data ? (char *)text.data : "");
    pc5_buf_free(&text);
    CHECK(!pc5_parental_load(dir, q) && q->on && q->lock_count == 2 && pc5_parental_check(q, "2468") &&
          !pc5_parental_check(q, "8642") && pc5_parental_locked(q, "iron-tide"), "read back");
    /* The same PIN with another salt: another hash. */
    memcpy(q, p, sizeof(*q));
    CHECK(!pc5_parental_set_pin(q, "2468", counting_random) && memcmp(q->salt, p->salt, PC5_PIN_SALT) &&
          memcmp(q->hash, p->hash, 32) && pc5_parental_check(q, "2468"), "salted: the same PIN, another hash");
    CHECK(!pc5_parental_lock(p, "neon-drift", 0) && p->lock_count == 1 && !pc5_parental_locked(p, "neon-drift") &&
          pc5_parental_locked(p, "iron-tide"), "unlocked");
    /* A file whose PIN line was changed by hand: off, nothing locked. */
    write_text(file, "pin = 1234\nlock = neon-drift\n");
    CHECK(pc5_parental_load(dir, q) == -1 && !q->on && !pc5_parental_locked(q, "neon-drift"), "an unreadable PIN: off");
    /* Off: the file deleted. */
    pc5_parental_clear(p);
    CHECK(!pc5_parental_save(dir, p) && !pc5_exists(file), "off: the file is gone");
    CHECK(!pc5_parental_save(dir, p), "off again: nothing to delete");
    /* Wrong PINs: a wait after PC5_PIN_TRIES in a row, a right one starts again. */
    {
        Pc5PinTries tries = { 0 };
        CHECK(!pc5_pin_tried(&tries, 0, 1000) && !pc5_pin_tried(&tries, 1, 2000) && !pc5_pin_tried(&tries, 0, 3000) &&
              !pc5_pin_tried(&tries, 0, 4000), "a right PIN in between: no wait yet");
        CHECK(pc5_pin_tried(&tries, 0, 5000) == PC5_PIN_WAIT_S && pc5_pin_wait(&tries, 5000 + 29001) == 1 &&
              !pc5_pin_wait(&tries, 5000 + PC5_PIN_WAIT_S * 1000), "the third wrong in a row: %d s", PC5_PIN_WAIT_S);
    }
    pc5_free(p);
    pc5_free(q);
}

/* Each digit of pin pressed on the PIN pad (keys 0-8 the digits 1-9, 10 the 0), from its top left. */
static void pin_type(Pc5Ui *ui, const char *pin, Pc5Canvas *canvas)
{
    for (const char *d = pin; *d; d++) {
        int key = *d == '0' ? 10 : *d - '1';
        for (int i = 0; i < 3; i++) press(ui, PC5_KEY_UP, canvas);
        for (int i = 0; i < 2; i++) press(ui, PC5_KEY_LEFT, canvas);
        for (int i = 0; i < key / 3; i++) press(ui, PC5_KEY_DOWN, canvas);
        for (int i = 0; i < key % 3; i++) press(ui, PC5_KEY_RIGHT, canvas);
        press(ui, PC5_KEY_ACCEPT, canvas);
    }
}

/* Until the console was asked to start a game (plays goes up), past a choice or a question on the way. */
static void until_played(Pc5Ui *ui, FakeConsole *console, int plays, Pc5Canvas *canvas)
{
    for (int i = 0; i < 3000 && console->plays == plays; i++) {
        if (!strcmp(pc5_ui_screen(ui), "known-confirm")) press(ui, PC5_KEY_BACK, canvas);
        else if (!strcmp(pc5_ui_screen(ui), "play-which")) press(ui, PC5_KEY_ACCEPT, canvas);
        else frames(ui, 0, 0, 1, canvas);
    }
}

/* Settings › Parental control: a PIN set up and asked again, games locked, and the PIN asked to
 * open it again, to start a locked game (Home, its tile), to open its menu and the file manager;
 * a wait after wrong PINs; turned off. */
static void test_parental_screens(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, NULL, fake_notify, fake_time, 0, NULL, NULL,
                             NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Library library;
    Pc5Parental *parental = pc5_alloc(sizeof(*parental));
    char file[PC5_PATH], tiles[PC5_PATH], tile_template[PC5_PATH];
    int plays;

    path(file, sizeof(file), "%s/" PC5_PARENTAL_FILE, root);
    unlink(file);
    path(tiles, sizeof(tiles), "%s/screens-homebrew", work);
    make_tile_template(tile_template, sizeof(tile_template));
    pc5_library_load(root, &library);
    CHECK(library.count > 0, "games to lock");
    if (!library.count) return;
    Pc5UiConfig config = { root, template_prefix, fonts, roots, tiles, tile_template, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    press(ui, PC5_KEY_OPTIONS, &canvas);
    for (int i = 0; i < 6; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* past Network */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "the first time: a new PIN asked for: %s", pc5_ui_screen(ui));
    /* Two PINs that differ: asked again from the start. */
    pin_type(ui, "1357", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin") && !pc5_exists(file), "then the same again");
    pin_type(ui, "1358", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin") && !pc5_exists(file), "not the same: nothing kept");
    pin_type(ui, "1357", &canvas);
    pin_type(ui, "1357", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "parental"), "the same twice: the games to lock: %s", pc5_ui_screen(ui));
    CHECK(!pc5_parental_load(root, parental) && pc5_parental_check(parental, "1357") && !parental->lock_count,
          "the PIN kept, no game locked yet");
    /* Every game locked, from the first game's row down. */
    for (int i = 0; i < library.count; i++) {
        press(ui, PC5_KEY_ACCEPT, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);
    }
    CHECK(!pc5_parental_load(root, parental) && parental->lock_count == library.count &&
          pc5_parental_locked(parental, library.games[0].id), "every game locked: %d of %d", parental->lock_count, library.count);
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "back on Settings: %s", pc5_ui_screen(ui));
    /* Opened again: the PIN, a wrong one refused. */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "the PIN asked to open it: %s", pc5_ui_screen(ui));
    pin_type(ui, "0000", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "a wrong PIN: still asked");
    pin_type(ui, "1357", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "parental"), "the right one: open: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);
    /* The file manager, while it is on. */
    for (int i = 0; i < 3; i++) press(ui, PC5_KEY_UP, &canvas);   /* File manager */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "the file manager asks for the PIN: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "Cancel: back on Settings: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_OPTIONS, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "the library: %s", pc5_ui_screen(ui));
    /* Play: the PIN; Cancel starts nothing, the right PIN starts it. */
    plays = console.plays;
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "a locked game: the PIN at Play: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);
    frames(ui, 0, 0, 200, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library") && console.plays == plays, "Cancel: not started: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pin_type(ui, "1357", &canvas);
    until_played(ui, &console, plays, &canvas);
    CHECK(console.plays == plays + 1, "the right PIN: started");
    until_screen(ui, "message", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);   /* the fake console didn't start it */
    until_screen(ui, "library", &canvas);
    /* Its menu: the PIN, then the menu; three wrong PINs, then a wait. */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "a locked game's menu: the PIN: %s", pc5_ui_screen(ui));
    for (int i = 0; i < PC5_PIN_TRIES; i++) pin_type(ui, "9999", &canvas);
    pin_type(ui, "1357", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin"), "after three wrong PINs the right one waits: %s", pc5_ui_screen(ui));
    frames(ui, 0, 0, PC5_PIN_WAIT_S * 1000 / 16 + 10, &canvas);
    pin_type(ui, "1357", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "after the wait: the menu: %s", pc5_ui_screen(ui));
    /* Play from the menu: not asked again. */
    plays = console.plays;
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(strcmp(pc5_ui_screen(ui), "pin"), "Play in its menu: no second PIN: %s", pc5_ui_screen(ui));
    until_played(ui, &console, plays, &canvas);
    CHECK(console.plays == plays + 1, "started from its menu");
    pc5_ui_destroy(ui);
    /* Its home screen tile: the PIN before it starts. */
    {
        Pc5UiConfig tile = { root, template_prefix, fonts, roots, tiles, tile_template, library.games[0].id, NULL, NULL, NULL, 0, 0, 0, NULL };
        plays = console.plays;
        ui = pc5_ui_create(&tile, &platform);
        until_screen(ui, "pin", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "pin") && console.plays == plays, "a locked game's tile: the PIN first: %s",
              pc5_ui_screen(ui));
        pin_type(ui, "1357", &canvas);
        until_played(ui, &console, plays, &canvas);
        CHECK(console.plays == plays + 1 && !strcmp(console.played, library.games[0].id), "then it starts");
        pc5_ui_destroy(ui);
    }
    /* Turned off: the PIN, then the file is gone and games start without it. */
    ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    press(ui, PC5_KEY_OPTIONS, &canvas);
    for (int i = 0; i < 6; i++) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pin_type(ui, "1357", &canvas);
    press(ui, PC5_KEY_UP, &canvas);   /* Turn off parental control */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "pin") && pc5_exists(file), "Turn off asks for the PIN: %s", pc5_ui_screen(ui));
    pin_type(ui, "1357", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message") && !pc5_exists(file), "off: the file deleted: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_OPTIONS, &canvas);
    plays = console.plays;
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(strcmp(pc5_ui_screen(ui), "pin"), "off: Play asks nothing: %s", pc5_ui_screen(ui));
    until_played(ui, &console, plays, &canvas);
    CHECK(console.plays == plays + 1, "and starts the game");
    pc5_ui_destroy(ui);
    pc5_free(parental);
    pc5_free(canvas.px);
}

/* Two files with the same bytes. */
static int same_bytes(const char *a, const char *b)
{
    Pc5Buf x = { 0 }, y = { 0 };
    int same = !pc5_read_file(a, &x, 64u << 20) && !pc5_read_file(b, &y, 64u << 20) && x.len == y.len &&
               !memcmp(x.data, y.data, x.len);
    pc5_buf_free(&x);
    pc5_buf_free(&y);
    return same;
}

/* A game's cover and background chosen by hand (Appearance): what was found for its names, a
 * name typed on the keyboard, the card, and none. The game menu is on Media settings and backup's first row, Cover. */
static void test_picture_screens(Pc5Ui *ui, Pc5Canvas *canvas, FakeConsole *console)
{
    char cover[PC5_PATH], background[PC5_PATH], note[PC5_PATH], jpg[PC5_PATH], png[PC5_PATH];
    char kept[PC5_PATH];
    Pc5Image image = { 0 };

    path(cover, sizeof(cover), "%s/prefixes/orbital-nine/pc5/cover.bin", root);
    path(background, sizeof(background), "%s/prefixes/orbital-nine/pc5/background.bin", root);
    path(note, sizeof(note), "%s/prefixes/orbital-nine/pc5/background-none.txt", root);
    path(jpg, sizeof(jpg), "%s/prefixes/orbital-nine/pc5/cover-original.jpg", root);
    path(png, sizeof(png), "%s/prefixes/orbital-nine/pc5/cover-original.png", root);
    path(kept, sizeof(kept), "%s/cover-before.bin", work);
    copy_file(cover, kept);

    /* api_keys.txt, made as PC5 opened; a key in it that SteamGridDB refuses: the other
     * sources' pictures as before, the refusal logged once, the key never. */
    char keys[PC5_PATH];
    path(keys, sizeof(keys), "%s/api_keys.txt", root);
    CHECK(pc5_is_file(keys), "api_keys.txt made as PC5 opened");
    write_text(keys, "STEAMGRIDDB_API_KEY = " TEST_WRONG_KEY "\n");
    key_refused_lines = key_shown_lines = 0;

    /* Cover: the one it has first; Back leaves it. */
    press(ui, PC5_KEY_ACCEPT, canvas);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 8, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "picture"), "the cover's picker: %s", pc5_ui_screen(ui));
    save_shot(canvas, "cover-choose");
    press(ui, PC5_KEY_BACK, canvas);   /* too soon after it opened: ignored */
    frames(ui, 0, 0, 20, canvas);
    press(ui, PC5_KEY_BACK, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && same_bytes(cover, kept), "Back: the menu, the cover as it was: %s",
          pc5_ui_screen(ui));
    /* A name typed, the first found shown and used: Steam's, its picture kept beside it. */
    press(ui, PC5_KEY_ACCEPT, canvas);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 20, canvas);
    console->typed = NULL;   /* cancelled: nothing searched */
    press(ui, PC5_KEY_TRIANGLE, canvas);
    CHECK(console->keyboards == 1 && !strcmp(console->keyboard_start, "Orbital Nine") &&
              strstr(console->keyboard_title, "covers") && !strcmp(pc5_ui_screen(ui), "picture"),
          "the keyboard, with the game's name; cancelled: %d %s %s", console->keyboards, console->keyboard_start,
          pc5_ui_screen(ui));
    frames(ui, 0, 0, 20, canvas);
    console->typed = "  Neon Drift ";
    press(ui, PC5_KEY_TRIANGLE, canvas);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 20, canvas);
    save_shot(canvas, "cover-choose-search");
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && !same_bytes(cover, kept) && !pc5_exists(png) && !pc5_exists(jpg),
          "used: a new cover, in place of the one it had, with no picture beside it: %s", pc5_ui_screen(ui));
    CHECK(key_refused_lines == 1 && !key_shown_lines, "the refused key logged once (%d), never shown (%d)",
          key_refused_lines, key_shown_lines);
    /* The card, the last one (one back from the first): no downloaded picture then. */
    press(ui, PC5_KEY_ACCEPT, canvas);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 20, canvas);
    press(ui, PC5_KEY_L1, canvas);
    frames(ui, 0, 0, 20, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && !pc5_exists(png) && !pc5_exists(jpg) && pc5_cover_current(cover),
          "the card: %s", pc5_ui_screen(ui));

    /* Background: none to start with; a name typed gives Steam's library hero. */
    unlink(background);
    press(ui, PC5_KEY_DOWN, canvas);
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "background submenu");
    press(ui, PC5_KEY_ACCEPT, canvas);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 20, canvas);
    console->typed = "Neon Drift";
    press(ui, PC5_KEY_TRIANGLE, canvas);
    CHECK(strstr(console->keyboard_title, "backgrounds") != NULL, "the keyboard's title: %s", console->keyboard_title);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 20, canvas);
    save_shot(canvas, "background-choose");
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && !pc5_cover_load(background, &image, NULL) &&
              image.w == PC5_BACKGROUND_WIDTH && image.h == PC5_BACKGROUND_HEIGHT && !pc5_exists(note),
          "a background: %s %dx%d", pc5_ui_screen(ui), image.w, image.h);
    pc5_image_free(&image);
    /* None, the last: PC5's own backdrop, and none looked for again. */
    press(ui, PC5_KEY_ACCEPT, canvas);
    until_screen(ui, "picture", canvas);
    frames(ui, 0, 0, 20, canvas);
    press(ui, PC5_KEY_L1, canvas);
    frames(ui, 0, 0, 20, canvas);
    save_shot(canvas, "background-none");
    press(ui, PC5_KEY_ACCEPT, canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && !pc5_exists(background) && pc5_exists(note), "none: %s",
          pc5_ui_screen(ui));
}

static void test_screens(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, fake_log, fake_notify, fake_time, 0, NULL,
                             fake_sound, fake_keyboard_open_text, fake_keyboard_state_text, fake_keyboard_close_text, NULL, NULL };
    {
        /* The sounds to choose from: the app's, and one of the player's. */
        char from[PC5_PATH], to[PC5_PATH];
        path(from, sizeof(from), "%s/../../art/sounds/cheap chinese speaker.wav", fixtures);
        path(to, sizeof(to), "%s/app0/pc5/sounds/cheap chinese speaker.wav", work);
        copy_file(from, to);
        path(to, sizeof(to), "%s/sounds/Chime.wav", root);
        copy_file(from, to);
    }
    const char *roots[] = { usb, NULL };
    char tiles[PC5_PATH], tile_template[PC5_PATH], tile[PC5_HOME_ID];
    path(tiles, sizeof(tiles), "%s/screens-homebrew", work);
    make_tile_template(tile_template, sizeof(tile_template));
    Pc5UiConfig config = { root, template_prefix, fonts, roots, tiles, tile_template, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    Pc5Library library;

    until_screen(ui, "library", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "library after start: %s", pc5_ui_screen(ui));
    {
        /* GitHub is asked on a thread of its own: the library shows without waiting for it, and
         * its answer comes in while the library shows. */
        Pc5UpdateMemory memory;
        for (int i = 0; i < 2000; i++) {
            pc5_update_load(root, &memory);
            if (memory.checked) break;
            frames(ui, 0, 0, 1, &canvas);
            usleep(1000);
        }
        CHECK(memory.checked == 1792700000 && memory.last.state == PC5_UPDATE_NONE, "asked GitHub at start: %d",
              (int)memory.last.state);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "still the library after GitHub's answer: %s", pc5_ui_screen(ui));
    }
    /* The covers the start fetched: Starfall had one; Orbital Nine looked online. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "settings");
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Game maintenance */
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Install games from USB */
    until_screen(ui, "sources", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "sources"), "usb list: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);   /* NeonDrift */
    until_screen(ui, "review", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "review"), "review: %s", pc5_ui_screen(ui));
    CHECK(!cuts_after(ui, 0, &canvas), "review: no text cut short");
    press(ui, PC5_KEY_R1, &canvas);       /* another cover */
    frames(ui, 0, 0, 5, &canvas);
    press(ui, PC5_KEY_L1, &canvas);
    frames(ui, 0, 0, 5, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "install-where"), "a USB drive plugged in: where to? %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "install-where");
    CHECK(!cuts_after(ui, 0, &canvas), "where to: no text cut short");
    where_console(ui, &canvas);
    until_screen(ui, "message", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message"), "installed: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "back in the library");
    pc5_library_load(root, &library);
    int neon = pc5_library_find(&library, "neondrift");
    CHECK(neon >= 0, "installed from the screens");

    /* Play: the profile is written again, then the console asked. */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    CHECK(console.plays == 0 && !strcmp(pc5_ui_screen(ui), "launch"), "the loading picture fading in first: %d",
          console.plays);
    frames(ui, 0, 0, 30, &canvas);
    CHECK(console.plays == 1 && !strcmp(console.played, "neondrift"), "played %s", console.played);
    until_screen(ui, "message", &canvas);   /* the fake console returns: "didn't start" */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    {
        char file[PC5_PATH];
        Pc5Buf text = { 0 };
        path(file, sizeof(file), "%s/pc5/last.txt", root);
        pc5_read_file(file, &text, 64);
        CHECK(text.len && !strncmp((char *)text.data, "neondrift", 9), "last played remembered");
        pc5_buf_free(&text);
    }

    /* Update, from the game's menu: the same folder again; what the game wrote stays. */
    {
        char save[PC5_PATH];
        path(save, sizeof(save), "%s/prefixes/neondrift/drive_c/Games/NeonDrift/save.dat", root);
        write_text(save, "progress");
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "its menu: %s", pc5_ui_screen(ui));
        for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Manage, the last row */
        press(ui, PC5_KEY_ACCEPT, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);        /* Update, after Change program, Direct system calls, Read data files and Game files */
        save_shot(&canvas, "game-menu-update");
        press(ui, PC5_KEY_ACCEPT, &canvas);
        until_screen(ui, "sources", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "sources"), "the USB folders: %s", pc5_ui_screen(ui));
        save_shot(&canvas, "update-sources");
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* NeonDrift */
        until_screen(ui, "game-update-ask", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "game-update-ask"), "asked: %s", pc5_ui_screen(ui));
        save_shot(&canvas, "update-ask");
        frames(ui, 0, 0, 30, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* Update, chosen first */
        until_screen(ui, "message", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "updated: %s", pc5_ui_screen(ui));
        save_shot(&canvas, "update-done");
        CHECK(file_is(save, "progress"), "the game's save stayed");
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "back in the library: %s", pc5_ui_screen(ui));
    }

    /* Reset Windows, from the game's menu: Manage, the row before Uninstall; Cancel is chosen
     * first, and a press that came too soon does nothing. */
    {
        char save[PC5_PATH], reg[PC5_PATH];
        path(save, sizeof(save), "%s/prefixes/neondrift/drive_c/users/prospero/Documents/NeonDrift/slot1.sav", root);
        write_text(save, "my save");
        path(reg, sizeof(reg), "%s/prefixes/neondrift/system.reg", root);
        write_text(reg, "the old registry");
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Manage, the last row */
        press(ui, PC5_KEY_ACCEPT, &canvas);
        for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Uninstall, the last row */
        press(ui, PC5_KEY_UP, &canvas);          /* Reset Windows */
        press(ui, PC5_KEY_SQUARE, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "setting-about"), "what it does: %s", pc5_ui_screen(ui));
        save_shot(&canvas, "game-menu-reset-about");
        press(ui, PC5_KEY_BACK, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "reset-confirm"), "asked first: %s", pc5_ui_screen(ui));
        save_shot(&canvas, "reset-confirm");
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* too soon after the dialog opened: nothing */
        frames(ui, 0, 0, 30, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* Cancel, chosen first */
        CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && file_is(reg, "the old registry"), "cancel changes nothing: %s",
              pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* Reset Windows again */
        press(ui, PC5_KEY_RIGHT, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* too soon after the dialog opened */
        CHECK(!strcmp(pc5_ui_screen(ui), "reset-confirm"), "an early press is ignored");
        frames(ui, 0, 0, 30, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* Reset */
        until_screen(ui, "message", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "reset: %s", pc5_ui_screen(ui));
        save_shot(&canvas, "reset-done");
        CHECK(file_is(save, "my save") && file_is(reg, TEMPLATE_SYSTEM_REG), "its save kept, its registry the template's");
        path(reg, sizeof(reg), "%s/prefixes/neondrift/pc5/reset-backup/system.reg", root);
        CHECK(file_is(reg, "the old registry"), "the old registry kept aside");
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "back on its menu: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "back in the library: %s", pc5_ui_screen(ui));
    }

    /* Steam update: a game PC5 downloaded from Steam has it in Manage while Steam Online is on.
     * Not signed in, it says where to sign in, and goes back to the menu. */
    {
        char dll[PC5_PATH], record[PC5_PATH], note[PC5_PATH];
        path(dll, sizeof(dll), "%s/prefixes/neondrift/drive_c/Games/NeonDrift/steam_api64.dll", root);
        path(record, sizeof(record), "%s/prefixes/neondrift/drive_c/Games/NeonDrift/.pc5-steam/record.txt", root);
        path(note, sizeof(note), "%s/prefixes/neondrift/pc5/steam.txt", root);
        unlink(note);   /* its Steam library looked for again */
        write_text(dll, "Valve's");
        pc5_mkdirs(record);
        rmdir(record);
        write_text(record, "app\t440\nname\tNeonDrift\n");
        Pc5Controls before, online;
        pc5_controls_load(root, "neondrift", &before);
        for (int on = 0; on < 2; on++) {
            online = before;
            online.steam_off = 0;
            online.steam_online = on;
            CHECK(!pc5_controls_save(root, "neondrift", &online), "Steam Online %d", on);
            press(ui, PC5_KEY_TRIANGLE, &canvas);
            for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Manage, the last row */
            press(ui, PC5_KEY_ACCEPT, &canvas);
            press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_DOWN, &canvas);    /* Steam update, or without it Direct system calls' next */
            if (on) save_shot(&canvas, "game-menu-steam-update");
            press(ui, PC5_KEY_ACCEPT, &canvas);
            if (on) {
                CHECK(!strcmp(pc5_ui_screen(ui), "message"), "not signed in: %s", pc5_ui_screen(ui));
                save_shot(&canvas, "steam-update-sign-in");
                press(ui, PC5_KEY_ACCEPT, &canvas);
            }
            CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "its menu (Steam Online %d): %s", on, pc5_ui_screen(ui));
            press(ui, PC5_KEY_TRIANGLE, &canvas);
            CHECK(!strcmp(pc5_ui_screen(ui), "library"), "back in the library: %s", pc5_ui_screen(ui));
        }
        CHECK(!pc5_controls_save(root, "neondrift", &before), "as they were");
        unlink(dll);
        unlink(record);
        unlink(note);
    }

    /* Compatibility is a top-level tab; root Back is inert, OPTIONS shares a report. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_L1, &canvas);         /* Settings to Install */
    press(ui, PC5_KEY_L1, &canvas);         /* Install to Compatibility */
    CHECK(!strcmp(pc5_ui_screen(ui), "compatibility"), "the compatibility list's code: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "compatibility");
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "compatibility"), "root Back keeps the compatibility tab");
    press(ui, PC5_KEY_OPTIONS, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "compat-share"), "OPTIONS opens the report QR: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "compatibility"), "Back from sharing keeps the compatibility list");
    press(ui, PC5_KEY_R1, &canvas);         /* Compatibility to Install */
    press(ui, PC5_KEY_R1, &canvas);         /* Install to Settings */
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* Game maintenance */
    save_shot(&canvas, "settings-maintenance");
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* Install games from USB */
    until_screen(ui, "sources", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "sources"), "back on Game maintenance: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);        /* Game maintenance, on Install */
    press(ui, PC5_KEY_BACK, &canvas);        /* the first page, on Game maintenance */
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "the first page: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "and the library: %s", pc5_ui_screen(ui));

    /* Uninstall: Cancel is chosen first, and a press that came too soon does nothing. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Game maintenance */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "uninstall-list"), "uninstall list: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "uninstall-confirm"), "confirm");
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);    /* too soon after the dialog opened */
    CHECK(!strcmp(pc5_ui_screen(ui), "uninstall-confirm"), "an early press is ignored");
    frames(ui, 0, 0, 30, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);      /* back to Cancel */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "uninstall-list"), "cancel keeps the game");
    pc5_library_load(root, &library);
    CHECK(library.count == 3, "still three: %d", library.count);
    /* The game uninstalled next has a home screen tile: it goes with it. */
    char gone[PC5_ID];
    {
        char error[PC5_ERROR] = "";
        pc5_copy(gone, sizeof(gone), library.games[0].id);
        CHECK(!pc5_home_add(tiles, tile_template, root, gone, library.games[0].prefix, library.games[0].title, tile,
                            error, sizeof(error)), "a tile for %s: %s", gone, error);
    }
    /* Keep saves: the game goes, its saves stay. */
    {
        char save[PC5_PATH];
        path(save, sizeof(save), "%s/prefixes/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", root, gone);
        write_text(save, "kept");
    }
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 30, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);
    save_shot(&canvas, "uninstall-keep");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "message", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pc5_library_load(root, &library);
    CHECK(library.count == 2, "one uninstalled: %d", library.count);
    CHECK(pc5_library_find(&library, gone) < 0 && !pc5_home_find(tiles, gone, tile), "%s and its tile gone", gone);
    {
        Pc5Saves saves[4];
        CHECK(pc5_saves_list(root, saves, 4) == 1 && !strcmp(saves[0].name, gone), "its saves kept");
    }
    /* Settings › Game maintenance › Uninstall game lists them after the games. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    for (int i = 0; i < 10; i++) press(ui, PC5_KEY_DOWN, &canvas);
    save_shot(&canvas, "uninstall-list-saves");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "saves-confirm"), "kept saves chosen: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "saves-confirm");
    press(ui, PC5_KEY_BACK, &canvas);        /* the list */
    press(ui, PC5_KEY_BACK, &canvas);        /* Game maintenance */
    press(ui, PC5_KEY_BACK, &canvas);        /* the first page */
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "back in the library: %s", pc5_ui_screen(ui));
    /* Installed again: the saves are offered and put back. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "sources", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* NeonDrift */
    until_screen(ui, "review", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    where_console(ui, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "saves-ask"), "its saves offered: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "saves-ask");
    frames(ui, 0, 0, 30, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Put them back, chosen first */
    until_screen(ui, "message", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pc5_library_load(root, &library);
    {
        char save[PC5_PATH];
        Pc5Saves saves[4];
        path(save, sizeof(save), "%s/prefixes/%s/drive_c/users/prospero/Saved Games/NeonDrift/slot1.sav", root, gone);
        CHECK(library.count == 3 && file_is(save, "kept") && pc5_saves_list(root, saves, 4) == 0,
              "installed with its saves: %d", library.count);
    }
    /* And uninstalled for good: Delete all. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 30, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "message", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pc5_library_load(root, &library);
    {
        Pc5Saves saves[4];
        CHECK(library.count == 2 && pc5_library_find(&library, gone) < 0 && pc5_saves_list(root, saves, 4) == 0,
              "deleted with its saves: %d", library.count);
    }

    /* Settings: In games, a value changed with Cross and with right; saved. */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* In games */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);        /* light bar: game -> console */
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);        /* vibration: 100 % -> 75 % */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);        /* Adaptive triggers */
    press(ui, PC5_KEY_LEFT, &canvas);        /* off -> rumble + resistance */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);        /* trigger rumble: 100 % -> 75 % */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);       /* trigger resistance: 50 % -> 75 % */
    press(ui, PC5_KEY_DOWN, &canvas);        /* the last row: still on it (Startup sound is in System now) */
    press(ui, PC5_KEY_RIGHT, &canvas);       /* trigger resistance: 75 % -> 100 % */
    press(ui, PC5_KEY_LEFT, &canvas);        /* and back */
    /* System: Startup sound. */
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "back to the first page, on In games");
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* System, after Overlay and File manager */
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Startup sound: cheap chinese speaker, the first, -> Chime */
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Chime, the last one, -> Off */
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(!set.fps && set.light_bar == PC5_LIGHT_CONSOLE && set.vibration == 75 && set.triggers == PC5_TRIGGERS_BOTH &&
              set.trigger_rumble == 75 && set.trigger_resistance == 75 && !strcmp(set.startup_sound, "off") &&
              console.sounds == 1 && !strcmp(console.sound, "Chime"),
              "settings saved: fps=%d light=%d vibration=%d triggers=%d rumble=%d resistance=%d sound=%s", set.fps,
              (int)set.light_bar, set.vibration, (int)set.triggers, set.trigger_rumble, set.trigger_resistance,
              set.startup_sound);
    }
    /* Picture sources: GOG off, from System. */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Picture sources */
    press(ui, PC5_KEY_DOWN, &canvas);        /* SteamGridDB: "No key" (no api_keys.txt key in the tests) */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* GOG: off */
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(set.pictures_off == PC5_PICTURES_GOG, "GOG off: %#x", (unsigned)set.pictures_off);
    }
    press(ui, PC5_KEY_BACK, &canvas);        /* System, on Picture sources */
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_BACK, &canvas);        /* the first page, on System */
    /* Off again, then rumble: only its own strength shows; then Startup sound again. */
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* In games */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);        /* Adaptive triggers */
    press(ui, PC5_KEY_RIGHT, &canvas);       /* both -> off */
    press(ui, PC5_KEY_RIGHT, &canvas);       /* off -> rumble */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);       /* trigger rumble: 75 % -> 100 % */
    press(ui, PC5_KEY_DOWN, &canvas);        /* the last row now */
    press(ui, PC5_KEY_RIGHT, &canvas);       /* trigger rumble: 100 % -> 25 % */
    press(ui, PC5_KEY_LEFT, &canvas);        /* and back */
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* System */
    press(ui, PC5_KEY_RIGHT, &canvas);       /* Startup sound: Off -> cheap chinese speaker, the first */
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(set.triggers == PC5_TRIGGERS_RUMBLE && set.trigger_rumble == 100 && set.trigger_resistance == 75 &&
              !strcmp(set.startup_sound, "cheap chinese speaker") && console.sounds == 2 &&
              !strcmp(console.sound, "cheap chinese speaker") && console.sound_volume == 100,
              "a strength row only while it is used: triggers=%d rumble=%d resistance=%d sound=%s",
              (int)set.triggers, set.trigger_rumble, set.trigger_resistance, set.startup_sound);
    }
    /* Its volume, under it while there is a sound: played at the new one. */
    press(ui, PC5_KEY_DOWN, &canvas);        /* Startup sound volume */
    save_shot(&canvas, "settings-system-volume");
    press(ui, PC5_KEY_LEFT, &canvas);        /* 100 % -> 90 % */
    press(ui, PC5_KEY_LEFT, &canvas);        /* -> 80 % */
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(set.startup_volume == 80 && console.sounds == 4 && !strcmp(console.sound, "cheap chinese speaker") &&
              console.sound_volume == 80, "startup volume: %d, played %d times at %d", set.startup_volume,
              console.sounds, console.sound_volume);
    }
    press(ui, PC5_KEY_UP, &canvas);          /* Startup sound */
    /* Overlay: its lines, each on its own, and the corner. */
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "back to the first page");
    press(ui, PC5_KEY_UP, &canvas);          /* File manager */
    press(ui, PC5_KEY_UP, &canvas);          /* Overlay */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Show FPS: on */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);       /* Frame time: on */
    for (int i = 0; i < 5; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* past CPU and GPU usage and the temperatures */
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Memory: on */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);       /* corner: top right -> bottom left */
    press(ui, PC5_KEY_DOWN, &canvas);        /* the last row: still the corner */
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(set.fps && set.frame_time && !set.cpu_usage && !set.gpu_usage && !set.cpu_temperature && !set.soc_temperature && set.memory &&
              set.fps_corner == PC5_CORNER_BOTTOM_LEFT,
              "overlay saved: fps=%d frame_time=%d cpu=%d cpu_temp=%d soc_temp=%d memory=%d corner=%d", set.fps,
              set.frame_time, set.cpu_usage, set.cpu_temperature, set.soc_temperature, set.memory, (int)set.fps_corner);
        CHECK(pc5_game_overlay_lines(&set) == (PW_PC5_HUD_FPS | PW_PC5_HUD_FRAME_TIME | PW_PC5_HUD_MEMORY),
              "its lines: %#x", pc5_game_overlay_lines(&set));
    }
    /* System's Check now finds a newer PC5 and says so once, with the console's notification. */
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "back to the first page, on Overlay");
    press(ui, PC5_KEY_DOWN, &canvas);        /* File manager */
    press(ui, PC5_KEY_DOWN, &canvas);        /* System */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    for (int i = 0; i < 5; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Check now, past the startup sound's volume */
    /* a release newer than any this test runs on */
    net.release = "{\"tag_name\":\"v99.0.0\",\"html_url\":\"https://github.com/bornaradusin/PC5/releases/tag/v99.0.0\"}";
    console.notifications = 0;   /* the GitHub account notice as PC5 opened aside */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "settings", &canvas);
    CHECK(console.notifications == 1 && strstr(console.told, "PC5 99.0.0 is available"), "told: %s", console.told);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "settings", &canvas);
    CHECK(console.notifications == 1, "once per release");
    /* With that newer PC5 known: every page of Settings, each row and value, has its text whole. */
    rows_uncut(ui, &canvas, "System", 1);
    for (int i = 0; i < 12; i++) press(ui, PC5_KEY_UP, &canvas);
    for (int i = 0; i < 3; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Picture sources */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    rows_uncut(ui, &canvas, "Picture sources", 1);
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_BACK, &canvas);
    rows_uncut(ui, &canvas, "Settings", 0);
    for (int row = 0; row < 6; row++) {     /* Game maintenance, In games, Overlay, File manager's places, System, and Network last */
        static const char *const pages[] = { "Game maintenance", "In games", "Overlay", "File manager", "System", "Network" };
        for (int i = 0; i < 12; i++) press(ui, PC5_KEY_UP, &canvas);
        for (int i = 0; i < row; i++) press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);
        rows_uncut(ui, &canvas, pages[row], row > 0 && row != 3);
        if (row < 5) press(ui, PC5_KEY_BACK, &canvas);
    }
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "settings closed: %s", pc5_ui_screen(ui));

    /* Each game's menu, its first page and each group's, every row and value: no text cut short. */
    pc5_library_load(root, &library);
    for (int g = 0; g < library.count; g++) {
        char where[160];
        for (int i = 0; i < 10; i++) press(ui, PC5_KEY_LEFT, &canvas);
        for (int i = 0; i < g; i++) press(ui, PC5_KEY_RIGHT, &canvas);
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        if (strcmp(pc5_ui_screen(ui), "game-menu")) continue;
        snprintf(where, sizeof(where), "%s's menu", library.games[g].id);
        rows_uncut(ui, &canvas, where, 1);                  /* ends on Manage, the last row */
        for (int page = 0; page < 3; page++) {               /* Manage, Appearance, Graphics */
            press(ui, PC5_KEY_ACCEPT, &canvas);
            snprintf(where, sizeof(where), "%s's menu, group %d", library.games[g].id, page);
            rows_uncut(ui, &canvas, where, page == 2);
            press(ui, PC5_KEY_BACK, &canvas);
            press(ui, PC5_KEY_UP, &canvas);
            if (page == 1) press(ui, PC5_KEY_UP, &canvas);   /* past Sound output, a value */
        }
        /* The Graphics API window, where the game has one. */
        press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);
        press(ui, PC5_KEY_UP, &canvas);
        for (int i = 0; i < 12; i++) press(ui, PC5_KEY_UP, &canvas);
        if (!cuts_after(ui, PC5_KEY_ACCEPT, &canvas) && !strcmp(pc5_ui_screen(ui), "graphics-api")) {
            int cut = 0;
            for (int i = 0; i < 3; i++) cut += cuts_after(ui, PC5_KEY_DOWN, &canvas);
            CHECK(!cut, "%s: the Graphics API window's text whole", library.games[g].id);
            press(ui, PC5_KEY_BACK, &canvas);
        }
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "back to the library: %s", pc5_ui_screen(ui));
    }

    /* A game's menu: Change program, for the engine game's other program. */
    int orbital = pc5_library_find(&library, "orbital-nine");
    CHECK(orbital >= 0, "the engine game is there");
    for (int i = 0; i < 10; i++) press(ui, PC5_KEY_LEFT, &canvas);
    for (int i = 0; i < orbital; i++) press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "game menu: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_DOWN, &canvas);       /* Controller */
    press(ui, PC5_KEY_DOWN, &canvas);       /* Create button (the Xbox controller: no Button mapping) */
    /* Create button: sent by default; kept from the game for the PS5's screenshots, then sent again. */
    CHECK(!controls_has("orbital-nine", "create_button = kept\n"), "Create sent by default");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "create_button = kept\n"), "Create button: kept from the game");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "create_button = sent\n"), "and sent again");
    press(ui, PC5_KEY_DOWN, &canvas);       /* Mouse pointer: shown, unless the game's own says it hides */
    CHECK(!controls_has("orbital-nine", "mouse_pointer = hides\n"), "the pointer shown by default");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "mouse_pointer = hides\n"), "Mouse pointer: hides when unused");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "mouse_pointer = shown\n"), "and shown again");
    press(ui, PC5_KEY_DOWN, &canvas);       /* Graphics */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    save_shot(&canvas, "game-menu-graphics");
    /* Graphics API, the first row of a Direct3D 12 game: a window with each choice, Auto in use and chosen.
       Down and accept: Wine's VKD3D; left and right don't change it; back leaves it as it is. */
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && !controls_has("orbital-nine", "graphics_api = wine\n"),
          "right on Graphics API changes nothing");
    /* □ About: what Graphics mode does and each choice, in plain words; any of back, accept or □ closes it. */
    press(ui, PC5_KEY_SQUARE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "setting-about"), "□ opens the setting's About: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-setting-about");
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && !controls_has("orbital-nine", "graphics_api = wine\n"),
          "and back closes it, changing nothing: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "graphics-api"), "Graphics API opens its window: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_DOWN, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-graphics-api");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && controls_has("orbital-nine", "graphics_api = wine\n"),
          "Graphics API: Wine's VKD3D: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* open again on Wine's VKD3D: up to Auto, but back keeps it */
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && controls_has("orbital-nine", "graphics_api = wine\n"),
          "back keeps Wine's VKD3D");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "graphics_api = auto\n"), "and Auto");
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* Frame generation, the next row: 30 -> 60, then off (60 Hz: no 40 -> 120) */
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && controls_has("orbital-nine", "frame_generation = on\n"),
          "Frame generation on: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "frame_generation = off\n"), "and off, with no 40 -> 120 at 60 Hz");
    press(ui, PC5_KEY_DOWN, &canvas);       /* Frame rate cap: 30, then off (60 Hz: no 40 or 60) */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu") && controls_has("orbital-nine", "frame_rate_cap = 30\n"),
          "Frame rate cap 30: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-frame-rate-cap");
    press(ui, PC5_KEY_SQUARE, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-frame-rate-cap-about");
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "frame_rate_cap = off\n"), "and off, with no 40 or 60 at 60 Hz");
    press(ui, PC5_KEY_DOWN, &canvas);       /* Resolution: 2560x1080, 1440p, 3440x1440, 4K, back round to 1080p */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 2560x1080\n") && controls_has("orbital-nine", "aspect_ratio = stretch\n"),
          "Resolution 2560x1080, with Aspect ratio Stretch");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 1440p\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"),
          "then 1440p, and Keep again");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 3440x1440\n") && controls_has("orbital-nine", "aspect_ratio = stretch\n"),
          "then 3440x1440, with Aspect ratio Stretch");
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-resolution-ultrawide");
    press(ui, PC5_KEY_SQUARE, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-resolution-about");
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 2160p\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"),
          "then 4K, and Keep");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 1080p\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"),
          "then 1080p again, and Keep");
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 2160p\n"), "back to 4K");
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 3440x1440\n"), "back to ultrawide");
    press(ui, PC5_KEY_DOWN, &canvas);       /* there Keep can still be chosen, and stays */
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 3440x1440\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"),
          "ultrawide with Keep, as chosen");
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-aspect-ultrawide-keep");
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);       /* 3440x1440 to 1440p: Keep stays */
    CHECK(controls_has("orbital-nine", "resolution = 1440p\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"), "and 1440p");
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 2560x1080\n") && controls_has("orbital-nine", "aspect_ratio = stretch\n"),
          "2560x1080 with Stretch");
    press(ui, PC5_KEY_DOWN, &canvas);       /* there Keep can still be chosen */
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 2560x1080\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"),
          "2560x1080 with Keep, as chosen");
    press(ui, PC5_KEY_LEFT, &canvas);       /* 1080p: leaving 2560x1080 brings Keep back */
    CHECK(controls_has("orbital-nine", "resolution = 1080p\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"), "and 1080p");
    press(ui, PC5_KEY_DOWN, &canvas);       /* a game stretched before is stretched after passing the ultrawide sizes */
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    for (int i = 0; i < 4; i++)
        press(ui, PC5_KEY_RIGHT, &canvas);  /* 1080p, 2560x1080, 1440p, 3440x1440, 4K */
    CHECK(controls_has("orbital-nine", "resolution = 2160p\n") && controls_has("orbital-nine", "aspect_ratio = stretch\n"),
          "4K past ultrawide: its own Stretch kept");
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    CHECK(controls_has("orbital-nine", "resolution = 1080p\n") && controls_has("orbital-nine", "aspect_ratio = keep\n"),
          "1080p and Keep again");
    press(ui, PC5_KEY_DOWN, &canvas);       /* Aspect ratio: Stretch, then Keep again */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "aspect_ratio = stretch\n"), "Aspect ratio: Stretch");
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "aspect_ratio = keep\n"), "then Keep");
    press(ui, PC5_KEY_DOWN, &canvas);       /* Video memory (a 64-bit Direct3D game: no Memory): 5 GB, 6 GB, Full, 2 GB, 3 GB, Auto */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = 5gb\n"), "Video memory: 5 GB");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = 6gb\n"), "then 6 GB");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = full\n"), "then Full");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = 2gb\n"), "round to the least, 2 GB");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = 3gb\n"), "then 3 GB");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = auto\n"), "then Auto");
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = 3gb\n"), "back to 3 GB");
    save_shot(&canvas, "game-menu-graphics-memory");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "video_memory = auto\n"), "and Auto again");
    press(ui, PC5_KEY_DOWN, &canvas);       /* CPU sharing: on, then off again */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_sharing = on\n"), "CPU sharing on");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_sharing = off\n"), "then off");
    press(ui, PC5_KEY_DOWN, &canvas);       /* CPU cores: 4, 6, 8, All, and still the last row of Graphics */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_cores = 4\n"), "CPU cores: 4");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_cores = 6\n"), "then 6");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_cores = 8\n"), "then 8");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_cores = all\n"), "then All again");
    press(ui, PC5_KEY_DOWN, &canvas);       /* the last row of Graphics: still CPU cores */
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_cores = 8\n"), "the last row: CPU cores");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "cpu_cores = all\n"), "and All");
    press(ui, PC5_KEY_BACK, &canvas);       /* the first page again, on Graphics */
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "Back: the first page: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_DOWN, &canvas);       /* Sound output: Stereo, 5.1, 7.1 and round, both ways */
    CHECK(controls_has("orbital-nine", "speakers = 2\n"), "Sound output: stereo");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "speakers = 6\n"), "then 5.1");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("orbital-nine", "speakers = 8\n"), "then 7.1");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(controls_has("orbital-nine", "speakers = 2\n"), "then stereo again");
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "speakers = 8\n"), "left: 7.1");
    press(ui, PC5_KEY_LEFT, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(controls_has("orbital-nine", "speakers = 2\n"), "and back to stereo");
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);       /* Manage */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    save_shot(&canvas, "game-menu-manage");
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* Change program, its first row */
    until_screen(ui, "programs", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "programs"), "its programs: %s", pc5_ui_screen(ui));
    frames(ui, 0, 0, 30, &canvas);
    save_shot(&canvas, "change-program");
    char first_program[PC5_PATH] = "";
    {
        Pc5Info info;
        if (!pc5_info_read(root, "orbital-nine", &info)) pc5_copy(first_program, sizeof(first_program), info.exe);
    }
    /* Square: the program it has now offered at Play too, then again: not any more, and again: offered */
    char offered_file[PC5_PATH];
    path(offered_file, sizeof(offered_file), "%s/prefixes/orbital-nine/pc5/programs.txt", root);
    press(ui, PC5_KEY_SQUARE, &canvas);
    CHECK(file_holds_text(offered_file, first_program), "offered at Play: %s", first_program);
    press(ui, PC5_KEY_SQUARE, &canvas);
    CHECK(!file_holds_text(offered_file, first_program), "not any more");
    press(ui, PC5_KEY_SQUARE, &canvas);
    frames(ui, 0, 0, 10, &canvas);
    save_shot(&canvas, "change-program-offered");
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message"), "changed: %s", pc5_ui_screen(ui));
    {
        Pc5Info info;
        CHECK(!pc5_info_read(root, "orbital-nine", &info) && !strcmp(info.exe, "Orbital Nine.exe"), "the other program: %s",
              info.exe);
        PwWineLibrary *pw = pc5_alloc(sizeof(*pw));
        pw_wine_library_load(pw, root);
        const PwGameProfile *profile = pw_wine_library_find(pw, "orbital-nine");
        CHECK(profile && strstr(profile->app.executable, "\\Orbital Nine.exe"), "its profile starts it");
        pc5_free(pw);
    }
    press(ui, PC5_KEY_ACCEPT, &canvas);
    /* Play with another program offered: which one, first; Back is the library again, and the
     * other one chosen becomes the game's program. */
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "the library: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "play-which"), "which program: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "play-which");
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "Back: the library: %s", pc5_ui_screen(ui));
    {
        Pc5Offered offered[PC5_OFFERED];
        CHECK(pc5_programs_load(root, "orbital-nine", offered, PC5_OFFERED) == 1 && !strcmp(offered[0].exe, first_program),
              "one offered");
        char error[PC5_ERROR] = "";
        CHECK(!pc5_game_use_program(root, "orbital-nine", offered[0].exe, offered[0].bits, offered[0].api, error, sizeof(error)),
              "used: %s", error);
        Pc5Info info;
        CHECK(!pc5_info_read(root, "orbital-nine", &info) && !strcmp(info.exe, first_program), "its program again: %s", info.exe);
        CHECK(!pc5_programs_toggle(root, "orbital-nine", &offered[0]), "and not offered");
    }
    test_controller_screens(ui, &canvas);

    /* A game's menu: Home screen tile, made, then taken away. */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);       /* Play, Controller, Create button, Mouse pointer, Graphics, Sound output, Appearance */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    save_shot(&canvas, "game-menu-appearance");
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* Media settings and backup: Cover, Background, Loading screen, Music, video and backup */
    save_shot(&canvas, "game-menu-media");
    for (int i = 0; i < 3; ++i) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "media-options"), "media settings opens from Appearance: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_LEFT, &canvas);
    {
        Pc5Appearance appearance;
        CHECK(!pc5_appearance_load(root, "orbital-nine", &appearance) && appearance.volume == 25,
              "game music volume persisted: %d", appearance.volume);
    }
    save_shot(&canvas, "media-options");
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "back to Media settings and backup");
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "back to Appearance");

    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);       /* Media settings and backup, Library music, Home screen tile */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message") && pc5_home_find(tiles, "orbital-nine", tile), "tile made: %s %s",
          pc5_ui_screen(ui), tile);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "back to its menu: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message") && !pc5_home_find(tiles, "orbital-nine", tile), "taken away");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);     /* Media settings and backup, on Cover */
    test_picture_screens(ui, &canvas, &console);
    press(ui, PC5_KEY_SQUARE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message"), "phone reception needs the network backend: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "phone unavailable: back to the same media row: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "Triangle: the library from any page: %s", pc5_ui_screen(ui));

    /* Several games in a row: two ticked folders, read, then installed one after the other. */
    pc5_library_load(root, &library);
    int before = library.count;
    press(ui, PC5_KEY_OPTIONS, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Game maintenance */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "sources", &canvas);
    press(ui, PC5_KEY_SQUARE, &canvas);      /* NeonDrift */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_SQUARE, &canvas);      /* Starfall */
    press(ui, PC5_KEY_OPTIONS, &canvas);
    where_console(ui, &canvas);
    until_screen(ui, "queue", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "queue"), "the list to install: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* review the first, take another cover, back */
    CHECK(!strcmp(pc5_ui_screen(ui), "review"), "one reviewed: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_R1, &canvas);
    frames(ui, 0, 0, 5, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "queue"), "back to the list: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_OPTIONS, &canvas);     /* install all */
    until_screen(ui, "message", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message"), "the summary: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pc5_library_load(root, &library);
    CHECK(library.count == before + 2, "two more games: %d then %d", before, library.count);
    pc5_ui_destroy(ui);
    pc5_free(canvas.px);
}

/* Report on GitHub: the link to GitHub's form, filled in, as a QR code; and the crash
 * message's Triangle opens it. */
static void test_report(const char *fonts)
{
    Pc5LogIssue issue;
    char url[PC5_REPORT_URL];
    static Pc5Qr qr;

    memset(&issue, 0, sizeof(issue));
    issue.problem = PC5_LOG_GAME_CRASHED;
    pc5_copy(issue.profile, sizeof(issue.profile), "grim-dawn");
    pc5_copy(issue.detail, sizeof(issue.detail), "wine: Unhandled page fault on read access to 0000000000000000 at `address`");
    pc5_copy(issue.exe, sizeof(issue.exe), "C:\\Games\\Grim Dawn\\x64\\Grim Dawn.exe");
    pc5_copy(issue.firmware, sizeof(issue.firmware), "12.40");
    pc5_copy(issue.file, sizeof(issue.file), "/data/prospero-win/logs/issue-2026-10-25_09-19_grim-dawn.zip");
    CHECK(!strcmp(pc5_report_file(&issue), "issue-2026-10-25_09-19_grim-dawn.zip"), "the zip's name");
    CHECK(!pc5_report_url(&issue, "Grim Dawn", url, sizeof(url)), "the link");
    {
        /* The fields of .github/ISSUE_TEMPLATE/1-game.yml by their ids, in this order. */
        char want[PC5_REPORT_URL];
        snprintf(want, sizeof(want),
                 "https://github.com/bornaradusin/PC5/issues/new?template=1-game.yml"
                 "&title=Grim%%20Dawn%%3A%%20stopped%%20with%%20an%%20error&game=Grim%%20Dawn&program=Grim%%20Dawn.exe"
                 "&pc5=%s&firmware=12.40&problem=Stops%%20with%%20an%%20error"
                 "&saw=stopped%%20with%%20an%%20error%%0A%%60wine%%3A%%20Unhandled%%20page%%20fault"
                 "%%20on%%20read%%20access%%20to%%200000000000000000%%20at%%20%%27address%%27%%60"
                 "%%0ALog%%3A%%20issue-2026-10-25_09-19_grim-dawn.zip",
                 PC5_VERSION);
        CHECK(!strcmp(url, want), "the game's issue form, its title, game, program, PC5, firmware, what goes wrong and what "
              "PC5 saw filled in: %s", url);
        CHECK(!pc5_report_url_settings(&issue, "Grim Dawn", "Graphics API Auto; Controller Xbox", url, sizeof(url)) &&
                  strstr(url, "%0ASettings%3A%20Graphics%20API%20Auto%3B%20Controller%20Xbox"),
              "the game's settings with what PC5 saw: %s", url);
        CHECK(!strchr(url, ' ') && !strchr(url, '\n') && !strstr(url, "body="), "nothing unencoded, and no text of its own");
        Pc5LogIssue own = issue;
        pc5_copy(own.profile, sizeof(own.profile), "launcher");
        own.exe[0] = 0;
        CHECK(!pc5_report_url(&own, NULL, url, sizeof(url)) &&
                  !strncmp(url, "https://github.com/bornaradusin/PC5/issues/new?template=2-pc5.yml&title=PC5%3A%20",
                           strlen("https://github.com/bornaradusin/PC5/issues/new?template=2-pc5.yml&title=PC5%3A%20")) &&
                  !strstr(url, "&game=") && strstr(url, "&firmware=12.40&saw="),
              "PC5's own session: PC5's issue form: %s", url);
        CHECK(!pc5_report_url(&issue, NULL, url, sizeof(url)) && strstr(url, "template=1-game.yml&title=grim-dawn%3A") &&
                  strstr(url, "&game=grim-dawn&"),
              "a game not in the library: its id: %s", url);
    }
    CHECK(pc5_report_url(&issue, "Grim Dawn", url, 200) == -1, "a link that doesn't fit");
    CHECK(!pc5_report_url(&issue, "Grim Dawn", url, sizeof(url)) && !pc5_qr_make(url, &qr) && qr.size >= 21 &&
          (qr.size - 17) % 4 == 0 && qr.size <= 177, "as a QR code: %d modules", qr.size);
    int finder = 1;
    for (int y = 0; y < 7; y++)
        for (int x = 0; x < 7; x++) {
            int ring = x == 0 || y == 0 || x == 6 || y == 6, core = x >= 2 && x <= 4 && y >= 2 && y <= 4;
            finder &= pc5_qr_dark(&qr, x, y) == (ring || core) && pc5_qr_dark(&qr, qr.size - 1 - x, y) == (ring || core) &&
                      pc5_qr_dark(&qr, x, qr.size - 1 - y) == (ring || core);
        }
    CHECK(finder, "its three finder patterns");
    {
        /* tests/test.sh has it read back (zbarimg when there is one) */
        char file[PC5_PATH];
        path(file, sizeof(file), "%s/report-qr.txt", work);
        FILE *out = fopen(file, "w");
        if (out) {
            fprintf(out, "%s\n", url);
            for (int y = 0; y < qr.size; y++) {
                for (int x = 0; x < qr.size; x++) fputc(pc5_qr_dark(&qr, x, y) ? '1' : '0', out);
                fputc('\n', out);
            }
            fclose(out);
        }
    }
    static char big[5000];
    memset(big, 'x', sizeof(big) - 1);
    CHECK(pc5_qr_make(big, &qr) == -1 && !qr.size, "text too long for any code");

    /* The crash message after a game crashed: Triangle shows the code, Back goes back. */
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, NULL, fake_notify, fake_time, 0, NULL, NULL,
                             NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Library library;
    char logs[PC5_PATH], file[PC5_PATH], text[1024], kept[PC5_PATH];
    pc5_library_load(root, &library);
    CHECK(library.count > 0, "a game to crash");
    if (!library.count || !canvas.px) { pc5_free(canvas.px); return; }
    path(logs, sizeof(logs), "%s/logs", root);
    pc5_mkdirs(logs);
    path(file, sizeof(file), "%s/next.txt", logs);
    write_text(file, "2\n");
    snprintf(text, sizeof(text), "PW_REPORT/1 build=abc profile=%s cycle=1 pid=9 time=1792699000\n"
             "REC seq=1 t=1.0 WINE wine: Unhandled page fault on read access to 00000000 at address 00401000 (thread 0024), "
             "starting debugger...\nREC seq=2 t=2.0 PW_WINE64 session_end reason=wine-exit\n", library.games[0].id);
    path(file, sizeof(file), "%s/session-0.log", logs);
    write_text(file, text);
    Pc5UpdateMemory before;
    pc5_update_load(root, &before);
    {
        /* Not linked: Report explains and offers the link; the notice that issues need an account
         * comes as PC5 opens (the first three times). */
        Pc5UpdateMemory memory;
        Pc5Settings set;
        memset(&memory, 0, sizeof(memory));
        pc5_update_save(root, &memory);
        pc5_settings_load(root, &set);
        int notices = set.github_notices;
        Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
        console.notifications = 0;
        Pc5Ui *ui = pc5_ui_create(&config, &platform);
        until_screen(ui, "message", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "the crash told: %s", pc5_ui_screen(ui));
        pc5_settings_load(root, &set);
        CHECK(notices >= PC5_GITHUB_NOTICES ||
              (set.github_notices == notices + 1 && console.notifications == 1 && strstr(console.told, "GitHub account")),
              "the notice: %d %d '%s'", set.github_notices, console.notifications, console.told);
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "reporting"), "Triangle: Report, which needs an account: %s", pc5_ui_screen(ui));
        pc5_ui_draw(ui, &canvas);
        save_shot(&canvas, "report-link");
        press(ui, PC5_KEY_BACK, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "library"), "Back: the library: %s", pc5_ui_screen(ui));
        pc5_ui_destroy(ui);
    }
    {
        /* Linked (offline here): Report checks, the kinds are asked, and with no network it's kept to be
         * sent later, as the player; once a day a game. */
        Pc5GithubToken token = { 0 };
        pc5_copy(token.access, sizeof(token.access), "ghu_test");
        CHECK(!pc5_github_token_save(root, &token) && !pc5_play_account_set(root, "octo-cat"), "linked");
        path(file, sizeof(file), "%s/next.txt", logs);
        write_text(file, "3\n");
        path(file, sizeof(file), "%s/session-0.log", logs);
        write_text(file, text);
        Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
        Pc5Ui *ui = pc5_ui_create(&config, &platform);
        until_screen(ui, "message", &canvas);
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "reporting"), "Triangle: Report: %s", pc5_ui_screen(ui));
        /* the checks (a thread), then the kinds: It crashes or closes; then sending (a thread) */
        for (int i = 0; i < 20000 && !strcmp(pc5_ui_screen(ui), "reporting"); i++) {
            frames(ui, 0, 0, 1, &canvas);
            usleep(1000);
            if (i == 100) save_shot(&canvas, "report-kind");
            if (i >= 150 && i % 50 == 0) press(ui, PC5_KEY_ACCEPT, &canvas);
        }
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "kept until online: %s", pc5_ui_screen(ui));
        {
            char dir[PC5_PATH];
            DIR *d;
            struct dirent *entry;
            int found = 0;
            path(dir, sizeof(dir), "%s/pc5/github-outbox", root);
            if ((d = opendir(dir))) {
                while ((entry = readdir(d))) {
                    Pc5Buf kept_issue = { 0 };
                    char one[PC5_PATH];
                    if (entry->d_name[0] == '.') continue;
                    path(one, sizeof(one), "%s/%s", dir, entry->d_name);
                    if (!pc5_read_file(one, &kept_issue, 1u << 20) && !pc5_buf_terminate(&kept_issue) &&
                        !strncmp((const char *)kept_issue.data, "0\t", 2) &&
                        strstr((const char *)kept_issue.data, "### Log") && strstr((const char *)kept_issue.data, "<!-- pc5-report: ") &&
                        strstr((const char *)kept_issue.data, "Unhandled page fault"))
                        found++;
                    pc5_buf_free(&kept_issue);
                    unlink(one);
                }
                closedir(d);
            }
            CHECK(found == 1, "the issue kept, with its log and mark: %d", found);
        }
        CHECK(!pc5_report_day_ok(root, library.games[0].id, fake_time(NULL, NULL) / 86400) ||
              !pc5_report_day_ok(root, library.games[0].id, (int64_t)time(NULL) / 86400), "once a day");
        pc5_ui_destroy(ui);
        pc5_github_forget(root);
        path(file, sizeof(file), "%s/pc5/github-reported.txt", root);
        unlink(file);
    }
    pc5_update_save(root, &before);
    CHECK(!pc5_logs_newest(root, library.games[0].id, kept, sizeof(kept)) && pc5_ends_with_ci(kept, ".zip"), "kept: %s", kept);
    unlink(kept);
    pc5_free(canvas.px);
}


/* The screen as a PPM in WORK/shots (for a look at the new screens). */
static void save_shot(const Pc5Canvas *c, const char *name)
{
    char file[PC5_PATH];
    path(file, sizeof(file), "%s/shots", work);
    pc5_mkdirs(file);
    path(file, sizeof(file), "%s/shots/%s.ppm", work, name);
    FILE *out = fopen(file, "wb");
    if (!out) return;
    fprintf(out, "P6\n%d %d\n255\n", c->w, c->h);
    for (int y = 0; y < c->h; y++)
        for (int x = 0; x < c->w; x++) {
            uint32_t p = c->px[(size_t)y * (size_t)c->stride + (size_t)x];
            fputc((int)(p >> 16 & 255), out);
            fputc((int)(p >> 8 & 255), out);
            fputc((int)(p & 255), out);
        }
    fclose(out);
}

/* When PC5 opens with a newer release out: it asks; Later leaves it for Settings ›
 * System, whose Update now installs it, shows the progress, and closes PC5. */
static void test_upgrade_screens(const char *fonts)
{
    FakeConsole console = { 0 };
    static FakeNet net;
    Pc5Platform platform = { &console, { &net, fake_get, fake_download, fake_get_authorized, NULL }, fake_clock, fake_play, NULL, fake_notify,
                             fake_time, 0, fake_restart, NULL, NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    char app[PC5_PATH], drive[PC5_PATH], folder[PC5_PATH], file[PC5_PATH], zip[PC5_PATH], digest[65];
    static char json[2048];
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    struct stat st;

    memset(&net, 0, sizeof(net));
    path(app, sizeof(app), "%s/app0", work);
    path(file, sizeof(file), "%s/eboot.bin", app);
    write_text(file, "PC5 SCREENS EBOOT\n");
    path(file, sizeof(file), "%s/sce_sys/param.json", app);
    write_text(file, "{\"titleId\":\"PPSA11018\"}");
    path(drive, sizeof(drive), "%s/screens-drive", work);
    path(folder, sizeof(folder), "%s/homebrew/PPSA11018", drive);
    make_installed(app, folder);
    path(zip, sizeof(zip), "%s/screens-release.zip", work);
    make_release_zip(zip, NULL);
    file_sha256(zip, digest);
    stat(zip, &st);
    release_json(json, sizeof(json), "v99.0.0", (uint64_t)st.st_size, digest);
    net.release = json;
    pc5_copy(net.zip, sizeof(net.zip), zip);
    const char *drives[] = { drive, NULL };
    {
        Pc5UpdateMemory memory;
        Pc5Settings set;
        memset(&memory, 0, sizeof(memory));
        pc5_update_save(root, &memory);
        pc5_settings_load(root, &set);
        set.check_updates = 1;
        pc5_settings_save(root, &set);
    }
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, drives, NULL, NULL, 0, 0, 0, NULL };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    /* GitHub is asked on a thread of its own: the library first, then the offer over it. */
    until_screen(ui, "library", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "the library before GitHub's answer: %s", pc5_ui_screen(ui));
    until_screen(ui, "upgrade-ask", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "upgrade-ask") && !console.notifications, "asked when PC5 opens: %s %d",
          pc5_ui_screen(ui), console.notifications);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "upgrade-ask");
    press(ui, PC5_KEY_RIGHT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_screen(ui, "library", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library") && !net.downloads, "Later: %s", pc5_ui_screen(ui));

    press(ui, PC5_KEY_OPTIONS, &canvas);
    for (int i = 0; i < 4; i++) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* System */
    for (int i = 0; i < 6; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Update now, the seventh row */
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "updates-page");
    net.gate = 1;
    net.gate_bytes = 14000;
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "upgrading"), "Update now: %s", pc5_ui_screen(ui));
    for (int i = 0; i < 20000 && !net.at_gate; i++) usleep(1000);
    for (int i = 0; i < 70; i++) { frames(ui, 0, 0, 1, &canvas); usleep(1000); }
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "upgrading");
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* nothing to choose while it works */
    CHECK(!strcmp(pc5_ui_screen(ui), "upgrading") && !console.restarts, "still updating");
    net.gate = 0;
    /* Done once the new files are in place and the work folder is gone; then Restart PC5. */
    path(zip, sizeof(zip), "%s/pc5-update", drive);
    path(file, sizeof(file), "%s/eboot.bin", folder);
    for (int i = 0; i < 20000 && (pc5_exists(zip) || !file_is(file, "PC5 NEW EBOOT\n")); i++) {
        frames(ui, 0, 0, 1, &canvas);
        usleep(1000);
    }
    CHECK(file_is(file, "PC5 NEW EBOOT\n") && !pc5_exists(zip), "installed from the screens");
    for (int i = 0; i < 100 && !console.restarts; i++) {
        usleep(2000);
        frames(ui, 0, 0, 1, &canvas);
        if (i == 50) {
            pc5_ui_draw(ui, &canvas);
            save_shot(&canvas, "upgraded");
        }
        if (i >= 50) press(ui, PC5_KEY_ACCEPT, &canvas);
    }
    CHECK(console.restarts == 1, "Restart PC5: %d", console.restarts);
    pc5_ui_destroy(ui);
    /* An update finished as PC5 opened: this PC5 is the old one, and restarts into the new one. */
    config.finished = "98.0.0";
    ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "upgrading", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "upgrading"), "finished as it opened: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "upgrade-finished");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(console.restarts == 2, "and it restarts: %d", console.restarts);
    pc5_ui_destroy(ui);
    /* Opened by the player, though it asked a moment ago: it asks again and shows its window,
     * with no console notification saying the same. */
    {
        Pc5UpdateMemory memory;
        memset(&memory, 0, sizeof(memory));
        memory.checked = 1792700000;
        pc5_update_save(root, &memory);
    }
    path(folder, sizeof(folder), "%s/homebrew/PPSA11018", drive);
    make_installed(app, folder);
    config.finished = NULL;
    config.opened = 1;
    console.notifications = 0;
    ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "upgrade-ask", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "upgrade-ask") && console.notifications == 0,
          "opened: asked again, the window only: %s %d '%s'", pc5_ui_screen(ui), console.notifications, console.told);
    pc5_ui_destroy(ui);
    /* Back after a game (not opened), within the hour: not asked again. */
    config.opened = 0;
    console.notifications = 0;
    ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library") && !console.notifications, "after a game: not asked within the hour: %s",
          pc5_ui_screen(ui));
    pc5_ui_destroy(ui);
    pc5_free(canvas.px);
}

/* ---- the file manager's core (pc5_files.c) ---------------------------------------------------- */

static int read_is(const char *file, const char *text)
{
    Pc5Buf buf = {0};
    int same = !pc5_read_file(file, &buf, 1 << 20) && buf.len == strlen(text) && !memcmp(buf.data, text, buf.len);
    pc5_buf_free(&buf);
    return same;
}

static int files_run(Pc5FilesOp op, const char *const *sources, int count, const char *dest, Pc5FilesConflict conflict,
                     Pc5FilesJob *job)
{
    int rc = pc5_files_begin(job, op, sources, count, dest, conflict), steps = 0;
    if (!rc) {
        while (pc5_files_step(job, 1) && steps < 100000) steps++;
        /* once a step says there is no more, it says how it ended (never still working) */
        CHECK(job->state != PC5_FILES_WORKING, "a %d job ended, not still working", (int)op);
    }
    return rc;
}

static void test_files(void)
{
    char base[PC5_PATH], a[PC5_PATH], b[PC5_PATH], file[PC5_PATH], why[PC5_ERROR], name[PC5_FILES_NAME];
    Pc5FileList list;
    Pc5FilesJob job;

    path(base, sizeof(base), "%s/files", work);
    path(a, sizeof(a), "%s/a", base);
    path(b, sizeof(b), "%s/b", base);
    path(file, sizeof(file), "rm -rf '%s'", base);
    run(file);
    path(file, sizeof(file), "%s/Game.exe", a); write_text(file, "program");
    path(file, sizeof(file), "%s/data/level1.pak", a); write_text(file, "one");
    path(file, sizeof(file), "%s/data/deep/x.txt", a); write_text(file, "x");
    path(file, sizeof(file), "%s/readme.txt", a); write_text(file, "hello");
    path(file, sizeof(file), "%s/Zeta", a); pc5_mkdirs(file);
    pc5_mkdirs(b);

    /* listing: folders first, by name with case aside */
    CHECK(!pc5_files_list(a, &list) && list.count == 4, "a's four items listed (%d)", list.count);
    if (list.count == 4) {
        CHECK(list.items[0].dir && !strcmp(list.items[0].name, "data") && list.items[1].dir && !strcmp(list.items[1].name, "Zeta"),
              "folders first, case aside: %s %s", list.items[0].name, list.items[1].name);
        CHECK(!strcmp(list.items[2].name, "Game.exe") && list.items[2].size == 7 && !strcmp(list.items[3].name, "readme.txt"),
              "then files with their sizes");
    }
    pc5_files_list_free(&list);
    path(file, sizeof(file), "%s/none", base);
    CHECK(pc5_files_list(file, &list) == -1 && list.error == ENOENT && !list.count, "a folder that isn't there says why");
    pc5_files_list_free(&list);

    /* places and names */
    CHECK(pc5_files_within("/data", "/data") && pc5_files_within("/data", "/data/a/b") && pc5_files_within("/data/", "/data/x"),
          "inside /data");
    CHECK(!pc5_files_within("/data", "/data2") && !pc5_files_within("/data", "/mnt/usb0") && !pc5_files_within("/data", "/data/../etc") &&
          !pc5_files_within("/data", "/data/./x"), "not inside /data");
    CHECK(pc5_files_within("/", "/system") && !pc5_files_within("/", "/a/../b"), "everything is inside /, but dot parts");
    CHECK(!pc5_files_name_ok("Saves 2", why, sizeof(why)) && !pc5_files_name_ok(".hidden", why, sizeof(why)), "good names");
    CHECK(pc5_files_name_ok("", why, sizeof(why)) && pc5_files_name_ok("..", why, sizeof(why)) && pc5_files_name_ok("a/b", why, sizeof(why)) &&
          pc5_files_name_ok("a:b", why, sizeof(why)) && pc5_files_name_ok("end.", why, sizeof(why)) && pc5_files_name_ok("end ", why, sizeof(why)) &&
          pc5_files_name_ok("tab\there", why, sizeof(why)), "bad names refused");
    pc5_files_name_ok("a?b", why, sizeof(why));
    CHECK(strstr(why, "?") != NULL, "the reason names the character: %s", why);
    {
        char longer[300];
        memset(longer, 'n', 299); longer[299] = 0;
        CHECK(pc5_files_name_ok(longer, why, sizeof(why)) && strstr(why, "255"), "a name over 255 bytes refused");
    }
    CHECK(!pc5_files_free_name(a, "new.txt", name, sizeof(name)) && !strcmp(name, "new.txt"), "a free name stays");
    CHECK(!pc5_files_free_name(a, "readme.txt", name, sizeof(name)) && !strcmp(name, "readme (2).txt"), "a taken name gets (2): %s", name);
    path(file, sizeof(file), "%s/readme (2).txt", a); write_text(file, "");
    CHECK(!pc5_files_free_name(a, "readme.txt", name, sizeof(name)) && !strcmp(name, "readme (3).txt"), "then (3): %s", name);
    unlink(file);
    CHECK(!pc5_files_free_name(a, "data", name, sizeof(name)) && !strcmp(name, "data (2)"), "a folder gets (2): %s", name);

    /* copy a folder and a file into b */
    {
        char data[PC5_PATH], readme[PC5_PATH];
        path(data, sizeof(data), "%s/data", a);
        path(readme, sizeof(readme), "%s/readme.txt", a);
        const char *sources[] = { data, readme };
        CHECK(pc5_files_conflicts(sources, 2, b, 1) == 0, "nothing in b yet");
        CHECK(!files_run(PC5_FILES_COPY, sources, 2, b, PC5_FILES_REPLACE, &job) && job.state == PC5_FILES_DONE, "copied: %s", job.error);
        CHECK(job.total_bytes == 9 && job.done_bytes == 9 && job.done_items == job.total_items && job.total_items == 5,
              "progress counted (%llu/%llu bytes, %u/%u items)", (unsigned long long)job.done_bytes,
              (unsigned long long)job.total_bytes, job.done_items, job.total_items);
        pc5_files_end(&job);
        path(file, sizeof(file), "%s/data/deep/x.txt", b);
        CHECK(read_is(file, "x"), "the deep file came");
        path(file, sizeof(file), "%s/readme.txt", b);
        CHECK(read_is(file, "hello"), "the file came");
        CHECK(read_is(readme, "hello") && pc5_is_dir(data), "the sources stay");
        path(file, sizeof(file), "%s/readme.txt.pc5part", b);
        CHECK(!pc5_exists(file), "no .pc5part left");
        CHECK(pc5_files_conflicts(sources, 2, b, 1) == 2, "both names are in b now");
        CHECK(pc5_files_conflicts(sources, 2, a, 1) == 2 && pc5_files_conflicts(sources, 2, a, 0) == 0,
              "in their own folder: names taken for a copy, nothing for a move");

        /* Skip: nothing changes */
        path(file, sizeof(file), "%s/readme.txt", b); write_text(file, "mine");
        CHECK(!files_run(PC5_FILES_COPY, sources, 2, b, PC5_FILES_SKIP, &job) && job.state == PC5_FILES_DONE && job.skipped == 2,
              "skipped both (%u)", job.skipped);
        pc5_files_end(&job);
        CHECK(read_is(file, "mine"), "Skip left b's file");

        /* Replace: the file overwritten, the folder merged */
        path(file, sizeof(file), "%s/data/only-in-b.txt", b); write_text(file, "b");
        CHECK(!files_run(PC5_FILES_COPY, sources, 2, b, PC5_FILES_REPLACE, &job) && job.state == PC5_FILES_DONE, "replaced: %s", job.error);
        pc5_files_end(&job);
        CHECK(read_is(file, "b"), "Replace merges: b's own file stays");
        path(file, sizeof(file), "%s/readme.txt", b);
        CHECK(read_is(file, "hello"), "Replace overwrote the file");

        /* Keep both */
        CHECK(!files_run(PC5_FILES_COPY, sources, 2, b, PC5_FILES_KEEP_BOTH, &job) && job.state == PC5_FILES_DONE, "kept both: %s", job.error);
        pc5_files_end(&job);
        path(file, sizeof(file), "%s/readme (2).txt", b);
        CHECK(read_is(file, "hello"), "the copy is readme (2).txt");
        path(file, sizeof(file), "%s/data (2)/level1.pak", b);
        CHECK(read_is(file, "one"), "the folder copy is data (2)");

        /* a copy pasted where it is: Keep both makes a copy beside it, the others do nothing */
        CHECK(!files_run(PC5_FILES_COPY, &sources[1], 1, a, PC5_FILES_REPLACE, &job) && job.skipped == 1, "pasted on itself: nothing");
        pc5_files_end(&job);
        CHECK(read_is(readme, "hello"), "and the file is whole");
        CHECK(!files_run(PC5_FILES_COPY, &sources[1], 1, a, PC5_FILES_KEEP_BOTH, &job) && job.state == PC5_FILES_DONE, "duplicated");
        pc5_files_end(&job);
        path(file, sizeof(file), "%s/readme (2).txt", a);
        CHECK(read_is(file, "hello"), "the duplicate is readme (2).txt");
        unlink(file);

        /* a file and a folder in each other's place, under Replace */
        path(file, sizeof(file), "rm -rf '%s/data' '%s/readme.txt' && mkdir '%s/readme.txt' && printf f > '%s/data'", b, b, b, b);
        run(file);
        CHECK(!files_run(PC5_FILES_COPY, sources, 2, b, PC5_FILES_REPLACE, &job) && job.state == PC5_FILES_DONE, "kinds swapped: %s", job.error);
        pc5_files_end(&job);
        path(file, sizeof(file), "%s/data/level1.pak", b);
        CHECK(read_is(file, "one"), "a file where a folder goes is replaced by the folder");
        path(file, sizeof(file), "%s/readme.txt", b);
        CHECK(read_is(file, "hello"), "a folder where a file goes is replaced by the file");

        /* a folder into itself */
        char inner[PC5_PATH];
        path(inner, sizeof(inner), "%s/data/deep", a);
        CHECK(files_run(PC5_FILES_COPY, sources, 1, inner, PC5_FILES_REPLACE, &job) == -1 && job.state == PC5_FILES_FAILED &&
              strstr(job.error, "itself"), "a folder into itself refused: %s", job.error);
        pc5_files_end(&job);
        CHECK(files_run(PC5_FILES_MOVE, sources, 1, data, PC5_FILES_REPLACE, &job) == -1, "or moved into itself");
        pc5_files_end(&job);
        path(file, sizeof(file), "%s/gone", base);
        CHECK(files_run(PC5_FILES_COPY, sources, 1, file, PC5_FILES_REPLACE, &job) == -1 && strstr(job.error, "isn't there"),
              "pasting into a folder that's gone: %s", job.error);
        pc5_files_end(&job);
    }

    /* move within the drive: a rename; then a move that merges a folder */
    {
        char from[PC5_PATH], to[PC5_PATH];
        path(from, sizeof(from), "%s/data (2)", b);
        const char *sources[] = { from };
        CHECK(!files_run(PC5_FILES_MOVE, sources, 1, a, PC5_FILES_REPLACE, &job) && job.state == PC5_FILES_DONE, "moved: %s", job.error);
        CHECK(job.total_items == 1, "a move on one drive is one rename (%u)", job.total_items);
        pc5_files_end(&job);
        path(to, sizeof(to), "%s/data (2)/deep/x.txt", a);
        CHECK(read_is(to, "x") && !pc5_exists(from), "it is in a and not in b");
        /* cut and pasted in the same folder: nothing */
        path(from, sizeof(from), "%s/data (2)", a);
        CHECK(!files_run(PC5_FILES_MOVE, sources, 1, a, PC5_FILES_KEEP_BOTH, &job) && job.skipped == 1 && pc5_is_dir(from),
              "cut and pasted where it is: nothing");
        pc5_files_end(&job);
        /* merging into b/data: its own file stays, the source goes */
        path(to, sizeof(to), "%s/data/only-in-a.txt", a);
        write_text(to, "a");
        path(from, sizeof(from), "%s/data", a);
        CHECK(!files_run(PC5_FILES_MOVE, sources, 1, b, PC5_FILES_REPLACE, &job) && job.state == PC5_FILES_DONE, "merged: %s", job.error);
        pc5_files_end(&job);
        path(to, sizeof(to), "%s/data/only-in-a.txt", b);
        CHECK(read_is(to, "a") && !pc5_exists(from), "a merged move moves the files and deletes the source");
        path(to, sizeof(to), "%s/data/level1.pak", b);
        CHECK(read_is(to, "one"), "and keeps the rest");
    }

    /* stop: the file being copied goes, a move deletes none of its sources */
    {
        char big[PC5_PATH], dest[PC5_PATH];
        path(big, sizeof(big), "%s/big.bin", a);
        path(dest, sizeof(dest), "%s/stop", base);
        pc5_mkdirs(dest);
        {
            uint8_t *bytes = pc5_alloc(64u << 20);
            pc5_write_file(big, bytes, 64u << 20);
            pc5_free(bytes);
        }
        const char *sources[] = { big };
        /* across drives is planned as copy then delete; on one drive the test uses Copy to see a stop part way */
        CHECK(!pc5_files_begin(&job, PC5_FILES_COPY, sources, 1, dest, PC5_FILES_REPLACE), "began");
        pc5_files_step(&job, 0);   /* at least one chunk */
        pc5_files_stop(&job);
        pc5_files_step(&job, 5);
        CHECK(job.state == PC5_FILES_STOPPED, "stopped (%d)", job.state);
        pc5_files_end(&job);
        path(file, sizeof(file), "%s/big.bin", dest);
        CHECK(!pc5_exists(file), "no half file under its name");
        path(file, sizeof(file), "%s/big.bin.pc5part", dest);
        CHECK(!pc5_exists(file), "and no .pc5part");
        CHECK(pc5_exists(big), "the source stays");
    }

    /* delete */
    {
        char one[PC5_PATH], two[PC5_PATH];
        path(one, sizeof(one), "%s/data", b);
        path(two, sizeof(two), "%s/readme.txt", b);
        const char *sources[] = { one, two };
        CHECK(!files_run(PC5_FILES_DELETE, sources, 2, NULL, PC5_FILES_REPLACE, &job) && job.state == PC5_FILES_DONE, "deleted: %s", job.error);
        pc5_files_end(&job);
        CHECK(!pc5_exists(one) && !pc5_exists(two), "both gone");
        path(file, sizeof(file), "%s/readme (2).txt", b);
        CHECK(read_is(file, "hello"), "and nothing else");
    }

    /* A step that runs out of time just as the last item is done still says Done: on the console a
     * folder on a USB drive is deleted slowly enough for that ("Not everything was deleted" with
     * nothing left). Each folder here takes a few milliseconds, the steps one. */
    {
        int ended = 1;
        for (int round = 0; round < 40; round++) {
            char folder[PC5_PATH], one[PC5_PATH];
            path(folder, sizeof(folder), "%s/slow-%d", base, round);
            for (int i = 0; i < 150; i++) {
                path(one, sizeof(one), "%s/f%03d.txt", folder, i);
                write_text(one, "x");
            }
            const char *sources[] = { folder };
            int steps = 0;
            if (pc5_files_begin(&job, PC5_FILES_DELETE, sources, 1, NULL, PC5_FILES_REPLACE)) ended = 0;
            while (pc5_files_step(&job, 1) && steps < 100000) steps++;
            ended &= job.state == PC5_FILES_DONE && !pc5_exists(folder);
            pc5_files_end(&job);
        }
        CHECK(ended, "every slow delete ended Done");
    }

    /* too little room is said before anything is copied */
    {
        char big[PC5_PATH];
        uint64_t room = 0;
        path(big, sizeof(big), "%s/big.bin", a);
        const char *sources[] = { big };
        if (!pc5_free_bytes(b, &room)) {
            Pc5FilesJob plan;
            pc5_files_begin(&plan, PC5_FILES_COPY, sources, 1, b, PC5_FILES_REPLACE);
            CHECK(plan.state == PC5_FILES_WORKING && plan.total_bytes == (64u << 20), "planned 64 MB");
            pc5_files_end(&plan);
        }
    }
}

/* A text file for Edit (pc5_textdoc.c): its lines, and written back as it was found. */
static int textdoc_is(const Pc5TextDoc *doc, const void *want, size_t size)
{
    Pc5Buf out = { 0 };
    char why[PC5_ERROR];
    int same = !pc5_textdoc_encode(doc, &out, why, sizeof(why)) && out.len == size && (!size || !memcmp(out.data, want, size));
    pc5_buf_free(&out);
    return same;
}

static void test_textdoc(void)
{
    Pc5TextDoc d;
    char why[PC5_ERROR], line[64];
    CHECK(!pc5_textdoc_parse(&d, (const uint8_t *)"a=1\r\nb=2\r\n", 10, why, sizeof(why)) && d.count == 2 && d.crlf &&
          d.final_newline && d.encoding == PC5_TEXT_UTF8 && !d.bom, "an .ini with \\r\\n: two lines");
    CHECK(!pc5_textdoc_copy_line(&d, 1, line, sizeof(line)) && !strcmp(line, "b=2"), "its second line: %s", line);
    CHECK(!pc5_textdoc_set(&d, 0, "a=5") && !pc5_textdoc_insert(&d, 2, "c=3") && textdoc_is(&d, "a=5\r\nb=2\r\nc=3\r\n", 15) &&
          d.changed, "changed and added: written with its \\r\\n");
    CHECK(!pc5_textdoc_delete(&d, 1) && !pc5_textdoc_insert(&d, 0, "[s]") && textdoc_is(&d, "[s]\r\na=5\r\nc=3\r\n", 15),
          "a line deleted, one put first");
    CHECK(!pc5_textdoc_delete(&d, 2) && !pc5_textdoc_delete(&d, 1) && !pc5_textdoc_delete(&d, 0) && !d.count &&
          textdoc_is(&d, "", 0), "every line deleted: an empty file");
    CHECK(!pc5_textdoc_insert(&d, 0, "x") && !pc5_textdoc_set(&d, 0, "y\nz") && d.count == 2 && textdoc_is(&d, "y\r\nz\r\n", 6),
          "a line typed with a line end in it is two");
    pc5_textdoc_free(&d);
    CHECK(!pc5_textdoc_parse(&d, (const uint8_t *)"one\ntwo", 7, why, sizeof(why)) && d.count == 2 && !d.crlf && !d.final_newline &&
          textdoc_is(&d, "one\ntwo", 7), "\\n and no line end after the last: kept so");
    Pc5Buf joined = { 0 };
    CHECK(!pc5_textdoc_replace(&d, "a\r\nb\r\n", 6) && d.final_newline && textdoc_is(&d, "a\nb\n", 4) &&
          !pc5_textdoc_join(&d, &joined) && !strcmp((const char *)joined.data, "a\nb\n"), "all of it from a browser's box");
    pc5_buf_free(&joined);
    pc5_textdoc_free(&d);
    CHECK(!pc5_textdoc_parse(&d, (const uint8_t *)"\xef\xbb\xbfh\xc3\xa9", 6, why, sizeof(why)) && d.bom &&
          textdoc_is(&d, "\xef\xbb\xbfh\xc3\xa9", 6), "UTF-8's mark kept");
    pc5_textdoc_free(&d);
    static const uint8_t u16[] = { 0xff, 0xfe, 'A', 0, '=', 0, 0xe9, 0, '\r', 0, '\n', 0, 0x3d, 0xd8, 0x00, 0xde };
    CHECK(!pc5_textdoc_parse(&d, u16, sizeof(u16), why, sizeof(why)) && d.encoding == PC5_TEXT_UTF16LE && d.count == 2 &&
          !pc5_textdoc_copy_line(&d, 0, line, sizeof(line)) && !strcmp(line, "A=\xc3\xa9") && textdoc_is(&d, u16, sizeof(u16)),
          "UTF-16 with its mark, a character past U+FFFF: as it was");
    pc5_textdoc_free(&d);
    static const uint8_t bare[] = { '[', 0, 'x', 0, ']', 0, '\n', 0, 'a', 0, '=', 0, '1', 0, '\n', 0 };
    CHECK(!pc5_textdoc_parse(&d, bare, sizeof(bare), why, sizeof(why)) && d.encoding == PC5_TEXT_UTF16LE && !d.bom &&
          d.count == 2 && textdoc_is(&d, bare, sizeof(bare)), "UTF-16 without its mark");
    pc5_textdoc_free(&d);
    CHECK(!pc5_textdoc_parse(&d, (const uint8_t *)"caf\xe9\n", 5, why, sizeof(why)) && d.encoding == PC5_TEXT_LATIN1 &&
          !pc5_textdoc_copy_line(&d, 0, line, sizeof(line)) && !strcmp(line, "caf\xc3\xa9") && textdoc_is(&d, "caf\xe9\n", 5),
          "not UTF-8: a byte a letter, written back so");
    Pc5Buf out = { 0 };
    CHECK(!pc5_textdoc_set(&d, 0, "\xe2\x82\xac") && pc5_textdoc_encode(&d, &out, why, sizeof(why)) && strstr(why, "\xe2\x82\xac"),
          "a letter it can't hold: said which");
    pc5_buf_free(&out);
    pc5_textdoc_free(&d);
    CHECK(pc5_textdoc_parse(&d, (const uint8_t *)"MZ\x90\0\3\0\0\0", 8, why, sizeof(why)) &&
          pc5_textdoc_parse(&d, (const uint8_t *)"\xfe\xff\0a", 4, why, sizeof(why)), "a program and UTF-16 big-endian: not opened");
    CHECK(!pc5_textdoc_parse(&d, (const uint8_t *)"a\n", 2, why, sizeof(why)) && pc5_textdoc_set(&d, 0, "\xff") &&
          pc5_textdoc_replace(&d, "a\0b", 3), "text that isn't UTF-8 isn't taken");
    CHECK(!pc5_textdoc_set(&d, 0, "0123456789\xc3\xa9") && pc5_textdoc_copy_line(&d, 0, line, 12) && !strcmp(line, "0123456789"),
          "a line cut to fit, never inside a letter");
    pc5_textdoc_free(&d);
}

/* The file manager's screens: Settings › File manager's places, a folder, ticking, Copy and
 * Paste (with a name taken: Keep both), Rename, New folder, Delete, Cut and Paste, a read-only
 * place, Stop; and a game's own folder from its menu. */
static void files_wait(Pc5Ui *ui, Pc5Canvas *canvas)
{
    frames(ui, 0, 0, 30, canvas);   /* past the dialogs' early-press guard */
}

static void until_not(Pc5Ui *ui, const char *name, Pc5Canvas *canvas)
{
    for (int i = 0; i < 20000 && !strcmp(pc5_ui_screen(ui), name); i++) frames(ui, 0, 0, 1, canvas);
}

static void test_files_screens(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, fake_log, fake_notify, fake_time, 0, NULL,
                             NULL, fake_keyboard_open_text, fake_keyboard_state_text, fake_keyboard_close_text, NULL, NULL };
    const char *roots[] = { usb, NULL };
    char usb0[PC5_PATH], ext0[PC5_PATH], file[PC5_PATH];
    path(usb0, sizeof(usb0), "%s/fm/usb0", work);
    path(ext0, sizeof(ext0), "%s/fm/ext0", work);
    path(file, sizeof(file), "rm -rf '%s/fm'", work);
    run(file);
    path(file, sizeof(file), "%s/Mods/a.txt", usb0); write_text(file, "mod");
    path(file, sizeof(file), "%s/readme.txt", usb0); write_text(file, "hello");
    pc5_mkdirs(ext0);
    const char *drives[] = { usb0, ext0, NULL };
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, drives, NULL, NULL, 0, 0, 0, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    {
        /* asked a minute ago: no update question as it opens */
        Pc5UpdateMemory memory;
        memset(&memory, 0, sizeof(memory));
        memory.checked = fake_time(NULL, NULL) - 60;
        memory.last.state = PC5_UPDATE_CURRENT;
        pc5_update_save(root, &memory);
    }
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    for (int i = 0; i < 5 && strcmp(pc5_ui_screen(ui), "library"); i++) { press(ui, PC5_KEY_ACCEPT, &canvas); until_screen(ui, "library", &canvas); }
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "the library: %s", pc5_ui_screen(ui));

    press(ui, PC5_KEY_OPTIONS, &canvas);
    for (int i = 0; i < 3; i++) press(ui, PC5_KEY_DOWN, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "settings-file-manager");
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* File manager, between Overlay and System */
    CHECK(!strcmp(pc5_ui_screen(ui), "files"), "Settings › File manager: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-places");
    CHECK(!cuts_after(ui, 0, &canvas), "the places: no text cut short");

    /* USB drive 1: Mods and readme.txt, both ticked and copied */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_SQUARE, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_SQUARE, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-folder");
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files-menu"), "Triangle: what can be done: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-menu");
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Copy */
    CHECK(!strcmp(pc5_ui_screen(ui), "files"), "copied: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);        /* the places */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Extended storage 1, empty */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Paste, its first row */
    until_not(ui, "files-working", &canvas);
    path(file, sizeof(file), "%s/Mods/a.txt", ext0);
    CHECK(!strcmp(pc5_ui_screen(ui), "files") && read_is(file, "mod"), "pasted: %s", pc5_ui_screen(ui));
    path(file, sizeof(file), "%s/readme.txt", ext0);
    CHECK(read_is(file, "hello"), "both");

    /* Paste again: the names are taken; Keep both */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 2; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Copy, Cut, Paste */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files-conflict"), "the names are taken: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-conflict");
    press(ui, PC5_KEY_RIGHT, &canvas);       /* Keep both */
    files_wait(ui, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_not(ui, "files-working", &canvas);
    path(file, sizeof(file), "%s/readme (2).txt", ext0);
    CHECK(read_is(file, "hello"), "Keep both: readme (2).txt");
    path(file, sizeof(file), "%s/Mods (2)/a.txt", ext0);
    CHECK(read_is(file, "mod"), "and Mods (2)");

    /* Rename readme.txt, the last row (Mods, Mods (2), readme (2).txt, readme.txt) */
    for (int i = 0; i < 6; i++) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 3; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Copy, Cut, Paste, Rename */
    console.typed = "notes.txt";
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    path(file, sizeof(file), "%s/notes.txt", ext0);
    CHECK(!strcmp(console.keyboard_title, "Rename") && !strcmp(console.keyboard_start, "readme.txt") && read_is(file, "hello"),
          "renamed: %s %s", console.keyboard_title, console.keyboard_start);
    path(file, sizeof(file), "%s/readme.txt", ext0);
    CHECK(!pc5_exists(file) && !strcmp(pc5_ui_screen(ui), "files"), "the old name is gone: %s", pc5_ui_screen(ui));

    /* Edit notes.txt ("hello", chosen after Rename): ✕ opens it, ✕ changes its line, △ Add a
     * line below; Back asks, Save writes it as it was (no line end after the last) */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files-edit"), "a text file opens to be changed: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-edit");
    console.typed = "hello there";
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    CHECK(!strcmp(console.keyboard_title, "Line 1") && !strcmp(console.keyboard_start, "hello") &&
          !strcmp(pc5_ui_screen(ui), "files-edit"), "its line in the keyboard: %s %s", console.keyboard_title, console.keyboard_start);
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files-edit-menu"), "Triangle: Add a line, Delete line, Save: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-edit-menu");
    console.typed = "second";
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Add a line below */
    frames(ui, 0, 0, 3, &canvas);
    CHECK(!strcmp(console.keyboard_title, "New line"), "a new line typed: %s", console.keyboard_title);
    path(file, sizeof(file), "%s/notes.txt", ext0);
    CHECK(read_is(file, "hello"), "nothing written before Save");
    press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files-edit-leave"), "Back with changes asks: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-edit-leave");
    press(ui, PC5_KEY_RIGHT, &canvas);       /* Save */
    files_wait(ui, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files") && read_is(file, "hello there\nsecond"), "saved: %s", pc5_ui_screen(ui));
    console.typed = NULL;

    /* New folder, then a name exFAT refuses */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 4; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* ... Rename, New folder */
    console.typed = "Saves";
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    path(file, sizeof(file), "%s/Saves", ext0);
    CHECK(!strcmp(console.keyboard_title, "New folder") && pc5_is_dir(file), "a new folder: %s", console.keyboard_title);
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 4; i++) press(ui, PC5_KEY_DOWN, &canvas);
    console.typed = "a:b";
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message"), "a name with ':' refused: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files"), "back to the folder: %s", pc5_ui_screen(ui));
    console.typed = NULL;

    /* Delete Mods (2): Cancel first, then Delete (Mods, Mods (2), Saves, notes.txt, readme (2).txt) */
    for (int i = 0; i < 10; i++) press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 5; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* ... New folder, Delete */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "files-delete"), "Delete asks: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-delete");
    files_wait(ui, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Cancel */
    path(file, sizeof(file), "%s/Mods (2)", ext0);
    CHECK(!strcmp(pc5_ui_screen(ui), "files") && pc5_is_dir(file), "Cancel keeps it");
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 5; i++) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_RIGHT, &canvas);
    files_wait(ui, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_not(ui, "files-working", &canvas);
    CHECK(!pc5_exists(file) && !strcmp(pc5_ui_screen(ui), "files"), "deleted: %s", pc5_ui_screen(ui));

    /* Cut notes.txt (Mods, Saves, notes.txt, readme (2).txt) and paste it on USB drive 1 */
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);        /* Cut */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* USB drive 1 */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);        /* Copy, Cut, Paste */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    until_not(ui, "files-working", &canvas);
    path(file, sizeof(file), "%s/notes.txt", usb0);
    CHECK(read_is(file, "hello there\nsecond"), "moved here");
    path(file, sizeof(file), "%s/notes.txt", ext0);
    CHECK(!pc5_exists(file), "and gone from there");

    /* Stop, part way through a big copy: nothing half copied is left */
    {
        char big[PC5_PATH];
        path(big, sizeof(big), "%s/big.bin", usb0);
        uint8_t *bytes = pc5_alloc(256u << 20);
        if (bytes) pc5_write_file(big, bytes, 256u << 20);
        pc5_free(bytes);
        press(ui, PC5_KEY_BACK, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);  /* USB drive 1 again: big.bin is the first file */
        for (int i = 0; i < 10; i++) press(ui, PC5_KEY_UP, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);    /* Mods, big.bin */
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);  /* Copy */
        press(ui, PC5_KEY_BACK, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);  /* Extended storage 1 */
        press(ui, PC5_KEY_TRIANGLE, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_DOWN, &canvas);    /* Copy, Cut, Paste */
        frames(ui, 0, PC5_KEY_ACCEPT, 1, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "files-working"), "copying: %s", pc5_ui_screen(ui));
        frames(ui, 0, 0, 2, &canvas);
        pc5_ui_draw(ui, &canvas);
        save_shot(&canvas, "files-working");
        frames(ui, 0, PC5_KEY_BACK, 1, &canvas);
        until_not(ui, "files-working", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "Stopped: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        path(file, sizeof(file), "%s/big.bin", ext0);
        CHECK(!pc5_exists(file), "no half file");
        path(file, sizeof(file), "%s/big.bin.pc5part", ext0);
        CHECK(!pc5_exists(file), "and no .pc5part");
        unlink(big);
    }

    /* The whole console is read-only: Triangle has Copy and Tick all only */
    press(ui, PC5_KEY_BACK, &canvas);
    for (int i = 0; i < 10; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Whole console, the last */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "files-read-only");
    int cuts = files_cut_lines;
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* the second row: Tick all */
    CHECK(!strcmp(pc5_ui_screen(ui), "files") && files_cut_lines == cuts && cuts == 1,
          "read-only: the second row is Tick all, not Cut: %s %d %d", pc5_ui_screen(ui), cuts, files_cut_lines);
    for (int i = 0; i < 2; i++) press(ui, PC5_KEY_BACK, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "Back to Settings: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_BACK, &canvas);

    /* A game's own folder, from its menu: Manage › Game files; Back from its top leaves it */
    {
        Pc5Library library;
        int g = -1;
        pc5_library_load(root, &library);
        for (int i = 0; i < library.count && g < 0; i++)
            if (library.games[i].pc5) g = i;
        CHECK(g >= 0, "a game PC5 installed");
        if (g >= 0) {
            char folder[PC5_PATH];
            pc5_game_folder(root, library.games[g].id, folder, sizeof(folder));
            path(file, sizeof(file), "%s/mod.ini", folder);
            write_text(file, "x");
            for (int i = 0; i < 10; i++) press(ui, PC5_KEY_LEFT, &canvas);
            for (int i = 0; i < g; i++) press(ui, PC5_KEY_RIGHT, &canvas);
            press(ui, PC5_KEY_TRIANGLE, &canvas);
            for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Manage, the last row */
            press(ui, PC5_KEY_ACCEPT, &canvas);
            press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_DOWN, &canvas);    /* Game files, after Change program, Direct system calls and Read data files */
            press(ui, PC5_KEY_ACCEPT, &canvas);
            CHECK(!strcmp(pc5_ui_screen(ui), "files"), "Game files: %s", pc5_ui_screen(ui));
            pc5_ui_draw(ui, &canvas);
            save_shot(&canvas, "files-game");
            /* delete mod.ini: it is in the list */
            for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_BACK, &canvas);
            CHECK(!strcmp(pc5_ui_screen(ui), "game-menu"), "Back from its folder: its menu: %s", pc5_ui_screen(ui));
            unlink(file);
        }
    }
    pc5_ui_destroy(ui);
    pc5_free(canvas.px);
}

/* PC5's INSTALL folder as PC5 opens: asked about, listed as the INSTALL folder's, moved in. */
/* The FTP server's paths never leave its folder; its listing lines are as ls writes them. */
static void test_ftp_paths(void)
{
    char out[PC5_PATH], line[256];
    struct stat st;

    CHECK(!pc5_ftp_path("/", "Neon Drift/data", out, sizeof(out)) && !strcmp(out, "/Neon Drift/data"), "%s", out);
    CHECK(!pc5_ftp_path("/a/b", "../c", out, sizeof(out)) && !strcmp(out, "/a/c"), "%s", out);
    CHECK(!pc5_ftp_path("/a", "../../../x", out, sizeof(out)) && !strcmp(out, "/x"), "never above the top: %s", out);
    CHECK(!pc5_ftp_path("/a", "/", out, sizeof(out)) && !strcmp(out, "/"), "%s", out);
    CHECK(!pc5_ftp_path("/a", "./b//c/.", out, sizeof(out)) && !strcmp(out, "/a/b/c"), "%s", out);
    CHECK(pc5_ftp_path("/", "abcdefgh", out, 6), "too long");
    memset(&st, 0, sizeof(st));
    st.st_mode = S_IFREG | 0644;
    st.st_size = 1234;
    st.st_mtime = 1761818400;   /* 2025-10-30 10:00 UTC */
    pc5_ftp_list_line("game.exe", &st, 1761818400 + 3600, line, sizeof(line));
    CHECK(!strcmp(line, "-rw-r--r-- 1 pc5 pc5 1234 Oct 30 10:00 game.exe\r\n"), "recent: %s", line);
    st.st_mode = S_IFDIR | 0755;
    st.st_mtime = 951782400;    /* 2000-02-29 */
    pc5_ftp_list_line("old", &st, 1761818400, line, sizeof(line));
    CHECK(!strcmp(line, "drwxr-xr-x 1 pc5 pc5 4096 Feb 29  2000 old\r\n"), "older: %s", line);
}

static void test_install_folder_screens(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, fake_log, fake_notify, fake_time, 0, NULL,
                             NULL, fake_keyboard_open_text, fake_keyboard_state_text, fake_keyboard_close_text, NULL, NULL };
    const char *roots[] = { usb, NULL };
    char app[PC5_PATH], drive[PC5_PATH], folder[PC5_PATH], file[PC5_PATH], install_dir[PC5_PATH];
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Library library;

    path(app, sizeof(app), "%s/app0", work);
    path(file, sizeof(file), "%s/eboot.bin", app);
    if (!pc5_exists(file)) write_text(file, "PC5 SCREENS EBOOT\n");
    path(drive, sizeof(drive), "%s/install-drive", work);
    path(folder, sizeof(folder), "%s/homebrew/PPSA11018", drive);
    make_installed(app, folder);
    path(install_dir, sizeof(install_dir), "%s/INSTALL", folder);
    path(file, sizeof(file), "mkdir -p '%s' && cp -r '%s/Starfall' '%s/'", install_dir, usb, install_dir);
    run(file);
    const char *drives[] = { drive, NULL };
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, drives, NULL, NULL, 0, 1, 0, NULL };
    pc5_library_load(root, &library);
    int before = library.count;
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "install-ask", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "install-ask"), "as PC5 opens: the INSTALL folder's game offered: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "install-ask");
    frames(ui, 0, 0, 25, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Install, chosen first */
    until_screen(ui, "sources", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "sources"), "its games listed: %s", pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "install-folder-sources");
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Starfall */
    until_screen(ui, "review", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    where_console(ui, &canvas);
    until_screen(ui, "message", &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "message"), "installed: %s", pc5_ui_screen(ui));
    press(ui, PC5_KEY_ACCEPT, &canvas);
    pc5_library_load(root, &library);
    path(file, sizeof(file), "%s/Starfall", install_dir);
    CHECK(library.count == before + 1 && !pc5_exists(file), "in the library, moved out of the INSTALL folder: %d then %d",
          before, library.count);
    pc5_ui_destroy(ui);
    /* Opened again with nothing in it: nothing asked. */
    ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    frames(ui, 0, 0, 10, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "an empty INSTALL folder: straight to the library: %s", pc5_ui_screen(ui));
    pc5_ui_destroy(ui);

    /* A game sent as one .zip (#1015): unpacked, installed, and only then is the zip deleted. */
    {
        char zip[PC5_PATH], made[PC5_PATH];
        path(made, sizeof(made), "%s/zip-made/ZipQuest", work);
        path(file, sizeof(file), "mkdir -p '%s' && cp '%s/Starfall/bin/gl32.exe' '%s/ZipQuest.exe' && cd '%s/..' && "
             "python3 -c 'import shutil, sys; shutil.make_archive(sys.argv[1], \"zip\", \".\", \"ZipQuest\")' '%s/ZipQuest'",
             made, usb, made, made, install_dir);
        run(file);
        path(zip, sizeof(zip), "%s/ZipQuest.zip", install_dir);
        CHECK(pc5_is_file(zip), "zipped: %s", zip);
        pc5_library_load(root, &library);
        before = library.count;
        ui = pc5_ui_create(&config, &platform);
        until_screen(ui, "install-ask", &canvas);
        frames(ui, 0, 0, 25, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* Install */
        until_screen(ui, "sources", &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* the zip */
        until_screen(ui, "unpack-ask", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "unpack-ask"), "Unpack it?: %s", pc5_ui_screen(ui));
        frames(ui, 0, 0, 25, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);      /* Unpack */
        until_screen(ui, "review", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "review") && pc5_is_file(zip), "unpacked, the zip still there: %s",
              pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        where_console(ui, &canvas);
        until_screen(ui, "message", &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "message"), "installed: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        pc5_library_load(root, &library);
        CHECK(library.count == before + 1 && !pc5_exists(zip), "in the library, and the zip deleted: %d then %d", before,
              library.count);
        pc5_ui_destroy(ui);
        path(file, sizeof(file), "rm -rf '%s/zip-made'", work);
        run(file);
    }

    /* The FTP server, on in Settings › Network: the INSTALL folder at the address it shows; a game
     * sent to it offered once the upload has settled, as when PC5 opens. */
    pc5_ftp_host_init();
    ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    press(ui, PC5_KEY_OPTIONS, &canvas);
    for (int i = 0; i < 5; i++) press(ui, PC5_KEY_DOWN, &canvas);     /* Network */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);                               /* FTP server */
    Pc5FtpStatus ftp;
    pc5_ftp_status(&ftp);
    CHECK(ftp.running && !strcmp(ftp.address, "127.0.0.1:2125"), "on: %d %s", ftp.running, ftp.address);
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(set.ftp_server, "kept on");
    }
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "settings-ftp");
    CHECK(!cuts_after(ui, 0, &canvas), "its row: no text cut short");
    /* Without a username or password set, any login will do. */
    run("python3 -I -c \"import ftplib; f = ftplib.FTP(); f.connect('127.0.0.1', 2125, timeout=10); f.login(); f.nlst(); f.quit()\"");
    /* The web page, on below it: the page at the address it shows, open to anyone while no
     * username or password is set. */
    pc5_web_host_init();
    press(ui, PC5_KEY_DOWN, &canvas);                                 /* Web page */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    Pc5WebStatus web;
    pc5_web_status(&web);
    CHECK(web.running && !strcmp(web.address, "127.0.0.1:8125"), "the web page on: %d %s", web.running, web.address);
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(set.web_page, "the web page kept on");
    }
    CHECK(!cuts_after(ui, 0, &canvas), "the web page's row: no text cut short");
    /* Triangle: its address as a QR code, for a phone; any button back to the row. */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "web-qr"), "the web page's QR code: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "settings-network-web-qr");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "back on Network: %s", pc5_ui_screen(ui));
    run("python3 -I -c \"import json, urllib.request\n"
        "s = json.load(urllib.request.urlopen('http://127.0.0.1:8125/api/status', timeout=10))\n"
        "assert s['install'] and s['address'] == '127.0.0.1:8125', s\n"
        "assert json.load(urllib.request.urlopen('http://127.0.0.1:8125/api/games', timeout=20))\"");
    /* Library appearance is an independent temporary capability; the existing web server stays on. */
    for (int i = 0; i < 3; ++i) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "phone-qr"), "library phone QR: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "phone-library-qr");
    press(ui, PC5_KEY_BACK, &canvas);
    pc5_web_status(&web);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings") && web.running, "cancel library QR preserves web setting");
    for (int i = 0; i < 3; ++i) press(ui, PC5_KEY_UP, &canvas);
    /* A username and a password typed: both asked for; a wrong one refused. */
    press(ui, PC5_KEY_DOWN, &canvas);                                 /* Username */
    console.typed = "  kevin ";
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    CHECK(!strcmp(console.keyboard_title, "Username (empty: any)"), "the keyboard for the username: %s", console.keyboard_title);
    press(ui, PC5_KEY_DOWN, &canvas);                                 /* Password */
    console.typed = "pass word";
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 3, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "back on Network: %s", pc5_ui_screen(ui));
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        CHECK(!strcmp(set.remote_user, "kevin") && !strcmp(set.remote_password, "pass word"), "kept: '%s' '%s'",
              set.remote_user, set.remote_password);
    }
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "settings-network");
    CHECK(!cuts_after(ui, 0, &canvas), "Network's rows: no text cut short");
    {
        /* GitHub account, linked: unlinking is asked about, Cancel chosen first; Back and Cancel keep
         * the link, Unlink takes it away. */
        Pc5GithubToken token = { 0 };
        pc5_copy(token.access, sizeof(token.access), "ghu_test");
        CHECK(!pc5_github_token_save(root, &token) && !pc5_play_account_set(root, "octo-cat"), "linked");
        for (int i = 0; i < 2; i++) press(ui, PC5_KEY_DOWN, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "github-link") && pc5_github_linked(root), "unlinking asked about: %s", pc5_ui_screen(ui));
        pc5_ui_draw(ui, &canvas);
        save_shot(&canvas, "github-unlink");
        CHECK(!cuts_after(ui, 0, &canvas), "the question: no text cut short");
        press(ui, PC5_KEY_ACCEPT, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "settings") && pc5_github_linked(root), "Cancel: still linked: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        press(ui, PC5_KEY_RIGHT, &canvas);
        press(ui, PC5_KEY_BACK, &canvas);
        CHECK(!strcmp(pc5_ui_screen(ui), "settings") && pc5_github_linked(root), "Back: still linked: %s", pc5_ui_screen(ui));
        press(ui, PC5_KEY_ACCEPT, &canvas);
        press(ui, PC5_KEY_RIGHT, &canvas);
        press(ui, PC5_KEY_ACCEPT, &canvas);
        /* on a thread; then Done, back to the row */
        for (int i = 0; i < 5000 && strcmp(pc5_ui_screen(ui), "settings"); i++) {
            usleep(1000);
            press(ui, PC5_KEY_ACCEPT, &canvas);
        }
        CHECK(!strcmp(pc5_ui_screen(ui), "settings") && !pc5_github_linked(root), "Unlink: unlinked: %s", pc5_ui_screen(ui));
        for (int i = 0; i < 2; i++) press(ui, PC5_KEY_UP, &canvas);
    }
    run("python3 -I -c \"import ftplib, sys\n"
        "for user, word in (('kevin', 'nope'), ('other', 'pass word'), ('anonymous', '')):\n"
        "    f = ftplib.FTP(); f.connect('127.0.0.1', 2125, timeout=10)\n"
        "    try: f.login(user, word); sys.exit('let in: ' + user)\n"
        "    except ftplib.error_perm: pass\n"
        "f = ftplib.FTP(); f.connect('127.0.0.1', 2125, timeout=10)\n"
        "try: f.nlst(); sys.exit('listed before logging in')\n"
        "except ftplib.error_perm: pass\n"
        "f.login('kevin', 'pass word'); f.nlst(); f.quit()\"");
    /* The web page asks for the same. */
    run("python3 -I -c \"import base64, urllib.request, urllib.error\n"
        "def get(login):\n"
        "    r = urllib.request.Request('http://127.0.0.1:8125/api/status')\n"
        "    if login: r.add_header('Authorization', 'Basic ' + base64.b64encode(login.encode()).decode())\n"
        "    try: return urllib.request.urlopen(r, timeout=10).status\n"
        "    except urllib.error.HTTPError as e: return e.code\n"
        "assert get('') == 401 and get('kevin:nope') == 401 and get('kevin:pass word') == 200\"");
    path(file, sizeof(file),
         "python3 -I -c \"import ftplib, io; f = ftplib.FTP(); f.connect('127.0.0.1', 2125, timeout=10); f.login('kevin', 'pass word'); "
         "f.mkd('Starfall'); f.mkd('Starfall/bin'); f.storbinary('STOR Starfall/bin/gl32.exe', open('%s/Starfall/bin/gl32.exe', 'rb')); f.quit()\"",
         usb);
    run(file);
    press(ui, PC5_KEY_BACK, &canvas);
    press(ui, PC5_KEY_BACK, &canvas);
    until_screen(ui, "library", &canvas);
    frames(ui, 0, 0, 5, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "not asked while the upload may go on: %s", pc5_ui_screen(ui));
    usleep(3200 * 1000);
    frames(ui, 0, 0, 5, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "install-ask"), "sent over FTP, then offered: %s", pc5_ui_screen(ui));
    frames(ui, 0, 0, 25, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);                               /* Later */
    frames(ui, 0, 0, 5, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "later: %s", pc5_ui_screen(ui));
    /* A file sent from the web page: offered again once it has settled. */
    run("python3 -I -c \"import base64, urllib.request\n"
        "r = urllib.request.Request('http://127.0.0.1:8125/upload/Starfall/readme%20web.txt', data=b'from a phone', method='PUT')\n"
        "r.add_header('Authorization', 'Basic ' + base64.b64encode(b'kevin:pass word').decode())\n"
        "assert urllib.request.urlopen(r, timeout=10).status == 201\"");
    path(file, sizeof(file), "%s/Starfall/readme web.txt", install_dir);
    CHECK(file_is(file, "from a phone"), "sent from the web page into the INSTALL folder");
    frames(ui, 0, 0, 5, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "library"), "not asked at once: %s", pc5_ui_screen(ui));
    usleep(3200 * 1000);
    frames(ui, 0, 0, 5, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "install-ask"), "sent from the web page, then offered: %s", pc5_ui_screen(ui));
    frames(ui, 0, 0, 25, &canvas);
    press(ui, PC5_KEY_LEFT, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);                               /* Later */
    frames(ui, 0, 0, 5, &canvas);
    pc5_ui_destroy(ui);
    pc5_ftp_status(&ftp);
    CHECK(!ftp.running, "stopped as PC5 closes");
    pc5_web_status(&web);
    CHECK(!web.running, "the web page stopped as PC5 closes");
    {
        Pc5Settings set;
        pc5_settings_load(root, &set);
        set.ftp_server = set.web_page = 0;
        set.remote_user[0] = set.remote_password[0] = 0;
        pc5_settings_save(root, &set);
    }
    pc5_install_take_from(NULL);
    pc5_free(canvas.px);
}

/* ---- redistributables (Windows Installer packages) and the Steam emulator --------------------- */

/* A copy of a test program, from, at to: with a signature naming signer (its certificate table)
 * and these bytes (the Steam interfaces a library names) after it, and its first section renamed
 * section; any may be NULL. */
static void pe_variant(const char *from, const char *to, const char *signer, const char *strings, size_t strings_size,
                       const char *section)
{
    Pc5Buf data = { 0 };
    if (pc5_read_file(from, &data, 64u << 20)) { fprintf(stderr, "can't read %s\n", from); exit(2); }
    uint8_t *p = data.data;
    uint32_t lfanew = (uint32_t)(p[0x3c] | p[0x3d] << 8 | p[0x3e] << 16 | (uint32_t)p[0x3f] << 24);
    uint32_t opt = lfanew + 24, optional_size = (uint32_t)(p[lfanew + 20] | p[lfanew + 21] << 8);
    uint32_t dirs = opt + ((p[opt] | p[opt + 1] << 8) == 0x20b ? 112 : 96);
    if (section) {
        memset(p + opt + optional_size, 0, 8);
        memcpy(p + opt + optional_size, section, strlen(section));
    }
    if (strings) pc5_buf_put(&data, strings, strings_size);
    if (signer) {
        while (data.len % 8) pc5_buf_put(&data, "", 1);
        /* WIN_CERTIFICATE's header (its length, revision 2, PKCS #7), then a stand-in for the certificate's names. */
        static const uint8_t header[8] = { 0x10, 0x02, 0, 0, 0, 2, 2, 0 };
        char names[200];
        int n = snprintf(names, sizeof(names), " 0 CN=%s Corp., O=%s Corp.", signer, signer);
        uint32_t at = (uint32_t)data.len, size = 8u + (uint32_t)n;
        pc5_buf_put(&data, header, sizeof(header));
        pc5_buf_put(&data, names, (size_t)n);
        p = data.data;
        for (int i = 0; i < 4; i++) {
            p[dirs + 32 + i] = (uint8_t)(at >> (8 * i));
            p[dirs + 36 + i] = (uint8_t)(size >> (8 * i));
        }
    }
    char dir[PC5_PATH];
    pc5_copy(dir, sizeof(dir), to);
    *strrchr(dir, '/') = 0;
    pc5_mkdirs(dir);
    if (pc5_write_file(to, data.data, data.len)) { fprintf(stderr, "can't write %s\n", to); exit(2); }
    pc5_buf_free(&data);
}

/* A cabinet read from a file, its files written into a folder (pc5_cab.h). */
typedef struct CabTest {
    FILE *in, *writing;
    char dir[PC5_PATH];
} CabTest;

static int cab_test_read(void *context, uint64_t offset, void *out, size_t size)
{
    CabTest *t = context;
    return fseeko(t->in, (off_t)offset, SEEK_SET) || fread(out, 1, size, t->in) != size ? -1 : 0;
}

static int cab_test_begin(void *context, const char *name, uint32_t size)
{
    CabTest *t = context;
    char file[PC5_PATH];
    (void)size;
    path(file, sizeof(file), "%s/%s", t->dir, name);
    return (t->writing = fopen(file, "wb")) ? 1 : -1;
}

static int cab_test_write(void *context, const void *data, size_t size)
{
    CabTest *t = context;
    return fwrite(data, 1, size, t->writing) == size ? 0 : -1;
}

static int cab_test_end(void *context)
{
    CabTest *t = context;
    int status = fclose(t->writing) ? -1 : 0;
    t->writing = NULL;
    return status;
}

static void test_msi(void)
{
    char out[PC5_PATH], command[3 * PC5_PATH], prefix[PC5_PATH], file[PC5_PATH], expected[PC5_PATH], error[PC5_ERROR];
    Pc5MsiReport report;

    /* Conditions, as 64-bit Windows 7 has them. */
    CHECK(pc5_msi_condition("VersionNT64", NULL) == 1 && pc5_msi_condition("NOT VersionNT64", NULL) == 0,
          "VersionNT64 is set");
    CHECK(pc5_msi_condition("VersionNT >= 501 AND (Msix64 OR Intel64)", NULL) == 1, "and with OR in brackets");
    CHECK(pc5_msi_condition("VersionNT < 600", NULL) == 0 && pc5_msi_condition("Missing", NULL) == 0,
          "a comparison, and a property without a value");
    CHECK(pc5_msi_condition("NAME ~= \"physx\"", "NAME=PhysX\n") == 1 && pc5_msi_condition("NAME = \"physx\"", "NAME=PhysX\n") == 0,
          "~ compares without case");
    CHECK(pc5_msi_condition("NAME >< \"hys\" AND NAME << \"Ph\" AND NAME >> \"sX\"", "NAME=PhysX\n") == 1,
          "contains, starts with, ends with");
    CHECK(pc5_msi_condition("Installed OR $Comp = 3", NULL) == 0 && pc5_msi_condition("0", NULL) == 0 &&
          pc5_msi_condition("1 XOR 0", NULL) == 1, "a component's state counts as none; 0 is false; XOR");
    CHECK(pc5_msi_condition("((VersionNT", NULL) == 1, "text that can't be read: true");

    /* A package as NVIDIA's PhysX installer is made: three cabinets (MSZIP, LZX, one beside it). */
    path(out, sizeof(out), "%s/msi", work);
    snprintf(command, sizeof(command), "rm -rf '%s' && python3 -I tests/make-test-msi.py '%s'", out, out);
    run(command);
    {
        /* Microsoft's DirectX End-User Runtime as downloaded, put in pc5/dx9: its cabinets of the
         * helper DLLs and XACT read from the program, their DLLs extracted, once; not the other
         * cabinets, nor a cabinet's look-alike before the real one. */
        char dxroot[PC5_PATH], dx9[PC5_PATH], dxfile[PC5_PATH];
        path(dxroot, sizeof(dxroot), "%s/dx-package", work);
        path(dx9, sizeof(dx9), "%s/pc5/dx9", dxroot);
        snprintf(command, sizeof(command), "rm -rf '%s' && mkdir -p '%s'", dxroot, dx9);
        run(command);
        snprintf(command, sizeof(command), "cp '%s/directx/directx_Jun2010_redist.exe' '%s/'", out, dx9);
        run(command);
        CHECK(pc5_dx9_extract_cabs(dxroot, dx9) == 3, "XACT, XAudio2 2.2 and a 64-bit d3dx9 from the package");
        path(dxfile, sizeof(dxfile), "%s/syswow64/xactengine3_2.dll", dx9);
        CHECK(file_is(dxfile, "xact 3.2 x86"), "xactengine3_2.dll");
        path(dxfile, sizeof(dxfile), "%s/syswow64/xaudio2_2.dll", dx9);
        CHECK(file_is(dxfile, "xaudio 2.2 x86"), "xaudio2_2.dll, in lower case");
        path(dxfile, sizeof(dxfile), "%s/system32/d3dx9_43.dll", dx9);
        CHECK(file_is(dxfile, "d3dx9 43 x64"), "d3dx9_43.dll for 64-bit games");
        path(dxfile, sizeof(dxfile), "%s/syswow64/xinput1_3.dll", dx9);
        CHECK(!pc5_is_file(dxfile), "not XInput");
        path(dxfile, sizeof(dxfile), "%s/syswow64/xapofx1_1.dll", dx9);
        CHECK(!pc5_is_file(dxfile), "nor XAPOFX");
        path(dxfile, sizeof(dxfile), "%s/.package", dx9);
        CHECK(!pc5_is_dir(dxfile), "the cabinets read from the package are gone");
        path(dxfile, sizeof(dxfile), "%s/packages.txt", dx9);
        CHECK(file_holds_text(dxfile, "directx_Jun2010_redist.exe\t"), "noted");
        CHECK(pc5_dx9_extract_cabs(dxroot, dx9) == 0, "read once");
        path(dxfile, sizeof(dxfile), "%s/not-a-package.exe", dx9);
        write_text(dxfile, "MZ no cabinet");
        CHECK(pc5_dx9_extract_cabs(dxroot, dx9) == 0, "a program without a cabinet: nothing");
        path(dxfile, sizeof(dxfile), "%s/packages.txt", dx9);
        CHECK(file_holds_text(dxfile, "not-a-package.exe\t"), "and noted, so not read again");
    }
    {
        /* The LZX folder alone, read through pc5_cab as a package would. */
        uint8_t mszip_in[] = { 0x4b, 0x4c, 0x4a, 0x06, 0x00 }, made[8];
        CHECK(pc5_inflate(mszip_in, sizeof(mszip_in), NULL, 0, made, sizeof(made)) == 3 && !memcmp(made, "abc", 3),
              "deflate: %d", (int)pc5_inflate(mszip_in, sizeof(mszip_in), NULL, 0, made, sizeof(made)));
    }
    {
        /* Files that share their bytes, as NVIDIA's PhysX 9.13.0604 cabinet has them: each one
         * whole (before 2.4.6, the second copy took the next file's bytes and the cabinet
         * "ended before its files did"). */
        static const char *const names[] = { "first", "first-again", "middle", "last", "last-again" };
        CabTest t = { 0 };
        path(file, sizeof(file), "%s/shared.cab", out);
        path(t.dir, sizeof(t.dir), "%s/shared-out", out);
        mkdir(t.dir, 0755);
        t.in = fopen(file, "rb");
        CHECK(t.in != NULL, "shared.cab opens");
        if (t.in) {
            fseeko(t.in, 0, SEEK_END);
            Pc5CabIn cab = { &t, (uint64_t)ftello(t.in), cab_test_read };
            Pc5CabOut to = { &t, cab_test_begin, cab_test_write, cab_test_end };
            int taken = pc5_cab_extract(&cab, &to, error, sizeof(error));
            fclose(t.in);
            CHECK(taken == 5, "files that share their bytes: all of them (%d) %s", taken, taken < 0 ? error : "");
            for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                path(file, sizeof(file), "%s/%s", t.dir, names[i]);
                path(expected, sizeof(expected), "%s/expected/shared/%s", out, names[i]);
                CHECK(same_files(file, expected), "a file that shares its bytes, as the cabinet has it: %s", names[i]);
            }
        }
    }
    path(prefix, sizeof(prefix), "%s/prefix", out);
    path(file, sizeof(file), "%s/drive_c/windows/system32/cudart32.dll", prefix);
    write_text(file, "Wine's own");
    path(file, sizeof(file), "%s/physx.msi", out);
    CHECK(!pc5_msi_install(file, 0, prefix, &report, error, sizeof(error)), "installed: %s", error);
    CHECK(!strcmp(report.product, "PC5 Test PhysX") && report.files == 5 && report.kept == 1 && report.skipped == 3 &&
          report.registry == 7 && report.path == 1,
          "what it did: %s files=%d kept=%d skipped=%d registry=%d path=%d", report.product, report.files, report.kept,
          report.skipped, report.registry, report.path);
    static const char *const installed[] = {
        "Program Files (x86)/NVIDIA Corporation/PhysX/Common/PhysXLoader.dll",
        "Program Files (x86)/NVIDIA Corporation/PhysX/Common/PhysXCooking.dll",
        "Program Files (x86)/NVIDIA Corporation/PhysX/Engine/v2.8.3/PhysXCore.dll",
        "Program Files (x86)/NVIDIA Corporation/PhysX/Engine/v2.8.3/PhysXDevice.dll",
        "Program Files (x86)/NVIDIA Corporation/PhysX/Common/readme.txt",
    };
    for (size_t i = 0; i < sizeof(installed) / sizeof(installed[0]); i++) {
        path(file, sizeof(file), "%s/drive_c/%s", prefix, installed[i]);
        path(expected, sizeof(expected), "%s/expected/%s", out, installed[i]);
        CHECK(same_files(file, expected), "as the package has it (MSZIP, LZX, stored): %s", installed[i]);
    }
    path(file, sizeof(file), "%s/drive_c/windows/system32/cudart32.dll", prefix);
    CHECK(file_is(file, "Wine's own"), "a file in C:\\windows already: left as it was");
    path(file, sizeof(file), "%s/drive_c/windows/syswow64/cudart32.dll", prefix);
    CHECK(!pc5_exists(file), "a component whose condition is false: left out");
    path(file, sizeof(file), "%s/system.reg", prefix);
    CHECK(file_holds_text(file, "[Software\\\\Wow6432Node\\\\AGEIA Technologies]\n\"PhysX Version\"=\"9.13.0604\"") &&
          file_holds_text(file, "\"enableLocalPhysXCore\"=dword:00000001") &&
          file_holds_text(file, "\"PhysXCore Path\"=\"C:\\\\Program Files (x86)\\\\NVIDIA Corporation\\\\PhysX\\\\Engine\\\\v2.8.3\\\\PhysXCore.dll\"") &&
          file_holds_text(file, "[Software\\\\NVIDIA Corporation\\\\PhysX]\n@=\"C:\\\\Program Files (x86)\\\\NVIDIA Corporation\\\\PhysX\\\\Common\\\\\"") &&
          file_holds_text(file, "\"Bytes\"=hex:0a,0b") &&
          file_holds_text(file, "\"Expand\"=str(2):\"C:\\\\Program Files (x86)\\\\x \\\"q\\\"\"") &&
          !file_holds_text(file, "Skipped") && !file_holds_text(file, "Gone"),
          "the machine's registry: 32-bit keys under Wow6432Node, 64-bit ones not, formatted values");
    {
        /* The prefix had no registry: Wine's header first, as Wine refuses a file without it (#1134). */
        Pc5Buf text = { 0 };
        CHECK(!pc5_read_file(file, &text, 1 << 20) && text.len > 24 && !memcmp(text.data, "WINE REGISTRY Version 2\n", 24),
              "a registry file PC5 makes starts with Wine's header");
        pc5_buf_free(&text);
    }
    path(file, sizeof(file), "%s/user.reg", prefix);
    CHECK(file_holds_text(file, "[Software\\\\PhysX]\n\"User\"=\"yes\""), "the user's");
    path(file, sizeof(file), "%s/pc5/path.txt", prefix);
    CHECK(file_is(file, "C:\\Program Files (x86)\\NVIDIA Corporation\\PhysX\\Common\n"), "its folder for PATH");

    /* NVIDIA's setup program carries the package as it is. */
    path(file, sizeof(file), "%s/setup.exe", out);
    CHECK(pc5_msi_embedded(file) == 5112, "the package in the setup program: %lld", (long long)pc5_msi_embedded(file));
    path(file, sizeof(file), "%s/ext.cab", out);
    CHECK(pc5_msi_embedded(file) == -1, "none in a cabinet");
    /* A damaged one: refused, nothing half-written. */
    path(file, sizeof(file), "%s/physx.msi", out);
    snprintf(command, sizeof(command), "head -c 20000 '%s' > '%s/cut.msi'", file, out);
    run(command);
    path(file, sizeof(file), "%s/cut.msi", out);
    path(prefix, sizeof(prefix), "%s/prefix-cut", out);
    CHECK(pc5_msi_install(file, 0, prefix, &report, error, sizeof(error)) == -1 && error[0], "a cut package refused: %s", error);

    /* A game's redistributables: found in its folder, installed once. */
    char game_root[PC5_PATH], game[PC5_PATH], name[PC5_NAME] = "";
    path(game_root, sizeof(game_root), "%s/redist-root", out);
    path(game, sizeof(game), "%s/prefixes/physx-game/drive_c/Games/Physx Game", game_root);
    path(file, sizeof(file), "%s/prefixes/physx-game/system.reg", game_root);
    write_text(file, "WINE REGISTRY Version 2\n");
    CHECK(!pc5_redist_pending(game_root, "physx-game", game, name, sizeof(name)), "a game with none: nothing to do");
    path(file, sizeof(file), "%s/_CommonRedist/PhysX/9.13.0604/PhysX-9.13.0604-SystemSoftware.msi", game);
    path(expected, sizeof(expected), "%s/physx.msi", out);
    copy_file(expected, file);
    path(file, sizeof(file), "%s/_CommonRedist/PhysX/9.13.0604/ext.cab", game);
    path(expected, sizeof(expected), "%s/ext.cab", out);
    copy_file(expected, file);
    path(file, sizeof(file), "%s/_CommonRedist/vcredist/2015/vc_redist.x64.msi", game);
    copy_file(expected, file);
    path(file, sizeof(file), "%s/Redist/PhysX_SystemSoftware.exe", game);
    path(expected, sizeof(expected), "%s/setup.exe", out);
    copy_file(expected, file);
    path(file, sizeof(file), "%s/Redist/ext.cab", game);
    path(expected, sizeof(expected), "%s/ext.cab", out);
    copy_file(expected, file);
    path(file, sizeof(file), "%s/Data/notes.msi", game);
    copy_file(expected, file);
    CHECK(pc5_redist_pending(game_root, "physx-game", game, name, sizeof(name)) == 1 && !strcmp(name, "PhysX"),
          "PhysX to install: %s", name);
    CHECK(pc5_redist_install(game_root, "physx-game", game, NULL, NULL) == 2, "both PhysX packages installed");
    path(file, sizeof(file), "%s/prefixes/physx-game/drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/Common/PhysXLoader.dll",
         game_root);
    CHECK(pc5_is_file(file), "into the game's Windows");
    path(file, sizeof(file), "%s/prefixes/physx-game/pc5/redist.txt", game_root);
    CHECK(file_holds_text(file, " installed _CommonRedist/PhysX/9.13.0604/PhysX-9.13.0604-SystemSoftware.msi\n") &&
          file_holds_text(file, " installed Redist/PhysX_SystemSoftware.exe\n") && !file_holds_text(file, "vc_redist") &&
          !file_holds_text(file, "notes.msi"),
          "listed; Visual C++ and a package outside the redistributables' folders left out");
    CHECK(!pc5_redist_pending(game_root, "physx-game", game, NULL, 0) &&
          pc5_redist_install(game_root, "physx-game", game, NULL, NULL) == 0, "once: not again");
    {
        /* One that can't be installed: not tried again by the same PC5, but once more by a newer
         * one (a "failed" from before 2.4.6, when NVIDIA's PhysX 9.13.0604 couldn't be read). */
        char retry[PC5_PATH], list[PC5_PATH];
        path(retry, sizeof(retry), "%s/prefixes/physx-retry/drive_c/Games/Retry", game_root);
        path(file, sizeof(file), "%s/prefixes/physx-retry/system.reg", game_root);
        write_text(file, "WINE REGISTRY Version 2\n");
        path(file, sizeof(file), "%s/Redist/PhysX-9.13.0604-SystemSoftware.msi", retry);
        path(expected, sizeof(expected), "%s/cut.msi", out);
        copy_file(expected, file);
        CHECK(pc5_redist_install(game_root, "physx-retry", retry, NULL, NULL) == -1,
              "a damaged package: not installed");
        path(list, sizeof(list), "%s/prefixes/physx-retry/pc5/redist.txt", game_root);
        CHECK(file_holds_text(list, " failed-" PC5_VERSION " Redist/PhysX-9.13.0604-SystemSoftware.msi\n"),
              "listed as failed with this PC5");
        CHECK(!pc5_redist_pending(game_root, "physx-retry", retry, NULL, 0), "this PC5: not tried again");
        Pc5Buf text = { 0 };
        CHECK(!pc5_read_file(list, &text, 1 << 20) && !pc5_buf_terminate(&text), "redist.txt read");
        char *at = text.data ? strstr((char *)text.data, " failed-" PC5_VERSION " ") : NULL;
        if (at) {
            memmove(at + 7, at + 8 + strlen(PC5_VERSION), strlen(at + 8 + strlen(PC5_VERSION)) + 1);
            write_text(list, (const char *)text.data);
        }
        pc5_buf_free(&text);
        CHECK(file_holds_text(list, " failed Redist/PhysX-9.13.0604-SystemSoftware.msi\n") &&
              pc5_redist_pending(game_root, "physx-retry", retry, NULL, 0) == 1,
              "failed with an older PC5: tried again");
    }

    /* NVIDIA's legacy PhysX for a program that imports PhysXLoader.dll and carries none (Bionic
     * Commando Rearmed, #1078): needed until it is installed, from the package PC5 downloads (the
     * test's package here), and never with a PhysXLoader.dll of the game's own beside it. */
    {
        char legacy[PC5_PATH], program[PC5_PATH], note[PC5_PATH];
        path(file, sizeof(file), "%s/prefixes/physx-legacy/system.reg", game_root);
        write_text(file, "WINE REGISTRY Version 2\n");
        path(legacy, sizeof(legacy), "%s/prefixes/physx-legacy/drive_c/Games/Legacy", game_root);
        path(program, sizeof(program), "%s/bcr.exe", legacy);
        path(file, sizeof(file), "%s/physx32.exe", programs);
        copy_file(file, program);
        CHECK(pc5_physx_legacy_needed(game_root, "physx-legacy", program) == 1, "a program that imports PhysXLoader.dll: needed");
        path(file, sizeof(file), "%s/game32.exe", programs);
        CHECK(pc5_physx_legacy_needed(game_root, "physx-legacy", file) == 0, "one that doesn't: not");
        path(file, sizeof(file), "%s/physxloader.DLL", legacy);
        write_text(file, "MZ");
        CHECK(pc5_physx_legacy_needed(game_root, "physx-legacy", program) == 0, "its own beside it, in any case: not");
        unlink(file);
        path(file, sizeof(file), "%s/physx.msi", out);
        CHECK(pc5_physx_legacy_install(game_root, "physx-legacy", file, "00", NULL, NULL) == -1,
              "a package that isn't the one pinned: not installed");
        CHECK(pc5_physx_legacy_needed(game_root, "physx-legacy", program) == 0, "and not tried again by this PC5");
        path(note, sizeof(note), "%s/prefixes/physx-legacy/pc5/physx-legacy.txt", game_root);
        unlink(note);
        CHECK(pc5_physx_legacy_install(game_root, "physx-legacy", file, NULL, NULL, NULL) == 1, "the package installed");
        CHECK(file_holds_text(note, "installed\n"), "noted");
        CHECK(pc5_physx_legacy_needed(game_root, "physx-legacy", program) == 0, "then not needed: the loader in PhysX\\Common");
        CHECK(strlen(pc5_physx_legacy_sha256) == 64 && !strncmp(pc5_physx_legacy_url, "https://us.download.nvidia.com/", 31),
              "NVIDIA's own file, pinned");
    }

    /* Microsoft's Visual C++ 2005 MFC for a 32-bit program that imports mfc80u.dll and carries none
     * (Prince of Persia's launcher, #1094): needed until it is installed from Microsoft's package
     * (the test's here); only MFC's assemblies go into the game's Windows, named as Wine looks
     * them up; never with an mfc80u.dll of the game's own beside it. */
    {
        char dir[PC5_PATH], program[PC5_PATH], note[PC5_PATH], package[PC5_PATH];
        const char *mfc = "x86_microsoft.vc80.mfc_1fc8b3b9a1e18e3b_8.0.50727.6195_none_cbf5e994470a1a8f";
        path(dir, sizeof(dir), "%s/prefixes/mfc80/drive_c/Games/Prince of Persia/Launcher", game_root);
        path(program, sizeof(program), "%s/Launcher.exe", dir);
        path(file, sizeof(file), "%s/mfc32.exe", programs);
        copy_file(file, program);
        CHECK(pc5_mfc80_needed(game_root, "mfc80", program) == 1, "a program that imports mfc80u.dll: needed");
        path(file, sizeof(file), "%s/game32.exe", programs);
        CHECK(pc5_mfc80_needed(game_root, "mfc80", file) == 0, "one that doesn't: not");
        path(file, sizeof(file), "%s/MFC80U.DLL", dir);
        write_text(file, "MZ");
        CHECK(pc5_mfc80_needed(game_root, "mfc80", program) == 0, "its own beside it, in any case: not");
        unlink(file);
        path(package, sizeof(package), "%s/mfc80/vcredist_x86.EXE", out);
        CHECK(pc5_mfc80_install(game_root, "mfc80", package, "00", NULL, NULL) == -1, "a package that isn't the one pinned: not installed");
        CHECK(pc5_mfc80_needed(game_root, "mfc80", program) == 0, "and not tried again by this PC5");
        path(note, sizeof(note), "%s/prefixes/mfc80/pc5/mfc80.txt", game_root);
        unlink(note);
        CHECK(pc5_mfc80_install(game_root, "mfc80", package, NULL, NULL, NULL) == 1, "the package installed");
        CHECK(file_holds_text(note, "installed\n"), "noted");
        path(file, sizeof(file), "%s/prefixes/mfc80/drive_c/windows/winsxs/%s/mfc80u.dll", game_root, mfc);
        CHECK(file_is(file, "MZ mfc80u"), "mfc80u.dll in MFC's assembly folder");
        path(file, sizeof(file), "%s/prefixes/mfc80/drive_c/windows/winsxs/%s/mfc80.dll", game_root, mfc);
        CHECK(file_is(file, "MZ mfc80"), "and mfc80.dll");
        path(file, sizeof(file), "%s/prefixes/mfc80/drive_c/windows/winsxs/manifests/%s.manifest", game_root, mfc);
        CHECK(file_holds_text(file, "name=\"Microsoft.VC80.MFC\" version=\"8.0.50727.6195\""), "its manifest where Wine looks");
        path(file, sizeof(file),
             "%s/prefixes/mfc80/drive_c/windows/winsxs/x86_microsoft.vc80.mfcloc_1fc8b3b9a1e18e3b_8.0.50727.6195_none_03ce2c72205943d3/mfc80ENU.dll",
             game_root);
        CHECK(file_is(file, "MZ mfc80enu"), "MFC's language DLLs too");
        path(file, sizeof(file),
             "%s/prefixes/mfc80/drive_c/windows/winsxs/x86_microsoft.vc80.crt_1fc8b3b9a1e18e3b_8.0.50727.6195_none_d09154e044272b9a", game_root);
        CHECK(!pc5_exists(file), "not Microsoft's C runtime: Wine's own stays");
        path(file, sizeof(file), "%s/prefixes/mfc80/drive_c/Windows", game_root);
        CHECK(!pc5_exists(file), "nothing else of the package left in the game's Windows");
        path(file, sizeof(file), "%s/prefixes/mfc80/pc5/mfc80-package", game_root);
        CHECK(!pc5_exists(file), "the package's files gone");
        CHECK(pc5_mfc80_needed(game_root, "mfc80", program) == 0, "then not needed");
        CHECK(strlen(pc5_mfc80_sha256) == 64 && !strncmp(pc5_mfc80_url, "https://download.microsoft.com/", 31),
              "Microsoft's own file, pinned");
    }

    /* Microsoft's Visual C++ 2015-2022 MFC for a 32-bit program that imports mfc140u.dll and carries
     * none (ZULA's ZulaNotification.exe, #1174): needed until it is installed from Microsoft's
     * redistributable (a Burn bundle, the test's here); only the Additional Runtime's MFC DLLs go
     * into the game's syswow64; never with an mfc140u.dll of the game's own beside it. */
    {
        char dir[PC5_PATH], program[PC5_PATH], note[PC5_PATH], package[PC5_PATH];
        path(dir, sizeof(dir), "%s/prefixes/mfc140/drive_c/Games/ZULA/Game", game_root);
        path(program, sizeof(program), "%s/ZulaNotification.exe", dir);
        path(file, sizeof(file), "%s/mfc140_32.exe", programs);
        copy_file(file, program);
        CHECK(pc5_mfc140_needed(game_root, "mfc140", program) == 32, "a 32-bit program that imports mfc140u.dll: needed, x86");
        path(file, sizeof(file), "%s/mfc32.exe", programs);
        CHECK(pc5_mfc140_needed(game_root, "mfc140", file) == 0, "one that imports MFC 8.0: not");
        path(file, sizeof(file), "%s/Mfc140u.dll", dir);
        write_text(file, "MZ");
        CHECK(pc5_mfc140_needed(game_root, "mfc140", program) == 0, "its own beside it, in any case: not");
        unlink(file);
        path(package, sizeof(package), "%s/mfc140/VC_redist.x86.exe", out);
        CHECK(pc5_mfc140_install(game_root, "mfc140", package, "00", NULL, NULL) == -1, "a package that isn't the one pinned: not installed");
        CHECK(pc5_mfc140_needed(game_root, "mfc140", program) == 0, "and not tried again by this PC5");
        path(note, sizeof(note), "%s/prefixes/mfc140/pc5/mfc140.txt", game_root);
        unlink(note);
        CHECK(pc5_mfc140_install(game_root, "mfc140", package, NULL, NULL, NULL) == 1, "the package installed");
        CHECK(file_holds_text(note, "installed\n"), "noted");
        path(file, sizeof(file), "%s/prefixes/mfc140/drive_c/windows/syswow64/mfc140u.dll", game_root);
        CHECK(file_is(file, "MZ mfc140u"), "mfc140u.dll in syswow64");
        path(file, sizeof(file), "%s/prefixes/mfc140/drive_c/windows/syswow64/mfc140.dll", game_root);
        CHECK(file_is(file, "MZ mfc140"), "and mfc140.dll");
        path(file, sizeof(file), "%s/prefixes/mfc140/drive_c/windows/syswow64/mfc140enu.dll", game_root);
        CHECK(file_is(file, "MZ mfc140enu"), "MFC's language DLLs by their long names");
        path(file, sizeof(file), "%s/prefixes/mfc140/drive_c/windows/syswow64/vcruntime140.dll", game_root);
        CHECK(!pc5_exists(file), "not the Minimum Runtime's: Wine's own stays");
        path(file, sizeof(file), "%s/prefixes/mfc140/pc5/mfc140-package", game_root);
        CHECK(!pc5_exists(file), "the package's files gone");
        CHECK(pc5_mfc140_needed(game_root, "mfc140", program) == 0, "then not needed");
        CHECK(strlen(pc5_mfc140_sha256_x86) == 64 && strlen(pc5_mfc140_sha256_x64) == 64 &&
              !strncmp(pc5_mfc140_url_x86, "https://download.visualstudio.microsoft.com/", 44) &&
              !strncmp(pc5_mfc140_url_x64, "https://download.visualstudio.microsoft.com/", 44),
              "Microsoft's own files, pinned");
    }

    /* PhysX's runtime copied into a game's Windows by hand (as from a PC): registered as its
     * setup program would, once; a prefix without it is left as it is. */
    path(file, sizeof(file), "%s/prefixes/physx-hand/drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/Engine/v2.8.1/PhysXCore.dll",
         game_root);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/prefixes/physx-hand/drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/Common/cudart32_65.dll",
         game_root);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/prefixes/physx-hand/system.reg", game_root);
    write_text(file, "WINE REGISTRY Version 2\n#arch=win64\n");
    CHECK(pc5_physx_register(game_root, "physx-hand", NULL, NULL) == 15,
          "registered, its 2.8.1 engine listed, and Common and the engine's folder in PATH");
    CHECK(file_holds_text(file, "[Software\\\\Wow6432Node\\\\Ageia Technologies\\\\PhysX_A32_Engines]\n\"2.8.1\"=dword:00000036\n"),
          "2.8.1 under PhysX_A32_Engines");
    CHECK(file_holds_text(file, "[Software\\\\Wow6432Node\\\\Ageia Technologies]\n\"PhysXCore Path\"=\"C:\\\\Program Files (x86)"
                                "\\\\NVIDIA Corporation\\\\PhysX\\\\Engine\"\n") &&
          file_holds_text(file, "[Software\\\\Ageia Technologies]\n"), "both registry views");
    path(file, sizeof(file), "%s/prefixes/physx-hand/pc5/path.txt", game_root);
    CHECK(file_holds_text(file, "C:\\Program Files (x86)\\NVIDIA Corporation\\PhysX\\Common\n"), "Common in PATH");
    CHECK(file_holds_text(file, "C:\\Program Files (x86)\\NVIDIA Corporation\\PhysX\\Engine\\v2.8.1\n"),
          "the engine's folder in PATH");
    CHECK(pc5_physx_register(game_root, "physx-hand", NULL, NULL) == 0, "once");
    path(file, sizeof(file), "%s/prefixes/physx-none/system.reg", game_root);
    write_text(file, "WINE REGISTRY Version 2\n");
    CHECK(pc5_physx_register(game_root, "physx-none", NULL, NULL) == 0 && !file_holds_text(file, "Ageia"),
          "no PhysX: nothing");

    /* An Unreal Development Kit game (#664 Them & Us): Epic's EULA accepted for the GUID in its
     * Binaries/InstallInfo.xml, in both registry views, as Steam's install does, once; a game
     * without the file, or with a GUID that isn't one, is left as it is. */
    path(file, sizeof(file), "%s/prefixes/udk-game/system.reg", game_root);
    write_text(file, "WINE REGISTRY Version 2\n#arch=win64\n");
    path(game, sizeof(game), "%s/prefixes/udk-game/drive_c/Games/Udk Game/Binaries/InstallInfo.xml", game_root);
    write_text(game, "<?xml version=\"1.0\"?>\n<InstallInfo>\n  <InstallGuidString>749A8A1D-2A53-4156-B290-D29CFB2FB9A7"
                     "</InstallGuidString>\n</InstallInfo>\n");
    path(game, sizeof(game), "%s/prefixes/udk-game/drive_c/Games/Udk Game/Binaries/Win64/UDK.exe", game_root);
    write_text(game, "MZ");
    CHECK(pc5_udk_eula_register(game_root, "udk-game", game, NULL, NULL) == 1, "a UDK game's EULA accepted");
    CHECK(file_holds_text(file, "[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\"
                                "UDK-749A8A1D-2A53-4156-B290-D29CFB2FB9A7]\n\"EULAAccepted\"=dword:00000001\n") &&
          file_holds_text(file, "[Software\\\\Wow6432Node\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\"
                                "UDK-749A8A1D-2A53-4156-B290-D29CFB2FB9A7]\n\"EULAAccepted\"=dword:00000001\n"),
          "EULAAccepted under Uninstall\\UDK-<GUID>, both registry views");
    CHECK(pc5_udk_eula_register(game_root, "udk-game", game, NULL, NULL) == 0, "once");
    path(file, sizeof(file), "%s/prefixes/udk-none/system.reg", game_root);
    write_text(file, "WINE REGISTRY Version 2\n");
    path(game, sizeof(game), "%s/prefixes/udk-none/drive_c/Games/Other/Binaries/Win64/Game.exe", game_root);
    write_text(game, "MZ");
    CHECK(pc5_udk_eula_register(game_root, "udk-none", game, NULL, NULL) == 0 && !file_holds_text(file, "UDK-"),
          "no InstallInfo.xml: nothing");
    path(game, sizeof(game), "%s/prefixes/udk-none/drive_c/Games/Other/Binaries/InstallInfo.xml", game_root);
    write_text(game, "<InstallGuidString>not a GUID; [Software]</InstallGuidString>");
    path(game, sizeof(game), "%s/prefixes/udk-none/drive_c/Games/Other/Binaries/Win64/Game.exe", game_root);
    CHECK(pc5_udk_eula_register(game_root, "udk-none", game, NULL, NULL) == 0 && !file_holds_text(file, "UDK-"),
          "a GUID that isn't one: nothing");
}

/* Which game a folder is: the files a store, an installer or a Steam stand-in leave in it. */
static void test_identity(void)
{
    char dir[PC5_PATH], file[PC5_PATH], idroot[PC5_PATH], pc5dir[PC5_PATH];
    Pc5Identity id;

    path(dir, sizeof(dir), "%s/identity/empty", work);
    pc5_mkdirs(dir);
    CHECK(pc5_identity_scan(dir, &id) == -1 && !id.steam_appid && !id.gog_id, "nothing in an empty folder");
    /* An emulator's ini, two folders down; Spacewar's 480 and a fake id are never the game's. */
    path(dir, sizeof(dir), "%s/identity/ini", work);
    path(file, sizeof(file), "%s/bin/x64/steam_emu.ini", dir);
    write_text(file, "[Settings]\r\n; AppId=1\r\nAppId = 1245620\r\n");
    path(file, sizeof(file), "%s/OnlineFix.ini", dir);
    write_text(file, "[Main]\nFakeAppId=480\nRealAppId=480\n");
    CHECK(!pc5_identity_scan(dir, &id) && id.steam_appid == 1245620 && !strcmp(id.source, "steam_emu.ini"),
          "an emulator's ini: %u from %s", (unsigned)id.steam_appid, id.source);
    /* steam_appid.txt goes before an ini, wherever it is (a stand-in's steam_settings too). */
    path(file, sizeof(file), "%s/steam_settings/steam_appid.txt", dir);
    write_text(file, "\xef\xbb\xbf" "1091500\n");
    CHECK(!pc5_identity_scan(dir, &id) && id.steam_appid == 1091500 && !strcmp(id.source, "steam_appid.txt"),
          "steam_appid.txt first: %u from %s", (unsigned)id.steam_appid, id.source);
    /* Steam's own manifest, and an ini's other key names. */
    path(dir, sizeof(dir), "%s/identity/acf", work);
    path(file, sizeof(file), "%s/appmanifest_271590.acf", dir);
    write_text(file, "\"AppState\"\n{\n\t\"AppID\"\t\t\"271590\"\n\t\"name\"\t\"Grand Theft Auto V\"\n}\n");
    CHECK(!pc5_identity_scan(dir, &id) && id.steam_appid == 271590, "an appmanifest: %u", (unsigned)id.steam_appid);
    path(file, sizeof(file), "%s/CODEX.ini", dir);
    write_text(file, "[Settings]\napp_id=271591\n");
    CHECK(!pc5_identity_scan(dir, &id) && id.steam_appid == 271591 && !strcmp(id.source, "CODEX.ini"),
          "an ini before a manifest: %u from %s", (unsigned)id.steam_appid, id.source);
    /* GOG's note: the game's, not its DLC's. */
    path(dir, sizeof(dir), "%s/identity/gog", work);
    path(file, sizeof(file), "%s/goggame-1207659038.info", dir);
    write_text(file, "{\"gameId\": \"1207659038\", \"rootGameId\": \"1207658924\", \"name\": \"Some DLC\"}");
    path(file, sizeof(file), "%s/goggame-1207658924.info", dir);
    write_text(file, "{\"gameId\": \"1207658924\", \"rootGameId\": \"1207658924\", \"name\": \"Dragon Age: Origins - Ultimate Edition\"}");
    CHECK(!pc5_identity_scan(dir, &id) && id.gog_id == 1207658924ull && !strcmp(id.name, "Dragon Age: Origins - Ultimate Edition") &&
              !id.steam_appid && !strcmp(id.source, "goggame.info"),
          "GOG's note, the game's: %llu %s", (unsigned long long)id.gog_id, id.name);
    /* Kept with the game; one given by hand, its fetched pictures and details gone. */
    path(idroot, sizeof(idroot), "%s/identity/root", work);
    path(pc5dir, sizeof(pc5dir), "%s/prefixes/somegame/pc5", idroot);
    pc5_mkdirs(pc5dir);
    Pc5Identity back;
    CHECK(pc5_identity_read(idroot, "somegame", &back) == -1, "none kept yet");
    CHECK(!pc5_identity_write(idroot, "somegame", &id), "kept");
    CHECK(!pc5_identity_read(idroot, "somegame", &back) && back.gog_id == 1207658924ull && !strcmp(back.name, id.name) &&
              !strcmp(back.source, "goggame.info"),
          "read back: %llu %s %s", (unsigned long long)back.gog_id, back.name, back.source);
    const char *fetched[] = { "details.txt", "logo.png", "background.bin", "background.txt", "background-none.txt", "cover.bin" };
    for (size_t i = 0; i < sizeof(fetched) / sizeof(fetched[0]); i++) {
        path(file, sizeof(file), "%s/%s", pc5dir, fetched[i]);
        write_text(file, "x");
    }
    path(file, sizeof(file), "%s/controls.txt", pc5dir);
    write_text(file, "mode = xbox\n");
    CHECK(!pc5_identity_set_steam(idroot, "somegame", 47810) && !pc5_identity_read(idroot, "somegame", &back) &&
              back.steam_appid == 47810 && !strcmp(back.source, "you") && back.gog_id == 1207658924ull,
          "given by hand: %u %s", (unsigned)back.steam_appid, back.source);
    int gone = 0;
    for (size_t i = 0; i < sizeof(fetched) / sizeof(fetched[0]); i++) {
        path(file, sizeof(file), "%s/%s", pc5dir, fetched[i]);
        gone += !pc5_exists(file);
    }
    path(file, sizeof(file), "%s/controls.txt", pc5dir);
    CHECK(gone == 6 && pc5_exists(file), "what was fetched for it goes, its settings stay: %d", gone);
    CHECK(!pc5_identity_set_steam(idroot, "somegame", 0) && pc5_identity_read(idroot, "somegame", &back) == -1,
          "cleared: the folder is read again");
    CHECK(pc5_identity_set_steam(idroot, "default", 1) == -1, "not for the default prefix");
}

/* 1 when dir's listing gives the entry first before second. */
static int listed_before(const char *dir, const char *first, const char *second)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int before = 0;
    while (d && (e = readdir(d))) {
        if (!strcmp(e->d_name, first)) { before = 1; break; }
        if (!strcmp(e->d_name, second)) break;
    }
    if (d) closedir(d);
    return before;
}

static void test_steam(void)
{
    char base[PC5_PATH], app[PC5_PATH], game[PC5_PATH], from[PC5_PATH], dll[PC5_PATH], file[PC5_PATH], error[PC5_ERROR];
    char root_steam[PC5_PATH], program[PC5_PATH];
    char found[PC5_STEAM_DLLS][PC5_PATH];
    static const char interfaces[] = "SteamClient020\0SteamClient017\0SteamUser021\0xxSteamUtils010yy\0"
                                     "STEAMCONTROLLER_INTERFACE_VERSION\0SteamGameServer\0SteamUser021";
    Pc5Buf list = { 0 };

    CHECK(!pc5_steam_interfaces((const uint8_t *)interfaces, sizeof(interfaces), &list) && list.data &&
          list.len == strlen("SteamClient017\nSTEAMCONTROLLER_INTERFACE_VERSION\nSteamUser021\nSteamUtils010\n") &&
          !memcmp(list.data, "SteamClient017\nSTEAMCONTROLLER_INTERFACE_VERSION\nSteamUser021\nSteamUtils010\n", list.len),
          "the interfaces a library names, as generate_interfaces finds them: %.*s", (int)list.len,
          list.data ? (char *)list.data : "");
    pc5_buf_free(&list);

    path(base, sizeof(base), "%s/steam", work);
    path(root_steam, sizeof(root_steam), "%s/root", base);
    path(app, sizeof(app), "%s/app0", base);
    path(game, sizeof(game), "%s/game", base);
    /* The app's emulator (stand-ins), and a game with Valve's 64-bit library, signed. */
    path(file, sizeof(file), "%s/pc5/steam/steam_api64.dll", app);
    write_text(file, "gbe_fork 64-bit stand-in");
    path(file, sizeof(file), "%s/pc5/steam/steam_api.dll", app);
    write_text(file, "gbe_fork 32-bit stand-in");
    path(from, sizeof(from), "%s/engine.dll", programs);
    path(dll, sizeof(dll), "%s/Binaries/Win64/steam_api64.dll", game);
    pe_variant(from, dll, "Valve", "SteamClient017\0SteamUser021", 28, NULL);
    path(program, sizeof(program), "%s/Binaries/Win64/Game.exe", game);
    path(from, sizeof(from), "%s/game64.exe", programs);
    copy_file(from, program);
    path(file, sizeof(file), "%s/steam_appid.txt", game);
    write_text(file, "480\r\n");
    /* Another emulator a copy came with (not signed by Valve): left alone. */
    path(file, sizeof(file), "%s/Tools/steam_api.dll", game);
    path(from, sizeof(from), "%s/engine.dll", programs);
    pe_variant(from, file, "Someone Else", NULL, 0, NULL);
    Pc5Buf valve = { 0 };
    pc5_read_file(dll, &valve, 64u << 20);

    CHECK(pc5_steam_find(root_steam, "steamgame", game, program, found, PC5_STEAM_DLLS) == 2, "both libraries found");
    path(file, sizeof(file), "%s/prefixes/steamgame/pc5/steam.txt", root_steam);
    CHECK(file_holds_text(file, "Binaries/Win64/steam_api64.dll\n") && file_holds_text(file, "Tools/steam_api.dll\n"),
          "kept for the next time");
    /* A copy with an emulator of its own: all of it left as it is, Valve's too. */
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 0,
          "an emulator of its own: nothing changed: %s", error);
    path(file, sizeof(file), "%s.pc5-valve", dll);
    CHECK(!pc5_exists(file), "Valve's left in place");
    /* "PC5's": the emulator in place of the game's own stand-in too, that one kept beside it
     * (ASTLIBRA's crashed while loading); Auto puts the folder back as the game had it. */
    {
        char own[PC5_PATH], other[PC5_PATH], ours[PC5_PATH], summary[PC5_ERROR * 4];
        path(own, sizeof(own), "%s/Tools/steam_api.dll", game);
        path(other, sizeof(other), "%s.pc5-other", own);
        path(ours, sizeof(ours), "%s/pc5/steam/steam_api.dll", app);
        Pc5Buf theirs = { 0 };
        pc5_read_file(own, &theirs, 64u << 20);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1 | PC5_STEAM_REPLACE, error,
                                sizeof(error)) == 2 && same_files(own, ours) && pc5_is_file(other) && pc5_is_file(file),
              "PC5's: the stand-in kept as .pc5-other, the emulator in both places: %s", error);
        path(summary, sizeof(summary), "%s/prefixes/steamgame/pc5/steam-replaced", root_steam);
        CHECK(pc5_is_file(summary), "noted, for Auto to put Valve's back too");
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1 | PC5_STEAM_REPLACE, error,
                                sizeof(error)) == 0, "PC5's again: nothing to do: %s", error);
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 1 | PC5_STEAM_REPLACE, 0, summary,
                                    sizeof(summary)) && strstr(summary, "the game's own stand-in kept beside it"),
              "a report says so: %s", summary);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 2 &&
              !pc5_exists(other) && !pc5_exists(file) && pc5_pe_signed_by(dll, "Valve"),
              "Auto: the stand-in and Valve's back: %s", error);
        path(summary, sizeof(summary), "%s/prefixes/steamgame/pc5/steam-replaced", root_steam);
        CHECK(!pc5_exists(summary), "the note gone with it");
        Pc5Buf back = { 0 };
        CHECK(!pc5_read_file(own, &back, 64u << 20) && back.len == theirs.len && !memcmp(back.data, theirs.data, back.len),
              "the game's own stand-in as it was");
        pc5_buf_free(&back);
        pc5_buf_free(&theirs);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 0 | PC5_STEAM_REPLACE, error,
                                sizeof(error)) == 0, "PC5's with the emulator Off: nothing");
        /* The emulator's settings it wrote, gone for what follows. */
        static const char *const written[] = { "steam_appid.txt", "steam_interfaces.txt", "configs.user.ini",
                                               "configs.main.ini", "configs.app.ini" };
        static const char *const dirs[] = { "Tools", "Binaries/Win64" };
        for (size_t d = 0; d < 2; d++) {
            for (size_t i = 0; i < sizeof(written) / sizeof(written[0]); i++) {
                path(ours, sizeof(ours), "%s/%s/steam_settings/%s", game, dirs[d], written[i]);
                unlink(ours);
            }
            path(ours, sizeof(ours), "%s/%s/steam_settings", game, dirs[d]);
            rmdir(ours);
        }
        path(ours, sizeof(ours), "%s/prefixes/steamgame/pc5/steam.txt", root_steam);
        unlink(ours);
    }
    path(file, sizeof(file), "%s/Tools/steam_api.dll", game);
    unlink(file);
    /* ... and so is one whose emulator's settings are beside Valve's library (Online-Fix, CODEX) */
    path(file, sizeof(file), "%s/Binaries/Win64/steam_emu.ini", game);
    write_text(file, "[Settings]\nAppId=480\n");
    path(from, sizeof(from), "%s/prefixes/steamgame/pc5/steam.txt", root_steam);
    unlink(from);
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 0,
          "another emulator's settings: nothing changed: %s", error);
    unlink(file);
    /* ColdClientLoader's settings don't count: its loader can't start the game on the console,
     * so the game has only Valve's library (Cooking Simulator). */
    /* ColdClientLoader's folder with SmartSteamEmu's settings in it too, beside Valve's: still
     * the loader's, so Valve's is replaced (Dying Light: The Beast). */
    {
        char loader[PC5_PATH], sse[PC5_PATH], at[PC5_PATH];
        pc5_copy(at, sizeof(at), dll);
        *strrchr(at, '/') = 0;
        path(loader, sizeof(loader), "%s/ColdClientLoader.ini", at);
        path(sse, sizeof(sse), "%s/SmartSteamEmu.ini", at);
        write_text(loader, "[SteamClient]\n");
        write_text(sse, "[Launcher]\n");
        path(from, sizeof(from), "%s/prefixes/steamgame/pc5/steam.txt", root_steam);
        unlink(from);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 1,
              "ColdClientLoader's folder, SmartSteamEmu.ini in it too: Valve's replaced: %s", error);
        /* Valve's back in its place for what follows. */
        path(file, sizeof(file), "%s.pc5-valve", dll);
        rename(file, dll);
        unlink(from);
        unlink(loader);
        unlink(sse);
    }
    path(file, sizeof(file), "%s/ColdClientLoader.ini", game);
    write_text(file, "[SteamClient]\nExe=Game.exe\nAppId=480\n");
    /* ... and the DLC it lists in its own steam_settings are kept for PC5's emulator (Cooking
     * Simulator's showed "buy"). */
    path(from, sizeof(from), "%s/steam_settings", game);
    mkdir(from, 0755);
    path(from, sizeof(from), "%s/steam_settings/configs.app.ini", game);
    write_text(from, "[app::dlcs]\nunlock_all=0\n1001=First DLC\n");
    {
        char ours[PC5_PATH], at[PC5_PATH];
        pc5_copy(at, sizeof(at), dll);
        *strrchr(at, '/') = 0;
        path(ours, sizeof(ours), "%s/steam_settings/configs.app.ini", at);
        unlink(ours);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 1,
              "Auto: Valve's replaced, ColdClientLoader's settings beside it or not: %s", error);
        Pc5Buf dlc = { 0 };
        CHECK(!pc5_read_file(ours, &dlc, 4096) && !pc5_buf_terminate(&dlc) && strstr((char *)dlc.data, "1001=First DLC"),
              "the copy's DLC list kept for PC5's emulator");
        pc5_buf_free(&dlc);
        unlink(from);
        path(from, sizeof(from), "%s/steam_settings", game);
        rmdir(from);
        unlink(ours);
    }
    unlink(file);
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) >= 0, "again: %s", error);
    path(file, sizeof(file), "%s/pc5/steam/steam_api64.dll", app);
    CHECK(same_files(dll, file), "the emulator in its place");
    path(file, sizeof(file), "%s.pc5-valve", dll);
    Pc5Buf kept = { 0 };
    CHECK(!pc5_read_file(file, &kept, 64u << 20) && kept.len == valve.len && !memcmp(kept.data, valve.data, kept.len),
          "Valve's kept beside it");
    pc5_buf_free(&kept);
    path(file, sizeof(file), "%s/Binaries/Win64/steam_settings/steam_appid.txt", game);
    CHECK(file_is(file, "480\n"), "the game's app ID");
    path(file, sizeof(file), "%s/Binaries/Win64/steam_settings/steam_interfaces.txt", game);
    CHECK(file_is(file, "SteamClient017\nSteamUser021\n"), "Valve's library's interfaces");
    path(file, sizeof(file), "%s/Binaries/Win64/steam_settings/configs.main.ini", game);
    CHECK(file_holds_text(file, "offline=1\ndisable_networking=1\n"), "offline");
    path(file, sizeof(file), "%s/Binaries/Win64/steam_settings/configs.app.ini", game);
    CHECK(file_holds_text(file, "unlock_all=0\n"), "no DLC it doesn't have");
    /* What a report says of it: the emulator in place, the app ID and where from, no DLC listed,
     * another stand-in's file and Steam's own install file in the folder. */
    {
        char summary[PC5_ERROR * 4];
        path(file, sizeof(file), "%s/platform/steam/coldloader.dll", game);
        write_text(file, "x");
        path(from, sizeof(from), "%s/installscript.vdf", game);
        write_text(from, "\"InstallScript\" { }\n");
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 1, 0, summary, sizeof(summary)), "checked");
        path(dll, sizeof(dll), "%s/prefixes/steamgame/pc5/steam-check.txt", root_steam);
        CHECK(file_holds_text(dll, "  Steam emulator setting: Auto\n") &&
                  file_holds_text(dll, "  Steam's DRM (SteamStub) in the program: no\n") &&
                  file_holds_text(dll, "  Binaries/Win64/steam_api64.dll: PC5's Steam emulator, Valve's kept beside it\n") &&
                  file_holds_text(dll, "  App ID the emulator has: 480 (Binaries/Win64/steam_api64.dll's steam_settings)\n") &&
                  file_holds_text(dll, "  DLC for Binaries/Win64/steam_api64.dll: 0 listed, unlock_all=0\n") &&
                  file_holds_text(dll, "  Other Steam stand-ins' or fixes' files: platform/steam/coldloader.dll\n") &&
                  file_holds_text(dll, "  Steam's own install files: installscript.vdf\n"),
              "the report's lines");
        CHECK(!strncmp(summary, "Steam emulator setting: Auto | Steam's DRM", 42) && !strchr(summary, '\n'),
              "its summary in a line: %s", summary);
        unlink(file);
        unlink(from);
        /* Without an app ID anywhere, and with Off: said so. */
        path(file, sizeof(file), "%s/Binaries/Win64/steam_settings/steam_appid.txt", game);
        path(from, sizeof(from), "%s/steam_appid.txt", game);
        Pc5Buf id = { 0 };
        pc5_read_file(from, &id, 4096);
        unlink(file);
        unlink(from);
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 0, 1, summary, sizeof(summary)) &&
                  file_holds_text(dll, "  App ID the emulator has: none (no steam_appid.txt in the game's folder)\n") &&
                  file_holds_text(dll, "  Steam emulator setting: Off\n") &&
                  file_holds_text(dll, "  Steam's DRM (SteamStub) in the program: yes, so PC5 didn't start it\n") &&
                  file_holds_text(dll, "  Other Steam stand-ins' or fixes' files: none\n"),
              "no app ID, Off, SteamStub");
        /* A copy from the Steam app: no steam_appid.txt, but PC5 knows the game's ID (its cover's,
         * pc5_identity.h): the emulator gets it, and a report says where it came from. */
        Pc5Identity known;
        memset(&known, 0, sizeof(known));
        known.steam_appid = 480;
        pc5_copy(known.source, sizeof(known.source), "installscript.vdf");
        CHECK(!pc5_identity_write(root_steam, "steamgame", &known), "its ID kept");
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) >= 0 &&
                  file_is(file, "480\n"),
              "the emulator has the ID PC5 knows: %s", error);
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 1, 0, summary, sizeof(summary)) &&
                  file_holds_text(dll, "  App ID the emulator has: 480 (PC5 gave it: no steam_appid.txt in the game's "
                                       "folder; found in installscript.vdf)\n"),
              "a report says PC5 gave it");
        known.steam_appid = 730;
        pc5_copy(known.source, sizeof(known.source), "you");
        pc5_identity_write(root_steam, "steamgame", &known);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) >= 0 &&
                  file_is(file, "730\n"),
              "another ID given on the web page: the emulator's changes too");
        write_text(file, "999\n");
        known.steam_appid = 440;
        pc5_identity_write(root_steam, "steamgame", &known);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) >= 0 &&
                  file_is(file, "999\n"),
              "one the player wrote there stays");
        unlink(file);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 0, error, sizeof(error)) >= 0 && !pc5_exists(file),
              "Off: none given");
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) >= 0, "Auto again");
        path(from, sizeof(from), "%s/prefixes/steamgame/pc5/identity.txt", root_steam);
        unlink(from);
        path(from, sizeof(from), "%s/prefixes/steamgame/pc5/steam-appid.txt", root_steam);
        unlink(from);
        path(from, sizeof(from), "%s/steam_appid.txt", game);
        unlink(file);
        write_text(from, (const char *)id.data);
        pc5_buf_free(&id);
        write_text(file, "480\n");
        path(dll, sizeof(dll), "%s/Binaries/Win64/steam_api64.dll", game);
    }
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 0, "again: nothing to do");
    /* An earlier PC5's emulator: the app's in its place. */
    write_text(dll, "an earlier gbe_fork");
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 1, "an earlier emulator updated");
    path(file, sizeof(file), "%s/pc5/steam/steam_api64.dll", app);
    CHECK(same_files(dll, file), "the app's emulator now");
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 0, error, sizeof(error)) == 1, "Off: Valve's back");
    Pc5Buf back = { 0 };
    CHECK(!pc5_read_file(dll, &back, 64u << 20) && back.len == valve.len && !memcmp(back.data, valve.data, back.len),
          "Valve's in its place again");
    pc5_buf_free(&back);
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 0, error, sizeof(error)) == 0, "off again: nothing");
    pc5_buf_free(&valve);
    /* Without the emulator in the app: said, nothing changed. */
    path(file, sizeof(file), "%s/nowhere", base);
    CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, file, 1, error, sizeof(error)) == -1 && error[0],
          "no emulator: %s", error);
    /* Why Valve's library stayed, in a report (#1168): what failed, or the game's own stand-in
     * (even one in a folder deeper than the report's look at the folder), and nothing once the
     * emulator is in its place. */
    {
        char summary[PC5_ERROR * 4], check[PC5_PATH], marker[PC5_PATH];
        path(check, sizeof(check), "%s/prefixes/steamgame/pc5/steam-check.txt", root_steam);
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 1, 0, summary, sizeof(summary)) &&
                  file_holds_text(check, "  Binaries/Win64/steam_api64.dll: Valve's: the emulator isn't in its place") &&
                  file_holds_text(check, "  Why the emulator isn't in its place: This PC5 has no Steam emulator (pc5/steam).\n"),
              "what failed, said");
        path(marker, sizeof(marker), "%s/Binaries/Win64/steam_emu.ini", game);
        write_text(marker, "[Settings]\n");
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 0, "a stand-in: left as it is");
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 1, 0, summary, sizeof(summary)) &&
                  file_holds_text(check, "  Why the emulator isn't in its place: the game has a Steam stand-in of its own, so PC5 "
                                         "left its Steam as it was (steam_emu.ini beside Binaries/Win64/steam_api64.dll)\n"),
              "the stand-in's file, said");
        unlink(marker);
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 1, error, sizeof(error)) == 1, "without it: the emulator");
        CHECK(!pc5_steam_check_keep(root_steam, "steamgame", game, program, 1, 0, summary, sizeof(summary)) &&
                  !file_holds_text(check, "Why the emulator") && !pc5_exists(marker),
              "in its place: no why");
        CHECK(pc5_steam_prepare(root_steam, "steamgame", game, program, app, 0, error, sizeof(error)) == 1, "Off again");
    }
    /* SteamStub: the wrapper's section. */
    CHECK(!pc5_steam_stub(program), "a program without SteamStub");
    path(from, sizeof(from), "%s/game64.exe", programs);
    path(file, sizeof(file), "%s/stub.exe", base);
    pe_variant(from, file, NULL, NULL, 0, ".bind");
    CHECK(pc5_steam_stub(file), "one wrapped in it");
    path(from, sizeof(from), "%s/game32.exe", programs);
    pe_variant(from, file, NULL, NULL, 0, ".bind");
    CHECK(pc5_steam_stub(file), "a 32-bit one too");
    /* The wrapper taken off (Steamless) with its section kept: the program starts in its own code,
     * so it isn't wrapped. Here the first section is named back and the second one is .bind. */
    {
        Pc5Buf data = { 0 };
        CHECK(!pc5_read_file(file, &data, 64u << 20), "the 32-bit one read");
        uint8_t *p = data.data;
        uint32_t lfanew = (uint32_t)(p[0x3c] | p[0x3d] << 8 | p[0x3e] << 16 | (uint32_t)p[0x3f] << 24);
        uint32_t table = lfanew + 24 + (uint32_t)(p[lfanew + 20] | p[lfanew + 21] << 8);
        uint32_t sections = (uint32_t)(p[lfanew + 6] | p[lfanew + 7] << 8);
        if (sections > 1) {
            memcpy(p + table, ".text\0\0\0", 8);
            memcpy(p + table + 40, ".bind\0\0\0", 8);
            pc5_write_file(file, data.data, data.len);
        }
        pc5_buf_free(&data);
        CHECK(sections > 1 && !pc5_steam_stub(file), "a .bind section it doesn't start in: not wrapped");
    }
    /* A copy without Steam's library (an antivirus on a PC deleted it): its program imports it,
     * so the emulator is put there as PC5's, and Off takes it away again. */
    {
        char lone[PC5_PATH], exe[PC5_PATH], put[PC5_PATH], mark[PC5_PATH], summary[PC5_ERROR * 4];
        path(lone, sizeof(lone), "%s/lone", base);
        path(exe, sizeof(exe), "%s/Binaries/Win32/Lone.exe", lone);
        path(from, sizeof(from), "%s/steam64.exe", programs);
        copy_file(from, exe);
        path(put, sizeof(put), "%s/Binaries/Win32/steam_api64.dll", lone);
        path(mark, sizeof(mark), "%s.pc5-added", put);
        /* Another stand-in elsewhere in the folder (a copy's own, to copy over the game's) isn't
         * the one the program loads: the emulator still put beside it. */
        path(file, sizeof(file), "%s/Wrapper/SinglePlayer/Binaries/Win32/steam_api.dll", lone);
        write_text(file, "not Valve's\n");
        CHECK(pc5_steam_prepare(root_steam, "lone", lone, exe, app, 1, error, sizeof(error)) == 1 && pc5_is_file(mark),
              "the emulator put there: %s", error);
        CHECK(file_holds_text(file, "not Valve's\n"), "the other stand-in left alone");
        path(file, sizeof(file), "%s/pc5/steam/steam_api64.dll", app);
        CHECK(same_files(put, file), "as the app's");
        path(file, sizeof(file), "%s/Binaries/Win32/steam_settings/configs.main.ini", lone);
        CHECK(file_holds_text(file, "offline=1\n"), "with its settings");
        CHECK(pc5_steam_prepare(root_steam, "lone", lone, exe, app, 1, error, sizeof(error)) == 0, "again: nothing to do");
        CHECK(!pc5_steam_check_keep(root_steam, "lone", lone, exe, 1, 0, summary, sizeof(summary)) &&
                  strstr(summary, "Binaries/Win32/steam_api64.dll: PC5's Steam emulator, put there: the game's copy had no "
                                  "Steam library"),
              "a report says so: %s", summary);
        CHECK(pc5_steam_prepare(root_steam, "lone", lone, exe, app, 0, error, sizeof(error)) == 1 && !pc5_exists(put) &&
                  !pc5_exists(mark),
              "Off: taken away");
        /* One of its own (any case) beside the program: nothing put there. */
        path(file, sizeof(file), "%s/Binaries/Win32/Steam_API64.DLL", lone);
        path(from, sizeof(from), "%s/engine.dll", programs);
        pe_variant(from, file, "Valve", "SteamUser021", 13, NULL);
        CHECK(pc5_steam_prepare(root_steam, "lone", lone, exe, app, 1, error, sizeof(error)) >= 0 && !pc5_exists(mark),
              "the game's own: none put there");
        /* A program that doesn't import it (one that only delay-loads it, as an Unreal Engine game
         * from another store does, is read as not importing it): one 2.3.4 put there is taken away. */
        path(file, sizeof(file), "%s/Binaries/Win32/Steam_API64.DLL", lone);
        unlink(file);
        path(from, sizeof(from), "%s/game64.exe", programs);
        copy_file(from, exe);
        path(from, sizeof(from), "%s/pc5/steam/steam_api64.dll", app);
        copy_file(from, put);
        write_text(mark, "PC5 put its Steam emulator here\n");
        path(file, sizeof(file), "%s/prefixes/lone/pc5/steam.txt", root_steam);
        unlink(file);
        CHECK(pc5_steam_prepare(root_steam, "lone", lone, exe, app, 1, error, sizeof(error)) == 1 && !pc5_exists(put) &&
                  !pc5_exists(mark),
              "one put there before: taken away: %s", error);
        /* A program that doesn't import it: nothing either. */
        unlink(file);
        path(from, sizeof(from), "%s/game64.exe", programs);
        copy_file(from, exe);
        CHECK(pc5_steam_prepare(root_steam, "lone", lone, exe, app, 1, error, sizeof(error)) == 0 && !pc5_exists(put),
              "no Steam: nothing put there");
    }
    /* Its menu's setting. */
    Pc5Controls controls;
    pc5_controls_load(root_steam, "steamgame", &controls);
    CHECK(!controls.steam_off, "Auto by default");
    controls.steam_off = 1;
    pc5_controls_save(root_steam, "steamgame", &controls);
    pc5_controls_load(root_steam, "steamgame", &controls);
    CHECK(controls.steam_off, "Off kept");
    CHECK(!controls.direct_syscalls, "Direct system calls Off by default");
    controls.direct_syscalls = 1;
    pc5_controls_save(root_steam, "steamgame", &controls);
    pc5_controls_load(root_steam, "steamgame", &controls);
    CHECK(controls.direct_syscalls && controls.steam_off, "On kept, beside the Steam emulator's Off");
    CHECK(controls.read_files == 0, "Read data files Off by default");
    for (int choice = 1; choice >= 0; choice--) {
        controls.read_files = choice;
        pc5_controls_save(root_steam, "steamgame", &controls);
        pc5_controls_load(root_steam, "steamgame", &controls);
        CHECK(controls.read_files == choice, "Read data files On and Off kept");
    }
    controls.read_files = 0;
    pc5_controls_save(root_steam, "steamgame", &controls);
    CHECK(controls.cpu_cores == 0, "CPU cores All by default");
    controls.cpu_cores = 4;
    pc5_controls_save(root_steam, "steamgame", &controls);
    pc5_controls_load(root_steam, "steamgame", &controls);
    CHECK(controls.cpu_cores == 4, "CPU cores 4 kept");
    controls.cpu_cores = 6;
    pc5_controls_save(root_steam, "steamgame", &controls);
    pc5_controls_load(root_steam, "steamgame", &controls);
    CHECK(controls.cpu_cores == 6, "CPU cores 6 kept");
    controls.cpu_cores = 8;
    pc5_controls_save(root_steam, "steamgame", &controls);
    pc5_controls_load(root_steam, "steamgame", &controls);
    CHECK(controls.cpu_cores == 8, "CPU cores 8 kept");
    /* Deep UE5 plugin path (8 levels down, as in Bodycam's SteamCorePro_5.5). */
    {
        char deep_game[PC5_PATH], deep_exe[PC5_PATH], deep_dll[PC5_PATH];
        char deep_found[PC5_STEAM_DLLS][PC5_PATH];
        path(deep_game, sizeof(deep_game), "%s/deep-ue5", root_steam);
        path(deep_exe, sizeof(deep_exe), "%s/Bodycam/Binaries/Win64/Bodycam-Win64-Shipping.exe", deep_game);
        path(deep_dll, sizeof(deep_dll),
             "%s/Bodycam/Plugins/SteamCorePro_5.5/Source/ThirdParty/SteamLibrary/redistributable_bin/Win64/steam_api64.dll",
             deep_game);
        write_text(deep_exe, "MZ");
        write_text(deep_dll, "MZ");
        CHECK(pc5_steam_find(root_steam, "deep-ue5", deep_game, deep_exe, deep_found, PC5_STEAM_DLLS) == 1 &&
                  !strcmp(deep_found[0],
                          "Bodycam/Plugins/SteamCorePro_5.5/Source/ThirdParty/SteamLibrary/redistributable_bin/Win64/steam_api64.dll"),
              "UE5 plugin steam_api64.dll found 8 levels deep");
    }
    /* More files in one folder than the search's limit (Path of Exile 2 has 66,242): the library
     * beside that folder and one in a later folder are found, and an earlier search's note that
     * found none is not trusted. */
    {
        char many[PC5_PATH], many_exe[PC5_PATH], big[PC5_PATH], note[96], name[16] = "";
        char many_found[PC5_STEAM_DLLS][PC5_PATH];
        struct stat st;
        path(many, sizeof(many), "%s/many-files", root_steam);
        path(many_exe, sizeof(many_exe), "%s/Game.exe", many);
        path(file, sizeof(file), "%s/steam_api64.dll", many);
        write_text(many_exe, "MZ");
        write_text(file, "MZ");
        /* The files go in a folder the listing gives before the library. */
        for (int i = 0; i < 64 && !name[0]; i++) {
            char candidate[16];
            snprintf(candidate, sizeof(candidate), "data%02d", i);
            path(big, sizeof(big), "%s/%s", many, candidate);
            pc5_mkdirs(big);
            if (listed_before(many, candidate, "steam_api64.dll")) pc5_copy(name, sizeof(name), candidate);
        }
        CHECK(name[0], "a folder listed before the library");
        path(big, sizeof(big), "%s/%s", many, name);
        for (int i = 0; i < 40001; i++) {
            path(file, sizeof(file), "%s/%05d.bin", big, i);
            int fd = open(file, O_WRONLY | O_CREAT, 0644);
            if (fd < 0) { fprintf(stderr, "can't write %s\n", file); exit(2); }
            close(fd);
        }
        path(file, sizeof(file), "%s/Plugins/steam_api.dll", many);
        write_text(file, "MZ");
        CHECK(!stat(many_exe, &st), "the program");
        snprintf(note, sizeof(note), "program %lld %lld\n", (long long)st.st_size, (long long)st.st_mtime);
        path(file, sizeof(file), "%s/prefixes/many-files/pc5/steam.txt", root_steam);
        write_text(file, note);
        CHECK(pc5_steam_find(root_steam, "many-files", many, many_exe, many_found, PC5_STEAM_DLLS) == 2 &&
                  !strcmp(many_found[0], "steam_api64.dll") && !strcmp(many_found[1], "Plugins/steam_api.dll"),
              "libraries found beside and after a folder of 40,001 files");
    }
}

/* An old Unity game: its program imports OpenGL, names d3d9.dll and has its _Data folder
 * beside it, so it draws with Direct3D 9; without the folder, or with Direct3D imported, nothing
 * changes. */
static void test_unity_direct3d(void)
{
    char dir[PC5_PATH], exe[PC5_PATH], from[PC5_PATH], data[PC5_PATH];
    Pc5PeInfo pe;
    static const char names[] = "d3d9.dll";

    path(dir, sizeof(dir), "%s/unity", work);
    path(exe, sizeof(exe), "%s/Old Game.exe", dir);
    path(from, sizeof(from), "%s/gl32.exe", programs);
    pe_variant(from, exe, NULL, names, sizeof(names), NULL);
    CHECK(!pc5_pe_read(exe, &pe) && (pe.imports & PC5_IMPORT_DRAWING) == PC5_IMPORT_OPENGL, "it imports OpenGL alone");
    CHECK(!pc5_pe_unity_direct3d(exe, pe.imports), "no _Data folder: not Unity's");
    path(data, sizeof(data), "%s/Old Game_Data", dir);
    pc5_mkdirs(data);
    uint32_t added = pc5_pe_unity_direct3d(exe, pe.imports);
    CHECK(added == PC5_IMPORT_D3D9 && pc5_api_from_imports(pe.imports | added) == PC5_API_D3D9,
          "Unity's: Direct3D 9: %#x", (unsigned)added);
    CHECK(!pc5_pe_unity_direct3d(exe, PC5_IMPORT_OPENGL | PC5_IMPORT_D3D11), "Direct3D imported: as it was");

    /* A newer Unity game: its program imports nothing that draws, and UnityPlayer.dll beside it
     * names d3d11.dll (it imports OpenGL, and a D3D12 folder may be beside it too): Direct3D 11. */
    static const char player_names[] = "d3d11.dll\0d3d12.dll";
    char player[PC5_PATH];
    path(dir, sizeof(dir), "%s/unity2", work);
    path(exe, sizeof(exe), "%s/New Game.exe", dir);
    path(from, sizeof(from), "%s/launcher.exe", programs);
    copy_file(from, exe);
    CHECK(!pc5_pe_read(exe, &pe) && !(pe.imports & PC5_IMPORT_DRAWING), "its program draws with nothing");
    path(data, sizeof(data), "%s/New Game_Data", dir);
    pc5_mkdirs(data);
    CHECK(!pc5_pe_unity_direct3d(exe, pe.imports), "no UnityPlayer.dll: not Unity's");
    path(player, sizeof(player), "%s/UnityPlayer.dll", dir);
    path(from, sizeof(from), "%s/gl32.exe", programs);
    pe_variant(from, player, NULL, player_names, sizeof(player_names), NULL);
    added = pc5_pe_unity_direct3d(exe, pe.imports);
    CHECK(added == PC5_IMPORT_D3D11 && pc5_api_from_imports(pe.imports | added) == PC5_API_D3D11,
          "Unity's player beside it: Direct3D 11: %#x", (unsigned)added);
    path(from, sizeof(from), "%s/gl32.exe", programs);
    copy_file(from, player);
    CHECK(!pc5_pe_unity_direct3d(exe, pe.imports), "a player that names no Direct3D 11: as it was");
}

/* Starting a game: its PhysX installed the first time, the Steam emulator in place, the game's
 * Steam emulator row, and a program in SteamStub refused with why. */
static void test_launch_extras(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, fake_log, fake_notify, fake_time, 0, NULL,
                             fake_sound, fake_keyboard_open_text, fake_keyboard_state_text, fake_keyboard_close_text, NULL, NULL };
    const char *roots[] = { usb, NULL };
    Pc5UiConfig config = { root, template_prefix, fonts, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0, NULL };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    char game[PC5_PATH], file[PC5_PATH], from[PC5_PATH], dll[PC5_PATH], program[PC5_PATH], saved[PC5_PATH];
    Pc5Library library;

    pc5_library_load(root, &library);
    int neon = pc5_library_find(&library, "neondrift");
    CHECK(neon >= 0 && !pc5_game_folder(root, "neondrift", game, sizeof(game)) &&
          !pc5_game_program(root, "neondrift", program, sizeof(program)), "the game to start");
    if (neon < 0) return;
    path(from, sizeof(from), "%s/msi/physx.msi", work);
    path(file, sizeof(file), "%s/_CommonRedist/PhysX/PhysX-SystemSoftware.msi", game);
    copy_file(from, file);
    path(from, sizeof(from), "%s/msi/ext.cab", work);
    path(file, sizeof(file), "%s/_CommonRedist/PhysX/ext.cab", game);
    copy_file(from, file);
    path(from, sizeof(from), "%s/engine.dll", programs);
    path(dll, sizeof(dll), "%s/steam_api64.dll", game);
    pe_variant(from, dll, "Valve", "SteamUser021", 13, NULL);
    path(file, sizeof(file), "%s/app0/pc5/steam/steam_api64.dll", work);
    write_text(file, "gbe_fork 64-bit stand-in");

    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    until_screen(ui, "library", &canvas);
    for (int i = 0; i < 10; i++) press(ui, PC5_KEY_LEFT, &canvas);
    for (int i = 0; i < neon; i++) press(ui, PC5_KEY_RIGHT, &canvas);
    int plays = console.plays;
    frames(ui, 0, PC5_KEY_ACCEPT, 1, &canvas);   /* Play: "Starting", then the busy line */
    frames(ui, 0, 0, 1, &canvas);
    CHECK(!strcmp(pc5_ui_screen(ui), "launch") && console.plays == plays, "PhysX first: %s", pc5_ui_screen(ui));
    save_shot(&canvas, "launch-redist");
    CHECK(!cuts_after(ui, 0, &canvas), "the busy line: no text cut short");
    frames(ui, 0, 0, 34, &canvas);
    CHECK(console.plays == plays + 1, "then started: %d", console.plays);
    path(file, sizeof(file), "%s/prefixes/neondrift/drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/Common/PhysXLoader.dll", root);
    CHECK(pc5_is_file(file), "PhysX installed the first time");
    path(file, sizeof(file), "%s/app0/pc5/steam/steam_api64.dll", work);
    CHECK(same_files(dll, file), "the Steam emulator in place of Valve's");
    until_screen(ui, "message", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);

    /* Its menu: Manage has the Steam emulator, after Change program: Auto, PC5's, Off; Off puts
     * Valve's back. */
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    for (int i = 0; i < 40; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Manage, the last row */
    press(ui, PC5_KEY_ACCEPT, &canvas);
    press(ui, PC5_KEY_DOWN, &canvas);        /* Steam emulator */
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "game-menu-steam");
    CHECK(!cuts_after(ui, 0, &canvas), "its row: no text cut short");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("neondrift", "steam_emulator = pc5\n"), "PC5's");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(controls_has("neondrift", "steam_emulator = off\n"), "Off");
    press(ui, PC5_KEY_TRIANGLE, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* Play: once, nothing to install now */
    frames(ui, 0, 0, 34, &canvas);
    CHECK(console.plays == plays + 2, "started again: %d", console.plays);
    path(file, sizeof(file), "%s.pc5-valve", dll);
    CHECK(!pc5_exists(file), "Valve's library back");
    until_screen(ui, "message", &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);

    /* A program in SteamStub: not started, and why. */
    path(saved, sizeof(saved), "%s.saved", program);
    copy_file(program, saved);
    path(from, sizeof(from), "%s/game64.exe", programs);
    pe_variant(from, program, NULL, NULL, 0, ".bind");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    frames(ui, 0, 0, 4, &canvas);
    CHECK(console.plays == plays + 2 && !strcmp(pc5_ui_screen(ui), "message"), "SteamStub: not started: %s",
          pc5_ui_screen(ui));
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "launch-steamstub");
    press(ui, PC5_KEY_ACCEPT, &canvas);
    rename(saved, program);
    /* What was added for this test, taken out again. */
    char command[4 * PC5_PATH];
    snprintf(command, sizeof(command), "rm -rf '%s/_CommonRedist' '%s' '%s/steam_settings'", game, dll, game);
    run(command);
    pc5_ui_destroy(ui);
    pc5_free(canvas.px);
}


/* ---- languages (pc5_i18n.h) ----------------------------------------------------------------- */

static int language_logs, language_left_out;
static void language_log(void *context, const char *line)
{
    (void)context;
    language_logs++;
    language_left_out += strstr(line, "left out") != NULL;
}

static void test_language(const char *fonts_path)
{
    char dir[PC5_PATH], file[PC5_PATH], out[256];
    int rejected = -1;

    /* The .po reader: the header, comments, multi-line strings, escapes, msgctxt, CRLF and a BOM;
     * fuzzy, obsolete, plural and untranslated entries give English. */
    static const char po[] =
        "\xef\xbb\xbf# A translator's comment\r\n"
        "msgid \"\"\r\nmsgstr \"\"\r\n\"Language: de\\n\"\r\n\"Content-Type: text/plain; charset=UTF-8\\n\"\r\n\r\n"
        "#. TRANSLATORS: a tab\n#: title/pc5_ui.c:57\nmsgid \"Settings\"\nmsgstr \"Einstellungen\"\n\n"
        "msgid \"\"\n\"Two \"\n\"lines\"\nmsgstr \"\"\n\"Zwei\\n\"\n\"Zeilen \\\"so\\\" \\\\ \\t\\101\"\n\n"
        "#, fuzzy\nmsgid \"Back\"\nmsgstr \"Zur\\u00fcck\"\n\n"
        "msgid \"Play\"\nmsgstr \"\"\n\n"
        "msgid \"%d game\"\nmsgid_plural \"%d games\"\nmsgstr[0] \"%d Spiel\"\nmsgstr[1] \"%d Spiele\"\n\n"
        "msgctxt \"web\"\nmsgid \"Settings\"\nmsgstr \"Web-Einstellungen\"\n\n"
        "#, c-format\nmsgid \"Delete %d items?\"\nmsgstr \"%1$d Elemente l\xc3\xb6schen?\"\n\n"
        "#, c-format\nmsgid \"%s of %s\"\nmsgstr \"%2$s von %1$s\"\n\n"
        "#, c-format\nmsgid \"%s needs %d MB\"\nmsgstr \"%d MB f\xc3\xbcr %s\"\n\n"            /* the wrong order: left out */
        "#, c-format\nmsgid \"Starting %s\"\nmsgstr \"%s %s startet\"\n\n"                    /* one too many: left out */
        "#, c-format\nmsgid \"Copying %s\"\nmsgstr \"Kopiere %n\"\n\n"                         /* %n: never */
        "msgid \"Half\"\nmsgstr \"Halb\"\n"
        "#~ msgid \"Old\"\n#~ msgstr \"Alt\"\n";
    language_logs = language_left_out = 0;
    Pc5Catalog *catalog = pc5_catalog_parse(po, sizeof(po) - 1, language_log, NULL, &rejected);
    CHECK(catalog != NULL, "the catalog read");
    if (catalog) {
        const char *two = pc5_catalog_get(catalog, NULL, "Two lines");
        CHECK(!strcmp(pc5_catalog_get(catalog, NULL, "Settings") ? pc5_catalog_get(catalog, NULL, "Settings") : "",
                      "Einstellungen"), "a translation");
        CHECK(two && !strcmp(two, "Zwei\nZeilen \"so\" \\ \tA"), "multi-line, with escapes: [%s]", two ? two : "(none)");
        CHECK(!pc5_catalog_get(catalog, NULL, "Back") && !pc5_catalog_get(catalog, NULL, "Play") &&
              !pc5_catalog_get(catalog, NULL, "%d game") && !pc5_catalog_get(catalog, NULL, "Old") &&
              !pc5_catalog_get(catalog, NULL, ""), "fuzzy, empty, plural, obsolete and the header: English");
        CHECK(pc5_catalog_get(catalog, "web", "Settings") && !strcmp(pc5_catalog_get(catalog, "web", "Settings"), "Web-Einstellungen"),
              "msgctxt keeps its own");
        CHECK(pc5_catalog_get(catalog, NULL, "Delete %d items?") && pc5_catalog_get(catalog, NULL, "%s of %s"),
              "formats with positions kept");
        CHECK(!pc5_catalog_get(catalog, NULL, "%s needs %d MB") && !pc5_catalog_get(catalog, NULL, "Starting %s") &&
              !pc5_catalog_get(catalog, NULL, "Copying %s") && rejected == 3 && language_left_out == 3,
              "formats unlike the English's left out, each logged: %d, %d logged", rejected, language_left_out);
        CHECK(pc5_catalog_get(catalog, NULL, "Half") && pc5_catalog_size(catalog) == 6, "the last entry, with no blank line: %d",
              pc5_catalog_size(catalog));
        pc5_catalog_free(catalog);
    }
    CHECK(pc5_format_matches("%d of %s", "%2$s: %1$d") && pc5_format_matches("%u%%", "%u %%") &&
          pc5_format_matches("%.120s in %s", "%s, %.40s") && pc5_format_matches("Off", "Aus") &&
          !pc5_format_matches("%d of %s", "%s %d") && !pc5_format_matches("%s", "%d") && !pc5_format_matches("%s", "%s %s") &&
          !pc5_format_matches("%s %s", "%1$s") && !pc5_format_matches("%s %s", "%1$s %s") && !pc5_format_matches("%llu", "%lu") &&
          !pc5_format_matches("%s", "%3$s") && !pc5_format_matches("%s", "%n"), "formats compared as pc5_tf needs them");

    /* The console's languages, as SCE_SYSTEM_PARAM_LANG numbers them. */
    {
        static const struct { int id; const char *code; } table[] = {
            { 0, "ja" }, { 1, "en" }, { 2, "fr" }, { 3, "es" }, { 4, "de" }, { 5, "it" }, { 6, "nl" }, { 7, "pt-PT" }, { 8, "ru" },
            { 9, "ko" }, { 10, "zh-Hant" }, { 11, "zh-Hans" }, { 12, "fi" }, { 13, "sv" }, { 14, "da" }, { 15, "no" }, { 16, "pl" },
            { 17, "pt-BR" }, { 18, "en" }, { 19, "tr" }, { 20, "es-419" }, { 21, "ar" }, { 22, "fr-CA" }, { 23, "cs" }, { 24, "hu" },
            { 25, "el" }, { 26, "ro" }, { 27, "en" }, { 28, "vi" }, { 29, "id" }, { 30, "uk" },
        };
        int right = 0;
        for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
            const char *code = pc5_language_of_console(table[i].id);
            right += code && !strcmp(code, table[i].code) && pc5_language_find(code) >= 0;
        }
        CHECK(right == 31 && !pc5_language_of_console(-1) && !pc5_language_of_console(31), "the console's languages: %d right", right);
        CHECK(pc5_language_count() == 29 && !strcmp(pc5_language(0)->code, "en") && pc5_language_find("ar") > 0 &&
              pc5_language_find("th") < 0 && pc5_language_find("PT-br") == pc5_language_find("pt-BR"), "PC5's languages");
        CHECK(!strcmp(pc5_language_choose("", "de"), "de") && !strcmp(pc5_language_choose("system", "ja"), "ja") &&
              !strcmp(pc5_language_choose("fr", "de"), "fr") && !strcmp(pc5_language_choose("xx", "de"), "de") &&
              !strcmp(pc5_language_choose("", NULL), "en") && !strcmp(pc5_language_choose(NULL, "ar"), "ar"),
              "the setting over the console's");
        /* A USB keyboard's layout: the console's (English (UK) gb, French fr, Ukrainian ua, Japanese
           and unknown us); PC5's own language over it, with the console's variant of the same one. */
        CHECK(!strcmp(pc5_keyboard_layout("", 18), "gb") && !strcmp(pc5_keyboard_layout("system", 2), "fr") &&
              !strcmp(pc5_keyboard_layout(NULL, 30), "ua") && !strcmp(pc5_keyboard_layout("", 0), "us") &&
              !strcmp(pc5_keyboard_layout("", 1), "us") && !strcmp(pc5_keyboard_layout("", -1), "us") &&
              !strcmp(pc5_keyboard_layout("", 99), "us") && !strcmp(pc5_keyboard_layout("de", 1), "de") &&
              !strcmp(pc5_keyboard_layout("en", 18), "gb") && !strcmp(pc5_keyboard_layout("en", 2), "us") &&
              !strcmp(pc5_keyboard_layout("fr", 22), "ca") && !strcmp(pc5_keyboard_layout("es", 20), "latam") &&
              !strcmp(pc5_keyboard_layout("pt-BR", 7), "br") && !strcmp(pc5_keyboard_layout("ja", 2), "us") &&
              !strcmp(pc5_keyboard_layout("el", -1), "gr"),
              "the keyboard's layout");
    }

    /* A language in use: its text, its fallback's, English for the rest, and formats in its order. */
    path(dir, sizeof(dir), "%s/i18n/lang", work);
    path(file, sizeof(file), "%s/de.po", dir);
    write_text(file, po);
    path(file, sizeof(file), "%s/es.po", dir);
    write_text(file, "msgid \"Settings\"\nmsgstr \"Ajustes\"\n\nmsgid \"Language\"\nmsgstr \"Idioma\"\n");
    path(file, sizeof(file), "%s/es-419.po", dir);
    write_text(file, "msgid \"Language\"\nmsgstr \"Lenguaje\"\n\n"
                     "#, c-format\nmsgid \"PC5 can't write its notes: %s.\"\nmsgstr \"PC5 no puede escribir sus notas: %s.\"\n\n"
                     "#, c-format\nmsgid \"%s Nothing was kept.\"\nmsgstr \"%s No se guard\xc3\xb3 nada.\"\n\n"
                     "msgid \"PC5 is out of memory.\"\nmsgstr \"PC5 no tiene memoria.\"\n");
    CHECK(pc5_i18n_use(dir, "de", language_log, NULL) == 6 && !strcmp(pc5_i18n_code(), "de"), "German in use");
    CHECK(!strcmp(T("Settings"), "Einstellungen") && !strcmp(T("Play"), "Play") && !strcmp(T("Not in the file"), "Not in the file") &&
          !strcmp(pc5_trc("web", "Settings"), "Web-Einstellungen"), "T(): the translation, or English");
    pc5_tf(out, sizeof(out), "Delete %d items?", 7);
    CHECK(!strcmp(out, "7 Elemente l\xc3\xb6schen?"), "pc5_tf: %s", out);
    pc5_tf(out, sizeof(out), "%s of %s", "3 GB", "8 GB");
    CHECK(!strcmp(out, "8 GB von 3 GB"), "pc5_tf in the translation's order: %s", out);
    CHECK(pc5_tf(out, 8, "%s of %s", "123456", "abcdef") == 17 && !strcmp(out, "abcdef "), "cut to fit, its length said: %s", out);
    pc5_tf(out, sizeof(out), "%s needs %d MB", "Neon", 5);
    CHECK(!strcmp(out, "Neon needs 5 MB"), "a format left out: English: %s", out);
    {
        Pc5Buf json = { 0 };
        CHECK(!pc5_i18n_web_json(&json) && !pc5_buf_terminate(&json) &&
              !strcmp((char *)json.data, "{\"lang\":\"de\",\"strings\":{\"Settings\":\"Web-Einstellungen\"}}"),
              "the web page's text: %s", json.data ? (char *)json.data : "");
        pc5_buf_free(&json);
    }
    CHECK(pc5_i18n_use(dir, "es-419", language_log, NULL) == 4 && !strcmp(T("Language"), "Lenguaje") &&
          !strcmp(T("Settings"), "Ajustes"), "Latin American Spanish, with Spain's where it has none");
    /* Text made in English elsewhere (an install's error): its format's translation, the values kept. */
    CHECK(!strcmp(TX("PC5 can't write its notes: No space left on device."), "PC5 no puede escribir sus notas: No space left on device."),
          "an error from its format: %s", TX("PC5 can't write its notes: No space left on device."));
    CHECK(!strcmp(TX("PC5 is out of memory. Nothing was kept."), "PC5 no tiene memoria. No se guard\xc3\xb3 nada."),
          "a sentence and the reason in it: %s", TX("PC5 is out of memory. Nothing was kept."));
    CHECK(!strcmp(TX("Something else entirely."), "Something else entirely."), "nothing like it: as it is");
    CHECK(pc5_i18n_use(dir, "fi", language_log, NULL) == -1 && !strcmp(pc5_i18n_code(), "fi") && !strcmp(T("Settings"), "Settings"),
          "no file for the language: English");
    pc5_i18n_use(dir, "tr", NULL, NULL);
    pc5_upper("caf\xc3\xa9 \xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82 \xce\xac\xce\xbb\xcf\x86\xce\xb1 i \xc8\x99", out, sizeof(out));
    CHECK(!strcmp(out, "CAF\xc3\x89 \xd0\x9f\xd0\xa0\xd0\x98\xd0\x92\xd0\x95\xd0\xa2 \xce\x91\xce\x9b\xce\xa6\xce\x91 \xc4\xb0 \xc8\x98"),
          "capitals: Latin, Cyrillic, Greek without its accents, Turkish's dotted I: %s", out);
    CHECK(pc5_i18n_use(dir, "en", NULL, NULL) == 0 && !strcmp(pc5_i18n_code(), "en") && !strcmp(T("Settings"), "Settings"),
          "back to English");
    pc5_upper("i", out, sizeof(out));
    CHECK(!strcmp(out, "I"), "English's capital I");
    pc5_i18n_end();

    /* The settings keep the language: a code as PC5 has it, or the console's. */
    {
        char settings_root[PC5_PATH];
        Pc5Settings set, back;
        path(settings_root, sizeof(settings_root), "%s/i18n/root", work);
        pc5_settings_default(&set);
        pc5_copy(set.language, sizeof(set.language), "pt-BR");
        CHECK(!pc5_settings_save(settings_root, &set) && !pc5_settings_load(settings_root, &back) && !strcmp(back.language, "pt-BR"),
              "a language saved: %s", back.language);
        path(file, sizeof(file), "%s/pc5/settings.txt", settings_root);
        write_text(file, "language = ZH-hans\n");
        CHECK(!pc5_settings_load(settings_root, &back) && !strcmp(back.language, "zh-Hans"), "its code as PC5 has it: %s", back.language);
        write_text(file, "language = klingon\n");
        CHECK(!pc5_settings_load(settings_root, &back) && !back.language[0], "one PC5 doesn't have: the console's");
        write_text(file, "language = system\n");
        CHECK(!pc5_settings_load(settings_root, &back) && !back.language[0], "system: the console's");
    }

    /* Chinese and Japanese wrap between their characters (not before 。); their letters come from
     * the language's own file beside fonts.bin, when the build made it. */
    {
        Pc5Fonts fonts;
        static const char jp[] = "\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0\xe3\x82\x92\xe3\x82\xa4\xe3\x83\xb3\xe3\x82\xb9\xe3\x83\x88"
                                 "\xe3\x83\xbc\xe3\x83\xab\xe3\x81\x97\xe3\x81\xbe\xe3\x81\x99\xe3\x80\x82\xe3\x82\xb2\xe3\x83\xbc"
                                 "\xe3\x83\xa0\xe3\x82\x92\xe3\x82\xa4\xe3\x83\xb3\xe3\x82\xb9\xe3\x83\x88\xe3\x83\xbc\xe3\x83\xab";
        CHECK(!pc5_fonts_load(&fonts, fonts_path), "fonts.bin read");
        int before = pc5_text_width(&fonts, PC5_FACE_BODY, "\xe3\x82\xb2");   /* ゲ: "?" in fonts.bin */
        CHECK(pc5_text_lines(&fonts, PC5_FACE_BODY, 200, jp) > 1 && pc5_text_lines(&fonts, PC5_FACE_BODY, 200, "Settings") == 1,
              "Japanese wraps without spaces: %d lines", pc5_text_lines(&fonts, PC5_FACE_BODY, 200, jp));
        char extra[PC5_PATH];
        pc5_copy(extra, sizeof(extra), fonts_path);
        *strrchr(extra, '/') = 0;
        pc5_copy(extra + strlen(extra), sizeof(extra) - strlen(extra), "/fonts-ja.bin");
        if (pc5_exists(extra)) {
            CHECK(!pc5_fonts_extra(&fonts, extra) && fonts.extra, "fonts-ja.bin read");
            int after = pc5_text_width(&fonts, PC5_FACE_BODY, "\xe3\x82\xb2");
            int title = pc5_text_width(&fonts, PC5_FACE_TITLE, "\xe3\x82\xb2");
            CHECK(after > before && title > after && pc5_text_width(&fonts, PC5_FACE_HERO, "\xe3\x82\xb2") == title,
                  "its kana: %d wide ('?' was %d), the title face's for game titles' faces", after, before);
            CHECK(!pc5_fonts_extra(&fonts, NULL) && !fonts.extra && pc5_text_width(&fonts, PC5_FACE_BODY, "\xe3\x82\xb2") == before,
                  "and gone again");
        } else {
            printf("test_language: no fonts-ja.bin beside fonts.bin (no Droid Sans Fallback): its letters left out\n");
        }
        CHECK(pc5_fonts_extra(&fonts, "/nonexistent/fonts-ja.bin") == -1 && !fonts.extra, "a missing file: none");
        pc5_fonts_free(&fonts);
    }
}

/* Settings › System › Language: the console's at first, then one chosen, used at once and kept. */
static void test_language_screens(const char *fonts)
{
    FakeConsole console = { 0 };
    FakeNet net = { 0 };
    Pc5Platform platform = { &console, { &net, fake_get, NULL, fake_get_authorized, NULL }, fake_clock, fake_play, fake_log, fake_notify,
                             fake_time, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    const char *roots[] = { usb, NULL };
    char dir[PC5_PATH], file[PC5_PATH], here[PC5_PATH], settings_file[PC5_PATH];
    Pc5Buf bytes = { 0 };

    /* fonts.bin with a lang/ beside it, as the app has them */
    path(dir, sizeof(dir), "%s/i18n-app", work);
    path(here, sizeof(here), "%s/fonts.bin", dir);
    pc5_mkdirs(dir);
    if (!pc5_read_file(fonts, &bytes, 64u << 20)) pc5_write_file(here, bytes.data, bytes.len);
    pc5_buf_free(&bytes);
    path(file, sizeof(file), "%s/lang/de.po", dir);
    write_text(file, "msgid \"Settings\"\nmsgstr \"Einstellungen\"\n\nmsgid \"Language\"\nmsgstr \"Sprache\"\n\n"
                     "msgid \"System default\"\nmsgstr \"Systemstandard\"\n");
    path(file, sizeof(file), "%s/lang/da.po", dir);
    write_text(file, "msgid \"Settings\"\nmsgstr \"Indstillinger\"\n");
    path(file, sizeof(file), "%s/lang/ar.po", dir);
    write_text(file, "msgid \"Settings\"\nmsgstr \"الإعدادات\"\n");
    path(settings_file, sizeof(settings_file), "%s/pc5/settings.txt", root);
    {
        Pc5UpdateMemory memory;
        memset(&memory, 0, sizeof(memory));
        memory.checked = fake_time(NULL, NULL) - 60;
        memory.last.state = PC5_UPDATE_CURRENT;
        pc5_update_save(root, &memory);
    }
    Pc5UiConfig config = { root, template_prefix, here, roots, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0, "de" };
    Pc5Canvas canvas = { pc5_alloc(1920u * 1080u * 4u), 1920, 1080, 1920, 0, 0, 0 };
    Pc5Ui *ui = pc5_ui_create(&config, &platform);
    CHECK(!strcmp(pc5_i18n_code(), "de") && !strcmp(T("Settings"), "Einstellungen"), "the console's German as PC5 opens");
    until_screen(ui, "library", &canvas);
    for (int i = 0; i < 5 && strcmp(pc5_ui_screen(ui), "library"); i++) { press(ui, PC5_KEY_ACCEPT, &canvas); until_screen(ui, "library", &canvas); }
    press(ui, PC5_KEY_OPTIONS, &canvas);
    for (int i = 0; i < 4; i++) press(ui, PC5_KEY_DOWN, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);      /* System */
    for (int i = 0; i < 12; i++) press(ui, PC5_KEY_DOWN, &canvas);   /* Language, the last row */
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "settings-language");
    rows_uncut(ui, &canvas, "System with Language", 0);
    for (int i = 0; i <= pc5_language_find("da"); i++) {
        /* Advance in reading order: Arabic's physical Left advances, not Right. */
        press(ui, !strcmp(pc5_i18n_code(), "ar") ? PC5_KEY_LEFT : PC5_KEY_RIGHT, &canvas);
        if (i == pc5_language_find("ar")) {
            CHECK(!strcmp(pc5_i18n_code(), "ar") && !strcmp(T("Settings"), "الإعدادات"),
                  "Arabic, selected and used immediately");
            press(ui, PC5_KEY_L1, &canvas);
            CHECK(!strcmp(pc5_ui_screen(ui), "library"), "Arabic physical L1 leaves Settings toward Home on its visual left");
            press(ui, PC5_KEY_R1, &canvas);
            CHECK(!strcmp(pc5_ui_screen(ui), "settings"), "Arabic physical R1 returns to Settings on its visual right");
            for (int row = 0; row < 4; row++) press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_ACCEPT, &canvas);
            for (int row = 0; row < 12; row++) press(ui, PC5_KEY_DOWN, &canvas);
            press(ui, PC5_KEY_RIGHT, &canvas);
            CHECK(!strcmp(pc5_i18n_code(), "en"), "Arabic physical Right moves back toward English");
            press(ui, PC5_KEY_RIGHT, &canvas);
            CHECK(!strcmp(pc5_i18n_code(), "ar"), "English physical Right selects Arabic again");
        }
    }
    CHECK(!strcmp(pc5_i18n_code(), "da") && !strcmp(T("Settings"), "Indstillinger") && file_holds_text(settings_file, "language = da\n"),
          "Dansk, used at once and kept: %s", pc5_i18n_code());
    for (int i = 0; i < pc5_language_find("da"); ++i)
        press(ui, !strcmp(pc5_i18n_code(), "ar") ? PC5_KEY_RIGHT : PC5_KEY_LEFT, &canvas);
    CHECK(!strcmp(pc5_i18n_code(), "en") && !strcmp(T("Settings"), "Settings") && file_holds_text(settings_file, "language = en\n"),
          "English, chosen over the console's German: %s", pc5_i18n_code());
    press(ui, PC5_KEY_LEFT, &canvas);
    CHECK(!strcmp(pc5_i18n_code(), "de") && file_holds_text(settings_file, "language = system\n"), "System default: German again");
    press(ui, PC5_KEY_LEFT, &canvas);        /* round to the last, 繁體中文 */
    CHECK(!strcmp(pc5_i18n_code(), "zh-Hant") && !strcmp(T("Settings"), "Settings"), "a language with no file yet: English text");
    /* Keyboard layout, above Language: Auto, or the US one, kept. */
    press(ui, PC5_KEY_UP, &canvas);
    press(ui, PC5_KEY_ACCEPT, &canvas);
    CHECK(file_holds_text(settings_file, "keyboard = us\n"), "Keyboard layout: US");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(file_holds_text(settings_file, "keyboard = auto\n"), "and Auto again");
    press(ui, PC5_KEY_DOWN, &canvas);        /* Language again */
    pc5_ui_draw(ui, &canvas);
    save_shot(&canvas, "settings-language-zh-hant");
    press(ui, PC5_KEY_RIGHT, &canvas);
    CHECK(!strcmp(pc5_i18n_code(), "de"), "and System default again");
    pc5_ui_destroy(ui);
    CHECK(!strcmp(pc5_i18n_code(), "en"), "English once the screens are gone");
    pc5_free(canvas.px);
}


/* GOG (pc5_gog.h): what can be checked without GOG's servers. */
static void test_gog(void)
{
    char out[1200], dir[PC5_PATH], file[PC5_PATH];
    Pc5Buf buf = { 0 };

    /* MD5, RFC 1321's vectors */
    pc5_gog_md5_hex("", 0, out);
    CHECK(!strcmp(out, "d41d8cd98f00b204e9800998ecf8427e"), "MD5 of nothing: %s", out);
    pc5_gog_md5_hex("abc", 3, out);
    CHECK(!strcmp(out, "900150983cd24fb0d6963f7d28e17f72"), "MD5 of abc: %s", out);
    const char *fox = "The quick brown fox jumps over the lazy dog";
    pc5_gog_md5_hex(fox, strlen(fox), out);
    CHECK(!strcmp(out, "9e107d9d372bb6826bd81d3542a419d6"), "MD5 past one block: %s", out);

    /* zlib, as GOG's metas, manifests and chunks are (made by Python's zlib) */
    static const char hex[] = "78daf348cdc9c9d75170f7775754f018016c00f3b54359";
    uint8_t z[32], plain[300];
    size_t zn = strlen(hex) / 2;
    for (size_t i = 0; i < zn; i++) {
        unsigned v;
        sscanf(hex + i * 2, "%2x", &v);
        z[i] = (uint8_t)v;
    }
    long made = pc5_gog_zlib(z, zn, plain, sizeof(plain));
    pc5_gog_md5_hex(plain, made > 0 ? (size_t)made : 0, out);
    CHECK(made == 240 && !strcmp(out, "86eba45dcdaf185a80f1906069fb74fd"), "a zlib stream inflated: %ld %s", made, out);
    CHECK(pc5_gog_zlib(z, zn, plain, 100) < 0, "one bigger than room for it refused");
    z[zn - 1] ^= 1;
    CHECK(pc5_gog_zlib(z, zn, plain, sizeof(plain)) < 0, "a wrong Adler-32 refused");
    CHECK(pc5_gog_zlib(z + 2, zn - 2, plain, sizeof(plain)) < 0, "raw deflate without zlib's header refused");

    /* the code in what the player pastes */
    CHECK(pc5_gog_code_from_paste("https://embed.gog.com/on_login_success?origin=client&code=AbC-123_x.y~z%2B9", out,
                                  sizeof(out)),
          "a decoded '+' isn't a code's character: refused");
    CHECK(!pc5_gog_code_from_paste("  https://embed.gog.com/on_login_success?origin=client&code=AbC-123_x.y~z%2D9#frag \n", out,
                                   sizeof(out)) && !strcmp(out, "AbC-123_x.y~z-9"),
          "the code from GOG's address, percent-decoded: %s", out);
    CHECK(pc5_gog_code_from_paste("https://embed.gog.com.evil/on_login_success?code=abcdefghijklmnop", out, sizeof(out)) &&
          pc5_gog_code_from_paste("https://embed.gog.com:443/on_login_success?code=abcdefghijklmnop", out, sizeof(out)) &&
          pc5_gog_code_from_paste("https://embed.gog.com/on_login_success/x?code=abcdefghijklmnop", out, sizeof(out)) &&
          pc5_gog_code_from_paste("https://embed.gog.com/on_login_success?origin=client#code=abcdefghijklmnop", out, sizeof(out)) &&
          pc5_gog_code_from_paste("https://embed.gog.com/on_login_success?code=", out, sizeof(out)),
          "another host, a port, another path, a code only in the fragment and an empty code refused");
    CHECK(!pc5_gog_code_from_paste("abcdefghijklmnopqrstuvwx", out, sizeof(out)) && !strcmp(out, "abcdefghijklmnopqrstuvwx") &&
          pc5_gog_code_from_paste("short", out, sizeof(out)) && pc5_gog_code_from_paste("has space in it here!", out, sizeof(out)),
          "a code pasted alone taken, a short one or one with other characters not");

    /* paths */
    CHECK(!pc5_gog_path("Data\\Main.pak", out, sizeof(out)) && !strcmp(out, "Data/Main.pak"), "\\ as /: %s", out);
    CHECK(!pc5_gog_path("/game.exe", out, sizeof(out)) && !strcmp(out, "game.exe"), "one leading / dropped");
    CHECK(pc5_gog_path("../x", out, sizeof(out)) && pc5_gog_path("a/../x", out, sizeof(out)) &&
          pc5_gog_path("C:/x", out, sizeof(out)) && pc5_gog_path("a//b", out, sizeof(out)) &&
          pc5_gog_path("//x", out, sizeof(out)) && pc5_gog_path("a/b.", out, sizeof(out)) &&
          pc5_gog_path(".pc5-gog/record.txt", out, sizeof(out)) && pc5_gog_path("", out, sizeof(out)),
          "parent folders, drives, empty parts, a trailing dot and PC5's own notes refused");

    /* INI files, as GOG Galaxy's setIni */
    CHECK(pc5_gog_ini_set("", 0, "Game", "Path", "C:\\Games\\X", &buf) == 1 && buf.len &&
          !memcmp(buf.data, "[Game]\r\nPath=C:\\Games\\X\r\n", buf.len),
          "a new file: CRLF: %.*s", (int)buf.len, buf.data ? (char *)buf.data : "");
    const char *ini = "; top\n[other]\nPath=1\n\n[game]\nname = Old\n\n[last]\nx=y\n";
    CHECK(pc5_gog_ini_set(ini, strlen(ini), "GAME", "NAME", "New", &buf) == 1 && buf.len &&
          !memcmp(buf.data, "; top\n[other]\nPath=1\n\n[game]\nNAME=New\n\n[last]\nx=y\n", buf.len),
          "a key replaced in its section, any case, the file's newlines kept: %.*s", (int)buf.len, (char *)buf.data);
    CHECK(pc5_gog_ini_set(ini, strlen(ini), "game", "name", "Old", &buf) == 0, "already so: nothing written");
    CHECK(pc5_gog_ini_set(ini, strlen(ini), "game", "added", "1", &buf) == 1 && buf.len &&
          !memcmp(buf.data, "; top\n[other]\nPath=1\n\n[game]\nname = Old\nadded=1\n\n[last]\nx=y\n", buf.len),
          "a new key after the section's last line: %.*s", (int)buf.len, (char *)buf.data);
    CHECK(pc5_gog_ini_set(ini, strlen(ini), "new", "k", "v", &buf) == 1 && buf.len &&
          !memcmp(buf.data, "; top\n[other]\nPath=1\n\n[game]\nname = Old\n\n[last]\nx=y\n\n[new]\nk=v\n", buf.len),
          "a new section at the end, a blank line before it: %.*s", (int)buf.len, (char *)buf.data);
    pc5_buf_free(&buf);

    /* the program GOG starts: the primary task, a launcher's hidden game task in its place */
    path(dir, sizeof(dir), "%s/gog/game", work);
    pc5_mkdirs(dir);
    path(file, sizeof(file), "%s/GOGGAME-1207658930.INFO", dir);
    write_text(file, "\xef\xbb\xbf{\"gameId\":\"1207658930\",\"playTasks\":[{\"category\":\"launcher\",\"isPrimary\":true,"
                     "\"type\":\"FileTask\",\"path\":\"Launcher.exe\"},{\"category\":\"game\",\"isHidden\":true,\"type\":\"FileTask\","
                     "\"path\":\"DOSBOX\\\\dosbox.exe\",\"arguments\":\"-conf \\\"..\\\\game.conf\\\" -noconsole\","
                     "\"workingDir\":\"DOSBOX\"},{\"category\":\"document\",\"type\":\"FileTask\",\"path\":\"manual.pdf\"}]}");
    char task[PC5_PATH], arguments[512], working[PC5_PATH];
    CHECK(!pc5_gog_primary_task(dir, 1207658930, task, sizeof(task), arguments, sizeof(arguments), working, sizeof(working)) &&
          !strcmp(task, "DOSBOX/dosbox.exe") && !strcmp(arguments, "-conf \"..\\game.conf\" -noconsole") &&
          !strcmp(working, "DOSBOX"),
          "the launcher's hidden game task, its arguments and folder: %s | %s | %s", task, arguments, working);
    CHECK(pc5_gog_primary_task(dir, 42, task, sizeof(task), arguments, sizeof(arguments), working, sizeof(working)),
          "another product's info isn't read");

    /* before it starts: its install script's registry and INI values */
    char root[PC5_PATH], reg[PC5_PATH], conf[PC5_PATH], meta[PC5_PATH];
    path(reg, sizeof(reg), "%s/gog/root/prefixes/gog-game", work);
    pc5_mkdirs(reg);
    path(root, sizeof(root), "%s/gog/root", work);
    path(reg, sizeof(reg), "%s/prefixes/gog-game/system.reg", root);
    write_text(reg, "WINE REGISTRY Version 2\n");
    path(file, sizeof(file), "%s/prefixes/gog-game/user.reg", root);
    write_text(file, "WINE REGISTRY Version 2\n");
    path(meta, sizeof(meta), "%s/.pc5-gog", dir);
    pc5_mkdirs(meta);
    path(file, sizeof(file), "%s/.pc5-gog/record.txt", dir);
    write_text(file, "product\t1207658930\nbuild\t1\ngeneration\t2\nlanguage\ten-US\nproducts\t1207658930\ntitle\tA game\n");
    path(file, sizeof(file), "%s/goggame-1207658930.script", dir);
    write_text(file, "{\"actions\":[{\"install\":{\"action\":\"setRegistry\",\"arguments\":{\"root\":\"HKEY_LOCAL_MACHINE\","
                     "\"subkey\":\"Software/GOG.com/Games/{productID}\",\"valueName\":\"DOSBOXFOLDER\",\"valueType\":\"string\","
                     "\"valueData\":\"{app}\\\\DOSBOX\"}}},"
                     "{\"install\":{\"action\":\"setRegistry\",\"arguments\":{\"root\":\"HKEY_CURRENT_USER\",\"subkey\":\"Software\\\\Game\","
                     "\"valueName\":\"Level\",\"valueType\":\"dword\",\"valueData\":\"0x2a\"}}},"
                     "{\"install\":{\"action\":\"setRegistry\",\"arguments\":{\"root\":\"HKEY_LOCAL_MACHINE\",\"subkey\":\"Software\\\\X\","
                     "\"valueName\":\"Bad\",\"valueType\":\"string\",\"valueData\":\"{userappdata}\"}}},"
                     "{\"languages\":[\"de-DE\"],\"install\":{\"action\":\"setIni\",\"arguments\":{\"filename\":\"{app}\\\\de.ini\","
                     "\"section\":\"s\",\"keyName\":\"k\",\"keyValue\":\"v\"}}},"
                     "{\"languages\":[\"en\"],\"install\":{\"action\":\"setIni\",\"arguments\":{\"filename\":\"{app}\\\\cfg\\\\game.ini\","
                     "\"section\":\"Paths\",\"keyName\":\"Root\",\"keyValue\":\"{app}\"}}}]}");
    int changes = pc5_gog_before_play(root, "gog-game", dir, "C:\\Games\\A game");
    CHECK(changes == 4, "two views of the HKLM value, the HKCU one and the INI value: %d", changes);
    CHECK(file_holds_text(reg, "[Software\\\\GOG.com\\\\Games\\\\1207658930]\n\"DOSBOXFOLDER\"=\"C:\\\\Games\\\\A game\\\\DOSBOX\"\n") &&
          file_holds_text(reg, "[Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\1207658930]\n") && !file_holds_text(reg, "Bad"),
          "HKLM's value in both views, {productID} and {app} put in, a value with another token left out");
    path(file, sizeof(file), "%s/prefixes/gog-game/user.reg", root);
    CHECK(file_holds_text(file, "[Software\\\\Game]\n\"Level\"=dword:0000002a\n"), "HKCU's DWORD in user.reg");
    path(conf, sizeof(conf), "%s/cfg/game.ini", dir);
    CHECK(file_holds_text(conf, "[Paths]\r\nRoot=C:\\Games\\A game\r\n"), "the English action's INI value, its folder made");
    path(file, sizeof(file), "%s/de.ini", dir);
    CHECK(!pc5_exists(file), "the German action left out");
    CHECK(pc5_gog_before_play(root, "gog-game", dir, "C:\\Games\\A game") == 0, "nothing again the next time");
    CHECK(pc5_gog_installed_product(dir) == 1207658930 && !pc5_gog_installed_product(work), "the record's product");

    /* GOG's install key with the game's folder, for any game with a goggame-<id> file (#994) */
    int keys = pc5_gog_folder_registry(root, "gog-game", dir, "C:\\Games\\A game");
    CHECK(keys == 2 &&
          file_holds_text(reg, "[Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\1207658930]\n\"path\"=\"C:\\\\Games\\\\A game\"\n"
                               "\"workingDir\"=\"C:\\\\Games\\\\A game\"\n\"gameID\"=\"1207658930\"\n") &&
          file_holds_text(reg, "[Software\\\\GOG.com\\\\Games\\\\1207658930]\n\"path\"="),
          "GOG's install key in both views, with the game's folder (a Telltale launcher reads it): %d", keys);
    CHECK(pc5_gog_folder_registry(root, "gog-game", dir, "C:\\Games\\A game") == 0, "and not again");

    /* and the key another game's id names, which a launcher shared between games reads (each Sam &
     * Max season's reads the first season's, #994): its id in a program, in UTF-16 and any case */
    {
        static const char wide[] = "SOFTWARE\\GOG.COM\\Games\\1207659065";
        unsigned char exe[256] = "MZ\0\0soft\\gog.com\\games\\1207658930 ";
        size_t at = 40;
        for (const char *c = wide; *c; c++) exe[at] = (unsigned char)*c, at += 2;
        path(file, sizeof(file), "%s/Launcher.exe", dir);
        CHECK(!pc5_write_file(file, exe, sizeof(exe)), "a launcher written");
        keys = pc5_gog_folder_registry(root, "gog-game", dir, "C:\\Games\\A game");
        CHECK(keys == 2 &&
              file_holds_text(reg, "[Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\1207659065]\n\"path\"=\"C:\\\\Games\\\\A game\"\n") &&
              file_holds_text(reg, "[Software\\\\GOG.com\\\\Games\\\\1207659065]\n\"path\"="),
              "the key the launcher names, in both views, with the game's folder; its own id's not again: %d", keys);
        CHECK(pc5_gog_folder_registry(root, "gog-game", dir, "C:\\Games\\A game") == 0, "and not again");
        char said[600];
        pc5_gog_folder_registry_found(said, sizeof(said));
        CHECK(!strcmp(said, "own 1207658930; named by its programs 1207658930,1207659065 (1 programs read, 0 too big to read)"),
              "the game's log names its own id, those its programs name and the programs read: %s", said);
        /* a key spelled with / as Qt's QSettings takes it, or with doubled backslashes as in a text file */
        path(file, sizeof(file), "%s/Episodes.exe", dir);
        write_text(file, "MZ HKEY_LOCAL_MACHINE/SOFTWARE/GOG.COM/Games/1207659098 \"Software\\\\GOG.com\\\\Games\\\\1207659099\"");
        keys = pc5_gog_folder_registry(root, "gog-game", dir, "C:\\Games\\A game");
        CHECK(keys == 4 && file_holds_text(reg, "[Software\\\\GOG.com\\\\Games\\\\1207659098]\n\"path\"=") &&
              file_holds_text(reg, "[Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\1207659099]\n\"path\"="),
              "the keys named with / and with doubled backslashes, in both views: %d", keys);
        /* a game with no goggame file isn't from GOG: no key for what its programs name */
        char other[PC5_PATH];
        path(other, sizeof(other), "%s/gog/not-gog", work);
        path(file, sizeof(file), "%s/Launcher.exe", other);
        write_text(file, "MZ SOFTWARE\\GOG.com\\Games\\1999999999");
        CHECK(pc5_gog_folder_registry(root, "gog-game", other, "C:\\Games\\Other") == 0 && !file_holds_text(reg, "1999999999"),
              "not for a game without a goggame file");
    }
}


/* .NET's heap limit (pc5_dotnet_heap_limit): Slay the Spire 2's "GC heap initialization failed". */
static void test_dotnet_heap(void)
{
    char dir[PC5_PATH], sub[PC5_PATH], file[PC5_PATH];
    path(dir, sizeof(dir), "%s/heap", work);
    path(sub, sizeof(sub), "%s/data_Game", dir);
    pc5_mkdirs(sub);
    path(file, sizeof(file), "%s/CoreCLR.dll", sub);
    write_text(file, "MZ");
    path(file, sizeof(file), "%s/Game.runtimeconfig.json", sub);
    write_text(file, "{\n  \"runtimeOptions\": {\n    \"tfm\": \"net8.0\",\n    \"configProperties\": {\n"
                     "      \"System.Runtime.TieredPGO\": true\n    }\n  }\n}\n");
    path(file, sizeof(file), "%s/Other.runtimeconfig.json", sub);
    write_text(file, "{\"runtimeOptions\":{\"tfm\":\"net8.0\"}}");
    path(file, sizeof(file), "%s/Own.runtimeconfig.json", sub);
    write_text(file, "{\"runtimeOptions\":{\"configProperties\":{\"System.GC.HeapHardLimit\": 1000}}}");
    path(file, sizeof(file), "%s/Top.runtimeconfig.json", dir);
    write_text(file, "{\"runtimeOptions\":{}}");   /* no coreclr.dll beside it: a .NET Framework game's own */
    CHECK(pc5_dotnet_heap_limit(dir) == 2, "the two runtimeconfigs beside coreclr.dll without a limit");
    path(file, sizeof(file), "%s/Game.runtimeconfig.json", sub);
    CHECK(file_holds_text(file, "\"configProperties\": {\n      \"System.GC.HeapHardLimit\": 2147483648,\n"
                                "      \"System.Runtime.TieredPGO\": true"),
          "into the configProperties it has");
    path(file, sizeof(file), "%s/Other.runtimeconfig.json", sub);
    CHECK(file_holds_text(file, "{\"runtimeOptions\":{\n    \"configProperties\": {\n      \"System.GC.HeapHardLimit\": "
                                "2147483648\n    },\"tfm\""),
          "a configProperties made for it");
    path(file, sizeof(file), "%s/Own.runtimeconfig.json", sub);
    CHECK(file_holds_text(file, "\"System.GC.HeapHardLimit\": 1000}"), "its own limit kept");
    path(file, sizeof(file), "%s/Top.runtimeconfig.json", dir);
    CHECK(file_holds_text(file, "{\"runtimeOptions\":{}}"), "none beside a coreclr.dll: left as it is");
    CHECK(pc5_dotnet_heap_limit(dir) == 0, "nothing the next time");
    CHECK(pc5_dotnet_coreclr(dir) == 1, "CoreCLR found one folder down");
    CHECK(pc5_dotnet_coreclr(sub) == 1, "CoreCLR found at top of folder");
    CHECK(pc5_dotnet_coreclr(work) == 0, "no CoreCLR outside game folder");
}


/* A Steam game's install script (pc5_prefix_steam_script): Fallout: New Vegas's Installed Path. */
static void test_steam_script(void)
{
    char root[PC5_PATH], dir[PC5_PATH], file[PC5_PATH], system_reg[PC5_PATH], user_reg[PC5_PATH];
    path(root, sizeof(root), "%s/steamscript", work);
    path(dir, sizeof(dir), "%s/prefixes/fnv/drive_c/Games/Fallout New Vegas", root);
    pc5_mkdirs(dir);
    path(system_reg, sizeof(system_reg), "%s/prefixes/fnv/system.reg", root);
    write_text(system_reg, "WINE REGISTRY Version 2\n");
    path(user_reg, sizeof(user_reg), "%s/prefixes/fnv/user.reg", root);
    write_text(user_reg, "WINE REGISTRY Version 2\n");
    path(file, sizeof(file), "%s/installscript.vdf", dir);
    write_text(file, "\"InstallScript\"\n{\n\t// a comment\n\t\"Registry\"\n\t{\n"
                     "\t\t\"HKEY_LOCAL_MACHINE\\\\Software\\\\Bethesda Softworks\\\\FalloutNV\"\n\t\t{\n"
                     "\t\t\t\"string\"\n\t\t\t{\n\t\t\t\t\"Installed Path\"\t\t\"%INSTALLDIR%\"\n"
                     "\t\t\t\t\"english\"\n\t\t\t\t{\n\t\t\t\t\t\"Language\"\t\"en\"\n\t\t\t\t}\n"
                     "\t\t\t\t\"russian\"\n\t\t\t\t{\n\t\t\t\t\t\"Language\"\t\"ru\"\n\t\t\t\t}\n"
                     "\t\t\t\t\"Saves\"\t\"%USER_MYDOCS%\\\\Saves\"\n\t\t\t}\n"
                     "\t\t\t\"dword\"\n\t\t\t{\n\t\t\t\t\"Version\"\t\"0x10\"\n\t\t\t}\n\t\t}\n"
                     "\t\t\"HKEY_CURRENT_USER\\\\Software\\\\Game\"\n\t\t{\n\t\t\t\"string\"\n\t\t\t{\n"
                     "\t\t\t\t\"(Default)\"\t\"yes\"\n\t\t\t}\n\t\t}\n\t}\n"
                     "\t\"Run Process\"\n\t{\n\t\t\"DirectX\"\n\t\t{\n\t\t\t\"process 1\"\t\"%INSTALLDIR%\\\\dx.exe\"\n\t\t}\n\t}\n}\n");
    int written = pc5_prefix_steam_script(root, "fnv", dir, "C:\\Games\\Fallout New Vegas");
    CHECK(written == 7, "Installed Path, Language and Version in both views, and HKCU's default value: %d", written);
    CHECK(file_holds_text(system_reg, "[Software\\\\Bethesda Softworks\\\\FalloutNV]\n\"Installed Path\"=\"C:\\\\Games\\\\Fallout New Vegas\"\n") &&
          file_holds_text(system_reg, "[Software\\\\Wow6432Node\\\\Bethesda Softworks\\\\FalloutNV]\n\"Installed Path\"=") &&
          file_holds_text(system_reg, "\"Language\"=\"en\"") && !file_holds_text(system_reg, "\"ru\"") &&
          file_holds_text(system_reg, "\"Version\"=dword:00000010") && !file_holds_text(system_reg, "Saves"),
          "%%INSTALLDIR%% put in, both views, English's block, a dword; an unknown token left out");
    CHECK(file_holds_text(user_reg, "[Software\\\\Game]\n@=\"yes\"\n"), "HKCU's unnamed value in user.reg");
    CHECK(pc5_prefix_steam_script(root, "fnv", dir, "C:\\Games\\Fallout New Vegas") == 0, "nothing again");
}

/* The Steam store's pieces that need no network: protobuf, base64, the chunk checksum, its
 * decryption and decoding (zstd, LZMA), binary and text KeyValues, an installed game's record. */
static uint8_t steam_hex_byte(const char *hex)
{
    unsigned v = 0;
    sscanf(hex, "%2x", &v);
    return (uint8_t)v;
}


/* Random bytes for tests that don't need good ones. */
static int steam_test_random(void *data, size_t size)
{
    for (size_t i = 0; i < size; i++) ((uint8_t *)data)[i] = (uint8_t)(rand() & 0xff);
    return 0;
}
static void test_steam_store(void)
{
    char dir[PC5_PATH], file[PC5_PATH], text[600];
    Pc5Buf buf = { 0 };

    /* protobuf, written and read back */
    CHECK(!pb_varint(&buf, 1, 300) && !pb_int32(&buf, 2, -1) && !pb_fixed32(&buf, 3, 0xdeadbeef) &&
          !pb_fixed64(&buf, 4, 0x0110000100000000ull) && !pb_string(&buf, 5, "PC5"),
          "a protobuf message written");
    CHECK(buf.len >= 3 && buf.data[0] == 0x08 && buf.data[1] == 0xac && buf.data[2] == 0x02, "300 as a varint: ac 02");
    PbReader r;
    PbField f;
    int seen = 0;
    pb_reader(&r, buf.data, buf.len);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0 && f.value == 300) seen |= 1;
        if (f.field == 2 && f.wire == 0 && f.value == UINT64_MAX) seen |= 2;
        if (f.field == 3 && f.wire == 5 && f.value == 0xdeadbeef) seen |= 4;
        if (f.field == 4 && f.wire == 1 && f.value == 0x0110000100000000ull) seen |= 8;
        if (f.field == 5 && f.wire == 2 && f.size == 3 && !memcmp(f.data, "PC5", 3)) seen |= 16;
    }
    CHECK(seen == 31, "each field read back: %d", seen);
    uint8_t broken[] = { 0x0a, 0x05, 'a' };
    pb_reader(&r, broken, sizeof(broken));
    CHECK(pb_next(&r, &f) < 0, "bytes longer than the message refused");
    pc5_buf_free(&buf);

    /* base64 */
    uint8_t bytes[64];
    CHECK(!steam_base64((const uint8_t *)"foobar", 6, text, sizeof(text)) && !strcmp(text, "Zm9vYmFy"), "base64: %s", text);
    CHECK(steam_unbase64("Zm9v\nYmE=", 9, bytes, sizeof(bytes)) == 5 && !memcmp(bytes, "fooba", 5), "base64 read back");
    CHECK(steam_unbase64url("Zm9vYg", 6, bytes, sizeof(bytes)) == 4 && !memcmp(bytes, "foob", 4), "base64url read back");

    /* the chunk checksum: Adler-32 from 0 */
    CHECK(pc5_steam_adler0("abc", 3) == 0x024a0126u, "Adler-32 from 0 of abc: %08x", (unsigned)pc5_steam_adler0("abc", 3));

    /* decryption: AES-256-ECB for the IV, then CBC with PKCS#7, as Steam encrypts */
    {
        uint8_t key[32], iv[16], iv_copy[16], plain[32] = "Steam depot chunk, 29 bytes!!", padded[32], sealed[48], out[48];
        mbedtls_aes_context aes;
        for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
        for (int i = 0; i < 16; i++) iv[i] = (uint8_t)(0xa0 + i);
        memcpy(padded, plain, 29);
        memset(padded + 29, 3, 3);
        mbedtls_aes_init(&aes);
        mbedtls_aes_setkey_enc(&aes, key, 256);
        mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, iv, sealed);
        memcpy(iv_copy, iv, 16);
        mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, 32, iv_copy, padded, sealed + 16);
        mbedtls_aes_free(&aes);
        long n = pc5_steam_symmetric_decrypt(key, sealed, sizeof(sealed), out);
        CHECK(n == 29 && !memcmp(out, plain, 29), "decrypted: %ld bytes", n);
        sealed[47] ^= 0x55;
        CHECK(pc5_steam_symmetric_decrypt(key, sealed, sizeof(sealed), out) < 0, "bad padding refused");
    }

    /* decoding: VSZa (zstd, a raw block made by hand) and VZa (LZMA, made by Python's lzma) */
    {
        static const uint8_t zstd_frame[] = { 0x28, 0xb5, 0x2f, 0xfd, 0x20, 0x05, 0x29, 0x00, 0x00, 'h', 'e', 'l', 'l', 'o' };
        uint8_t chunk[64] = { 'V', 'S', 'Z', 'a', 0, 0, 0, 0 }, out[64];
        size_t n = 8;
        memcpy(chunk + n, zstd_frame, sizeof(zstd_frame));
        n += sizeof(zstd_frame);
        memset(chunk + n, 0, 15);
        chunk[n + 4] = 5;                        /* the size, at 11 from the end */
        memcpy(chunk + n + 12, "zsv", 3);
        n += 15;
        CHECK(!pc5_steam_chunk_decode(chunk, n, out, 5) && !memcmp(out, "hello", 5), "a VSZa chunk decoded");
        CHECK(pc5_steam_chunk_decode(chunk, n, out, 6) < 0, "a VSZa chunk of another size refused");

        static const char props[] = "5d00000100", stream[] = "00341949ee8de9509603ac52092ec11387bfffef630000";
        const char *want = "hello hello hello steam";
        uint8_t lz[64] = { 'V', 'Z', 'a', 0, 0, 0, 0 };
        size_t at = 7;
        for (size_t i = 0; i < 5; i++) lz[at++] = steam_hex_byte(props + i * 2);
        for (size_t i = 0; i < strlen(stream) / 2; i++) lz[at++] = steam_hex_byte(stream + i * 2);
        memset(lz + at, 0, 10);
        lz[at + 4] = (uint8_t)strlen(want);      /* the size, at 6 from the end */
        lz[at + 8] = 'z';
        lz[at + 9] = 'v';
        at += 10;
        CHECK(!pc5_steam_chunk_decode(lz, at, out, strlen(want)) && !memcmp(out, want, strlen(want)), "a VZa chunk decoded");
        CHECK(pc5_steam_chunk_decode((const uint8_t *)"nonsense here, not a chunk", 26, out, 4) < 0, "not a chunk refused");
    }

    /* binary KeyValues: a package's appids */
    {
        static const uint8_t pkg[] = { 0, '1', '2', '3', 0, 0, 'a', 'p', 'p', 'i', 'd', 's', 0, 2, '0', 0, 0xb8, 0x01, 0, 0,
                                       2, '1', 0, 0x3a, 0x02, 0, 0, 8, 1, 'n', 'a', 'm', 'e', 0, 'x', 0, 8, 8 };
        uint32_t ids[4] = { 0 };
        int n = bkv_ids(pkg, sizeof(pkg), "appids", ids, 4);
        CHECK(n == 2 && ids[0] == 440 && ids[1] == 570, "a package's appids: %d %u %u", n, ids[0], ids[1]);
        CHECK(bkv_ids(pkg, sizeof(pkg) - 3, "appids", ids, 4) < 0, "one cut short refused");
    }

    /* text VDF: an app's config */
    {
        const char *app = "\"appinfo\"\n{\n\t\"common\" { \"name\" \"Game \\\"One\\\"\" }\n\t// a comment\n"
                          "\t\"config\" { \"installdir\" \"Game One\" \"launch\" { \"0\" { \"executable\" \"bin\\\\game.exe\" } } }\n}\n";
        Vdf v;
        CHECK(!vdf_parse(&v, app, strlen(app)), "a VDF parsed");
        int root = vdf_find(&v, 0, "appinfo");
        CHECK(root >= 0 && !strcmp(vdf_value(&v, root, "common/name"), "Game \"One\""), "a quoted value: %s",
              root >= 0 ? vdf_value(&v, root, "common/name") : "");
        CHECK(!strcmp(vdf_value(&v, root, "CONFIG/InstallDir"), "Game One") &&
              !strcmp(vdf_value(&v, root, "config/launch/0/executable"), "bin\\game.exe") && !vdf_value(&v, root, "nothing")[0],
              "names in any case, nested ones, none");
        vdf_free(&v);
    }

    /* an installed game's record, and the library as kept */
    pc5_format(dir, sizeof(dir), "%s/steam-store", work);
    pc5_steam_store_init(dir, NULL);
    pc5_format(file, sizeof(file), "%s/game/.pc5-steam/record.txt", dir);
    pc5_mkdirs(file);
    rmdir(file);
    const char *record = "app\t440\nname\tGame One\nlanguage\tenglish\ndepots\t441:123:440\nexecutable\tbin/game.exe\n"
                         "arguments\t-windowed\nworking\tbin\n";
    pc5_write_file(file, record, strlen(record));
    char game[PC5_PATH], path[PC5_PATH], args[200], working[PC5_PATH];
    pc5_format(game, sizeof(game), "%s/game", dir);
    CHECK(pc5_steam_installed_app(game) == 440, "the record's app");
    CHECK(!pc5_steam_launch_option(game, path, sizeof(path), args, sizeof(args), working, sizeof(working)) &&
          !strcmp(path, "bin/game.exe") && !strcmp(args, "-windowed") && !strcmp(working, "bin"),
          "the record's launch option: %s %s %s", path, args, working);
    CHECK(pc5_steam_installed_app(dir) == 0 && pc5_steam_launch_option(dir, path, sizeof(path), args, sizeof(args), working,
                                                                       sizeof(working)),
          "no record, no app");
    pc5_format(file, sizeof(file), "%s/pc5/steam/library.txt", dir);
    pc5_mkdirs(file);
    rmdir(file);
    const char *kept = "440\tGame One\n570\tGame Two\nnonsense\n";
    pc5_write_file(file, kept, strlen(kept));
    Pc5SteamLibrary library;
    CHECK(!pc5_steam_library_cached(&library) && library.count == 2 && library.games[1].appid == 570 &&
          !strcmp(library.games[1].name, "Game Two"),
          "the library as kept: %d", library.count);
    pc5_steam_library_free(&library);
    CHECK(!pc5_steam_signed_in(NULL, 0), "not signed in without a session");
    {
        /* The device's seed can't be saved (#1133): the sign-in still gets the device's details, the
         * same each time while PC5 runs. */
        const Pc5SteamNet net = { .random = steam_test_random };
        pc5_format(file, sizeof(file), "%s/steam-not-a-folder", work);
        write_text(file, "a file where the folder would be\n");
        pc5_steam_store_init(file, &net);
        Pc5Buf one = { 0 }, two = { 0 };
        CHECK(!steam_machine_id(&one) && !steam_machine_id(&two) && one.len > 100 && one.len == two.len &&
                  !memcmp(one.data, two.data, one.len),
              "the device's details without saving its seed: %zu %zu", one.len, two.len);
        pc5_buf_free(&one);
        pc5_buf_free(&two);
    }
    pc5_steam_store_init("", NULL);
}

/* ---- Inno Setup installers (pc5_inno.h) ------------------------------------------------------- */

/* The call instruction filter as setup applies it (Inno Setup's TransformCallInstructions,
 * encoding): flip, 5309's. */
static void inno_filter_encode(uint8_t *p, size_t n, int flip)
{
    for (size_t i = 0; i < n;) {
        uint8_t b = p[i++];
        if ((b != 0xe8 && b != 0xe9) || 0x10000 - ((i - 1) % 0x10000) < 5) continue;
        if (i + 4 > n) break;   /* fewer than 4 bytes after it: left as they are */
        if (p[i + 3] == 0x00 || p[i + 3] == 0xff) {
            uint32_t addr = (uint32_t)(i + 4) & 0xffffff;
            uint32_t rel = (uint32_t)p[i] | (uint32_t)p[i + 1] << 8 | (uint32_t)p[i + 2] << 16;
            if (flip && (rel & 0x800000)) p[i + 3] = (uint8_t)~p[i + 3];
            rel += addr;
            p[i] = (uint8_t)rel;
            p[i + 1] = (uint8_t)(rel >> 8);
            p[i + 2] = (uint8_t)(rel >> 16);
        }
        i += 4;
    }
}

static void inno_u32(Pc5Buf *b, uint32_t v)
{
    uint8_t x[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    pc5_buf_put(b, x, 4);
}

/* a String: its length in bytes, then UTF-16 (the text is ASCII here) */
static void inno_str(Pc5Buf *b, const char *text)
{
    size_t n = strlen(text);
    inno_u32(b, (uint32_t)(2 * n));
    for (size_t i = 0; i < n; i++) {
        uint8_t c[2] = { (uint8_t)text[i], 0 };
        pc5_buf_put(b, c, 2);
    }
}

static uint32_t inno_crc(const uint8_t *p, size_t n) { return pc5_crc32(p, n); }

/* a block of the setup data, stored: its CRC, its size and "not compressed", then 4096-byte
 * chunks each after its CRC */
static void inno_block(Pc5Buf *out, const Pc5Buf *plain)
{
    Pc5Buf stored = { 0 };
    for (size_t at = 0; at < plain->len; at += 4096) {
        size_t n = plain->len - at < 4096 ? plain->len - at : 4096;
        inno_u32(&stored, inno_crc(plain->data + at, n));
        pc5_buf_put(&stored, plain->data + at, n);
    }
    uint8_t h[5] = { (uint8_t)stored.len, (uint8_t)(stored.len >> 8), (uint8_t)(stored.len >> 16), (uint8_t)(stored.len >> 24), 0 };
    inno_u32(out, inno_crc(h, 5));
    pc5_buf_put(out, h, 5);
    pc5_buf_put(out, stored.data, stored.len);
    pc5_buf_free(&stored);
}

/* zlib, its deflate in stored blocks */
static void inno_zlib(Pc5Buf *out, const uint8_t *p, size_t n)
{
    uint8_t h[2] = { 0x78, 0x01 };
    uint32_t a = 1, b = 0;
    pc5_buf_put(out, h, 2);
    size_t at = 0;
    do {
        size_t len = n - at > 1000 ? 1000 : n - at;
        uint8_t blk[5] = { (uint8_t)(at + len == n), (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)~len, (uint8_t)(~len >> 8) };
        pc5_buf_put(out, blk, 5);
        pc5_buf_put(out, p + at, len);
        at += len;
    } while (at < n);
    for (size_t i = 0; i < n; i++) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    uint8_t t[4] = { (uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a };
    pc5_buf_put(out, t, 4);
}

typedef struct InnoFile {
    const char *dest, *languages, *check, *before, *after;
    uint32_t location;
    int temp;
} InnoFile;

typedef struct InnoData {
    uint32_t first, last, start;
    uint64_t offset, size, chunk_size;
    uint8_t sum[32];
    int call, compressed;
} InnoData;

/* An installer as Inno Setup 6.4.3 makes it (Shared.Struct.pas's records), its data in
 * name-1.bin and name-2.bin. */
static void inno_write_setup(const char *exe, const char *publisher, const InnoFile *files, int nfiles, const InnoData *data,
                             int ndata)
{
    Pc5Buf one = { 0 }, two = { 0 }, out = { 0 };
    /* the header: 33 strings, 4 AnsiStrings, then its record (177 bytes) */
    for (int i = 0; i < 33; i++)
        inno_str(&one, i == 0 ? "Test Game" : i == 4 ? publisher : i == 12 ? "setup" : i == 31 ? "x64compatible" : "");
    for (int i = 0; i < 4; i++) inno_u32(&one, 0);
    uint8_t tail[177] = { 0 };
    const uint32_t counts[16] = { 2, 0, 0, 0, 0, 0, 1, (uint32_t)nfiles, (uint32_t)ndata, 0, 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 16; i++) memcpy(tail + 4 * i, &counts[i], 4);
    tail[160] = 1;   /* zip */
    tail[150] = 1;   /* slices per disk */
    pc5_buf_put(&one, tail, sizeof(tail));
    /* languages */
    const char *languages[2] = { "english", "german" };
    for (int l = 0; l < 2; l++) {
        for (int i = 0; i < 6; i++) inno_str(&one, i == 0 ? languages[l] : "");
        for (int i = 0; i < 4; i++) inno_u32(&one, 0);
        uint8_t lt[21] = { 0 };
        pc5_buf_put(&one, lt, sizeof(lt));
    }
    /* a folder setup makes */
    for (int i = 0; i < 7; i++) inno_str(&one, i == 0 ? "{app}\\saves" : "");
    uint8_t dt[27] = { 0 };
    pc5_buf_put(&one, dt, sizeof(dt));
    for (int f = 0; f < nfiles; f++) {
        const InnoFile *x = &files[f];
        const char *s[10] = { "", x->dest, "", "", "", "", x->languages ? x->languages : "", x->check ? x->check : "",
                              x->after ? x->after : "", x->before ? x->before : "" };
        for (int i = 0; i < 10; i++) inno_str(&one, s[i]);
        uint8_t ft[43] = { 0 };
        memcpy(ft + 20, &x->location, 4);
        if (x->temp) ft[38] |= 1 << 3;
        pc5_buf_put(&one, ft, sizeof(ft));
    }
    inno_u32(&one, 0);   /* the wizard's pictures */
    inno_u32(&one, 0);
    inno_u32(&one, 0);   /* the decompressor DLL (zip) */
    for (int d = 0; d < ndata; d++) {
        uint8_t e[85] = { 0 };
        memcpy(e, &data[d].first, 4);
        memcpy(e + 4, &data[d].last, 4);
        memcpy(e + 8, &data[d].start, 4);
        memcpy(e + 12, &data[d].offset, 8);
        memcpy(e + 20, &data[d].size, 8);
        memcpy(e + 28, &data[d].chunk_size, 8);
        memcpy(e + 36, data[d].sum, 32);
        e[84] = (uint8_t)((data[d].call ? 1 << 2 : 0) | (data[d].compressed ? 1 << 4 : 0));
        pc5_buf_put(&two, e, sizeof(e));
    }
    /* the installer: "Inno" at 0x30 pointing to the loader's table, then the setup data */
    uint8_t head[0x40] = { 0 };
    uint32_t table = 0x40, header = 0x40 + 44;   /* the table is 44 bytes */
    memcpy(head + 0x30, "Inno", 4);
    memcpy(head + 0x34, &table, 4);
    uint32_t not_table = ~table;
    memcpy(head + 0x38, &not_table, 4);
    pc5_buf_put(&out, head, sizeof(head));
    static const uint8_t magic[12] = { 'r', 'D', 'l', 'P', 't', 'S', 0xcd, 0xe6, 0xd7, '{', 0x0b, '*' };
    Pc5Buf t = { 0 };
    pc5_buf_put(&t, magic, 12);
    inno_u32(&t, 1);        /* revision */
    inno_u32(&t, 0);
    inno_u32(&t, 0);        /* setup.e32 */
    inno_u32(&t, 0);
    inno_u32(&t, 0);
    inno_u32(&t, header);   /* the setup data */
    inno_u32(&t, 0);        /* its files' data: in the slices */
    inno_u32(&t, inno_crc(t.data, t.len));
    pc5_buf_put(&out, t.data, t.len);
    char id[64] = "Inno Setup Setup Data (6.4.3)";
    pc5_buf_put(&out, id, sizeof(id));
    inno_block(&out, &one);
    inno_block(&out, &two);
    CHECK(!pc5_write_file(exe, out.data, out.len), "an installer written");
    pc5_buf_free(&t);
    pc5_buf_free(&one);
    pc5_buf_free(&two);
    pc5_buf_free(&out);
}

static void inno_sha256(const uint8_t *p, size_t n, uint8_t out[32])
{
    Pc5Sha256 sha;
    pc5_sha256_init(&sha);
    pc5_sha256_update(&sha, p, n);
    pc5_sha256_final(&sha, out);
}

/* ---- a game's .zip (pc5_gamezip.h) ---- */

unsigned char *stbi_zlib_compress(unsigned char *data, int data_len, int *out_len, int quality);

typedef struct TestZipFile {
    const char *name;          /* raw, as it goes into the zip */
    const uint8_t *data;
    size_t size;
    int deflate, utf8;
    uint32_t crc_xor;          /* a wrong CRC-32 when set */
    uint16_t method;           /* another method's number, its data stored, when set */
    uint16_t flags;            /* more flags (1: a password) */
} TestZipFile;

static void tz16(Pc5Buf *b, unsigned v) { uint8_t p[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; pc5_buf_put(b, p, 2); }
static void tz32(Pc5Buf *b, uint32_t v) { tz16(b, v & 0xffff); tz16(b, v >> 16); }
static void tz64(Pc5Buf *b, uint64_t v) { tz32(b, (uint32_t)v); tz32(b, (uint32_t)(v >> 32)); }

/* The zip of files (count of them) written to file; zip64: every size, offset and count in
 * ZIP64's records and extra fields. */
static void make_test_zip(const char *file, const TestZipFile *files, int count, int zip64)
{
    Pc5Buf zip = { 0 }, dir = { 0 };
    for (int i = 0; i < count; i++) {
        const TestZipFile *f = &files[i];
        const uint8_t *body = f->data;
        size_t body_len = f->size;
        unsigned char *packed = NULL;
        uint16_t method = f->method ? f->method : 0;
        if (f->deflate) {
            int out = 0;
            packed = stbi_zlib_compress((unsigned char *)(uintptr_t)f->data, (int)f->size, &out, 5);
            body = packed + 2;
            body_len = (size_t)out - 6;
            method = 8;
        }
        uint32_t crc = pc5_crc32(f->data, f->size) ^ f->crc_xor;
        uint16_t flags = (uint16_t)((f->utf8 ? 0x800 : 0) | f->flags), name_len = (uint16_t)strlen(f->name);
        uint64_t local = zip.len;
        /* the local header */
        tz32(&zip, 0x04034b50u); tz16(&zip, zip64 ? 45 : 20); tz16(&zip, flags); tz16(&zip, method);
        tz32(&zip, 0); tz32(&zip, crc);
        tz32(&zip, zip64 ? 0xffffffffu : (uint32_t)body_len); tz32(&zip, zip64 ? 0xffffffffu : (uint32_t)f->size);
        tz16(&zip, name_len); tz16(&zip, zip64 ? 20 : 0);
        pc5_buf_put(&zip, f->name, name_len);
        if (zip64) { tz16(&zip, 1); tz16(&zip, 16); tz64(&zip, f->size); tz64(&zip, body_len); }
        pc5_buf_put(&zip, body, body_len);
        /* its directory entry */
        tz32(&dir, 0x02014b50u); tz16(&dir, 45); tz16(&dir, zip64 ? 45 : 20); tz16(&dir, flags); tz16(&dir, method);
        tz32(&dir, 0); tz32(&dir, crc);
        tz32(&dir, zip64 ? 0xffffffffu : (uint32_t)body_len); tz32(&dir, zip64 ? 0xffffffffu : (uint32_t)f->size);
        tz16(&dir, name_len); tz16(&dir, zip64 ? 28 : 0); tz16(&dir, 0); tz16(&dir, 0); tz16(&dir, 0); tz32(&dir, 0);
        tz32(&dir, zip64 ? 0xffffffffu : (uint32_t)local);
        pc5_buf_put(&dir, f->name, name_len);
        if (zip64) { tz16(&dir, 1); tz16(&dir, 24); tz64(&dir, f->size); tz64(&dir, body_len); tz64(&dir, local); }
        if (packed) pc5_free(packed);
    }
    uint64_t dir_at = zip.len, dir_len = dir.len;
    pc5_buf_put(&zip, dir.data, dir.len);
    if (zip64) {
        uint64_t record_at = zip.len;
        tz32(&zip, 0x06064b50u); tz64(&zip, 44); tz16(&zip, 45); tz16(&zip, 45); tz32(&zip, 0); tz32(&zip, 0);
        tz64(&zip, (uint64_t)count); tz64(&zip, (uint64_t)count); tz64(&zip, dir_len); tz64(&zip, dir_at);
        tz32(&zip, 0x07064b50u); tz32(&zip, 0); tz64(&zip, record_at); tz32(&zip, 1);
    }
    tz32(&zip, 0x06054b50u); tz16(&zip, 0); tz16(&zip, 0);
    tz16(&zip, zip64 ? 0xffff : (unsigned)count); tz16(&zip, zip64 ? 0xffff : (unsigned)count);
    tz32(&zip, zip64 ? 0xffffffffu : (uint32_t)dir_len); tz32(&zip, zip64 ? 0xffffffffu : (uint32_t)dir_at);
    tz16(&zip, 0);
    if (pc5_write_file(file, zip.data, zip.len)) { fprintf(stderr, "can't write %s\n", file); exit(2); }
    pc5_buf_free(&zip);
    pc5_buf_free(&dir);
}

static int zip_file_is(const char *file, const void *data, size_t size)
{
    Pc5Buf got = { 0 };
    int same = !pc5_read_file(file, &got, 64 << 20) && got.len == size && (!size || !memcmp(got.data, data, size));
    pc5_buf_free(&got);
    return same;
}

static void test_gamezip(void)
{
    char dir[PC5_PATH], zip[PC5_PATH], dest[PC5_PATH], file[PC5_PATH], error[PC5_ERROR], name[PC5_PATH];
    Pc5GameZipInfo info;
    Pc5InnoProgress progress;

    path(dir, sizeof(dir), "%s/gamezip", work);
    pc5_mkdirs(dir);

    /* stored and deflated, all in one folder: that folder is the game's */
    static uint8_t big[300000];
    uint32_t seed = 99;
    for (size_t i = 0; i < sizeof(big); i++) {
        seed = seed * 1103515245u + 12345u;
        /* runs and copies from far back, and bytes that don't pack */
        big[i] = i > 40000 && (seed >> 20) % 3 ? big[i - 1 - (seed >> 8) % 32000] : (uint8_t)(seed >> 16);
    }
    const char *exe = "MZ the game", *text = "settings=1\n";
    TestZipFile game[] = {
        { "My Game/", NULL, 0, 0, 0, 0, 0, 0 },
        { "My Game/game.exe", (const uint8_t *)exe, strlen(exe), 0, 0, 0, 0, 0 },
        { "My Game/data/big.bin", big, sizeof(big), 1, 0, 0, 0, 0 },
        { "My Game/data/empty.txt", (const uint8_t *)"", 0, 0, 0, 0, 0, 0 },
        { "My Game/config.ini", (const uint8_t *)text, strlen(text), 1, 0, 0, 0, 0 },
        { "__MACOSX/My Game/._game.exe", (const uint8_t *)"x", 1, 0, 0, 0, 0, 0 },
    };
    path(zip, sizeof(zip), "%s/My Game.zip", dir);
    make_test_zip(zip, game, 6, 0);
    CHECK(pc5_gamezip_is_zip(zip), "a game's zip is seen as one");
    CHECK(!pc5_gamezip_read(zip, &info, error, sizeof(error)) && info.top && !strcmp(info.name, "My Game") &&
          info.files == 4 && info.programs == 1 && info.bytes == strlen(exe) + sizeof(big) + strlen(text),
          "its directory read: its one folder named the game, a Mac's extras left out (%s)", error);
    path(dest, sizeof(dest), "%s/out1", dir);
    memset(&progress, 0, sizeof(progress));
    CHECK(!pc5_gamezip_unpack(zip, dest, &progress, error, sizeof(error)), "unpacked (%s)", error);
    path(file, sizeof(file), "%s/game.exe", dest);
    CHECK(zip_file_is(file, exe, strlen(exe)), "a stored file, straight into the game's folder");
    path(file, sizeof(file), "%s/data/big.bin", dest);
    CHECK(zip_file_is(file, big, sizeof(big)), "a deflated file larger than deflate's window");
    path(file, sizeof(file), "%s/data/empty.txt", dest);
    CHECK(zip_file_is(file, "", 0), "an empty file");
    path(file, sizeof(file), "%s/config.ini", dest);
    CHECK(zip_file_is(file, text, strlen(text)), "a small deflated file");
    path(file, sizeof(file), "%s/My Game", dest);
    CHECK(!pc5_exists(file), "not a folder in a folder of the same name");
    path(file, sizeof(file), "%s/__MACOSX", dest);
    CHECK(!pc5_exists(file), "a Mac's extras left out");
    CHECK(progress.done == progress.total && progress.total == info.bytes && progress.files_done == 4 && progress.files == 4,
          "the progress: every byte and file");
    CHECK(pc5_exists(zip), "the zip itself is left for the caller");

    /* files at the top: the zip's name is the game's */
    TestZipFile loose[] = { { "Game.exe", (const uint8_t *)exe, strlen(exe), 1, 0, 0, 0, 0 },
                            { "Data/a.txt", (const uint8_t *)text, strlen(text), 0, 0, 0, 0, 0 } };
    path(zip, sizeof(zip), "%s/Other Game.zip", dir);
    make_test_zip(zip, loose, 2, 0);
    CHECK(!pc5_gamezip_read(zip, &info, error, sizeof(error)) && !info.top && !strcmp(info.name, "Other Game"),
          "files at the top: the zip's name for the game");

    /* ZIP64, with more than 65535 files */
    {
        enum { MANY = 66000 };
        TestZipFile *many = pc5_alloc(sizeof(*many) * MANY);
        char (*names)[40] = pc5_alloc(40 * MANY);
        for (int i = 0; i < MANY; i++) {
            snprintf(names[i], sizeof(names[i]), "Big/%03d/f%05d.txt", i / 1000, i);
            many[i].name = names[i];
            many[i].data = (const uint8_t *)names[i];
            many[i].size = strlen(names[i]);
            many[i].deflate = i % 2;
        }
        many[0].name = "Big/game.exe";
        path(zip, sizeof(zip), "%s/big.zip", dir);
        make_test_zip(zip, many, MANY, 1);
        path(dest, sizeof(dest), "%s/out64", dir);
        CHECK(!pc5_gamezip_read(zip, &info, error, sizeof(error)) && info.files == MANY && info.top &&
                  !strcmp(info.name, "Big"),
              "ZIP64: its records and extra fields read, %d files (%s)", MANY, error);
        CHECK(!pc5_gamezip_unpack(zip, dest, NULL, error, sizeof(error)), "ZIP64 unpacked (%s)", error);
        path(file, sizeof(file), "%s/065/f65999.txt", dest);
        CHECK(zip_file_is(file, "Big/065/f65999.txt", strlen("Big/065/f65999.txt")), "the last of them");
        pc5_free(many);
        pc5_free(names);
    }

    /* names: refused before anything is written */
    const char *outside[] = { "../evil.exe", "/abs/evil.exe", "C:/evil.exe", "game/../../evil.exe", "game/./x.exe",
                              "game\\..\\evil.exe", "game//x.exe", "game/con?.exe", "game/x.exe " };
    for (size_t i = 0; i < sizeof(outside) / sizeof(outside[0]); i++) {
        TestZipFile bad[] = { { "game/ok.exe", (const uint8_t *)exe, strlen(exe), 0, 0, 0, 0, 0 },
                              { outside[i], (const uint8_t *)exe, strlen(exe), 0, 0, 0, 0, 0 } };
        path(zip, sizeof(zip), "%s/bad.zip", dir);
        make_test_zip(zip, bad, 2, 0);
        path(dest, sizeof(dest), "%s/out-bad", dir);
        CHECK(pc5_gamezip_read(zip, &info, error, sizeof(error)) && strstr(error, "won't unpack") &&
                  pc5_gamezip_unpack(zip, dest, NULL, error, sizeof(error)) && !pc5_exists(dest),
              "a name outside the game's folder or one a drive can't hold refused: %s", outside[i]);
    }

    /* a CRC that doesn't match */
    TestZipFile crc[] = { { "g/game.exe", (const uint8_t *)exe, strlen(exe), 0, 0, 0, 0, 0 },
                          { "g/big.bin", big, sizeof(big), 1, 0, 0x1234, 0, 0 } };
    path(zip, sizeof(zip), "%s/crc.zip", dir);
    make_test_zip(zip, crc, 2, 0);
    path(dest, sizeof(dest), "%s/out-crc", dir);
    error[0] = 0;
    CHECK(pc5_gamezip_unpack(zip, dest, NULL, error, sizeof(error)) == -1 && strstr(error, "damaged") &&
              strstr(error, "big.bin"),
          "a file that doesn't match its CRC-32: the zip is damaged (%s)", error);

    /* names in code page 437 and in UTF-8 */
    CHECK(!pc5_gamezip_name((const uint8_t *)"Caf\x82/\x9a" "ber.exe", 13, 0, name, sizeof(name), error, sizeof(error)) &&
              !strcmp(name, "Caf\xc3\xa9/\xc3\x9c" "ber.exe"),
          "a code page 437 name as UTF-8");
    CHECK(!pc5_gamezip_name((const uint8_t *)"Caf\xc3\xa9/\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0.exe", 19, 1, name, sizeof(name),
                            error, sizeof(error)) &&
              !strcmp(name, "Caf\xc3\xa9/\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0.exe"),
          "a UTF-8 name kept as it is");
    CHECK(pc5_gamezip_name((const uint8_t *)"Caf\xe9.exe", 8, 1, name, sizeof(name), error, sizeof(error)),
          "a name that says it is UTF-8 and isn't, refused");
    CHECK(!pc5_gamezip_name((const uint8_t *)"Game\\Data\\", 10, 0, name, sizeof(name), error, sizeof(error)) &&
              !strcmp(name, "Game/Data/"),
          "backslashes between folders, as old Windows tools wrote them");
    TestZipFile cp[] = { { "J\x81" "rgen/Spiel.exe", (const uint8_t *)exe, strlen(exe), 0, 0, 0, 0, 0 },
                         { "J\xc3\xbc" "rgen/\xc3\xa9t\xc3\xa9.txt", (const uint8_t *)text, strlen(text), 0, 1, 0, 0, 0 } };
    path(zip, sizeof(zip), "%s/names.zip", dir);
    make_test_zip(zip, cp, 2, 0);
    path(dest, sizeof(dest), "%s/out-names", dir);
    CHECK(!pc5_gamezip_read(zip, &info, error, sizeof(error)) && info.top && !strcmp(info.name, "J\xc3\xbc" "rgen") &&
              !pc5_gamezip_unpack(zip, dest, NULL, error, sizeof(error)),
          "code page 437 and UTF-8 names in one zip, one folder (%s)", error);
    path(file, sizeof(file), "%s/\xc3\xa9t\xc3\xa9.txt", dest);
    CHECK(zip_file_is(file, text, strlen(text)), "a UTF-8 name unpacked");

    /* other methods, passwords, a zip not all there */
    TestZipFile bzip[] = { { "g/game.exe", (const uint8_t *)exe, strlen(exe), 0, 0, 0, 12, 0 } };
    path(zip, sizeof(zip), "%s/bzip.zip", dir);
    make_test_zip(zip, bzip, 1, 0);
    CHECK(pc5_gamezip_read(zip, &info, error, sizeof(error)) && strstr(error, "method 12"), "BZIP2 refused (%s)", error);
    TestZipFile locked[] = { { "g/game.exe", (const uint8_t *)exe, strlen(exe), 0, 0, 0, 0, 1 } };
    make_test_zip(zip, locked, 1, 0);
    CHECK(pc5_gamezip_read(zip, &info, error, sizeof(error)) && strstr(error, "password"), "a password refused");
    {
        Pc5Buf whole = { 0 };
        path(zip, sizeof(zip), "%s/My Game.zip", dir);
        CHECK(!pc5_read_file(zip, &whole, 64 << 20), "the zip read");
        path(file, sizeof(file), "%s/half.zip", dir);
        pc5_write_file(file, whole.data, whole.len / 2);
        CHECK(!pc5_gamezip_is_zip(file) && pc5_gamezip_read(file, &info, error, sizeof(error)),
              "half a zip (still being copied) isn't one");
        pc5_buf_free(&whole);
    }

    /* stopped */
    path(zip, sizeof(zip), "%s/My Game.zip", dir);
    path(dest, sizeof(dest), "%s/out-stop", dir);
    memset(&progress, 0, sizeof(progress));
    progress.cancel = 1;
    CHECK(pc5_gamezip_unpack(zip, dest, &progress, error, sizeof(error)) == 1, "stopped when asked");

    /* the scan: a game's zip at a drive's top, or in its Games folder */
    {
        char root[PC5_PATH], games[PC5_PATH];
        Pc5Source found[8];
        path(root, sizeof(root), "%s/zipdrive", dir);
        path(games, sizeof(games), "%s/Games", root);
        pc5_mkdirs(games);
        path(file, sizeof(file), "%s/Top Game.zip", root);
        make_test_zip(file, game, 6, 0);
        path(file, sizeof(file), "%s/Inner.zip", games);
        make_test_zip(file, loose, 2, 0);
        path(file, sizeof(file), "%s/notes.zip", root);
        write_text(file, "not a zip");
        const char *roots[] = { root, NULL };
        int n = pc5_source_scan(roots, found, 8);
        CHECK(n == 2 && found[0].setup == PC5_SETUP_ZIP && found[1].setup == PC5_SETUP_ZIP &&
                  !strcmp(found[0].name, "Inner") && !strcmp(found[1].name, "Top Game"),
              "a game's zip found at the top and in Games, a file named .zip that isn't one left out (%d)", n);
    }
}

static void test_inno(void)
{
    char dir[PC5_PATH], exe[PC5_PATH], dest[PC5_PATH], file[PC5_PATH], error[PC5_ERROR];

    /* the call instruction filter, undone */
    uint8_t program[70000], coded[70000];
    uint32_t seed = 12345;
    for (size_t i = 0; i < sizeof(program); i++) {
        seed = seed * 1103515245u + 12345u;
        program[i] = (uint8_t)(seed >> 16);
        if (i % 97 == 0) program[i] = 0xe8;
        if (i % 97 == 4) program[i] = (i / 97) % 2 ? 0x00 : 0xff;
    }
    memcpy(coded, program, sizeof(coded));
    inno_filter_encode(coded, sizeof(coded), 1);
    CHECK(memcmp(coded, program, sizeof(coded)), "the filter changes a program");
    pc5_inno_unfilter(5309, coded, sizeof(coded));
    CHECK(!memcmp(coded, program, sizeof(coded)), "5309's filter undone");
    memcpy(coded, program, sizeof(coded));
    inno_filter_encode(coded, sizeof(coded), 0);
    pc5_inno_unfilter(5200, coded, sizeof(coded));
    CHECK(!memcmp(coded, program, sizeof(coded)), "5200's filter undone");

    /* Languages and Check */
    CHECK(pc5_inno_match("english", "english", 1) && !pc5_inno_match("english", "german", 1), "a language");
    CHECK(pc5_inno_match("english german", "german", 1) && pc5_inno_match("english or german", "german", 1),
          "a list of languages, and one with or");
    CHECK(!pc5_inno_match("not german", "german", 1) && pc5_inno_match("", "german", 1), "not, and nothing");
    CHECK(pc5_inno_match("Is64BitInstallMode", NULL, 1) && !pc5_inno_match("Is64BitInstallMode", NULL, 0) &&
          !pc5_inno_match("not Is64BitInstallMode", NULL, 1) && pc5_inno_match("not Is64BitInstallMode", NULL, 0),
          "Is64BitInstallMode");
    CHECK(pc5_inno_match("IsWin64 and not IsARM64", NULL, 1), "and, not");
    CHECK(pc5_inno_match("NeedsDirectX('9')", NULL, 1) && pc5_inno_match("not NeedsDirectX", NULL, 1),
          "a function PC5 doesn't know: the file is kept");

    /* an installer, its data in two slices */
    path(dir, sizeof(dir), "%s/inno", work);
    path(exe, sizeof(exe), "%s/setup.exe", dir);
    path(dest, sizeof(dest), "%s/out", dir);
    pc5_mkdirs(dir);
    const char *readme = "Read me first.", *en = "Hello", *de = "Hallo", *older = "older", *newer = "newer",
               *x64 = "64-bit", *x86 = "32-bit", *helper = "setup's own";
    uint8_t big[5000];
    for (size_t i = 0; i < sizeof(big); i++) big[i] = (uint8_t)(i * 7);
    /* chunk 1, zlib: the program (filtered), readme, en, de, older, newer, x64, x86, helper, solid */
    Pc5Buf solid = { 0 }, chunk1 = { 0 }, part1 = { 0 }, part2 = { 0 }, slice1 = { 0 }, slice2 = { 0 };
    InnoData data[12];
    memset(data, 0, sizeof(data));
    const uint8_t *pieces[9] = { program, (const uint8_t *)readme, (const uint8_t *)en, (const uint8_t *)de, (const uint8_t *)older,
                                 (const uint8_t *)newer, (const uint8_t *)x64, (const uint8_t *)x86, (const uint8_t *)helper };
    size_t sizes[9] = { 4000, strlen(readme), strlen(en), strlen(de), strlen(older), strlen(newer), strlen(x64), strlen(x86), strlen(helper) };
    for (int i = 0; i < 9; i++) {
        data[i].offset = solid.len;
        data[i].size = sizes[i];
        data[i].compressed = 1;
        inno_sha256(pieces[i], sizes[i], data[i].sum);
        if (i == 0) {
            memcpy(coded, program, 4000);
            inno_filter_encode(coded, 4000, 1);
            pc5_buf_put(&solid, coded, 4000);
            data[i].call = 1;
        } else {
            pc5_buf_put(&solid, pieces[i], sizes[i]);
        }
    }
    pc5_buf_put(&chunk1, "zlb\x1a", 4);
    inno_zlib(&chunk1, solid.data, solid.len);
    /* chunks 2 and 3, stored: a GOG Galaxy file's two parts, each zlib; the second crosses into slice 2 */
    pc5_buf_put(&part1, "zlb\x1a", 4);
    size_t p1 = part1.len;
    inno_zlib(&part1, big, 3000);
    pc5_buf_put(&part2, "zlb\x1a", 4);
    size_t p2 = part2.len;
    inno_zlib(&part2, big + 3000, 2000);
    pc5_buf_put(&slice1, "idska32\x1a\0\0\0\0", 12);
    uint32_t start1 = (uint32_t)slice1.len;
    pc5_buf_put(&slice1, chunk1.data, chunk1.len);
    for (int i = 0; i < 9; i++) {
        data[i].first = data[i].last = 0;
        data[i].start = start1;
        data[i].chunk_size = chunk1.len - 4;
    }
    /* an empty file, where chunk 1 ends */
    data[11] = data[0];
    data[11].offset = solid.len;
    data[11].size = 0;
    data[11].call = 0;
    inno_sha256((const uint8_t *)"", 0, data[11].sum);
    uint32_t start2 = (uint32_t)slice1.len;
    pc5_buf_put(&slice1, part1.data, part1.len);
    data[9].start = start2;
    data[9].size = part1.len - p1;
    data[9].chunk_size = part1.len - 4;
    inno_sha256(part1.data + p1, part1.len - p1, data[9].sum);
    uint32_t start3 = (uint32_t)slice1.len;
    size_t first_half = part2.len / 2;
    pc5_buf_put(&slice1, part2.data, first_half);
    pc5_buf_put(&slice2, "idska32\x1a\0\0\0\0", 12);
    pc5_buf_put(&slice2, part2.data + first_half, part2.len - first_half);
    data[10].first = 0;
    data[10].last = 1;
    data[10].start = start3;
    data[10].size = part2.len - p2;
    data[10].chunk_size = part2.len - 4;
    inno_sha256(part2.data + p2, part2.len - p2, data[10].sum);
    uint32_t total1 = (uint32_t)slice1.len, total2 = (uint32_t)slice2.len;
    memcpy(slice1.data + 8, &total1, 4);
    memcpy(slice2.data + 8, &total2, 4);
    path(file, sizeof(file), "%s/setup-1.bin", dir);
    CHECK(!pc5_write_file(file, slice1.data, slice1.len), "slice 1");
    path(file, sizeof(file), "%s/SETUP-2.BIN", dir);   /* its name's case as a PC might write it */
    CHECK(!pc5_write_file(file, slice2.data, slice2.len), "slice 2");
    char galaxy_before[200], galaxy_after1[120], galaxy_after2[120];
    snprintf(galaxy_before, sizeof(galaxy_before), "before_install('0123456789abcdef0123456789abcdef', 'game\\big.dat', 2)");
    snprintf(galaxy_after1, sizeof(galaxy_after1), "after_install('0123456789abcdef0123456789abcdef', %zu, 3000)", part1.len - p1);
    snprintf(galaxy_after2, sizeof(galaxy_after2), "after_install('0123456789abcdef0123456789abcdef', %zu, 2000)", part2.len - p2);
    const InnoFile files[] = {
        { "{app}\\bin\\game.exe", NULL, NULL, NULL, NULL, 0, 0 },
        { "{app}\\readme.txt", NULL, NULL, NULL, NULL, 1, 0 },
        { "{app}\\copy of readme.txt", NULL, NULL, NULL, NULL, 1, 0 },   /* the same data: a copy */
        { "{app}\\data\\text.txt", "english", NULL, NULL, NULL, 2, 0 },
        { "{app}\\data\\text.txt", "german", NULL, NULL, NULL, 3, 0 },
        { "{app}\\same.txt", NULL, NULL, NULL, NULL, 4, 0 },
        { "{app}\\SAME.txt", NULL, NULL, NULL, NULL, 5, 0 },               /* the later of two wins */
        { "{app}\\arch.dll", NULL, "Is64BitInstallMode", NULL, NULL, 6, 0 },
        { "{app}\\arch.dll", NULL, "not Is64BitInstallMode", NULL, NULL, 7, 0 },
        { "{tmp}\\helper.dll", NULL, NULL, NULL, NULL, 8, 1 },
        { "{sys}\\system.dll", NULL, NULL, NULL, NULL, 8, 0 },
        { "{app}\\..\\outside.txt", NULL, NULL, NULL, NULL, 8, 0 },
        { "{app}\\0123456789abcdef0123456789abcdef", NULL, NULL, galaxy_before, galaxy_after1, 9, 0 },
        { "{app}\\0123456789abcdef0123456789abcdef", NULL, NULL, NULL, galaxy_after2, 10, 0 },
        { "{app}\\empty.txt", NULL, NULL, NULL, NULL, 11, 0 },
    };
    inno_write_setup(exe, "GOG.com", files, (int)(sizeof(files) / sizeof(files[0])), data, 12);
    CHECK(pc5_inno_is_setup(exe), "an installer known by its loader");
    path(file, sizeof(file), "%s/setup-1.bin", dir);
    CHECK(!pc5_inno_is_setup(file), "its .bin isn't one");

    Pc5InnoInfo info;
    CHECK(!pc5_inno_read(exe, "german", &info, error, sizeof(error)), "the installer read: %s", error);
    CHECK(!strcmp(info.name, "Test Game") && !strcmp(info.version, "6.4.3") && !strcmp(info.language, "german") && info.gog,
          "its name, version, language and GOG: %s %s %s %d", info.name, info.version, info.language, info.gog);
    CHECK(info.files == 8, "the files it unpacks (the copy, German, the later, 64-bit, the Galaxy file, the empty one): %u",
          info.files);
    Pc5InnoProgress progress;
    memset(&progress, 0, sizeof(progress));
    int r = pc5_inno_unpack(exe, "german", dest, &progress, error, sizeof(error));
    CHECK(!r, "unpacked: %s", error);
    CHECK(progress.done == progress.total && progress.total == info.bytes, "all of it: %llu of %llu",
          (unsigned long long)progress.done, (unsigned long long)progress.total);
    Pc5Buf got = { 0 };
    path(file, sizeof(file), "%s/bin/game.exe", dest);
    CHECK(!pc5_read_file(file, &got, 1 << 20) && got.len == 4000 && !memcmp(got.data, program, 4000), "the program, unfiltered");
    pc5_buf_free(&got);
    path(file, sizeof(file), "%s/readme.txt", dest);
    CHECK(file_is(file, readme), "readme.txt");
    path(file, sizeof(file), "%s/copy of readme.txt", dest);
    CHECK(file_is(file, readme), "a file with the same data, copied");
    path(file, sizeof(file), "%s/data/text.txt", dest);
    CHECK(file_is(file, de), "the German text");
    path(file, sizeof(file), "%s/SAME.txt", dest);
    CHECK(file_is(file, newer), "of two for one place, the later");
    path(file, sizeof(file), "%s/arch.dll", dest);
    CHECK(file_is(file, x64), "the 64-bit one, the installer installing in 64-bit mode");
    path(file, sizeof(file), "%s/empty.txt", dest);
    CHECK(file_is(file, ""), "an empty file, at the end of its chunk");
    path(file, sizeof(file), "%s/helper.dll", dest);
    CHECK(!pc5_exists(file), "setup's own files left out");
    path(file, sizeof(file), "%s/../outside.txt", dest);
    CHECK(!pc5_exists(file), "nothing outside the game's folder");
    path(file, sizeof(file), "%s/saves", dest);
    CHECK(pc5_is_dir(file), "the folders setup makes");
    path(file, sizeof(file), "%s/game/big.dat", dest);
    CHECK(!pc5_read_file(file, &got, 1 << 20) && got.len == sizeof(big) && !memcmp(got.data, big, sizeof(big)),
          "the GOG Galaxy file, its parts inflated and put together");
    pc5_buf_free(&got);

    /* English, when that is asked for */
    path(dest, sizeof(dest), "%s/out-en", dir);
    CHECK(!pc5_inno_unpack(exe, "english", dest, NULL, error, sizeof(error)), "unpacked in English: %s", error);
    path(file, sizeof(file), "%s/data/text.txt", dest);
    CHECK(file_is(file, en), "the English text");
    /* a language it doesn't have: English */
    CHECK(!pc5_inno_read(exe, "polish", &info, error, sizeof(error)) && !strcmp(info.language, "english"),
          "English for a language it doesn't have: %s", info.language);

    /* a damaged file is found, and a missing slice named */
    path(file, sizeof(file), "%s/setup-1.bin", dir);
    slice1.data[start1 + 40] ^= 0x55;
    CHECK(!pc5_write_file(file, slice1.data, slice1.len), "a damaged slice");
    path(dest, sizeof(dest), "%s/out-bad", dir);
    CHECK(pc5_inno_unpack(exe, "german", dest, NULL, error, sizeof(error)) < 0 && error[0], "a damaged installer refused: %s", error);
    unlink(file);
    CHECK(pc5_inno_unpack(exe, "german", dest, NULL, error, sizeof(error)) < 0 && strstr(error, "setup-1.bin"),
          "the missing part named: %s", error);
    /* stopped */
    CHECK(!pc5_write_file(file, slice1.data, slice1.len), "the slice back");
    slice1.data[start1 + 40] ^= 0x55;
    CHECK(!pc5_write_file(file, slice1.data, slice1.len), "the slice back as it was");
    memset(&progress, 0, sizeof(progress));
    progress.cancel = 1;
    CHECK(pc5_inno_unpack(exe, "german", dest, &progress, error, sizeof(error)) == 1, "stopped when asked");

    /* not installers */
    path(file, sizeof(file), "%s/readme.exe", dir);
    write_text(file, "MZ not a setup");
    CHECK(!pc5_inno_is_setup(file), "a program that isn't an installer");
    CHECK(pc5_inno_read(file, NULL, &info, error, sizeof(error)) < 0 && error[0], "refused: %s", error);
    path(file, sizeof(file), "%s/unins000.exe", dir);
    copy_file(exe, file);
    CHECK(!pc5_inno_is_setup(file), "an uninstaller isn't offered");
    unlink(file);
    path(file, sizeof(file), "%s/readme.exe", dir);
    unlink(file);

    /* found where games are looked for: at the top, and a folder of installers */
    char root[PC5_PATH], folder[PC5_PATH];
    path(root, sizeof(root), "%s/inno-drive", work);
    path(folder, sizeof(folder), "%s/Test Game", root);
    path(file, sizeof(file), "%s/setup_test_game.exe", root);
    copy_file(exe, file);
    path(file, sizeof(file), "%s/setup.exe", folder);
    copy_file(exe, file);
    path(file, sizeof(file), "%s/setup-1.bin", folder);
    copy_file(exe, file);
    path(file, sizeof(file), "%s/setup_dlc.exe", folder);
    copy_file(exe, file);
    path(file, sizeof(file), "%s/Real Game/game.exe", root);
    copy_file(exe, file);
    path(file, sizeof(file), "%s/Real Game/data/x.txt", root);
    write_text(file, "x");
    const char *roots[] = { root, NULL };
    Pc5Source found[8];
    int n = pc5_source_scan(roots, found, 8);
    int loose = -1, setups = -1, game = -1;
    for (int i = 0; i < n; i++) {
        if (!strcmp(found[i].name, "setup_test_game")) loose = i;
        if (!strcmp(found[i].name, "Test Game")) setups = i;
        if (!strcmp(found[i].name, "Real Game")) game = i;
    }
    CHECK(n == 3 && loose >= 0 && setups >= 0 && game >= 0, "an installer, a folder of them and a game: %d", n);
    CHECK(loose >= 0 && found[loose].setup && setups >= 0 && found[setups].setup && game >= 0 && !found[game].setup,
          "installers marked, the game folder not");
    char list[4][PC5_PATH];
    CHECK(setups >= 0 && pc5_source_setups(&found[setups], list, 4) == 2 && !strcmp(strrchr(list[0], '/') + 1, "setup.exe"),
          "a folder's installers, the game's (the largest, with its .bin) first");
    CHECK(loose >= 0 && pc5_source_setups(&found[loose], list, 4) == 1 && !strcmp(list[0], found[loose].path), "one installer");
    pc5_buf_free(&solid);
    pc5_buf_free(&chunk1);
    pc5_buf_free(&part1);
    pc5_buf_free(&part2);
    pc5_buf_free(&slice1);
    pc5_buf_free(&slice2);
}

/* ---- Epic Games Store (pc5_epic.h) -------------------------------------------------------- */

typedef struct MockEpic {
    Pc5Buf manifest;
    Pc5Buf chunk;
    char expected_chunk_url[512];
    /* Many chunks: chunk i (its GUID's last word) is bodies[i], as Epic's CDN keeps it. */
    Pc5Buf *bodies;
    int body_count;
    int second_cdn;          /* the manifest info lists cdn2.example after cdn.example */
    int dead_on_first;       /* this chunk is never served by cdn.example (-1: none) */
    int fail_once;           /* this chunk's first request gets a 503 (-1: none) */
    int corrupt;             /* this chunk comes with a byte changed corrupt_times times (-1: none) */
    int corrupt_times;
    int pace;                /* bytes a second on each connection (0: at once) */
    int stagger;             /* of each 8 chunks, the later ones answer sooner */
    pthread_mutex_t lock;
    int requests[64];
    int in_flight, max_in_flight;
    int order[256], finished;   /* the chunks in the order their bodies were sent whole */
} MockEpic;

static void fill_eg1(char *out, size_t len, const char *tail)
{
    size_t tlen = strlen(tail);
    memcpy(out, "eg1~", 4);
    memset(out + 4, 'A', len - 4 - tlen);
    memcpy(out + len - tlen, tail, tlen + 1);
}

static int mock_epic_post(void *ctx, const char *url, const char *auth, const char *ct, const void *body,
                          size_t body_size, Pc5Buf *out, size_t max, int *status)
{
    (void)ctx; (void)auth; (void)ct; (void)max;
    out->len = 0;
    if (!strstr(url, "/account/api/oauth/token")) { *status = 404; return 0; }
    char acc[2600], ref[1600];
    fill_eg1(acc, 2500, "_ACC_END");
    fill_eg1(ref, 1500, "_REF_END");
    if (body && body_size && strstr((const char *)body, "code=goodcode1234567890")) {
        pc5_buf_printf(out, "{\"access_token\":\"%s\",\"refresh_token\":\"%s\","
                            "\"account_id\":\"acct99\",\"displayName\":\"EpicTester\",\"expires_in\":7200}", acc, ref);
        *status = 200;
        return 0;
    }
    if (body && body_size && strstr((const char *)body, ref)) {
        pc5_buf_printf(out, "{\"access_token\":\"%s\",\"refresh_token\":\"%s\","
                            "\"account_id\":\"acct99\",\"displayName\":\"EpicTester\",\"expires_in\":7200}", acc, ref);
        *status = 200;
        return 0;
    }
    pc5_buf_puts(out, "{\"errorMessage\":\"Invalid code\"}");
    *status = 400;
    return 0;
}

static int mock_epic_get(void *ctx, const char *url, const char *auth, Pc5Buf *out, size_t max, int *status)
{
    (void)max;
    out->len = 0;
    if (!auth || strncmp(auth, "Bearer eg1~", 11) || !strstr(auth, "_ACC_END")) { *status = 401; return 0; }
    if (strstr(url, "/assets/Windows?label=Live")) {
        const char *json = "["
            "{\"appName\":\"SampleApp\",\"namespace\":\"ns1\",\"catalogItemId\":\"cat1\",\"buildVersion\":\"1.0\"},"
            "{\"appName\":\"UE_5.4\",\"namespace\":\"ue\",\"catalogItemId\":\"ue5\",\"buildVersion\":\"5.4\"}"
            "]";
        pc5_buf_puts(out, json);
        *status = 200;
        return 0;
    }
    if (strstr(url, "/bulk/items")) {
        const char *json = "{\"cat1\":{\"title\":\"Sample Epic Game\","
                           "\"categories\":[{\"path\":\"games\"}],"
                           "\"keyImages\":[{\"type\":\"DieselGameBoxTall\",\"url\":\"https://cdn.example/cover.jpg\"}]}}";
        pc5_buf_puts(out, json);
        *status = 200;
        return 0;
    }
    if (strstr(url, "/assets/v2/platform/Windows/")) {
        const MockEpic *m = ctx;
        if (m && m->second_cdn)
            pc5_buf_puts(out, "{\"elements\":[{\"manifests\":[{\"uri\":\"https://cdn.example/builds/game.manifest\"},"
                              "{\"uri\":\"https://cdn2.example/builds/game.manifest\",\"queryParams\":[{\"name\":\"t\",\"value\":\"1\"}]}]}]}");
        else
            pc5_buf_puts(out, "{\"elements\":[{\"manifests\":[{\"uri\":\"https://cdn.example/builds/game.manifest\"}]}]}");
        *status = 200;
        return 0;
    }
    *status = 404;
    return 0;
}

static int mock_epic_download(void *ctx, const char *url, const char *auth, const char *headers, const Pc5Sink *sink,
                              int *status)
{
    MockEpic *m = ctx;
    (void)auth; (void)headers;
    if (strstr(url, "game.manifest")) {
        *status = 200;
        return sink->write(sink->context, m->manifest.data, m->manifest.len);
    }
    if (!strcmp(url, m->expected_chunk_url)) {
        *status = 200;
        return sink->write(sink->context, m->chunk.data, m->chunk.len);
    }
    const char *tail = strstr(url, "/ChunksV4/07/0123456789ABCDEF_111111112222222233333333");
    if (m->bodies && tail) {
        int i = (int)strtol(tail + 54, NULL, 16);
        if (i < 0 || i >= m->body_count || i >= 64) { *status = 404; return 0; }
        int second = !strncmp(url, "https://cdn2.example/", 21);
        pthread_mutex_lock(&m->lock);
        int asked = m->requests[i]++;
        if (++m->in_flight > m->max_in_flight) m->max_in_flight = m->in_flight;
        int corrupt = i == m->corrupt && m->corrupt_times > 0 ? (m->corrupt_times--, 1) : 0;
        pthread_mutex_unlock(&m->lock);
        int rc = 0;
        *status = 200;
        if ((i == m->dead_on_first && !second) || (i == m->fail_once && !asked)) {
            *status = (i == m->fail_once) ? 503 : 404;
        } else {
            const Pc5Buf *b = &m->bodies[i];
            if (m->stagger) {
                struct timespec ts = { 0, (long)(7 - i % 8) * 4 * 1000000L };
                nanosleep(&ts, NULL);
            }
            uint8_t *copy = corrupt ? pc5_alloc(b->len) : NULL;
            if (copy) { memcpy(copy, b->data, b->len); copy[b->len - 1] ^= 0x5a; }
            const uint8_t *data = copy ? copy : b->data;
            size_t piece = m->pace ? 64u << 10 : b->len;
            if (m->pace) {
                struct timespec rtt = { 0, 30 * 1000000L };   /* the request's round trip */
                nanosleep(&rtt, NULL);
            }
            for (size_t at = 0; at < b->len && !rc; at += piece) {
                size_t n = b->len - at < piece ? b->len - at : piece;
                if (sink->stop && sink->stop(sink->context)) { rc = -1; break; }
                if (m->pace) {
                    long ns = (long)((double)n / m->pace * 1e9);
                    struct timespec ts = { ns / 1000000000L, ns % 1000000000L };
                    nanosleep(&ts, NULL);
                }
                rc = sink->write(sink->context, data + at, n);
            }
            pc5_free(copy);
            if (!rc) {
                pthread_mutex_lock(&m->lock);
                if (m->finished < 256) m->order[m->finished++] = i;
                pthread_mutex_unlock(&m->lock);
            }
        }
        pthread_mutex_lock(&m->lock);
        m->in_flight--;
        pthread_mutex_unlock(&m->lock);
        return rc;
    }
    *status = 404;
    return 0;
}

static void put_u32(Pc5Buf *b, uint32_t v)
{
    uint8_t d[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    pc5_buf_put(b, d, 4);
}
static void put_u64(Pc5Buf *b, uint64_t v) { put_u32(b, (uint32_t)v); put_u32(b, (uint32_t)(v >> 32)); }
static void put_u8(Pc5Buf *b, uint8_t v) { pc5_buf_put(b, &v, 1); }
static void put_fstr(Pc5Buf *b, const char *s)
{
    if (!s || !*s) { put_u32(b, 0); return; }
    uint32_t n = (uint32_t)strlen(s) + 1;
    put_u32(b, n);
    pc5_buf_put(b, s, n);
}

/* An Epic manifest of one chunk (the test's GUID and hash, window bytes) and files made of parts of it:
 * file i is parts[i] times the chunk's first part_size bytes, its SHA-1 sha[i]. */
static void epic_manifest(Pc5Buf *out, uint32_t window, uint64_t chunk_file_size, const uint8_t chunk_sha[20], int count,
                          const char *const *names, const uint8_t (*sha)[20], const uint32_t *parts, uint32_t part_size)
{
    Pc5Buf mbody = { 0 }, meta = { 0 }, cdl = { 0 }, fml = { 0 };
    put_u8(&meta, 0); put_u32(&meta, 18); put_u8(&meta, 0); put_u32(&meta, 1);
    put_fstr(&meta, "SampleApp"); put_fstr(&meta, "1.0"); put_fstr(&meta, names[0]);
    put_u32(&mbody, (uint32_t)(meta.len + 4)); pc5_buf_put(&mbody, meta.data, meta.len);
    put_u8(&cdl, 0); put_u32(&cdl, 1);
    put_u32(&cdl, 0x11111111u); put_u32(&cdl, 0x22222222u); put_u32(&cdl, 0x33333333u); put_u32(&cdl, 0x44444444u);
    put_u64(&cdl, 0x0123456789ABCDEFULL);
    pc5_buf_put(&cdl, chunk_sha, 20);
    put_u8(&cdl, 7);
    put_u32(&cdl, window);
    put_u64(&cdl, chunk_file_size);
    put_u32(&mbody, (uint32_t)(cdl.len + 4)); pc5_buf_put(&mbody, cdl.data, cdl.len);
    put_u8(&fml, 0); put_u32(&fml, (uint32_t)count);
    for (int i = 0; i < count; i++) put_fstr(&fml, names[i]);
    for (int i = 0; i < count; i++) put_fstr(&fml, "");
    for (int i = 0; i < count; i++) pc5_buf_put(&fml, sha[i], 20);
    for (int i = 0; i < count; i++) put_u8(&fml, 0);
    for (int i = 0; i < count; i++) put_u32(&fml, 0);
    for (int i = 0; i < count; i++) {
        put_u32(&fml, parts[i]);
        for (uint32_t k = 0; k < parts[i]; k++) {
            put_u32(&fml, 28);
            put_u32(&fml, 0x11111111u); put_u32(&fml, 0x22222222u); put_u32(&fml, 0x33333333u); put_u32(&fml, 0x44444444u);
            put_u32(&fml, 0); put_u32(&fml, part_size);
        }
    }
    put_u32(&mbody, (uint32_t)(fml.len + 4)); pc5_buf_put(&mbody, fml.data, fml.len);
    uint8_t msha[20];
    pc5_epic_sha1(mbody.data, mbody.len, msha);
    out->len = 0;
    put_u32(out, 0x44BEC00Cu);
    put_u32(out, 41);
    put_u32(out, (uint32_t)mbody.len);
    put_u32(out, (uint32_t)mbody.len);
    pc5_buf_put(out, msha, 20);
    put_u8(out, 0);
    put_u32(out, 18);
    pc5_buf_put(out, mbody.data, mbody.len);
    pc5_buf_free(&meta); pc5_buf_free(&cdl); pc5_buf_free(&fml); pc5_buf_free(&mbody);
}

/* A part of a file in an Epic manifest of many chunks: chunk (its GUID's last word), offset, size. */
typedef struct EpicPart {
    uint32_t chunk, offset, size;
} EpicPart;

static uint8_t epic_byte(uint32_t chunk, uint32_t at) { return (uint8_t)(chunk * 37 + at * 13 + (at >> 9)); }

/* Chunk i of window bytes as Epic's CDN keeps it: a version 3 header carrying its SHA-1, stored. */
static void epic_chunk_body(Pc5Buf *out, uint32_t i, uint32_t window)
{
    uint8_t *data = pc5_alloc(window), sha[20];
    for (uint32_t k = 0; k < window; k++) data[k] = epic_byte(i, k);
    pc5_epic_sha1(data, window, sha);
    out->len = 0;
    put_u32(out, 0xB1FE3AA2u);
    put_u32(out, 3);
    put_u32(out, 66);
    put_u32(out, window);
    put_u32(out, 0x11111111u); put_u32(out, 0x22222222u); put_u32(out, 0x33333333u); put_u32(out, i);
    put_u64(out, 0x0123456789ABCDEFULL);
    put_u8(out, 0);
    pc5_buf_put(out, sha, 20);
    put_u8(out, 2);            /* hash type: SHA-1 */
    put_u32(out, window);
    pc5_buf_put(out, data, window);
    pc5_free(data);
}

/* A file's bytes made from its parts; its SHA-1 into sha. */
static uint8_t *epic_file_bytes(const EpicPart *parts, uint32_t count, size_t *size, uint8_t sha[20])
{
    size_t n = 0;
    for (uint32_t p = 0; p < count; p++) n += parts[p].size;
    uint8_t *data = pc5_alloc(n + 1), *at = data;
    for (uint32_t p = 0; p < count; p++)
        for (uint32_t k = 0; k < parts[p].size; k++) *at++ = epic_byte(parts[p].chunk, parts[p].offset + k);
    pc5_epic_sha1(data, n, sha);
    *size = n;
    return data;
}

/* An Epic manifest of chunks 0..chunks-1 (window bytes, bodies as the CDN keeps them) and count files. */
static void epic_manifest_multi(Pc5Buf *out, uint32_t chunks, uint32_t window, const Pc5Buf *bodies, int count,
                                const char *const *names, const EpicPart *const *parts, const uint32_t *part_counts)
{
    Pc5Buf mbody = { 0 }, meta = { 0 }, cdl = { 0 }, fml = { 0 };
    put_u8(&meta, 0); put_u32(&meta, 18); put_u8(&meta, 0); put_u32(&meta, 1);
    put_fstr(&meta, "SampleApp"); put_fstr(&meta, "1.0"); put_fstr(&meta, names[0]);
    put_u32(&mbody, (uint32_t)(meta.len + 4)); pc5_buf_put(&mbody, meta.data, meta.len);
    put_u8(&cdl, 0); put_u32(&cdl, chunks);
    for (uint32_t i = 0; i < chunks; i++) {
        put_u32(&cdl, 0x11111111u); put_u32(&cdl, 0x22222222u); put_u32(&cdl, 0x33333333u); put_u32(&cdl, i);
    }
    for (uint32_t i = 0; i < chunks; i++) put_u64(&cdl, 0x0123456789ABCDEFULL);
    for (uint32_t i = 0; i < chunks; i++) pc5_buf_put(&cdl, bodies[i].data + 41, 20);
    for (uint32_t i = 0; i < chunks; i++) put_u8(&cdl, 7);
    for (uint32_t i = 0; i < chunks; i++) put_u32(&cdl, window);
    for (uint32_t i = 0; i < chunks; i++) put_u64(&cdl, bodies[i].len);
    put_u32(&mbody, (uint32_t)(cdl.len + 4)); pc5_buf_put(&mbody, cdl.data, cdl.len);
    put_u8(&fml, 0); put_u32(&fml, (uint32_t)count);
    for (int i = 0; i < count; i++) put_fstr(&fml, names[i]);
    for (int i = 0; i < count; i++) put_fstr(&fml, "");
    for (int i = 0; i < count; i++) {
        size_t n;
        uint8_t sha[20];
        pc5_free(epic_file_bytes(parts[i], part_counts[i], &n, sha));
        pc5_buf_put(&fml, sha, 20);
    }
    for (int i = 0; i < count; i++) put_u8(&fml, 0);
    for (int i = 0; i < count; i++) put_u32(&fml, 0);
    for (int i = 0; i < count; i++) {
        put_u32(&fml, part_counts[i]);
        for (uint32_t k = 0; k < part_counts[i]; k++) {
            put_u32(&fml, 28);
            put_u32(&fml, 0x11111111u); put_u32(&fml, 0x22222222u); put_u32(&fml, 0x33333333u); put_u32(&fml, parts[i][k].chunk);
            put_u32(&fml, parts[i][k].offset); put_u32(&fml, parts[i][k].size);
        }
    }
    put_u32(&mbody, (uint32_t)(fml.len + 4)); pc5_buf_put(&mbody, fml.data, fml.len);
    uint8_t msha[20];
    pc5_epic_sha1(mbody.data, mbody.len, msha);
    out->len = 0;
    put_u32(out, 0x44BEC00Cu);
    put_u32(out, 41);
    put_u32(out, (uint32_t)mbody.len);
    put_u32(out, (uint32_t)mbody.len);
    pc5_buf_put(out, msha, 20);
    put_u8(out, 0);
    put_u32(out, 18);
    pc5_buf_put(out, mbody.data, mbody.len);
    pc5_buf_free(&meta); pc5_buf_free(&cdl); pc5_buf_free(&fml); pc5_buf_free(&mbody);
}

/* The mock's counters cleared for the next run. */
static void epic_mock_reset(MockEpic *m)
{
    pthread_mutex_lock(&m->lock);
    memset(m->requests, 0, sizeof(m->requests));
    m->in_flight = m->max_in_flight = m->finished = 0;
    m->dead_on_first = m->fail_once = m->corrupt = -1;
    m->corrupt_times = m->pace = m->stagger = m->second_cdn = 0;
    pthread_mutex_unlock(&m->lock);
}

/* path's bytes are data's. */
static int epic_file_is(const char *file, const uint8_t *data, size_t size)
{
    Pc5Buf b = { 0 };
    int same = !pc5_read_file(file, &b, size + 16) && b.len == size && (!size || !memcmp(b.data, data, size));
    pc5_buf_free(&b);
    return same;
}

static double epic_seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* An Epic job run to its end: its last status. */
static Pc5EpicStatus epic_run(const Pc5EpicGame *game, const char *inst)
{
    char err[PC5_ERROR] = "";
    Pc5EpicStatus st = { 0 };
    Pc5EpicJob *job = pc5_epic_install_begin(game, inst, err, sizeof(err));
    if (!job) { st.phase = PC5_EPIC_FAILED; pc5_copy(st.error, sizeof(st.error), err); return st; }
    for (int tries = 0; tries < 12000; tries++) {
        pc5_epic_status(job, &st);
        if (st.phase >= PC5_EPIC_DONE) break;
        struct timespec ts = { 0, 10 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    pc5_epic_end(job);
    return st;
}

static void test_epic(void)
{
    char code[128], err[PC5_ERROR] = "", name[PC5_NAME] = "", root[PC5_PATH], inst[PC5_PATH];
    /* Paste extraction: JSON, URL, raw code, and invalid pastes */
    CHECK(!pc5_epic_code_from_paste("{\"redirectUrl\":\"https://x\",\"authorizationCode\":\"abcdef0123456789abcdef0123456789\"}",
                                    code, sizeof(code)) && !strcmp(code, "abcdef0123456789abcdef0123456789"),
          "Epic paste: JSON authorizationCode");
    CHECK(!pc5_epic_code_from_paste("https://www.epicgames.com/id/api/redirect?code=goodcode1234567890&x=1",
                                    code, sizeof(code)) && !strcmp(code, "goodcode1234567890"),
          "Epic paste: URL query code");
    CHECK(!pc5_epic_code_from_paste("  \"goodcode1234567890\" \n", code, sizeof(code)) &&
          !strcmp(code, "goodcode1234567890"), "Epic paste: raw quoted code");
    CHECK(pc5_epic_code_from_paste("short", code, sizeof(code)) &&
          pc5_epic_code_from_paste("{\"other\":\"value\"}", code, sizeof(code)),
          "Epic paste: invalid rejected");

    /* Build a minimal binary Epic manifest + stored chunk */
    const uint8_t payload[] = "Hello Epic PS5!";
    size_t plen = sizeof(payload) - 1;
    uint8_t sha[20];
    pc5_epic_sha1(payload, plen, sha);
    MockEpic mock = { 0 };

    /* Chunk binary (magic 0xB1FE3AA2, 41-byte header, stored_as=0) */
    put_u32(&mock.chunk, 0xB1FE3AA2u);
    put_u32(&mock.chunk, 2);   /* version */
    put_u32(&mock.chunk, 41);  /* header_size */
    put_u32(&mock.chunk, (uint32_t)plen); /* data_size */
    put_u32(&mock.chunk, 0x11111111u); put_u32(&mock.chunk, 0x22222222u);
    put_u32(&mock.chunk, 0x33333333u); put_u32(&mock.chunk, 0x44444444u);
    put_u64(&mock.chunk, 0x0123456789ABCDEFULL);
    put_u8(&mock.chunk, 0);    /* stored_as = raw */
    pc5_buf_put(&mock.chunk, payload, plen);

    /* Manifest body: Meta + ChunkDataList + FileManifestList */
    Pc5Buf mbody = { 0 }, meta = { 0 }, cdl = { 0 }, fml = { 0 };
    put_u8(&meta, 0); put_u32(&meta, 18); put_u8(&meta, 0); put_u32(&meta, 1);
    put_fstr(&meta, "SampleApp"); put_fstr(&meta, "1.0"); put_fstr(&meta, "Bin/Game.exe");
    put_u32(&mbody, (uint32_t)(meta.len + 4)); pc5_buf_put(&mbody, meta.data, meta.len);

    put_u8(&cdl, 0); put_u32(&cdl, 1);
    put_u32(&cdl, 0x11111111u); put_u32(&cdl, 0x22222222u); put_u32(&cdl, 0x33333333u); put_u32(&cdl, 0x44444444u);
    put_u64(&cdl, 0x0123456789ABCDEFULL);
    pc5_buf_put(&cdl, sha, 20);
    put_u8(&cdl, 7);
    put_u32(&cdl, (uint32_t)plen);
    put_u64(&cdl, mock.chunk.len);
    put_u32(&mbody, (uint32_t)(cdl.len + 4)); pc5_buf_put(&mbody, cdl.data, cdl.len);

    put_u8(&fml, 0); put_u32(&fml, 1);
    put_fstr(&fml, "Bin/Game.exe");
    put_fstr(&fml, "");
    pc5_buf_put(&fml, sha, 20);
    put_u8(&fml, 0);
    put_u32(&fml, 0); /* 0 install tags */
    put_u32(&fml, 1); /* 1 chunk part */
    put_u32(&fml, 28);
    put_u32(&fml, 0x11111111u); put_u32(&fml, 0x22222222u); put_u32(&fml, 0x33333333u); put_u32(&fml, 0x44444444u);
    put_u32(&fml, 0); put_u32(&fml, (uint32_t)plen);
    put_u32(&mbody, (uint32_t)(fml.len + 4)); pc5_buf_put(&mbody, fml.data, fml.len);

    /* Manifest header (41 bytes) */
    uint8_t msha[20];
    pc5_epic_sha1(mbody.data, mbody.len, msha);
    put_u32(&mock.manifest, 0x44BEC00Cu);
    put_u32(&mock.manifest, 41);
    put_u32(&mock.manifest, (uint32_t)mbody.len);
    put_u32(&mock.manifest, (uint32_t)mbody.len);
    pc5_buf_put(&mock.manifest, msha, 20);
    put_u8(&mock.manifest, 0);
    put_u32(&mock.manifest, 18);
    pc5_buf_put(&mock.manifest, mbody.data, mbody.len);
    pc5_buf_free(&meta); pc5_buf_free(&cdl); pc5_buf_free(&fml); pc5_buf_free(&mbody);

    snprintf(mock.expected_chunk_url, sizeof(mock.expected_chunk_url),
             "https://cdn.example/builds/ChunksV4/07/0123456789ABCDEF_11111111222222223333333344444444.chunk");

    /* Direct manifest parse + chunk decode checks */
    Pc5EpicManifest parsed;
    CHECK(!pc5_epic_manifest_parse(mock.manifest.data, mock.manifest.len, &parsed, err, sizeof(err)) &&
          parsed.chunk_count == 1 && parsed.file_count == 1 && !strcmp(parsed.files[0].path, "Bin/Game.exe") &&
          parsed.total_install == plen, "Epic binary manifest parsed cleanly: %s", err);
    uint8_t dec[64];
    CHECK(pc5_epic_chunk_decode(mock.chunk.data, mock.chunk.len, dec, sizeof(dec)) == (long)plen &&
          !memcmp(dec, payload, plen), "Epic chunk decoded cleanly");
    pc5_epic_manifest_free(&parsed);

    /* End-to-end sign-in, library load, cache, download & SHA-1 verification */
    path(root, sizeof(root), "%s/epic-root", work);
    path(inst, sizeof(inst), "%s/epic-install", work);
    pc5_mkdirs(root); pc5_mkdirs(inst);
    Pc5EpicHttp http = { &mock, mock_epic_get, mock_epic_post, mock_epic_download };
    pc5_epic_init(root, &http);
    CHECK(!pc5_epic_signed_in(name, sizeof(name)), "Epic starts signed out");
    CHECK(!pc5_epic_sign_in("goodcode1234567890", err, sizeof(err)) && pc5_epic_signed_in(name, sizeof(name)) &&
          !strcmp(name, "EpicTester"), "Epic sign-in works: %s", err);

    Pc5EpicLibrary lib = { 0 };
    CHECK(!pc5_epic_library_load(&lib, 1, NULL, NULL, err, sizeof(err)) && lib.count == 1 &&
          !strcmp(lib.games[0].title, "Sample Epic Game"), "Epic library loaded & UE filtered: %s", err);

    Pc5EpicJob *job = pc5_epic_install_begin(&lib.games[0], inst, err, sizeof(err));
    CHECK(job != NULL, "Epic download job started: %s", err);
    if (job) {
        Pc5EpicStatus st = { 0 };
        for (int tries = 0; tries < 200; tries++) {
            pc5_epic_status(job, &st);
            if (st.phase >= PC5_EPIC_DONE) break;
            struct timespec ts = { 0, 10 * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }
        CHECK(st.phase == PC5_EPIC_DONE && st.files_done == 1 && st.done == plen,
              "Epic download completed & SHA-1 verified (phase=%d err=%s)", st.phase, st.error);
        pc5_epic_end(job);
        char out_file[PC5_PATH];
        path(out_file, sizeof(out_file), "%s/Sample Epic Game/Bin/Game.exe", inst);
        CHECK(file_holds_text(out_file, "Hello Epic PS5!"), "Epic downloaded file matches payload");
    }

    /* #1089: a file over 256 MB (Rocket League's and Trackmania's big files) passes Epic's SHA-1
     * check; it "failed" every time when the check read the whole file into memory with a 256 MB
     * cap. A file that doesn't match is named; run again, the big file already there is checked
     * a piece at a time and kept, not downloaded again. */
    {
        enum { MIB = 1u << 20, BIG_PARTS = 257 };
        uint8_t *window = pc5_alloc(MIB);
        for (uint32_t i = 0; i < MIB; i++) window[i] = (uint8_t)(i * 7 + (i >> 11));
        uint8_t chunk_sha[20], sha[2][20];
        pc5_epic_sha1(window, MIB, chunk_sha);
        mbedtls_sha1_context ctx;
        mbedtls_sha1_init(&ctx);
        mbedtls_sha1_starts(&ctx);
        for (int i = 0; i < BIG_PARTS; i++) mbedtls_sha1_update(&ctx, window, MIB);
        mbedtls_sha1_finish(&ctx, sha[0]);
        mbedtls_sha1_free(&ctx);
        pc5_epic_sha1(window, MIB, sha[1]);   /* each part is the chunk's whole MiB */
        uint8_t wrong[2][20];
        memcpy(wrong[0], sha[0], 20);
        memcpy(wrong[1], sha[1], 20);
        wrong[1][0] ^= 0xff;

        mock.chunk.len = 0;
        put_u32(&mock.chunk, 0xB1FE3AA2u);
        put_u32(&mock.chunk, 2);
        put_u32(&mock.chunk, 41);
        put_u32(&mock.chunk, MIB);
        put_u32(&mock.chunk, 0x11111111u); put_u32(&mock.chunk, 0x22222222u);
        put_u32(&mock.chunk, 0x33333333u); put_u32(&mock.chunk, 0x44444444u);
        put_u64(&mock.chunk, 0x0123456789ABCDEFULL);
        put_u8(&mock.chunk, 0);
        pc5_buf_put(&mock.chunk, window, MIB);

        static const char *const names[2] = { "Big/Pack.pak", "Bin/Small.dll" };
        const uint32_t parts_big[2] = { BIG_PARTS, 1 };
        /* the big file whole, then a small one whose SHA-1 doesn't match */
        epic_manifest(&mock.manifest, MIB, mock.chunk.len, chunk_sha, 2, names, (const uint8_t (*)[20])wrong, parts_big, MIB);
        Pc5EpicStatus st = epic_run(&lib.games[0], inst);
        char big[PC5_PATH];
        path(big, sizeof(big), "%s/Sample Epic Game/Big/Pack.pak", inst);
        struct stat bst;
        CHECK(st.phase == PC5_EPIC_FAILED && !strcmp(st.error, "Bin/Small.dll failed Epic's SHA-1 check.") &&
                  st.files_done == 1,
              "a 257 MB file passes Epic's SHA-1 check, a wrong one is named: phase=%d files=%u '%s'", st.phase, st.files_done,
              st.error);
        CHECK(!stat(big, &bst) && (uint64_t)bst.st_size == (uint64_t)BIG_PARTS * MIB, "the big file is whole: %lld",
              (long long)bst.st_size);
        /* the small file's SHA-1 right: the big one is checked on the disk and kept */
        epic_manifest(&mock.manifest, MIB, mock.chunk.len, chunk_sha, 2, names, (const uint8_t (*)[20])sha, parts_big, MIB);
        struct timespec before = bst.st_mtim;
        st = epic_run(&lib.games[0], inst);
        CHECK(st.phase == PC5_EPIC_DONE && st.files_done == 2 && st.done == (uint64_t)(BIG_PARTS + 1) * MIB,
              "run again: done, phase=%d files=%u done=%llu '%s'", st.phase, st.files_done, (unsigned long long)st.done, st.error);
        CHECK(!stat(big, &bst) && bst.st_mtim.tv_sec == before.tv_sec && bst.st_mtim.tv_nsec == before.tv_nsec,
              "the big file already there was kept, not written again");
        unlink(big);
        pc5_free(window);
    }

    /* #1089: Epic's chunks come several at once (1 MB/s on Epic against 12 MB/s on Steam), out of
     * order, and each file is still written in order with the right SHA-1; a chunk used again
     * later is fetched again; an empty file is made. Then: a chunk failing once, one that only the
     * second CDN has, one that comes corrupted, a run again keeping the files there, and Cancel. */
    {
        enum { WIN = 64u << 10, NCHUNKS = 20 };
        Pc5Buf bodies[NCHUNKS];
        memset(bodies, 0, sizeof(bodies));
        for (uint32_t i = 0; i < NCHUNKS; i++) epic_chunk_body(&bodies[i], i, WIN);
        EpicPart one[10], two[1] = { { 10, 0, WIN / 2 } }, three[11];
        for (uint32_t i = 0; i < 10; i++) one[i] = (EpicPart){ i, 0, WIN };
        three[0] = (EpicPart){ 10, WIN / 2, WIN / 2 };
        for (uint32_t i = 0; i < 8; i++) three[1 + i] = (EpicPart){ 11 + i, 0, WIN };
        three[9] = (EpicPart){ 0, 100, 1000 };
        three[10] = (EpicPart){ 19, 0, WIN };
        static const char *const multi_names[4] = { "A/one.bin", "A/empty.txt", "B/two.bin", "B/three.bin" };
        const EpicPart *const multi_parts[4] = { one, NULL, two, three };
        const uint32_t multi_counts[4] = { 10, 0, 1, 11 };
        size_t sizes[4];
        uint8_t *want[4], shas[4][20];
        uint64_t all = 0;
        for (int i = 0; i < 4; i++) {
            want[i] = epic_file_bytes(multi_parts[i], multi_counts[i], &sizes[i], shas[i]);
            all += sizes[i];
        }
        char files[4][PC5_PATH];
        for (int i = 0; i < 4; i++) path(files[i], sizeof(files[i]), "%s/Sample Epic Game/%s", inst, multi_names[i]);
        epic_manifest_multi(&mock.manifest, NCHUNKS, WIN, bodies, 4, multi_names, multi_parts, multi_counts);
        pthread_mutex_init(&mock.lock, NULL);
        mock.bodies = bodies;
        mock.body_count = NCHUNKS;
        pc5_epic_retry_ms = 1;

        epic_mock_reset(&mock);
        mock.stagger = 1;
        Pc5EpicStatus st = epic_run(&lib.games[0], inst);
        int inversions = 0, requests = 0;
        for (int i = 1; i < mock.finished; i++) inversions += mock.order[i] < mock.order[i - 1];
        for (int i = 0; i < NCHUNKS; i++) requests += mock.requests[i];
        CHECK(st.phase == PC5_EPIC_DONE && st.files_done == 4 && st.done == all,
              "Epic chunks several at once: phase=%d files=%u done=%llu '%s'", st.phase, st.files_done,
              (unsigned long long)st.done, st.error);
        CHECK(mock.max_in_flight > 1 && mock.max_in_flight <= 8 && inversions > 0,
              "the chunks were fetched at once (%d at most) and came out of order (%d)", mock.max_in_flight, inversions);
        CHECK(requests == 21 && mock.requests[0] == 2, "each chunk fetched once, the one used again later twice: %d, %d",
              requests, mock.requests[0]);
        int same = 1;
        for (int i = 0; i < 4; i++) same &= epic_file_is(files[i], want[i], sizes[i]);
        CHECK(same, "the files written from chunks out of order are whole and in order");

        /* a run again: the files there are kept, a missing one fetched */
        struct stat kept_before, kept_after;
        stat(files[0], &kept_before);
        unlink(files[3]);
        epic_mock_reset(&mock);
        st = epic_run(&lib.games[0], inst);
        requests = 0;
        for (int i = 0; i < NCHUNKS; i++) requests += mock.requests[i];
        CHECK(st.phase == PC5_EPIC_DONE && st.files_done == 4 && st.done == all && epic_file_is(files[3], want[3], sizes[3]),
              "run again: done, phase=%d files=%u '%s'", st.phase, st.files_done, st.error);
        CHECK(requests == 11 && !stat(files[0], &kept_after) && kept_after.st_mtim.tv_nsec == kept_before.st_mtim.tv_nsec &&
                  kept_after.st_mtim.tv_sec == kept_before.st_mtim.tv_sec,
              "only the missing file's chunks were fetched (%d), the others kept", requests);

        /* a chunk failing once, then served */
        for (int i = 0; i < 4; i++) unlink(files[i]);
        epic_mock_reset(&mock);
        mock.fail_once = 5;
        st = epic_run(&lib.games[0], inst);
        CHECK(st.phase == PC5_EPIC_DONE && mock.requests[5] == 2 && epic_file_is(files[0], want[0], sizes[0]),
              "a chunk failing once is asked again: phase=%d asked=%d '%s'", st.phase, mock.requests[5], st.error);

        /* a chunk the first CDN doesn't have comes from the second */
        for (int i = 0; i < 4; i++) unlink(files[i]);
        epic_mock_reset(&mock);
        mock.second_cdn = 1;
        mock.dead_on_first = 12;
        st = epic_run(&lib.games[0], inst);
        CHECK(st.phase == PC5_EPIC_DONE && epic_file_is(files[3], want[3], sizes[3]),
              "a chunk missing on one CDN comes from the next: phase=%d '%s'", st.phase, st.error);

        /* a chunk corrupted once is fetched again; always corrupted, the download says so */
        for (int i = 0; i < 4; i++) unlink(files[i]);
        epic_mock_reset(&mock);
        mock.corrupt = 3;
        mock.corrupt_times = 1;
        st = epic_run(&lib.games[0], inst);
        CHECK(st.phase == PC5_EPIC_DONE && mock.requests[3] == 2 && epic_file_is(files[0], want[0], sizes[0]),
              "a corrupted chunk (its SHA-1) is fetched again: phase=%d asked=%d '%s'", st.phase, mock.requests[3], st.error);
        unlink(files[0]);
        epic_mock_reset(&mock);
        mock.corrupt = 3;
        mock.corrupt_times = 100;
        st = epic_run(&lib.games[0], inst);
        CHECK(st.phase == PC5_EPIC_FAILED && !strcmp(st.error, "A downloaded Epic chunk was corrupted.") && mock.requests[3] == 5,
              "a chunk corrupted every time fails the download: phase=%d asked=%d '%s'", st.phase, mock.requests[3], st.error);
        epic_mock_reset(&mock);
        mock.dead_on_first = 3;
        st = epic_run(&lib.games[0], inst);
        CHECK(st.phase == PC5_EPIC_FAILED && !strcmp(st.error, "Couldn't download a game chunk from Epic."),
              "a chunk no CDN has fails the download: phase=%d '%s'", st.phase, st.error);

        for (int i = 0; i < NCHUNKS; i++) pc5_buf_free(&bodies[i]);
        for (int i = 0; i < 4; i++) pc5_free(want[i]);

        /* Speed: 8 chunks of 512 KiB from a CDN giving each connection 1 MB/s, one at a time (as
         * before) and several at once; then Cancel in the middle. */
        enum { BIG = 512u << 10, NBIG = 8 };
        Pc5Buf big_bodies[NBIG];
        memset(big_bodies, 0, sizeof(big_bodies));
        for (uint32_t i = 0; i < NBIG; i++) epic_chunk_body(&big_bodies[i], i, BIG);
        EpicPart big_parts[NBIG];
        for (uint32_t i = 0; i < NBIG; i++) big_parts[i] = (EpicPart){ i, 0, BIG };
        static const char *const big_names[1] = { "Paks/Big.pak" };
        const EpicPart *const big_list[1] = { big_parts };
        const uint32_t big_count[1] = { NBIG };
        size_t big_size;
        uint8_t big_sha[20];
        uint8_t *big_want = epic_file_bytes(big_parts, NBIG, &big_size, big_sha);
        char big_file[PC5_PATH];
        path(big_file, sizeof(big_file), "%s/Sample Epic Game/Paks/Big.pak", inst);
        epic_manifest_multi(&mock.manifest, NBIG, BIG, big_bodies, 1, big_names, big_list, big_count);
        mock.bodies = big_bodies;
        mock.body_count = NBIG;
        double took[2];
        for (int run = 0; run < 2; run++) {
            unlink(big_file);
            epic_mock_reset(&mock);
            mock.pace = 1000000;
            pc5_epic_fetchers = run ? 8 : 1;
            double t0 = epic_seconds();
            st = epic_run(&lib.games[0], inst);
            took[run] = epic_seconds() - t0;
            CHECK(st.phase == PC5_EPIC_DONE && epic_file_is(big_file, big_want, big_size),
                  "the paced download is whole (%d at once): phase=%d '%s'", run ? 8 : 1, st.phase, st.error);
        }
        pc5_epic_fetchers = 8;
        printf("Epic speed, 4 MiB at 1 MB/s a connection: one chunk at a time %.2f s (%.2f MB/s), 8 at once %.2f s (%.2f MB/s)\n",
               took[0], big_size / took[0] / 1e6, took[1], big_size / took[1] / 1e6);
        CHECK(took[1] * 3 < took[0], "8 chunks at once are at least 3 times as fast: %.2f s against %.2f s", took[1], took[0]);

        unlink(big_file);
        epic_mock_reset(&mock);
        mock.pace = 1000000;
        char cerr[PC5_ERROR] = "";
        Pc5EpicJob *cjob = pc5_epic_install_begin(&lib.games[0], inst, cerr, sizeof(cerr));
        Pc5EpicStatus cst = { 0 };
        int fetching = 0;
        for (int tries = 0; cjob && tries < 300 && !fetching; tries++) {
            struct timespec ts = { 0, 10 * 1000 * 1000 };
            nanosleep(&ts, NULL);
            pthread_mutex_lock(&mock.lock);
            fetching = mock.in_flight > 0;
            pthread_mutex_unlock(&mock.lock);
        }
        double t0 = epic_seconds();
        pc5_epic_cancel(cjob);
        for (int tries = 0; cjob && tries < 500; tries++) {
            pc5_epic_status(cjob, &cst);
            if (cst.phase >= PC5_EPIC_DONE) break;
            struct timespec ts = { 0, 10 * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }
        pc5_epic_end(cjob);
        double stopped = epic_seconds() - t0;
        CHECK(fetching && cst.phase == PC5_EPIC_CANCELLED && !strcmp(cst.error, "Cancelled.") && stopped < 1.0,
              "Cancel in the middle stops the fetchers: phase=%d '%s' in %.2f s", cst.phase, cst.error, stopped);
        unlink(big_file);
        for (int i = 0; i < NBIG; i++) pc5_buf_free(&big_bodies[i]);
        pc5_free(big_want);
        mock.bodies = NULL;
        mock.body_count = 0;
        pc5_epic_retry_ms = 1000;
        pthread_mutex_destroy(&mock.lock);
    }

    pc5_epic_library_free(&lib);
    pc5_epic_sign_out();
    CHECK(!pc5_epic_signed_in(NULL, 0), "Epic sign-out clears session");
    pc5_buf_free(&mock.manifest);
    pc5_buf_free(&mock.chunk);
}


/* The last needle in hay, or NULL. */
static const char *strrstr_last(const char *hay, const char *needle)
{
    const char *last = NULL;
    for (const char *p = strstr(hay, needle); p; p = strstr(p + 1, needle)) last = p;
    return last;
}

/* PC5's GitHub side (pc5_play.h): what a log may say in public, the logging a wanted log may run
 * with, the game's key as the results server makes it, the account's token, a detailed run, the
 * player's issues and their news, one Report a game a day, what Report does, and its issue. */
static void test_github_side(void)
{
    char root_dir[PC5_PATH], out[400], key[96];
    Pc5Buf clean = { 0 };
    path(root_dir, sizeof(root_dir), "%s/github-side", work);
    pc5_mkdirs(root_dir);

    /* A cut log's first errors (#1142): err: lines once each, not the ones every session has. */
    {
        const char *start = "REC seq=1 t=1.0 WINE 0024:err:environ:run_wineboot failed to start wineboot c00000bb\n"
                            "REC seq=2 t=1.1 PW_WINE64 faults=3 images=9\n"
                            "REC seq=3 t=1.2 WINE 0024:err:module:import_dll Library MSVCP140.dll not found\n"
                            "REC seq=4 t=1.3 WINE 0024:err:module:import_dll Library MSVCP140.dll not found\n"
                            "REC seq=5 t=1.4 WINE 0024:err:module:loader_init Importing dlls for game.exe failed\n";
        char first[600];
        size_t n = pc5_play_first_errors(start, strlen(start), first, sizeof(first));
        CHECK(n && strstr(first, "MSVCP140.dll not found") && strstr(first, "Importing dlls"), "first errors kept");
        CHECK(!strstr(first, "run_wineboot") && !strstr(first, "faults=3"), "everyday lines left out");
        CHECK(strstr(first, "MSVCP140.dll not found") == strrstr_last(first, "MSVCP140.dll not found"), "once each");
        CHECK(strstr(first, "# PC5: the end of the log\n") && n == strlen(first), "the end marked");
        CHECK(!pc5_play_first_errors("REC seq=1 t=1 PW_WINE64 alive\n", 30, first, sizeof(first)) && !first[0], "none");
        CHECK(!pc5_play_first_errors(start, strlen(start), first, 20), "no room");
    }
    /* A crash mid-session (#1149): the console's memory running out, the last first-chance access
     * violations (not every one), and the lines before the game's crash reporter started; early
     * err: lines don't take all the room. */
    {
        Pc5Buf log = { 0 };
        char first[PC5_FIRST_ERRORS_BYTES];
        int seq = 1;
        for (int i = 0; i < 40; i++)
            pc5_buf_printf(&log, "REC seq=%d t=1.%d WINE 0024:err:module:early problem number %d\n", seq++, i, i);
        for (int i = 0; i < 50; i++)
            pc5_buf_printf(&log, "REC seq=%d t=2.%d WINE wine: first-chance access violation 1: write of %08x handled\n", seq++, i, i);
        pc5_buf_printf(&log, "REC seq=%d t=3.0 WINE 00d0:fixme:vkd3d:stub just before\n", seq++);
        pc5_buf_printf(&log, "REC seq=%d t=3.1 STDOUT [ScePthread/System] Internal Memory is running out.\n", seq++);
        pc5_buf_printf(&log, "REC seq=%d t=3.2 WINE wine: first-chance access violation 2: read of 0 at game.dll+0x1b1d3e2\n", seq++);
        pc5_buf_printf(&log, "REC seq=%d t=3.3 WINE 00d8:trace:process:CreateProcessInternalW app L\"crash_reporter.exe\" cmdline "
                             "L\"crash_reporter.exe AAAA\"\n", seq++);
        pc5_buf_printf(&log, "REC seq=%d t=4.0 PW_WINE64 alive\n", seq++);
        size_t n = log.data ? pc5_play_first_errors((const char *)log.data, log.len, first, sizeof(first)) : 0;
        CHECK(n && strstr(first, "early problem number 0\n") && !strstr(first, "early problem number 30\n"),
              "early errors, not all of them");
        CHECK(strstr(first, "Internal Memory is running out") && strstr(first, "game.dll+0x1b1d3e2"), "the memory and the last fault");
        CHECK(!strstr(first, "write of 00000000 handled") && strstr(first, "write of 00000031 handled") &&
              !strstr(first, "write of 0000002d handled"), "only the last few faults");
        CHECK(strstr(first, "just before") && strstr(first, "crash_reporter.exe AAAA") &&
              strstr(first, "just before") < strstr(first, "crash_reporter.exe AAAA"), "the crash reporter and the line before it");
        CHECK(!strstr(first, "alive"), "no other line");
        pc5_buf_free(&log);
    }

    /* scrub(): the Action's rules */
    {
        const char *log = "connect 8.8.8.8 and 192.168.1.20 and 10.0.0.1\nmac 00:1a:2b:3c:4d:5e\n"
                          "v6 2606:4700:4700::1111 and ::1\nsteam 76561198012345678\nmail me@example.com\n"
                          "AccountName=billy PersonaName: Billy B\nC:\\Users\\billy\\AppData and C:\\users\\steamuser\\x\n"
                          "console 0123456789abcdef0123456789abcdef\n";
        CHECK(!pc5_scrub_public(log, strlen(log), "0123456789abcdef0123456789abcdef", &clean) && clean.data, "scrubbed");
        const char *s = clean.data ? (const char *)clean.data : "";
        CHECK(!strstr(s, "8.8.8.8") && strstr(s, "192.168.1.20") && strstr(s, "10.0.0.1"), "public IPv4 only: %s", s);
        CHECK(!strstr(s, "00:1a:2b:3c:4d:5e") && strstr(s, "<mac>"), "MAC: %s", s);
        CHECK(!strstr(s, "2606:4700") && strstr(s, "::1"), "IPv6: %s", s);
        CHECK(!strstr(s, "76561198012345678") && strstr(s, "<steam id>"), "SteamID: %s", s);
        CHECK(!strstr(s, "me@example.com") && strstr(s, "<e-mail>"), "e-mail: %s", s);
        CHECK(!strstr(s, "billy") && !strstr(s, "Billy B") && strstr(s, "<name>"), "names: %s", s);
        CHECK(strstr(s, "steamuser") && strstr(s, "<user>"), "Windows users: %s", s);
        CHECK(!strstr(s, "0123456789abcdef0123456789abcdef") && strstr(s, "<console>"), "the console: %s", s);
        pc5_buf_free(&clean);
    }
    /* DEBUG_CHANNELS: light channels only */
    CHECK(pc5_debug_valid("") && pc5_debug_valid("+seh,+tid,+loaddll") && pc5_debug_valid("err+all,warn+all,fixme-all") &&
          pc5_debug_valid("+d3d11,+dxgi,-steam"), "allowed");
    CHECK(!pc5_debug_valid("+all") && !pc5_debug_valid("+relay") && !pc5_debug_valid("trace+all") &&
          !pc5_debug_valid("fixme+all") && !pc5_debug_valid("+seh,,+tid") && !pc5_debug_valid("seh") &&
          !pc5_debug_valid("+seh;rm") && !pc5_debug_valid(NULL), "refused");
    {
        char longer[260] = "";
        for (int i = 0; i < 40; i++) strcat(longer, "+seh,");
        CHECK(!pc5_debug_valid(longer), "200 characters at most");
    }
    /* the server's gameKey */
    pc5_game_key(220, 0, "x.exe", "X", "x", key, sizeof(key));
    CHECK(!strcmp(key, "steam-220"), "steam: %s", key);
    pc5_game_key(0, 1207658924ull, "x.exe", "X", "x", key, sizeof(key));
    CHECK(!strcmp(key, "gog-1207658924"), "gog: %s", key);
    pc5_game_key(0, 0, "DiRT3_Game.EXE", "DiRT 3 Complete", "dirt3", key, sizeof(key));
    CHECK(!strcmp(key, "exe-dirt3-game-exe-dirt-3-complete") || !strcmp(key, "exe-dirt3-game-dirt-3-complete"), "exe: %s", key);
    pc5_game_key(0, 0, "", "", "my-game", key, sizeof(key));
    CHECK(!strcmp(key, "pc5-my-game"), "pc5: %s", key);
    pc5_game_key(0, 0, "a-very-long-program-name-that-goes-on-and-on.exe", "and a product name as long as that", "z", key,
                 sizeof(key));
    CHECK(strlen(key) <= 4 + 58 && key[strlen(key) - 1] != '-', "58 at most: %s", key);
    /* GitHub's device flow answers */
    {
        const char *form = "device_code=abc%2Fdef&user_code=WDJB-MJHT&interval=5&verification_uri=https%3A%2F%2Fgithub.com%2Flogin%2Fdevice";
        char value[64];
        CHECK(!pc5_form_value(form, strlen(form), "user_code", value, sizeof(value)) && !strcmp(value, "WDJB-MJHT"), "user code");
        CHECK(!pc5_form_value(form, strlen(form), "device_code", value, sizeof(value)) && !strcmp(value, "abc/def"), "decoded: %s", value);
        CHECK(pc5_form_value(form, strlen(form), "code", value, sizeof(value)) == -1, "a whole key only");
    }
    /* the token: the console only */
    {
        Pc5GithubToken token = { 0 }, back;
        CHECK(!pc5_github_linked(root_dir) && pc5_github_token_load(root_dir, &back) == -1, "not linked");
        pc5_copy(token.access, sizeof(token.access), "ghu_abc");
        pc5_copy(token.refresh, sizeof(token.refresh), "ghr_def");
        token.expires = 1800000000;
        CHECK(!pc5_github_token_save(root_dir, &token) && !pc5_play_account_set(root_dir, "octo-cat") && pc5_github_linked(root_dir),
              "linked");
        CHECK(!pc5_github_token_load(root_dir, &back) && !strcmp(back.access, "ghu_abc") && !strcmp(back.refresh, "ghr_def") &&
              back.expires == 1800000000, "read back");
        pc5_github_forget(root_dir);
        pc5_play_account(root_dir, out, sizeof(out));
        CHECK(!pc5_github_linked(root_dir) && !out[0], "unlinked: token and name gone");
    }
    /* the linked account on the results server: its name's hash only, told once a day */
    {
        char hash[65], body[200];
        int64_t at = 1800000000;
        CHECK(!pc5_github_login_hash("Octo-Cat", hash) &&
                  !strcmp(hash, "3f933810bd3fee96fc529897306d9007545645440f183e33730d8bf18b92e1f7"),
              "the lower-case name's SHA-256: %s", hash);
        CHECK(pc5_github_login_hash("", hash) == -1 && !hash[0], "no name, no hash");
        pc5_github_login_hash("octo-cat", hash);
        CHECK(!pc5_github_linked_body(root_dir, play_random, "ghu_abcdefghijklmnopqrstuvwxyz0123456789", body, sizeof(body)) &&
                  strstr(body, "\"token\":\"ghu_abcdefghijklmnopqrstuvwxyz0123456789\"") && !strstr(body, "octo") &&
                  !strstr(body, "account") && !strncmp(body, "{\"console\":\"", 12),
              "the console and the token, for the server to check with GitHub: %s", body);
        CHECK(pc5_github_linked_body(root_dir, play_random, hash, body, sizeof(body)) == 0, "any token-shaped text");
        CHECK(pc5_github_linked_body(root_dir, play_random, "octo-cat", body, sizeof(body)) == -1 &&
                  pc5_github_linked_body(root_dir, play_random, "ghu_abc\",\"account\":\"x0000000000000", body, sizeof(body)) == -1 &&
                  pc5_github_linked_body(root_dir, play_random, NULL, body, sizeof(body)) == -1,
              "nothing that isn't a token goes in it");
        pc5_github_linked_clear(root_dir);
        CHECK(!pc5_github_linked_told(root_dir) && pc5_github_linked_due(root_dir, at, hash), "nothing told yet");
        CHECK(!pc5_github_linked_mark(root_dir, at, hash) && pc5_github_linked_told(root_dir), "told");
        CHECK(!pc5_github_linked_due(root_dir, at + 3600, hash), "not again the same day");
        CHECK(pc5_github_linked_due(root_dir, at + 86400, hash), "again a day later");
        CHECK(pc5_github_linked_due(root_dir, at + 60, "0000000000000000000000000000000000000000000000000000000000000000"),
              "again for another account");
        pc5_github_linked_clear(root_dir);
        CHECK(!pc5_github_linked_told(root_dir), "taken back");
    }
    /* a detailed run: once, and only light logging */
    {
        char debug[256], dir[PC5_PATH];
        int issue = 0;
        path(dir, sizeof(dir), "%s/prefixes/dirt3", root_dir);
        pc5_mkdirs(dir);
        CHECK(pc5_detailed_set(root_dir, "dirt3", 812, "+relay") == -1 && !pc5_detailed_waiting(root_dir, "dirt3"), "not heavy logging");
        CHECK(pc5_detailed_set(root_dir, "../x", 812, "+seh") == -1, "not another folder");
        CHECK(!pc5_detailed_set(root_dir, "dirt3", 812, "+seh,+tid") && pc5_detailed_waiting(root_dir, "dirt3"), "waiting");
        CHECK(!pc5_detailed_peek(root_dir, "dirt3", debug, sizeof(debug), &issue) && issue == 812 && !strcmp(debug, "+seh,+tid") &&
              pc5_detailed_waiting(root_dir, "dirt3"), "peeked, still there");
        CHECK(!pc5_detailed_take(root_dir, "dirt3", debug, sizeof(debug), &issue) && issue == 812 &&
              !pc5_detailed_waiting(root_dir, "dirt3") && pc5_detailed_take(root_dir, "dirt3", debug, sizeof(debug), &issue) == -1,
              "taken once");
        CHECK(!pc5_detailed_set(root_dir, "dirt3", 9, "") && !pc5_detailed_take(root_dir, "dirt3", debug, sizeof(debug), &issue) &&
              issue == 9 && !debug[0], "the default logging");
        /* changed by hand to something heavy: nothing runs, and it's gone */
        path(dir, sizeof(dir), "%s/prefixes/dirt3/pc5/detailed.txt", root_dir);
        write_text(dir, "5 +relay,+snoop\n");
        CHECK(pc5_detailed_take(root_dir, "dirt3", debug, sizeof(debug), &issue) == -1 && !pc5_is_file(dir), "refused and gone");
    }
    /* the player's issues */
    {
        Pc5MyIssue one = { 0 }, two = { 0 }, list[PC5_MY_ISSUES];
        one.number = 812, one.opened = 1, one.open = 1, one.comments = 2;
        pc5_copy(one.key, sizeof(one.key), "steam-220|abc");
        pc5_copy(one.title, sizeof(one.title), "Half-Life 2 crashes");
        two.number = 900, two.open = 1;
        pc5_copy(two.key, sizeof(two.key), "gog-1");
        pc5_copy(two.title, sizeof(two.title), "Gothic\tII");
        CHECK(pc5_my_issues_load(root_dir, list, PC5_MY_ISSUES) == 0, "none yet");
        CHECK(!pc5_my_issues_add(root_dir, &one) && !pc5_my_issues_add(root_dir, &two) &&
              pc5_my_issues_load(root_dir, list, PC5_MY_ISSUES) == 2, "two kept");
        CHECK(list[0].number == 812 && list[0].opened && list[0].comments == 2 && !strcmp(list[0].title, "Half-Life 2 crashes") &&
              list[1].number == 900 && !list[1].opened && !strchr(list[1].title, '\t'), "read back: %s", list[1].title);
        one.fix_ready = 1;
        CHECK(!pc5_my_issues_add(root_dir, &one) && pc5_my_issues_load(root_dir, list, PC5_MY_ISSUES) == 2 && list[0].fix_ready,
              "updated in place");
        CHECK(pc5_my_issues_has_key(root_dir, "steam-220|abc") && !pc5_my_issues_has_key(root_dir, "steam-220|abd"), "by key");
        for (int i = 0; i < PC5_MY_ISSUES + 5; i++) {
            Pc5MyIssue more = { 0 };
            more.number = 2000 + i;
            snprintf(more.key, sizeof(more.key), "pc5-%d", i);
            pc5_my_issues_add(root_dir, &more);
        }
        CHECK(pc5_my_issues_load(root_dir, list, PC5_MY_ISSUES) == PC5_MY_ISSUES &&
              list[PC5_MY_ISSUES - 1].number == 2000 + PC5_MY_ISSUES + 4, "the newest %d", PC5_MY_ISSUES);
        /* news, in words */
        Pc5MyIssue was = one, now = one;
        now.fix_ready = 0;
        was.fix_ready = 0;
        pc5_issue_news(&was, &now, 0, 0, 0, out, sizeof(out));
        CHECK(!out[0], "nothing new");
        now.fix_ready = 1;
        pc5_issue_news(&was, &now, 0, 0, 0, out, sizeof(out));
        CHECK(strstr(out, "fix") && strstr(out, "#812") && strstr(out, "update PC5"), "a fix ready: %s", out);
        now.open = 0, now.fixed = 1;
        pc5_issue_news(&was, &now, 1, 0, 0, out, sizeof(out));
        CHECK(strstr(out, "closed as fixed"), "fixed: %s", out);
        now = was;
        pc5_issue_news(&was, &now, 1, 1, 0, out, sizeof(out));
        CHECK(strstr(out, "log"), "a log asked for: %s", out);
        pc5_issue_news(&was, &now, 1, 0, 0, out, sizeof(out));
        CHECK(strstr(out, "reply"), "a reply: %s", out);
        pc5_issue_news(&was, &now, 0, 0, 1, out, sizeof(out));
        CHECK(strstr(out, "enough"), "not enough: %s", out);
        /* asked to test the fix in a PC5: said once, with the version */
        pc5_copy(now.fix_version, sizeof(now.fix_version), "2.7.2");
        now.fix_ready = was.fix_ready = 1;
        pc5_issue_news(&was, &now, 0, 0, 0, out, sizeof(out));
        CHECK(strstr(out, "PC5 2.7.2") && strstr(out, "test"), "test the fix: %s", out);
        was = now;
        pc5_issue_news(&was, &now, 0, 0, 0, out, sizeof(out));
        CHECK(!out[0], "said once: %s", out);
        /* how it stands, in words */
        Pc5MyIssue state = one;
        state.open = 1, state.fix_ready = 0, state.fix_version[0] = 0;
        pc5_my_issue_state(&state, out, sizeof(out));
        CHECK(!strcmp(out, "Being looked at"), "open: %s", out);
        state.fix_ready = 1;
        pc5_my_issue_state(&state, out, sizeof(out));
        CHECK(!strcmp(out, "Fix out \xe2\x80\x94 please test"), "fix ready: %s", out);
        pc5_copy(state.fix_version, sizeof(state.fix_version), "2.7.2");
        pc5_my_issue_state(&state, out, sizeof(out));
        CHECK(!strcmp(out, "Fix out in 2.7.2 \xe2\x80\x94 please test"), "fix ready, its PC5: %s", out);
        state.open = 0;
        pc5_my_issue_state(&state, out, sizeof(out));
        CHECK(!strcmp(out, "Closed"), "closed: %s", out);
        state.fixed = 1;
        pc5_my_issue_state(&state, out, sizeof(out));
        CHECK(!strcmp(out, "Fixed"), "fixed: %s", out);
        /* the version from the Action's comment, and only from its mark */
        pc5_test_fix_version("A fix for this is in PC5 2.7.2.\n\n<!-- pc5-test-fix: 2.7.2 -->", out, sizeof(out));
        CHECK(!strcmp(out, "2.7.2"), "the mark's version: %s", out);
        pc5_test_fix_version("<!-- pc5-test-fix: 2.6.3-test13 -->", out, sizeof(out));
        CHECK(!strcmp(out, "2.6.3-test13"), "a test's: %s", out);
        pc5_test_fix_version("Fixed in 2.7.2, please test", out, sizeof(out));
        CHECK(!out[0], "no mark: %s", out);
        pc5_test_fix_version("<!-- pc5-test-fix: 2.7.2\"><b> -->", out, sizeof(out));
        CHECK(!out[0], "nothing but a version: %s", out);
        /* kept with the list; a list from before it was kept reads too */
        Pc5MyIssue kept[PC5_MY_ISSUES];
        CHECK(!pc5_my_issues_save(root_dir, &state, 1) && pc5_my_issues_load(root_dir, kept, PC5_MY_ISSUES) == 1 &&
                  !strcmp(kept[0].fix_version, "2.7.2"), "the version kept");
        path(out, sizeof(out), "%s/pc5/github-issues.txt", root_dir);
        write_text(out, "812\t1\t1\t1\t0\t0\t2\tsteam-220|abc\tHalf-Life 2\n");
        CHECK(pc5_my_issues_load(root_dir, kept, PC5_MY_ISSUES) == 1 && kept[0].number == 812 && kept[0].fix_ready &&
                  !kept[0].fix_version[0] && !strcmp(kept[0].title, "Half-Life 2"), "an older list");
        /* the ones opened through PC5 that the list hasn't got: added, in the order of their numbers */
        Pc5MyIssue found[3] = { { 0 } };
        found[0].number = 812, found[1].number = 700, found[2].number = 950;
        pc5_copy(found[1].title, sizeof(found[1].title), "Older one");
        int merged = pc5_my_issues_merge(kept, 1, PC5_MY_ISSUES, found, 3);
        CHECK(merged == 3 && kept[0].number == 700 && kept[1].number == 812 && kept[1].fix_ready && kept[2].number == 950 &&
                  !strcmp(kept[0].title, "Older one"), "merged: %d", merged);
        CHECK(pc5_my_issues_merge(kept, 3, 2, found, 0) == 2 && kept[0].number == 812 && kept[1].number == 950, "the newest kept");
        /* the game and the player's last answer, kept with the list (2.7.3-test3) */
        {
            Pc5MyIssue game = one;
            Pc5MyIssue back[PC5_MY_ISSUES];
            pc5_copy(game.profile, sizeof(game.profile), "half-life-2");
            game.tested = 1798000000;
            CHECK(!pc5_my_issues_save(root_dir, &game, 1) && pc5_my_issues_load(root_dir, back, PC5_MY_ISSUES) == 1 &&
                      !strcmp(back[0].profile, "half-life-2") && back[0].tested == 1798000000 &&
                      !strcmp(back[0].key, "steam-220|abc"), "the game kept: %s", back[0].profile);
            game.profile[0] = 0, game.tested = 0;
            CHECK(!pc5_my_issues_save(root_dir, &game, 1) && pc5_my_issues_load(root_dir, back, PC5_MY_ISSUES) == 1 &&
                      !back[0].profile[0] && !back[0].tested, "none: %s", back[0].profile);
        }
        /* a log asked for: the owner's words, or the needs-log bot's mark */
        CHECK(pc5_comment_asks_log("Thanks, please send the log of that session.", 1), "the owner asks");
        CHECK(!pc5_comment_asks_log("Thanks, please send the log of that session.", 0), "someone else's words");
        CHECK(pc5_comment_asks_log("It needs one.\n<!-- pc5-needs-log -->", 0), "the bot's mark");
        CHECK(!pc5_comment_asks_log("Fixed in 2.7.3, please test.", 1), "no log in it");
        /* GitHub's time */
        CHECK(pc5_github_time("1970-01-01T00:00:00Z") == 0 && pc5_github_time("2026-12-26T01:02:03Z") == 1798246923LL &&
                  pc5_github_time("2024-02-29T12:00:00Z") == 1709208000LL && !pc5_github_time("yesterday") &&
                  !pc5_github_time("2026-12-26 01:02:03"), "times");
        /* a reply's Markdown as plain text */
        {
            static const char md[] =
                "## Thanks!\r\n\r\n"
                "Please try **these** steps:\n"
                "1. Set *Graphics mode* to `Compatibility`.\n"
                "- Turn on __Direct system calls__ (see [the wiki](https://github.com/bornaradusin/PC5/wiki/Settings)).\n"
                "  - keep direct_syscalls and 2 * 3 as they are\n"
                "> quoted &amp; kept\n\n\n\n"
                "<!-- pc5-try: cpu_cores=6 -->\n"
                "```\nwine: crash <here>\n```\n"
                "| Key | Value |\n| --- | --- |\n| a | b |\n"
                "---\n"
                "<details><summary>More</summary>\n\n![a picture](https://x/y.png) <https://example.com/a>\n</details>\n\n";
            Pc5Buf plain;
            CHECK(!pc5_markdown_plain(md, strlen(md), &plain) && plain.data, "made");
            const char *p = plain.data ? (const char *)plain.data : "";
            CHECK(!strncmp(p, "Thanks!\n\nPlease try these steps:\n1. Set Graphics mode to Compatibility.\n"
                              "\xe2\x80\xa2 Turn on Direct system calls (see the wiki (https://github.com/bornaradusin/PC5/wiki/Settings)).\n"
                              "  \xe2\x80\xa2 keep direct_syscalls and 2 * 3 as they are\n| quoted & kept\n\n    wine: crash <here>\n"
                              "Key \xc2\xb7 Value\na \xc2\xb7 b\n\nMore\n\na picture https://example.com/a", 400),
                  "plain: [%s]", p);
            CHECK(!strstr(p, "pc5-try") && !strstr(p, "**") && !strstr(p, "<details") && p[strlen(p) - 1] != '\n', "nothing left over");
            pc5_buf_free(&plain);
        }
        /* the replies on an issue, from GitHub's comments: the owner's and the bot's after the
         * player's own newest; the suggested settings only from the owner (association OWNER) */
        {
            static const char json[] =
                "[{\"user\":{\"login\":\"bornaradusin\"},\"author_association\":\"OWNER\",\"created_at\":\"2026-12-20T10:00:00Z\","
                "\"body\":\"First answer <!-- pc5-try: cpu_cores=4 -->\"},"
                "{\"user\":{\"login\":\"Player1\"},\"author_association\":\"NONE\",\"created_at\":\"2026-12-21T10:00:00Z\","
                "\"body\":\"Still fails on PC5 2.7.2. (Said from PC5.)\"},"
                "{\"user\":{\"login\":\"bornaradusin\"},\"author_association\":\"OWNER\",\"created_at\":\"2026-12-22T10:00:00Z\","
                "\"body\":\"Please **send the log** of it.\\n<!-- pc5-try: graphics_api=wine; cpu_cores=6 -->\"},"
                "{\"user\":{\"login\":\"someone\"},\"author_association\":\"NONE\",\"created_at\":\"2026-12-23T10:00:00Z\","
                "\"body\":\"<!-- pc5-try: steam_emulator=off -->\"},"
                "{\"user\":{\"login\":\"BornaRadusin\"},\"author_association\":\"NONE\",\"created_at\":\"2026-12-23T11:00:00Z\","
                "\"body\":\"<!-- pc5-try: memory=4gb -->\"},"
                "{\"user\":{\"login\":\"github-actions[bot]\"},\"author_association\":\"NONE\",\"created_at\":\"2026-12-24T10:00:00Z\","
                "\"body\":\"A fix is out. <!-- pc5-test-fix: 2.7.3 -->\"}]";
            Pc5Replies r;
            Pc5Buf text;
            CHECK(!pc5_github_replies(json, strlen(json), "player1", &r, &text) && text.data, "read");
            const char *t = text.data ? (const char *)text.data : "";
            CHECK(r.count == 2 && !r.earlier && r.log_asked && r.newest == pc5_github_time("2026-12-24T10:00:00Z") &&
                      !strcmp(r.try_text, " graphics_api=wine; cpu_cores=6 ") && !strcmp(r.fix_version, "2.7.3"),
                  "replies: %d %d %d [%s] %s", r.count, r.earlier, r.log_asked, r.try_text, r.fix_version);
            CHECK(!strcmp(t, "PC5's issue bot \xc2\xb7 2026-12-24\nA fix is out.\n\nPC5's developer \xc2\xb7 2026-12-22\nPlease send the log of it.\n") &&
                      !strstr(t, "First answer") && !strstr(t, "steam_emulator"), "newest first: [%s]", t);
            pc5_buf_free(&text);
            /* the player answered last: the owner's newest, said to be earlier */
            static const char answered[] =
                "[{\"user\":{\"login\":\"bornaradusin\"},\"author_association\":\"OWNER\",\"created_at\":\"2026-12-20T10:00:00Z\","
                "\"body\":\"Try it again\"},{\"user\":{\"login\":\"player1\"},\"author_association\":\"NONE\","
                "\"created_at\":\"2026-12-21T10:00:00Z\",\"body\":\"ok\"}]";
            CHECK(!pc5_github_replies(answered, strlen(answered), "Player1", &r, &text) && r.count == 1 && r.earlier &&
                      !r.log_asked && text.data && strstr((const char *)text.data, "Try it again"), "the newest earlier one");
            /* kept, and read back as they were */
            Pc5Replies back;
            Pc5Buf again;
            int64_t comments = 0;
            pc5_copy(r.try_text, sizeof(r.try_text), "cpu_cores=6");
            CHECK(!pc5_replies_save(root_dir, 812, 7, &r, (const char *)text.data) &&
                      !pc5_replies_load(root_dir, 812, &comments, &back, &again) && comments == 7 && back.count == 1 &&
                      back.earlier && !strcmp(back.try_text, "cpu_cores=6") && again.data &&
                      !strcmp((const char *)again.data, (const char *)text.data), "kept: %lld", (long long)comments);
            pc5_buf_free(&again);
            CHECK(pc5_replies_load(root_dir, 813, &comments, &back, &again) == -1 && comments == -1, "none kept");
            pc5_buf_free(&text);
            CHECK(pc5_github_replies("{}", 2, "p", &r, &text) == -1 && pc5_github_replies("[]", 2, "p", &r, &text) == 0 &&
                      r.count == 0, "not a list, an empty one");
            pc5_buf_free(&text);
        }
        /* the suggested settings: only the keys and values PC5 allows, all or nothing */
        {
            char lines[PC5_TRY_TEXT];
            CHECK(pc5_controls_try(" graphics_api=wine; direct_system_calls=on; cpu_cores=6 ", lines, sizeof(lines)) == 3 &&
                      !strcmp(lines, "graphics_api = wine\ndirect_system_calls = on\ncpu_cores = 6\n"), "three: [%s]", lines);
            CHECK(pc5_controls_try("Graphics_Mode = AUTO, direct_syscalls=1, read_files=no, cpu_cores=4, cpu_cores=8", lines,
                                   sizeof(lines)) == 4 &&
                      !strcmp(lines, "graphics_api = auto\ndirect_system_calls = on\nread_data_files = off\ncpu_cores = 8\n"),
                  "names, 1/0, the last one counts: [%s]", lines);
            CHECK(pc5_controls_try("cpu_cores=6; steam_online=on", lines, sizeof(lines)) == -1 && !lines[0], "a key not allowed");
            CHECK(pc5_controls_try("cpu_cores=5", lines, sizeof(lines)) == -1, "a value not allowed");
            CHECK(pc5_controls_try("graphics_api=wine\nlaunch=-x", lines, sizeof(lines)) == -1, "anything else in it");
            CHECK(pc5_controls_try("a_btn = mouse_left", lines, sizeof(lines)) == -1, "no button mapping");
            CHECK(pc5_controls_try("cpu_cores", lines, sizeof(lines)) == -1 && pc5_controls_try(" ; ", lines, sizeof(lines)) == 0,
                  "no value; nothing");
            CHECK(pc5_controls_try("video_memory=3gb; frame_rate_cap=40; resolution=1440p; aspect_ratio=stretch; speakers=6; "
                                   "steam_emulator=pc5; memory=4gb; frame_generation=mihawkgen; cpu_sharing=off; mode=dualsense",
                                   lines, sizeof(lines)) == 10, "every other key: [%s]", lines);
            Pc5Controls k;
            pc5_controls_default(&k);
            pc5_controls_try("graphics_api=wine; direct_system_calls=on; cpu_cores=6; read_data_files=on", lines, sizeof(lines));
            pc5_controls_apply_text(lines, &k);
            CHECK(k.graphics == PC5_GRAPHICS_WINE && k.direct_syscalls && k.cpu_cores == 6 && k.read_files, "applied");
        }
        /* the player's answer: version, firmware, settings, the log when there is one, and its mark */
        {
            Pc5Buf body;
            Pc5Answer a = { PC5_ANSWER_FAILS, "Half-Life 2", "2.7.3", "12.40", "64-bit; Graphics mode Auto", "line one\nline two", 17 };
            CHECK(!pc5_report_answer(&a, &body) && body.data, "fails");
            const char *b = body.data ? (const char *)body.data : "";
            CHECK(strstr(b, "Still fails on PC5 2.7.3, firmware 12.40. (Said from PC5.)\n\nPC5's settings for it: 64-bit; Graphics mode Auto") == b &&
                      strstr(b, "line two") && strstr(b, "<!-- pc5-answer: fails log=1 -->"), "fails: %s", b);
            pc5_buf_free(&body);
            a.kind = PC5_ANSWER_WORKS;
            CHECK(!pc5_report_answer(&a, &body) && strstr((const char *)body.data, "Works now on PC5 2.7.3") &&
                      !strstr((const char *)body.data, "line two") && strstr((const char *)body.data, "<!-- pc5-answer: works log=0 -->"),
                  "works: %s", (const char *)body.data);
            pc5_buf_free(&body);
            a.kind = PC5_ANSWER_FAILS, a.log = NULL, a.log_length = 0, a.firmware = NULL;
            CHECK(!pc5_report_answer(&a, &body) && strstr((const char *)body.data, "firmware -") &&
                      strstr((const char *)body.data, "No log with it") && strstr((const char *)body.data, "log=0 -->"),
                  "fails, no log: %s", (const char *)body.data);
            pc5_buf_free(&body);
            a.kind = PC5_ANSWER_LOG, a.log = "x", a.log_length = 1, a.settings = "<b>";
            CHECK(!pc5_report_answer(&a, &body) && !strncmp((const char *)body.data, "The log asked for, of Half-Life 2 on PC5", 40) &&
                      strstr((const char *)body.data, "(b)") && strstr((const char *)body.data, "<!-- pc5-answer: log log=1 -->"),
                  "the log: %s", (const char *)body.data);
            pc5_buf_free(&body);
        }
    }
    /* one Report a game a day */
    CHECK(pc5_report_day_ok(root_dir, "dirt3", 20000) && !pc5_report_day_mark(root_dir, "dirt3", 20000) &&
          !pc5_report_day_ok(root_dir, "dirt3", 20000) && pc5_report_day_ok(root_dir, "other", 20000) &&
          pc5_report_day_ok(root_dir, "dirt3", 20001), "a day each game");
    /* what Report does */
    {
        Pc5LogIssue issue = { 0 };
        CHECK(pc5_report_way(&issue, 0, 0, 0) == PC5_REPORT_NEW, "new");
        CHECK(pc5_report_way(&issue, 812, 0, 3) == PC5_REPORT_JOIN, "an open issue: joined");
        CHECK(pc5_report_way(&issue, 812, 1, 0) == PC5_REPORT_UPDATE, "fixed in a newer PC5: nothing sent");
        CHECK(pc5_report_way(&issue, 0, 0, 4) == PC5_REPORT_WORKS, "plays elsewhere: said");
        issue.cause = PC5_CAUSE_STORE_APP;
        CHECK(pc5_report_way(&issue, 812, 1, 4) == PC5_REPORT_STORE, "a store's app: nothing sent");
        issue.cause = PC5_CAUSE_ANTI_CHEAT;
        CHECK(pc5_report_way(&issue, 812, 1, 4) == PC5_REPORT_ANTI_CHEAT, "anti-cheat: nothing sent");
        CHECK(!strcmp(pc5_report_kind_key(0), "crash") && !strcmp(pc5_report_kind_key(4), "performance") &&
              !strcmp(pc5_report_kind_key(99), "other"), "kinds");
    }
    /* its issue: the form's sections and the mark the Action reads */
    {
        const char *log = "REC seq=1 t=1.0 WINE err:module:import_dll Library X.dll not found\n";
        Pc5ReportText t = { "DiRT 3", "dirt3_game.exe", "2.6.3-test13", "13.60", "Steam", "64-bit, draws with DirectX 11",
                            "It closes at the menu ``` <b>", "steam-321040", "abc:123", log, 0, strlen(log) };
        Pc5Buf title, body;
        CHECK(!pc5_report_issue(&t, &title, &body) && title.data && body.data, "made");
        const char *b = body.data ? (const char *)body.data : "";
        CHECK(title.data && strstr((const char *)title.data, "DiRT 3"), "title: %s", title.data ? (const char *)title.data : "");
        CHECK(strstr(b, "### Game\n\nDiRT 3") && strstr(b, "### Program") && strstr(b, "### PC5 version\n\n2.6.3-test13") &&
              strstr(b, "### Firmware\n\n13.60") && strstr(b, "### Where is your copy from?\n\nSteam") &&
              strstr(b, "### What goes wrong") && strstr(b, "### What happened") && strstr(b, "### Log") &&
              strstr(b, "Library X.dll not found"), "sections: %s", b);
        CHECK(strstr(b, "<!-- pc5-report: {\"game\":\"steam-321040\",\"kind\":\"crash\",\"build\":\"abc:123\",\"pc5\":\"2.6.3-test13\"} -->"),
              "the mark: %s", b);
        CHECK(!strstr(b, "```  <b>") && !strstr(b, "<b>"), "what was said can't break out: %s", b);
        pc5_buf_free(&title);
        pc5_buf_free(&body);
        CHECK(!pc5_report_comment(&t, &body) && body.data && strstr((const char *)body.data, "on my console too") &&
              strstr((const char *)body.data, "pc5-report:"), "the comment joining one");
        pc5_buf_free(&body);
    }
    /* the settings' counter of the notice that issues need an account */
    {
        Pc5Settings set;
        pc5_settings_load(root_dir, &set);
        CHECK(set.github_notices == 0, "none shown yet");
        set.github_notices = 2;
        pc5_settings_save(root_dir, &set);
        pc5_settings_load(root_dir, &set);
        CHECK(set.github_notices == 2, "counted: %d", set.github_notices);
        set.github_notices = 99;
        pc5_settings_save(root_dir, &set);
        pc5_settings_load(root_dir, &set);
        CHECK(set.github_notices == PC5_GITHUB_NOTICES, "three at most: %d", set.github_notices);
    }
}

int main(int argc, char **argv)
{
    char fonts[PC5_PATH];

    if (argc != 6) { fprintf(stderr, "usage: test_pc5 WORK FIXTURES PROGRAMS COVERS FONTS\n"); return 2; }
    work = argv[1];
    fixtures = argv[2];
    programs = argv[3];
    covers = argv[4];
    pc5_copy(fonts, sizeof(fonts), argv[5]);
    test_sha256();
    test_json();
    test_names();
    test_cover_search();
    test_icon_search();
    test_pe();
    make_usb();
    test_sources();
    test_install();
    test_install_folder();
    test_ftp_paths();
    test_uninstall();
    test_game_update();
    test_keep_saves();
    test_reset();
    test_usb_play();
    test_sources_skip_apps();
    test_play_speed();
    test_controls();
    test_known_games();
    test_recipes();
    test_settings();
    test_parental();
    test_api_keys();
    test_update();
    test_sound();
    test_upgrade();
    test_upgrade_delta();
    test_backgrounds();
    test_zip();
    test_controls_from_report();
    test_log_notes();
    test_logs();
    test_kmsg();
    test_play();
    test_github_side();
    test_cover_fill();
    test_prefix_media();
    test_home();
    test_tile();
    test_tile_make();
    test_dds();
    test_own_covers();
    test_prefix_system();
    test_prefix_dxvk();
    test_dotnet();
    test_msi();
    test_identity();
    test_steam();
    test_gog();
    test_epic();
    test_steam_store();
    test_inno();
    test_gamezip();
    test_dotnet_heap();
    test_steam_script();
    test_unity_direct3d();
    test_keyboard();
    test_named_libraries();
    test_java();
    test_batch_bits();
    test_files();
    test_game(fonts);
    test_screens(fonts);
    test_launch_extras(fonts);
    test_tile_start(fonts);
    test_parental_screens(fonts);
    test_report(fonts);
    test_upgrade_screens(fonts);
    test_background_screen(fonts);
    test_ultrawide_screen(fonts);
    test_textdoc();
    test_files_screens(fonts);
    test_install_folder_screens(fonts);
    test_language(fonts);
    test_language_screens(fonts);
    printf("test_pc5: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
