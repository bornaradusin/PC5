/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's Steam download (title/pc5_steam_job.c, several chunks fetched at once) and its choice of
 * content servers (title/pc5_steam_depot.c), against a made-up depot served from memory; then whole
 * installs and updates, stopped and gone on with, with Steam's connection and manifests faked too.
 *
 *   test_steam_download WORK_DIR
 *
 * The job's file is included, as download() is its own. */
#include "../title/pc5_steam_job.c"
#include "mbedtls/aes.h"

#include <limits.h>
#include <time.h>

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

enum { CHUNK = 1000, CHUNKS = 128, DEPOT = 11, DLC_DEPOT = 22 };

/* ---- the depot: files, their chunks, each as a content server has it -------------------------- */

static const struct { const char *path; uint32_t size, depot; int directory; } FILES[] = {
    { "sub", 0, DEPOT, 1 },
    { "a.bin", 10500, DEPOT, 0 },
    { "sub/deep/b.bin", 1, DEPOT, 0 },
    { "empty.txt", 0, DEPOT, 0 },
    { "c.bin", 40000, DEPOT, 0 },
    { "d/e.bin", 2500, DLC_DEPOT, 0 },
};
enum { FILE_COUNT = sizeof(FILES) / sizeof(FILES[0]) };

static SteamFile files[FILE_COUNT], patched[FILE_COUNT];   /* build 0's, and build 1's */
static SteamChunk chunks[CHUNKS];
static uint8_t *bodies[CHUNKS];
static size_t body_sizes[CHUNKS];
static int chunk_count, base_count;                        /* all of them; build 0's, the first ones */

static uint8_t content(int file, uint64_t at) { return (uint8_t)(file * 31 + at * 7 + (at >> 8)); }

/* A file's bytes in a build: build 1, a patch, changes a.bin, c.bin and d/e.bin. */
static int in_patch(int file) { return file == 1 || file == 4 || file == 5; }
static uint8_t built(int build, int file, uint64_t at)
{
    return (uint8_t)(content(file, at) + (build && in_patch(file) ? 101 : 0));
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

/* data as a zip of one stored entry, into zip (zeroed, size + 128 bytes at least): its size. */
static size_t zip_one(const uint8_t *data, uint32_t size, uint8_t *zip)
{
    uint8_t *p = zip;
    put32(p, 0x04034b50); put32(p + 18, size); put32(p + 22, size); put16(p + 26, 1); p[30] = 'c';
    memcpy(p + 31, data, size);
    uint32_t central = 31 + size;
    p = zip + central;
    put32(p, 0x02014b50); put32(p + 20, size); put32(p + 24, size); put16(p + 28, 1); p[46] = 'c';
    p += 47;
    put32(p, 0x06054b50); put16(p + 8, 1); put16(p + 10, 1); put32(p + 12, 47); put32(p + 16, central);
    return (size_t)(p + 22 - zip);
}

/* data zipped, then encrypted as Steam does it (the IV by ECB, the rest by CBC): into out, its size. */
static size_t serve_chunk(const uint8_t *data, uint32_t size, const uint8_t key[32], uint8_t *out)
{
    uint8_t zip[CHUNK + 256] = { 0 };
    size_t length = zip_one(data, size, zip), pad = 16 - length % 16;
    memset(zip + length, (int)pad, pad);
    length += pad;

    uint8_t iv[16], chain[16];
    for (int i = 0; i < 16; i++) iv[i] = chain[i] = (uint8_t)(i * 11 + size);
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, key, 256);
    mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, iv, out);
    mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, length, chain, zip, out + 16);
    mbedtls_aes_free(&aes);
    return length + 16;
}

/* File i as build has it: its SHA-1, and its chunks added to those served. */
static void add_chunks(SteamFile *f, int i, int build, const uint8_t key[32])
{
    uint8_t *whole = calloc(1, FILES[i].size + 1);
    for (uint32_t at = 0; at < FILES[i].size; at++) whole[at] = built(build, i, at);
    steam_sha1(whole, FILES[i].size, f->sha);
    f->first_chunk = (uint32_t)chunk_count;
    f->chunks = 0;
    for (uint32_t at = 0; at < FILES[i].size; at += CHUNK) {
        uint8_t sealed[CHUNK + 512];
        uint32_t size = FILES[i].size - at < CHUNK ? FILES[i].size - at : CHUNK;
        SteamChunk *c = &chunks[chunk_count];
        steam_sha1(whole + at, size, c->sha);
        c->crc = pc5_steam_adler0(whole + at, size);
        c->offset = at;
        c->original = size;
        size_t n = serve_chunk(whole + at, size, key, sealed);
        c->compressed = (uint32_t)n;
        bodies[chunk_count] = malloc(n);
        memcpy(bodies[chunk_count], sealed, n);
        body_sizes[chunk_count] = n;
        chunk_count++;
        f->chunks++;
    }
    free(whole);
}

static void make_depot(Plan *plan)
{
    memset(plan, 0, sizeof(*plan));
    plan->app.appid = 1;
    plan->app.depot_count = 2;
    plan->app.depots[0].id = DEPOT;
    plan->app.depots[1].id = DLC_DEPOT;
    for (int i = 0; i < 32; i++) {
        plan->keys[0][i] = (uint8_t)i;
        plan->keys[1][i] = (uint8_t)(200 - i);
    }
    for (int i = 0; i < FILE_COUNT; i++) {
        SteamFile *f = &files[i];
        f->path = (char *)FILES[i].path;
        f->size = FILES[i].size;
        f->depot = FILES[i].depot;
        f->directory = FILES[i].directory;
        add_chunks(f, i, 0, plan->keys[f->depot == DLC_DEPOT]);
    }
    base_count = chunk_count;
    for (int i = 0; i < FILE_COUNT; i++) {
        patched[i] = files[i];
        if (in_patch(i)) add_chunks(&patched[i], i, 1, plan->keys[files[i].depot == DLC_DEPOT]);
    }
    plan->manifest.files = files;
    plan->manifest.file_count = FILE_COUNT;
    plan->manifest.chunks = chunks;
    plan->manifest.chunk_count = (uint32_t)base_count;
}

