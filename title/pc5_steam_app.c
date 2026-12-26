/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: what a Steam game is (pc5_steam_base.h): its appinfo through PICS (an access token first;
 * most apps answer with a SHA-1 only, their text then fetched from Steam's config CDN and checked),
 * the account's licenses' packages (binary KeyValues) for the depots it owns, and the depots to
 * install: Windows ones, global, on the public branch, in the player's language (else English),
 * 64-bit over 32-bit, the game's and its owned DLC's; and the program it starts with. After Playden's
 * src/steam/backend (app_info, library_client; https://github.com/leolobato/playden-ps5, GPL 3.0 or
 * later, Copyright Playden contributors), written again in C for PC5. */
#include "pc5_steam_base.h"
#include <strings.h>
#include <time.h>

/* ---- PICS ---------------------------------------------------------------------------------- */

typedef struct Tokens {
    uint32_t appid;
    uint64_t token;
} Tokens;

static int tokens_answer(void *context, const uint8_t *body, size_t size)
{
    Tokens *t = context;
    PbReader r;
    PbField f;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field != 3 || f.wire != 2) continue;
        PbReader a;
        PbField g;
        uint32_t appid = 0;
        uint64_t token = 0;
        pb_reader(&a, f.data, f.size);
        while (pb_next(&a, &g) > 0) {
            if (g.field == 1 && g.wire == 0) appid = (uint32_t)g.value;
            if (g.field == 2 && g.wire == 0) token = g.value;
        }
        if (appid == t->appid) t->token = token;
    }
    return 1;
}

typedef struct Info {
    uint32_t appid;
    Pc5Buf *text;             /* an app's VDF when it came whole */
    uint8_t sha[20];
    int have_sha;
    uint64_t size;
    char http_host[256];
    /* packages */
    uint32_t *apps, *depots;
    int app_count, depot_count, max;
    /* each answered package's line for the cache, the licenses asked about giving its change */
    Pc5Buf *lines;
    const SteamLicense *const *asked;
    int asked_count;
    int skip_free;            /* package 0 (Steam's free sub, every account's) left out of apps */
} Info;

/* A package's line as kept: "package<tab>change<tab>apps<tab>depots", the ids with commas. */
static void package_line(Info *in, uint32_t package, int app_from, int depot_from)
{
    for (int i = 0; in->lines && i < in->asked_count; i++) {
        if (in->asked[i]->package != package || !in->asked[i]->change) continue;
        pc5_buf_printf(in->lines, "%u\t%u\t", package, in->asked[i]->change);
        for (int k = app_from; k < in->app_count; k++) pc5_buf_printf(in->lines, "%u,", in->apps[k]);
        pc5_buf_puts(in->lines, "\t");
        for (int k = depot_from; k < in->depot_count; k++) pc5_buf_printf(in->lines, "%u,", in->depots[k]);
        pc5_buf_puts(in->lines, "\n");
        return;
    }
}

