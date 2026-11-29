/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a game's Inno Setup installer (a GOG offline installer, setup_<game>.exe with its -1.bin,
 * -2.bin... beside it, or any other made with Inno Setup 5.0 to 7.1), unpacked by PC5 itself, as
 * the console can't run a setup program: the files it would put in the game's folder
 * ({app}), in the player's language where it has one, each checked against the checksum the
 * installer carries. GOG Galaxy installers (whose files are stored in parts, each deflated) are
 * put back together. What the installer would put elsewhere (Windows' folders, {tmp}), its
 * registry values and the programs it would run are left out; password-protected installers are
 * not unpacked. As innoextract does it (https://constexpr.org/innoextract/, Daniel Scharrer,
 * zlib licence), written again in C for PC5; Inno Setup 6.4.2 and later as their own record
 * definitions lay them out (https://github.com/jrsoftware/issrc, Shared.Struct.pas). */
#ifndef PC5_INNO_H
#define PC5_INNO_H
#include "pc5.h"

/* Is path an Inno Setup installer with its setup data (not an uninstaller, unins000.exe)? Only
 * its loader is read: quick enough for every .exe a scan meets. */
int pc5_inno_is_setup(const char *path);

/* What an installer holds, read from its setup data. */
typedef struct Pc5InnoInfo {
    char name[PC5_NAME];       /* AppName, as setup shows it ("" when it names none) */
    char version[32];          /* the Inno Setup version that made it ("6.2.0", "5.5.7 (unicode)") */
    char language[32];         /* the language chosen of those it has ("" when it has none) */
    uint64_t bytes;            /* the files it would unpack, all together */
    uint32_t files;
    int gog;                   /* made by GOG (its publisher or addresses) */
} Pc5InnoInfo;

/* Reads the installer at path; language: the player's, as Steam names them ("english",
 * "german"...; NULL: English). 0, or -1 with why in error. */
int pc5_inno_read(const char *path, const char *language, Pc5InnoInfo *info, char *error, size_t size);

/* An unpack running (pc5_inno_unpack): what it has done so far, read from another thread. */
typedef struct Pc5InnoProgress {
    volatile uint64_t done;    /* bytes of the game's files written */
    volatile uint64_t total;
    volatile uint32_t files_done;
    volatile uint32_t files;
    volatile int cancel;       /* set by another thread: stop as soon as can be */
} Pc5InnoProgress;

/* Unpacks the installer at path into dest (made, and left as it is when this fails: the caller
 * deletes it). progress may be NULL. 0, 1 when cancelled, or -1 with why in error. */
int pc5_inno_unpack(const char *path, const char *language, const char *dest, Pc5InnoProgress *progress, char *error,
                    size_t size);

/* For the tests: the call instruction filters setup applies to programs before compressing them,
 * undone over data (size bytes, the whole of one file): 4108, 5200 or 5309. */
void pc5_inno_unfilter(int filter, uint8_t *data, size_t size);
/* For the tests: an Inno Setup language or Check expression ("english or german", "not
 * Is64BitInstallMode") for language, 64-bit mode on or off. */
int pc5_inno_match(const char *expression, const char *language, int mode64);

/* LZMA1 and LZMA2 decoded as a stream (pc5_lzma.c, the LZMA SDK's decoders): props, LZMA1's five
 * bytes or LZMA2's one; NULL when they are wrong or out of memory. pc5_lzma_stream_run decodes from
 * in (*in_size bytes, set to those used) into out (*out_size, set to those made): 0, 1 at the
 * stream's end, or -1 for data that isn't LZMA. */
typedef struct Pc5LzmaStream Pc5LzmaStream;
Pc5LzmaStream *pc5_lzma_stream_new(int lzma2, const uint8_t *props);
int pc5_lzma_stream_run(Pc5LzmaStream *s, const uint8_t *in, size_t *in_size, uint8_t *out, size_t *out_size);
void pc5_lzma_stream_free(Pc5LzmaStream *s);

#endif
