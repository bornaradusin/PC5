/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the account's Steam library, and a Steam game's download or update on a thread of its own
 * (pc5_steam_store.h): its depots planned, their keys and manifest codes, the manifests merged (a
 * later depot's file over an earlier one's), each file's chunks fetched and written in place with a
 * journal (a download cut short goes on), then the game's record, its steam_appid.txt and launch
 * options; an update downloads the files whose content changed into a staging folder, then moves
 * them over the game's. After Playden's src/steam (depot_installer, steam_install_runner;
 * https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden contributors),
 * written again in C for PC5. */
#include "pc5_steam_base.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define META ".pc5-steam"

/* ---- the library --------------------------------------------------------------------------- */

static int by_name(const void *a, const void *b)
{
    return pc5_casecmp(((const Pc5SteamGame *)a)->name, ((const Pc5SteamGame *)b)->name);
}

void pc5_steam_library_free(Pc5SteamLibrary *library)
{
    pc5_free(library->games);
    memset(library, 0, sizeof(*library));
}

static int library_path(char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/steam/library.txt", steam_root);
}

int pc5_steam_library_cached(Pc5SteamLibrary *library)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    memset(library, 0, sizeof(*library));
    if (library_path(path, sizeof(path)) || pc5_read_file(path, &buf, 8u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return 0;
    }
    int lines = 1;
    for (size_t i = 0; i < buf.len; i++) lines += buf.data[i] == '\n';
    if (!(library->games = pc5_alloc(sizeof(Pc5SteamGame) * (size_t)lines))) {
        pc5_buf_free(&buf);
        return -1;
    }
    for (char *line = (char *)buf.data; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        char *tab = strchr(line, '\t');
        if (tab) {
            *tab = 0;
            Pc5SteamGame *g = &library->games[library->count];
            g->appid = (uint32_t)strtoul(line, NULL, 10);
            pc5_copy(g->name, sizeof(g->name), tab + 1);
            if (g->appid) library->count++;
        }
        line = end;
    }
    pc5_buf_free(&buf);
    return 0;
}

int pc5_steam_library_load(Pc5SteamLibrary *library, char *error, size_t size, int *signed_out)
{
    char token[4200], url[4600], encoded[4400];
    Pc5Buf buf = { 0 }, list = { 0 };
    Pc5Json json = { 0 };
    int status = 0, result = -1;
    memset(library, 0, sizeof(*library));
    Cm *cm = steam_connect(NULL, error, size, signed_out);
    if (!cm) return -1;
    uint64_t steamid = cm_steamid(cm);
    int r = steam_access_token(cm, token, sizeof(token), error, size);
    cm_close(cm);
    if (r) return -1;
    size_t at = 0;
    for (const char *p = token; *p && at + 4 < sizeof(encoded); p++) {
        int plain = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '.' ||
                    *p == '_' || *p == '~';
        at += (size_t)(plain ? snprintf(encoded + at, 2, "%c", *p) : snprintf(encoded + at, 4, "%%%02X", (unsigned char)*p));
    }
    encoded[at] = 0;
    snprintf(url, sizeof(url),
             "https://api.steampowered.com/IPlayerService/GetOwnedGames/v1/?access_token=%s&steamid=%llu&include_appinfo=true"
             "&include_played_free_games=true&format=json",
             encoded, (unsigned long long)steamid);
    memset(token, 0, sizeof(token));
    memset(encoded, 0, sizeof(encoded));
    int failed = steam_net.get(steam_net.context, url, &buf, 16u << 20, &status);
    memset(url, 0, sizeof(url));
    if (failed || status != 200 || pc5_buf_terminate(&buf) || pc5_json_parse(&json, (char *)buf.data, buf.len, 2000000)) {
        snprintf(error, size, "Steam didn't list the account's games (%d). Try again later.", status);
        goto out;
    }
    uint32_t games = pc5_json_get(&json, pc5_json_get(&json, 0, "response"), "games");
    uint32_t n = games ? json.tokens[games].children : 0;
    if (!(library->games = pc5_alloc(sizeof(Pc5SteamGame) * (size_t)(n + 1)))) goto out;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t g = pc5_json_item(&json, games, i);
        if (!g) break;
        Pc5SteamGame *game = &library->games[library->count];
        game->appid = (uint32_t)pc5_json_number(&json, pc5_json_get(&json, g, "appid"), 0);
        uint32_t name = pc5_json_get(&json, g, "name");
        if (!game->appid || !name || pc5_json_text(&json, name, game->name, sizeof(game->name))) continue;
        for (char *c = game->name; *c; c++)
            if ((unsigned char)*c < 0x20) *c = ' ';
        library->count++;
    }
    qsort(library->games, (size_t)library->count, sizeof(Pc5SteamGame), by_name);
    for (int i = 0; i < library->count; i++)
        pc5_buf_printf(&list, "%u\t%s\n", library->games[i].appid, library->games[i].name);
    char path[PC5_PATH];
    if (!library_path(path, sizeof(path))) steam_write_whole(path, list.data ? list.data : (const uint8_t *)"", list.len);
    result = 0;
