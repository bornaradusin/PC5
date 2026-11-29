/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: GOG: what a game's download is. Its newest build on the default branch, the build's meta
 * (generation 2) or repository (generation 1), the depots of its products in the player's
 * language, their manifests' files, and the dependencies (DOSBox, ScummVM, redistributables)
 * from GOG's dependency store. After Playden's src/gog (https://github.com/leolobato/playden-ps5,
 * GPL 3.0 or later, Copyright Playden contributors), written again in C for PC5. */
#include "pc5_gog_base.h"
#include <errno.h>
#include <strings.h>
#include <unistd.h>

/* ---- endpoints ---------------------------------------------------------------------------- */

static int endpoint_order(const void *a, const void *b)
{
    const GogEndpoint *x = a, *y = b;
    if (x->fallback != y->fallback) return x->fallback - y->fallback;
    return y->priority - x->priority;
}

int gog_endpoints(const Pc5Json *json, uint32_t array, int gen, GogEndpoint *out, int max)
{
    int n = 0;
    if (!array || json->tokens[array].type != PC5_JSON_ARRAY) return 0;
    for (uint32_t i = 0; n < max; i++) {
        uint32_t t = pc5_json_item(json, array, i);
        if (!t) break;
        if (json->tokens[t].type != PC5_JSON_OBJECT) continue;
        GogEndpoint *e = &out[n];
        memset(e, 0, sizeof(*e));
        gog_json_str(json, t, "endpoint_name", e->name, sizeof(e->name));
        gog_json_str(json, t, "url", e->url, sizeof(e->url));
        gog_json_str(json, t, "url_format", e->url_format, sizeof(e->url_format));
        if (!e->url[0] && !e->url_format[0]) continue;
        e->priority = (int)pc5_json_number(json, pc5_json_get(json, t, "priority"), 0);
        e->fallback = gog_json_true(json, pc5_json_get(json, t, "fallback_only"));
        uint32_t gens = pc5_json_get(json, t, "supports_generation");
        for (uint32_t k = 0; gens && json->tokens[gens].type == PC5_JSON_ARRAY; k++) {
            uint32_t g = pc5_json_item(json, gens, k);
            if (!g) break;
            int v = (int)pc5_json_number(json, g, 0);
            if (v == 1 || v == 2) e->gens |= 1u << v;
        }
        if (!gens) e->gens = 1u << gen;   /* a link's endpoints may not say */
        if (!(e->gens & (1u << gen))) continue;
        uint32_t params = pc5_json_get(json, t, "parameters");
        int bad = 0;
        if (params && json->tokens[params].type == PC5_JSON_OBJECT) {
            /* keys and values alternate after the object's token */
            uint32_t at = params + 1;
            for (uint32_t k = 0; k < json->tokens[params].children / 2 && !bad; k++) {
                uint32_t key = at, value = json->tokens[key].next;
                at = json->tokens[value].next;
                if (e->params >= GOG_PARAMS) { bad = 1; break; }
                if (pc5_json_text(json, key, e->keys[e->params], sizeof(e->keys[0])) ||
                    (json->tokens[value].type != PC5_JSON_STRING && json->tokens[value].type != PC5_JSON_NUMBER) ||
                    pc5_json_text(json, value, e->values[e->params], sizeof(e->values[0]))) {
                    bad = 1;
                    break;
                }
                if (!strcmp(e->keys[e->params], "expires_at")) e->expires_at = gog_id(e->values[e->params]);
                e->params++;
            }
        }
        if (!bad) n++;
    }
    qsort(out, (size_t)n, sizeof(GogEndpoint), endpoint_order);
    return n;
}

int gog_fill_url(const GogEndpoint *e, const char *append, char *out, size_t size)
{
    char path[1600];
    if (!strchr(e->url_format, '{')) {
        if (pc5_format(out, size, "%s%s", e->url[0] ? e->url : e->url_format, append)) return -1;
    } else {
        size_t at = 0;
        int have_path = 0;
        for (int i = 0; i < e->params; i++)
            if (!strcmp(e->keys[i], "path")) have_path = 1;
        for (const char *p = e->url_format; *p;) {
            if (*p != '{') {
                if (at + 1 >= size) return -1;
                out[at++] = *p++;
                continue;
            }
            const char *close = strchr(p, '}');
            if (!close) return -1;
            char key[40];
            snprintf(key, sizeof(key), "%.*s", (int)(close - p - 1), p + 1);
            const char *value = NULL;
            for (int i = 0; i < e->params; i++)
                if (!strcmp(e->keys[i], key)) value = e->values[i];
            if (!strcmp(key, "path")) {
                if (pc5_format(path, sizeof(path), "%s%s", value ? value : "", append)) return -1;
                value = path;
            } else if (!value) {
                return -1;
            }
            size_t n = strlen(value);
            if (at + n >= size) return -1;
            memcpy(out + at, value, n);
            at += n;
            p = close + 1;
        }
        out[at] = 0;
        (void)have_path;
    }
    if (strncmp(out, "https://", 8) || strlen(out) <= 8) return -1;
    for (const char *p = out; *p; p++)
        if ((unsigned char)*p <= 0x20 || *p == 0x7f) return -1;
    return 0;
}

/* ---- a plan ------------------------------------------------------------------------------- */

void gog_plan_free(GogPlan *plan)
{
    for (uint32_t i = 0; i < plan->file_count; i++) pc5_free(plan->files[i].path);
    pc5_free(plan->files);
    pc5_free(plan->units);
    memset(plan, 0, sizeof(*plan));
}

static GogFile *plan_add_file(GogPlan *plan, const char *path)
{
    if (plan->file_count == plan->file_cap) {
        uint32_t cap = plan->file_cap ? plan->file_cap * 2 : 256;
        GogFile *grown = pc5_realloc(plan->files, sizeof(GogFile) * cap);
        if (!grown) return NULL;
        plan->files = grown;
        plan->file_cap = cap;
    }
    GogFile *f = &plan->files[plan->file_count];
    memset(f, 0, sizeof(*f));
    size_t n = strlen(path) + 1;
    if (!(f->path = pc5_alloc(n))) return NULL;
    memcpy(f->path, path, n);
    f->first_unit = plan->unit_count;
    plan->file_count++;
    return f;
}

static GogUnit *plan_add_unit(GogPlan *plan)
{
    if (plan->unit_count == plan->unit_cap) {
        uint32_t cap = plan->unit_cap ? plan->unit_cap * 2 : 1024;
        GogUnit *grown = pc5_realloc(plan->units, sizeof(GogUnit) * cap);
        if (!grown) return NULL;
        plan->units = grown;
        plan->unit_cap = cap;
    }
    GogUnit *u = &plan->units[plan->unit_count++];
    memset(u, 0, sizeof(*u));
    return u;
}

