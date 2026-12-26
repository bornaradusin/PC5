/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the pieces the Steam store code shares (pc5_steam_*.c), private to them. After Playden's
 * src/steam (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden
 * contributors), written again in C for PC5. */
#ifndef PC5_STEAM_BASE_H
#define PC5_STEAM_BASE_H
#include "pc5_steam_store.h"
#include "pc5_json.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- shared state (pc5_steam_wire.c) ---- */
extern char steam_root[PC5_PATH];
extern Pc5SteamNet steam_net;
void steam_say(const char *format, ...) __attribute__((format(printf, 1, 2)));
int steam_sleep_ms(int ms, volatile int *cancel);

/* ---- protobuf ---- */
int pb_varint(Pc5Buf *b, uint32_t field, uint64_t value);
int pb_int32(Pc5Buf *b, uint32_t field, int32_t value);        /* sign-extended to 64 bits */
int pb_fixed32(Pc5Buf *b, uint32_t field, uint32_t value);
int pb_fixed64(Pc5Buf *b, uint32_t field, uint64_t value);
int pb_bytes(Pc5Buf *b, uint32_t field, const void *data, size_t size);
int pb_string(Pc5Buf *b, uint32_t field, const char *text);
typedef struct PbField {
    uint32_t field;
    int wire;                 /* 0 varint, 1 fixed64, 2 bytes, 5 fixed32 */
    uint64_t value;           /* varint and fixed ones */
    const uint8_t *data;      /* bytes */
    size_t size;
} PbField;
typedef struct PbReader {
    const uint8_t *p, *end;
} PbReader;
void pb_reader(PbReader *r, const void *data, size_t size);
/* 1 a field, 0 the end, -1 a message that can't be read. */
int pb_next(PbReader *r, PbField *f);

/* ---- small things ---- */
int steam_base64(const uint8_t *in, size_t size, char *out, size_t out_size);
/* Standard base64 (whitespace skipped) into out: its size, or -1. */
long steam_unbase64(const char *in, size_t size, uint8_t *out, size_t out_size);
/* base64url without padding (JWTs) into out: its size, or -1. */
long steam_unbase64url(const char *in, size_t size, uint8_t *out, size_t out_size);
void steam_hex(const uint8_t *bytes, size_t n, char *out);
int steam_unhex(const char *hex, uint8_t *out, size_t out_size);
void steam_sha1(const void *data, size_t size, uint8_t digest[20]);
/* A gzip stream (RFC 1952, its CRC-32 and size checked) inflated into out (at most cap bytes). */
int steam_gunzip(const uint8_t *in, size_t size, size_t cap, Pc5Buf *out);
/* The first entry of a zip (its central directory's), stored or deflated, into out (at most cap). */
int steam_unzip_first(const uint8_t *in, size_t size, size_t cap, Pc5Buf *out);
long pc5_lzma_raw(const uint8_t props[5], const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size);
long pc5_zstd_decompress(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size);
long pc5_inflate(const uint8_t *in, size_t size, const uint8_t *dictionary, size_t dictionary_size, uint8_t *out,
                 size_t out_size);
uint32_t pc5_crc32(const void *data, size_t size);
/* Written whole: a temporary file, then renamed over path (folders made). */
int steam_write_whole(const char *path, const void *data, size_t size);
int steam_parent_dirs(const char *path);

/* ---- binary KeyValues: the ids in a package's appids or depotids ---- */
/* Each value under root/<section> (ints), into ids (at most max): how many, or -1 (unreadable). */
int bkv_ids(const uint8_t *data, size_t size, const char *section, uint32_t *ids, int max);

/* ---- text VDF (appinfo) ---- */
typedef struct VdfNode {
    char *key;
    char *value;              /* NULL for a section */
    int first_child, next;    /* indexes, -1 for none */
} VdfNode;
typedef struct Vdf {
    VdfNode *nodes;
    int count, cap;
    char *text;               /* owned copy, the nodes point into it */
} Vdf;
int vdf_parse(Vdf *vdf, const char *text, size_t size);
void vdf_free(Vdf *vdf);
/* The node at "a/b/c" under node (any case for each name), or -1. */
int vdf_find(const Vdf *vdf, int node, const char *path);
/* Its value ("" for none or a section). */
const char *vdf_value(const Vdf *vdf, int node, const char *path);