out:
    if (result) pc5_steam_library_free(library);
    pc5_buf_free(&buf);
    pc5_buf_free(&list);
    pc5_json_free(&json);
    return result;
}

/* ---- an installed game's record ------------------------------------------------------------- */

static void record_value(const char *dir, const char *key, char *out, size_t size)
{
    char path[PC5_PATH], want[40];
    Pc5Buf buf = { 0 };
    out[0] = 0;
    if (pc5_format(path, sizeof(path), "%s/" META "/record.txt", dir) || pc5_read_file(path, &buf, 1 << 20) ||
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

uint32_t pc5_steam_installed_app(const char *game_dir)
{
    char value[32];
    record_value(game_dir, "app", value, sizeof(value));
    return (uint32_t)strtoul(value, NULL, 10);
}

int pc5_steam_launch_option(const char *game_dir, char *path, size_t path_size, char *arguments, size_t arguments_size,
                            char *working, size_t working_size)
{
    if (!pc5_steam_installed_app(game_dir)) return -1;
    record_value(game_dir, "executable", path, path_size);
    record_value(game_dir, "arguments", arguments, arguments_size);
    record_value(game_dir, "working", working, working_size);
    return path[0] ? 0 : -1;
}

void pc5_steam_mark_installed(Pc5SteamLibrary *library, const char *root)
{
    char dir[PC5_PATH];
    DIR *d;
    struct dirent *e;
    if (pc5_format(dir, sizeof(dir), "%s/prefixes", root) || !(d = opendir(dir))) return;
    while ((e = readdir(d))) {
        char games[PC5_PATH];
        DIR *g;
        struct dirent *f;
        if (e->d_name[0] == '.' || pc5_format(games, sizeof(games), "%s/%s/drive_c/Games", dir, e->d_name) ||
            !(g = opendir(games)))
            continue;
        while ((f = readdir(g))) {
            char folder[PC5_PATH];
            if (f->d_name[0] == '.' || pc5_format(folder, sizeof(folder), "%s/%s", games, f->d_name)) continue;
            uint32_t app = pc5_steam_installed_app(folder);
            for (int i = 0; app && i < library->count; i++)
                if (library->games[i].appid == app) {
                    library->games[i].installed = 1;
                    pc5_copy(library->games[i].installed_id, sizeof(library->games[i].installed_id), e->d_name);
                }
        }
        closedir(g);
    }
    closedir(d);
}

/* ---- a job ---------------------------------------------------------------------------------- */

struct Pc5SteamJob {
    pthread_t thread;
    int started;
    pthread_mutex_t lock;
    volatile int cancel;
    int update;
    uint32_t appid;
    char name[PC5_NAME], language[24], install_dir[PC5_PATH], folder[PC5_PATH];
    Pc5SteamPhase phase;
    uint64_t done, total, game_size;
    uint32_t files_done, files;
    int signed_out;
    char error[PC5_ERROR];
};

static void fail(Pc5SteamJob *job, const char *error)
{
    pthread_mutex_lock(&job->lock);
    if (!job->error[0]) pc5_copy(job->error, sizeof(job->error), error);
    job->phase = job->cancel ? PC5_STEAM_CANCELLED : PC5_STEAM_FAILED;
    pthread_mutex_unlock(&job->lock);
}

static void set_phase(Pc5SteamJob *job, Pc5SteamPhase phase)
{
    pthread_mutex_lock(&job->lock);
    job->phase = phase;
    pthread_mutex_unlock(&job->lock);
}

static void folder_name(const char *text, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = text; *p && at + 1 < size; p++) {
        unsigned char c = (unsigned char)*p;
        out[at++] = (c < 0x20 || strchr(":*?\"<>|/\\", c)) ? ' ' : (char)c;
    }
    out[at] = 0;
    while (at && (out[at - 1] == ' ' || out[at - 1] == '.')) out[--at] = 0;
    if (!out[0]) pc5_copy(out, size, "Steam game");
}

/* Merged: a later depot's file over an earlier one's at the same path (any case). */
static void merge(SteamManifest *m)
{
    for (uint32_t i = 0; i < m->file_count; i++) {
        if (!m->files[i].path) continue;
        for (uint32_t k = i + 1; k < m->file_count; k++)
            if (m->files[k].path && !strcasecmp(m->files[i].path, m->files[k].path)) {
                if (m->files[i].directory && m->files[k].directory) {
                    pc5_free(m->files[k].path);
                    m->files[k].path = NULL;
                    continue;
                }
                pc5_free(m->files[i].path);
                m->files[i].path = NULL;
                break;
            }
    }
}

typedef struct Plan {
    SteamApp app;
    SteamManifest manifest;
    uint8_t keys[STEAM_DEPOTS][32];
    SteamServer servers[STEAM_SERVERS];
    int server_count;
} Plan;

/* What the newest build is: the app's depots, their keys, the manifests merged. */
static int plan_make(Pc5SteamJob *job, Cm *cm, uint32_t appid, Plan *plan, char *error, size_t size)
{
    memset(plan, 0, sizeof(*plan));
    if (steam_app_plan(cm, appid, job->language, &plan->app, error, size)) return -1;
    int count = steam_servers(plan->servers, STEAM_SERVERS, error, size);
    if (count <= 0) return -1;
    plan->server_count = count;
    int kept = 0;
    for (int i = 0; i < plan->app.depot_count; i++) {
        SteamDepot *d = &plan->app.depots[i];
        uint64_t code = 0;
        int r = steam_depot_key(cm, d->app, d->id, plan->keys[kept], error, size);
        if (!r) r = steam_manifest_code(cm, d->app, d->id, d->gid, &code, error, size);
        if (r > 0 && d->app != appid) {
            steam_say("PC5 Steam depot %u left out: Steam refused it to the account", d->id);
            continue;   /* a borrowed or DLC depot Steam refuses: left out */
        }
        if (r) return -1;
        if (steam_manifest_add(&plan->manifest, plan->servers, plan->server_count, d->id, d->gid, code, plan->keys[kept],
                               &job->cancel, error, size))
            return -1;
        plan->app.depots[kept++] = *d;
        if (job->cancel) return -1;
    }
    plan->app.depot_count = kept;
    merge(&plan->manifest);
    return 0;
}

static const uint8_t *key_of(const Plan *plan, uint32_t depot)
{
    for (int i = 0; i < plan->app.depot_count; i++)
        if (plan->app.depots[i].id == depot) return plan->keys[i];
    return NULL;
}

/* A text's lines as a sorted set of their hashes: the journal's chunks written already, the
 * record's files, looked up once per chunk or file without going through the whole text. */
typedef struct LineSet {
    uint64_t *hashes;
    size_t count;
} LineSet;

static uint64_t line_hash(const char *text, size_t size)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < size; i++) h = (h ^ (uint8_t)text[i]) * 1099511628211ull;
    return h;
}

