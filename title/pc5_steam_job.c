/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the account's Steam library, and a Steam game's download or update on a thread of its own
 * (pc5_steam_store.h): its depots planned, their keys and manifest codes, the manifests merged (a
 * later depot's file over an earlier one's), the files' chunks fetched several at once and written in
 * place with a journal (a download cut short goes on, with the plan kept from its start), then the game's
 * record, its steam_appid.txt and launch options; an update downloads the files whose content changed
 * into a staging folder, then moves them over the game's. After Playden's src/steam (depot_installer, steam_install_runner;
 * https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden contributors),
 * written again in C for PC5. */
#include "pc5_net.h"
#include "pc5_steam_base.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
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

/* text for a URL's query, into out. */
static void query_encode(const char *text, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = text; *p && at + 4 < size; p++) {
        int plain = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '.' ||
                    *p == '_' || *p == '~';
        at += (size_t)(plain ? snprintf(out + at, 2, "%c", *p) : snprintf(out + at, 4, "%%%02X", (unsigned char)*p));
    }
    out[at] = 0;
}

static int library_add(Pc5SteamLibrary *library, int *room, uint32_t appid, const char *name)
{
    if (library->count == *room) {
        int more = *room * 2 + 16;
        Pc5SteamGame *grown = pc5_realloc(library->games, sizeof(Pc5SteamGame) * (size_t)more);
        if (!grown) return -1;
        library->games = grown;
        *room = more;
    }
    Pc5SteamGame *game = &library->games[library->count++];
    memset(game, 0, sizeof(*game));
    game->appid = appid;
    pc5_copy(game->name, sizeof(game->name), name);
    for (char *c = game->name; *c; c++)
        if ((unsigned char)*c < 0x20) *c = ' ';
    return 0;
}

/* The games of the account's licenses that the owned games left out (a free game added to the
 * library and not played yet: CS2, Unturned, #1089), named by the store; its DLC, soundtracks,
 * tools and servers aren't games and stay out. How many were added. */
static int library_add_licensed(Pc5SteamLibrary *library, int *room, const uint32_t *apps, int app_count)
{
    enum { BATCH = 40 };
    uint32_t *missing = pc5_alloc(sizeof(uint32_t) * (size_t)(app_count + 1));
    int count = 0, added = 0;
    if (!missing) return 0;
    for (int i = 0; i < app_count; i++) {
        int have = !apps[i];
        for (int k = 0; k < library->count && !have; k++) have = library->games[k].appid == apps[i];
        for (int k = 0; k < count && !have; k++) have = missing[k] == apps[i];
        if (!have) missing[count++] = apps[i];
    }
    for (int from = 0; from < count; from += BATCH) {
        char input[BATCH * 24 + 160], encoded[sizeof(input) * 3], url[sizeof(encoded) + 96];
        size_t at = (size_t)snprintf(input, sizeof(input), "{\"ids\":[");
        for (int i = from; i < count && i < from + BATCH; i++)
            at += (size_t)snprintf(input + at, sizeof(input) - at, "%s{\"appid\":%u}", i > from ? "," : "", (unsigned)missing[i]);
        snprintf(input + at, sizeof(input) - at, "],\"context\":{\"language\":\"english\",\"country_code\":\"US\"},\"data_request\":{}}");
        query_encode(input, encoded, sizeof(encoded));
        snprintf(url, sizeof(url), "https://api.steampowered.com/IStoreBrowseService/GetItems/v1/?input_json=%s", encoded);
        Pc5Buf buf = { 0 };
        Pc5Json json = { 0 };
        int status = 0;
        if (!steam_net.get(steam_net.context, url, &buf, 4u << 20, &status) && status == 200 && !pc5_buf_terminate(&buf) &&
            !pc5_json_parse(&json, (char *)buf.data, buf.len, 200000)) {
            uint32_t items = pc5_json_get(&json, pc5_json_get(&json, 0, "response"), "store_items");
            for (uint32_t i = 0; items && i < json.tokens[items].children; i++) {
                uint32_t item = pc5_json_item(&json, items, i), name = item ? pc5_json_get(&json, item, "name") : 0;
                char text[PC5_NAME];
                uint32_t appid = item ? (uint32_t)pc5_json_number(&json, pc5_json_get(&json, item, "appid"), 0) : 0;
                /* the store's app type: 0 a game (left out of the answer when it is 0) */
                int type = item ? (int)pc5_json_number(&json, pc5_json_get(&json, item, "type"), 0) : -1;
                int found = item ? (int)pc5_json_number(&json, pc5_json_get(&json, item, "success"), 1) : 0;
                int asked = 0;
                for (int k = from; k < count && k < from + BATCH && !asked; k++) asked = missing[k] == appid;
                if (!asked || found != 1 || type != 0 || !name || pc5_json_text(&json, name, text, sizeof(text)) || !text[0])
                    continue;
                if (library_add(library, room, appid, text)) break;
                added++;
            }
            pc5_json_free(&json);
        } else {
            steam_say("PC5 Steam library: the store didn't name %d licensed apps (%d)", count - from < BATCH ? count - from : BATCH,
                      status);
        }
        pc5_buf_free(&buf);
    }
    pc5_free(missing);
    return added;
}

