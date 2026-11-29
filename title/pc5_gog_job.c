/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: GOG: a game's download or update, on a thread of its own (pc5_gog.h). After Playden's
 * src/gog and src/stores/gog_install (https://github.com/leolobato/playden-ps5, GPL 3.0 or later,
 * Copyright Playden contributors), written again in C for PC5. */
#include "pc5_gog_base.h"
#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

struct Pc5GogJob {
    pthread_t thread;
    int started;
    pthread_mutex_t lock;
    volatile int cancel;
    /* what to do */
    int update;
    uint64_t product;
    char title[PC5_NAME];
    char language[24];
    char folder[PC5_PATH];          /* the game's folder: the download's, or the installed game's */
    uint64_t *owned;
    int owned_count;
    /* how it goes */
    Pc5GogPhase phase;
    uint64_t done, total, game_size;
    uint32_t files_done, files;
    int signed_out;
    char error[PC5_ERROR];
};

static void set_phase(Pc5GogJob *job, Pc5GogPhase phase)
{
    pthread_mutex_lock(&job->lock);
    job->phase = phase;
    pthread_mutex_unlock(&job->lock);
}

static void fail(Pc5GogJob *job, const char *error)
{
    pthread_mutex_lock(&job->lock);
    if (!job->error[0]) pc5_copy(job->error, sizeof(job->error), error);
    job->phase = job->cancel ? PC5_GOG_CANCELLED : PC5_GOG_FAILED;
    pthread_mutex_unlock(&job->lock);
}

static int record_write(const char *dir, const GogPlan *plan, const char *title)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (pc5_format(path, sizeof(path), "%s/" GOG_META_DIR "/record.txt", dir)) return -1;
    int failed = pc5_buf_printf(&buf, "product\t%llu\nbuild\t%s\ngeneration\t%d\nlanguage\t%s\nproducts\t%s\ntitle\t%s\n",
                                (unsigned long long)plan->product, plan->build_id, plan->generation, plan->language,
                                plan->products, title);
    if (!failed) failed = gog_write_whole(path, buf.data, buf.len);
    pc5_buf_free(&buf);
    return failed ? -1 : 0;
}

/* A record's line ("build"), or "". */
static void record_value(const char *dir, const char *key, char *out, size_t size)
{
    char path[PC5_PATH], want[40];
    Pc5Buf buf = { 0 };
    out[0] = 0;
    if (pc5_format(path, sizeof(path), "%s/" GOG_META_DIR "/record.txt", dir) || pc5_read_file(path, &buf, 65536) ||
        pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return;
    }
    snprintf(want, sizeof(want), "%s\t", key);
    for (char *line = (char *)buf.data; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        if (!strncmp(line, want, strlen(want))) {
            pc5_copy(out, size, line + strlen(want));
            break;
        }
        line = end;
    }
    pc5_buf_free(&buf);
}

/* ---- an install --------------------------------------------------------------------------- */

static void *install_main(void *arg)
{
    Pc5GogJob *job = arg;
    GogPlan plan;
    char work[PC5_PATH], plan_path[PC5_PATH], journal[PC5_PATH], error[PC5_ERROR] = "";
    int signed_out = 0;

    if (pc5_format(work, sizeof(work), "%s/" GOG_META_DIR "/cache", job->folder) ||
        pc5_format(plan_path, sizeof(plan_path), "%s/" GOG_META_DIR "/plan.txt", job->folder) ||
        pc5_format(journal, sizeof(journal), "%s/" GOG_META_DIR "/journal.txt", job->folder)) {
        fail(job, "The folder's path is too long.");
        return NULL;
    }
    /* A saved plan is used as it is: a download that goes on never changes build half way. */
    if (gog_plan_load(&plan, plan_path) || plan.product != job->product) {
        gog_plan_free(&plan);
        unlink(journal);
        if (gog_plan_make(&plan, job->product, job->owned, job->owned_count, job->language, work, &job->cancel, error,
                          sizeof(error), &signed_out)) {
            job->signed_out = signed_out;
            fail(job, error[0] ? error : "The game's download couldn't be worked out.");
            return NULL;
        }
        if (gog_plan_save(&plan, plan_path)) {
            gog_plan_free(&plan);
            fail(job, "The console couldn't keep the download's plan. Is it full?");
            return NULL;
        }
    }
    pthread_mutex_lock(&job->lock);
    job->total = plan.total_download;
    job->game_size = plan.total_size;
    job->files = 0;
    for (uint32_t i = 0; i < plan.file_count; i++) job->files += !plan.files[i].directory;
    job->phase = PC5_GOG_DOWNLOADING;
    pthread_mutex_unlock(&job->lock);
    GogProgress progress = { &job->lock, &job->done, &job->files_done, &job->cancel };
    if (gog_fetch(&plan, NULL, job->folder, journal, &progress, error, sizeof(error), &signed_out)) {
        job->signed_out = signed_out;
        gog_plan_free(&plan);
        fail(job, error);
        return NULL;
    }
    set_phase(job, PC5_GOG_CHECKING);
    if (record_write(job->folder, &plan, job->title)) {
        gog_plan_free(&plan);
        fail(job, "The console couldn't write the game's record.");
        return NULL;
    }
    unlink(journal);
    gog_say("PC5 GOG downloaded product=%llu files=%u", (unsigned long long)job->product, job->files);
    gog_plan_free(&plan);
    set_phase(job, PC5_GOG_DONE);
    return NULL;
}