static int hash_order(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

static int lineset_load(LineSet *set, const char *text, size_t size)
{
    size_t lines = 1;
    memset(set, 0, sizeof(*set));
    if (!text || !size) return 0;
    for (size_t i = 0; i < size; i++) lines += text[i] == '\n';
    if (!(set->hashes = pc5_alloc(sizeof(uint64_t) * lines))) return -1;
    for (size_t at = 0; at < size;) {
        const char *end = memchr(text + at, '\n', size - at);
        size_t n = end ? (size_t)(end - (text + at)) : size - at;
        if (n) set->hashes[set->count++] = line_hash(text + at, n);
        at += n + 1;
    }
    qsort(set->hashes, set->count, sizeof(uint64_t), hash_order);
    return 0;
}

static int lineset_has(const LineSet *set, const char *line)
{
    uint64_t h = line_hash(line, strlen(line));
    return set->count && bsearch(&h, set->hashes, set->count, sizeof(uint64_t), hash_order) != NULL;
}

/* Downloads plan's files (those marked in todo; NULL: all) into dir, its journal in journal_path. */
static int download(Pc5SteamJob *job, const Plan *plan, const uint8_t *todo, const char *dir, const char *journal_path,
                    char *error, size_t size)
{
    Pc5Buf journal = { 0 }, header = { 0 };
    LineSet written = { 0 };
    for (int i = 0; i < plan->app.depot_count; i++)
        pc5_buf_printf(&header, "%s%u:%llu", i ? "," : "#v1 ", plan->app.depots[i].id,
                       (unsigned long long)plan->app.depots[i].gid);
    pc5_buf_puts(&header, "\n");
    pc5_buf_terminate(&header);
    if (pc5_read_file(journal_path, &journal, 256u << 20) || pc5_buf_terminate(&journal) ||
        strncmp((char *)journal.data, (char *)header.data, header.len)) {
        /* none, or another build's: begun again */
        if (steam_write_whole(journal_path, header.data, header.len)) {
            snprintf(error, size, "%s", "The console couldn't keep the download's progress. Is it full?");
            pc5_buf_free(&journal);
            pc5_buf_free(&header);
            return -1;
        }
    } else if (lineset_load(&written, (const char *)journal.data, journal.len)) {
        snprintf(error, size, "%s", "Out of memory.");
        pc5_buf_free(&journal);
        pc5_buf_free(&header);
        return -1;
    }
    pc5_buf_free(&journal);
    pc5_buf_free(&header);
    FILE *out = fopen(journal_path, "a");
    if (!out) {
        pc5_free(written.hashes);
        snprintf(error, size, "%s", "The console couldn't keep the download's progress.");
        return -1;
    }
    uint64_t total = 0, left = 0;
    uint32_t files = 0;
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        if (!f->path || f->directory || (todo && !todo[i])) continue;
        files++;
        for (uint32_t k = 0; k < f->chunks; k++) {
            const SteamChunk *c = &plan->manifest.chunks[f->first_chunk + k];
            char line[PC5_PATH + 64];
            snprintf(line, sizeof(line), "%u\t%llu\t%s", f->depot, (unsigned long long)c->offset, f->path);
            total += c->compressed;
            if (!lineset_has(&written, line)) left += c->original;
        }
    }
    pthread_mutex_lock(&job->lock);
    job->total = total;
    job->files = files;
    pthread_mutex_unlock(&job->lock);
    uint64_t free_bytes = 0;
    if (!pc5_free_bytes(dir, &free_bytes) && left + (64u << 20) > free_bytes) {
        char need[32], have[32];
        pc5_size_text(left + (64u << 20), need, sizeof(need));
        pc5_size_text(free_bytes, have, sizeof(have));
        snprintf(error, size, "The game needs %s more; the console has %s free.", need, have);
        fclose(out);
        pc5_free(written.hashes);
        return -1;
    }
    uint8_t *chunk = pc5_alloc(64u << 20);
    int result = -1;
    if (!chunk) { snprintf(error, size, "%s", "Out of memory."); goto out; }
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        char path[PC5_PATH];
        if (!f->path || (todo && !todo[i])) continue;
        if (pc5_format(path, sizeof(path), "%s/%s", dir, f->path)) {
            snprintf(error, size, "%s", "A file's path is too long for the console.");
            goto out;
        }
        if (f->directory) {
            pc5_mkdirs(path);
            continue;
        }
        if (steam_parent_dirs(path)) {
            snprintf(error, size, "The console couldn't make a folder: %s.", strerror(errno));
            goto out;
        }
        int fd = open(path, O_WRONLY | O_CREAT, 0666);
        if (fd < 0) {
            snprintf(error, size, "The console couldn't make %s: %s.", f->path, strerror(errno));
            goto out;
        }
        int ok = !ftruncate(fd, (off_t)f->size);
        const uint8_t *key = key_of(plan, f->depot);
        for (uint32_t k = 0; ok && k < f->chunks; k++) {
            const SteamChunk *c = &plan->manifest.chunks[f->first_chunk + k];
            char line[PC5_PATH + 64];
            snprintf(line, sizeof(line), "%u\t%llu\t%s", f->depot, (unsigned long long)c->offset, f->path);
            if (lineset_has(&written, line)) {
                pthread_mutex_lock(&job->lock);
                job->done += c->compressed;
                pthread_mutex_unlock(&job->lock);
                continue;
            }
            if (job->cancel || !key ||
                steam_chunk_fetch(plan->servers, plan->server_count, f->depot, c, key, chunk, &job->cancel, error, size)) {
                ok = 0;
                break;
            }
            size_t written = 0;
            while (written < c->original) {
                ssize_t n = pwrite(fd, chunk + written, c->original - written, (off_t)(c->offset + written));
                if (n <= 0) break;
                written += (size_t)n;
            }
            if (written != c->original) {
                snprintf(error, size, "The console couldn't write %s: %s.", f->path, strerror(errno));
                ok = 0;
                break;
            }
            fprintf(out, "%s\n", line);
            fflush(out);
            pthread_mutex_lock(&job->lock);
            job->done += c->compressed;
            pthread_mutex_unlock(&job->lock);
        }
        close(fd);
        if (!ok) {
            if (!error[0]) snprintf(error, size, "%s", job->cancel ? "Stopped." : "A file of the game couldn't be written.");
            goto out;
        }
        pthread_mutex_lock(&job->lock);
        job->files_done++;
        pthread_mutex_unlock(&job->lock);
    }
    result = 0;