int gog_plan_save(const GogPlan *plan, const char *path)
{
    Pc5Buf buf = { 0 };
    int failed = pc5_buf_printf(&buf, "pc5-gog-plan\t1\n%d\t%s\t%s\t%s\t%s\t%llu\t%s\t%llu\t%llu\n", plan->generation,
                                plan->build_id, plan->meta_id[0] ? plan->meta_id : "-", plan->language,
                                plan->timestamp[0] ? plan->timestamp : "-", (unsigned long long)plan->product,
                                plan->products[0] ? plan->products : "-", (unsigned long long)plan->total_size,
                                (unsigned long long)plan->total_download);
    for (uint32_t i = 0; i < plan->file_count && !failed; i++) {
        const GogFile *f = &plan->files[i];
        if (f->directory) {
            failed = pc5_buf_printf(&buf, "D\t%s\n", f->path);
            continue;
        }
        failed = pc5_buf_printf(&buf, "F\t%s\t%s\t%llu\t%s\t%u\t%d\n", f->path, f->source, (unsigned long long)f->size,
                                f->md5[0] ? f->md5 : "-", f->units, f->range);
        for (uint32_t k = 0; k < f->units && !failed; k++) {
            const GogUnit *u = &plan->units[f->first_unit + k];
            failed = f->range ? pc5_buf_printf(&buf, "R\t%llu\t%llu\n", (unsigned long long)u->offset,
                                               (unsigned long long)u->size)
                              : pc5_buf_printf(&buf, "C\t%s\t%llu\t%s\t%llu\n", u->compressed_md5,
                                               (unsigned long long)u->compressed_size, u->md5,
                                               (unsigned long long)u->size);
        }
    }
    if (!failed) failed = gog_write_whole(path, buf.data, buf.len);
    pc5_buf_free(&buf);
    return failed ? -1 : 0;
}

static char *field(char **at)
{
    char *start = *at, *tab;
    if (!start) return NULL;
    if ((tab = strchr(start, '\t'))) {
        *tab = 0;
        *at = tab + 1;
    } else {
        *at = NULL;
    }
    return start;
}