/* ---- crypto (pc5_steam_crypto.c, mbedTLS) ---- */
/* RSA PKCS#1 v1.5 encryption of text with the key (modulus and exponent in hex), base64 into out. */
int steam_rsa_encrypt(const char *modulus_hex, const char *exponent_hex, const char *text, char *out, size_t out_size);
int steam_random(void *data, size_t size);

/* ---- the CM connection (pc5_steam_cm.c) ---- */
enum {
    EMSG_MULTI = 1, EMSG_SERVICE_RESPONSE = 147, EMSG_SERVICE_CALL = 151,
    EMSG_HEARTBEAT = 703, EMSG_CLIENT_GAMES_PLAYED = 742, EMSG_LOGON_RESPONSE = 751,
    EMSG_LOGGED_OFF = 757, EMSG_CLIENT_GAME_CONNECT_TOKENS = 779, EMSG_LICENSE_LIST = 780,
    EMSG_CLIENT_GET_APP_OWNERSHIP_TICKET = 857, EMSG_CLIENT_GET_APP_OWNERSHIP_TICKET_RESPONSE = 858,
    EMSG_CLIENT_TICKET_AUTH_COMPLETE = 5429, EMSG_CLIENT_AUTH_LIST = 5432,
    EMSG_DEPOT_KEY = 5438, EMSG_DEPOT_KEY_RESPONSE = 5439,
    EMSG_LOGON = 5514, EMSG_CLIENT_ENCRYPTED_APP_TICKET = 5526, EMSG_CLIENT_ENCRYPTED_APP_TICKET_RESPONSE = 5527,
    EMSG_CLIENT_AUTH_LIST_ACK = 5575,
    EMSG_PICS_INFO = 8903, EMSG_PICS_INFO_RESPONSE = 8904, EMSG_PICS_TOKENS = 8905,
    EMSG_PICS_TOKENS_RESPONSE = 8906, EMSG_HELLO = 9805,
};
typedef struct SteamLicense {
    uint32_t package;
    uint64_t token;
    int borrowed;
    uint32_t change;              /* the package's change number: 0 when Steam gave none */
} SteamLicense;
typedef struct Cm Cm;
/* Connected to one of Steam's CMs (the directory's first four, in turn) and said hello. */
Cm *cm_open(volatile int *cancel, char *error, size_t size);
/* Logged on with the refresh token: 0, 1 Steam refused it (signed out), -1 with why. */
int cm_logon(Cm *cm, const char *account, const char *refresh, char *error, size_t size);
/* A job: request of emsg (with target for a service method), each answer's body to on_answer (an
 * answer to it in parts: until on_answer returns 1); *eresult the header's. 0, or -1. */
int cm_job(Cm *cm, int emsg, const char *target, const Pc5Buf *body, int (*on_answer)(void *, const uint8_t *, size_t),
           void *context, int *eresult, int timeout_ms);
/* Send a fire-and-forget protobuf CM message (no job id). 0, or -1. */
int cm_send_msg(Cm *cm, int emsg, const Pc5Buf *body);
/* Pump incoming CM messages and heartbeats for up to wait_ms. 0, or -1 on disconnect. */
int cm_pump(Cm *cm, int wait_ms);
/* The licenses Steam pushed after the logon. */
const SteamLicense *cm_licenses(Cm *cm, int *count);
uint64_t cm_steamid(Cm *cm);
uint32_t cm_public_ip(Cm *cm);
uint64_t cm_connect_ms(Cm *cm);
int cm_logged_on(Cm *cm);
int cm_gc_token_count(Cm *cm);
int cm_take_gc_token(Cm *cm, uint8_t *out, size_t max_len, size_t *out_len);
void cm_close(Cm *cm);

/* ---- the account (pc5_steam_auth.c) ---- */
/* The saved sign-in: 0 (account, refresh), -1 none. */
int steam_session(char *account, size_t account_size, char *refresh, size_t refresh_size, uint64_t *steamid);
/* A CM session logged on with the saved sign-in. NULL with why (*signed_out: sign in again). */
Cm *steam_connect(volatile int *cancel, char *error, size_t size, int *signed_out);
/* A fresh access token for the Web API, through the CM. 0 or -1. */
int steam_access_token(Cm *cm, char *out, size_t size, char *error, size_t error_size);
/* The device's identity: its login id and machine id (binary KeyValues). */
uint32_t steam_login_id(void);
int steam_machine_id(Pc5Buf *out);