static int info_answer(void *context, const uint8_t *body, size_t size)
{
    Info *in = context;
    PbReader r;
    PbField f;
    int pending = 0;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 6 && f.wire == 0) pending = f.value != 0;
        else if (f.field == 8 && f.wire == 2 && f.size < sizeof(in->http_host)) {
            memcpy(in->http_host, f.data, f.size);
            in->http_host[f.size] = 0;
        } else if (f.field == 1 && f.wire == 2 && in->text) {
            PbReader a;
            PbField g;
            uint32_t appid = 0;
            const uint8_t *buffer = NULL;
            size_t buffer_size = 0;
            pb_reader(&a, f.data, f.size);
            while (pb_next(&a, &g) > 0) {
                if (g.field == 1 && g.wire == 0) appid = (uint32_t)g.value;
                else if (g.field == 4 && g.wire == 2 && g.size == 20) { memcpy(in->sha, g.data, 20); in->have_sha = 1; }
                else if (g.field == 5 && g.wire == 2) { buffer = g.data; buffer_size = g.size; }
                else if (g.field == 7 && g.wire == 0) in->size = g.value;
            }
            if (appid == in->appid && buffer && buffer_size) {
                in->text->len = 0;
                pc5_buf_put(in->text, buffer, buffer_size);
            }
        } else if (f.field == 3 && f.wire == 2 && in->apps) {
            PbReader a;
            PbField g;
            const uint8_t *buffer = NULL;
            size_t buffer_size = 0;
            uint32_t package = 0;
            int app_from = in->app_count, depot_from = in->depot_count;
            pb_reader(&a, f.data, f.size);
            while (pb_next(&a, &g) > 0) {
                if (g.field == 1 && g.wire == 0) package = (uint32_t)g.value;
                else if (g.field == 5 && g.wire == 2) { buffer = g.data; buffer_size = g.size; }
            }
            if (buffer && buffer_size > 4) {
                /* u32 1, then binary KeyValues: <package> { appids {...} depotids {...} } */
                int n = bkv_ids(buffer + 4, buffer_size - 4, "appids", in->apps + in->app_count, in->max - in->app_count);
                if (n > 0) in->app_count += n;
                n = bkv_ids(buffer + 4, buffer_size - 4, "depotids", in->depots + in->depot_count, in->max - in->depot_count);
                if (n > 0) in->depot_count += n;
                package_line(in, package, app_from, depot_from);
                if (in->skip_free && !package) in->app_count = app_from, in->depot_count = depot_from;
            }
        }
    }
    return !pending;   /* more parts to come while Steam says so */
}

int steam_appinfo(Cm *cm, uint32_t appid, Pc5Buf *out, char *error, size_t size)
{
    Pc5Buf req = { 0 }, app = { 0 };
    Tokens tokens = { appid, 0 };
    Info info;
    int eresult = 0, result = -1;
    memset(&info, 0, sizeof(info));
    info.appid = appid;
    info.text = out;
    out->len = 0;
    if (pb_varint(&req, 2, appid) || cm_job(cm, EMSG_PICS_TOKENS, NULL, &req, tokens_answer, &tokens, &eresult, 20000)) {
        snprintf(error, size, "%s", "Steam didn't answer about the game. Try again later.");
        goto out;
    }
    req.len = 0;
    if (pb_varint(&app, 1, appid) || pb_varint(&app, 2, tokens.token) || pb_bytes(&req, 2, app.data, app.len) ||
        cm_job(cm, EMSG_PICS_INFO, NULL, &req, info_answer, &info, &eresult, 30000) || eresult != 1) {
        snprintf(error, size, "%s", "Steam didn't describe the game. Try again later.");
        goto out;
    }
    if (!out->len && info.have_sha) {
        /* the text by its SHA-1, from Steam's config CDN */
        char hex[41], url[512];
        Pc5Buf gz = { 0 };
        int status = 0;
        steam_hex(info.sha, 20, hex);
        const char *host = info.http_host[0] ? info.http_host : "clientconfig.akamai.steamstatic.com";
        for (const char *p = host; *p; p++)
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-'))
                host = "clientconfig.akamai.steamstatic.com";
        snprintf(url, sizeof(url), "https://%s/appinfo/%u/sha/%s.txt.gz", host, appid, hex);
        int ok = !steam_net.get(steam_net.context, url, &gz, 8u << 20, &status) && status == 200 &&
                 !steam_gunzip(gz.data, gz.len, 4u << 20, out);
        pc5_buf_free(&gz);
        if (ok) {
            while (out->len && !out->data[out->len - 1]) out->len--;
            uint8_t digest[20];
            steam_sha1(out->data, out->len, digest);
            ok = !memcmp(digest, info.sha, 20);
        }
        if (!ok) {
            snprintf(error, size, "%s", "Steam's description of the game didn't come whole. Try again later.");
            out->len = 0;
            goto out;
        }
    }
    if (!out->len) {
        snprintf(error, size, "%s", "Steam has no description of this game for the account.");
        goto out;
    }
    while (out->len && !out->data[out->len - 1]) out->len--;
    result = pc5_buf_terminate(out);
out:
    pc5_buf_free(&req);
    pc5_buf_free(&app);
    return result;
}