int pc5_steam_library_load(Pc5SteamLibrary *library, char *error, size_t size, int *signed_out)
{
    char token[4200], url[4600], encoded[4400], why[PC5_ERROR] = "";
    Pc5Buf buf = { 0 }, list = { 0 };
    Pc5Json json = { 0 };
    uint32_t *licensed = NULL;
    int status = 0, result = -1, licensed_count = 0, room = 0;
    memset(library, 0, sizeof(*library));
    Cm *cm = steam_connect(NULL, error, size, signed_out);
    if (!cm) return -1;
    uint64_t steamid = cm_steamid(cm);
    int r = steam_access_token(cm, token, sizeof(token), error, size);
    /* the licenses as well: Steam's own library is made from them */
    if (!r && steam_licensed_apps(cm, &licensed, &licensed_count, why, sizeof(why)))
        steam_say("PC5 Steam library: no licenses: %s", why);
    cm_close(cm);
    if (r) return -1;
    query_encode(token, encoded, sizeof(encoded));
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
    room = (int)n + 1;
    if (!(library->games = pc5_alloc(sizeof(Pc5SteamGame) * (size_t)room))) goto out;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t g = pc5_json_item(&json, games, i);
        if (!g) break;
        char text[PC5_NAME];
        uint32_t appid = (uint32_t)pc5_json_number(&json, pc5_json_get(&json, g, "appid"), 0);
        uint32_t name = pc5_json_get(&json, g, "name");
        if (!appid || !name || pc5_json_text(&json, name, text, sizeof(text))) continue;
        library_add(library, &room, appid, text);
    }
    int owned_games = library->count;
    int added = library_add_licensed(library, &room, licensed, licensed_count);
    steam_say("PC5 Steam library: %d owned games, %d licensed apps, %d more games from them", owned_games, licensed_count,
              added);
    qsort(library->games, (size_t)library->count, sizeof(Pc5SteamGame), by_name);
    for (int i = 0; i < library->count; i++)
        pc5_buf_printf(&list, "%u\t%s\n", library->games[i].appid, library->games[i].name);
    char path[PC5_PATH];
    if (!library_path(path, sizeof(path))) steam_write_whole(path, list.data ? list.data : (const uint8_t *)"", list.len);
    result = 0;
out:
    if (result) pc5_steam_library_free(library);
    pc5_free(licensed);
    pc5_buf_free(&buf);
    pc5_buf_free(&list);
    pc5_json_free(&json);
    return result;
}

/* ---- an installed game's record ------------------------------------------------------------- */