out:
    pc5_free(chunk);
    fclose(out);
    pc5_free(written.hashes);
    return result;
}

static int write_record(const char *dir, const Plan *plan, const char *language)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 }, tree = { 0 };
    const SteamLaunch *l = plan->app.launch_count ? &plan->app.launches[0] : NULL;
    int failed = pc5_buf_printf(&buf, "app\t%u\nname\t%s\nlanguage\t%s\nbranch\tpublic\n", plan->app.appid, plan->app.name,
                                language);
    pc5_buf_puts(&buf, "depots\t");
    for (int i = 0; i < plan->app.depot_count && !failed; i++)
        failed = pc5_buf_printf(&buf, "%s%u:%llu:%u", i ? "," : "", plan->app.depots[i].id,
                                (unsigned long long)plan->app.depots[i].gid, plan->app.depots[i].app);
    if (!failed && l)
        failed = pc5_buf_printf(&buf, "\nexecutable\t%s\narguments\t%s\nworking\t%s", l->executable, l->arguments, l->working);
    if (!failed) failed = pc5_buf_puts(&buf, "\n");
    for (uint32_t i = 0; i < plan->manifest.file_count && !failed; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        char hex[41];
        if (!f->path || f->directory) continue;
        steam_hex(f->sha, 20, hex);
        failed = pc5_buf_printf(&tree, "%s\t%llu\t%s\n", hex, (unsigned long long)f->size, f->path);
    }
    if (!failed) failed = pc5_format(path, sizeof(path), "%s/" META "/tree.txt", dir) ||
                          steam_write_whole(path, tree.data ? tree.data : (const uint8_t *)"", tree.len);
    if (!failed) failed = pc5_format(path, sizeof(path), "%s/" META "/record.txt", dir) || steam_write_whole(path, buf.data, buf.len);
    pc5_buf_free(&buf);
    pc5_buf_free(&tree);
    return failed ? -1 : 0;
}

