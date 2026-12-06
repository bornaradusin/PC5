/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: Epic Games Store sign-in, session storage and owned library listing (pc5_epic.h). */
#include "pc5_epic.h"
#include "pc5_json.h"

#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Epic Games Launcher public OAuth client (34a02cf8f4414e29b15921876da36f9a:daafbccc737745039dffe53d94fc76cf),
 * as used by open-source clients (Legendary, Heroic). */
#define EPIC_BASIC_AUTH "Basic MzRhMDJjZjhmNDQxNGUyOWIxNTkyMTg3NmRhMzZmOWE6ZGFhZmJjY2M3Mzc3NDUwMzlkZmZlNTNkOTRmYzc2Y2Y="
#define EPIC_TOKEN_URL  "https://account-public-service-prod03.ol.epicgames.com/account/api/oauth/token"
#define EPIC_ASSETS_URL "https://launcher-public-service-prod06.ol.epicgames.com/launcher/api/public/assets/Windows?label=Live"

static char epic_root[PC5_PATH];
static Pc5EpicHttp epic_http;
static pthread_mutex_t epic_lock = PTHREAD_MUTEX_INITIALIZER;

enum { EPIC_TOKEN_MAX = 16384 };

typedef struct EpicSession {
    char refresh_token[EPIC_TOKEN_MAX];
    char access_token[EPIC_TOKEN_MAX];
    char account_id[64];
    char display_name[PC5_NAME];
    int64_t access_expires;
    int valid;
} EpicSession;

static EpicSession epic_session;

const Pc5EpicHttp *pc5_epic_http(void) { return &epic_http; }
const char *pc5_epic_root(void) { return epic_root; }

static int epic_dir(char *out, size_t size)
{
    return !epic_root[0] || pc5_format(out, size, "%s/pc5/epic", epic_root);
}

static int session_path(char *out, size_t size)
{
    return !epic_root[0] || pc5_format(out, size, "%s/pc5/epic/session.txt", epic_root);
}

static int session_load_locked(void)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (session_path(path, sizeof(path)) || pc5_read_file(path, &buf, 64 * 1024) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return -1;
    }
    memset(&epic_session, 0, sizeof(epic_session));
    for (char *line = (char *)buf.data, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "refresh_token")) pc5_copy(epic_session.refresh_token, sizeof(epic_session.refresh_token), v);
        else if (!strcmp(k, "account_id")) pc5_copy(epic_session.account_id, sizeof(epic_session.account_id), v);
        else if (!strcmp(k, "display_name")) pc5_copy(epic_session.display_name, sizeof(epic_session.display_name), v);
    }
    memset(buf.data, 0, buf.len);
    pc5_buf_free(&buf);
    epic_session.valid = epic_session.refresh_token[0] != 0;
    return epic_session.valid ? 0 : -1;
}

static int session_save_locked(void)
{
    char dir[PC5_PATH], path[PC5_PATH];
    Pc5Buf out = { 0 };
    if (epic_dir(dir, sizeof(dir)) || pc5_mkdirs(dir) || session_path(path, sizeof(path))) return -1;
    if (pc5_buf_printf(&out, "refresh_token=%s\naccount_id=%s\ndisplay_name=%s\n",
                       epic_session.refresh_token, epic_session.account_id, epic_session.display_name)) {
        pc5_buf_free(&out);
        return -1;
    }
    int r = pc5_write_file(path, out.data, out.len);
    if (!r) chmod(path, 0600);
    if (out.data) memset(out.data, 0, out.len);
    pc5_buf_free(&out);
    return r;
}

void pc5_epic_init(const char *root, const Pc5EpicHttp *http)
{
    pthread_mutex_lock(&epic_lock);
    pc5_copy(epic_root, sizeof(epic_root), root ? root : "");
    if (http) epic_http = *http;
    else memset(&epic_http, 0, sizeof(epic_http));
    memset(&epic_session, 0, sizeof(epic_session));
    if (epic_root[0]) session_load_locked();
    pthread_mutex_unlock(&epic_lock);
}

