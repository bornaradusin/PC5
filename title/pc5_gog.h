/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: the player's GOG games. Signing in (on a phone: GOG's login needs a browser), the games
 * they own, and a game's files downloaded from GOG's servers as GOG Galaxy downloads them, into
 * PC5's INSTALL folder, from where PC5 installs it as any other game; later, a newer build's
 * changed files over the installed game, and its install script's registry and INI values
 * before each start. As Playden does it (https://github.com/leolobato/playden-ps5, GPL 3.0 or
 * later, its src/gog), written again in C for PC5.
 *
 * What is kept (root/pc5/gog): the account (session.txt: GOG's refresh token, the user's id and
 * name, only readable by PC5), and what GOG said about each game (products/<id>.txt). A game's
 * download keeps its plan and progress in its folder (.pc5-gog/), so a download cut short goes
 * on where it was; its record (.pc5-gog/record.txt: the build, its products and language) stays
 * with the game once installed. Nothing secret is logged. */
#ifndef PC5_GOG_H
#define PC5_GOG_H
#include "pc5.h"

/* The network, as pc5_net.h gives it (the tests give their own). */
typedef struct Pc5GogHttp {
    void *context;
    /* GET url into out (at most max bytes), with "Authorization: <authorization>" when it isn't
     * NULL; *status the HTTP status. 0 when an answer came, -1 when none did. */
    int (*get)(void *context, const char *url, const char *authorization, Pc5Buf *out, size_t max, int *status);
    /* GET url, its body handed to sink as it comes (200, or 206 with headers), with headers
     * (NULL or whole "Name: value\r\n" lines). 0 when an answer came, -1 when none did. */
    int (*download)(void *context, const char *url, const char *headers, const Pc5Sink *sink, int *status);
} Pc5GogHttp;

/* Where PC5 keeps it all (root: /data/prospero-win), and the network. Once, before the rest. */
void pc5_gog_init(const char *root, const Pc5GogHttp *http);

/* ---- signing in -------------------------------------------------------------------------- */

/* GOG's login page, opened on the phone. After signing in GOG shows a page whose address
 * starts with https://embed.gog.com/on_login_success: the player copies it into PC5's page. */
#define PC5_GOG_LOGIN_URL "https://auth.gog.com/auth?client_id=46899977096215655&redirect_uri=" \
    "https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient&response_type=code&layout=galaxy"
/* The code in what the player pasted: that address, or the code alone. 0, or -1 when it is
 * neither (another address, no code). */
int pc5_gog_code_from_paste(const char *paste, char *code, size_t size);
/* Signs in with a code: tokens from GOG, then the player's name, kept for the next start. 0, or
 * -1 with why in error. */
int pc5_gog_sign_in(const char *code, char *error, size_t size);
/* 1 signed in (name: the player's GOG name), 0 not. */
int pc5_gog_signed_in(char *name, size_t size);
/* Forgets the account (the games' downloads and installs stay). */
void pc5_gog_sign_out(void);
/* A token for GOG's API ("Bearer ..."), refreshed when it is near its end. 0, -1 with why in
 * error (*signed_out 1 when GOG no longer knows the sign-in: the player signs in again). */
int pc5_gog_bearer(char *out, size_t size, int *signed_out, char *error, size_t error_size);

/* ---- the library ------------------------------------------------------------------------- */

enum { PC5_GOG_DLCS = 64 };

typedef struct Pc5GogGame {
    uint64_t id;
    char title[PC5_NAME];
    char cover[PC5_PATH];     /* its cover's address on GOG's image server, or "" */
    int installed;            /* set by pc5_gog_mark_installed */
    char installed_id[PC5_ID];
} Pc5GogGame;

typedef struct Pc5GogLibrary {
    Pc5GogGame *games;        /* Windows games (no DLC, nothing hidden), by title */
    int count;
    uint64_t *owned;          /* every product the account owns, DLC too */
    int owned_count;
} Pc5GogLibrary;

/* The account's games: what it owns from GOG, each game's title and cover from GOG's games
 * database (asked once, then kept; fresh: asked again). progress (may be NULL) gets the
 * products done and their number while it works. 0, or -1 with why in error. */
int pc5_gog_library_load(Pc5GogLibrary *library, int fresh, void (*progress)(void *, int, int), void *context,
                         char *error, size_t size);
/* The library as kept from the last time, without the network (none kept: empty). */
int pc5_gog_library_cached(Pc5GogLibrary *library);
void pc5_gog_library_free(Pc5GogLibrary *library);
/* 1 when the account owns product id. */
int pc5_gog_owns(const Pc5GogLibrary *library, uint64_t id);
/* Marks the games installed in PC5 (their folder's .pc5-gog/record.txt). */
void pc5_gog_mark_installed(Pc5GogLibrary *library, const char *root);

/* ---- a download ------------------------------------------------------------------------- */