/* The game's Steam app id beside it, and its launch options beside its program. */
static void write_launch(const char *dir, const Plan *plan)
{
    char path[PC5_PATH * 2], text[64];
    snprintf(text, sizeof(text), "%u\n", plan->app.appid);
    if (!pc5_format(path, sizeof(path), "%s/steam_appid.txt", dir) && !pc5_exists(path)) pc5_write_file(path, text, strlen(text));
    if (!plan->app.launch_count) return;
    const SteamLaunch *l = &plan->app.launches[0];
    char exe_dir[PC5_PATH];
    pc5_copy(exe_dir, sizeof(exe_dir), l->executable);
    char *slash = strrchr(exe_dir, '/');
    if (slash) {
        *slash = 0;
        if (!pc5_format(path, sizeof(path), "%s/%s/steam_appid.txt", dir, exe_dir) && !pc5_exists(path))
            pc5_write_file(path, text, strlen(text));
    }
    if (l->arguments[0] && !pc5_format(path, sizeof(path), "%s/%s%slaunch.txt", dir, slash ? exe_dir : "", slash ? "/" : "") &&
        !pc5_exists(path)) {
        char line[600];
        snprintf(line, sizeof(line), "%s\n", l->arguments);
        pc5_write_file(path, line, strlen(line));
    }
}