static int is_code_char(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
}

int pc5_epic_code_from_paste(const char *paste, char *code, size_t size)
{
    if (!paste || !code || size < 16) return -1;
    while (*paste && isspace((unsigned char)*paste)) paste++;
    if (!*paste) return -1;

    /* 1. Pasted JSON from Epic's redirect page: {"redirectUrl":...,"authorizationCode":"..."} */
    if (*paste == '{') {
        Pc5Json json;
        if (pc5_json_parse(&json, paste, strlen(paste), 256)) return -1;
        uint32_t node = pc5_json_get(&json, 0, "authorizationCode");
        char tmp[256] = "";
        int bad = !node || pc5_json_text(&json, node, tmp, sizeof(tmp));
        pc5_json_free(&json);
        if (bad || strlen(tmp) < 16) return -1;
        for (const char *p = tmp; *p; p++)
            if (!is_code_char((unsigned char)*p)) return -1;
        if (strlen(tmp) >= size) return -1;
        pc5_copy(code, size, tmp);
        return 0;
    }

    /* 2. Pasted URL containing ?code=... or &code=... */
    const char *q = strchr(paste, '?');
    if (q) {
        const char *p = q + 1;
        while (*p && *p != '#' && !isspace((unsigned char)*p)) {
            const char *amp = strchr(p, '&');
            size_t seg = amp ? (size_t)(amp - p) : strcspn(p, "# \t\r\n");
            if (seg > 5 && !strncmp(p, "code=", 5)) {
                size_t len = seg - 5;
                if (len < 16 || len >= size) return -1;
                for (size_t i = 0; i < len; i++) {
                    if (!is_code_char((unsigned char)p[5 + i])) return -1;
                    code[i] = p[5 + i];
                }
                code[len] = 0;
                return 0;
            }
            if (!amp) break;
            p = amp + 1;
        }
        return -1;
    }

    /* 3. Raw authorization code alone (32 hex/alnum chars, optionally quoted) */
    const char *s = paste;
    if (*s == '"') s++;
    size_t len = strlen(s);
    while (len && (isspace((unsigned char)s[len - 1]) || s[len - 1] == '"')) len--;
    if (len < 16 || len >= size) return -1;
    for (size_t i = 0; i < len; i++) {
        if (!is_code_char((unsigned char)s[i])) return -1;
        code[i] = s[i];
    }
    code[len] = 0;
    return 0;
}

static int parse_token_response(const Pc5Buf *resp, EpicSession *out, char *error, size_t size)
{
    Pc5Json json;
    if (!resp->data || !resp->len || pc5_json_parse(&json, (const char *)resp->data, resp->len, 512)) {
        snprintf(error, size, "Epic Games returned an unreadable answer.");
        return -1;
    }
    uint32_t acc = pc5_json_get(&json, 0, "access_token");
    uint32_t ref = pc5_json_get(&json, 0, "refresh_token");
    uint32_t aid = pc5_json_get(&json, 0, "account_id");
    uint32_t dname = pc5_json_get(&json, 0, "displayName");
    double expires_in = pc5_json_number(&json, pc5_json_get(&json, 0, "expires_in"), 7200);
    size_t acc_len = acc ? (size_t)(json.tokens[acc].end - json.tokens[acc].start) : 0;
    size_t ref_len = ref ? (size_t)(json.tokens[ref].end - json.tokens[ref].start) : 0;
    int too_long = (acc && acc_len >= sizeof(out->access_token)) || (ref && ref_len >= sizeof(out->refresh_token));
    int bad = !acc || !ref || too_long ||
              pc5_json_text(&json, acc, out->access_token, sizeof(out->access_token)) ||
              pc5_json_text(&json, ref, out->refresh_token, sizeof(out->refresh_token));
    if (!bad) {
        if (aid) pc5_json_text(&json, aid, out->account_id, sizeof(out->account_id));
        if (dname) pc5_json_text(&json, dname, out->display_name, sizeof(out->display_name));
        if (!out->display_name[0]) pc5_copy(out->display_name, sizeof(out->display_name),
                                            out->account_id[0] ? out->account_id : "Epic Player");
        out->access_expires = (int64_t)time(NULL) + (int64_t)(expires_in > 120 ? expires_in - 60 : 60);
        out->valid = 1;
    } else if (too_long) {
        snprintf(error, size, "Epic Games token too long (%u/%u).", (unsigned)acc_len, (unsigned)ref_len);
    } else {
        uint32_t msg = pc5_json_get(&json, 0, "errorMessage");
        char m[256] = "";
        if (msg && !pc5_json_text(&json, msg, m, sizeof(m)) && m[0])
            snprintf(error, size, "Epic Games: %s", m);
        else
            snprintf(error, size, "Epic Games refused the sign-in.");
    }
    pc5_json_free(&json);
    return bad ? -1 : 0;
}