static Pc5GogJob *job_new(const Pc5GogLibrary *library, char *error, size_t size)
{
    Pc5GogJob *job = pc5_alloc(sizeof(Pc5GogJob));
    if (!job) {
        snprintf(error, size, "%s", "Out of memory.");
        return NULL;
    }
    pthread_mutex_init(&job->lock, NULL);
    job->owned = pc5_alloc(sizeof(uint64_t) * (size_t)(library->owned_count + 1));
    if (!job->owned) {
        pc5_free(job);
        snprintf(error, size, "%s", "Out of memory.");
        return NULL;
    }
    memcpy(job->owned, library->owned, sizeof(uint64_t) * (size_t)library->owned_count);
    job->owned_count = library->owned_count;
    job->phase = PC5_GOG_PLANNING;
    return job;
}

static void job_free(Pc5GogJob *job)
{
    pthread_mutex_destroy(&job->lock);
    pc5_free(job->owned);
    pc5_free(job);
}

Pc5GogJob *pc5_gog_install_begin(const Pc5GogLibrary *library, uint64_t id, const char *title, const char *install_dir,
                                 const char *language, char *error, size_t size)
{
    char name[PC5_NAME];
    if (!pc5_gog_signed_in(NULL, 0)) {
        snprintf(error, size, "%s", "Sign in to GOG first.");
        return NULL;
    }
    if (!pc5_gog_owns(library, id)) {
        snprintf(error, size, "%s", "This account doesn't own the game.");
        return NULL;
    }
    Pc5GogJob *job = job_new(library, error, size);
    if (!job) return NULL;
    job->product = id;
    pc5_copy(job->title, sizeof(job->title), title);
    pc5_copy(job->language, sizeof(job->language), language ? language : "english");
    gog_folder_name(title, name, sizeof(name));
    if (pc5_format(job->folder, sizeof(job->folder), "%s/%s", install_dir, name) || pc5_mkdirs(job->folder)) {
        snprintf(error, size, "PC5 couldn't make the game's folder in its INSTALL folder: %s.", strerror(errno));
        job_free(job);
        return NULL;
    }
    if (pc5_thread_start(&job->thread, install_main, job, 0)) {
        snprintf(error, size, "%s", "PC5 couldn't start the download.");
        job_free(job);
        return NULL;
    }
    job->started = 1;
    gog_say("PC5 GOG download product=%llu", (unsigned long long)id);
    return job;
}

/* ---- an update ---------------------------------------------------------------------------- */

/* The same file in both plans: its content the same by the first rule both can answer. */
static int same_file(const GogPlan *a, const GogFile *x, const GogPlan *b, const GogFile *y)
{
    if (x->size != y->size) return 0;
    if (!x->size) return 1;
    if (x->md5[0] && y->md5[0]) return !strcmp(x->md5, y->md5);
    if (x->units != y->units || x->range || y->range) return 0;
    for (uint32_t k = 0; k < x->units; k++) {
        const GogUnit *u = &a->units[x->first_unit + k], *v = &b->units[y->first_unit + k];
        if (strcmp(u->md5, v->md5) || u->size != v->size) return 0;
    }
    return 1;
}

