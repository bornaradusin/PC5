/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a game sent as one .zip (a game's folder packed on a PC, as one file copies far faster
 * than thousands), unpacked by PC5 into a game folder that is installed as any other (#1015).
 * Nothing runs from the zip: once every file is unpacked and checked, the zip is deleted.
 *
 * Stored and deflated files (what a PC's zip makers write, Store being quickest to unpack),
 * ZIP64 (zips over 4 GB, files over 4 GB, more than 65535 files). Names in UTF-8 when the zip
 * says so, else in the old DOS code page (437). The zip is someone else's file: every name,
 * size and offset is checked before anything is written, and each file's CRC-32 as it is
 * unpacked. Refused: names outside the folder (absolute, a drive, ".." or "." parts), names
 * the console's exFAT drives can't hold (pc5_files_name_ok), passwords, zips in several parts
 * and other ways of packing (Deflate64, BZIP2, LZMA, ...). */
#ifndef PC5_GAMEZIP_H
#define PC5_GAMEZIP_H
#include "pc5.h"
#include "pc5_inno.h"

typedef struct Pc5GameZipInfo {
    char name[PC5_NAME];      /* the game's name: its one top folder's, else the zip's without .zip */
    int top;                  /* everything is in one folder, which becomes the game's folder */
    uint64_t bytes;           /* the files unpacked, all together */
    uint32_t files, folders;
    uint32_t programs;        /* .exe files */
} Pc5GameZipInfo;

/* A .zip with the end of a zip's directory in it (one still being copied has none): quick
 * enough for a folder's scan. The rest is read when it is chosen (pc5_gamezip_read). */
int pc5_gamezip_is_zip(const char *path);

/* Reads the zip's directory and checks every entry: 0, or -1 with why in error. */
int pc5_gamezip_read(const char *path, Pc5GameZipInfo *info, char *error, size_t size);

/* Unpacks it into dest (made; its one top folder's contents, when it has one, go straight
 * into dest), each file's CRC-32 checked. The zip itself is left as it is. progress (the
 * installers' kind) may be NULL. 0, 1 when cancelled, or -1 with why in error; dest is left
 * as it is when this fails (the caller deletes it). */
int pc5_gamezip_unpack(const char *path, const char *dest, Pc5InnoProgress *progress, char *error, size_t size);

/* For the tests: an entry's raw name as a name inside the game's folder ('/' between its
 * parts, a folder's ending in '/'), from UTF-8 (utf8 set) or code page 437. 0, or -1 with why. */
int pc5_gamezip_name(const uint8_t *raw, size_t length, int utf8, char *out, size_t out_size, char *error, size_t size);

#endif