int pc5_epic_sign_in(const char *code, char *error, size_t size)
{
    if (!code || !code[0]) { snprintf(error, size, "No authorization code."); return -1; }
    if (!epic_http.post) { snprintf(error, size, "Network is not available."); return -1; }
    char body[512];
    if (pc5_format(body, sizeof(body), "grant_type=authorization_code&code=%s&token_type=eg1", code)) {
        snprintf(error, size, "Authorization code is too long.");
        return -1;
    }
    Pc5Buf resp = { 0 };
    int status = 0;
    int r = epic_http.post(epic_http.context, EPIC_TOKEN_URL, EPIC_BASIC_AUTH, "application/x-www-form-urlencoded",
                           body, strlen(body), &resp, 64 * 1024, &status);
    memset(body, 0, sizeof(body));
    if (r || status >= 500 || status == 429) {
        pc5_buf_free(&resp);
        snprintf(error, size, "Epic Games didn't answer. Check the internet connection and try again.");
        return -1;
    }
    EpicSession *next = pc5_alloc(sizeof(*next));
    if (!next) {
        if (resp.data) memset(resp.data, 0, resp.len);
        pc5_buf_free(&resp);
        snprintf(error, size, "Out of memory.");
        return -1;
    }
    int bad = status != 200 || parse_token_response(&resp, next, error, size);
    if (bad && status != 200 && !error[0]) snprintf(error, size, "Epic Games refused the code (%d).", status);
    if (resp.data) memset(resp.data, 0, resp.len);
    pc5_buf_free(&resp);
    if (bad) { memset(next, 0, sizeof(*next)); pc5_free(next); return -1; }

    pthread_mutex_lock(&epic_lock);
    epic_session = *next;
    int save_err = session_save_locked();
    pthread_mutex_unlock(&epic_lock);
    memset(next, 0, sizeof(*next));
    pc5_free(next);
    if (save_err) { snprintf(error, size, "PC5 couldn't save the Epic Games sign-in."); return -1; }
    return 0;
}

int pc5_epic_signed_in(char *name, size_t size)
{
    pthread_mutex_lock(&epic_lock);
    int ok = epic_session.valid;
    if (name && size) pc5_copy(name, size, ok ? epic_session.display_name : "");
    pthread_mutex_unlock(&epic_lock);
    return ok;
}

void pc5_epic_sign_out(void)
{
    char path[PC5_PATH];
    pthread_mutex_lock(&epic_lock);
    memset(&epic_session, 0, sizeof(epic_session));
    if (!session_path(path, sizeof(path))) unlink(path);
    pthread_mutex_unlock(&epic_lock);
}

