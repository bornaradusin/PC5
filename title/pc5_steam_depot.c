/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a Steam depot's content (pc5_steam_base.h): the content servers (GetServersForSteamPipe), a
 * depot's key and a manifest's request code through the CM, the manifest (a zip of sections: its
 * payload's files, chunk by chunk, names decrypted with the depot's key, then checked), and each chunk
 * fetched, decrypted (AES-256-ECB for the IV, then CBC), decompressed (VZa LZMA, VSZa zstd, or a zip)
 * and checked (Steam's Adler-32, or SHA-1). After Playden's src/steam/backend (cdn_client,
 * depot_manifest, depot_chunk; https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright
 * Playden contributors), written again in C for PC5. */
#include "pc5_steam_base.h"
#include <stdarg.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>

/* ---- servers --------------------------------------------------------------------------------- */

typedef struct Ranked {
    SteamServer s;
    int load, https;
} Ranked;

static int by_load(const void *a, const void *b)
{
    const Ranked *x = a, *y = b;
    if (x->https != y->https) return y->https - x->https;
    return x->load - y->load;
}

int steam_servers(SteamServer *servers, int max, char *error, size_t size)
{
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    Ranked ranked[64];
    int status = 0, n = 0;
    if (steam_net.get(steam_net.context, "https://api.steampowered.com/IContentServerDirectoryService/GetServersForSteamPipe/v1/?cell_id=0&format=json",
                      &buf, 512 * 1024, &status) ||
        status != 200 || pc5_buf_terminate(&buf) || pc5_json_parse(&json, (char *)buf.data, buf.len, 100000)) {
        snprintf(error, size, "%s", "Steam's content servers didn't answer. Try again later.");
        pc5_buf_free(&buf);
        pc5_json_free(&json);
        return -1;
    }
    uint32_t list = pc5_json_get(&json, pc5_json_get(&json, 0, "response"), "servers");
    for (uint32_t i = 0; list && n < 64; i++) {
        uint32_t s = pc5_json_item(&json, list, i);
        char type[32] = "", host[256] = "", vhost[256] = "", https[32] = "";
        if (!s) break;
        uint32_t t;
        if ((t = pc5_json_get(&json, s, "type"))) pc5_json_text(&json, t, type, sizeof(type));
        if ((t = pc5_json_get(&json, s, "host"))) pc5_json_text(&json, t, host, sizeof(host));
        if ((t = pc5_json_get(&json, s, "vhost"))) pc5_json_text(&json, t, vhost, sizeof(vhost));
        if ((t = pc5_json_get(&json, s, "https_support"))) pc5_json_text(&json, t, https, sizeof(https));
        if (strcmp(type, "SteamCache") && strcmp(type, "CDN")) continue;
        const char *h = vhost[0] ? vhost : host;
        int ok = h[0] != 0;
        for (const char *p = h; *p; p++)
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) ok = 0;
        if (!ok) continue;
        if (pc5_json_get(&json, s, "allowed_app_ids")) continue;   /* a server for some games only */
        pc5_copy(ranked[n].s.host, sizeof(ranked[n].s.host), h);
        /* Steam's own order is weighted_load's: the worldwide CDNs it keeps for last say load 0. */
        uint32_t weighed = pc5_json_get(&json, s, "weighted_load");
        ranked[n].load = (int)pc5_json_number(&json, weighed ? weighed : pc5_json_get(&json, s, "load"), 100);
        ranked[n].https = strcmp(https, "unavailable") != 0;
        n++;
    }
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    qsort(ranked, (size_t)n, sizeof(Ranked), by_load);
    int count = 0;
    for (int i = 0; i < n && count < max; i++)
        if (ranked[i].https) servers[count++] = ranked[i].s;   /* PC5 speaks HTTPS only */
    if (!count) snprintf(error, size, "%s", "Steam listed no content server PC5 can use.");
    return count ? count : -1;
}