/* ---- the manifests ------------------------------------------------------------------------------ */

static const uint64_t GIDS[2][2] = { { 1001, 2002 }, { 1003, 2004 } };   /* by build: DEPOT's, DLC_DEPOT's */
static struct { uint32_t depot; uint64_t gid; Pc5Buf zip; } manifests[4];

static void section(Pc5Buf *out, uint32_t magic, const Pc5Buf *data)
{
    uint8_t head[8];
    put32(head, magic);
    put32(head + 4, (uint32_t)data->len);
    pc5_buf_put(out, head, 8);
    pc5_buf_put(out, data->data, data->len);
}

static void make_manifest(int n, int build, uint32_t depot, uint64_t gid)
{
    const SteamFile *of = build ? patched : files;
    Pc5Buf payload = { 0 }, meta = { 0 }, all = { 0 };
    for (int i = 0; i < FILE_COUNT; i++) {
        if (FILES[i].depot != depot) continue;
        Pc5Buf map = { 0 };
        pb_bytes(&map, 1, FILES[i].path, strlen(FILES[i].path));
        pb_varint(&map, 2, FILES[i].size);
        if (FILES[i].directory) pb_varint(&map, 3, 64);
        else pb_bytes(&map, 5, of[i].sha, 20);
        for (uint32_t k = 0; k < of[i].chunks; k++) {
            const SteamChunk *c = &chunks[of[i].first_chunk + k];
            Pc5Buf one = { 0 };
            pb_bytes(&one, 1, c->sha, 20);
            pb_fixed32(&one, 2, c->crc);
            pb_varint(&one, 3, c->offset);
            pb_varint(&one, 4, c->original);
            pb_varint(&one, 5, c->compressed);
            pb_bytes(&map, 6, one.data, one.len);
            pc5_buf_free(&one);
        }
        pb_bytes(&payload, 1, map.data, map.len);
        pc5_buf_free(&map);
    }
    pb_varint(&meta, 1, depot);
    pb_varint(&meta, 2, gid);
    section(&all, 0x71F617D0u, &payload);
    section(&all, 0x1F4812BEu, &meta);
    uint8_t end[4];
    put32(end, 0x32C415ABu);
    pc5_buf_put(&all, end, 4);
    uint8_t *zip = calloc(1, all.len + 256);
    manifests[n].depot = depot;
    manifests[n].gid = gid;
    pc5_buf_put(&manifests[n].zip, zip, zip_one(all.data, (uint32_t)all.len, zip));
    free(zip);
    pc5_buf_free(&payload);
    pc5_buf_free(&meta);
    pc5_buf_free(&all);
}

static char said_last[1024];   /* the log's last line (fake_log) */

/* A manifest of one file (name, size) with chunks { offset, original } (original 0: a chunk of no
 * bytes), written to path as a server gives it. */
static void odd_manifest(const char *path, uint32_t depot, uint64_t gid, const char *name, uint64_t size,
                         const uint64_t (*parts)[2], int count)
{
    Pc5Buf map = { 0 }, payload = { 0 }, meta = { 0 }, all = { 0 };
    pb_bytes(&map, 1, name, strlen(name));
    pb_varint(&map, 2, size);
    for (int k = 0; k < count; k++) {
        Pc5Buf one = { 0 };
        uint8_t sha[20];
        memset(sha, (int)(0x40 + parts[k][0] / 500), sizeof(sha));   /* one id for each offset */
        pb_bytes(&one, 1, sha, 20);
        pb_fixed32(&one, 2, 0);
        pb_varint(&one, 3, parts[k][0]);
        pb_varint(&one, 4, parts[k][1]);
        pb_varint(&one, 5, parts[k][1] ? parts[k][1] / 2 + 1 : 0);
        pb_bytes(&map, 6, one.data, one.len);
        pc5_buf_free(&one);
    }
    pb_bytes(&payload, 1, map.data, map.len);
    pb_varint(&meta, 1, depot);
    pb_varint(&meta, 2, gid);
    section(&all, 0x71F617D0u, &payload);
    section(&all, 0x1F4812BEu, &meta);
    uint8_t end[4];
    put32(end, 0x32C415ABu);
    pc5_buf_put(&all, end, 4);
    uint8_t *zip = calloc(1, all.len + 256);
    steam_write_whole(path, zip, zip_one(all.data, (uint32_t)all.len, zip));
    free(zip);
    pc5_buf_free(&map);
    pc5_buf_free(&payload);
    pc5_buf_free(&meta);
    pc5_buf_free(&all);
}

/* Manifests as Steam has them (#1133): a file's chunks in any order, a part no chunk covers (zeros),
 * a chunk of no bytes and one listed twice taken; a chunk past the file's end refused, the log
 * saying which file and which check. */
static void odd_manifests(const char *work)
{
    static const uint64_t gap[][2] = { { 2000, 1000 }, { 0, 1000 } }, empty[][2] = { { 0, 0 }, { 0, 1500 } },
                          over[][2] = { { 0, 1000 }, { 1000, 1000 } }, twice[][2] = { { 1000, 500 }, { 0, 1000 }, { 0, 1000 } };
    static const uint8_t key[32] = { 0 };
    char path[PC5_PATH];
    SteamManifest m;
    pc5_format(path, sizeof(path), "%s/odd-manifest.zip", work);
    memset(&m, 0, sizeof(m));
    odd_manifest(path, 77, 7001, "data/gap.bin", 3000, gap, 2);
    CHECK(!steam_manifest_load(&m, path, 77, 7001, key) && m.file_count == 1 && m.files[0].chunks == 2 &&
              m.chunks[m.files[0].first_chunk].offset == 0,
          "chunks in any order with a part between them: taken, in order: %s", said_last);
    odd_manifest(path, 77, 7002, "data/empty-chunk.bin", 1500, empty, 2);
    CHECK(!steam_manifest_load(&m, path, 77, 7002, key) && m.file_count == 2 && m.files[1].chunks == 1,
          "a chunk of no bytes: left out: %s", said_last);
    odd_manifest(path, 77, 7004, "data/twice.bin", 1500, twice, 3);
    CHECK(!steam_manifest_load(&m, path, 77, 7004, key) && m.file_count == 3 && m.files[2].chunks == 2 &&
              m.chunk_count == m.files[2].first_chunk + 2,
          "the same chunk listed twice: fetched once: %s", said_last);
    said_last[0] = 0;
    odd_manifest(path, 77, 7003, "data/over.bin", 1500, over, 2);
    CHECK(steam_manifest_load(&m, path, 77, 7003, key) && m.file_count == 3 &&
              strstr(said_last, "file list: file 0 (data/over.bin): a chunk at 1000, 1000 bytes, ends past its 1500 bytes"),
          "a chunk past the file's end: refused, said: %s", said_last);
    steam_manifest_free(&m);
    unlink(path);
}

