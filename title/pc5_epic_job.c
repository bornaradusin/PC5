/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: background download & verification job for Epic Games Store (pc5_epic.h). */
#include "pc5_epic.h"
#include "pc5_gog.h"
#include "pc5_json.h"

#include "mbedtls/sha1.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct Pc5EpicJob {
    Pc5EpicGame game;
    char install_dir[PC5_PATH];
    pthread_mutex_t lock;
    pthread_t thread;
    atomic_int cancel;
    Pc5EpicStatus status;
};

static void set_error(Pc5EpicJob *job, const char *msg, int signed_out)
{
    pthread_mutex_lock(&job->lock);
    job->status.phase = atomic_load(&job->cancel) ? PC5_EPIC_CANCELLED : PC5_EPIC_FAILED;
    job->status.signed_out = signed_out;
    pc5_copy(job->status.error, sizeof(job->status.error), msg);
    pthread_mutex_unlock(&job->lock);
}

static void sanitize_folder_name(const char *title, char *out, size_t size)
{
    size_t j = 0;
    for (const char *p = title; *p && j + 1 < size; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || strchr("<>:\"/\\|?*", (char)c)) continue;
        out[j++] = (char)c;
    }
    while (j && (out[j - 1] == ' ' || out[j - 1] == '.')) j--;
    if (!j) { pc5_copy(out, size, "EpicGame"); return; }
    out[j] = 0;
}

/* A download's body kept in memory: at most cap bytes (0: no limit). Stopped when the job is
 * cancelled, or when stop is set (another chunk failed). */
typedef struct BufSinkCtx {
    Pc5Buf *buf;
    atomic_int *cancel;
    size_t cap;
    const atomic_int *stop;
} BufSinkCtx;

static int buf_sink_write(void *ctx, const void *data, size_t size)
{
    BufSinkCtx *s = ctx;
    if (s->cancel && atomic_load(s->cancel)) return -1;
    if (s->cap && size > s->cap - (s->buf->len < s->cap ? s->buf->len : s->cap)) return -1;
    return pc5_buf_put(s->buf, data, size);
}

static int buf_sink_stop(void *ctx)
{
    BufSinkCtx *s = ctx;
    return (s->cancel && atomic_load(s->cancel)) || (s->stop && atomic_load(s->stop));
}

/* Epic's CDNs for the build: each manifest entry's address (with its query) and its folder, the
 * chunks' base. Epic lists the same build on several CDNs; the first is the one it prefers. */
enum { EPIC_CDNS = 4 };
typedef struct EpicCdns {
    char manifest[EPIC_CDNS][2048];
    char base[EPIC_CDNS][1024];
    int count;
} EpicCdns;

