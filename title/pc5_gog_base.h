/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the pieces the GOG code shares (pc5_gog.c, pc5_gog_plan.c, pc5_gog_fetch.c, pc5_gog_play.c),
 * private to them. After Playden's src/gog (https://github.com/leolobato/playden-ps5, GPL 3.0 or
 * later, Copyright Playden contributors), written again in C for PC5. */
#ifndef PC5_GOG_BASE_H
#define PC5_GOG_BASE_H
#include "pc5_gog.h"
#include "pc5_json.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GOG_CLIENT_ID "46899977096215655"
#define GOG_CLIENT_SECRET "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9"
#define GOG_REDIRECT "https://embed.gog.com/on_login_success?origin=client"
#define GOG_META_DIR ".pc5-gog"   /* a game's GOG notes, in its folder */

/* ---- shared state (pc5_gog.c) ---- */
extern char gog_root[PC5_PATH];
extern Pc5GogHttp gog_http;
void gog_say(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* ---- small things ---- */
void gog_md5(const void *data, size_t size, uint8_t digest[16]);
typedef struct GogMd5 {
    uint32_t a, b, c, d;
    uint64_t length;
    uint8_t block[64];
    size_t used;
} GogMd5;
void gog_md5_init(GogMd5 *m);
void gog_md5_update(GogMd5 *m, const void *data, size_t size);
void gog_md5_final(GogMd5 *m, uint8_t digest[16]);
void gog_hex(const uint8_t *bytes, size_t n, char *out);
int gog_is_md5(const char *text);
/* "ab/cd/abcd..." */
int gog_galaxy(const char *hash, char *out, size_t size);
/* Percent-encoded (RFC 3986's unreserved characters as they are). */
int gog_encode(const char *text, char *out, size_t size);
/* A decimal product id, as GOG writes them (no sign, no leading zero, fits 64 bits): 0 for none. */
uint64_t gog_id(const char *text);
/* A JSON value that is an id (a number or a string holding one): 0 for none. */
uint64_t gog_json_id(const Pc5Json *json, uint32_t token);
/* A JSON value's text, "" when there is none. */
void gog_json_str(const Pc5Json *json, uint32_t object, const char *key, char *out, size_t size);
/* A whole non-negative JSON integer (number or digits in a string): 0 and -1 for none. */
int gog_json_u64(const Pc5Json *json, uint32_t token, uint64_t *out);
int gog_json_true(const Pc5Json *json, uint32_t token);
/* GET url (with the account's token when bearer) into out: 0 with *status, or -1 when no answer came. */
int gog_get(const char *url, int bearer, Pc5Buf *out, size_t max, int *status, int *signed_out, char *error,
            size_t size);
/* A zlib stream inflated, its size not known: into out (at most cap bytes). 0, or -1. */
int gog_unzlib(const uint8_t *in, size_t size, size_t cap, Pc5Buf *out);
/* Folders made (mkdir -p) for the file at path. */
int gog_parent_dirs(const char *path);
/* "The Witcher 3: Wild Hunt" as a folder name Windows and the console both take. */
void gog_folder_name(const char *title, char *out, size_t size);
/* ASCII lower case, for comparing paths as Windows does. */
void gog_fold(const char *text, char *out, size_t size);
/* Written whole: a temporary file, then renamed over path. */
int gog_write_whole(const char *path, const void *data, size_t size);
int gog_sleep_ms(int ms, volatile int *cancel);

/* ---- endpoints (a CDN and how its addresses are made) ---- */
enum { GOG_PARAMS = 16, GOG_ENDPOINTS = 8 };
typedef struct GogEndpoint {
    char name[32];
    char url[1024], url_format[1024];
    char keys[GOG_PARAMS][32];
    char values[GOG_PARAMS][768];
    int params;
    int priority, fallback;
    unsigned gens;            /* bit 1: generation 1, bit 2: generation 2 */
    uint64_t expires_at;
} GogEndpoint;
/* The endpoints of an "urls" array that serve generation gen, in the order to try them. */
int gog_endpoints(const Pc5Json *json, uint32_t array, int gen, GogEndpoint *out, int max);
/* An endpoint's address with append added to its path. 0, or -1. */
int gog_fill_url(const GogEndpoint *e, const char *append, char *out, size_t size);

/* ---- the plan: what a game's download is ---- */
typedef struct GogUnit {
    char compressed_md5[33], md5[33];   /* a chunk's (generation 2); "" for a range */
    uint64_t compressed_size, size;     /* a range: its length twice */
    uint64_t offset;                    /* a range: where it starts in main.bin */
} GogUnit;

typedef struct GogFile {
    char *path;               /* in the game's folder, with '/' */
    char source[32];          /* the product whose store holds it ("1207658695"), or "dep" */
    uint64_t size;
    char md5[33];             /* the whole file's, or "" */
    uint32_t first_unit, units;
    int directory;
    int range;                /* its units are ranges of main.bin (generation 1) */
} GogFile;

typedef struct GogPlan {
    int generation;
    char build_id[24], meta_id[40], language[24], timestamp[24];
    uint64_t product;
    char products[512];       /* the products installed, "1207658695,1207659000" */
    GogFile *files;
    uint32_t file_count, file_cap;
    GogUnit *units;
    uint32_t unit_count, unit_cap;
    uint64_t total_size, total_download;
    /* where the files are fetched from */
    GogEndpoint repo_endpoints[GOG_ENDPOINTS];   /* generation 1: the repository's, to make the main.bin's base */
    int repo_endpoint_count;
} GogPlan;

void gog_plan_free(GogPlan *plan);
int gog_plan_save(const GogPlan *plan, const char *path);
int gog_plan_load(GogPlan *plan, const char *path);
/* Works out the newest build of product (with the owned DLC in owned, language a Steam-style
 * name) as a plan; its manifests kept in work (a folder). The meta's products are in plan. */
int gog_plan_make(GogPlan *plan, uint64_t product, const uint64_t *owned, int owned_count, const char *language,
                  const char *work, volatile int *cancel, char *error, size_t size, int *signed_out);
/* The newest build's id and generation on the default branch: 0, 1 when there is none, -1 with why. */
int gog_newest_build(uint64_t product, char *build_id, size_t build_size, int *generation, char *error, size_t size);

/* ---- fetching a plan's files (pc5_gog_fetch.c) ---- */
typedef struct GogProgress {
    pthread_mutex_t *lock;
    uint64_t *done;
    uint32_t *files_done;
    volatile int *cancel;
} GogProgress;
/* Downloads the files of plan marked in todo (NULL: all) into dir, its progress kept in journal (a
 * file: what is done survives a cut). 0, or -1 with why. */
int gog_fetch(const GogPlan *plan, const uint8_t *todo, const char *dir, const char *journal, const GogProgress *progress,
              char *error, size_t size, int *signed_out);

#endif