/* ---- apps (pc5_steam_app.c) ---- */
enum { STEAM_DEPOTS = 192, STEAM_LAUNCHES = 16 };
typedef struct SteamDepot {
    uint32_t id, app;         /* the app whose appinfo lists it (a DLC's own) */
    uint64_t gid;
    uint64_t size;
} SteamDepot;
typedef struct SteamLaunch {
    char executable[PC5_PATH], arguments[512], working[PC5_PATH];
} SteamLaunch;
typedef struct SteamApp {
    uint32_t appid;
    char name[PC5_NAME], installdir[PC5_NAME];
    char language[24];
    SteamDepot depots[STEAM_DEPOTS];
    int depot_count;
    SteamLaunch launches[STEAM_LAUNCHES];
    int launch_count;
} SteamApp;
/* The app's appinfo through PICS (text VDF): 0 into out, -1. */
int steam_appinfo(Cm *cm, uint32_t appid, Pc5Buf *out, char *error, size_t size);
/* The apps of the account's own licenses, as Steam's library shows them: free games added to it too
 * (CS2, Unturned), which the Web API's owned games leave out until played; Steam's free sub
 * (package 0) and a family member's licenses left out. 0 with *apps (freed by the caller), or -1. */
int steam_licensed_apps(Cm *cm, uint32_t **apps, int *count, char *error, size_t size);
/* What to install: the app's depots (and its owned DLC's), by license, language, OS. */
int steam_app_plan(Cm *cm, uint32_t appid, const char *language, SteamApp *app, char *error, size_t size);

/* ---- depots (pc5_steam_depot.c) ---- */
typedef struct SteamChunk {
    uint8_t sha[20];
    uint32_t crc;
    uint64_t offset;
    uint32_t original, compressed;
} SteamChunk;
typedef struct SteamFile {
    char *path;
    uint64_t size;
    uint8_t sha[20];
    int directory;
    uint32_t depot;
    uint32_t first_chunk, chunks;
} SteamFile;
typedef struct SteamManifest {
    SteamFile *files;
    uint32_t file_count, file_cap;
    SteamChunk *chunks;
    uint32_t chunk_count, chunk_cap;
} SteamManifest;
typedef struct SteamServer {
    char host[256];
} SteamServer;
enum { STEAM_SERVERS = 16 };
int steam_servers(SteamServer *servers, int max, char *error, size_t size);
/* The depot's key (32 bytes), and the manifest's request code. */
int steam_depot_key(Cm *cm, uint32_t app, uint32_t depot, uint8_t key[32], char *error, size_t size);
int steam_manifest_code(Cm *cm, uint32_t app, uint32_t depot, uint64_t gid, uint64_t *code, char *error, size_t size);
/* The manifest of depot added to m (its files in it, names decrypted with key); as it came from the
 * server it is written to keep (NULL: not kept). */
int steam_manifest_add(SteamManifest *m, const SteamServer *servers, int server_count, uint32_t depot, uint64_t gid,
                       uint64_t code, const uint8_t key[32], const char *keep, volatile int *cancel, char *error,
                       size_t size);
/* The same from a file kept so: 0, or -1 when it can't be read or isn't that manifest. */
int steam_manifest_load(SteamManifest *m, const char *path, uint32_t depot, uint64_t gid, const uint8_t key[32]);
void steam_manifest_free(SteamManifest *m);
/* Time spent on chunks, in milliseconds, summed over all that run side by side. */
typedef struct SteamTimes {
    uint64_t network, unpack, write;
} SteamTimes;
uint64_t steam_now_ms(void);
/* The first wait between a chunk's tries, in milliseconds, doubled up to three times (tests
 * shorten it). */
extern int steam_retry_ms;
/* How many tries one chunk gets, each of the next server (three of the only one, when there is one). */
enum { STEAM_CHUNK_TRIES = 6 };
/* One chunk fetched, decrypted, decoded and checked, into out (chunk->original bytes), asked of
 * servers[*server] first, then of those after it; *server comes back as the one that served it.
 * times (NULL: not kept) gains what it took. */
int steam_chunk_fetch(const SteamServer *servers, int server_count, int *server, uint32_t depot, const SteamChunk *chunk,
                      const uint8_t key[32], uint8_t *out, volatile int *cancel, SteamTimes *times, char *error,
                      size_t size);

#endif