static void *install_main(void *arg)
{
    Pc5SteamJob *job = arg;
    char error[PC5_ERROR] = "", journal[PC5_PATH], name[PC5_NAME];
    int signed_out = 0;
    Plan *plan = pc5_alloc(sizeof(Plan));
    if (!plan) { fail(job, "Out of memory."); return NULL; }
    Cm *cm = steam_connect(&job->cancel, error, sizeof(error), &signed_out);
    if (!cm) {
        job->signed_out = signed_out;
        fail(job, error);
        goto out;
    }
    int r = plan_make(job, cm, job->appid, plan, error, sizeof(error));
    cm_close(cm);
    if (r) { fail(job, error[0] ? error : "The game's download couldn't be worked out."); goto out; }
    folder_name(plan->app.installdir, name, sizeof(name));
    pthread_mutex_lock(&job->lock);
    if (pc5_format(job->folder, sizeof(job->folder), "%s/%s", job->install_dir, name)) job->folder[0] = 0;
    for (uint32_t i = 0; i < plan->manifest.file_count; i++)
        if (plan->manifest.files[i].path && !plan->manifest.files[i].directory) job->game_size += plan->manifest.files[i].size;
    job->phase = PC5_STEAM_DOWNLOADING;
    pthread_mutex_unlock(&job->lock);
    if (!job->folder[0] || pc5_mkdirs(job->folder) ||
        pc5_format(journal, sizeof(journal), "%s/" META "/journal.txt", job->folder) || steam_parent_dirs(journal)) {
        fail(job, "PC5 couldn't make the game's folder in its INSTALL folder.");
        goto out;
    }
    if (download(job, plan, NULL, job->folder, journal, error, sizeof(error))) { fail(job, error); goto out; }
    if (write_record(job->folder, plan, plan->app.language)) { fail(job, "The console couldn't write the game's record."); goto out; }
    write_launch(job->folder, plan);
    unlink(journal);
    steam_say("PC5 Steam downloaded app %u", job->appid);
    set_phase(job, PC5_STEAM_DONE);
out:
    steam_manifest_free(&plan->manifest);
    pc5_free(plan);
    return NULL;
}