/* ---- the content servers ------------------------------------------------------------------------ */

static pthread_mutex_t serve_lock = PTHREAD_MUTEX_INITIALIZER;
static int requests, flying, most_flying, bad_requests, cancel_after;
static int outage, stop_later;   /* requests that still find no network (INT_MAX: all); a Stop on its way */
static int flaky_fails, flaky_requests;   /* a flaky.* server fails its first requests; all it was asked */
static pthread_t stopper;
static Pc5SteamJob *the_job;
static int manifest_requests, pics_requests, key_requests, code_requests, newest;   /* newest: the build Steam has */
static int package_requests, license_change;   /* the license's package asked about; its change number */

/* The session log, as the console gives it to the store: it keeps nothing printed to stderr. */
static int said_fetched;

static void fake_log(const char *line)
{
    if (!strncmp(line, "PC5 Steam fetched ", 18)) said_fetched++;
    snprintf(said_last, sizeof(said_last), "%s", line);
}

static void served_reset(void)
{
    requests = flying = most_flying = bad_requests = cancel_after = outage = stop_later = 0;
    manifest_requests = pics_requests = key_requests = code_requests = package_requests = 0;
    flaky_fails = flaky_requests = 0;
}

/* Stop, half a second from now. */
static void *stop_soon(void *job)
{
    struct timespec half = { 0, 500000000 };
    nanosleep(&half, NULL);
    ((Pc5SteamJob *)job)->cancel = 1;
    return NULL;
}

static int fake_download(void *context, const char *url, const Pc5Sink *sink, int *status)
{
    (void)context;
    const char *hex = strstr(url, "/chunk/"), *manifest = strstr(url, "/depot/");
    unsigned depot = 0;
    unsigned long long gid = 0;
    if (!hex && manifest && sscanf(manifest, "/depot/%u/manifest/%llu/", &depot, &gid) == 2) {
        pthread_mutex_lock(&serve_lock);
        manifest_requests++;
        pthread_mutex_unlock(&serve_lock);
        *status = 404;
        for (int i = 0; i < 4; i++)
            if (manifests[i].depot == depot && manifests[i].gid == gid) {
                *status = 200;
                return sink->write(sink->context, manifests[i].zip.data, manifests[i].zip.len) ? -1 : 0;
            }
        return 0;
    }
    int bad = !strncmp(url, "https://bad.", 12), found = -1;
    pthread_mutex_lock(&serve_lock);
    requests++;
    bad_requests += bad;
    if (++flying > most_flying) most_flying = flying;
    if (cancel_after && requests >= cancel_after && the_job) the_job->cancel = 1;
    if (stop_later && requests == 1) stop_later = !!pthread_create(&stopper, NULL, stop_soon, the_job);
    int down = outage > 0;
    if (down && outage != INT_MAX) outage--;
    if (!strncmp(url, "https://flaky.", 14) && ++flaky_requests <= flaky_fails) down = 1;
    pthread_mutex_unlock(&serve_lock);
    struct timespec while_on_its_way = { 0, 3000000 };
    nanosleep(&while_on_its_way, NULL);
    for (int i = 0; hex && i < chunk_count && found < 0; i++) {
        char want[41];
        steam_hex(chunks[i].sha, 20, want);
        if (!strcmp(want, hex + 7)) found = i;
    }
    pthread_mutex_lock(&serve_lock);
    flying--;
    pthread_mutex_unlock(&serve_lock);
    if (bad || down || (sink->stop && sink->stop(sink->context))) return -1;
    *status = found < 0 ? 404 : 200;
    return found >= 0 && sink->write(sink->context, bodies[found], body_sizes[found]) ? -1 : 0;
}

static const char *SERVERS_JSON =
    "{\"response\":{\"servers\":["
    "{\"type\":\"CDN\",\"host\":\"worldwide.test\",\"load\":0,\"weighted_load\":130,\"https_support\":\"mandatory\"},"
    "{\"type\":\"SteamCache\",\"host\":\"second.test\",\"load\":58,\"weighted_load\":70,\"https_support\":\"mandatory\"},"
    "{\"type\":\"SteamCache\",\"host\":\"first.test\",\"load\":61,\"weighted_load\":60,\"https_support\":\"mandatory\"},"
    "{\"type\":\"SteamCache\",\"host\":\"others.test\",\"load\":1,\"weighted_load\":1,\"https_support\":\"mandatory\","
    "\"allowed_app_ids\":[7]},"
    "{\"type\":\"CDN\",\"host\":\"plain.test\",\"load\":0,\"weighted_load\":1,\"https_support\":\"unavailable\"}]}}";

/* The library: the Web API's owned games (a played one), and the store's names for the licenses'. */
static int store_type = -1;        /* the store's type for app 1: -1 left out (a game), 4 a DLC */
static int owned_asked, store_asked;