int gog_plan_load(GogPlan *plan, const char *path)
{
    Pc5Buf buf = { 0 };
    memset(plan, 0, sizeof(*plan));
    if (pc5_read_file(path, &buf, 512u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return -1;
    }
    char *line = (char *)buf.data;
    int number = 0, ok = 1;
    GogFile *file = NULL;
    while (line && *line && ok) {
        char *end = strchr(line, '\n');
        if (!end) { ok = 0; break; }   /* a torn last line: the plan isn't whole */
        *end = 0;
        char *at = line;
        number++;
        if (number == 1) {
            ok = !strcmp(line, "pc5-gog-plan\t1");
        } else if (number == 2) {
            char *g = field(&at), *b = field(&at), *m = field(&at), *l = field(&at), *t = field(&at), *p = field(&at),
                 *ps = field(&at), *ts = field(&at), *td = field(&at);
            if (!td) { ok = 0; break; }
            plan->generation = atoi(g);
            pc5_copy(plan->build_id, sizeof(plan->build_id), b);
            pc5_copy(plan->meta_id, sizeof(plan->meta_id), strcmp(m, "-") ? m : "");
            pc5_copy(plan->language, sizeof(plan->language), l);
            pc5_copy(plan->timestamp, sizeof(plan->timestamp), strcmp(t, "-") ? t : "");
            plan->product = gog_id(p);
            pc5_copy(plan->products, sizeof(plan->products), strcmp(ps, "-") ? ps : "");
            plan->total_size = strtoull(ts, NULL, 10);
            plan->total_download = strtoull(td, NULL, 10);
        } else if (line[0] == 'D' && line[1] == '\t') {
            file = plan_add_file(plan, line + 2);
            if (!file) ok = 0;
            else file->directory = 1;
            file = NULL;
        } else if (line[0] == 'F' && line[1] == '\t') {
            at = line + 2;
            char *p = field(&at), *s = field(&at), *size = field(&at), *md5 = field(&at), *units = field(&at), *range = field(&at);
            if (!range || !(file = plan_add_file(plan, p))) { ok = 0; break; }
            pc5_copy(file->source, sizeof(file->source), s);
            file->size = strtoull(size, NULL, 10);
            pc5_copy(file->md5, sizeof(file->md5), strcmp(md5, "-") ? md5 : "");
            file->units = 0;
            (void)units;
            file->range = atoi(range);
        } else if ((line[0] == 'C' || line[0] == 'R') && line[1] == '\t' && file) {
            GogUnit *u = plan_add_unit(plan);
            if (!u) { ok = 0; break; }
            at = line + 2;
            if (line[0] == 'C') {
                char *cm = field(&at), *cs = field(&at), *m = field(&at), *s = field(&at);
                if (!s) { ok = 0; break; }
                pc5_copy(u->compressed_md5, sizeof(u->compressed_md5), cm);
                u->compressed_size = strtoull(cs, NULL, 10);
                pc5_copy(u->md5, sizeof(u->md5), m);
                u->size = strtoull(s, NULL, 10);
            } else {
                char *o = field(&at), *l = field(&at);
                if (!l) { ok = 0; break; }
                u->offset = strtoull(o, NULL, 10);
                u->size = u->compressed_size = strtoull(l, NULL, 10);
            }
            /* plan_add_unit may have moved plan->files? No: units and files are apart. */
            plan->files[plan->file_count - 1].units++;
        } else {
            ok = 0;
        }
        line = end + 1;
    }
    pc5_buf_free(&buf);
    if (!ok || number < 2) {
        gog_plan_free(plan);
        return -1;
    }
    return 0;
}

/* ---- languages ---------------------------------------------------------------------------- */

static const struct { const char *steam; const char *codes[5]; } languages[] = {
    { "english", { "en-US", "en", "English", NULL } },       { "german", { "de-DE", "de", "German", NULL } },
    { "french", { "fr-FR", "fr", "French", NULL } },         { "italian", { "it-IT", "it", "Italian", NULL } },
    { "spanish", { "es-ES", "es", "Spanish", NULL } },       { "latam", { "es-MX", "Latin American Spanish", NULL } },
    { "brazilian", { "pt-BR", "br", "Brazilian Portuguese", NULL } },
    { "portuguese", { "pt-PT", "pt", "Portuguese", NULL } }, { "russian", { "ru-RU", "ru", "Russian", NULL } },
    { "polish", { "pl-PL", "pl", "Polish", NULL } },         { "japanese", { "ja-JP", "jp", "Japanese", NULL } },
    { "koreana", { "ko-KR", "ko", "Korean", NULL } },        { "schinese", { "zh-Hans", "cn", "zh", "Chinese Simplified", NULL } },
    { "tchinese", { "zh-Hant", "Chinese Traditional", NULL } }, { "czech", { "cs-CZ", "cz", "Czech", NULL } },
    { "dutch", { "nl-NL", "nl", "Dutch", NULL } },           { "turkish", { "tr-TR", "tr", "Turkish", NULL } },
    { "hungarian", { "hu-HU", "hu", "Hungarian", NULL } },   { "swedish", { "sv-SE", "sv", "Swedish", NULL } },
    { "danish", { "da-DK", "da", "Danish", NULL } },         { "finnish", { "fi-FI", "fi", "Finnish", NULL } },
    { "norwegian", { "nb-NO", "nb", "Norwegian", NULL } },   { "ukrainian", { "uk-UA", "uk", "Ukrainian", NULL } },
    { "greek", { "el-GR", "el", "Greek", NULL } },           { "romanian", { "ro-RO", "ro", "Romanian", NULL } },
};
enum { LANGUAGES = sizeof(languages) / sizeof(languages[0]) };

static int language_index(const char *steam)
{
    for (int i = 0; steam && i < LANGUAGES; i++)
        if (!strcasecmp(languages[i].steam, steam)) return i;
    return 0;
}

static int code_of(int language, const char *code)
{
    for (int i = 0; languages[language].codes[i]; i++)
        if (!strcasecmp(languages[language].codes[i], code)) return 1;
    return 0;
}

/* The language a depot list is installed in: the player's when a depot has it, else English,
 * else the first a depot names. Its index (or -1 with code the plain code). */
typedef struct Lang {
    int index;
    char code[24];
} Lang;

static int depot_has(const Pc5Json *json, uint32_t langs, int language)
{
    for (uint32_t i = 0; langs && json->tokens[langs].type == PC5_JSON_ARRAY; i++) {
        uint32_t t = pc5_json_item(json, langs, i);
        char code[64];
        if (!t) break;
        if (!pc5_json_text(json, t, code, sizeof(code)) && code_of(language, code)) return 1;
    }
    return 0;
}

static int depot_any(const Pc5Json *json, uint32_t langs)
{
    for (uint32_t i = 0; langs && json->tokens[langs].type == PC5_JSON_ARRAY; i++) {
        uint32_t t = pc5_json_item(json, langs, i);
        char code[64];
        if (!t) break;
        if (!pc5_json_text(json, t, code, sizeof(code)) && (!strcmp(code, "*") || !strcasecmp(code, "Neutral"))) return 1;
    }
    return 0;
}

/* ---- the build --------------------------------------------------------------------------- */

typedef struct Build {
    int generation;
    char build_id[24];
    uint64_t product;
    char legacy[24];
    char meta_id[40];
    GogEndpoint endpoints[GOG_ENDPOINTS];
    int endpoint_count;
} Build;

/* 0 found, 1 no build, -1 with why. */
static int choose_build(uint64_t product, Build *b, char *error, size_t size)
{
    char url[256];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0, result = -1;
    memset(b, 0, sizeof(*b));
    snprintf(url, sizeof(url), "https://content-system.gog.com/products/%llu/os/windows/builds?generation=2&_version=2",
             (unsigned long long)product);
    if (gog_get(url, 0, &buf, 1 << 20, &status, NULL, error, size)) goto out;
    if (status == 404) { result = 1; goto out; }
    if (status != 200 || pc5_json_parse(&json, (char *)buf.data, buf.len, 200000)) {
        snprintf(error, size, "GOG didn't list the game's builds (%d).", status);
        goto out;
    }
    uint32_t items = pc5_json_get(&json, 0, "items");
    for (uint32_t i = 0; items; i++) {
        uint32_t it = pc5_json_item(&json, items, i);
        char os[16];
        if (!it) break;
        uint32_t branch = pc5_json_get(&json, it, "branch");
        gog_json_str(&json, it, "os", os, sizeof(os));
        if (strcmp(os, "windows") || (branch && json.tokens[branch].type != PC5_JSON_LITERAL)) continue;
        if (branch && strncmp(json.text + json.tokens[branch].start, "null", 4)) continue;
        uint64_t build = gog_json_id(&json, pc5_json_get(&json, it, "build_id"));
        b->generation = (int)pc5_json_number(&json, pc5_json_get(&json, it, "generation"), 0);
        if (!build || (b->generation != 1 && b->generation != 2)) break;
        snprintf(b->build_id, sizeof(b->build_id), "%llu", (unsigned long long)build);
        b->endpoint_count = gog_endpoints(&json, pc5_json_get(&json, it, "urls"), b->generation, b->endpoints, GOG_ENDPOINTS);
        if (!b->endpoint_count) break;
        if (b->generation == 2) {
            const char *u = b->endpoints[0].url[0] ? b->endpoints[0].url : b->endpoints[0].url_format;
            const char *q = strchr(u, '?'), *slash;
            size_t n = q ? (size_t)(q - u) : strlen(u);
            char head[1024];
            snprintf(head, sizeof(head), "%.*s", (int)n, u);
            slash = strrchr(head, '/');
            if (!slash || !gog_is_md5(slash + 1)) break;
            pc5_copy(b->meta_id, sizeof(b->meta_id), slash + 1);
        } else {
            b->product = gog_json_id(&json, pc5_json_get(&json, it, "product_id"));
            uint64_t legacy = gog_json_id(&json, pc5_json_get(&json, it, "legacy_build_id"));
            if (!b->product || !legacy) break;
            snprintf(b->legacy, sizeof(b->legacy), "%llu", (unsigned long long)legacy);
        }
        result = 0;
        goto out;
    }
    if (result) {
        if (b->build_id[0]) snprintf(error, size, "%s", "GOG's build list couldn't be read.");
        else result = 1;
    }
out:
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

int gog_newest_build(uint64_t product, char *build_id, size_t build_size, int *generation, char *error, size_t size)
{
    Build b;
    int r = choose_build(product, &b, error, size);
    if (!r) {
        pc5_copy(build_id, build_size, b.build_id);
        *generation = b.generation;
    }
    return r;
}

/* A file from a CDN whose MD5 is hash (NULL: not checked), kept in path; tried from each base. */
static int fetch_checked(const char *const *urls, int count, const char *hash, const char *path, Pc5Buf *out,
                         size_t max, char *error, size_t size)
{
    char have[33];
    out->len = 0;
    if (path && !pc5_read_file(path, out, max)) {
        pc5_gog_md5_hex(out->data, out->len, have);
        if (!hash || !strcmp(have, hash)) return 0;
    }
    for (int i = 0; i < count; i++) {
        int status = 0;
        out->len = 0;
        if (gog_http.get(gog_http.context, urls[i], NULL, out, max, &status) || status != 200) continue;
        pc5_gog_md5_hex(out->data, out->len, have);
        if (hash && strcmp(have, hash)) continue;
        if (path) gog_write_whole(path, out->data, out->len);
        return 0;
    }
    snprintf(error, size, "%s", "A part of the game's file list didn't come from GOG. Try again later.");
    return -1;
}

/* ---- a manifest's items, one at a time ---------------------------------------------------- */

/* The end of the JSON value at p (one past it), or NULL. */
static const char *value_end(const char *p, const char *end)
{
    int depth = 0;
    while (p < end) {
        char c = *p;
        if (c == '"') {
            for (p++; p < end && *p != '"'; p++)
                if (*p == '\\') p++;
            if (p >= end) return NULL;
            p++;
            if (!depth) return p;
            continue;
        }
        if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') {
            if (--depth < 0) return NULL;
            if (!depth) return p + 1;
        } else if (!depth && (c == ',' || c == ' ' || c == '\n' || c == '\r' || c == '\t')) {
            return p;
        }
        p++;
    }
    return depth ? NULL : p;
}

static const char *skip_space(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
    return p;
}

/* In the object at p ('{'), the value of key at its top, or NULL. */
static const char *object_value(const char *p, const char *end, const char *key)
{
    size_t klen = strlen(key);
    p = skip_space(p, end);
    if (p >= end || *p != '{') return NULL;
    p++;
    for (;;) {
        p = skip_space(p, end);
        if (p >= end || *p == '}') return NULL;
        if (*p != '"') return NULL;
        const char *k = p + 1, *kend = value_end(p, end);
        if (!kend) return NULL;
        int match = (size_t)(kend - 1 - k) == klen && !memcmp(k, key, klen);
        p = skip_space(kend, end);
        if (p >= end || *p != ':') return NULL;
        p = skip_space(p + 1, end);
        if (match) return p;
        const char *v = value_end(p, end);
        if (!v) return NULL;
        p = skip_space(v, end);
        if (p < end && *p == ',') p++;
    }
}

typedef int (*ItemFn)(void *context, const Pc5Json *item);

/* Calls fn on each object of the array at p. -1 when the array can't be read or fn says so. */
static int each_item(const char *p, const char *end, ItemFn fn, void *context)
{
    p = skip_space(p, end);
    if (p >= end || *p != '[') return -1;
    p++;
    for (;;) {
        p = skip_space(p, end);
        if (p >= end) return -1;
        if (*p == ']') return 0;
        const char *v = value_end(p, end);
        if (!v) return -1;
        if (*p == '{') {
            Pc5Json item = { 0 };
            if (pc5_json_parse(&item, p, (size_t)(v - p), 200000)) return -1;
            int r = fn(context, &item);
            pc5_json_free(&item);
            if (r) return -1;
        }
        p = skip_space(v, end);
        if (p < end && *p == ',') p++;
    }
}

/* ---- placing a depot's files --------------------------------------------------------------- */

typedef struct Placer {
    GogPlan *plan;
    char source[32];
    uint64_t product;
    int gen1;
    int redist;              /* a __redist dependency: under _CommonRedist/<id>/ */
    char dependency[72];
    volatile int *cancel;
    /* folded path -> file index, for the later depot to win */
    uint32_t *slots;
    uint32_t slot_count;
} Placer;

static uint32_t fold_hash(const char *text)
{
    uint32_t h = 2166136261u;
    for (; *text; text++) {
        char c = (*text >= 'A' && *text <= 'Z') ? (char)(*text + 32) : *text;
        h = (h ^ (uint8_t)c) * 16777619u;
    }
    return h;
}

static int placer_grow(Placer *pl)
{
    uint32_t count = pl->slot_count ? pl->slot_count * 2 : 4096;
    uint32_t *slots = pc5_alloc(sizeof(uint32_t) * count);
    if (!slots) return -1;
    for (uint32_t i = 0; i < count; i++) slots[i] = UINT32_MAX;
    for (uint32_t i = 0; i < pl->plan->file_count; i++) {
        if (!pl->plan->files[i].path) continue;
        uint32_t at = fold_hash(pl->plan->files[i].path) & (count - 1);
        while (slots[at] != UINT32_MAX) at = (at + 1) & (count - 1);
        slots[at] = i;
    }
    pc5_free(pl->slots);
    pl->slots = slots;
    pl->slot_count = count;
    return 0;
}

/* The file already planned at path (any case), or -1. */
static int64_t placer_find(Placer *pl, const char *path)
{
    if (!pl->slot_count) return -1;
    uint32_t at = fold_hash(path) & (pl->slot_count - 1);
    while (pl->slots[at] != UINT32_MAX) {
        const GogFile *f = &pl->plan->files[pl->slots[at]];
        if (f->path && !strcasecmp(f->path, path)) return pl->slots[at];
        at = (at + 1) & (pl->slot_count - 1);
    }
    return -1;
}

static int placer_note(Placer *pl, uint32_t index)
{
    if ((pl->plan->file_count + 1) * 2 > pl->slot_count && placer_grow(pl)) return -1;
    uint32_t at = fold_hash(pl->plan->files[index].path) & (pl->slot_count - 1);
    while (pl->slots[at] != UINT32_MAX) at = (at + 1) & (pl->slot_count - 1);
    pl->slots[at] = index;
    return 0;
}

/* Where a file of the depot goes in the game's folder: "" to leave it out. */
static int place(const Placer *pl, const char *raw, int support, char *out, size_t size)
{
    char path[1100], rest[1100];
    if (pc5_gog_path(raw, path, sizeof(path))) return -1;
    if (pl->redist) {
        /* __redist/<anything>: kept under _CommonRedist, where PC5 looks for redistributables */
        const char *r = path;
        if (!strncasecmp(r, "__redist/", 9)) r += 9;
        return pc5_format(out, size, "_CommonRedist/%s", r);
    }
    if (support) {
        char prefix[32];
        const char *p = path;
        snprintf(prefix, sizeof(prefix), "%llu/", (unsigned long long)pl->product);
        if (pl->gen1 && !strncmp(p, prefix, strlen(prefix))) p += strlen(prefix);
        if (!strncasecmp(p, "app/", 4)) return pc5_format(out, size, "%s", p + 4);
        if (pc5_format(rest, sizeof(rest), "%s", p)) return -1;
        return pc5_format(out, size, GOG_META_DIR "/support/%llu/%s", (unsigned long long)pl->product, rest);
    }
    return pc5_format(out, size, "%s", path);
}

/* A file planned: the later depot's replaces an earlier one at the same path (any case). */
static GogFile *placer_file(Placer *pl, const char *path)
{
    int64_t old = placer_find(pl, path);
    if (old >= 0) {
        GogFile *f = &pl->plan->files[old];
        pl->plan->total_size -= f->size;
        for (uint32_t k = 0; k < f->units; k++) pl->plan->total_download -= pl->plan->units[f->first_unit + k].compressed_size;
        /* the old one stays in the list, left out: no path */
        pc5_free(f->path);
        f->path = NULL;
    }
    GogFile *f = plan_add_file(pl->plan, path);
    if (!f || placer_note(pl, pl->plan->file_count - 1)) return NULL;
    pc5_copy(f->source, sizeof(f->source), pl->source);
    return f;
}

static int has_flag(const Pc5Json *item, uint32_t flags, const char *flag)
{
    for (uint32_t i = 0; flags && item->tokens[flags].type == PC5_JSON_ARRAY; i++) {
        uint32_t t = pc5_json_item(item, flags, i);
        char text[32];
        if (!t) break;
        if (!pc5_json_text(item, t, text, sizeof(text)) && !strcmp(text, flag)) return 1;
    }
    return 0;
}

/* A generation 2 depot's item. */
static int item_v2(void *context, const Pc5Json *item)
{
    Placer *pl = context;
    char type[32], raw[1100], path[1200];
    if (pl->cancel && *pl->cancel) return -1;
    gog_json_str(item, 0, "type", type, sizeof(type));
    gog_json_str(item, 0, "path", raw, sizeof(raw));
    int support = has_flag(item, pc5_json_get(item, 0, "flags"), "support");
    if (strcmp(type, "DepotFile") && strcmp(type, "DepotDirectory")) return 0;   /* links aren't made */
    if (place(pl, raw, support, path, sizeof(path))) {
        gog_say("PC5 GOG a file's path left out: %.200s", raw);
        return 0;
    }
    if (!strcmp(type, "DepotDirectory")) {
        if (placer_find(pl, path) >= 0) return 0;
        GogFile *d = placer_file(pl, path);
        if (!d) return -1;
        d->directory = 1;
        return 0;
    }
    GogFile *f = placer_file(pl, path);
    if (!f) return -1;
    uint32_t chunks = pc5_json_get(item, 0, "chunks");
    gog_json_str(item, 0, "md5", f->md5, sizeof(f->md5));
    for (uint32_t i = 0; chunks && item->tokens[chunks].type == PC5_JSON_ARRAY; i++) {
        uint32_t c = pc5_json_item(item, chunks, i);
        if (!c) break;
        GogUnit *u = plan_add_unit(pl->plan);
        if (!u) return -1;
        gog_json_str(item, c, "compressedMd5", u->compressed_md5, sizeof(u->compressed_md5));
        gog_json_str(item, c, "md5", u->md5, sizeof(u->md5));
        if (gog_json_u64(item, pc5_json_get(item, c, "compressedSize"), &u->compressed_size) ||
            gog_json_u64(item, pc5_json_get(item, c, "size"), &u->size) || !gog_is_md5(u->compressed_md5) ||
            !gog_is_md5(u->md5) || !u->compressed_size || u->size > (64u << 20) || u->compressed_size > (64u << 20))
            return -1;
        pl->plan->files[pl->plan->file_count - 1].units++;
        pl->plan->files[pl->plan->file_count - 1].size += u->size;
        pl->plan->total_download += u->compressed_size;
    }
    f = &pl->plan->files[pl->plan->file_count - 1];
    if (!gog_is_md5(f->md5)) {
        f->md5[0] = 0;
        if (f->units == 1) pc5_copy(f->md5, sizeof(f->md5), pl->plan->units[f->first_unit].md5);
    }
    pl->plan->total_size += f->size;
    return 0;
}

/* A generation 1 depot's file. */
static int item_v1(void *context, const Pc5Json *item)
{
    Placer *pl = context;
    char raw[1100], path[1200], url[128];
    if (pl->cancel && *pl->cancel) return -1;
    gog_json_str(item, 0, "path", raw, sizeof(raw));
    if (!raw[0]) return 0;
    int support = gog_json_true(item, pc5_json_get(item, 0, "support"));
    if (place(pl, raw, support, path, sizeof(path))) return 0;
    if (gog_json_true(item, pc5_json_get(item, 0, "directory"))) {
        if (placer_find(pl, path) >= 0) return 0;
        GogFile *d = placer_file(pl, path);
        if (!d) return -1;
        d->directory = 1;
        return 0;
    }
    if (pc5_json_get(item, 0, "symlinkType") || pc5_json_get(item, 0, "target")) return 0;
    uint64_t size = 0, offset = 0;
    if (gog_json_u64(item, pc5_json_get(item, 0, "size"), &size) ||
        gog_json_u64(item, pc5_json_get(item, 0, "offset"), &offset))
        return 0;
    char hash[40];
    gog_json_str(item, 0, "hash", hash, sizeof(hash));
    if (!gog_is_md5(hash)) return 0;
    /* "<product>/main.bin": the product whose main.bin holds it */
    gog_json_str(item, 0, "url", url, sizeof(url));
    char source[32];
    pc5_copy(source, sizeof(source), pl->source);
    if (url[0]) {
        char *slash = strchr(url, '/');
        if (slash) *slash = 0;
        if (gog_id(url)) pc5_copy(source, sizeof(source), url);
    }
    GogFile *f = placer_file(pl, path);
    if (!f) return -1;
    pc5_copy(f->source, sizeof(f->source), source);
    pc5_copy(f->md5, sizeof(f->md5), hash);
    f->range = 1;
    f->size = size;
    for (uint64_t at = 0; at < size; at += 10u << 20) {
        GogUnit *u = plan_add_unit(pl->plan);
        if (!u) return -1;
        u->offset = offset + at;
        u->size = u->compressed_size = size - at < (10u << 20) ? size - at : (10u << 20);
        pl->plan->files[pl->plan->file_count - 1].units++;
    }
    pl->plan->total_size += size;
    pl->plan->total_download += size;
    return 0;
}

/* ---- dependencies (DOSBox, ScummVM, redistributables) ------------------------------------------ */

/* Packages Wine puts back by itself, or that PC5 leaves out (pc5_msi.h): not downloaded. */
static int dependency_left_out(const char *id)
{
    static const char *const prefixes[] = { "MSVC", "DirectX", "DX", "dotNet", "dotnet", "VCRedist", "vcredist" };
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (!strncasecmp(id, prefixes[i], strlen(prefixes[i]))) return 1;
    return 0;
}

static int add_dependencies(GogPlan *plan, Placer *pl, char ids[][72], int count, const char *work, char *error, size_t size)
{
    Pc5Buf buf = { 0 }, raw = { 0 }, text = { 0 };
    Pc5Json json = { 0 }, repo = { 0 };
    int status = 0, result = -1;
    char manifest_url[1024], repo_id[40];
    if (!count) return 0;
    if (gog_get("https://content-system.gog.com/dependencies/repository?generation=2", 0, &buf, 65536, &status, NULL,
                error, size) || status != 200 || pc5_json_parse(&json, (char *)buf.data, buf.len, 4096)) {
        snprintf(error, size, "%s", "GOG's list of dependencies didn't come. Try again later.");
        goto out;
    }
    gog_json_str(&json, 0, "repository_manifest", manifest_url, sizeof(manifest_url));
    const char *slash = strrchr(manifest_url, '/');
    if (!slash || !gog_is_md5(slash + 1) || strncmp(manifest_url, "https://", 8)) {
        snprintf(error, size, "%s", "GOG's list of dependencies couldn't be read.");
        goto out;
    }
    pc5_copy(repo_id, sizeof(repo_id), slash + 1);
    char path[PC5_PATH];
    const char *urls[1] = { manifest_url };
    if (pc5_format(path, sizeof(path), "%s/dependencies-%s", work, repo_id) ||
        fetch_checked(urls, 1, repo_id, path, &raw, 64u << 20, error, size) || gog_unzlib(raw.data, raw.len, 1 << 20, &text) ||
        pc5_json_parse(&repo, (char *)text.data, text.len, 200000)) {
        if (!error[0]) snprintf(error, size, "%s", "GOG's list of dependencies couldn't be read.");
        goto out;
    }
    char base[1024];
    const char *meta = strstr(manifest_url, "/content-system/v2/dependencies/meta/");
    if (!meta) goto out;
    snprintf(base, sizeof(base), "%.*s", (int)(meta - manifest_url), manifest_url);
    uint32_t depots = pc5_json_get(&repo, 0, "depots");
    for (int w = 0; w < count; w++) {
        int found = 0;
        for (uint32_t i = 0; depots; i++) {
            uint32_t d = pc5_json_item(&repo, depots, i);
            char id[72], man[40], exe[512];
            if (!d) break;
            gog_json_str(&repo, d, "dependencyId", id, sizeof(id));
            if (strcmp(id, ids[w])) continue;
            found = 1;
            gog_json_str(&repo, d, "manifest", man, sizeof(man));
            uint32_t executable = pc5_json_get(&repo, d, "executable");
            gog_json_str(&repo, executable, "path", exe, sizeof(exe));
            if (!gog_is_md5(man)) break;
            int redist = !strncasecmp(exe, "__redist", 8);
            if (redist && dependency_left_out(id)) {
                gog_say("PC5 GOG dependency %s left out: Wine has it", id);
                break;
            }
            char galaxy[64], url[1200], mpath[PC5_PATH];
            Pc5Buf mraw = { 0 }, mtext = { 0 };
            gog_galaxy(man, galaxy, sizeof(galaxy));
            snprintf(url, sizeof(url), "%s/content-system/v2/dependencies/meta/%s", base, galaxy);
            const char *murls[1] = { url };
            pc5_format(mpath, sizeof(mpath), "%s/manifest-%s", work, man);
            int ok = !fetch_checked(murls, 1, man, mpath, &mraw, 64u << 20, error, size) &&
                     !gog_unzlib(mraw.data, mraw.len, 256u << 20, &mtext);
            if (ok) {
                const char *end = (char *)mtext.data + mtext.len, *dep = object_value((char *)mtext.data, end, "depot");
                const char *items = dep ? object_value(dep, end, "items") : NULL;
                pc5_copy(pl->source, sizeof(pl->source), "dep");
                pl->redist = redist;
                pl->gen1 = 0;
                pc5_copy(pl->dependency, sizeof(pl->dependency), id);
                ok = items && !each_item(items, end, item_v2, pl);
                pl->redist = 0;
            }
            pc5_buf_free(&mraw);
            pc5_buf_free(&mtext);
            if (!ok) {
                if (!error[0]) snprintf(error, size, "The game's %s files couldn't be listed.", id);
                goto out;
            }
            gog_say("PC5 GOG dependency %s%s", id, redist ? " (a redistributable)" : "");
            break;
        }
        if (!found) gog_say("PC5 GOG dependency %s isn't in GOG's store", ids[w]);
    }
    (void)plan;
    result = 0;
out:
    pc5_buf_free(&buf);
    pc5_buf_free(&raw);
    pc5_buf_free(&text);
    pc5_json_free(&json);
    pc5_json_free(&repo);
    return result;
}

static int add_dependency_id(char ids[][72], int *count, int max, const char *id)
{
    if (!id[0] || strlen(id) > 64) return 0;
    for (int i = 0; i < *count; i++)
        if (!strcmp(ids[i], id)) return 0;
    if (*count >= max) return 0;
    pc5_copy(ids[(*count)++], 72, id);
    return 0;
}

/* ---- generation 2 ------------------------------------------------------------------------- */

static int owned_in(const uint64_t *owned, int count, uint64_t id)
{
    for (int i = 0; i < count; i++)
        if (owned[i] == id) return 1;
    return 0;
}

static int plan_v2(GogPlan *plan, const Build *b, uint64_t product, const uint64_t *owned, int owned_count,
                   const char *language, const char *work, Placer *pl, char *error, size_t size)
{
    Pc5Buf products_text = { 0 };
    Pc5Buf raw = { 0 }, text = { 0 };
    Pc5Json meta = { 0 };
    int result = -1;
    char urls_store[GOG_ENDPOINTS][1100];
    const char *urls[GOG_ENDPOINTS];
    int url_count = 0;
    char path[PC5_PATH];

    for (int i = 0; i < b->endpoint_count; i++)
        if (!gog_fill_url(&b->endpoints[i], "", urls_store[url_count], sizeof(urls_store[0]))) {
            urls[url_count] = urls_store[url_count];
            url_count++;
        }
    if (pc5_format(path, sizeof(path), "%s/meta-%s", work, b->meta_id) ||
        fetch_checked(urls, url_count, b->meta_id, path, &raw, 64u << 20, error, size)) goto out;
    if (gog_unzlib(raw.data, raw.len, 4u << 20, &text) || pc5_json_parse(&meta, (char *)text.data, text.len, 400000)) {
        snprintf(error, size, "%s", "The game's build couldn't be read.");
        goto out;
    }
    if (gog_json_id(&meta, pc5_json_get(&meta, 0, "baseProductId")) != product) {
        snprintf(error, size, "%s", "GOG's build is of another game.");
        goto out;
    }
    plan->generation = 2;
    pc5_copy(plan->build_id, sizeof(plan->build_id), b->build_id);
    pc5_copy(plan->meta_id, sizeof(plan->meta_id), b->meta_id);
    /* the products: the game, then its DLC the account owns, in the meta's order */
    uint64_t products[PC5_GOG_DLCS + 1];
    int product_count = 0;
    products[product_count++] = product;
    uint32_t mp = pc5_json_get(&meta, 0, "products");
    for (uint32_t i = 0; mp && product_count <= PC5_GOG_DLCS; i++) {
        uint32_t t = pc5_json_item(&meta, mp, i);
        if (!t) break;
        uint64_t id = gog_json_id(&meta, pc5_json_get(&meta, t, "productId"));
        if (id && id != product && owned_in(owned, owned_count, id)) products[product_count++] = id;
    }
    /* the language */
    uint32_t depots = pc5_json_get(&meta, 0, "depots");
    int want = language_index(language), chosen = -1;
    for (int pass = 0; pass < 2 && chosen < 0; pass++) {
        int lang = pass ? 0 : want;
        for (uint32_t i = 0; depots && chosen < 0; i++) {
            uint32_t d = pc5_json_item(&meta, depots, i);
            if (!d) break;
            if (gog_json_id(&meta, pc5_json_get(&meta, d, "productId")) != product) continue;
            if (depot_has(&meta, pc5_json_get(&meta, d, "languages"), lang)) chosen = lang;
        }
    }
    pc5_copy(plan->language, sizeof(plan->language), chosen >= 0 ? languages[chosen].codes[0] : "en-US");
    /* the depots, each product's in turn */
    products_text.len = 0;
    for (int p = 0; p < product_count; p++) {
        int any64 = 0, kept = 0;
        for (uint32_t i = 0; depots; i++) {
            uint32_t d = pc5_json_item(&meta, depots, i);
            if (!d) break;
            if (gog_json_id(&meta, pc5_json_get(&meta, d, "productId")) != products[p]) continue;
            uint32_t bits = pc5_json_get(&meta, d, "osBitness");
            for (uint32_t k = 0; bits; k++) {
                uint32_t t = pc5_json_item(&meta, bits, k);
                char v[8];
                if (!t) break;
                if (!pc5_json_text(&meta, t, v, sizeof(v)) && !strcmp(v, "64")) any64 = 1;
            }
        }
        for (uint32_t i = 0; depots; i++) {
            uint32_t d = pc5_json_item(&meta, depots, i);
            char manifest[40];
            if (!d) break;
            if (gog_json_id(&meta, pc5_json_get(&meta, d, "productId")) != products[p]) continue;
            uint32_t langs = pc5_json_get(&meta, d, "languages");
            if (!depot_any(&meta, langs) && !(chosen >= 0 && depot_has(&meta, langs, chosen))) continue;
            uint32_t bits = pc5_json_get(&meta, d, "osBitness");
            if (any64 && bits) {
                int keep = 0;
                for (uint32_t k = 0; bits; k++) {
                    uint32_t t = pc5_json_item(&meta, bits, k);
                    char v[8];
                    if (!t) break;
                    if (!pc5_json_text(&meta, t, v, sizeof(v)) && (!strcmp(v, "64") || !strcmp(v, "*"))) keep = 1;
                }
                if (!keep) continue;
            }
            gog_json_str(&meta, d, "manifest", manifest, sizeof(manifest));
            if (!gog_is_md5(manifest)) {
                snprintf(error, size, "%s", "The game's build couldn't be read.");
                goto out;
            }
            /* the manifest, from each CDN in turn */
            char galaxy[64], murl_store[GOG_ENDPOINTS][1300], mpath[PC5_PATH];
            const char *murls[GOG_ENDPOINTS];
            int murl_count = 0;
            gog_galaxy(manifest, galaxy, sizeof(galaxy));
            for (int k = 0; k < url_count; k++) {
                const char *cut = strstr(urls[k], "/content-system/v2/meta/");
                if (!cut) continue;
                snprintf(murl_store[murl_count], sizeof(murl_store[0]), "%.*s/content-system/v2/meta/%s", (int)(cut - urls[k]),
                         urls[k], galaxy);
                murls[murl_count] = murl_store[murl_count];
                murl_count++;
            }
            Pc5Buf mraw = { 0 }, mtext = { 0 };
            pc5_format(mpath, sizeof(mpath), "%s/manifest-%s", work, manifest);
            int ok = !fetch_checked(murls, murl_count, manifest, mpath, &mraw, 64u << 20, error, size) &&
                     !gog_unzlib(mraw.data, mraw.len, 256u << 20, &mtext);
            if (ok) {
                const char *end = (char *)mtext.data + mtext.len, *dep = object_value((char *)mtext.data, end, "depot");
                const char *items = dep ? object_value(dep, end, "items") : NULL;
                snprintf(pl->source, sizeof(pl->source), "%llu", (unsigned long long)products[p]);
                pl->product = products[p];
                pl->gen1 = 0;
                ok = items && !each_item(items, end, item_v2, pl);
            }
            pc5_buf_free(&mraw);
            pc5_buf_free(&mtext);
            if (!ok) {
                if (!error[0]) snprintf(error, size, "%s", "The game's file list couldn't be read.");
                goto out;
            }
            kept++;
        }
        if (kept) pc5_buf_printf(&products_text, "%s%llu", products_text.len ? "," : "", (unsigned long long)products[p]);
    }
    if (pc5_buf_terminate(&products_text)) goto out;
    pc5_copy(plan->products, sizeof(plan->products), (char *)products_text.data);
    pc5_buf_free(&products_text);
    /* its dependencies */
    char ids[32][72];
    int id_count = 0;
    uint32_t deps = pc5_json_get(&meta, 0, "dependencies");
    for (uint32_t i = 0; deps; i++) {
        uint32_t t = pc5_json_item(&meta, deps, i);
        char id[72];
        if (!t) break;
        if (!pc5_json_text(&meta, t, id, sizeof(id))) add_dependency_id(ids, &id_count, 32, id);
    }
    result = add_dependencies(plan, pl, ids, id_count, work, error, size);
out:
    pc5_buf_free(&products_text);
    pc5_buf_free(&raw);
    pc5_buf_free(&text);
    pc5_json_free(&meta);
    return result;
}

/* ---- generation 1 ------------------------------------------------------------------------- */

static int plan_v1(GogPlan *plan, const Build *b, uint64_t product, const uint64_t *owned, int owned_count,
                   const char *language, const char *work, Placer *pl, char *error, size_t size)
{
    Pc5Buf products_text = { 0 };
    Pc5Buf raw = { 0 };
    Pc5Json repo = { 0 };
    int result = -1, status = 0;
    char url[1100];

    for (int i = 0; i < b->endpoint_count && result; i++) {
        if (gog_fill_url(&b->endpoints[i], "", url, sizeof(url))) continue;
        raw.len = 0;
        if (gog_http.get(gog_http.context, url, NULL, &raw, 1 << 20, &status) || status != 200) continue;
        result = 0;
    }
    if (result || pc5_buf_terminate(&raw) || pc5_json_parse(&repo, (char *)raw.data, raw.len, 200000)) {
        snprintf(error, size, "%s", "The game's file list didn't come from GOG. Try again later.");
        result = -1;
        goto out;
    }
    result = -1;
    uint32_t prod = pc5_json_get(&repo, 0, "product");
    if (gog_json_id(&repo, pc5_json_get(&repo, prod, "rootGameID")) != product) {
        snprintf(error, size, "%s", "GOG's build is of another game.");
        goto out;
    }
    plan->generation = 1;
    pc5_copy(plan->build_id, sizeof(plan->build_id), b->build_id);
    pc5_copy(plan->timestamp, sizeof(plan->timestamp), b->legacy);
    pc5_gog_md5_hex(raw.data, raw.len, plan->meta_id);
    memcpy(plan->repo_endpoints, b->endpoints, sizeof(b->endpoints));
    plan->repo_endpoint_count = b->endpoint_count;
    /* the products: the game, then its DLC the account owns, in the repository's order */
    uint64_t products[PC5_GOG_DLCS + 1];
    int product_count = 0;
    products[product_count++] = product;
    uint32_t game_ids = pc5_json_get(&repo, prod, "gameIDs");
    for (uint32_t i = 0; game_ids && product_count <= PC5_GOG_DLCS; i++) {
        uint32_t t = pc5_json_item(&repo, game_ids, i);
        if (!t) break;
        uint64_t id = gog_json_id(&repo, pc5_json_get(&repo, t, "gameID"));
        if (id && id != product && owned_in(owned, owned_count, id)) products[product_count++] = id;
    }
    uint32_t depots = pc5_json_get(&repo, prod, "depots");
    int want = language_index(language), chosen = -1;
    for (int pass = 0; pass < 2 && chosen < 0; pass++) {
        int lang = pass ? 0 : want;
        for (uint32_t i = 0; depots && chosen < 0; i++) {
            uint32_t d = pc5_json_item(&repo, depots, i);
            if (!d) break;
            if (depot_has(&repo, pc5_json_get(&repo, d, "languages"), lang)) chosen = lang;
        }
    }
    pc5_copy(plan->language, sizeof(plan->language), chosen >= 0 ? languages[chosen].codes[0] : "en-US");
    char base[1100];
    const char *cut = strstr(url, "/content-system/v1/manifests/");
    if (!cut) goto out;
    snprintf(base, sizeof(base), "%.*s", (int)(cut - url), url);
    char ids[32][72];
    int id_count = 0;
    products_text.len = 0;
    for (int p = 0; p < product_count; p++) {
        int kept = 0;
        for (uint32_t i = 0; depots; i++) {
            uint32_t d = pc5_json_item(&repo, depots, i);
            char redist[72], manifest[80], first[32];
            if (!d) break;
            gog_json_str(&repo, d, "redist", redist, sizeof(redist));
            if (redist[0]) {
                if (!p) add_dependency_id(ids, &id_count, 32, redist);
                continue;
            }
            /* the product a depot belongs to: its first gameID the install takes */
            uint32_t gids = pc5_json_get(&repo, d, "gameIDs");
            uint64_t owner = 0;
            first[0] = 0;
            for (uint32_t k = 0; gids && !owner; k++) {
                uint32_t t = pc5_json_item(&repo, gids, k);
                if (!t) break;
                uint64_t id = gog_json_id(&repo, t);
                if (!k) snprintf(first, sizeof(first), "%llu", (unsigned long long)id);
                for (int q = 0; q < product_count && !owner; q++)
                    if (products[q] == id) owner = id;
            }
            if (owner != products[p]) continue;
            uint32_t systems = pc5_json_get(&repo, d, "systems");
            int windows = !systems;
            for (uint32_t k = 0; systems; k++) {
                uint32_t t = pc5_json_item(&repo, systems, k);
                char s[24];
                if (!t) break;
                if (!pc5_json_text(&repo, t, s, sizeof(s)) && !strcasecmp(s, "Windows")) windows = 1;
            }
            uint32_t langs = pc5_json_get(&repo, d, "languages");
            if (!windows || (!depot_any(&repo, langs) && !(chosen >= 0 && depot_has(&repo, langs, chosen)))) continue;
            gog_json_str(&repo, d, "manifest", manifest, sizeof(manifest));
            size_t mn = strlen(manifest);
            if (mn < 6 || mn > 69 || strcmp(manifest + mn - 5, ".json")) continue;
            char murl[1400], mpath[PC5_PATH];
            Pc5Buf mtext = { 0 };
            Pc5Json mjson = { 0 };
            snprintf(murl, sizeof(murl), "%s/content-system/v1/manifests/%s/windows/%s/%s", base, first, b->legacy, manifest);
            const char *murls[1] = { murl };
            pc5_format(mpath, sizeof(mpath), "%s/v1-%s", work, manifest);
            int ok = !fetch_checked(murls, 1, NULL, mpath, &mtext, 256u << 20, error, size) && !pc5_buf_terminate(&mtext);
            if (ok) {
                const char *end = (char *)mtext.data + mtext.len, *dep = object_value((char *)mtext.data, end, "depot");
                const char *files = dep ? object_value(dep, end, "files") : NULL;
                snprintf(pl->source, sizeof(pl->source), "%llu", (unsigned long long)products[p]);
                pl->product = products[p];
                pl->gen1 = 1;
                ok = files && !each_item(files, end, item_v1, pl);
            }
            pc5_buf_free(&mtext);
            pc5_json_free(&mjson);
            if (!ok) {
                if (!error[0]) snprintf(error, size, "%s", "The game's file list couldn't be read.");
                goto out;
            }
            kept++;
        }
        if (kept) pc5_buf_printf(&products_text, "%s%llu", products_text.len ? "," : "", (unsigned long long)products[p]);
    }
    if (pc5_buf_terminate(&products_text)) goto out;
    pc5_copy(plan->products, sizeof(plan->products), (char *)products_text.data);
    pc5_buf_free(&products_text);
    (void)status;
    result = add_dependencies(plan, pl, ids, id_count, work, error, size);
out:
    pc5_buf_free(&products_text);
    pc5_buf_free(&raw);
    pc5_json_free(&repo);
    return result;
}

int gog_plan_make(GogPlan *plan, uint64_t product, const uint64_t *owned, int owned_count, const char *language,
                  const char *work, volatile int *cancel, char *error, size_t size, int *signed_out)
{
    Build b;
    Placer pl;
    memset(plan, 0, sizeof(*plan));
    memset(&pl, 0, sizeof(pl));
    error[0] = 0;
    if (signed_out) *signed_out = 0;
    if (pc5_mkdirs(work)) {
        snprintf(error, size, "The console couldn't make a folder: %s.", strerror(errno));
        return -1;
    }
    int r = choose_build(product, &b, error, size);
    if (r > 0) snprintf(error, size, "%s", "GOG has no Windows build of this game.");
    if (r) return -1;
    plan->product = product;
    pl.plan = plan;
    pl.cancel = cancel;
    int result = b.generation == 2 ? plan_v2(plan, &b, product, owned, owned_count, language, work, &pl, error, size)
                                   : plan_v1(plan, &b, product, owned, owned_count, language, work, &pl, error, size);
    pc5_free(pl.slots);
    if (result) {
        gog_plan_free(plan);
        return -1;
    }
    /* the files left out by a later depot are taken out of the list */
    uint32_t kept = 0;
    for (uint32_t i = 0; i < plan->file_count; i++)
        if (plan->files[i].path) plan->files[kept++] = plan->files[i];
    plan->file_count = kept;
    gog_say("PC5 GOG plan product=%llu gen=%d build=%s files=%u size=%llu download=%llu", (unsigned long long)product,
            plan->generation, plan->build_id, plan->file_count, (unsigned long long)plan->total_size,
            (unsigned long long)plan->total_download);
    return 0;
}