int pc5_epic_bearer(char *out, size_t size, int *signed_out, char *error, size_t error_size)
{
    if (signed_out) *signed_out = 0;
    pthread_mutex_lock(&epic_lock);
    if (!epic_session.valid) {
        pthread_mutex_unlock(&epic_lock);
        if (signed_out) *signed_out = 1;
        snprintf(error, error_size, "Not signed in to Epic Games.");
        return -1;
    }
    int64_t now = (int64_t)time(NULL);
    if (epic_session.access_token[0] && now < epic_session.access_expires) {
        int err = pc5_format(out, size, "Bearer %s", epic_session.access_token);
        pthread_mutex_unlock(&epic_lock);
        return err ? -1 : 0;
    }
    Pc5Buf body = { 0 };
    int fmt_err = pc5_buf_printf(&body, "grant_type=refresh_token&refresh_token=%s&token_type=eg1",
                                 epic_session.refresh_token);
    pthread_mutex_unlock(&epic_lock);

    if (fmt_err || !epic_http.post) {
        if (body.data) memset(body.data, 0, body.len);
        pc5_buf_free(&body);
        snprintf(error, error_size, fmt_err ? "Out of memory." : "Network is not available.");
        return -1;
    }
    Pc5Buf resp = { 0 };
    int status = 0;
    int r = epic_http.post(epic_http.context, EPIC_TOKEN_URL, EPIC_BASIC_AUTH, "application/x-www-form-urlencoded",
                           body.data, body.len, &resp, 64 * 1024, &status);
    if (body.data) memset(body.data, 0, body.len);
    pc5_buf_free(&body);
    if (r || status >= 500 || status == 429) {
        pc5_buf_free(&resp);
        snprintf(error, error_size, "Epic Games didn't answer. Check the internet connection.");
        return -1;
    }
    if (status == 400 || status == 401 || status == 403) {
        if (resp.data) memset(resp.data, 0, resp.len);
        pc5_buf_free(&resp);
        pc5_epic_sign_out();
        if (signed_out) *signed_out = 1;
        snprintf(error, error_size, "Epic Games ended the sign-in. Sign in again.");
        return -1;
    }
    EpicSession *next = pc5_alloc(sizeof(*next));
    int bad = !next || status != 200 || parse_token_response(&resp, next, error, error_size);
    if (resp.data) memset(resp.data, 0, resp.len);
    pc5_buf_free(&resp);
    if (bad) {
        if (next) { memset(next, 0, sizeof(*next)); pc5_free(next); }
        return -1;
    }

    pthread_mutex_lock(&epic_lock);
    epic_session = *next;
    session_save_locked();
    int err = pc5_format(out, size, "Bearer %s", epic_session.access_token);
    pthread_mutex_unlock(&epic_lock);
    memset(next, 0, sizeof(*next));
    pc5_free(next);
    return err ? -1 : 0;
}

/* ---- library caching & catalog metadata -------------------------------------------------- */

static int library_cache_path(char *out, size_t size)
{
    return !epic_root[0] || pc5_format(out, size, "%s/pc5/epic/library.txt", epic_root);
}

static int item_cache_path(const char *ns, const char *id, char *out, size_t size)
{
    return !epic_root[0] || pc5_format(out, size, "%s/pc5/epic/items/%s_%s.txt", epic_root, ns, id);
}

static int cmp_epic_game(const void *a, const void *b)
{
    const Pc5EpicGame *ga = a, *gb = b;
    return pc5_casecmp(ga->title[0] ? ga->title : ga->app_name, gb->title[0] ? gb->title : gb->app_name);
}