/* key's value in a file of "key<tab>value" lines (a record, a kept plan), "" when there is none. */
static void file_value(const char *path, const char *key, char *out, size_t size)
{
    char want[40];
    Pc5Buf buf = { 0 };
    out[0] = 0;
    if (pc5_read_file(path, &buf, 1 << 20) || pc5_buf_terminate(&buf)) {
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

static void record_value(const char *dir, const char *key, char *out, size_t size)
{
    char path[PC5_PATH];
    out[0] = 0;
    if (!pc5_format(path, sizeof(path), "%s/" META "/record.txt", dir)) file_value(path, key, out, size);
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
    const SteamApp *asked;       /* an update's app as Steam described it already, or NULL */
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

/* ---- the plan kept, for a download that goes on ------------------------------------------------
 *
 * What Steam said of the build stays beside the journal until the game is whole: plan.txt (the
 * record's lines) and lists/<depot>_<gid>.zip (each manifest as a server gave it; the depots' keys
 * are never kept). A download that goes on reads them, and asks Steam only for the keys and the
 * servers; it finishes the build it began, whatever has come out since. */

/* What a record and a kept plan say of the build: 0, or -1. */
static int plan_text(Pc5Buf *buf, const Plan *plan)
{
    const SteamLaunch *l = plan->app.launch_count ? &plan->app.launches[0] : NULL;
    int failed = pc5_buf_printf(buf, "app\t%u\nname\t%s\nlanguage\t%s\nbranch\tpublic\n", plan->app.appid, plan->app.name,
                                plan->app.language);
    if (!failed) failed = pc5_buf_puts(buf, "depots\t");
    for (int i = 0; i < plan->app.depot_count && !failed; i++)
        failed = pc5_buf_printf(buf, "%s%u:%llu:%u", i ? "," : "", plan->app.depots[i].id,
                                (unsigned long long)plan->app.depots[i].gid, plan->app.depots[i].app);
    if (!failed && l)
        failed = pc5_buf_printf(buf, "\nexecutable\t%s\narguments\t%s\nworking\t%s", l->executable, l->arguments, l->working);
    if (!failed) failed = pc5_buf_puts(buf, "\n");
    return failed ? -1 : 0;
}

/* Where the job keeps its plan: the game's .pc5-steam, an update's in its own folder there. */
static int kept_dir(const Pc5SteamJob *job, char *out, size_t size)
{
    return !job->folder[0] || pc5_format(out, size, "%s/" META "%s", job->folder, job->update ? "/update" : "") ? -1 : 0;
}

static int list_path(char *out, size_t size, const char *kept, uint32_t depot, uint64_t gid)
{
    return pc5_format(out, size, "%s/lists/%u_%llu.zip", kept, depot, (unsigned long long)gid);
}

/* A depot's list of files as kept once the game is whole (.pc5-steam/manifests): the next update
 * fetches only the lists of depots that changed. */
static int list_saved(char *out, size_t size, const char *folder, uint32_t depot, uint64_t gid)
{
    return pc5_format(out, size, "%s/" META "/manifests/%u_%llu.zip", folder, depot, (unsigned long long)gid);
}

/* The plan's lists moved from where the job kept them; those of builds gone by dropped. */
static void lists_save(const Pc5SteamJob *job, const Plan *plan)
{
    char kept[PC5_PATH], dir[PC5_PATH], from[PC5_PATH], to[PC5_PATH];
    DIR *d;
    struct dirent *e;
    if (kept_dir(job, kept, sizeof(kept)) || pc5_format(dir, sizeof(dir), "%s/" META "/manifests", job->folder) ||
        pc5_mkdirs(dir))
        return;
    for (int i = 0; i < plan->app.depot_count; i++) {
        const SteamDepot *p = &plan->app.depots[i];
        if (!list_path(from, sizeof(from), kept, p->id, p->gid) && !list_saved(to, sizeof(to), job->folder, p->id, p->gid))
            (void)rename(from, to);   /* none there: the one saved before stays */
    }
    if (!(d = opendir(dir))) return;
    while ((e = readdir(d))) {
        int wanted = e->d_name[0] == '.';
        for (int i = 0; !wanted && i < plan->app.depot_count; i++) {
            char name[64];
            snprintf(name, sizeof(name), "%u_%llu.zip", plan->app.depots[i].id, (unsigned long long)plan->app.depots[i].gid);
            wanted = !strcmp(e->d_name, name);
        }
        if (!wanted && !pc5_format(from, sizeof(from), "%s/%s", dir, e->d_name)) unlink(from);
    }
    closedir(d);
}

/* The saved list of a depot's build into the manifest, and into keep (the job's kept plan): 0, or
 * -1 when there is none that reads. */
static int list_reuse(const Pc5SteamJob *job, Plan *plan, const SteamDepot *d, const uint8_t key[32], const char *keep)
{
    char path[PC5_PATH];
    Pc5Buf zip = { 0 };
    int result = -1;
    if (job->folder[0] && !list_saved(path, sizeof(path), job->folder, d->id, d->gid) &&
        !steam_manifest_load(&plan->manifest, path, d->id, d->gid, key)) {
        result = 0;
        if (keep && !pc5_read_file(path, &zip, 64u << 20)) steam_write_whole(keep, zip.data, zip.len);
    }
    pc5_buf_free(&zip);
    return result;
}

static void kept_save(const char *kept, const Plan *plan)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (!plan_text(&buf, plan) && !pc5_format(path, sizeof(path), "%s/plan.txt", kept))
        steam_write_whole(path, buf.data, buf.len);   /* not kept: Steam is asked again */
    pc5_buf_free(&buf);
}

static void kept_drop(const char *kept)
{
    char lists[PC5_PATH], path[PC5_PATH];
    DIR *d;
    struct dirent *e;
    if (!pc5_format(path, sizeof(path), "%s/plan.txt", kept)) unlink(path);   /* first: it vouches for the lists */
    if (!pc5_format(lists, sizeof(lists), "%s/lists", kept) && (d = opendir(lists))) {
        while ((e = readdir(d)))
            if (e->d_name[0] != '.' && !pc5_format(path, sizeof(path), "%s/%s", lists, e->d_name)) unlink(path);
        closedir(d);
        rmdir(lists);
    }
    rmdir(kept);   /* when nothing else is in it */
}

/* After a plan that couldn't be made: what was half kept goes, and a new game's folder if empty. */
static void kept_unfinished(const Pc5SteamJob *job)
{
    char kept[PC5_PATH], path[PC5_PATH];
    if (kept_dir(job, kept, sizeof(kept)) || pc5_format(path, sizeof(path), "%s/plan.txt", kept) || pc5_exists(path)) return;
    kept_drop(kept);
    if (!job->update) rmdir(job->folder);
}

/* The folder in install_dir with a kept plan of appid's, into folder: 0, or -1. */
static int kept_find(const char *install_dir, uint32_t appid, char *folder, size_t size)
{
    DIR *d = opendir(install_dir);
    struct dirent *e;
    int result = -1;
    while (d && result && (e = readdir(d))) {
        char path[PC5_PATH], value[32];
        if (e->d_name[0] == '.' || pc5_format(path, sizeof(path), "%s/%s/" META "/plan.txt", install_dir, e->d_name)) continue;
        file_value(path, "app", value, sizeof(value));
        if ((uint32_t)strtoul(value, NULL, 10) == appid && !pc5_format(folder, size, "%s/%s", install_dir, e->d_name))
            result = 0;
    }
    if (d) closedir(d);
    return result;
}

static void set_folder(Pc5SteamJob *job, const char *folder)
{
    pthread_mutex_lock(&job->lock);
    pc5_copy(job->folder, sizeof(job->folder), folder);
    pthread_mutex_unlock(&job->lock);
}

/* What the newest build is: the app's depots, their keys, the manifests merged; kept as it comes. */
static int plan_make(Pc5SteamJob *job, Cm *cm, Plan *plan, char *error, size_t size)
{
    char kept[PC5_PATH] = "", path[PC5_PATH], name[PC5_NAME];
    memset(plan, 0, sizeof(*plan));
    if (job->asked) plan->app = *job->asked;
    else if (steam_app_plan(cm, job->appid, job->language, &plan->app, error, size)) return -1;
    int count = steam_servers(plan->servers, STEAM_SERVERS, error, size);
    if (count <= 0) return -1;
    plan->server_count = count;
    if (!job->update) {
        folder_name(plan->app.installdir, name, sizeof(name));
        set_folder(job, pc5_format(path, sizeof(path), "%s/%s", job->install_dir, name) ? "" : path);
    }
    if (kept_dir(job, kept, sizeof(kept))) kept[0] = 0;
    else kept_drop(kept);   /* none of an earlier try's left */
    int taken = 0;
    for (int i = 0; i < plan->app.depot_count; i++) {
        SteamDepot *d = &plan->app.depots[i];
        uint64_t code = 0;
        int r = steam_depot_key(cm, d->app, d->id, plan->keys[taken], error, size);
        const char *keep = kept[0] && !list_path(path, sizeof(path), kept, d->id, d->gid) ? path : NULL;
        if (!r && !list_reuse(job, plan, d, plan->keys[taken], keep)) {   /* this build's, saved before */
            plan->app.depots[taken++] = *d;
            if (job->cancel) return -1;
            continue;
        }
        if (!r) r = steam_manifest_code(cm, d->app, d->id, d->gid, &code, error, size);
        if (r > 0 && d->app != job->appid) {
            steam_say("PC5 Steam depot %u left out: Steam refused it to the account", d->id);
            continue;   /* a borrowed or DLC depot Steam refuses: left out */
        }
        if (r) return -1;
        if (steam_manifest_add(&plan->manifest, plan->servers, plan->server_count, d->id, d->gid, code, plan->keys[taken],
                               keep, &job->cancel, error, size))
            return -1;
        plan->app.depots[taken++] = *d;
        if (job->cancel) return -1;
    }
    plan->app.depot_count = taken;
    merge(&plan->manifest);
    if (kept[0]) kept_save(kept, plan);   /* last: every list is there */
    return 0;
}

/* The kept plan into plan, its keys asked for anew: 0; 1 when there is none that can be used (Steam
 * is then asked as for a new download); -1 with why. */
static int plan_load(Pc5SteamJob *job, Cm *cm, const char *kept, Plan *plan, char *error, size_t size)
{
    enum { DEPOT_LINE = STEAM_DEPOTS * 48 };
    char path[PC5_PATH], value[32];
    memset(plan, 0, sizeof(*plan));
    if (pc5_format(path, sizeof(path), "%s/plan.txt", kept)) return 1;
    file_value(path, "app", value, sizeof(value));
    if ((uint32_t)strtoul(value, NULL, 10) != job->appid) return 1;
    SteamLaunch *l = &plan->app.launches[0];
    plan->app.appid = job->appid;
    file_value(path, "name", plan->app.name, sizeof(plan->app.name));
    file_value(path, "language", plan->app.language, sizeof(plan->app.language));
    file_value(path, "executable", l->executable, sizeof(l->executable));
    file_value(path, "arguments", l->arguments, sizeof(l->arguments));
    file_value(path, "working", l->working, sizeof(l->working));
    plan->app.launch_count = l->executable[0] != 0;
    char *depots = pc5_alloc(DEPOT_LINE);
    if (!depots) {
        snprintf(error, size, "%s", "Out of memory.");
        return -1;
    }
    file_value(path, "depots", depots, DEPOT_LINE);
    for (const char *p = depots; *p && plan->app.depot_count < STEAM_DEPOTS;) {
        SteamDepot *d = &plan->app.depots[plan->app.depot_count];
        unsigned long long gid;
        if (sscanf(p, "%u:%llu:%u", &d->id, &gid, &d->app) != 3) break;
        d->gid = gid;
        plan->app.depot_count++;
        const char *comma = strchr(p, ',');
        p = comma ? comma + 1 : p + strlen(p);
    }
    pc5_free(depots);
    if (!plan->app.depot_count) return 1;
    for (int i = 0; i < plan->app.depot_count; i++) {
        const SteamDepot *d = &plan->app.depots[i];
        int r = job->cancel ? -1 : steam_depot_key(cm, d->app, d->id, plan->keys[i], error, size);
        if (r > 0) return 1;   /* refused since: planned afresh */
        if (r) return -1;
    }
    for (int i = 0; i < plan->app.depot_count; i++) {
        const SteamDepot *d = &plan->app.depots[i];
        if (list_path(path, sizeof(path), kept, d->id, d->gid) ||
            steam_manifest_load(&plan->manifest, path, d->id, d->gid, plan->keys[i])) {
            steam_manifest_free(&plan->manifest);
            return 1;
        }
    }
    int count = steam_servers(plan->servers, STEAM_SERVERS, error, size);
    if (count <= 0) return -1;
    plan->server_count = count;
    merge(&plan->manifest);
    return 0;
}

/* The job's plan: the one kept since its download began, else what Steam says now (*was_kept: which). */
static int plan_get(Pc5SteamJob *job, Cm *cm, Plan *plan, int *was_kept, char *error, size_t size)
{
    char kept[PC5_PATH], folder[PC5_PATH];
    uint64_t began = steam_now_ms();
    int r = 1;
    *was_kept = 0;
    if (!job->update && !kept_find(job->install_dir, job->appid, folder, sizeof(folder))) set_folder(job, folder);
    if (!kept_dir(job, kept, sizeof(kept))) r = plan_load(job, cm, kept, plan, error, size);
    if (r > 0) {
        error[0] = 0;
        r = plan_make(job, cm, plan, error, size);
    } else {
        *was_kept = !r;
    }
    if (!r) {
        unsigned ms = (unsigned)(steam_now_ms() - began);
        steam_say("PC5 Steam plan for app %u: %u.%u s (%s)", job->appid, ms / 1000, ms % 1000 / 100,
                  *was_kept ? "saved" : "from Steam");
    }
    return r;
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

/* ---- the chunks, several fetched at once ------------------------------------------------------ */

enum {
    FETCHERS = 8,              /* chunks on their way at once, each on a connection of its own */
    FETCH_SERVERS = 4,         /* spread over this many of the best servers */
    FETCH_MEMORY = 64 << 20,   /* the fetchers' chunk buffers together, at most */
    FETCH_ROUNDS = 6,          /* a chunk's rounds of tries with nothing written by anyone, then no more */
};
static int fetch_wait_ms = 5000;   /* between those rounds (tests shorten it) */
static int home_again_ms = 60000;  /* away from its own server this long, a fetcher asks it again */
enum { DOWNLOAD_UNSERVED = -2 };   /* download(): Steam gave nothing at all of what was wanted */

/* A chunk to fetch: its file and itself, as indexes into the manifest. */
typedef struct Want {
    uint32_t file, chunk;
} Want;

typedef struct Download {
    Pc5SteamJob *job;
    const Plan *plan;
    const char *dir;
    FILE *journal;
    const Want *wants;
    uint32_t count, next, written;   /* wants; the one to take next; those on the disk */
    uint32_t *left;                  /* each file's chunks still to be written */
    atomic_int *fds;                 /* each file's descriptor, -1 when it isn't open */
    uint32_t biggest;                /* the largest chunk to be written */
    pthread_mutex_t lock;            /* next, written, left, journal, bytes, times, running, no_memory, error */
    pthread_mutex_t open_lock;       /* a file is opened once */
    volatile int stop;               /* the user's Stop, or the first error */
    int running, no_memory;          /* no_memory: a fetcher got none for its chunks */
    int unserved;                    /* the error is Steam not delivering a chunk */
    uint64_t bytes;
    SteamTimes times;
    char error[PC5_ERROR];
} Download;

typedef struct Fetcher {
    pthread_t thread;
    Download *download;
    int number;
} Fetcher;

/* A chunk's line in the journal. */
static void chunk_line(char *line, size_t size, const SteamFile *f, const SteamChunk *c)
{
    snprintf(line, size, "%u\t%llu\t%s", f->depot, (unsigned long long)c->offset, f->path);
}

/* dir's file f made at its size, its folders too: its descriptor, or -1 with why. */
static int open_file(const char *dir, const SteamFile *f, char *error, size_t size)
{
    char path[PC5_PATH];
    if (pc5_format(path, sizeof(path), "%s/%s", dir, f->path)) {
        snprintf(error, size, "%s", "A file's path is too long for the console.");
        return -1;
    }
    if (steam_parent_dirs(path)) {
        snprintf(error, size, "The console couldn't make a folder: %s.", strerror(errno));
        return -1;
    }
    int fd = open(path, O_WRONLY | O_CREAT, 0666);
    if (fd < 0 || ftruncate(fd, (off_t)f->size)) {
        snprintf(error, size, "The console couldn't make %s: %s.", f->path, strerror(errno));
        if (fd >= 0) close(fd);
        return -1;
    }
    return fd;
}

/* The first error is the download's, and stops the other fetchers. */
static void download_failed(Download *d, const char *error, int unserved)
{
    pthread_mutex_lock(&d->lock);
    if (!d->error[0]) {
        pc5_copy(d->error, sizeof(d->error), error);
        d->unserved = unserved;
    }
    d->stop = 1;
    pthread_mutex_unlock(&d->lock);
}

/* One chunk fetched into buffer (asked of *server first, which comes back as the one that served
 * it), written into its file and noted in the journal: 0; 1 with why when Steam didn't deliver it,
 * so it can be asked for again; -1 with why for what trying again won't mend. */
static int fetch_one(Download *d, const Want *want, int *server, uint8_t *buffer, SteamTimes *times, char *error,
                     size_t size)
{
    const Plan *plan = d->plan;
    const SteamFile *f = &plan->manifest.files[want->file];
    const SteamChunk *c = &plan->manifest.chunks[want->chunk];
    const uint8_t *key = key_of(plan, f->depot);
    if (!key) {
        snprintf(error, size, "Steam didn't give the key for part of the game (depot %u).", f->depot);
        return -1;
    }
    if (steam_chunk_fetch(plan->servers, plan->server_count, server, f->depot, c, key, buffer, &d->stop, times, error, size))
        return 1;
    uint64_t came = steam_now_ms();
    int fd = atomic_load(&d->fds[want->file]);
    if (fd < 0) {
        pthread_mutex_lock(&d->open_lock);
        if ((fd = atomic_load(&d->fds[want->file])) < 0 && (fd = open_file(d->dir, f, error, size)) >= 0)
            atomic_store(&d->fds[want->file], fd);
        pthread_mutex_unlock(&d->open_lock);
        if (fd < 0) return -1;
    }
    size_t written = 0;
    while (written < c->original) {
        ssize_t n = pwrite(fd, buffer + written, c->original - written, (off_t)(c->offset + written));
        if (n <= 0) break;
        written += (size_t)n;
    }
    if (written != c->original) {
        snprintf(error, size, "The console couldn't write %s: %s.", f->path, strerror(errno));
        return -1;
    }
    times->write += steam_now_ms() - came;
    char line[PC5_PATH + 64];
    chunk_line(line, sizeof(line), f, c);
    pthread_mutex_lock(&d->lock);
    fprintf(d->journal, "%s\n", line);
    fflush(d->journal);
    d->written++;
    d->bytes += c->compressed;
    int whole = !--d->left[want->file];
    pthread_mutex_unlock(&d->lock);
    /* every chunk of it is written, so no other fetcher has it */
    if (whole) close(atomic_exchange(&d->fds[want->file], -1));
    pthread_mutex_lock(&d->job->lock);
    d->job->done += c->compressed;
    d->job->files_done += (uint32_t)whole;
    pthread_mutex_unlock(&d->job->lock);
    return 0;
}

/* fetch_one, again while Steam doesn't deliver, until FETCH_ROUNDS rounds in a row passed with no
 * chunk written by anyone: a network gone for a while (or a console just woken) is waited out.
 * Each round goes on from the server after those the last one tried, so none is left unasked.
 * Rounds are counted, not time, as the clock may run on in rest mode. 0, or -1 when the download
 * is stopped or has now failed. */
static int fetch_patiently(Download *d, const Want *want, int *server, uint8_t *buffer, SteamTimes *times)
{
    char error[PC5_ERROR] = "";
    uint32_t seen = 0;
    int rounds = 0, r;
    for (;;) {
        r = fetch_one(d, want, server, buffer, times, error, sizeof(error));
        if (!r) return 0;
        pthread_mutex_lock(&d->lock);
        if (d->written != seen) {
            seen = d->written;
            rounds = 0;
        }
        pthread_mutex_unlock(&d->lock);
        if (r < 0 || ++rounds >= FETCH_ROUNDS) break;
        *server = (*server + STEAM_CHUNK_TRIES) % d->plan->server_count;
        if (steam_sleep_ms(fetch_wait_ms, &d->stop)) return -1;
    }
    download_failed(d, error, r > 0);
    return -1;
}

static void *fetch_main(void *arg)
{
    Fetcher *fetcher = arg;
    Download *d = fetcher->download;
    SteamTimes times = { 0, 0, 0 };
    int servers = d->plan->server_count < FETCH_SERVERS ? d->plan->server_count : FETCH_SERVERS;
    int own = fetcher->number % servers;
    int server = own;     /* then whichever served the last chunk */
    uint64_t away = 0;    /* when another than its own was first seen to serve it */
    uint8_t *buffer = pc5_alloc(d->biggest);
    /* With no memory it leaves the chunks to the others. */
    while (buffer && !d->stop && !d->job->cancel) {
        /* What moved it off its own server may have passed: asked again after a while. */
        if (server == own) {
            away = 0;
        } else if (!away) {
            away = steam_now_ms();
        } else if (steam_now_ms() - away >= (uint64_t)home_again_ms) {
            server = own;
            away = 0;
        }
        pthread_mutex_lock(&d->lock);
        uint32_t at = d->next < d->count ? d->next++ : d->count;
        pthread_mutex_unlock(&d->lock);
        if (at == d->count || fetch_patiently(d, &d->wants[at], &server, buffer, &times)) break;
    }
    pthread_mutex_lock(&d->lock);
    if (!buffer) d->no_memory = 1;
    pc5_free(buffer);
    d->times.network += times.network;
    d->times.unpack += times.unpack;
    d->times.write += times.write;
    d->running--;
    pthread_mutex_unlock(&d->lock);
    return NULL;
}

/* d's wants fetched by several threads at once, until all are written, one fails or the job is
 * stopped: how many fetched at once, 0 when none could start. */
static int fetch_all(Download *d)
{
    Fetcher fetchers[FETCHERS];
    int wanted = FETCHERS, started = 0;
    while (wanted > 1 && (uint64_t)wanted * d->biggest > FETCH_MEMORY) wanted--;
    if ((uint32_t)wanted > d->count) wanted = (int)d->count;
    for (; started < wanted; started++) {
        fetchers[started].download = d;
        fetchers[started].number = started;
        pthread_mutex_lock(&d->lock);
        d->running++;
        pthread_mutex_unlock(&d->lock);
        if (pc5_thread_start(&fetchers[started].thread, fetch_main, &fetchers[started], 0)) {
            pthread_mutex_lock(&d->lock);
            d->running--;
            pthread_mutex_unlock(&d->lock);
            break;
        }
    }
    for (;;) {
        pthread_mutex_lock(&d->lock);
        int running = d->running;
        pthread_mutex_unlock(&d->lock);
        if (!running) break;
        if (d->job->cancel) d->stop = 1;
        steam_sleep_ms(100, NULL);
    }
    for (int i = 0; i < started; i++) pthread_join(fetchers[i].thread, NULL);
    return started;
}

/* Downloads plan's files (those marked in todo; NULL: all) into dir, its journal in journal_path:
 * 0, -1 with why, or DOWNLOAD_UNSERVED with why. */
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
    uint32_t files = 0, chunks = 0;
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        if (!f->path || f->directory || (todo && !todo[i])) continue;
        files++;
        chunks += f->chunks;
        for (uint32_t k = 0; k < f->chunks; k++) {
            const SteamChunk *c = &plan->manifest.chunks[f->first_chunk + k];
            char line[PC5_PATH + 64];
            chunk_line(line, sizeof(line), f, c);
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
    Download d;
    memset(&d, 0, sizeof(d));
    d.job = job;
    d.plan = plan;
    d.dir = dir;
    d.journal = out;
    pthread_mutex_init(&d.lock, NULL);
    pthread_mutex_init(&d.open_lock, NULL);
    Want *wants = pc5_alloc(sizeof(Want) * ((size_t)chunks + 1));
    d.left = pc5_alloc(sizeof(uint32_t) * ((size_t)plan->manifest.file_count + 1));
    d.fds = pc5_alloc(sizeof(atomic_int) * ((size_t)plan->manifest.file_count + 1));
    int result = -1;
    if (!wants || !d.left || !d.fds) { snprintf(error, size, "%s", "Out of memory."); goto out; }
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) atomic_init(&d.fds[i], -1);
    d.wants = wants;
    /* The folders, and the files with nothing to fetch (empty, or written before), made now; the
     * chunks still wanted listed. */
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        if (!f->path || (todo && !todo[i])) continue;
        if (job->cancel) { snprintf(error, size, "%s", "Stopped."); goto out; }
        if (f->directory) {
            char path[PC5_PATH];
            if (pc5_format(path, sizeof(path), "%s/%s", dir, f->path)) {
                snprintf(error, size, "%s", "A file's path is too long for the console.");
                goto out;
            }
            pc5_mkdirs(path);
            continue;
        }
        uint64_t had = 0;
        /* A file noted as written: a new download's that has gone since is fetched again. An
         * update's has been moved over the game's by one cut short, and mustn't be made here anew. */
        char there[PC5_PATH];
        struct stat st;
        int gone = !todo && f->chunks && (pc5_format(there, sizeof(there), "%s/%s", dir, f->path) || stat(there, &st) ||
                                          (uint64_t)st.st_size != f->size);
        for (uint32_t k = 0; k < f->chunks; k++) {
            const SteamChunk *c = &plan->manifest.chunks[f->first_chunk + k];
            char line[PC5_PATH + 64];
            chunk_line(line, sizeof(line), f, c);
            if (!gone && lineset_has(&written, line)) { had += c->compressed; continue; }
            wants[d.count].file = i;
            wants[d.count].chunk = f->first_chunk + k;
            d.count++;
            d.left[i]++;
            if (c->original > d.biggest) d.biggest = c->original;
        }
        int whole = !d.left[i];
        if (whole && !f->chunks) {   /* an empty file; the other whole ones are written already */
            int fd = open_file(dir, f, error, size);
            if (fd < 0) goto out;
            close(fd);
        }
        pthread_mutex_lock(&job->lock);
        job->done += had;
        job->files_done += (uint32_t)whole;
        pthread_mutex_unlock(&job->lock);
    }
    uint64_t began = steam_now_ms();
    int at_once = fetch_all(&d);
    uint64_t took = steam_now_ms() - began;
    pc5_net_close_idle();   /* none of the fetchers' connections stay open behind them */
    for (uint32_t i = 0; i < plan->manifest.file_count; i++)
        if (atomic_load(&d.fds[i]) >= 0) close(atomic_load(&d.fds[i]));
    if (d.bytes) {
        char got[32], rate[32];
        pc5_size_text(d.bytes, got, sizeof(got));
        pc5_size_text(took ? d.bytes * 1000 / took : d.bytes, rate, sizeof(rate));
        steam_say("PC5 Steam fetched %s in %u s (%s/s), %d at once; summed over them: network %u s, unpacking %u s, "
                  "writing %u s", got, (unsigned)(took / 1000), rate, at_once, (unsigned)(d.times.network / 1000),
                  (unsigned)(d.times.unpack / 1000), (unsigned)(d.times.write / 1000));
    }
    if (d.written == d.count)
        result = 0;
    else if (d.error[0]) {
        snprintf(error, size, "%s", d.error);
        if (d.unserved && !d.written && !job->cancel) result = DOWNLOAD_UNSERVED;
    } else
        snprintf(error, size, "%s", job->cancel ? "Stopped." : d.no_memory ? "Out of memory." : "PC5 couldn't start the download.");
out:
    pthread_mutex_destroy(&d.lock);
    pthread_mutex_destroy(&d.open_lock);
    pc5_free(wants);
    pc5_free(d.left);
    pc5_free(d.fds);
    fclose(out);
    pc5_free(written.hashes);
    return result;
}

static int write_record(const char *dir, const Plan *plan)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 }, tree = { 0 };
    int failed = plan_text(&buf, plan);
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
    char error[PC5_ERROR] = "", journal[PC5_PATH], kept[PC5_PATH];
    int signed_out = 0, was_kept = 0;
    Plan *plan = pc5_alloc(sizeof(Plan));
    if (!plan) { fail(job, "Out of memory."); return NULL; }
    Cm *cm = steam_connect(&job->cancel, error, sizeof(error), &signed_out);
    if (!cm) {
        job->signed_out = signed_out;
        fail(job, error);
        goto out;
    }
    int r = plan_get(job, cm, plan, &was_kept, error, sizeof(error));
    cm_close(cm);
    if (r) {
        kept_unfinished(job);
        fail(job, error[0] ? error : "The game's download couldn't be worked out.");
        goto out;
    }
    pthread_mutex_lock(&job->lock);
    for (uint32_t i = 0; i < plan->manifest.file_count; i++)
        if (plan->manifest.files[i].path && !plan->manifest.files[i].directory) job->game_size += plan->manifest.files[i].size;
    job->phase = PC5_STEAM_DOWNLOADING;
    pthread_mutex_unlock(&job->lock);
    if (!job->folder[0] || pc5_mkdirs(job->folder) ||
        pc5_format(journal, sizeof(journal), "%s/" META "/journal.txt", job->folder) || steam_parent_dirs(journal)) {
        fail(job, "PC5 couldn't make the game's folder in its INSTALL folder.");
        goto out;
    }
    if ((r = download(job, plan, NULL, job->folder, journal, error, sizeof(error)))) {
        /* nothing came of a kept plan: its build may be gone, so the next try asks anew */
        if (r == DOWNLOAD_UNSERVED && was_kept && !kept_dir(job, kept, sizeof(kept))) kept_drop(kept);
        fail(job, error);
        goto out;
    }
    if (write_record(job->folder, plan)) { fail(job, "The console couldn't write the game's record."); goto out; }
    write_launch(job->folder, plan);
    unlink(journal);
    lists_save(job, plan);
    if (!kept_dir(job, kept, sizeof(kept))) kept_drop(kept);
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