static int fetch_manifest_urls(const Pc5EpicGame *g, const char *bearer, EpicCdns *cdns, char *error, size_t esize)
{
    const Pc5EpicHttp *http = pc5_epic_http();
    char api[512];
    memset(cdns, 0, sizeof(*cdns));
    if (pc5_format(api, sizeof(api),
                   "https://launcher-public-service-prod06.ol.epicgames.com/launcher/api/public/assets/v2/platform/"
                   "Windows/namespace/%s/catalogItem/%s/app/%s/label/Live",
                   g->ns, g->catalog_item_id, g->app_name)) {
        snprintf(error, esize, "Invalid game identifier.");
        return -1;
    }
    Pc5Buf resp = { 0 };
    int status = 0;
    if (!http->get || http->get(http->context, api, bearer, &resp, 512 * 1024, &status) || status != 200) {
        pc5_buf_free(&resp);
        snprintf(error, esize, "Couldn't get Epic manifest info (%d).", status);
        return -1;
    }

    Pc5Json json;
    if (!pc5_json_parse(&json, (const char *)resp.data, resp.len, 4096)) {
        uint32_t elems = pc5_json_get(&json, 0, "elements");
        uint32_t el = elems && json.tokens[elems].type == PC5_JSON_ARRAY ? pc5_json_item(&json, elems, 0) : 0;
        uint32_t mans = el ? pc5_json_get(&json, el, "manifests") : 0;
        uint32_t n = mans && json.tokens[mans].type == PC5_JSON_ARRAY ? json.tokens[mans].children : 0;
        for (uint32_t mi = 0; mi < n && cdns->count < EPIC_CDNS; mi++) {
            uint32_t m0 = pc5_json_item(&json, mans, mi);
            char uri[1024] = "";
            uint32_t un = m0 ? pc5_json_get(&json, m0, "uri") : 0;
            if (!un || pc5_json_text(&json, un, uri, sizeof(uri)) || !uri[0]) continue;
            /* Append queryParams if present */
            Pc5Buf full = { 0 };
            pc5_buf_puts(&full, uri);
            uint32_t qp = pc5_json_get(&json, m0, "queryParams");
            if (qp && json.tokens[qp].type == PC5_JSON_ARRAY) {
                int first = strchr(uri, '?') == NULL;
                for (uint32_t qi = 0; qi < json.tokens[qp].children; qi++) {
                    uint32_t q = pc5_json_item(&json, qp, qi);
                    char k[128] = "", v[512] = "";
                    uint32_t kn = q ? pc5_json_get(&json, q, "name") : 0;
                    uint32_t vn = q ? pc5_json_get(&json, q, "value") : 0;
                    if (kn && vn && !pc5_json_text(&json, kn, k, sizeof(k)) && !pc5_json_text(&json, vn, v, sizeof(v))) {
                        pc5_buf_printf(&full, "%c%s=%s", first ? '?' : '&', k, v);
                        first = 0;
                    }
                }
            }
            char *sl = strrchr(uri, '/');
            int c = cdns->count;
            if (sl && !pc5_buf_terminate(&full) && full.len < sizeof(cdns->manifest[c])) {
                *sl = 0;   /* base CDN URL = URI up to last '/' */
                pc5_copy(cdns->manifest[c], sizeof(cdns->manifest[c]), (const char *)full.data);
                pc5_copy(cdns->base[c], sizeof(cdns->base[c]), uri);
                if (cdns->base[c][0]) cdns->count++;
            }
            pc5_buf_free(&full);
        }
        pc5_json_free(&json);
    }
    pc5_buf_free(&resp);
    if (!cdns->count) snprintf(error, esize, "Epic manifest URL was missing from the server response.");
    return cdns->count ? 0 : -1;
}

/* A file's SHA-1 against Epic's, read a piece at a time: 1 when it matches, 0 when it doesn't, -1
 * when it can't be read. The whole file was read into memory once, and any file over 256 MB
 * failed "Epic's SHA-1 check" without being looked at (#1089: Rocket League and Trackmania). */
static int file_sha1_matches(const char *path, const uint8_t expected[20])
{
    enum { PIECE = 1u << 20 };
    FILE *fp = fopen(path, "rb");
    uint8_t *piece = fp ? pc5_alloc(PIECE) : NULL;
    uint8_t got[20];
    int result = -1;
    if (piece) {
        mbedtls_sha1_context sha;
        size_t n;
        mbedtls_sha1_init(&sha);
        int failed = mbedtls_sha1_starts(&sha);
        while (!failed && (n = fread(piece, 1, PIECE, fp)) > 0) failed = mbedtls_sha1_update(&sha, piece, n);
        if (!failed && !ferror(fp) && !mbedtls_sha1_finish(&sha, got)) result = memcmp(got, expected, 20) == 0;
        mbedtls_sha1_free(&sha);
    }
    pc5_free(piece);
    if (fp) fclose(fp);
    return result;
}

/* ---- the chunks, several fetched at once ------------------------------------------------------ */

/* The game's chunks come on several connections at once, as Steam's do (pc5_steam_job.c): one
 * after the other, a chunk's round trip and its CDN's pace per connection held each download to
 * about 1 MB/s (#1089). Fetchers take the chunks in the order the files are written, each into a
 * slot of a ring; the job's thread writes them from the ring in that order, so each file is still
 * written front to back and its SHA-1 worked out as it goes. A fetcher waits while the ring is
 * full: memory stays at the ring's slots and the fetchers' compressed bodies. */