static int fetch_item_meta(const char *bearer, Pc5EpicGame *g, int fresh)
{
    char path[PC5_PATH];
    if (!fresh && !item_cache_path(g->ns, g->catalog_item_id, path, sizeof(path))) {
        Pc5Buf buf = { 0 };
        if (!pc5_read_file(path, &buf, 8192) && !pc5_buf_terminate(&buf)) {
            int is_game = 1;
            for (char *line = (char *)buf.data, *next; line && *line; line = next) {
                next = strchr(line, '\n');
                if (next) *next++ = 0;
                char *eq = strchr(line, '=');
                if (!eq) continue;
                *eq = 0;
                if (!strcmp(line, "title")) pc5_copy(g->title, sizeof(g->title), eq + 1);
                else if (!strcmp(line, "cover")) pc5_copy(g->cover, sizeof(g->cover), eq + 1);
                else if (!strcmp(line, "is_game")) is_game = atoi(eq + 1);
            }
            pc5_buf_free(&buf);
            return is_game ? 0 : 1; /* 1 = skip non-game (DLC/UE asset) */
        }
        pc5_buf_free(&buf);
    }

    char url[512];
    if (pc5_format(url, sizeof(url),
                   "https://catalog-public-service-prod06.ol.epicgames.com/catalog/api/shared/namespace/%s/bulk/items"
                   "?id=%s&includeDLCDetails=false&includeMainGameDetails=false&country=US&locale=en",
                   g->ns, g->catalog_item_id))
        return 0;
    Pc5Buf resp = { 0 };
    int status = 0;
    if (!epic_http.get || epic_http.get(epic_http.context, url, bearer, &resp, 512 * 1024, &status) || status != 200) {
        pc5_buf_free(&resp);
        return 0;
    }
    int is_game = 1;
    Pc5Json json;
    if (!pc5_json_parse(&json, (const char *)resp.data, resp.len, 4096)) {
        uint32_t item = pc5_json_get(&json, 0, g->catalog_item_id);
        if (item) {
            uint32_t title = pc5_json_get(&json, item, "title");
            if (title) pc5_json_text(&json, title, g->title, sizeof(g->title));
            /* Skip DLCs and Unreal Engine marketplace assets */
            if (pc5_json_get(&json, item, "mainGameItem")) is_game = 0;
            uint32_t cats = pc5_json_get(&json, item, "categories");
            if (cats && json.tokens[cats].type == PC5_JSON_ARRAY) {
                int has_games = 0, has_engines = 0;
                for (uint32_t ci = 0; ci < json.tokens[cats].children; ci++) {
                    uint32_t c = pc5_json_item(&json, cats, ci);
                    char pstr[64] = "";
                    uint32_t pn = c ? pc5_json_get(&json, c, "path") : 0;
                    if (pn && !pc5_json_text(&json, pn, pstr, sizeof(pstr))) {
                        if (!strcmp(pstr, "games")) has_games = 1;
                        if (!strcmp(pstr, "engines") || !strcmp(pstr, "plugins") || !strcmp(pstr, "assets")) has_engines = 1;
                    }
                }
                if (has_engines && !has_games) is_game = 0;
            }
            /* Pick DieselGameBoxTall or DieselGameBox cover image */
            uint32_t imgs = pc5_json_get(&json, item, "keyImages");
            if (imgs && json.tokens[imgs].type == PC5_JSON_ARRAY) {
                for (uint32_t ii = 0; ii < json.tokens[imgs].children; ii++) {
                    uint32_t im = pc5_json_item(&json, imgs, ii);
                    char type[64] = "", u[PC5_PATH] = "";
                    uint32_t tn = im ? pc5_json_get(&json, im, "type") : 0;
                    uint32_t un = im ? pc5_json_get(&json, im, "url") : 0;
                    if (tn && un && !pc5_json_text(&json, tn, type, sizeof(type)) && !pc5_json_text(&json, un, u, sizeof(u))) {
                        if (!strcmp(type, "DieselGameBoxTall")) { pc5_copy(g->cover, sizeof(g->cover), u); break; }
                        if (!g->cover[0] && (!strcmp(type, "DieselGameBox") || !strcmp(type, "Thumbnail")))
                            pc5_copy(g->cover, sizeof(g->cover), u);
                    }
                }
            }
        }
        pc5_json_free(&json);
    }
    pc5_buf_free(&resp);

    char dir[PC5_PATH];
    if (!pc5_format(dir, sizeof(dir), "%s/pc5/epic/items", epic_root) && !pc5_mkdirs(dir) &&
        !item_cache_path(g->ns, g->catalog_item_id, path, sizeof(path))) {
        Pc5Buf cache = { 0 };
        if (!pc5_buf_printf(&cache, "title=%s\ncover=%s\nis_game=%d\n", g->title, g->cover, is_game))
            pc5_write_file(path, cache.data, cache.len);
        pc5_buf_free(&cache);
    }
    return is_game ? 0 : 1;
}

