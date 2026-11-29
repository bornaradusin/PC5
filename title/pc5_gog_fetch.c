/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: GOG: a plan's files downloaded. Each product's signed CDN addresses (secure_link; the
 * dependency store's open_link), each chunk fetched, checked (its compressed and its own MD5 and
 * sizes) and inflated into its place (generation 2), or each range of main.bin fetched (generation
 * 1, the whole file's MD5 checked once it is whole); five tries a piece, from each CDN in turn.
 * What is done is noted in a journal, so a download cut short goes on from there. After Playden's
 * src/gog (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden
 * contributors), written again in C for PC5. */
#include "pc5_gog_base.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { ATTEMPTS = 5, LINKS = 72 };

typedef struct Link {
    char source[32];          /* a product, or "dep" */
    GogEndpoint endpoints[GOG_ENDPOINTS];
    int count;
    time_t fetched;
    uint64_t expires;
} Link;

typedef struct Fetch {
    const GogPlan *plan;
    Link links[LINKS];
    int link_count;
    int signed_out;
    char *error;
    size_t error_size;
} Fetch;

/* ---- addresses ---------------------------------------------------------------------------- */

static int link_fetch(Fetch *f, Link *l)
{
    char url[512];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0, bearer = strcmp(l->source, "dep") != 0, result = -1;
    if (!bearer)
        pc5_copy(url, sizeof(url), "https://content-system.gog.com/open_link?generation=2&_version=2&path=/dependencies/store/");
    else if (f->plan->generation == 2)
        snprintf(url, sizeof(url), "https://content-system.gog.com/products/%s/secure_link?_version=2&generation=2&path=/",
                 l->source);
    else
        snprintf(url, sizeof(url),
                 "https://content-system.gog.com/products/%s/secure_link?_version=2&type=depot&path=/windows/%s/", l->source,
                 f->plan->timestamp);
    if (gog_get(url, bearer, &buf, 1 << 20, &status, &f->signed_out, f->error, f->error_size)) goto out;
    if (status == 403) {
        snprintf(f->error, f->error_size, "%s", "GOG says this account doesn't own the game (or one of its DLC).");
        goto out;
    }
    if (status != 200 || pc5_json_parse(&json, (char *)buf.data, buf.len, 20000)) {
        snprintf(f->error, f->error_size, "GOG didn't give the download's address (%d). Try again later.", status);
        goto out;
    }
    l->count = gog_endpoints(&json, pc5_json_get(&json, 0, "urls"), bearer ? f->plan->generation : 2, l->endpoints,
                             GOG_ENDPOINTS);
    if (!l->count) {
        snprintf(f->error, f->error_size, "%s", "GOG's download address couldn't be read.");
        goto out;
    }
    l->expires = 0;
    for (int i = 0; i < l->count; i++)
        if (l->endpoints[i].expires_at && (!l->expires || l->endpoints[i].expires_at < l->expires))
            l->expires = l->endpoints[i].expires_at;
    l->fetched = time(NULL);
    result = 0;
out:
    if (buf.data) memset(buf.data, 0, buf.len);
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

static Link *link_for(Fetch *f, const char *source, int fresh)
{
    Link *l = NULL;
    for (int i = 0; i < f->link_count; i++)
        if (!strcmp(f->links[i].source, source)) l = &f->links[i];
    if (!l) {
        if (f->link_count >= LINKS) return NULL;
        l = &f->links[f->link_count++];
        memset(l, 0, sizeof(*l));
        pc5_copy(l->source, sizeof(l->source), source);
        fresh = 1;
    }
    /* near its end (and it wasn't when it came: a clock that's wrong doesn't loop) */
    time_t now = time(NULL);
    if (!fresh && l->expires && (uint64_t)now + 600 > l->expires && (uint64_t)l->fetched + 600 < l->expires) fresh = 1;
    if (fresh && link_fetch(f, l)) return NULL;
    return l;
}

/* ---- one piece ----------------------------------------------------------------------------- */

typedef struct Collect {
    Pc5Buf *buf;
    uint64_t cap;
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

/* 0 written, 1 the link was refused (fetch a new one), -1 failed with why. */
static int fetch_unit(Fetch *f, const GogFile *file, const GogUnit *u, int fd, uint64_t at, const Link *l,
                      const GogProgress *progress, int *corrupt)
{
    Pc5Buf body = { 0 }, plain = { 0 };
    int last_status = 0;
    *corrupt = 0;
    for (int attempt = 0; attempt < ATTEMPTS; attempt++) {
        if (attempt && gog_sleep_ms(2000 * attempt, progress->cancel)) break;
        const GogEndpoint *e = &l->endpoints[attempt % l->count];
        char url[1800], galaxy[64], headers[96];
        const char *range = NULL;
        if (file->range) {
            if (gog_fill_url(e, "/main.bin", url, sizeof(url))) continue;
            snprintf(headers, sizeof(headers), "Range: bytes=%llu-%llu\r\n", (unsigned long long)u->offset,
                     (unsigned long long)(u->offset + u->size - 1));
            range = headers;
        } else {
            char append[80];
            gog_galaxy(u->compressed_md5, galaxy, sizeof(galaxy));
            snprintf(append, sizeof(append), "/%s", galaxy);
            if (gog_fill_url(e, append, url, sizeof(url))) continue;
        }
        Collect c = { &body, u->compressed_size + 1, progress->cancel };
        Pc5Sink sink = { &c, NULL, collect_write, collect_stop };
        int status = 0;
        body.len = 0;
        int r = gog_http.download(gog_http.context, url, range, &sink, &status);
        memset(url, 0, sizeof(url));
        if (progress->cancel && *progress->cancel) break;
        last_status = status;
        if (!r && (status == 401 || status == 403)) {
            pc5_buf_free(&body);
            return 1;
        }
        if (r || (file->range ? status != 206 : status != 200)) continue;
        if (body.len != u->compressed_size) { *corrupt = 1; continue; }
        const uint8_t *data = body.data;
        size_t length = body.len;
        if (!file->range) {
            char md5[33];
            pc5_gog_md5_hex(body.data, body.len, md5);
            if (strcmp(md5, u->compressed_md5)) { *corrupt = 1; continue; }
            if (pc5_buf_reserve(&plain, u->size + 1)) break;
            long made = pc5_gog_zlib(body.data, body.len, plain.data, u->size);
            if (made < 0 || (uint64_t)made != u->size) { *corrupt = 1; continue; }
            plain.len = (size_t)made;
            pc5_gog_md5_hex(plain.data, plain.len, md5);
            if (strcmp(md5, u->md5)) { *corrupt = 1; continue; }
            data = plain.data;
            length = plain.len;
        }
        size_t written = 0;
        while (written < length) {
            ssize_t n = pwrite(fd, data + written, length - written, (off_t)(at + written));
            if (n <= 0) {
                snprintf(f->error, f->error_size, "The console couldn't write the game's files: %s.",
                         n < 0 ? strerror(errno) : "no room");
                pc5_buf_free(&body);
                pc5_buf_free(&plain);
                return -1;
            }
            written += (size_t)n;
        }
        pthread_mutex_lock(progress->lock);
        *progress->done += u->compressed_size;
        pthread_mutex_unlock(progress->lock);
        pc5_buf_free(&body);
        pc5_buf_free(&plain);
        return 0;
    }
    pc5_buf_free(&body);
    pc5_buf_free(&plain);
    if (progress->cancel && *progress->cancel) snprintf(f->error, f->error_size, "%s", "Stopped.");
    else if (*corrupt) snprintf(f->error, f->error_size, "%s", "A part of the game came broken from GOG five times. Try again later.");
    else snprintf(f->error, f->error_size, "GOG's servers didn't send a part of the game (%d). Check the internet connection and try again.",
                  last_status);
    return -1;
}

static int file_md5(const char *path, char out[33])
{
    GogMd5 m;
    uint8_t digest[16];
    static uint8_t buffer[1 << 16];
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    gog_md5_init(&m);
    pthread_mutex_lock(&lock);
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0) gog_md5_update(&m, buffer, (size_t)n);
    pthread_mutex_unlock(&lock);
    close(fd);
    if (n < 0) return -1;
    gog_md5_final(&m, digest);
    gog_hex(digest, 16, out);
    return 0;
}

/* ---- the journal ------------------------------------------------------------------------------ */

typedef struct Journal {
    uint8_t *file_done;
    uint8_t *unit_done;
    FILE *out;
} Journal;

static int journal_open(Journal *j, const GogPlan *plan, const char *path)
{
    Pc5Buf buf = { 0 };
    memset(j, 0, sizeof(*j));
    j->file_done = pc5_alloc(plan->file_count + 1);
    j->unit_done = pc5_alloc(plan->unit_count + 1);
    if (!j->file_done || !j->unit_done) return -1;
    if (!pc5_read_file(path, &buf, 256u << 20) && !pc5_buf_terminate(&buf)) {
        for (char *line = (char *)buf.data; line && *line;) {
            char *end = strchr(line, '\n');
            if (!end) break;   /* a torn last line */
            *end = 0;
            unsigned long a = 0, b = 0;
            if (line[0] == 'f' && sscanf(line, "f\t%lu", &a) == 1 && a < plan->file_count) j->file_done[a] = 1;
            if (line[0] == 'c' && sscanf(line, "c\t%lu\t%lu", &a, &b) == 2 && a < plan->file_count &&
                b < plan->files[a].units)
                j->unit_done[plan->files[a].first_unit + b] = 1;
            line = end + 1;
        }
    }
    pc5_buf_free(&buf);
    if (gog_parent_dirs(path) || !(j->out = fopen(path, "a"))) return -1;
    return 0;
}

static void journal_close(Journal *j)
{
    if (j->out) fclose(j->out);
    pc5_free(j->file_done);
    pc5_free(j->unit_done);
    memset(j, 0, sizeof(*j));
}

/* ---- the whole plan --------------------------------------------------------------------------- */

int gog_fetch(const GogPlan *plan, const uint8_t *todo, const char *dir, const char *journal, const GogProgress *progress,
              char *error, size_t size, int *signed_out)
{
    Fetch *f = pc5_alloc(sizeof(Fetch));
    Journal j;
    int result = -1;
    if (signed_out) *signed_out = 0;
    if (!f) {
        snprintf(error, size, "%s", "Out of memory.");
        return -1;
    }
    f->plan = plan;
    f->error = error;
    f->error_size = size;
    error[0] = 0;
    if (journal_open(&j, plan, journal)) {
        snprintf(error, size, "The console couldn't keep the download's progress: %s.", strerror(errno));
        goto out;
    }
    /* what is left, and room for it */
    uint64_t left = 0;
    for (uint32_t i = 0; i < plan->file_count; i++) {
        const GogFile *file = &plan->files[i];
        char path[PC5_PATH];
        struct stat st;
        if (todo && !todo[i]) continue;
        if (file->directory) continue;
        if (pc5_format(path, sizeof(path), "%s/%s", dir, file->path)) continue;
        if (j.file_done[i] && !stat(path, &st) && S_ISREG(st.st_mode) && (uint64_t)st.st_size == file->size) {
            pthread_mutex_lock(progress->lock);
            for (uint32_t k = 0; k < file->units; k++) *progress->done += plan->units[file->first_unit + k].compressed_size;
            (*progress->files_done)++;
            pthread_mutex_unlock(progress->lock);
            continue;
        }
        j.file_done[i] = 0;
        int missing = stat(path, &st) != 0;
        for (uint32_t k = 0; k < file->units; k++) {
            if (missing) j.unit_done[file->first_unit + k] = 0;
            if (j.unit_done[file->first_unit + k]) {
                pthread_mutex_lock(progress->lock);
                *progress->done += plan->units[file->first_unit + k].compressed_size;
                pthread_mutex_unlock(progress->lock);
            } else {
                left += plan->units[file->first_unit + k].size;
            }
        }
    }
    uint64_t free_bytes = 0;
    if (!pc5_free_bytes(dir, &free_bytes) && left + (64u << 20) > free_bytes) {
        char need[32], have[32];
        pc5_size_text(left + (64u << 20), need, sizeof(need));
        pc5_size_text(free_bytes, have, sizeof(have));
        snprintf(error, size, "The game needs %s more; the console has %s free.", need, have);
        goto out;
    }
    /* the folders, then the files in order */
    for (uint32_t i = 0; i < plan->file_count; i++) {
        char path[PC5_PATH];
        if ((todo && !todo[i]) || !plan->files[i].directory) continue;
        if (!pc5_format(path, sizeof(path), "%s/%s", dir, plan->files[i].path)) pc5_mkdirs(path);
    }
    time_t synced = time(NULL);
    for (uint32_t i = 0; i < plan->file_count; i++) {
        const GogFile *file = &plan->files[i];
        char path[PC5_PATH];
        if ((todo && !todo[i]) || file->directory || j.file_done[i]) continue;
        if (progress->cancel && *progress->cancel) {
            snprintf(error, size, "%s", "Stopped.");
            goto out;
        }
        if (pc5_format(path, sizeof(path), "%s/%s", dir, file->path) || gog_parent_dirs(path)) {
            snprintf(error, size, "%s", "A file's path is too long for the console.");
            goto out;
        }
        for (int pass = 0; pass < 2; pass++) {
            int fd = open(path, O_WRONLY | O_CREAT, 0666);
            if (fd < 0) {
                snprintf(error, size, "The console couldn't make %s: %s.", file->path, strerror(errno));
                goto out;
            }
            uint64_t at = 0;
            for (uint32_t k = 0; k < file->units; k++) {
                const GogUnit *u = &plan->units[file->first_unit + k];
                if (!j.unit_done[file->first_unit + k]) {
                    int corrupt = 0, r = -1;
                    for (int fresh = 0; fresh < 3; fresh++) {
                        Link *l = link_for(f, file->source, fresh > 0);
                        if (!l) break;
                        r = fetch_unit(f, file, u, fd, at, l, progress, &corrupt);
                        if (r <= 0) break;
                    }
                    if (r) {
                        if (r > 0) snprintf(error, size, "%s", "GOG kept refusing the download. Try again later.");
                        close(fd);
                        if (signed_out) *signed_out = f->signed_out;
                        goto out;
                    }
                    j.unit_done[file->first_unit + k] = 1;
                    fprintf(j.out, "c\t%u\t%u\n", i, k);
                }
                at += u->size;
            }
            int ok = !ftruncate(fd, (off_t)file->size);
            close(fd);
            if (!ok) {
                snprintf(error, size, "The console couldn't write %s: %s.", file->path, strerror(errno));
                goto out;
            }
            /* the whole file's MD5, when its chunks don't cover it already */
            char md5[33];
            if (file->md5[0] && (file->range || file->units > 1) && (file_md5(path, md5) || strcmp(md5, file->md5))) {
                if (pass) {
                    snprintf(error, size, "%s came broken from GOG twice. Try again later.", file->path);
                    goto out;
                }
                for (uint32_t k = 0; k < file->units; k++) j.unit_done[file->first_unit + k] = 0;
                gog_say("PC5 GOG %s's MD5 is wrong: fetched again", file->path);
                continue;
            }
            break;
        }
        j.file_done[i] = 1;
        fprintf(j.out, "f\t%u\n", i);
        pthread_mutex_lock(progress->lock);
        (*progress->files_done)++;
        pthread_mutex_unlock(progress->lock);
        if (time(NULL) - synced >= 2) {
            fflush(j.out);
            fsync(fileno(j.out));
            synced = time(NULL);
        }
    }
    result = 0;
out:
    if (j.out) {
        fflush(j.out);
        fsync(fileno(j.out));
    }
    journal_close(&j);
    if (signed_out && f->signed_out) *signed_out = 1;
    pc5_free(f);
    return result;
}