enum {
    EPIC_FETCHERS = 8,              /* chunks on their way at once, each on a connection of its own */
    EPIC_RING_MEMORY = 16 << 20,    /* decoded chunks held at once, at most (Epic's are 1 MiB) */
    EPIC_RING_MAX = 2 * EPIC_FETCHERS,
    EPIC_CHUNK_TRIES = 5,           /* a chunk's tries, over Epic's CDNs, before the download fails */
    EPIC_WINDOW = 1 << 20,          /* a chunk's size when the manifest doesn't say */
};
int pc5_epic_retry_ms = 1000;       /* the first wait before a chunk is asked again (tests shorten it) */
int pc5_epic_fetchers = EPIC_FETCHERS;   /* at most EPIC_FETCHERS (a test measures 1 against them) */

typedef struct EpicSlot {
    uint8_t *data;
    size_t len;
    uint32_t ready;                 /* the order's place + 1 of the chunk in it, 0 while none */
} EpicSlot;

typedef struct EpicFetch {
    Pc5EpicJob *job;
    const Pc5EpicManifest *m;
    const EpicCdns *cdns;
    const uint32_t *order;          /* the chunks in the order they are written (repeats allowed) */
    uint32_t count;
    uint32_t next, consumed;        /* the next place to fetch; places the writer is done with */
    EpicSlot *slots;
    uint32_t slot_count;
    size_t slot_size;
    pthread_mutex_t lock;           /* next, consumed, slots' ready, running, error */
    pthread_cond_t moved;
    atomic_int stop;                /* the first error, or the job done */
    int running;
    char error[PC5_ERROR];
} EpicFetch;

static int epic_sleep_ms(int ms, atomic_int *cancel, const atomic_int *stop)
{
    while (ms > 0) {
        if (atomic_load(cancel) || atomic_load(stop)) return -1;
        int step = ms > 100 ? 100 : ms;
        struct timespec t = { 0, (long)step * 1000000L };
        nanosleep(&t, NULL);
        ms -= step;
    }
    return 0;
}

static void epic_wait(EpicFetch *d)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += 100 * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&d->moved, &d->lock, &until);
}

/* The first error is the download's and stops the others. */
static void epic_fetch_failed(EpicFetch *d, const char *error)
{
    pthread_mutex_lock(&d->lock);
    if (!d->error[0]) pc5_copy(d->error, sizeof(d->error), error);
    atomic_store(&d->stop, 1);
    pthread_cond_broadcast(&d->moved);
    pthread_mutex_unlock(&d->lock);
}

/* Chunk ci fetched and decoded into out (asked of CDN *cdn first, which comes back as the one that
 * served it), tried again on another CDN at once and then after a growing wait: its length, or -1
 * with why. Epic's zlib stream (Adler-32) and the chunk's own SHA-1, where it has one, are checked
 * in pc5_epic_chunk_decode(). */
static long epic_chunk_fetch(EpicFetch *d, uint32_t ci, int *cdn, Pc5Buf *raw, uint8_t *out, char *error, size_t esize)
{
    const Pc5EpicHttp *http = pc5_epic_http();
    const Pc5EpicChunk *ch = &d->m->chunks[ci];
    atomic_int *cancel = &d->job->cancel;
    char cpath[256], url[1400];
    int corrupt = 0;
    if (pc5_epic_chunk_path(d->m, ch, cpath, sizeof(cpath))) {
        snprintf(error, esize, "Chunk URL is too long.");
        return -1;
    }
    int cdns = d->cdns->count, first = *cdn;
    for (int attempt = 0; attempt < EPIC_CHUNK_TRIES; attempt++) {
        /* another CDN is asked at once; after that, a growing wait */
        int at_once = !attempt || (attempt == 1 && cdns > 1);
        if (!at_once && epic_sleep_ms(pc5_epic_retry_ms << (attempt < 3 ? attempt : 3), cancel, &d->stop)) break;
        if (atomic_load(cancel) || atomic_load(&d->stop)) break;
        int asking = (first + attempt) % cdns;
        if (pc5_format(url, sizeof(url), "%s/%s", d->cdns->base[asking], cpath)) {
            snprintf(error, esize, "Chunk URL is too long.");
            return -1;
        }
        raw->len = 0;
        BufSinkCtx s = { raw, cancel, d->slot_size + (size_t)ch->file_size + (64u << 10), &d->stop };
        Pc5Sink sink = { &s, NULL, buf_sink_write, buf_sink_stop };
        int st = 0;
        if (http->download(http->context, url, NULL, NULL, &sink, &st) || st != 200) {
            corrupt = 0;
            continue;
        }
        long dec = pc5_epic_chunk_decode(raw->data, raw->len, out, d->slot_size);
        if (dec < 0) {
            corrupt = 1;
            continue;
        }
        *cdn = asking;
        return dec;
    }
    if (atomic_load(cancel)) snprintf(error, esize, "Cancelled.");
    else if (corrupt) snprintf(error, esize, "A downloaded Epic chunk was corrupted.");
    else snprintf(error, esize, "Couldn't download a game chunk from Epic.");
    return -1;
}