/* The staged files moved over the game's: 0, or -1 with why (run again, the update finishes it). */
static int apply_update(const Pc5SteamJob *job, const Plan *plan, const uint8_t *todo, const char *staging,
                        const char *journal, char *error, size_t size)
{
    for (uint32_t i = 0; i < plan->manifest.file_count; i++) {
        const SteamFile *f = &plan->manifest.files[i];
        char from[PC5_PATH], to[PC5_PATH];
        struct stat st;
        if (!f->path) continue;
        if (pc5_format(to, sizeof(to), "%s/%s", job->folder, f->path)) continue;
        if (f->directory) { pc5_mkdirs(to); continue; }
        if (!todo[i]) continue;
        if (pc5_format(from, sizeof(from), "%s/%s", staging, f->path) || steam_parent_dirs(to)) {
            snprintf(error, size, "%s", "The game's folder's path is too long.");
            return -1;
        }
        if (!rename(from, to)) continue;
        int why = errno;
        /* moved already by an update cut short before */
        if (why == ENOENT && !stat(to, &st) && (uint64_t)st.st_size == f->size) continue;
        steam_say("PC5 Steam update: %s not moved: %s", f->path, strerror(why));
        if (why == ENOENT) unlink(journal);   /* neither staged nor in place: fetched again next time */
        snprintf(error, size, "%s", "The console couldn't put an updated file in place. Update again to finish it.");
        return -1;
    }
    return 0;
}