static int fake_get(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    (void)context;
    (void)max;
    *status = 200;
    out->len = 0;
    if (strstr(url, "IPlayerService/GetOwnedGames")) {
        owned_asked++;
        if (!strstr(url, "access_token=access-token")) { *status = 401; return 0; }
        return pc5_buf_puts(out, "{\"response\":{\"game_count\":1,\"games\":[{\"appid\":57300,\"name\":\"Deponia\"}]}}");
    }
    if (strstr(url, "IStoreBrowseService/GetItems")) {
        store_asked++;
        /* asked about app 1 (the package's), not about the game the owned games already list */
        if (!strstr(url, "%7B%22appid%22%3A1%7D") || strstr(url, "57300")) { *status = 400; return 0; }
        char answer[256];
        snprintf(answer, sizeof(answer),
                 "{\"response\":{\"store_items\":[{\"item_type\":0,\"id\":1,\"success\":1,\"visible\":true,"
                 "\"name\":\"Unturned\",\"appid\":1%s}]}}", store_type < 0 ? "" : store_type == 4 ? ",\"type\":4" : ",\"type\":0");
        return pc5_buf_puts(out, answer);
    }
    return pc5_buf_puts(out, strstr(url, "GetCMListForConnect")
                                 ? "{\"response\":{\"serverlist\":[{\"endpoint\":\"cm.test:443\"}]}}"
                                 : SERVERS_JSON);
}

/* ---- the connection manager --------------------------------------------------------------------- */

/* Its answers waiting to be received; only the job's own thread talks to it. */
static Pc5Buf answers[8];
static unsigned answered, received;

static void answer(int emsg, uint64_t job, const Pc5Buf *body)
{
    Pc5Buf header = { 0 }, *frame = &answers[answered++ % 8];
    uint8_t head[8];
    if (job) pb_fixed64(&header, 11, job);
    put32(head, (uint32_t)emsg | 0x80000000u);
    put32(head + 4, (uint32_t)header.len);
    frame->len = 0;
    pc5_buf_put(frame, head, 8);
    if (header.len) pc5_buf_put(frame, header.data, header.len);
    if (body->len) pc5_buf_put(frame, body->data, body->len);
    pc5_buf_free(&header);
}

/* The app's appinfo, with the newest build's manifests. */
static void app_info(Pc5Buf *body)
{
    char vdf[1024];
    snprintf(vdf, sizeof(vdf),
             "\"appinfo\" { \"common\" { \"name\" \"Test Game\" } \"config\" { \"installdir\" \"TestGame\" "
             "\"launch\" { \"0\" { \"executable\" \"bin/game.exe\" \"arguments\" \"-x\" } } } "
             "\"depots\" { \"11\" { \"manifests\" { \"public\" \"%llu\" } } "
             "\"22\" { \"manifests\" { \"public\" \"%llu\" } } } }",
             (unsigned long long)GIDS[newest][0], (unsigned long long)GIDS[newest][1]);
    Pc5Buf app = { 0 };
    pb_varint(&app, 1, 1);
    pb_bytes(&app, 5, vdf, strlen(vdf));
    pb_bytes(body, 1, app.data, app.len);
    pc5_buf_free(&app);
}

/* The account's one package: the app and its two depots, as binary KeyValues. */
static void package_info(Pc5Buf *body)
{
    static const uint8_t kv[] = "\1\0\0\0"
        "\0" "100\0"
        "\0" "appids\0" "\2" "0\0" "\1\0\0\0" "\10"
        "\0" "depotids\0" "\2" "0\0" "\13\0\0\0" "\2" "1\0" "\26\0\0\0" "\10"
        "\10";
    Pc5Buf package = { 0 };
    pb_varint(&package, 1, 100);
    pb_bytes(&package, 5, kv, sizeof(kv) - 1);
    pb_bytes(body, 3, package.data, package.len);
    pc5_buf_free(&package);
}

static void *fake_ws_open(const char *url, char *error, size_t size)
{
    (void)url;
    (void)error;
    (void)size;
    answered = received = 0;
    return answers;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int fake_ws_send(void *ws, const void *data, size_t size)
{
    (void)ws;
    const uint8_t *p = data;
    uint32_t emsg = le32(p) & 0x7fffffffu, header = le32(p + 4);
    PbReader r;
    PbField f;
    uint64_t job = 0, first = 0;
    int apps = 0;
    char target[96] = "";
    pb_reader(&r, p + 8, header);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 10 && f.wire == 1) job = f.value;
        if (f.field == 12 && f.wire == 2 && f.size < sizeof(target)) memcpy(target, f.data, f.size), target[f.size] = 0;
    }
    pb_reader(&r, p + 8 + header, size - 8 - header);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) first = f.value;
        if (f.field == 2 && f.wire == 2) apps = 1;
    }
    Pc5Buf body = { 0 };
    if (emsg == EMSG_LOGON) {
        pb_varint(&body, 1, 1);
        pb_varint(&body, 3, 3600);
        answer(EMSG_LOGON_RESPONSE, 0, &body);
        body.len = 0;
        Pc5Buf license = { 0 };
        pb_varint(&license, 1, 100);
        if (license_change) pb_varint(&license, 11, (uint64_t)license_change);
        pb_varint(&body, 1, 1);
        pb_bytes(&body, 2, license.data, license.len);
        answer(EMSG_LICENSE_LIST, 0, &body);
        pc5_buf_free(&license);
    } else if (emsg == EMSG_PICS_TOKENS) {
        Pc5Buf token = { 0 };
        pics_requests++;
        pb_varint(&token, 1, 1);
        pb_bytes(&body, 3, token.data, token.len);
        answer(EMSG_PICS_TOKENS_RESPONSE, job, &body);
        pc5_buf_free(&token);
    } else if (emsg == EMSG_PICS_INFO) {
        pics_requests++;
        if (apps) app_info(&body);
        else { package_requests++; package_info(&body); }
        answer(EMSG_PICS_INFO_RESPONSE, job, &body);
    } else if (emsg == EMSG_DEPOT_KEY) {
        uint8_t key[32];
        key_requests++;
        for (int i = 0; i < 32; i++) key[i] = (uint8_t)(first == DEPOT ? i : 200 - i);
        pb_varint(&body, 1, 1);
        pb_varint(&body, 2, first);
        pb_bytes(&body, 3, key, 32);
        answer(EMSG_DEPOT_KEY_RESPONSE, job, &body);
    } else if (emsg == EMSG_SERVICE_CALL && strstr(target, "GenerateAccessTokenForApp")) {
        pb_string(&body, 1, "access-token");
        answer(EMSG_SERVICE_RESPONSE, job, &body);
    } else if (emsg == EMSG_SERVICE_CALL) {
        code_requests++;
        pb_varint(&body, 1, 777);
        answer(EMSG_SERVICE_RESPONSE, job, &body);
    }
    pc5_buf_free(&body);
    return 0;
}

