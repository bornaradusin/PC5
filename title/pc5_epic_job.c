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

typedef struct BufSinkCtx {
    Pc5Buf *buf;
    atomic_int *cancel;
} BufSinkCtx;

static int buf_sink_write(void *ctx, const void *data, size_t size)
{
    BufSinkCtx *s = ctx;
    if (s->cancel && atomic_load(s->cancel)) return -1;
    return pc5_buf_put(s->buf, data, size);
}

static int fetch_manifest_urls(const Pc5EpicGame *g, const char *bearer, char *manifest_url, size_t msize,
                               char *cdn_base, size_t csize, char *error, size_t esize)
{
    const Pc5EpicHttp *http = pc5_epic_http();
    char api[512];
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

    int ok = 0;
    Pc5Json json;
    if (!pc5_json_parse(&json, (const char *)resp.data, resp.len, 4096)) {
        uint32_t elems = pc5_json_get(&json, 0, "elements");
        uint32_t el = elems && json.tokens[elems].type == PC5_JSON_ARRAY ? pc5_json_item(&json, elems, 0) : 0;
        uint32_t mans = el ? pc5_json_get(&json, el, "manifests") : 0;
        uint32_t m0 = mans && json.tokens[mans].type == PC5_JSON_ARRAY ? pc5_json_item(&json, mans, 0) : 0;
        if (m0) {
            char uri[1024] = "";
            uint32_t un = pc5_json_get(&json, m0, "uri");
            if (un && !pc5_json_text(&json, un, uri, sizeof(uri)) && uri[0]) {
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
                if (!pc5_buf_terminate(&full)) pc5_copy(manifest_url, msize, (const char *)full.data);
                pc5_buf_free(&full);

                /* Base CDN URL = URI up to last '/' */
                char *sl = strrchr(uri, '/');
                if (sl) {
                    *sl = 0;
                    pc5_copy(cdn_base, csize, uri);
                    ok = manifest_url[0] && cdn_base[0];
                }
            }
        }
        pc5_json_free(&json);
    }
    pc5_buf_free(&resp);
    if (!ok) snprintf(error, esize, "Epic manifest URL was missing from the server response.");
    return ok ? 0 : -1;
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

    char manifest_url[2048] = "", cdn_base[1024] = "";
    if (fetch_manifest_urls(&job->game, bearer, manifest_url, sizeof(manifest_url), cdn_base, sizeof(cdn_base),
                            error, sizeof(error))) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        set_error(job, error, 0);
        return NULL;
    }
    memset(bearer, 0, bearer_size);
    pc5_free(bearer);
    if (atomic_load(&job->cancel)) { set_error(job, "Cancelled.", 0); return NULL; }

    /* Download manifest binary */
    Pc5Buf mbuf = { 0 };
    BufSinkCtx msink = { &mbuf, &job->cancel };
    Pc5Sink sink = { &msink, NULL, buf_sink_write, NULL };
    int status = 0;
    if (!http->download || http->download(http->context, manifest_url, NULL, NULL, &sink, &status) || status != 200) {
        pc5_buf_free(&mbuf);
        set_error(job, "Couldn't download the Epic manifest.", 0);
        return NULL;
    }

    Pc5EpicManifest m;
    if (pc5_epic_manifest_parse(mbuf.data, mbuf.len, &m, error, sizeof(error))) {
        pc5_buf_free(&mbuf);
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

    /* Single-chunk cache to avoid re-downloading the same chunk across consecutive small files */
    uint32_t cached_idx = UINT32_MAX;
    uint8_t *chunk_plain = NULL;
    size_t chunk_plain_cap = 0;
    size_t chunk_plain_len = 0;

    for (uint32_t fi = 0; fi < m.file_count; fi++) {
        if (atomic_load(&job->cancel)) {
            pc5_free(chunk_plain);
            pc5_epic_manifest_free(&m);
            set_error(job, "Cancelled.", 0);
            return NULL;
        }
        const Pc5EpicFile *f = &m.files[fi];
        char dst[PC5_PATH], parent[PC5_PATH];
        if (pc5_format(dst, sizeof(dst), "%s/%s", folder, f->path)) {
            pc5_free(chunk_plain);
            pc5_epic_manifest_free(&m);
            set_error(job, "File path is too long.", 0);
            return NULL;
        }
        pc5_copy(parent, sizeof(parent), dst);
        char *sl = strrchr(parent, '/');
        if (sl) { *sl = 0; pc5_mkdirs(parent); }

        /* Resume: skip files already on disk with matching SHA-1 */
        if (pc5_is_file(dst) && file_sha1_matches(dst, f->sha1) == 1) {
            pthread_mutex_lock(&job->lock);
            job->status.done += f->size;
            job->status.files_done = fi + 1;
            pthread_mutex_unlock(&job->lock);
            continue;
        }

        FILE *fp = fopen(dst, "wb");
        if (!fp) {
            snprintf(error, sizeof(error), "Couldn't write %.160s: %s.", f->path, strerror(errno));
            pc5_free(chunk_plain);
            pc5_epic_manifest_free(&m);
            set_error(job, error, 0);
            return NULL;
        }
        /* The file's SHA-1 as it is written: not read back from the disk (a USB drive) afterwards. */
        mbedtls_sha1_context sha;
        mbedtls_sha1_init(&sha);
        mbedtls_sha1_starts(&sha);

        for (uint32_t pi = 0; pi < f->part_count; pi++) {
            const Pc5EpicChunkPart *pt = &m.parts[f->first_part + pi];
            const Pc5EpicChunk *ch = &m.chunks[pt->chunk_index];
            if (cached_idx != pt->chunk_index) {
                char cpath[256], curl[1400];
                if (pc5_epic_chunk_path(&m, ch, cpath, sizeof(cpath)) ||
                    pc5_format(curl, sizeof(curl), "%s/%s", cdn_base, cpath)) {
                    fclose(fp);
                    pc5_free(chunk_plain);
                    pc5_epic_manifest_free(&m);
                    set_error(job, "Chunk URL is too long.", 0);
                    return NULL;
                }
                Pc5Buf raw = { 0 };
                BufSinkCtx csink = { &raw, &job->cancel };
                Pc5Sink dsink = { &csink, NULL, buf_sink_write, NULL };
                int st = 0;
                if (http->download(http->context, curl, NULL, NULL, &dsink, &st) || st != 200) {
                    pc5_buf_free(&raw);
                    fclose(fp);
                    pc5_free(chunk_plain);
                    pc5_epic_manifest_free(&m);
                    set_error(job, "Couldn't download a game chunk from Epic.", 0);
                    return NULL;
                }
                size_t need = ch->window_size ? ch->window_size : (1u << 20);
                if (need > chunk_plain_cap) {
                    uint8_t *grown = pc5_alloc(need);
                    if (!grown) {
                        pc5_buf_free(&raw);
                        fclose(fp);
                        pc5_free(chunk_plain);
                        pc5_epic_manifest_free(&m);
                        set_error(job, "Out of memory.", 0);
                        return NULL;
                    }
                    pc5_free(chunk_plain);
                    chunk_plain = grown;
                    chunk_plain_cap = need;
                }
                long dec = pc5_epic_chunk_decode(raw.data, raw.len, chunk_plain, chunk_plain_cap);
                pc5_buf_free(&raw);
                if (dec < 0) {
                    fclose(fp);
                    pc5_free(chunk_plain);
                    pc5_epic_manifest_free(&m);
                    set_error(job, "A downloaded Epic chunk was corrupted.", 0);
                    return NULL;
                }
                chunk_plain_len = (size_t)dec;
                cached_idx = pt->chunk_index;
            }
            if ((size_t)pt->offset + pt->size > chunk_plain_len) {
                snprintf(error, sizeof(error), "Epic's chunk for %.160s is shorter than its manifest says.", f->path);
                fclose(fp);
                mbedtls_sha1_free(&sha);
                pc5_free(chunk_plain);
                pc5_epic_manifest_free(&m);
                set_error(job, error, 0);
                return NULL;
            }
            if (fwrite(chunk_plain + pt->offset, 1, pt->size, fp) != pt->size) {
                int why = errno;
                snprintf(error, sizeof(error), "Couldn't write %.160s: %s.", f->path, strerror(why));
                fclose(fp);
                mbedtls_sha1_free(&sha);
                pc5_free(chunk_plain);
                pc5_epic_manifest_free(&m);
                set_error(job, error, 0);
                return NULL;
            }
            mbedtls_sha1_update(&sha, chunk_plain + pt->offset, pt->size);
            pthread_mutex_lock(&job->lock);
            job->status.done += pt->size;
            pthread_mutex_unlock(&job->lock);
        }
        int closed = fclose(fp), why = errno;
        uint8_t got[20];
        mbedtls_sha1_finish(&sha, got);
        mbedtls_sha1_free(&sha);
        if (closed) {
            snprintf(error, sizeof(error), "Couldn't write %.160s: %s.", f->path, strerror(why));
            pc5_free(chunk_plain);
            pc5_epic_manifest_free(&m);
            set_error(job, error, 0);
            return NULL;
        }
        pthread_mutex_lock(&job->lock);
        job->status.phase = PC5_EPIC_CHECKING;
        pthread_mutex_unlock(&job->lock);
        if (memcmp(got, f->sha1, 20)) {
            snprintf(error, sizeof(error), "%.200s failed Epic's SHA-1 check.", f->path);
            pc5_free(chunk_plain);
            pc5_epic_manifest_free(&m);
            set_error(job, error, 0);
            return NULL;
        }
        pthread_mutex_lock(&job->lock);
        job->status.phase = PC5_EPIC_DOWNLOADING;
        job->status.files_done = fi + 1;
        pthread_mutex_unlock(&job->lock);
    }

    pc5_free(chunk_plain);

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