static void save_library_cache(const Pc5EpicLibrary *lib)
{
    char dir[PC5_PATH], path[PC5_PATH];
    if (epic_dir(dir, sizeof(dir)) || pc5_mkdirs(dir) || library_cache_path(path, sizeof(path))) return;
    Pc5Buf out = { 0 };
    for (int i = 0; i < lib->count; i++) {
        const Pc5EpicGame *g = &lib->games[i];
        pc5_buf_printf(&out, "%s\t%s\t%s\t%s\t%s\t%s\n", g->app_name, g->ns, g->catalog_item_id,
                       g->build_version, g->title, g->cover);
    }
    pc5_write_file(path, out.data ? out.data : (const uint8_t *)"", out.len);
    pc5_buf_free(&out);
}

int pc5_epic_library_load(Pc5EpicLibrary *library, int fresh, void (*progress)(void *, int, int), void *context,
                          char *error, size_t size)
{
    memset(library, 0, sizeof(*library));
    if (!epic_http.get) { snprintf(error, size, "Network is not available."); return -1; }
    size_t bearer_size = EPIC_TOKEN_MAX + 16;
    char *bearer = pc5_alloc(bearer_size);
    if (!bearer) { snprintf(error, size, "Out of memory."); return -1; }
    int signed_out = 0;
    if (pc5_epic_bearer(bearer, bearer_size, &signed_out, error, size)) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        return -1;
    }

    Pc5Buf resp = { 0 };
    int status = 0;
    int r = epic_http.get(epic_http.context, EPIC_ASSETS_URL, bearer, &resp, 4u << 20, &status);
    if (r || status != 200) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        pc5_buf_free(&resp);
        snprintf(error, size, status == 401 ? "Epic Games ended the sign-in. Sign in again."
                                            : "Couldn't read your Epic Games library (%d).", status);
        return -1;
    }

    Pc5Json json;
    if (pc5_json_parse(&json, (const char *)resp.data, resp.len, 65536) || json.tokens[0].type != PC5_JSON_ARRAY) {
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        pc5_buf_free(&resp);
        snprintf(error, size, "Epic Games library answer couldn't be read.");
        return -1;
    }

    int total = (int)json.tokens[0].children;
    Pc5EpicGame *list = total ? pc5_alloc((size_t)total * sizeof(*list)) : NULL;
    if (total && !list) {
        pc5_json_free(&json);
        memset(bearer, 0, bearer_size);
        pc5_free(bearer);
        pc5_buf_free(&resp);
        snprintf(error, size, "Out of memory.");
        return -1;
    }

    int count = 0, done = 0;
    for (uint32_t idx = 0; idx < json.tokens[0].children; idx++) {
        uint32_t n = pc5_json_item(&json, 0, idx);
        if (progress) progress(context, ++done, total);
        if (!n) continue;
        Pc5EpicGame g = { 0 };
        uint32_t an = pc5_json_get(&json, n, "appName");
        uint32_t ns = pc5_json_get(&json, n, "namespace");
        uint32_t ci = pc5_json_get(&json, n, "catalogItemId");
        uint32_t bv = pc5_json_get(&json, n, "buildVersion");
        if (!an || !ns || !ci || pc5_json_text(&json, an, g.app_name, sizeof(g.app_name)) ||
            pc5_json_text(&json, ns, g.ns, sizeof(g.ns)) ||
            pc5_json_text(&json, ci, g.catalog_item_id, sizeof(g.catalog_item_id)))
            continue;
        if (bv) pc5_json_text(&json, bv, g.build_version, sizeof(g.build_version));
        /* Skip Unreal Engine itself (namespace "ue") */
        if (!strcmp(g.ns, "ue")) continue;
        /* Deduplicate by appName */
        int dup = 0;
        for (int i = 0; i < count; i++)
            if (!strcmp(list[i].app_name, g.app_name)) { dup = 1; break; }
        if (dup) continue;

        if (fetch_item_meta(bearer, &g, fresh) == 1) continue; /* DLC / non-game */
        if (!g.title[0]) pc5_copy(g.title, sizeof(g.title), g.app_name);
        list[count++] = g;
    }
    pc5_json_free(&json);
    memset(bearer, 0, bearer_size);
    pc5_free(bearer);
    pc5_buf_free(&resp);

    if (count > 1) qsort(list, (size_t)count, sizeof(*list), cmp_epic_game);
    library->games = list;
    library->count = count;
    save_library_cache(library);
    return 0;
}