static int fake_ws_recv(void *ws, Pc5Buf *out, size_t max, int timeout_ms)
{
    (void)ws;
    (void)max;
    (void)timeout_ms;
    if (received == answered) {
        struct timespec a_while = { 0, 2000000 };
        nanosleep(&a_while, NULL);
        return 0;
    }
    Pc5Buf *a = &answers[received++ % 8];
    out->len = 0;
    return pc5_buf_put(out, a->data, a->len) ? -1 : 1;
}

static void fake_ws_close(void *ws) { (void)ws; }

static int fake_random(void *data, size_t size)
{
    memset(data, 7, size);
    return 0;
}

/* ---- the checks ---------------------------------------------------------------------------------- */

static int run(Pc5SteamJob **job, const Plan *plan, const uint8_t *todo, const char *dir, char *error, size_t size)
{
    char journal[PC5_PATH];
    free(*job);
    *job = calloc(1, sizeof(Pc5SteamJob));
    pthread_mutex_init(&(*job)->lock, NULL);
    the_job = *job;
    error[0] = 0;
    pc5_mkdirs(dir);
    pc5_format(journal, sizeof(journal), "%s/" META "/journal.txt", dir);
    steam_parent_dirs(journal);
    return download(*job, plan, todo, dir, journal, error, size);
}

static int file_built(const char *dir, int i, int build)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    pc5_format(path, sizeof(path), "%s/%s", dir, FILES[i].path);
    int ok = !pc5_read_file(path, &buf, 1u << 20) && buf.len == FILES[i].size;
    for (size_t at = 0; ok && at < buf.len; at++) ok = buf.data[at] == built(build, i, at);
    pc5_buf_free(&buf);
    return ok;
}

static int file_whole(const char *dir, int i) { return file_built(dir, i, 0); }

static void check_build(const char *dir, int build, const char *when)
{
    for (int i = 0; i < FILE_COUNT; i++)
        if (!FILES[i].directory) CHECK(file_built(dir, i, build), "%s: %s is build %d's", when, FILES[i].path, build);
}

static void check_files(const char *dir, const char *when)
{
    for (int i = 0; i < FILE_COUNT; i++)
        if (!FILES[i].directory) CHECK(file_whole(dir, i), "%s: %s", when, FILES[i].path);
}

static int journal_lines(const char *dir)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    int lines = 0;
    pc5_format(path, sizeof(path), "%s/" META "/journal.txt", dir);
    if (!pc5_read_file(path, &buf, 1u << 20))
        for (size_t i = 0; i < buf.len; i++) lines += buf.data[i] == '\n';
    pc5_buf_free(&buf);
    return lines - 1;   /* the header's */
}

/* ---- whole jobs ----------------------------------------------------------------------------------- */

/* 1 when dir's file name holds text. */
static int holds(const char *dir, const char *name, const char *text)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    pc5_format(path, sizeof(path), "%s/%s", dir, name);
    int ok = !pc5_read_file(path, &buf, 1u << 20) && !pc5_buf_terminate(&buf) && strstr((char *)buf.data, text) != NULL;
    pc5_buf_free(&buf);
    return ok;
}

static int there(const char *dir, const char *name)
{
    char path[PC5_PATH];
    pc5_format(path, sizeof(path), "%s/%s", dir, name);
    return pc5_exists(path);
}

/* The job waited for to its end, and closed: how it ended, why into error. */
static Pc5SteamPhase finish(Pc5SteamJob *job, char *error, size_t size)
{
    Pc5SteamStatus st;
    if (!job) return PC5_STEAM_FAILED;
    pthread_mutex_lock(&serve_lock);
    the_job = job;
    pthread_mutex_unlock(&serve_lock);
    do {
        struct timespec a_while = { 0, 5000000 };
        nanosleep(&a_while, NULL);
        pc5_steam_status(job, &st);
    } while (st.phase < PC5_STEAM_DONE);
    pc5_copy(error, size, st.error);
    pthread_mutex_lock(&serve_lock);
    the_job = NULL;
    pthread_mutex_unlock(&serve_lock);
    pc5_steam_end(job);
    return st.phase;
}

static Pc5SteamPhase install(const char *into, char *error, size_t size)
{
    return finish(pc5_steam_install_begin(1, "Test Game", into, "english", error, size), error, size);
}

static Pc5SteamPhase update(const char *folder, char *error, size_t size)
{
    return finish(pc5_steam_update_begin(folder, error, size), error, size);
}

static void sign_in(const char *work)
{
    const char *claims = "{\"sub\":\"76561197960265729\",\"exp\":4000000000}";
    char b64[128], path[PC5_PATH], text[256];
    steam_base64((const uint8_t *)claims, strlen(claims), b64, sizeof(b64));
    for (char *p = b64; *p; p++) {
        if (*p == '+') *p = '-';
        else if (*p == '/') *p = '_';
        else if (*p == '=') { *p = 0; break; }
    }
    snprintf(text, sizeof(text), "tester\n76561197960265729\nx.%s.y\n", b64);
    pc5_format(path, sizeof(path), "%s/pc5/steam/session.txt", work);
    steam_write_whole(path, text, strlen(text));
}