/* What the account's packages hold is kept (pc5/steam/packages.txt), each with its change number:
 * only a package that is new or changed is asked about again, and all of them once a day. */
enum { PACKAGES_KEPT_S = 24 * 60 * 60 };

static int packages_path(char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/steam/packages.txt", steam_root);
}

static void ids_add(const char *p, uint32_t *ids, int *count, int max)
{
    while (*p >= '0' && *p <= '9' && *count < max) {
        char *end;
        ids[(*count)++] = (uint32_t)strtoul(p, &end, 10);
        p = *end == ',' ? end + 1 : end;
    }
}

/* The kept packages whose licenses haven't changed into in (marked in have) and lines; since: when
 * the oldest of them was asked about. */
static void packages_kept(Info *in, const SteamLicense *licenses, int count, uint8_t *have, long long *since)
{
    char path[PC5_PATH];
    Pc5Buf file = { 0 };
    long long now = (long long)time(NULL), from = 0;
    if (packages_path(path, sizeof(path)) || pc5_read_file(path, &file, 16u << 20) || pc5_buf_terminate(&file)) goto out;
    char *line = (char *)file.data, *end = strchr(line, '\n');
    if (!end || strncmp(line, "since\t", 6)) goto out;
    from = strtoll(line + 6, NULL, 10);
    if (from > now || now - from > PACKAGES_KEPT_S) goto out;
    *since = from;
    for (line = end + 1; *line; line = end + 1) {
        if (!(end = strchr(line, '\n'))) break;   /* a line cut short: asked about */
        *end = 0;
        char *change = strchr(line, '\t'), *apps = change ? strchr(change + 1, '\t') : NULL;
        char *depots = apps ? strchr(apps + 1, '\t') : NULL;
        if (!depots) continue;
        uint32_t package = (uint32_t)strtoul(line, NULL, 10), number = (uint32_t)strtoul(change + 1, NULL, 10);
        for (int i = 0; i < count; i++) {
            if (have[i] || licenses[i].package != package || !number || licenses[i].change != number) continue;
            have[i] = 1;
            if (!in->skip_free || package) {
                ids_add(apps + 1, in->apps, &in->app_count, in->max);
                ids_add(depots + 1, in->depots, &in->depot_count, in->max);
            }
            pc5_buf_printf(in->lines, "%s\n", line);
            break;
        }
    }
out:
    pc5_buf_free(&file);
}