/* 1 when the game's file at path has size bytes, itself or, with PC5's Steam emulator standing
 * there (pc5_steam.h), Valve's library kept beside it: not fetched again for the stand-in. */
static int update_has(const char *path, uint64_t size)
{
    char valve[PC5_PATH];
    struct stat st;
    if (stat(path, &st)) return 0;
    if ((uint64_t)st.st_size == size) return 1;
    return !pc5_format(valve, sizeof(valve), "%s.pc5-valve", path) && !stat(valve, &st) && (uint64_t)st.st_size == size;
}

/* 1 when the record's depots are of app's builds (each one's manifest among them). */
static int depots_current(const char *depots, const SteamApp *app)
{
    for (int i = 0; i < app->depot_count; i++) {
        char want[64];
        snprintf(want, sizeof(want), "%u:%llu:", app->depots[i].id, (unsigned long long)app->depots[i].gid);
        if (!strstr(depots, want)) return 0;
    }
    return 1;
}

/* 1 when every file the record lists is in place at its size, and no update was left half done:
 * then, with the builds unchanged, there is nothing to fetch. */
static int update_whole(const Pc5SteamJob *job)
{
    char tree_path[PC5_PATH], path[PC5_PATH];
    Pc5Buf tree = { 0 };
    int whole = 0;
    if (pc5_format(path, sizeof(path), "%s/" META "/update/journal.txt", job->folder) || pc5_exists(path) ||
        pc5_format(tree_path, sizeof(tree_path), "%s/" META "/tree.txt", job->folder) ||
        pc5_read_file(tree_path, &tree, 256u << 20) || pc5_buf_terminate(&tree) || !tree.len)
        goto out;
    for (char *line = (char *)tree.data; line && *line;) {
        char *end = strchr(line, '\n'), *size = strchr(line, '\t');
        if (end) *end++ = 0;
        char *name = size ? strchr(size + 1, '\t') : NULL;
        if (!name || pc5_format(path, sizeof(path), "%s/%s", job->folder, name + 1) ||
            !update_has(path, strtoull(size + 1, NULL, 10)))
            goto out;
        line = end;
    }
    whole = 1;
out:
    pc5_buf_free(&tree);
    return whole;
}