static void *update_main(void *arg)
{
    Pc5GogJob *job = arg;
    GogPlan old, plan;
    char work[PC5_PATH], old_path[PC5_PATH], new_path[PC5_PATH], journal[PC5_PATH], staging[PC5_PATH];
    char error[PC5_ERROR] = "";
    int signed_out = 0;
    uint8_t *todo = NULL;

    memset(&old, 0, sizeof(old));
    memset(&plan, 0, sizeof(plan));
    if (pc5_format(work, sizeof(work), "%s/" GOG_META_DIR "/cache", job->folder) ||
        pc5_format(old_path, sizeof(old_path), "%s/" GOG_META_DIR "/plan.txt", job->folder) ||
        pc5_format(new_path, sizeof(new_path), "%s/" GOG_META_DIR "/update/plan.txt", job->folder) ||
        pc5_format(journal, sizeof(journal), "%s/" GOG_META_DIR "/update/journal.txt", job->folder) ||
        pc5_format(staging, sizeof(staging), "%s/" GOG_META_DIR "/update/files", job->folder)) {
        fail(job, "The game's folder's path is too long.");
        return NULL;
    }
    gog_plan_load(&old, old_path);   /* none: every file is compared by its size and MD5 on disk */
    if (gog_plan_load(&plan, new_path) || plan.product != job->product) {
        gog_plan_free(&plan);
        unlink(journal);
        if (gog_plan_make(&plan, job->product, job->owned, job->owned_count, job->language, work, &job->cancel, error,
                          sizeof(error), &signed_out)) {
            job->signed_out = signed_out;
            gog_plan_free(&old);
            fail(job, error[0] ? error : "The game's update couldn't be worked out.");
            return NULL;
        }
        if (gog_plan_save(&plan, new_path)) goto storage;
    }
    /* what changed */
    todo = pc5_alloc(plan.file_count + 1);
    if (!todo) goto storage;
    uint64_t download = 0;
    uint32_t changed = 0;
    for (uint32_t i = 0; i < plan.file_count; i++) {
        const GogFile *y = &plan.files[i];
        if (y->directory) continue;
        int same = 0;
        for (uint32_t k = 0; k < old.file_count && !same; k++)
            if (old.files[k].path && !strcasecmp(old.files[k].path, y->path)) same = same_file(&old, &old.files[k], &plan, y);
        char path[PC5_PATH];
        struct stat st;
        if (same && (pc5_format(path, sizeof(path), "%s/%s", job->folder, y->path) || stat(path, &st) ||
                     (uint64_t)st.st_size != y->size))
            same = 0;
        if (same) continue;
        todo[i] = 1;
        changed++;
        for (uint32_t k = 0; k < y->units; k++) download += plan.units[y->first_unit + k].compressed_size;
    }
    pthread_mutex_lock(&job->lock);
    job->total = download;
    job->game_size = plan.total_size;
    job->files = changed;
    job->phase = PC5_GOG_DOWNLOADING;
    pthread_mutex_unlock(&job->lock);
    gog_say("PC5 GOG update product=%llu changed=%u download=%llu", (unsigned long long)job->product, changed,
            (unsigned long long)download);
    GogProgress progress = { &job->lock, &job->done, &job->files_done, &job->cancel };
    if (changed && gog_fetch(&plan, todo, staging, journal, &progress, error, sizeof(error), &signed_out)) {
        job->signed_out = signed_out;
        fail(job, error);
        goto out;
    }
    /* the new files over the game's: the update can't be undone from here, so it is finished whatever happens */
    set_phase(job, PC5_GOG_APPLYING);
    uint32_t moved = 0, kept_out = 0;
    for (uint32_t i = 0; i < plan.file_count; i++) {
        char from[PC5_PATH], to[PC5_PATH];
        if (plan.files[i].directory) {
            if (!pc5_format(to, sizeof(to), "%s/%s", job->folder, plan.files[i].path)) pc5_mkdirs(to);
            continue;
        }
        if (!todo[i]) continue;
        if (pc5_format(from, sizeof(from), "%s/%s", staging, plan.files[i].path) ||
            pc5_format(to, sizeof(to), "%s/%s", job->folder, plan.files[i].path) || gog_parent_dirs(to) || rename(from, to)) {
            kept_out++;
            gog_say("PC5 GOG update couldn't put %s in place", plan.files[i].path);
            continue;
        }
        moved++;
    }
    if (gog_plan_save(&plan, old_path) || record_write(job->folder, &plan, job->title)) goto storage;
    unlink(new_path);
    unlink(journal);
    gog_say("PC5 GOG updated product=%llu build=%s moved=%u left=%u", (unsigned long long)job->product, plan.build_id, moved,
            kept_out);
    set_phase(job, PC5_GOG_DONE);
    goto out;
storage:
    fail(job, "The console couldn't write the update. Is it full?");
out:
    pc5_free(todo);
    gog_plan_free(&old);
    gog_plan_free(&plan);
    return NULL;
}