/* The account's apps and depots: its licenses' packages, 50 to a request. */
static int owned(Cm *cm, int skip_free, uint32_t **apps, int *app_count, uint32_t **depots, int *depot_count, char *error,
                 size_t size)
{
    int count = 0, asked = 0, result = -1;
    const SteamLicense *licenses = cm_licenses(cm, &count);
    Pc5Buf lines = { 0 }, file = { 0 };
    long long since = (long long)time(NULL);
    uint64_t began = steam_now_ms();
    Info info;
    memset(&info, 0, sizeof(info));
    info.max = 200000;
    info.skip_free = skip_free;
    info.lines = &lines;
    info.apps = pc5_alloc(sizeof(uint32_t) * (size_t)info.max);
    info.depots = pc5_alloc(sizeof(uint32_t) * (size_t)info.max);
    uint8_t *have = pc5_alloc((size_t)count + 1);
    if (!info.apps || !info.depots || !have) {
        snprintf(error, size, "%s", "Out of memory.");
        goto out;
    }
    /* the library's list: only what the account itself holds, not a family member's games */
    for (int i = 0; skip_free && i < count; i++) have[i] = (uint8_t)licenses[i].borrowed;
    packages_kept(&info, licenses, count, have, &since);
    for (int at = 0; at < count;) {
        const SteamLicense *batch[50];
        Pc5Buf req = { 0 };
        int n = 0, failed = 0, eresult = 0;
        for (; at < count && n < 50 && !failed; at++) {
            if (have[at]) continue;
            Pc5Buf p = { 0 };
            batch[n++] = &licenses[at];
            failed = pb_varint(&p, 1, licenses[at].package) || pb_varint(&p, 2, licenses[at].token) ||
                     pb_bytes(&req, 1, p.data, p.len);
            pc5_buf_free(&p);
        }
        if (!n) break;
        info.asked = batch;
        info.asked_count = n;
        asked += n;
        if (!failed) failed = cm_job(cm, EMSG_PICS_INFO, NULL, &req, info_answer, &info, &eresult, 30000) || eresult != 1;
        pc5_buf_free(&req);
        if (failed) {
            snprintf(error, size, "%s", "Steam didn't list the account's games. Try again later.");
            goto out;
        }
    }
    char path[PC5_PATH];
    if (asked && !packages_path(path, sizeof(path)) && !pc5_buf_printf(&file, "since\t%lld\n", since) &&
        !pc5_buf_put(&file, lines.data, lines.len))
        steam_write_whole(path, file.data, file.len);   /* not kept: asked about again */
    steam_say("PC5 Steam packages: %d, %d asked about (%u ms)", count, asked, (unsigned)(steam_now_ms() - began));
    *apps = info.apps;
    *app_count = info.app_count;
    *depots = info.depots;
    *depot_count = info.depot_count;
    info.apps = info.depots = NULL;
    result = 0;
out:
    pc5_free(info.apps);
    pc5_free(info.depots);
    pc5_free(have);
    pc5_buf_free(&lines);
    pc5_buf_free(&file);
    return result;
}

int steam_licensed_apps(Cm *cm, uint32_t **apps, int *count, char *error, size_t size)
{
    uint32_t *depots = NULL;
    int depot_count = 0;
    *apps = NULL;
    *count = 0;
    if (owned(cm, 1, apps, count, &depots, &depot_count, error, size)) return -1;
    pc5_free(depots);
    return 0;
}

static int in_list(const uint32_t *list, int count, uint32_t id)
{
    for (int i = 0; i < count; i++)
        if (list[i] == id) return 1;
    return 0;
}

/* 1 when the comma list holds word (any case, spaces around it). */
static int list_has(const char *list, const char *word)
{
    size_t n = strlen(word);
    for (const char *p = list; *p;) {
        while (*p == ' ') p++;
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len && p[len - 1] == ' ') len--;
        if (len == n && !strncasecmp(p, word, n)) return 1;
        if (!end) break;
        p = end + 1;
    }
    return 0;
}

static int contains_ci(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (const char *p = text; *p; p++)
        if (!strncasecmp(p, word, n)) return 1;
    return 0;
}

/* A depot's public manifest: a bare gid, or {gid, size}. */
static uint64_t public_gid(const Vdf *v, int depot, uint64_t *size)
{
    int m = vdf_find(v, depot, "manifests/public");
    if (m < 0) return 0;
    if (v->nodes[m].value) return strtoull(v->nodes[m].value, NULL, 10);
    *size = strtoull(vdf_value(v, m, "size"), NULL, 10);
    return strtoull(vdf_value(v, m, "gid"), NULL, 10);
}

typedef struct Candidate {
    uint32_t id, app;
    uint64_t gid, size;
    char language[32];
    int arch64, arch32;
    int owner;                /* 0 the game, else 1 + the DLC's index */
} Candidate;