/* ---- a depot's key and a manifest's code ------------------------------------------------------ */

typedef struct KeyAnswer {
    uint32_t depot;
    int eresult;
    uint8_t key[32];
    int have;
} KeyAnswer;

static int key_answer(void *context, const uint8_t *body, size_t size)
{
    KeyAnswer *k = context;
    PbReader r;
    PbField f;
    uint32_t depot = 0;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) k->eresult = (int)f.value;
        else if (f.field == 2 && f.wire == 0) depot = (uint32_t)f.value;
        else if (f.field == 3 && f.wire == 2 && f.size == 32) { memcpy(k->key, f.data, 32); k->have = 1; }
    }
    if (depot != k->depot) k->have = 0;
    return 1;
}

int steam_depot_key(Cm *cm, uint32_t app, uint32_t depot, uint8_t key[32], char *error, size_t size)
{
    Pc5Buf req = { 0 };
    KeyAnswer k;
    int eresult = 0;
    memset(&k, 0, sizeof(k));
    k.depot = depot;
    int failed = pb_varint(&req, 1, depot) || pb_varint(&req, 2, app) ||
                 cm_job(cm, EMSG_DEPOT_KEY, NULL, &req, key_answer, &k, &eresult, 20000);
    pc5_buf_free(&req);
    if (failed || k.eresult != 1 || !k.have) {
        snprintf(error, size, k.eresult == 15 ? "Steam refused part of the game (depot %u) to this account."
                                              : "Steam didn't give the key for part of the game (depot %u).",
                 depot);
        return k.eresult == 15 ? 1 : -1;
    }
    memcpy(key, k.key, 32);
    return 0;
}

static int code_answer(void *context, const uint8_t *body, size_t size)
{
    uint64_t *code = context;
    PbReader r;
    PbField f;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0)
        if (f.field == 1 && f.wire == 0) *code = f.value;
    return 1;
}

int steam_manifest_code(Cm *cm, uint32_t app, uint32_t depot, uint64_t gid, uint64_t *code, char *error, size_t size)
{
    Pc5Buf req = { 0 };
    int eresult = 0;
    *code = 0;
    int failed = pb_varint(&req, 1, app) || pb_varint(&req, 2, depot) || pb_varint(&req, 3, gid) ||
                 pb_string(&req, 4, "public") ||
                 cm_job(cm, EMSG_SERVICE_CALL, "ContentServerDirectory.GetManifestRequestCode#1", &req, code_answer, code,
                        &eresult, 20000);
    pc5_buf_free(&req);
    if (failed || eresult != 1 || !*code) {
        snprintf(error, size, "Steam didn't let PC5 download part of the game (depot %u).", depot);
        return eresult == 15 ? 1 : -1;
    }
    return 0;
}

/* ---- chunks ---------------------------------------------------------------------------------- */

int pc5_steam_chunk_decode(const uint8_t *in, size_t size, uint8_t *out, size_t expected)
{
    if (size >= 23 && !memcmp(in, "VSZa", 4) && !memcmp(in + size - 3, "zsv", 3)) {
        uint32_t declared = (uint32_t)in[size - 11] | (uint32_t)in[size - 10] << 8 | (uint32_t)in[size - 9] << 16 |
                            (uint32_t)in[size - 8] << 24;
        if (declared != expected || expected > (64u << 20)) return -1;
        long made = pc5_zstd_decompress(in + 8, size - 23, out, expected);
        return made == (long)expected ? 0 : -1;
    }
    if (size >= 22 && !memcmp(in, "VZa", 3) && !memcmp(in + size - 2, "zv", 2)) {
        uint32_t declared = (uint32_t)in[size - 6] | (uint32_t)in[size - 5] << 8 | (uint32_t)in[size - 4] << 16 |
                            (uint32_t)in[size - 3] << 24;
        if (declared != expected || expected > (64u << 20)) return -1;
        if (!expected) return 0;
        long made = pc5_lzma_raw(in + 7, in + 12, size - 22, out, expected);
        return made == (long)expected ? 0 : -1;
    }
    if (size >= 4 && !memcmp(in, "PK\x03\x04", 4)) {
        Pc5Buf plain = { 0 };
        int r = steam_unzip_first(in, size, expected, &plain);
        int ok = !r && plain.len == expected;
        if (ok) memcpy(out, plain.data, expected);
        pc5_buf_free(&plain);
        return ok ? 0 : -1;
    }
    return -1;
}