/* A folder named into under work, made; the game's folder in it into folder. */
static void install_folder(const char *work, const char *name, char *into, char *folder, size_t size)
{
    pc5_format(into, size, "%s/%s", work, name);
    pc5_format(folder, size, "%s/TestGame", into);
    pc5_mkdirs(into);
}

/* Whole jobs, as PC5 starts them: stopped and gone on with, and cut short while updating. */
static void whole_jobs(const char *work)
{
    char into[PC5_PATH], folder[PC5_PATH], path[PC5_PATH], error[PC5_ERROR];
    sign_in(work);
    steam_retry_ms = 1;
    fetch_wait_ms = 1;

    /* stopped half way, then a patch comes out: gone on with, as it began */
    install_folder(work, "install-resume", into, folder, sizeof(into));
    newest = 0;
    served_reset();
    cancel_after = 10;
    Pc5SteamPhase phase = install(into, error, sizeof(error));
    int had = journal_lines(folder);
    CHECK(phase == PC5_STEAM_CANCELLED && had > 0 && had < base_count, "stopped: %d '%s' %d chunks", phase, error, had);
    CHECK(pics_requests && manifest_requests == 2 && key_requests == 2, "a new download asks Steam: %d %d %d",
          pics_requests, manifest_requests, key_requests);
    newest = 1;
    served_reset();
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE, "gone on with: %d '%s'", phase, error);
    CHECK(!pics_requests && !manifest_requests && !code_requests && key_requests == 2,
          "only the keys asked again: %d pics, %d manifests, %d codes, %d keys", pics_requests, manifest_requests,
          code_requests, key_requests);
    CHECK(requests == base_count - had, "what was left, no more: %d requests, %d left", requests, base_count - had);
    check_build(folder, 0, "gone on with");
    CHECK(holds(folder, META "/record.txt", "depots\t11:1001:1,22:2002:1"), "the record is of the build downloaded");
    CHECK(!there(folder, META "/plan.txt") && !there(folder, META "/lists"), "nothing kept once the game is whole");

    /* an update cut short while putting its files in place, then run again */
    install_folder(work, "install-update", into, folder, sizeof(into));
    newest = 0;
    served_reset();
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE, "installed: %d '%s'", phase, error);
    /* PC5's Steam emulator in a file's place, the game's own kept beside it: not fetched again */
    {
        char valve[PC5_PATH];
        pc5_format(path, sizeof(path), "%s/a.bin", folder);
        pc5_format(valve, sizeof(valve), "%s.pc5-valve", path);
        CHECK(!rename(path, valve), "kept beside it");
        pc5_write_file(path, "stand-in", 8);
        served_reset();
        phase = update(folder, error, sizeof(error));
        CHECK(phase == PC5_STEAM_DONE && !requests && holds(folder, "a.bin", "stand-in"), "the emulator stays: %d '%s' %d",
              phase, error, requests);
        CHECK(!manifest_requests, "the newest build: no list of files fetched: %d", manifest_requests);
        CHECK(!unlink(path) && !rename(valve, path), "as it was");
        /* a file gone: the newest build's lists are fetched, and it is put back */
        unlink(path);
        served_reset();
        phase = update(folder, error, sizeof(error));
        CHECK(phase == PC5_STEAM_DONE && !manifest_requests && !code_requests && requests && file_built(folder, 1, 0),
              "put back from the lists kept: %d '%s' %d %d %d", phase, error, manifest_requests, code_requests, requests);
    }
    newest = 1;
    pc5_format(path, sizeof(path), "%s/d/e.bin", folder);
    unlink(path);
    pc5_mkdirs(path);   /* a folder where the last file goes: the update stops at it */
    served_reset();
    phase = update(folder, error, sizeof(error));
    CHECK(phase == PC5_STEAM_FAILED && strstr(error, "put an updated file"), "cut short: %d '%s'", phase, error);
    CHECK(file_built(folder, 1, 1) && file_built(folder, 4, 1), "the files before it are in place");
    rmdir(path);
    served_reset();
    phase = update(folder, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE, "run again: %d '%s'", phase, error);
    CHECK(!pics_requests && !manifest_requests && !requests, "nothing asked or fetched again: %d %d %d", pics_requests,
          manifest_requests, requests);
    check_build(folder, 1, "after an update run again");
    CHECK(!there(folder, META "/update/plan.txt"), "the update keeps nothing once done");

    /* what was kept can't be read: Steam is asked as for a new download */
    install_folder(work, "install-torn", into, folder, sizeof(into));
    newest = 0;
    served_reset();
    cancel_after = 10;
    install(into, error, sizeof(error));
    pc5_format(path, sizeof(path), "%s/" META "/lists/11_1001.zip", folder);
    CHECK(pc5_exists(path), "a list is kept: %s", path);
    pc5_write_file(path, "PK", 2);
    served_reset();
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE && pics_requests && manifest_requests == 2, "a torn list: %d '%s' %d %d", phase, error,
          pics_requests, manifest_requests);
    check_build(folder, 0, "after a torn list");

    /* Stop keeps what was kept; nothing at all coming for it drops it, and the next try asks Steam */
    install_folder(work, "install-gone", into, folder, sizeof(into));
    served_reset();
    cancel_after = 10;
    install(into, error, sizeof(error));
    served_reset();
    cancel_after = 1;
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_CANCELLED && there(folder, META "/plan.txt"), "Stop keeps the plan: %d", phase);
    served_reset();
    outage = INT_MAX;
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_FAILED && strstr(error, "didn't come whole"), "nothing comes: %d '%s'", phase, error);
    CHECK(!there(folder, META "/plan.txt"), "the plan is dropped");
    served_reset();
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE && pics_requests, "asked again: %d '%s' %d", phase, error, pics_requests);
    check_build(folder, 0, "after a dropped plan");

    /* what the account's package holds is kept until its change number moves; so are the game's
     * file lists, and a newer build fetches only those of the depots that changed */
    license_change = 7;
    install_folder(work, "install-kept", into, folder, sizeof(into));
    newest = 0;
    served_reset();
    phase = install(into, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE && package_requests == 1 && manifest_requests == 2, "installed: %d '%s' %d %d", phase,
          error, package_requests, manifest_requests);
    served_reset();
    phase = update(folder, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE && !package_requests && !manifest_requests, "nothing asked twice: %d '%s' %d %d", phase,
          error, package_requests, manifest_requests);
    newest = 1;
    served_reset();
    phase = update(folder, error, sizeof(error));
    int changed = (GIDS[0][0] != GIDS[1][0]) + (GIDS[0][1] != GIDS[1][1]);
    CHECK(phase == PC5_STEAM_DONE && !package_requests && manifest_requests == changed,
          "only the changed depots' lists: %d '%s' %d %d of %d", phase, error, package_requests, manifest_requests, changed);
    check_build(folder, 1, "updated with the lists kept");
    license_change = 8;
    served_reset();
    phase = update(folder, error, sizeof(error));
    CHECK(phase == PC5_STEAM_DONE && package_requests == 1, "a changed package asked about again: %d '%s' %d", phase, error,
          package_requests);
    license_change = 0;
}