/* An app's depots that pass the gates (OS, realm, shared, ownership, a public manifest). */
static int gather(Cm *cm, const Vdf *v, int root, uint32_t app, int owner, const uint32_t *depots, int depot_count,
                  Candidate *out, int count, int max)
{
    int d = vdf_find(v, root, "depots");
    for (int c = d >= 0 ? v->nodes[d].first_child : -1; c >= 0 && count < max; c = v->nodes[c].next) {
        const char *key = v->nodes[c].key;
        if (!key[0] || strspn(key, "0123456789") != strlen(key) || v->nodes[c].value) continue;
        uint32_t id = (uint32_t)strtoul(key, NULL, 10);
        const char *os = vdf_value(v, c, "config/oslist"), *realm = vdf_value(v, c, "config/realm");
        if ((os[0] && !list_has(os, "windows")) || (realm[0] && strcasecmp(realm, "steamglobal"))) continue;
        if (!strcmp(vdf_value(v, c, "sharedinstall"), "1")) continue;
        uint32_t from = (uint32_t)strtoul(vdf_value(v, c, "depotfromapp"), NULL, 10);
        if (!in_list(depots, depot_count, id) && !from) continue;
        uint64_t size = 0, gid = public_gid(v, c, &size);
        if (!gid && from && from != app) {
            /* content another app holds (DOOM 3's for its expansion): its manifest from that app */
            Pc5Buf text = { 0 };
            Vdf other;
            char error[PC5_ERROR];
            if (!steam_appinfo(cm, from, &text, error, sizeof(error)) && !vdf_parse(&other, (char *)text.data, text.len)) {
                char path[64];
                snprintf(path, sizeof(path), "appinfo/depots/%u", id);
                int od = vdf_find(&other, 0, path);
                if (od >= 0) gid = public_gid(&other, od, &size);
                vdf_free(&other);
            }
            pc5_buf_free(&text);
        }
        if (!gid) continue;
        Candidate *k = &out[count++];
        memset(k, 0, sizeof(*k));
        k->id = id;
        k->app = app;
        k->gid = gid;
        k->size = size;
        k->owner = owner;
        pc5_copy(k->language, sizeof(k->language), vdf_value(v, c, "config/language"));
        const char *arch = vdf_value(v, c, "config/osarch");
        k->arch64 = !strcmp(arch, "64");
        k->arch32 = !strcmp(arch, "32");
    }
    return count;
}

/* Among an owner's candidates, the language's (else English's) and those with none; 64-bit over 32. */
static int choose(Candidate *c, int count, const char *language, SteamDepot *out, int out_count, int max, char *chosen,
                  size_t chosen_size)
{
    for (int owner = 0; owner <= 1 + STEAM_DEPOTS; owner++) {
        int any = 0, has_lang = 0, has_english = 0, localised = 0;
        for (int i = 0; i < count; i++) {
            if (c[i].owner != owner) continue;
            any = 1;
            if (c[i].language[0]) localised = 1;
            if (!strcasecmp(c[i].language, language)) has_lang = 1;
            if (!strcasecmp(c[i].language, "english")) has_english = 1;
        }
        if (!any) continue;
        const char *lang = has_lang ? language : (has_english || !localised) ? "english" : NULL;
        if (!lang) {
            for (int i = 0; i < count && !lang; i++)
                if (c[i].owner == owner && c[i].language[0]) lang = c[i].language;
        }
        if (!owner && lang) pc5_copy(chosen, chosen_size, lang);
        int any64 = 0;
        for (int i = 0; i < count; i++)
            if (c[i].owner == owner && (!c[i].language[0] || !strcasecmp(c[i].language, lang)) && c[i].arch64) any64 = 1;
        for (int i = 0; i < count && out_count < max; i++) {
            if (c[i].owner != owner) continue;
            if (c[i].language[0] && strcasecmp(c[i].language, lang)) continue;
            if (any64 && c[i].arch32) continue;
            int dup = 0;
            for (int k = 0; k < out_count; k++) dup |= out[k].id == c[i].id;
            if (dup) continue;
            out[out_count++] = (SteamDepot){ c[i].id, c[i].app, c[i].gid, c[i].size };
        }
    }
    return out_count;
}