typedef struct Collect {
    Pc5Buf *buf;
    size_t cap;
    volatile int *cancel;
} Collect;

static int collect_write(void *context, const void *data, size_t size)
{
    Collect *c = context;
    if (c->buf->len + size > c->cap) return -1;
    return pc5_buf_put(c->buf, data, size);
}

static int collect_stop(void *context)
{
    Collect *c = context;
    return c->cancel && *c->cancel;
}

/* GET url into out (at most cap bytes): 0 a 200, 1 a 404, -1 otherwise; *status the HTTP status
 * (0 when none came) when asked for. */
static int fetch_status(const char *url, Pc5Buf *out, size_t cap, volatile int *cancel, int *status)
{
    Collect c = { out, cap, cancel };
    Pc5Sink sink = { &c, NULL, collect_write, collect_stop };
    int got = 0;
    out->len = 0;
    int failed = steam_net.download(steam_net.context, url, &sink, &got);
    if (status) *status = got;
    if (failed) return -1;
    return got == 200 ? 0 : got == 404 ? 1 : -1;
}

static int fetch(const char *url, Pc5Buf *out, size_t cap, volatile int *cancel)
{
    return fetch_status(url, out, cap, cancel, NULL);
}

uint64_t steam_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

int steam_retry_ms = 1000;

int steam_chunk_fetch(const SteamServer *servers, int server_count, int *server, uint32_t depot, const SteamChunk *chunk,
                      const uint8_t key[32], uint8_t *out, volatile int *cancel, SteamTimes *times, char *error,
                      size_t size)
{
    char hex[41], url[512];
    int first = *server;
    Pc5Buf body = { 0 };
    uint8_t *plain = pc5_alloc((size_t)chunk->compressed + 32);
    int attempts = server_count < 2 ? 3 * server_count : STEAM_CHUNK_TRIES;
    steam_hex(chunk->sha, 20, hex);
    if (!plain) {
        snprintf(error, size, "%s", "Out of memory.");
        return -1;
    }
    for (int attempt = 0; attempt < attempts && !(cancel && *cancel); attempt++) {
        /* another server is asked at once; after that, a growing wait */
        int at_once = !attempt || (attempt == 1 && server_count > 1);
        if (!at_once && steam_sleep_ms(steam_retry_ms << (attempt < 3 ? attempt : 3), cancel)) break;
        int asking = (first + attempt) % server_count;
        snprintf(url, sizeof(url), "https://%s/depot/%u/chunk/%s", servers[asking].host, depot, hex);
        uint64_t asked = steam_now_ms();
        int got = fetch(url, &body, (size_t)chunk->compressed + 4096, cancel);
        uint64_t came = steam_now_ms();
        if (times) times->network += came - asked;
        if (got) continue;
        if (body.len > (size_t)chunk->compressed + 16) {
            /* room for what came, whatever the manifest said */
            uint8_t *grown = pc5_realloc(plain, body.len + 32);
            if (!grown) break;
            plain = grown;
        }
        long n = pc5_steam_symmetric_decrypt(key, body.data, body.len, plain);
        if (n < 0 || pc5_steam_chunk_decode(plain, (size_t)n, out, chunk->original)) continue;
        if (chunk->crc) {
            if (pc5_steam_adler0(out, chunk->original) != chunk->crc) continue;
        } else {
            uint8_t digest[20];
            steam_sha1(out, chunk->original, digest);
            if (memcmp(digest, chunk->sha, 20)) continue;
        }
        if (times) times->unpack += steam_now_ms() - came;
        pc5_buf_free(&body);
        pc5_free(plain);
        *server = asking;
        return 0;
    }
    pc5_buf_free(&body);
    pc5_free(plain);
    snprintf(error, size, "%s", (cancel && *cancel) ? "Stopped." : "A part of the game didn't come whole from Steam. Try again later.");
    return -1;
}