static void *epic_fetch_main(void *arg)
{
    EpicFetch *d = arg;
    Pc5Buf raw = { 0 };
    int cdn = 0;   /* Epic's first choice, then whichever served the last chunk */
    char error[PC5_ERROR];
    for (;;) {
        pthread_mutex_lock(&d->lock);
        while (!atomic_load(&d->stop) && !atomic_load(&d->job->cancel) && d->next < d->count &&
               d->next >= d->consumed + d->slot_count)
            epic_wait(d);
        int go = !atomic_load(&d->stop) && !atomic_load(&d->job->cancel) && d->next < d->count;
        uint32_t at = go ? d->next++ : 0;
        pthread_mutex_unlock(&d->lock);
        if (!go) break;
        EpicSlot *slot = &d->slots[at % d->slot_count];
        long n = epic_chunk_fetch(d, d->order[at], &cdn, &raw, slot->data, error, sizeof(error));
        if (n < 0) {
            epic_fetch_failed(d, error);
            break;
        }
        pthread_mutex_lock(&d->lock);
        slot->len = (size_t)n;
        slot->ready = at + 1;
        pthread_cond_broadcast(&d->moved);
        pthread_mutex_unlock(&d->lock);
    }
    pc5_buf_free(&raw);
    pthread_mutex_lock(&d->lock);
    d->running--;
    pthread_cond_broadcast(&d->moved);
    pthread_mutex_unlock(&d->lock);
    return NULL;
}

/* The chunk at place at, once fetched: its slot, or NULL with why (cancelled, or a fetch failed). */
static const EpicSlot *epic_take(EpicFetch *d, uint32_t at, char *error, size_t esize)
{
    EpicSlot *slot = &d->slots[at % d->slot_count];
    const EpicSlot *got = NULL;
    pthread_mutex_lock(&d->lock);
    for (;;) {
        if (atomic_load(&d->job->cancel)) { snprintf(error, esize, "Cancelled."); break; }
        if (d->error[0]) { pc5_copy(error, esize, d->error); break; }
        if (slot->ready == at + 1) { got = slot; break; }
        if (!d->running) { snprintf(error, esize, "Couldn't download a game chunk from Epic."); break; }
        epic_wait(d);
    }
    pthread_mutex_unlock(&d->lock);
    return got;
}

/* The writer is done with place at: its slot is free for the fetchers. */
static void epic_give_back(EpicFetch *d, uint32_t at)
{
    pthread_mutex_lock(&d->lock);
    d->consumed = at + 1;
    pthread_cond_broadcast(&d->moved);
    pthread_mutex_unlock(&d->lock);
}

/* ---- the job ---------------------------------------------------------------------------------- */