/* The program Steam starts: config/launch's entries for Windows, the default type first. */
static void launches(const Vdf *v, int root, SteamApp *app)
{
    int l = vdf_find(v, root, "config/launch");
    for (int pass = 0; pass < 2; pass++)
        for (int c = l >= 0 ? v->nodes[l].first_child : -1; c >= 0 && app->launch_count < STEAM_LAUNCHES;
             c = v->nodes[c].next) {
            const char *type = vdf_value(v, c, "type"), *os = vdf_value(v, c, "config/oslist"),
                       *beta = vdf_value(v, c, "config/betakey"), *exe = vdf_value(v, c, "executable"),
                       *dlc = vdf_value(v, c, "config/ownsdlc"), *desc = vdf_value(v, c, "description");
            if (!exe[0] || (os[0] && !list_has(os, "windows")) || (beta[0] && !list_has(beta, "public"))) continue;
            if (dlc[0] || !strcasecmp(type, "editor") || !strcasecmp(type, "server") || contains_ci(desc, "dedicated server"))
                continue;
            int is_default = !type[0] || !strcasecmp(type, "default") || !strcasecmp(type, "option1");
            if ((pass == 0) != is_default) continue;
            SteamLaunch *s = &app->launches[app->launch_count];
            char path[PC5_PATH];
            size_t n = 0;
            for (const char *p = exe; *p && n + 1 < sizeof(path); p++) path[n++] = *p == '\\' ? '/' : *p;
            path[n] = 0;
            const char *clean = path;
            while (clean[0] == '.' && clean[1] == '/') clean += 2;
            if (strstr(clean, "..") || strchr(clean, ':') || clean[0] == '/') continue;
            pc5_copy(s->executable, sizeof(s->executable), clean);
            pc5_copy(s->arguments, sizeof(s->arguments), vdf_value(v, c, "arguments"));
            n = 0;
            for (const char *p = vdf_value(v, c, "workingdir"); *p && n + 1 < sizeof(path); p++) path[n++] = *p == '\\' ? '/' : *p;
            path[n] = 0;
            pc5_copy(s->working, sizeof(s->working), strstr(path, "..") ? "" : path);
            app->launch_count++;
        }
}