/* ---- manifests ------------------------------------------------------------------------------- */

void steam_manifest_free(SteamManifest *m)
{
    for (uint32_t i = 0; i < m->file_count; i++) pc5_free(m->files[i].path);
    pc5_free(m->files);
    pc5_free(m->chunks);
    memset(m, 0, sizeof(*m));
}

/* A file's name cleaned: '\' as '/', no "." parts. 0, or -1 when it isn't a plain relative path. */
static int clean_path(const char *raw, size_t n, char *out, size_t size)
{
    size_t at = 0;
    const char *p = raw, *end = raw + n;
    while (p < end) {
        const char *part = p;
        while (p < end && *p != '/' && *p != '\\') p++;
        size_t len = (size_t)(p - part);
        if (p < end) p++;
        if (!len || (len == 1 && part[0] == '.')) continue;
        if (len == 2 && part[0] == '.' && part[1] == '.') return -1;
        for (size_t i = 0; i < len; i++)
            if ((unsigned char)part[i] < 0x20 || part[i] == ':' || part[i] == 0x7f) return -1;
        if (at + len + 2 > size) return -1;
        if (at) out[at++] = '/';
        memcpy(out + at, part, len);
        at += len;
    }
    out[at] = 0;
    return 0;
}

static int add_file(SteamManifest *m)
{
    if (m->file_count == m->file_cap) {
        uint32_t cap = m->file_cap ? m->file_cap * 2 : 256;
        SteamFile *grown = pc5_realloc(m->files, sizeof(SteamFile) * cap);
        if (!grown) return -1;
        m->files = grown;
        m->file_cap = cap;
    }
    memset(&m->files[m->file_count], 0, sizeof(SteamFile));
    return (int)m->file_count++;
}

static int add_chunk(SteamManifest *m)
{
    if (m->chunk_count == m->chunk_cap) {
        uint32_t cap = m->chunk_cap ? m->chunk_cap * 2 : 1024;
        SteamChunk *grown = pc5_realloc(m->chunks, sizeof(SteamChunk) * cap);
        if (!grown) return -1;
        m->chunks = grown;
        m->chunk_cap = cap;
    }
    memset(&m->chunks[m->chunk_count], 0, sizeof(SteamChunk));
    return (int)m->chunk_count++;
}

static int by_offset(const void *a, const void *b)
{
    const SteamChunk *x = a, *y = b;
    return x->offset < y->offset ? -1 : x->offset > y->offset;
}

/* read_payload's refusal: which check, and the file (its place in the list, and its name when
 * there is one) into why. -1. */
static int payload_refused(char *why, size_t size, uint32_t index, const char *name, const char *fmt, ...)
{
    char what[192], shown[201];
    size_t n = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof(what), fmt, ap);
    va_end(ap);
    /* the name as it is, but for bytes that aren't text */
    for (; name && name[n] && n + 1 < sizeof(shown); n++)
        shown[n] = (unsigned char)name[n] < 0x20 || name[n] == 0x7f ? '?' : name[n];
    shown[n] = 0;
    if (n) snprintf(why, size, "file %u (%s): %s", (unsigned)index, shown, what);
    else snprintf(why, size, "file %u: %s", (unsigned)index, what);
    return -1;
}

/* The payload's mappings into m: 0, or -1 with which check refused it in why (size bytes). As
 * Steam's manifests (SteamKit's ContentManifestPayload) have them: a file's chunks each written
 * at its offset into the file made at its size, so a part no chunk covers stays zeros (a file of
 * zeros has none), and chunks may come in any order. */