Pc5GogJob *pc5_gog_update_begin(const Pc5GogLibrary *library, const char *game_dir, char *error, size_t size)
{
    char title[PC5_NAME], language[24], code[24];
    uint64_t product = pc5_gog_installed_product(game_dir);
    if (!product) {
        snprintf(error, size, "%s", "This game wasn't installed from GOG.");
        return NULL;
    }
    if (!pc5_gog_signed_in(NULL, 0)) {
        snprintf(error, size, "%s", "Sign in to GOG first.");
        return NULL;
    }
    Pc5GogJob *job = job_new(library, error, size);
    if (!job) return NULL;
    job->update = 1;
    job->product = product;
    record_value(game_dir, "title", title, sizeof(title));
    record_value(game_dir, "language", code, sizeof(code));
    pc5_copy(job->title, sizeof(job->title), title[0] ? title : "GOG game");
    /* the record keeps GOG's code ("de-DE"); the planner takes a Steam-style name */
    static const char *const map[][2] = { { "de", "german" }, { "fr", "french" }, { "it", "italian" }, { "es-MX", "latam" },
                                          { "es", "spanish" }, { "pt-BR", "brazilian" }, { "pt", "portuguese" },
                                          { "ru", "russian" }, { "pl", "polish" }, { "ja", "japanese" }, { "ko", "koreana" },
                                          { "zh-Hans", "schinese" }, { "zh-Hant", "tchinese" }, { "cs", "czech" },
                                          { "nl", "dutch" }, { "tr", "turkish" }, { "hu", "hungarian" }, { "sv", "swedish" },
                                          { "da", "danish" }, { "fi", "finnish" }, { "nb", "norwegian" }, { "uk", "ukrainian" },
                                          { "el", "greek" }, { "ro", "romanian" } };
    pc5_copy(language, sizeof(language), "english");
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (!strncasecmp(code, map[i][0], strlen(map[i][0]))) {
            pc5_copy(language, sizeof(language), map[i][1]);
            break;
        }
    pc5_copy(job->language, sizeof(job->language), language);
    pc5_copy(job->folder, sizeof(job->folder), game_dir);
    if (pc5_thread_start(&job->thread, update_main, job, 0)) {
        snprintf(error, size, "%s", "PC5 couldn't start the update.");
        job_free(job);
        return NULL;
    }
    job->started = 1;
    return job;
}

int pc5_gog_update_available(const Pc5GogLibrary *library, const char *game_dir, char *error, size_t size)
{
    char build[24], installed[24], products[512];
    int generation = 0;
    uint64_t product = pc5_gog_installed_product(game_dir);
    if (!product) {
        snprintf(error, size, "%s", "This game wasn't installed from GOG.");
        return -1;
    }
    record_value(game_dir, "build", installed, sizeof(installed));
    record_value(game_dir, "products", products, sizeof(products));
    int r = gog_newest_build(product, build, sizeof(build), &generation, error, size);
    if (r < 0) return -1;
    if (r > 0) return 0;
    if (strcmp(build, installed)) return 1;
    /* DLC bought since: owned, and not among the products installed (whether the build has files
     * for it is known only from its meta; a DLC without files makes an update with nothing to do) */
    (void)library;
    return 0;
}

void pc5_gog_status(Pc5GogJob *job, Pc5GogStatus *status)
{
    memset(status, 0, sizeof(*status));
    if (!job) return;
    pthread_mutex_lock(&job->lock);
    status->phase = job->phase;
    status->done = job->done;
    status->total = job->total;
    status->game_size = job->game_size;
    status->files_done = job->files_done;
    status->files = job->files;
    status->signed_out = job->signed_out;
    pc5_copy(status->error, sizeof(status->error), job->error);
    pc5_copy(status->folder, sizeof(status->folder), job->folder);
    pc5_copy(status->title, sizeof(status->title), job->title);
    pthread_mutex_unlock(&job->lock);
}

void pc5_gog_cancel(Pc5GogJob *job)
{
    if (job) job->cancel = 1;
}

void pc5_gog_end(Pc5GogJob *job)
{
    if (!job) return;
    job->cancel = 1;
    if (job->started) pthread_join(job->thread, NULL);
    job_free(job);
}