static void *epic_job_main(void *arg)
{
    Pc5EpicJob *job = arg;
    const Pc5EpicHttp *http = pc5_epic_http();
    size_t bearer_size = 16400;
    char *bearer = pc5_alloc(bearer_size);
    char error[PC5_ERROR] = "";
    int signed_out = 0;

    if (!bearer) { set_error(job, "Out of memory.", 0); return NULL; }
    if (pc5_epic_bearer(bearer, bearer_size, &signed_out, error, sizeof(error))) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        set_error(job, error, signed_out);
        return NULL;
    }

    EpicCdns *cdns = pc5_alloc(sizeof(*cdns));
    if (!cdns) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        set_error(job, "Out of memory.", 0);
        return NULL;
    }
    if (fetch_manifest_urls(&job->game, bearer, cdns, error, sizeof(error))) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        pc5_free(cdns);
        set_error(job, error, 0);
        return NULL;
    }
    memset(bearer, 0, bearer_size);
    pc5_free(bearer);
    if (atomic_load(&job->cancel)) { pc5_free(cdns); set_error(job, "Cancelled.", 0); return NULL; }

    /* Download manifest binary, from the next CDN when one doesn't give it */
    Pc5Buf mbuf = { 0 };
    int got_manifest = 0;
    for (int c = 0; c < cdns->count && !got_manifest && !atomic_load(&job->cancel); c++) {
        mbuf.len = 0;
        BufSinkCtx msink = { &mbuf, &job->cancel, 0, NULL };
        Pc5Sink sink = { &msink, NULL, buf_sink_write, NULL };
        int status = 0;
        got_manifest = http->download && !http->download(http->context, cdns->manifest[c], NULL, NULL, &sink, &status) &&
                       status == 200;
    }
    if (!got_manifest) {
        pc5_buf_free(&mbuf);
        pc5_free(cdns);
        set_error(job, atomic_load(&job->cancel) ? "Cancelled." : "Couldn't download the Epic manifest.", 0);
        return NULL;
    }

    Pc5EpicManifest m;
    if (pc5_epic_manifest_parse(mbuf.data, mbuf.len, &m, error, sizeof(error))) {
        pc5_buf_free(&mbuf);
        pc5_free(cdns);
        set_error(job, error, 0);
        return NULL;
    }
    pc5_buf_free(&mbuf);

    /* Create target folder */
    char safe[PC5_NAME], folder[PC5_PATH], meta_dir[PC5_PATH];
    sanitize_folder_name(job->game.title[0] ? job->game.title : job->game.app_name, safe, sizeof(safe));
    if (pc5_format(folder, sizeof(folder), "%s/%s", job->install_dir, safe) ||
        pc5_format(meta_dir, sizeof(meta_dir), "%s/.pc5-epic", folder) || pc5_mkdirs(meta_dir)) {
        pc5_epic_manifest_free(&m);
        pc5_free(cdns);
        set_error(job, "Couldn't create the download folder.", 0);
        return NULL;
    }

    pthread_mutex_lock(&job->lock);
    job->status.phase = PC5_EPIC_DOWNLOADING;
    job->status.total = m.total_install;
    job->status.game_size = m.total_install;
    job->status.files = m.file_count;
    pc5_copy(job->status.folder, sizeof(job->status.folder), folder);
    pthread_mutex_unlock(&job->lock);

    EpicFetch d;
    memset(&d, 0, sizeof(d));
    d.job = job;
    d.m = &m;
    d.cdns = cdns;
    pthread_mutex_init(&d.lock, NULL);
    pthread_cond_init(&d.moved, NULL);
    atomic_init(&d.stop, 0);
    pthread_t fetchers[EPIC_FETCHERS];
    int started = 0, failed = 1;
    uint8_t *todo = pc5_alloc((size_t)m.file_count + 1);
    uint32_t *order = pc5_alloc(sizeof(uint32_t) * ((size_t)m.part_count + 1));
    FILE *fp = NULL;
    mbedtls_sha1_context sha;
    mbedtls_sha1_init(&sha);
    if (!todo || !order) { pc5_copy(error, sizeof(error), "Out of memory."); goto out; }
    d.order = order;

    /* Resume: files already on disk with matching SHA-1 are kept; the others' chunks are listed in
     * the order they're written, a chunk once for parts of it in a row. */
    uint32_t last = UINT32_MAX;
    for (uint32_t fi = 0; fi < m.file_count; fi++) {
        if (atomic_load(&job->cancel)) { pc5_copy(error, sizeof(error), "Cancelled."); goto out; }
        const Pc5EpicFile *f = &m.files[fi];
        char dst[PC5_PATH], parent[PC5_PATH];
        if (pc5_format(dst, sizeof(dst), "%s/%s", folder, f->path)) {
            pc5_copy(error, sizeof(error), "File path is too long.");
            goto out;
        }
        pc5_copy(parent, sizeof(parent), dst);
        char *sl = strrchr(parent, '/');
        if (sl) { *sl = 0; pc5_mkdirs(parent); }
        todo[fi] = !(pc5_is_file(dst) && file_sha1_matches(dst, f->sha1) == 1);
        if (!todo[fi]) {
            pthread_mutex_lock(&job->lock);
            job->status.done += f->size;
            job->status.files_done++;
            pthread_mutex_unlock(&job->lock);
            continue;
        }
        for (uint32_t pi = 0; pi < f->part_count; pi++) {
            const Pc5EpicChunkPart *pt = &m.parts[f->first_part + pi];
            const Pc5EpicChunk *ch = &m.chunks[pt->chunk_index];
            size_t window = ch->window_size ? ch->window_size : EPIC_WINDOW;
            if (window > d.slot_size) d.slot_size = window;
            if (pt->chunk_index != last) order[d.count++] = last = pt->chunk_index;
        }
    }

    /* The ring, as big as memory allows, and the fetchers */
    if (d.count) {
        d.slot_count = EPIC_RING_MAX;
        while (d.slot_count > 1 && (uint64_t)d.slot_count * d.slot_size > EPIC_RING_MEMORY) d.slot_count--;
        if (d.slot_count > d.count) d.slot_count = d.count;
        if (!(d.slots = pc5_alloc(sizeof(EpicSlot) * d.slot_count))) {
            pc5_copy(error, sizeof(error), "Out of memory.");
            goto out;
        }
        memset(d.slots, 0, sizeof(EpicSlot) * d.slot_count);
        for (uint32_t i = 0; i < d.slot_count; i++)
            if (!(d.slots[i].data = pc5_alloc(d.slot_size))) {
                pc5_copy(error, sizeof(error), "Out of memory.");
                goto out;
            }
        int wanted = pc5_epic_fetchers < 1 ? 1 : pc5_epic_fetchers > EPIC_FETCHERS ? EPIC_FETCHERS : pc5_epic_fetchers;
        if ((uint32_t)wanted > d.slot_count) wanted = (int)d.slot_count;
        for (; started < wanted; started++) {
            pthread_mutex_lock(&d.lock);
            d.running++;
            pthread_mutex_unlock(&d.lock);
            if (pc5_thread_start(&fetchers[started], epic_fetch_main, &d, 0)) {
                pthread_mutex_lock(&d.lock);
                d.running--;
                pthread_mutex_unlock(&d.lock);
                break;
            }
        }
        if (!started) { pc5_copy(error, sizeof(error), "Couldn't start the download thread."); goto out; }
    }

    /* The files written from the ring, in order */
    uint32_t place = 0, current = UINT32_MAX;
    int holding = 0;
    const EpicSlot *slot = NULL;
    for (uint32_t fi = 0; fi < m.file_count; fi++) {
        if (!todo[fi]) continue;
        if (atomic_load(&job->cancel)) { pc5_copy(error, sizeof(error), "Cancelled."); goto out; }
        const Pc5EpicFile *f = &m.files[fi];
        char dst[PC5_PATH];
        pc5_format(dst, sizeof(dst), "%s/%s", folder, f->path);
        if (!(fp = fopen(dst, "wb"))) {
            snprintf(error, sizeof(error), "Couldn't write %.160s: %s.", f->path, strerror(errno));
            goto out;
        }
        /* The file's SHA-1 as it is written: not read back from the disk (a USB drive) afterwards. */
        mbedtls_sha1_starts(&sha);
        for (uint32_t pi = 0; pi < f->part_count; pi++) {
            const Pc5EpicChunkPart *pt = &m.parts[f->first_part + pi];
            if (!holding || pt->chunk_index != current) {
                if (holding) epic_give_back(&d, place++);
                if (place >= d.count || d.order[place] != pt->chunk_index) {
                    pc5_copy(error, sizeof(error), "Couldn't download a game chunk from Epic.");
                    goto out;
                }
                if (!(slot = epic_take(&d, place, error, sizeof(error)))) goto out;
                holding = 1;
                current = pt->chunk_index;
            }
            if ((size_t)pt->offset + pt->size > slot->len) {
                snprintf(error, sizeof(error), "Epic's chunk for %.160s is shorter than its manifest says.", f->path);
                goto out;
            }
            if (fwrite(slot->data + pt->offset, 1, pt->size, fp) != pt->size) {
                int why = errno;
                snprintf(error, sizeof(error), "Couldn't write %.160s: %s.", f->path, strerror(why));
                goto out;
            }
            mbedtls_sha1_update(&sha, slot->data + pt->offset, pt->size);
            pthread_mutex_lock(&job->lock);
            job->status.done += pt->size;
            pthread_mutex_unlock(&job->lock);
        }
        int closed = fclose(fp), why = errno;
        fp = NULL;
        uint8_t got[20];
        mbedtls_sha1_finish(&sha, got);
        if (closed) {
            snprintf(error, sizeof(error), "Couldn't write %.160s: %s.", f->path, strerror(why));
            goto out;
        }
        pthread_mutex_lock(&job->lock);
        job->status.phase = PC5_EPIC_CHECKING;
        pthread_mutex_unlock(&job->lock);
        if (memcmp(got, f->sha1, 20)) {
            snprintf(error, sizeof(error), "%.200s failed Epic's SHA-1 check.", f->path);
            goto out;
        }
        pthread_mutex_lock(&job->lock);
        job->status.phase = PC5_EPIC_DOWNLOADING;
        job->status.files_done++;
        pthread_mutex_unlock(&job->lock);
    }
    failed = 0;