static int read_payload(SteamManifest *m, const uint8_t *data, size_t size, uint32_t depot, int encrypted,
                        const uint8_t key[32], char *why, size_t why_size)
{
    PbReader r;
    PbField f;
    uint32_t index = 0;
    pb_reader(&r, data, size);
    int got;
    for (; (got = pb_next(&r, &f)) > 0; index += f.field == 1 && f.wire == 2) {
        if (f.field != 1 || f.wire != 2) continue;
        PbReader map;
        PbField g;
        const uint8_t *name = NULL;
        size_t name_size = 0;
        uint64_t file_size = 0;
        uint32_t flags = 0;
        uint8_t sha[20] = { 0 };
        int link = 0, inner;
        uint32_t chunk_first = m->chunk_count, chunk_count = 0;
        pb_reader(&map, f.data, f.size);
        while ((inner = pb_next(&map, &g)) > 0) {
            if (g.field == 1 && g.wire == 2) { name = g.data; name_size = g.size; }
            else if (g.field == 2 && g.wire == 0) file_size = g.value;
            else if (g.field == 3 && g.wire == 0) flags = (uint32_t)g.value;
            else if (g.field == 5 && g.wire == 2 && g.size == 20) memcpy(sha, g.data, 20);
            else if (g.field == 7 && g.wire == 2 && g.size) link = 1;
            else if (g.field == 6 && g.wire == 2) {
                PbReader c;
                PbField h;
                int k = add_chunk(m);
                if (k < 0) return payload_refused(why, why_size, index, NULL, "out of memory for its chunks");
                SteamChunk *ch = &m->chunks[k];
                int have_sha = 0;
                pb_reader(&c, g.data, g.size);
                while (pb_next(&c, &h) > 0) {
                    if (h.field == 1 && h.wire == 2 && h.size == 20) { memcpy(ch->sha, h.data, 20); have_sha = 1; }
                    else if (h.field == 2 && h.wire == 5) ch->crc = (uint32_t)h.value;
                    else if (h.field == 3 && h.wire == 0) ch->offset = h.value;
                    else if (h.field == 4 && h.wire == 0) ch->original = (uint32_t)h.value;
                    else if (h.field == 5 && h.wire == 0) ch->compressed = (uint32_t)h.value;
                }
                /* A chunk of no bytes has nothing to write: left out. */
                if (!ch->original) {
                    m->chunk_count--;
                    continue;
                }
                if (!have_sha) return payload_refused(why, why_size, index, NULL, "chunk %u has no 20-byte id", (unsigned)chunk_count);
                if (!ch->compressed)
                    return payload_refused(why, why_size, index, NULL, "chunk %u has %u bytes but none to fetch",
                                           (unsigned)chunk_count, (unsigned)ch->original);
                if (ch->original > (64u << 20))
                    return payload_refused(why, why_size, index, NULL, "chunk %u has %u bytes, more than 64 MB",
                                           (unsigned)chunk_count, (unsigned)ch->original);
                chunk_count++;
            }
        }
        if (inner < 0) return payload_refused(why, why_size, index, NULL, "its entry is cut short");
        if (!name || link) {
            m->chunk_count = chunk_first;   /* links aren't made */
            continue;
        }
        char raw[2048 + 1], path[2048];
        size_t raw_size = name_size;
        if (encrypted) {
            uint8_t cipher[2048], plain[2048];
            long n = steam_unbase64((const char *)name, name_size, cipher, sizeof(cipher));
            if (n <= 0)
                return payload_refused(why, why_size, index, NULL, "its encrypted name (%zu bytes) isn't base64 of at most %zu bytes",
                                       name_size, sizeof(cipher));
            long p = pc5_steam_symmetric_decrypt(key, cipher, (size_t)n, plain);
            if (p < 0) return payload_refused(why, why_size, index, NULL, "its name doesn't decrypt with the depot's key (%ld bytes)", n);
            while (p && !plain[p - 1]) p--;
            memcpy(raw, plain, (size_t)p);
            raw_size = (size_t)p;
        } else {
            if (name_size >= sizeof(path))
                return payload_refused(why, why_size, index, NULL, "its name has %zu bytes, more than %zu", name_size, sizeof(path) - 1);
            memcpy(raw, name, name_size);
        }
        raw[raw_size] = 0;
        if (clean_path(raw, raw_size, path, sizeof(path)))
            return payload_refused(why, why_size, index, raw, "its name isn't a plain relative path (\"..\", a control character or "
                                                              "':' in it, or too long)");
        if (!path[0]) {
            m->chunk_count = chunk_first;
            continue;   /* the root folder */
        }
        int i = add_file(m);
        if (i < 0 || !(m->files[i].path = pc5_alloc(strlen(path) + 1)))
            return payload_refused(why, why_size, index, path, "out of memory for the list");
        SteamFile *file = &m->files[i];
        strcpy(file->path, path);
        file->size = file_size;
        file->directory = (flags & 64) != 0;
        file->depot = depot;
        memcpy(file->sha, sha, 20);
        file->first_chunk = chunk_first;
        file->chunks = chunk_count;
        if (file->directory) continue;
        /* Each chunk inside the file: written at its offset, one past its end would make the file
         * longer than Steam says. The same chunk listed twice at one offset is fetched once. */
        qsort(m->chunks + chunk_first, chunk_count, sizeof(SteamChunk), by_offset);
        uint32_t kept = 0;
        for (uint32_t k = 0; k < chunk_count; k++) {
            const SteamChunk *ch = &m->chunks[chunk_first + k], *last = kept ? &m->chunks[chunk_first + kept - 1] : NULL;
            if (last && last->offset == ch->offset && !memcmp(last->sha, ch->sha, 20)) continue;
            if (kept != k) m->chunks[chunk_first + kept] = *ch;
            kept++;
        }
        m->chunk_count = chunk_first + kept;
        file->chunks = chunk_count = kept;
        for (uint32_t k = 0; k < chunk_count; k++) {
            const SteamChunk *ch = &m->chunks[chunk_first + k];
            if (ch->offset > file_size || ch->original > file_size - ch->offset)
                return payload_refused(why, why_size, index, path, "a chunk at %llu, %u bytes, ends past its %llu bytes",
                                       (unsigned long long)ch->offset, (unsigned)ch->original, (unsigned long long)file_size);
        }
    }
    if (got < 0) return payload_refused(why, why_size, index, NULL, "the list is cut short there");
    return 0;
}