static Pc5SteamJob *job_new(char *error, size_t size)
{
    Pc5SteamJob *job = pc5_alloc(sizeof(Pc5SteamJob));
    if (!job) {
        snprintf(error, size, "%s", "Out of memory.");
        return NULL;
    }
    pthread_mutex_init(&job->lock, NULL);
    job->phase = PC5_STEAM_PLANNING;
    return job;
}

Pc5SteamJob *pc5_steam_install_begin(uint32_t appid, const char *name, const char *install_dir, const char *language,
                                     char *error, size_t size)
{
    if (!pc5_steam_signed_in(NULL, 0)) {
        snprintf(error, size, "%s", "Sign in to Steam first.");
        return NULL;
    }
    Pc5SteamJob *job = job_new(error, size);
    if (!job) return NULL;
    job->appid = appid;
    pc5_copy(job->name, sizeof(job->name), name);
    pc5_copy(job->language, sizeof(job->language), language ? language : "english");
    pc5_copy(job->install_dir, sizeof(job->install_dir), install_dir);
    if (pc5_thread_start(&job->thread, install_main, job, 0)) {
        snprintf(error, size, "%s", "PC5 couldn't start the download.");
        pthread_mutex_destroy(&job->lock);
        pc5_free(job);
        return NULL;
    }
    job->started = 1;
    return job;
}

/* ---- an update ------------------------------------------------------------------------------ */

static void *update_main(void *arg)
{
    Pc5SteamJob *job = arg;
    char error[PC5_ERROR] = "", journal[PC5_PATH], staging[PC5_PATH], tree_path[PC5_PATH];
    int signed_out = 0;
    Pc5Buf tree = { 0 };
    LineSet kept = { 0 };
    uint8_t *todo = NULL;
    Plan *plan = pc5_alloc(sizeof(Plan));
    if (!plan) { fail(job, "Out of memory."); return NULL; }
    Cm *cm = steam_connect(&job->cancel, error, sizeof(error), &signed_out);
    if (!cm) {
        job->signed_out = signed_out;
        fail(job, error);
        goto out;
    }
    int r = plan_make(job, cm, job->appid, plan, error, sizeof(error));
    cm_close(cm);
    if (r) { fail(job, error[0] ? error : "The game's update couldn't be worked out."); goto out; }
    if (pc5_format(journal, sizeof(journal), "%s/" META "/update/journal.txt", job->folder) ||
        pc5_format(staging, sizeof(staging), "%s/" META "/update/files", job->folder) ||
        pc5_format(tree_path, sizeof(tree_path), "%s/" META "/tree.txt", job->folder) || steam_parent_dirs(journal)) {
        fail(job, "The game's folder's path is too long.");
        goto out;
    }
    pc5_read_file(tree_path, &tree, 256u << 20);
    if (lineset_load(&kept, (const char *)tree.data, tree.len)) { fail(job, "Out of memory."); goto out; }
    pc5_buf_free(&tree);
    if (!(todo = pc5_alloc(plan->manifest.file_count + 1))) { fail(job, "Out of memory."); goto out; }
    uint32_t changed = 0;
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        char hex[41], line[PC5_PATH + 80], path[PC5_PATH];
        struct stat st;
        if (!f->path || f->directory) continue;
        steam_hex(f->sha, 20, hex);
        snprintf(line, sizeof(line), "%s\t%llu\t%s", hex, (unsigned long long)f->size, f->path);
        int same = lineset_has(&kept, line) && !pc5_format(path, sizeof(path), "%s/%s", job->folder, f->path) &&
                   !stat(path, &st) && (uint64_t)st.st_size == f->size;
        if (!same) { todo[i] = 1; changed++; }
    }
    pthread_mutex_lock(&job->lock);
    job->phase = PC5_STEAM_DOWNLOADING;
    pthread_mutex_unlock(&job->lock);
    steam_say("PC5 Steam update app %u: %u files changed", job->appid, changed);
    if (changed && download(job, plan, todo, staging, journal, error, sizeof(error))) { fail(job, error); goto out; }
    set_phase(job, PC5_STEAM_APPLYING);
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        char from[PC5_PATH], to[PC5_PATH];
        if (!f->path) continue;
        if (pc5_format(to, sizeof(to), "%s/%s", job->folder, f->path)) continue;
        if (f->directory) { pc5_mkdirs(to); continue; }
        if (!todo[i]) continue;
        struct stat st;
        if (pc5_format(from, sizeof(from), "%s/%s", staging, f->path) || steam_parent_dirs(to)) {
            fail(job, "The game's folder's path is too long.");
            goto out;
        }
        /* moved already by an update cut short before */
        if (rename(from, to) && !(errno == ENOENT && !stat(to, &st) && (uint64_t)st.st_size == f->size)) {
            steam_say("PC5 Steam update: %s not moved: %s", f->path, strerror(errno));
            fail(job, "The console couldn't put an updated file in place. Update again to finish it.");
            goto out;
        }
    }
    if (write_record(job->folder, plan, plan->app.language)) { fail(job, "The console couldn't write the game's record."); goto out; }
    unlink(journal);
    set_phase(job, PC5_STEAM_DONE);