out:
    if (fp) fclose(fp);
    mbedtls_sha1_free(&sha);
    pthread_mutex_lock(&d.lock);
    atomic_store(&d.stop, 1);
    pthread_cond_broadcast(&d.moved);
    pthread_mutex_unlock(&d.lock);
    for (int i = 0; i < started; i++) pthread_join(fetchers[i], NULL);
    for (uint32_t i = 0; d.slots && i < d.slot_count; i++) pc5_free(d.slots[i].data);
    pc5_free(d.slots);
    pthread_cond_destroy(&d.moved);
    pthread_mutex_destroy(&d.lock);
    pc5_free(order);
    pc5_free(todo);
    pc5_free(cdns);
    if (failed) {
        pc5_epic_manifest_free(&m);
        set_error(job, error, 0);
        return NULL;
    }

    /* Save installation record */
    char rec_path[PC5_PATH];
    if (!pc5_format(rec_path, sizeof(rec_path), "%s/record.txt", meta_dir)) {
        Pc5Buf rec = { 0 };
        if (!pc5_buf_printf(&rec, "app_name=%s\nnamespace=%s\ncatalog_item_id=%s\nbuild_version=%s\nlaunch_exe=%s\n",
                            job->game.app_name, job->game.ns, job->game.catalog_item_id, m.build_version, m.launch_exe))
            pc5_write_file(rec_path, rec.data, rec.len);
        pc5_buf_free(&rec);
    }
    pc5_epic_manifest_free(&m);

    pthread_mutex_lock(&job->lock);
    job->status.phase = PC5_EPIC_DONE;
    pthread_mutex_unlock(&job->lock);
    return NULL;
}