/* A manifest as a server gives it (a zip) into m, its names decrypted with key: 0, or -1 when it
 * isn't depot's manifest gid, whole; why (size bytes) then says which check refused it (for the
 * log). */
static int manifest_read(SteamManifest *m, const uint8_t *zip, size_t zip_size, uint32_t depot, uint64_t gid,
                         const uint8_t key[32], char *why, size_t why_size)
{
    Pc5Buf plain = { 0 };
    int result = -1;
    snprintf(why, why_size, "%s", "unzip");
    if (steam_unzip_first(zip, zip_size, 128u << 20, &plain)) goto out;
    snprintf(why, why_size, "%s", "sections");
    /* the sections: payload, metadata, signature (not checked), the end */
    const uint8_t *p = plain.data, *end = plain.data + plain.len, *payload = NULL, *meta = NULL;
    size_t payload_size = 0, meta_size = 0;
    int ok = 0;
    while (end - p >= 4) {
        uint32_t magic = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        p += 4;
        if (magic == 0x32C415ABu) { ok = 1; break; }
        if (end - p < 4) break;
        uint32_t n = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        p += 4;
        if (n > (size_t)(end - p)) break;
        if (magic == 0x71F617D0u && !payload) { payload = p; payload_size = n; }
        else if (magic == 0x1F4812BEu && !meta) { meta = p; meta_size = n; }
        else if (magic != 0x1B81B817u) break;
        p += n;
    }
    if (!ok || !payload || !meta) goto out;
    snprintf(why, why_size, "%s", "not this depot's");
    PbReader r;
    PbField f;
    uint32_t meta_depot = 0;
    uint64_t meta_gid = 0;
    int encrypted = 0;
    pb_reader(&r, meta, meta_size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) meta_depot = (uint32_t)f.value;
        else if (f.field == 2 && f.wire == 0) meta_gid = f.value;
        else if (f.field == 4 && f.wire == 0) encrypted = f.value != 0;
    }
    if (meta_depot != depot || meta_gid != gid) goto out;
    uint32_t files_before = m->file_count, chunks_before = m->chunk_count;
    char list_why[384] = "";
    if (read_payload(m, payload, payload_size, depot, encrypted, key, list_why, sizeof(list_why))) {
        snprintf(why, why_size, "file list: %s", list_why);
        for (uint32_t i = files_before; i < m->file_count; i++) pc5_free(m->files[i].path);
        m->file_count = files_before;
        m->chunk_count = chunks_before;
        goto out;
    }
    result = 0;
    why[0] = 0;