int steam_app_plan(Cm *cm, uint32_t appid, const char *language, SteamApp *app, char *error, size_t size)
{
    Pc5Buf text = { 0 };
    Vdf v;
    uint32_t *apps = NULL, *depots = NULL;
    int app_count = 0, depot_count = 0, result = -1;
    Candidate *c = pc5_alloc(sizeof(Candidate) * 1024);
    memset(app, 0, sizeof(*app));
    memset(&v, 0, sizeof(v));
    app->appid = appid;
    if (!c) {
        snprintf(error, size, "%s", "Out of memory.");
        return -1;
    }
    if (owned(cm, 0, &apps, &app_count, &depots, &depot_count, error, size)) goto out;
    /* old packages list depots among their apps */
    if (!in_list(apps, app_count, appid)) {
        snprintf(error, size, "%s", "Steam says this account doesn't own the game.");
        goto out;
    }
    if (steam_appinfo(cm, appid, &text, error, size) || vdf_parse(&v, (char *)text.data, text.len)) {
        if (!error[0]) snprintf(error, size, "%s", "Steam's description of the game couldn't be read.");
        goto out;
    }
    int root = vdf_find(&v, 0, "appinfo");
    if (root < 0) root = 0;
    pc5_copy(app->name, sizeof(app->name), vdf_value(&v, root, "common/name"));
    pc5_copy(app->installdir, sizeof(app->installdir), vdf_value(&v, root, "config/installdir"));
    if (!app->installdir[0]) pc5_copy(app->installdir, sizeof(app->installdir), app->name);
    uint32_t *all_depots = pc5_alloc(sizeof(uint32_t) * (size_t)(app_count + depot_count + 1));
    if (!all_depots) goto out;
    memcpy(all_depots, depots, sizeof(uint32_t) * (size_t)depot_count);
    memcpy(all_depots + depot_count, apps, sizeof(uint32_t) * (size_t)app_count);
    int all = depot_count + app_count;
    int count = gather(cm, &v, root, appid, 0, all_depots, all, c, 0, 1024);
    /* the DLC the account owns: their own depots, asked for under each DLC's app */
    const char *dlcs = vdf_value(&v, root, "extended/listofdlc");
    if (!dlcs[0]) dlcs = vdf_value(&v, root, "common/extended/listofdlc");
    int dlc_index = 0;
    for (const char *p = dlcs; *p && count < 1024;) {
        uint32_t dlc = (uint32_t)strtoul(p, NULL, 10);
        const char *comma = strchr(p, ',');
        p = comma ? comma + 1 : p + strlen(p);
        dlc_index++;
        if (!dlc || !in_list(apps, app_count, dlc)) continue;
        /* a DLC's depots listed in the game's appinfo (dlcappid) are the game's */
        int d = vdf_find(&v, root, "depots");
        for (int k = d >= 0 ? v.nodes[d].first_child : -1; k >= 0; k = v.nodes[k].next) {
            if ((uint32_t)strtoul(vdf_value(&v, k, "dlcappid"), NULL, 10) != dlc) continue;
            for (int i = 0; i < count; i++)
                if (c[i].id == (uint32_t)strtoul(v.nodes[k].key, NULL, 10)) c[i].owner = 1 + dlc_index;
        }
        Pc5Buf dtext = { 0 };
        Vdf dv;
        char derror[PC5_ERROR];
        if (!steam_appinfo(cm, dlc, &dtext, derror, sizeof(derror)) && !vdf_parse(&dv, (char *)dtext.data, dtext.len)) {
            int droot = vdf_find(&dv, 0, "appinfo");
            count = gather(cm, &dv, droot < 0 ? 0 : droot, dlc, 1 + dlc_index, all_depots, all, c, count, 1024);
            vdf_free(&dv);
        }
        pc5_buf_free(&dtext);
    }
    /* depots of the game owned through a DLC: only when the DLC is owned */
    int kept = 0;
    for (int i = 0; i < count; i++) {
        int d = vdf_find(&v, root, "depots");
        int ok = 1;
        for (int k = d >= 0 ? v.nodes[d].first_child : -1; k >= 0; k = v.nodes[k].next)
            if ((uint32_t)strtoul(v.nodes[k].key, NULL, 10) == c[i].id) {
                uint32_t dlc = (uint32_t)strtoul(vdf_value(&v, k, "dlcappid"), NULL, 10);
                if (dlc && !in_list(apps, app_count, dlc)) ok = 0;
            }
        if (ok) c[kept++] = c[i];
    }
    count = kept;
    pc5_free(all_depots);
    app->depot_count = choose(c, count, language && language[0] ? language : "english", app->depots, 0, STEAM_DEPOTS,
                              app->language, sizeof(app->language));
    int own = 0;
    for (int i = 0; i < app->depot_count; i++) own |= app->depots[i].app == appid;
    if (!own) {
        snprintf(error, size, "%s", "Steam has no Windows files of this game for the account.");
        goto out;
    }
    launches(&v, root, app);
    steam_say("PC5 Steam app %u: %d depots, %d launch options, language %s", appid, app->depot_count, app->launch_count,
              app->language);
    result = 0;
out:
    pc5_free(c);
    pc5_free(apps);
    pc5_free(depots);
    pc5_buf_free(&text);
    vdf_free(&v);
    return result;
}