static void *update_main(void *arg)
{
    Pc5SteamJob *job = arg;
    char error[PC5_ERROR] = "", journal[PC5_PATH], staging[PC5_PATH], tree_path[PC5_PATH], plan_dir[PC5_PATH];
    int signed_out = 0, was_kept = 0;
    Pc5Buf tree = { 0 };
    LineSet kept = { 0 };
    uint8_t *todo = NULL;
    SteamApp *asked = NULL;
    Plan *plan = pc5_alloc(sizeof(Plan));
    if (!plan) { fail(job, "Out of memory."); return NULL; }
    uint64_t began = steam_now_ms();
    int whole = update_whole(job);
    Cm *cm = steam_connect(&job->cancel, error, sizeof(error), &signed_out);
    if (!cm) {
        job->signed_out = signed_out;
        fail(job, error);
        goto out;
    }
    /* The files whole: Steam is asked for its builds alone first, and with the record's still the
     * newest there is no list of files to fetch and go through. */
    if (whole && (asked = pc5_alloc(sizeof(SteamApp)))) {
        char depots[2048];
        record_value(job->folder, "depots", depots, sizeof(depots));
        if (steam_app_plan(cm, job->appid, job->language, asked, error, sizeof(error))) {
            cm_close(cm);
            fail(job, error[0] ? error : "The game's update couldn't be worked out.");
            goto out;
        }
        if (depots_current(depots, asked)) {
            cm_close(cm);
            unsigned ms = (unsigned)(steam_now_ms() - began);
            steam_say("PC5 Steam update app %u: 0 files changed, the newest build (%u.%u s)", job->appid, ms / 1000,
                      ms % 1000 / 100);
            set_phase(job, PC5_STEAM_DONE);
            goto out;
        }
        job->asked = asked;
    }
    int r = plan_get(job, cm, plan, &was_kept, error, sizeof(error));
    cm_close(cm);
    if (r) {
        kept_unfinished(job);
        fail(job, error[0] ? error : "The game's update couldn't be worked out.");
        goto out;
    }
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
        if (!f->path || f->directory) continue;
        steam_hex(f->sha, 20, hex);
        snprintf(line, sizeof(line), "%s\t%llu\t%s", hex, (unsigned long long)f->size, f->path);
        int same = lineset_has(&kept, line) && !pc5_format(path, sizeof(path), "%s/%s", job->folder, f->path) &&
                   update_has(path, f->size);
        if (!same) { todo[i] = 1; changed++; }
    }
    pthread_mutex_lock(&job->lock);
    job->phase = PC5_STEAM_DOWNLOADING;
    pthread_mutex_unlock(&job->lock);
    steam_say("PC5 Steam update app %u: %u files changed", job->appid, changed);
    if (changed && (r = download(job, plan, todo, staging, journal, error, sizeof(error)))) {
        if (r == DOWNLOAD_UNSERVED && was_kept && !kept_dir(job, plan_dir, sizeof(plan_dir))) kept_drop(plan_dir);
        fail(job, error);
        goto out;
    }
    set_phase(job, PC5_STEAM_APPLYING);
    if (apply_update(job, plan, todo, staging, journal, error, sizeof(error))) { fail(job, error); goto out; }
    if (write_record(job->folder, plan)) { fail(job, "The console couldn't write the game's record."); goto out; }
    unlink(journal);
    lists_save(job, plan);
    if (!kept_dir(job, plan_dir, sizeof(plan_dir))) kept_drop(plan_dir);
    set_phase(job, PC5_STEAM_DONE);
out:
    pc5_free(todo);
    pc5_free(kept.hashes);
    pc5_buf_free(&tree);
    steam_manifest_free(&plan->manifest);
    pc5_free(plan);
    job->asked = NULL;
    pc5_free(asked);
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
        result = !depots_current(depots, app);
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