Pc5EpicJob *pc5_epic_install_begin(const Pc5EpicGame *game, const char *install_dir, char *error, size_t size)
{
    if (!game || !game->app_name[0] || !install_dir || !install_dir[0]) {
        snprintf(error, size, "Missing Epic game details.");
        return NULL;
    }
    Pc5EpicJob *job = pc5_alloc(sizeof(*job));
    if (!job) { snprintf(error, size, "Out of memory."); return NULL; }
    memset(job, 0, sizeof(*job));
    job->game = *game;
    pc5_copy(job->install_dir, sizeof(job->install_dir), install_dir);
    pc5_copy(job->status.title, sizeof(job->status.title), game->title[0] ? game->title : game->app_name);
    job->status.phase = PC5_EPIC_PLANNING;
    pthread_mutex_init(&job->lock, NULL);
    atomic_init(&job->cancel, 0);
    if (pc5_thread_start(&job->thread, epic_job_main, job, 0)) {
        pthread_mutex_destroy(&job->lock);
        pc5_free(job);
        snprintf(error, size, "Couldn't start the download thread.");
        return NULL;
    }
    return job;
}

void pc5_epic_status(Pc5EpicJob *job, Pc5EpicStatus *status)
{
    if (!job || !status) return;
    pthread_mutex_lock(&job->lock);
    *status = job->status;
    pthread_mutex_unlock(&job->lock);
}

void pc5_epic_cancel(Pc5EpicJob *job)
{
    if (job) atomic_store(&job->cancel, 1);
}

void pc5_epic_end(Pc5EpicJob *job)
{
    if (!job) return;
    atomic_store(&job->cancel, 1);
    pthread_join(job->thread, NULL);
    pthread_mutex_destroy(&job->lock);
    pc5_free(job);
}