/* The library (#1089): a free game added to it but not played yet is in the account's licenses,
 * not in the Web API's owned games; the licenses' games are named by the store and listed too. */
static void library(void)
{
    Pc5SteamLibrary lib;
    char error[PC5_ERROR] = "";
    int signed_out = 0;
    store_type = -1;
    owned_asked = store_asked = 0;
    int r = pc5_steam_library_load(&lib, error, sizeof(error), &signed_out);
    CHECK(!r && owned_asked == 1 && store_asked == 1, "the library loaded: %d '%s' %d %d", r, error, owned_asked, store_asked);
    CHECK(lib.count == 2 && lib.games[0].appid == 57300 && !strcmp(lib.games[0].name, "Deponia") && lib.games[1].appid == 1 &&
              !strcmp(lib.games[1].name, "Unturned"),
          "the owned game and the licensed free one: %d %s %s", lib.count, lib.count > 0 ? lib.games[0].name : "",
          lib.count > 1 ? lib.games[1].name : "");
    pc5_steam_library_free(&lib);
    Pc5SteamLibrary kept;
    CHECK(!pc5_steam_library_cached(&kept) && kept.count == 2, "both kept for next time: %d", kept.count);
    pc5_steam_library_free(&kept);

    store_type = 0;
    r = pc5_steam_library_load(&lib, error, sizeof(error), &signed_out);
    CHECK(!r && lib.count == 2, "a game the store says is a game (type 0): %d %d", r, lib.count);
    pc5_steam_library_free(&lib);

    store_type = 4;
    r = pc5_steam_library_load(&lib, error, sizeof(error), &signed_out);
    CHECK(!r && lib.count == 1 && lib.games[0].appid == 57300, "a licensed DLC isn't a game of the list: %d %d", r, lib.count);
    pc5_steam_library_free(&lib);
    store_type = -1;
}