out:
    pc5_free(todo);
    pc5_free(kept.hashes);
    pc5_buf_free(&tree);
    steam_manifest_free(&plan->manifest);
    pc5_free(plan);
    return NULL;
}

Pc5SteamJob *pc5_steam_update_begin(const char *game_dir, char *error, size_t size)
{
    uint32_t appid = pc5_steam_installed_app(game_dir);
    if (!appid) {
        snprintf(error, size, "%s", "This game wasn't installed from Steam.");
        return NULL;
    }
    Pc5SteamJob *job = job_new(error, size);
    if (!job) return NULL;
    job->update = 1;
    job->appid = appid;
    record_value(game_dir, "name", job->name, sizeof(job->name));
    record_value(game_dir, "language", job->language, sizeof(job->language));
    if (!job->language[0]) pc5_copy(job->language, sizeof(job->language), "english");
    pc5_copy(job->folder, sizeof(job->folder), game_dir);
    if (pc5_thread_start(&job->thread, update_main, job, 0)) {
        snprintf(error, size, "%s", "PC5 couldn't start the update.");
        pthread_mutex_destroy(&job->lock);
        pc5_free(job);
        return NULL;
    }
    job->started = 1;
    return job;
}

int pc5_steam_update_available(const char *game_dir, char *error, size_t size)
{
    char depots[2048], language[24];
    int signed_out = 0;
    uint32_t appid = pc5_steam_installed_app(game_dir);
    if (!appid) {
        snprintf(error, size, "%s", "This game wasn't installed from Steam.");
        return -1;
    }
    record_value(game_dir, "depots", depots, sizeof(depots));
    record_value(game_dir, "language", language, sizeof(language));
    Cm *cm = steam_connect(NULL, error, size, &signed_out);
    if (!cm) return -1;
    SteamApp *app = pc5_alloc(sizeof(SteamApp));
    int result = -1;
    if (app && !steam_app_plan(cm, appid, language[0] ? language : "english", app, error, size)) {
        result = 0;
        for (int i = 0; i < app->depot_count && !result; i++) {
            char want[64];
            snprintf(want, sizeof(want), "%u:%llu:", app->depots[i].id, (unsigned long long)app->depots[i].gid);
            if (!strstr(depots, want)) result = 1;
        }
    }
    pc5_free(app);
    cm_close(cm);
    return result;
}

void pc5_steam_status(Pc5SteamJob *job, Pc5SteamStatus *status)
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
    pc5_copy(status->title, sizeof(status->title), job->name);
    pthread_mutex_unlock(&job->lock);
}

void pc5_steam_cancel(Pc5SteamJob *job)
{
    if (job) job->cancel = 1;
}

void pc5_steam_end(Pc5SteamJob *job)
{
    if (!job) return;
    job->cancel = 1;
    if (job->started) pthread_join(job->thread, NULL);
    pthread_mutex_destroy(&job->lock);
    pc5_free(job);
}