typedef enum Pc5GogPhase {
    PC5_GOG_PLANNING,         /* the build, its manifests: what to download */
    PC5_GOG_DOWNLOADING,
    PC5_GOG_CHECKING,         /* each file read back against GOG's MD5 */
    PC5_GOG_APPLYING,         /* an update: the new files moved over the game's */
    PC5_GOG_DONE,
    PC5_GOG_FAILED,
    PC5_GOG_CANCELLED,
} Pc5GogPhase;

typedef struct Pc5GogJob Pc5GogJob;

typedef struct Pc5GogStatus {
    Pc5GogPhase phase;
    uint64_t done, total;     /* bytes downloaded (compressed), and to download */
    uint64_t game_size;       /* the game's size once installed */
    uint32_t files_done, files;
    int signed_out;           /* failed because GOG ended the sign-in */
    char error[PC5_ERROR];
    char folder[PC5_PATH];    /* where the game's files are (an install: in the INSTALL folder) */
    char title[PC5_NAME];
} Pc5GogStatus;

/* Downloads game id (the account must own it), with the DLC the account owns, in language (a
 * Steam-style name, "english", "german"...; NULL: English) into install_dir/<its title>, on a
 * thread of its own. A download of the same game cut short goes on where it was. NULL with why
 * in error when it can't begin. */
Pc5GogJob *pc5_gog_install_begin(const Pc5GogLibrary *library, uint64_t id, const char *title, const char *install_dir,
                                 const char *language, char *error, size_t size);
/* A newer build of an installed game (game_dir: its folder on the console, with its record):
 * the files that changed downloaded beside it (game_dir/.pc5-gog/update), checked, then moved
 * over the game's; files only the old build had are left. NULL with why in error when it can't
 * begin. */
Pc5GogJob *pc5_gog_update_begin(const Pc5GogLibrary *library, const char *game_dir, char *error, size_t size);
void pc5_gog_status(Pc5GogJob *job, Pc5GogStatus *status);
void pc5_gog_cancel(Pc5GogJob *job);
/* Waits for its thread and frees it (cancelled first when it is still working). */
void pc5_gog_end(Pc5GogJob *job);

/* Whether an installed game has a newer build (or new DLC the account owns): 1 newer, 0 not,
 * -1 with why in error (offline, no record). */
int pc5_gog_update_available(const Pc5GogLibrary *library, const char *game_dir, char *error, size_t size);

/* ---- an installed game ------------------------------------------------------------------- */

/* The GOG product of the game in game_dir (its record), or 0. */
uint64_t pc5_gog_installed_product(const char *game_dir);
/* Before a GOG game starts: its install scripts' registry values (into the prefix's
 * system.reg/user.reg) and INI values, with the game's folder as Windows sees it (windows_dir,
 * "C:\Games\<folder>"); the first time also their support files copied into place. The number of
 * changes, or -1 (what could be done is). */
int pc5_gog_before_play(const char *root, const char *prefix, const char *game_dir, const char *windows_dir);
/* Before any game from GOG starts, however it was put on the console: GOG's install key for each
 * goggame-<id> file in its folder or one folder down, HKLM\Software\GOG.com\Games\<id> in both
 * views, with its folder as Windows sees it (path, workingDir) and its id and name (gameID,
 * gameName), as GOG's installer writes it. A launcher that finds its game there (Telltale's
 * episode menus, #994) then finds it. Once the game has a goggame file, also the key of each other
 * id its programs (.exe, there or one folder down) name as GOG.com\Games\<id>, with their folder:
 * a launcher shared between games reads another game's key. The number of values written, or -1. */
int pc5_gog_folder_registry(const char *root, const char *prefix, const char *game_dir, const char *windows_dir);
/* What the last pc5_gog_folder_registry found, for the game's log, in out: the game's own ids, the
 * ids its programs name and how many programs it read; empty for a game not from GOG. out. */
const char *pc5_gog_folder_registry_found(char *out, size_t size);

/* The program GOG starts the game with (goggame-<product>.info's primary task; a launcher's hidden
 * game task in its place): its path in the game's folder ('/'), its arguments and its working
 * folder ("" for the game's top). 0, or -1 when the game has no such note. */
int pc5_gog_primary_task(const char *game_dir, uint64_t product, char *path, size_t path_size, char *arguments,
                         size_t arguments_size, char *working, size_t working_size);

/* ---- for the tests ----------------------------------------------------------------------- */

/* MD5 of data, as 32 lower-case hex digits (out[33]). */
void pc5_gog_md5_hex(const void *data, size_t size, char out[33]);
/* A zlib stream (in) inflated into out (at most out_size bytes): its size, or -1 (not zlib, a bad
 * Adler-32, too big). */
long pc5_gog_zlib(const uint8_t *in, size_t size, uint8_t *out, size_t out_size);
/* A path GOG gives ("Data\\Main.pak"), as PC5 writes it ("Data/Main.pak"): 0, or -1 when it isn't
 * a plain relative path (.., a drive, a name Windows can't have). */
int pc5_gog_path(const char *raw, char *out, size_t size);
/* An INI file's key set (setIni's rules): text in, the new text in out. 1 changed, 0 already so. */
int pc5_gog_ini_set(const char *text, size_t length, const char *section, const char *key, const char *value,
                    Pc5Buf *out);

#endif