int main(int argc, char **argv)
{
    if (argc != 2) { fprintf(stderr, "usage: test_steam_download WORK_DIR\n"); return 2; }
    const char *work = argv[1];
    Pc5SteamNet net = { 0 };
    net.get = fake_get;
    net.download = fake_download;
    net.ws_open = fake_ws_open;
    net.ws_send = fake_ws_send;
    net.ws_recv = fake_ws_recv;
    net.ws_close = fake_ws_close;
    net.random = fake_random;
    net.log = fake_log;
    pc5_steam_store_init(work, &net);

    char error[PC5_ERROR], dir[PC5_PATH];
    SteamServer ranked[STEAM_SERVERS];
    int n = steam_servers(ranked, STEAM_SERVERS, error, sizeof(error));
    CHECK(n == 3 && !strcmp(ranked[0].host, "first.test") && !strcmp(ranked[1].host, "second.test") &&
          !strcmp(ranked[2].host, "worldwide.test"),
          "servers by weighted_load, the worldwide CDN last: %d %s %s", n, ranked[0].host, ranked[1].host);

    Plan *plan = calloc(1, sizeof(Plan));
    make_depot(plan);
    plan->server_count = 4;
    for (int i = 0; i < plan->server_count; i++)
        snprintf(plan->servers[i].host, sizeof(plan->servers[i].host), "good%d.test", i);
    Pc5SteamJob *job = NULL;
    uint64_t compressed = 0;
    for (int i = 0; i < base_count; i++) compressed += chunks[i].compressed;

    /* all of it */
    pc5_format(dir, sizeof(dir), "%s/whole", work);
    served_reset();
    int r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r, "the download: %s", error);
    CHECK(said_fetched == 1, "how it went is in the console's log: %d", said_fetched);
    check_files(dir, "downloaded");
    CHECK(requests == base_count && journal_lines(dir) == base_count, "each chunk once: %d %d of %d", requests,
          journal_lines(dir), base_count);
    CHECK(most_flying > 1 && most_flying <= FETCHERS, "several at once: %d", most_flying);
    CHECK(job->done == compressed && job->total == compressed && job->files == 5 && job->files_done == 5,
          "progress: %llu/%llu, %u/%u files", (unsigned long long)job->done, (unsigned long long)job->total,
          (unsigned)job->files_done, (unsigned)job->files);

    /* again over it: nothing to fetch */
    served_reset();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r && !requests && job->done == compressed && job->files_done == 5, "nothing fetched twice: %d %d %s", r,
          requests, error);

    /* stopped, then gone on with */
    pc5_format(dir, sizeof(dir), "%s/stopped", work);
    served_reset();
    cancel_after = 10;
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    int had = journal_lines(dir);
    CHECK(r && !strcmp(error, "Stopped.") && requests < base_count && had < base_count, "stopped: %d '%s' %d %d", r,
          error, requests, had);
    served_reset();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r && requests == base_count - had, "gone on with: %s, %d requests for %d left", error, requests,
          base_count - had);
    check_files(dir, "resumed");
    CHECK(job->done == compressed && job->files_done == 5, "resumed progress");

    /* a finished file that has gone since is fetched again */
    char gone[PC5_PATH];
    pc5_format(gone, sizeof(gone), "%s/a.bin", dir);
    unlink(gone);
    served_reset();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r && requests == (int)files[1].chunks, "a file that has gone: %d, %d requests", r, requests);
    check_files(dir, "a file that had gone");

    /* one server that fails: its chunks come from the next, without a wait */
    snprintf(plan->servers[0].host, sizeof(plan->servers[0].host), "%s", "bad.test");
    pc5_format(dir, sizeof(dir), "%s/one-bad", work);
    served_reset();
    uint64_t began = steam_now_ms();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r && bad_requests > 0, "a failing server: %s (%d asked of it)", error, bad_requests);
    CHECK(bad_requests <= 2, "asked once by each fetcher that began there, not for every chunk: %d", bad_requests);
    CHECK(steam_now_ms() - began < 2000, "without a wait: %u ms", (unsigned)(steam_now_ms() - began));
    check_files(dir, "a failing server");
    snprintf(plan->servers[0].host, sizeof(plan->servers[0].host), "%s", "good0.test");

    /* only some files (an update's) */
    pc5_format(dir, sizeof(dir), "%s/some", work);
    uint8_t todo[FILE_COUNT] = { 0 };
    todo[1] = 1;   /* a.bin */
    served_reset();
    r = run(&job, plan, todo, dir, error, sizeof(error));
    CHECK(!r && requests == (int)files[1].chunks && file_whole(dir, 1) && job->files_done == 1, "one file: %s %d", error,
          requests);

    /* the network gone for longer than a chunk's own tries last: waited out */
    steam_retry_ms = 1;
    fetch_wait_ms = 1;
    pc5_format(dir, sizeof(dir), "%s/outage", work);
    served_reset();
    outage = 60;
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r && requests > base_count, "an outage waited out: %d '%s' (%d requests)", r, error, requests);
    check_files(dir, "after an outage");

    /* gone for good: given up after some rounds, with the reason */
    pc5_format(dir, sizeof(dir), "%s/offline", work);
    served_reset();
    outage = INT_MAX;
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(r == DOWNLOAD_UNSERVED && strstr(error, "didn't come whole") && !job->cancel, "offline: %d '%s'", r, error);
    CHECK(requests >= FETCH_ROUNDS * 6, "only after %d rounds: %d requests", FETCH_ROUNDS, requests);

    /* Stop while waiting for the network */
    fetch_wait_ms = 60000;
    pc5_format(dir, sizeof(dir), "%s/stop-offline", work);
    served_reset();
    outage = INT_MAX;
    stop_later = 1;
    began = steam_now_ms();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(r == -1 && !strcmp(error, "Stopped.") && steam_now_ms() - began < 3000, "stopped while waiting: %d '%s' %u ms", r,
          error, (unsigned)(steam_now_ms() - began));
    if (!stop_later) pthread_join(stopper, NULL);

    /* only the 13th of 16 servers works: a fetcher doesn't ask the same six for ever */
    fetch_wait_ms = 1;
    plan->server_count = STEAM_SERVERS;
    for (int i = 0; i < STEAM_SERVERS; i++)
        snprintf(plan->servers[i].host, sizeof(plan->servers[i].host), i == 12 ? "good%d.test" : "bad.%d.test", i);
    pc5_format(dir, sizeof(dir), "%s/far-server", work);
    served_reset();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(!r, "a server past the first six: %d '%s' (%d requests)", r, error, requests);
    if (!r) check_files(dir, "from a far server");

    /* a fetcher that had to leave its server goes back to it */
    plan->server_count = 4;
    for (int i = 0; i < plan->server_count; i++)
        snprintf(plan->servers[i].host, sizeof(plan->servers[i].host), "good%d.test", i);
    snprintf(plan->servers[0].host, sizeof(plan->servers[0].host), "%s", "flaky.test");
    pc5_format(dir, sizeof(dir), "%s/flaky", work);
    served_reset();
    flaky_fails = 2;   /* once for each of the two fetchers that begin there */
    home_again_ms = 0;
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    home_again_ms = 60000;
    CHECK(!r && flaky_requests > 2, "a server gone back to: %d '%s' (%d asked of it)", r, error, flaky_requests);
    check_files(dir, "a flaky server");
    snprintf(plan->servers[0].host, sizeof(plan->servers[0].host), "%s", "good0.test");

    /* a fetcher's own error stops the rest at once and is the download's */
    pc5_format(dir, sizeof(dir), "%s/no-key", work);
    plan->app.depot_count = 1;   /* d/e.bin's depot has none */
    served_reset();
    began = steam_now_ms();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(r && strstr(error, "depot 22") && !job->cancel && steam_now_ms() - began < 3000, "a fetcher's error: %d '%s'", r,
          error);
    plan->app.depot_count = 2;

    /* a file that can't be made */
    pc5_format(dir, sizeof(dir), "%s/blocked", work);
    char blocker[PC5_PATH];
    pc5_mkdirs(dir);
    pc5_format(blocker, sizeof(blocker), "%s/d", dir);
    pc5_write_file(blocker, "x", 1);
    served_reset();
    r = run(&job, plan, NULL, dir, error, sizeof(error));
    CHECK(r == -1 && strstr(error, "couldn't make"), "a folder in the way, the console's own error: %d '%s'", r, error);

    free(job);
    for (int build = 0; build < 2; build++) {
        make_manifest(build * 2, build, DEPOT, GIDS[build][0]);
        make_manifest(build * 2 + 1, build, DLC_DEPOT, GIDS[build][1]);
    }
    whole_jobs(work);
    library();
    odd_manifests(work);
    free(plan);
    for (int i = 0; i < chunk_count; i++) free(bodies[i]);
    for (int i = 0; i < 4; i++) pc5_buf_free(&manifests[i].zip);
    for (int i = 0; i < 8; i++) pc5_buf_free(&answers[i]);
    printf("test_steam_download: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