int pc5_epic_library_cached(Pc5EpicLibrary *library)
{
    memset(library, 0, sizeof(*library));
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (library_cache_path(path, sizeof(path)) || pc5_read_file(path, &buf, 2u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return 0;
    }
    int cap = 64, count = 0;
    Pc5EpicGame *list = pc5_alloc((size_t)cap * sizeof(*list));
    if (!list) { pc5_buf_free(&buf); return -1; }
    for (char *line = (char *)buf.data, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (!*line) continue;
        char *f[6] = { line, NULL, NULL, NULL, NULL, NULL };
        for (int i = 1; i < 6; i++) {
            char *t = strchr(f[i - 1], '\t');
            if (!t) break;
            *t = 0;
            f[i] = t + 1;
        }
        if (!f[0] || !f[1] || !f[2] || !f[4]) continue;
        if (count == cap) {
            cap *= 2;
            Pc5EpicGame *grown = pc5_realloc(list, (size_t)cap * sizeof(*list));
            if (!grown) break;
            list = grown;
        }
        Pc5EpicGame g = { 0 };
        pc5_copy(g.app_name, sizeof(g.app_name), f[0]);
        pc5_copy(g.ns, sizeof(g.ns), f[1]);
        pc5_copy(g.catalog_item_id, sizeof(g.catalog_item_id), f[2]);
        if (f[3]) pc5_copy(g.build_version, sizeof(g.build_version), f[3]);
        pc5_copy(g.title, sizeof(g.title), f[4]);
        if (f[5]) pc5_copy(g.cover, sizeof(g.cover), f[5]);
        list[count++] = g;
    }
    pc5_buf_free(&buf);
    library->games = list;
    library->count = count;
    return 0;
}

void pc5_epic_library_free(Pc5EpicLibrary *library)
{
    if (!library) return;
    pc5_free(library->games);
    memset(library, 0, sizeof(*library));
}

void pc5_epic_mark_installed(Pc5EpicLibrary *library, const char *root)
{
    if (!library || !root || !library->count) return;
    for (int i = 0; i < library->count; i++) {
        library->games[i].installed = 0;
        library->games[i].installed_id[0] = 0;
    }
    char dir[PC5_PATH];
    if (pc5_format(dir, sizeof(dir), "%s/prefixes", root)) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char games_dir[PC5_PATH];
        if (pc5_format(games_dir, sizeof(games_dir), "%s/%s/drive_c/Games", dir, e->d_name)) continue;
        DIR *gd = opendir(games_dir);
        if (!gd) continue;
        struct dirent *ge;
        while ((ge = readdir(gd))) {
            if (ge->d_name[0] == '.') continue;
            char rec[PC5_PATH];
            Pc5Buf buf = { 0 };
            if (pc5_format(rec, sizeof(rec), "%s/%s/.pc5-epic/record.txt", games_dir, ge->d_name) ||
                pc5_read_file(rec, &buf, 4096) || pc5_buf_terminate(&buf)) {
                pc5_buf_free(&buf);
                continue;
            }
            char app[128] = "";
            for (char *line = (char *)buf.data, *next; line && *line; line = next) {
                next = strchr(line, '\n');
                if (next) *next++ = 0;
                if (!strncmp(line, "app_name=", 9)) { pc5_copy(app, sizeof(app), line + 9); break; }
            }
            pc5_buf_free(&buf);
            if (!app[0]) continue;
            for (int i = 0; i < library->count; i++) {
                if (!strcmp(library->games[i].app_name, app)) {
                    library->games[i].installed = 1;
                    pc5_copy(library->games[i].installed_id, sizeof(library->games[i].installed_id), e->d_name);
                }
            }
        }
        closedir(gd);
    }
    closedir(d);
}