out:
    pc5_buf_free(&plain);
    return result;
}

int steam_manifest_load(SteamManifest *m, const char *path, uint32_t depot, uint64_t gid, const uint8_t key[32])
{
    Pc5Buf zip = { 0 };
    char why[512] = "";
    int read = pc5_read_file(path, &zip, 64u << 20), result = read ? -1 : manifest_read(m, zip.data, zip.len, depot, gid, key, why, sizeof(why));
    /* A kept list refused is fetched again: why, for the log. */
    if (!read && result) steam_say("PC5 Steam file list kept for depot %u refused: %s", depot, why);
    pc5_buf_free(&zip);
    return result;
}

int steam_manifest_add(SteamManifest *m, const SteamServer *servers, int server_count, uint32_t depot, uint64_t gid,
                       uint64_t code, const uint8_t key[32], const char *keep, volatile int *cancel, char *error,
                       size_t size)
{
    Pc5Buf zip = { 0 };
    int attempts = server_count * 2 < 4 ? 4 : server_count * 2 > 6 ? 6 : server_count * 2;
    for (int attempt = 0; attempt < attempts; attempt++) {
        char url[512];
        if (attempt && steam_sleep_ms(1000 << (attempt < 3 ? attempt : 3), cancel)) break;
        snprintf(url, sizeof(url), "https://%s/depot/%u/manifest/%llu/5/%llu", servers[attempt % server_count].host, depot,
                 (unsigned long long)gid, (unsigned long long)code);
        /* Each refusal said: X-Plane 12's list never came (#1133), and nothing told why. */
        int status = 0;
        if (fetch_status(url, &zip, 64u << 20, cancel, &status)) {
            if (!(cancel && *cancel))
                steam_say("PC5 Steam file list for depot %u not fetched from %s: status=%d, %zu bytes%s", depot,
                          servers[attempt % server_count].host, status, zip.len,
                          zip.len + (1u << 20) > (64u << 20) ? " (over 64 MB)" : "");
            continue;
        }
        char why[512];
        if (manifest_read(m, zip.data, zip.len, depot, gid, key, why, sizeof(why))) {
            steam_say("PC5 Steam file list for depot %u from %s refused: %s, %zu bytes", depot,
                      servers[attempt % server_count].host, why, zip.len);
            continue;
        }
        if (keep) steam_write_whole(keep, zip.data, zip.len);   /* not kept: asked for again */
        pc5_buf_free(&zip);
        return 0;
    }
    pc5_buf_free(&zip);
    if (cancel && *cancel) snprintf(error, size, "%s", "Stopped.");
    else snprintf(error, size, "The game's file list (depot %u) didn't come from Steam. Try again later.", depot);
    return -1;
}
