/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the player's Steam games. Signing in to Steam (a QR code the Steam app scans, or the account's
 * name and password with Steam Guard's code), the games the account owns, and a game's depots
 * downloaded from Steam's content servers as the Steam client downloads them (each chunk decrypted,
 * decompressed and checked), into PC5's INSTALL folder, from where PC5 installs it as any other game;
 * later, a newer build's changed files over the installed game. After Playden
 * (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, its src/steam), written again in C.
 * Copy protection is never touched: no SteamStub unpacking, no stand-in steam.dll.
 *
 * What is kept (root/pc5/steam, readable by PC5 only): the sign-in (Steam's refresh token, the
 * account's name and SteamID), a random seed for the device's identity, and the library. A game's
 * download keeps its plan and progress in its folder (.pc5-steam/), so a download cut short goes on
 * where it was; its record (.pc5-steam/record.txt) stays with the game. Nothing secret is logged. */
#ifndef PC5_STEAM_STORE_H
#define PC5_STEAM_STORE_H
#include "pc5.h"

/* The network: pc5_net.h's on the console, the tests' own. */
typedef struct Pc5SteamNet {
    void *context;
    int (*get)(void *context, const char *url, Pc5Buf *out, size_t max, int *status);
    int (*request)(void *context, const char *method, const char *url, const char *content_type, const void *body,
                   size_t body_size, Pc5Buf *out, size_t max, int *status, const char *header_name, char *header_out,
                   size_t header_size);
    int (*download)(void *context, const char *url, const Pc5Sink *sink, int *status);
    void *(*ws_open)(const char *url, char *error, size_t size);
    int (*ws_send)(void *ws, const void *data, size_t size);
    int (*ws_recv)(void *ws, Pc5Buf *out, size_t max, int timeout_ms);
    void (*ws_close)(void *ws);
    /* Random bytes from the system: 0 or -1. */
    int (*random)(void *data, size_t size);
    /* A line for the session log (it keeps nothing printed to stderr); NULL: stderr. */
    void (*log)(const char *line);
} Pc5SteamNet;

void pc5_steam_store_init(const char *root, const Pc5SteamNet *net);

/* ---- signing in ------------------------------------------------------------------------ */

typedef enum Pc5SteamSigninState {
    PC5_STEAM_SIGNIN_WORKING,     /* asking Steam */
    PC5_STEAM_SIGNIN_QR,          /* qr_url to show: the Steam app scans it */
    PC5_STEAM_SIGNIN_CODE,        /* Steam Guard's code to type (guard_email: sent to an e-mail address) */
    PC5_STEAM_SIGNIN_APPROVE,     /* approve it in the Steam app (a code may be typed meanwhile) */
    PC5_STEAM_SIGNIN_DONE,
    PC5_STEAM_SIGNIN_FAILED,
} Pc5SteamSigninState;

typedef struct Pc5SteamSigninStatus {
    Pc5SteamSigninState state;
    char qr_url[512];
    int guard_email, code_allowed, wrong_code;
    char email_domain[128];
    char name[PC5_NAME];          /* the account, once signed in */
    char error[PC5_ERROR];
} Pc5SteamSigninStatus;

typedef struct Pc5SteamSignin Pc5SteamSignin;
/* A sign-in with a QR code, on a thread of its own. NULL with why in error. */
Pc5SteamSignin *pc5_steam_signin_qr(char *error, size_t size);
/* A sign-in with the account's name and password (wiped once used), on a thread of its own. */
Pc5SteamSignin *pc5_steam_signin_password(const char *account, char *password, char *error, size_t size);
void pc5_steam_signin_status(Pc5SteamSignin *signin, Pc5SteamSigninStatus *status);
/* Steam Guard's code, as the player typed it. */
void pc5_steam_signin_code(Pc5SteamSignin *signin, const char *code);
/* Stops it (when still working) and frees it. */
void pc5_steam_signin_end(Pc5SteamSignin *signin);
int pc5_steam_signed_in(char *name, size_t size);
void pc5_steam_sign_out(void);

/* ---- the library ------------------------------------------------------------------------- */

typedef struct Pc5SteamGame {
    uint32_t appid;
    char name[PC5_NAME];
    int installed;
    char installed_id[PC5_ID];
} Pc5SteamGame;

typedef struct Pc5SteamLibrary {
    Pc5SteamGame *games;          /* by name */
    int count;
} Pc5SteamLibrary;

/* The account's games from Steam (its owned games, with their names). 0, or -1 with why in error
 * (*signed_out 1: Steam ended the sign-in). */
int pc5_steam_library_load(Pc5SteamLibrary *library, char *error, size_t size, int *signed_out);
/* The library as kept from the last time, without the network. */
int pc5_steam_library_cached(Pc5SteamLibrary *library);
void pc5_steam_library_free(Pc5SteamLibrary *library);
void pc5_steam_mark_installed(Pc5SteamLibrary *library, const char *root);

/* ---- a download -------------------------------------------------------------------------- */

typedef enum Pc5SteamPhase {
    PC5_STEAM_PLANNING, PC5_STEAM_DOWNLOADING, PC5_STEAM_APPLYING, PC5_STEAM_DONE, PC5_STEAM_FAILED, PC5_STEAM_CANCELLED,
} Pc5SteamPhase;

typedef struct Pc5SteamStatus {
    Pc5SteamPhase phase;
    uint64_t done, total, game_size;
    uint32_t files_done, files;
    int signed_out;
    char error[PC5_ERROR];
    char folder[PC5_PATH];
    char title[PC5_NAME];
} Pc5SteamStatus;

typedef struct Pc5SteamJob Pc5SteamJob;
/* Downloads app appid (owned by the account), with the DLC it owns, in language (a Steam language,
 * "english", "german"...; NULL: English), into install_dir/<its install folder>, on a thread. A
 * download of the same game cut short goes on where it was. */
Pc5SteamJob *pc5_steam_install_begin(uint32_t appid, const char *name, const char *install_dir, const char *language,
                                     char *error, size_t size);
/* A newer build of an installed game (game_dir, with its record): the changed files staged beside
 * it, checked, then moved over the game's. */
Pc5SteamJob *pc5_steam_update_begin(const char *game_dir, char *error, size_t size);
void pc5_steam_status(Pc5SteamJob *job, Pc5SteamStatus *status);
void pc5_steam_cancel(Pc5SteamJob *job);
void pc5_steam_end(Pc5SteamJob *job);
/* 1 a newer build (its manifests differ from the record's), 0 not, -1 with why. */
int pc5_steam_update_available(const char *game_dir, char *error, size_t size);

/* ---- an installed game ------------------------------------------------------------------- */

/* The Steam app of the game in game_dir (its record), or 0. */
uint32_t pc5_steam_installed_app(const char *game_dir);
/* The program Steam starts it with (the app's first eligible launch option): its path in the
 * game's folder ('/'), its arguments and working folder. 0, or -1 without a record. */
int pc5_steam_launch_option(const char *game_dir, char *path, size_t path_size, char *arguments, size_t arguments_size,
                            char *working, size_t working_size);

/* ---- for the tests ----------------------------------------------------------------------- */

/* Steam's chunk and file-name encryption undone: AES-256-ECB for the IV, then CBC, PKCS#7 padding.
 * The plain bytes' count, or -1. */
long pc5_steam_symmetric_decrypt(const uint8_t key[32], const uint8_t *in, size_t size, uint8_t *out);
/* A decrypted depot chunk (VZa LZMA, VSZa zstd or a zip) into out, exactly expected bytes: 0 or -1. */
int pc5_steam_chunk_decode(const uint8_t *in, size_t size, uint8_t *out, size_t expected);
/* Steam's chunk checksum: Adler-32 with both halves starting at 0. */
uint32_t pc5_steam_adler0(const void *data, size_t size);

#endif
