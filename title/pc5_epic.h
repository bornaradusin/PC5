/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the player's Epic Games Store library. Signing in (on a phone: Epic's login uses a browser
 * with CAPTCHA), listing owned Windows games, and downloading a game's files from Epic's CDN
 * (binary or JSON manifest + zlib-compressed chunks verified with SHA-1) into PC5's INSTALL
 * folder, from where PC5 installs it as any other game.
 *
 * What is kept (root/pc5/epic): the account (session.txt: Epic's refresh token, account_id and
 * display name, readable by PC5 only), and cached catalog titles/covers (items/<id>.txt). A
 * download keeps its progress in its folder (.pc5-epic/), so a download cut short resumes; its
 * record (.pc5-epic/record.txt) stays with the game once installed. Nothing secret is logged. */
#ifndef PC5_EPIC_H
#define PC5_EPIC_H
#include "pc5.h"

typedef struct Pc5EpicHttp {
    void *context;
    int (*get)(void *context, const char *url, const char *authorization, Pc5Buf *out, size_t max, int *status);
    int (*post)(void *context, const char *url, const char *authorization, const char *content_type, const void *body,
                size_t body_size, Pc5Buf *out, size_t max, int *status);
    int (*download)(void *context, const char *url, const char *authorization, const char *headers, const Pc5Sink *sink,
                    int *status);
} Pc5EpicHttp;

void pc5_epic_init(const char *root, const Pc5EpicHttp *http);

/* ---- signing in -------------------------------------------------------------------------- */

#define PC5_EPIC_LOGIN_URL "https://www.epicgames.com/id/login?redirectUrl=" \
    "https%3A%2F%2Fwww.epicgames.com%2Fid%2Fapi%2Fredirect%3FclientId%3D34a02cf8f4414e29b15921876da36f9a%26responseType%3Dcode"

/* Extracts Epic's authorizationCode from pasted JSON ({"authorizationCode":"..."}), a redirect
 * URL (?code=...), or a raw 32-char hex code. 0, or -1 when invalid. */
int pc5_epic_code_from_paste(const char *paste, char *code, size_t size);
int pc5_epic_sign_in(const char *code, char *error, size_t size);
int pc5_epic_signed_in(char *name, size_t size);
void pc5_epic_sign_out(void);
int pc5_epic_bearer(char *out, size_t size, int *signed_out, char *error, size_t error_size);

/* ---- the library ------------------------------------------------------------------------- */

typedef struct Pc5EpicGame {
    char app_name[128];
    char ns[64];
    char catalog_item_id[64];
    char build_version[128];
    char title[PC5_NAME];
    char cover[PC5_PATH];
    int installed;
    char installed_id[PC5_ID];
} Pc5EpicGame;

typedef struct Pc5EpicLibrary {
    Pc5EpicGame *games;
    int count;
} Pc5EpicLibrary;

int pc5_epic_library_load(Pc5EpicLibrary *library, int fresh, void (*progress)(void *, int, int), void *context,
                          char *error, size_t size);
int pc5_epic_library_cached(Pc5EpicLibrary *library);
void pc5_epic_library_free(Pc5EpicLibrary *library);
void pc5_epic_mark_installed(Pc5EpicLibrary *library, const char *root);

/* ---- a download -------------------------------------------------------------------------- */

typedef enum Pc5EpicPhase {
    PC5_EPIC_PLANNING,
    PC5_EPIC_DOWNLOADING,
    PC5_EPIC_CHECKING,
    PC5_EPIC_DONE,
    PC5_EPIC_FAILED,
    PC5_EPIC_CANCELLED,
} Pc5EpicPhase;

typedef struct Pc5EpicJob Pc5EpicJob;

typedef struct Pc5EpicStatus {
    Pc5EpicPhase phase;
    uint64_t done, total;
    uint64_t game_size;
    uint32_t files_done, files;
    int signed_out;
    char error[PC5_ERROR];
    char folder[PC5_PATH];
    char title[PC5_NAME];
} Pc5EpicStatus;

Pc5EpicJob *pc5_epic_install_begin(const Pc5EpicGame *game, const char *install_dir, char *error, size_t size);
void pc5_epic_status(Pc5EpicJob *job, Pc5EpicStatus *status);
void pc5_epic_cancel(Pc5EpicJob *job);
void pc5_epic_end(Pc5EpicJob *job);

/* ---- manifest & chunk helpers (also tested directly) ------------------------------------- */

typedef struct Pc5EpicChunk {
    uint32_t guid[4];         /* 4 x uint32 LE as stored in binary manifest */
    uint64_t hash;            /* rolling hash (used in CDN chunk filename) */
    uint8_t sha1[20];
    uint8_t group;
    uint32_t window_size;     /* uncompressed size */
    uint64_t file_size;       /* compressed .chunk file size */
} Pc5EpicChunk;

typedef struct Pc5EpicChunkPart {
    uint32_t chunk_index;     /* index into Pc5EpicManifest.chunks */
    uint32_t offset;          /* offset inside uncompressed chunk */
    uint32_t size;            /* slice bytes to copy into file */
} Pc5EpicChunkPart;

typedef struct Pc5EpicFile {
    char path[PC5_PATH];
    uint8_t sha1[20];
    uint64_t size;
    uint32_t first_part;
    uint32_t part_count;
} Pc5EpicFile;

typedef struct Pc5EpicManifest {
    uint32_t version;
    char app_name[128];
    char build_version[128];
    char launch_exe[PC5_PATH];
    Pc5EpicChunk *chunks;
    uint32_t chunk_count;
    Pc5EpicFile *files;
    uint32_t file_count;
    Pc5EpicChunkPart *parts;
    uint32_t part_count;
    uint64_t total_download;
    uint64_t total_install;
} Pc5EpicManifest;

int pc5_epic_manifest_parse(const uint8_t *data, size_t size, Pc5EpicManifest *out, char *error, size_t error_size);
void pc5_epic_manifest_free(Pc5EpicManifest *m);
/* Decodes an Epic .chunk binary (magic 0xB1FE3AA2, stored or zlib-compressed) into out.
 * Its zlib stream's Adler-32, and the data's SHA-1 when the chunk's header carries one, are checked.
 * Returns uncompressed byte count, or -1 on error. */
long pc5_epic_chunk_decode(const uint8_t *in, size_t size, uint8_t *out, size_t out_size);
/* Formats a chunk's CDN relative path: "ChunksV4/GG/HHHHHHHHHHHHHHHH_GGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGG.chunk". */
int pc5_epic_chunk_path(const Pc5EpicManifest *m, const Pc5EpicChunk *c, char *out, size_t size);
void pc5_epic_sha1(const void *data, size_t size, uint8_t out[20]);

/* Internal accessors shared with pc5_epic_job.c */
const Pc5EpicHttp *pc5_epic_http(void);
const char *pc5_epic_root(void);
/* The first wait before an Epic chunk is asked for again, in ms (tests shorten it). */
extern int pc5_epic_retry_ms;
/* Chunks fetched at once (8 at most). */
extern int pc5_epic_fetchers;

#endif
