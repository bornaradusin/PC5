/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a disc image as the game's CD drive (#815). Older games read their music from the CD's
 * audio tracks (Might and Magic VI and VII), check that their disc is in a CD drive (its label,
 * a file on it), or load their films and data from it.
 *
 * A game's Disc image (△ › Manage, empty by default) names an image in its folder: .iso; .cue
 * with its .bin files, or with .iso and .wav, .ogg, .mp3 or .flac tracks; .img (with its .cue
 * or CloneCD's .ccd, or alone); Alcohol's .mdf with its .mds; Nero's .nrg; MAME's compressed
 * .chd; or an .m3u that lists several of them, a disc each.
 *
 * Before the game starts (pc5_disc_begin and pc5_disc_step, under "Starting"), each disc is
 * made ready once, into root/prefixes/<id>/pc5/disc/slot<n>: its files (the data track's ISO
 * 9660 file system, its Joliet names when it has them) in data/, read-only as on a disc; its
 * audio tracks as CD audio (44.1 kHz, 16-bit stereo) in audio.raw; and its table of contents,
 * label and serial number (as Windows makes them from the disc) beside them. The slot of the
 * disc in the drive is named drive instead. pc5_disc_attach then gives the game the drive (D:,
 * or the first letter after it the prefix doesn't use) as a link in its dosdevices, and tells
 * Wine where its table of contents is (PC5_DISC_DRIVE, PC5_DISC_META): Wine patch 1116 makes it
 * a CD drive with that label and serial, and plays its audio tracks through Wine's CD audio
 * (mcicda), as from a real drive. Another disc goes in with the touchpad and R1 held for a
 * second, the one before with the touchpad and L1 (pc5_disc_switch).
 *
 * A game's Registry file (△ › Manage, empty by default) names a .reg file in its folder, as
 * Windows' Registry Editor exports it: imported into the game's registry before it starts,
 * again only when the file changes. Paths in it that pointed to where the game was installed,
 * or to the CD drive, are pointed to where they are on the console. */
#ifndef PC5_DISC_H
#define PC5_DISC_H
#include "pc5.h"

#include <stdint.h>
#include <stdio.h>

enum {
    PC5_DISC_IMAGES = 64,   /* images or .reg files listed for a game */
    PC5_DISC_MAX = 8,       /* discs in an .m3u */
    PC5_DISC_TRACKS = 99,
    PC5_DISC_FILES = 99,    /* files a .cue names: one a track at most (a data file and 98 .ogg tracks, say) */
};

/* What a game has chosen, relative to its folder with '/', "" for none: root/prefixes/<id>/pc5/
 * disc-choice.txt. */
typedef struct Pc5DiscChoice {
    char image[PC5_PATH];
    char registry[PC5_PATH];
} Pc5DiscChoice;

void pc5_disc_choice_load(const char *root, const char *prefix, Pc5DiscChoice *choice);
int pc5_disc_choice_save(const char *root, const char *prefix, const Pc5DiscChoice *choice);

/* The disc images in a game's folder (a few folders deep), relative to it with '/', sorted:
 * how many. The files a .cue, .ccd, .mds or .m3u beside them names aren't listed apart from
 * it. With reg, the .reg files instead. */
int pc5_disc_list(const char *game_dir, int reg, char names[][PC5_PATH], int max);

/* ---- an image, read (pc5_disc_open) ---------------------------------------------------- */

typedef enum Pc5DiscTrackMode {
    PC5_TRACK_AUDIO,        /* CD audio: 2352 bytes a sector */
    PC5_TRACK_MODE1_2048,   /* data, the user data only */
    PC5_TRACK_MODE1_2352,   /* data, whole sectors (sync, header, 2048 of data, error correction) */
    PC5_TRACK_MODE2_2352,   /* mode 2 (CD-ROM XA), whole sectors: form 1's 2048 bytes at 24 */
    PC5_TRACK_MODE2_2336,   /* mode 2 without the sync and header */
    PC5_TRACK_MODE2_2048,   /* mode 2 form 1's user data only */
} Pc5DiscTrackMode;

typedef enum Pc5DiscSource {
    PC5_SOURCE_RAW,         /* sectors in a file, at offset, sector_size each */
    PC5_SOURCE_WAV,         /* an audio file: decoded to CD audio */
    PC5_SOURCE_OGG,
    PC5_SOURCE_MP3,
    PC5_SOURCE_FLAC,
    PC5_SOURCE_CHD,         /* a CHD's frames */
} Pc5DiscSource;

typedef struct Pc5DiscTrack {
    int number;
    Pc5DiscTrackMode mode;
    uint32_t start;         /* its first sector (index 1) on the disc, the first track's at 0 */
    uint32_t length;        /* in sectors */
    Pc5DiscSource source;
    int file;               /* Pc5Disc.files */
    uint64_t offset;        /* RAW: where its first sector is in the file */
    uint32_t sector_size;   /* RAW: 2048, 2336, 2352, or 2448 / 2368 with subchannel data after each */
    uint32_t chd_frame;     /* CHD: its first frame */
    int swap;               /* RAW audio stored big-endian (some .bin files, CHD) */
} Pc5DiscTrack;

typedef struct Pc5Disc {
    char path[PC5_PATH];
    char files[PC5_DISC_FILES][PC5_PATH];
    int file_count;
    Pc5DiscTrack tracks[PC5_DISC_TRACKS];
    int track_count;
    uint32_t leadout;       /* the sector after the last track */
    void *chd;              /* the CHD, when it is one (pc5_chd.c) */
    uint32_t chd_hunk_frames;
    uint8_t *chd_hunk;
    int64_t chd_hunk_at;
    FILE *open_file;
    int open_index;
    char error[PC5_ERROR];
} Pc5Disc;

/* Read an image's tracks (not their data): 0, or -1 with why in disc->error. */
int pc5_disc_open(Pc5Disc *disc, const char *path);
void pc5_disc_close(Pc5Disc *disc);
/* A data track's sector, its 2048 bytes of user data: 0, or -1. */
int pc5_disc_read_data(Pc5Disc *disc, const Pc5DiscTrack *track, uint32_t sector, uint8_t out[2048]);
/* An audio track's sector from a RAW or CHD source, 2352 bytes little-endian: 0, or -1. */
int pc5_disc_read_audio(Pc5Disc *disc, const Pc5DiscTrack *track, uint32_t sector, uint8_t out[2352]);
/* The discs an .m3u lists, absolute: how many (an image that isn't an .m3u is one disc). */
int pc5_disc_m3u(const char *path, char discs[][PC5_PATH], int max);

/* What Windows says of a data disc, from its volume descriptors as Wine's mountmgr reads them
 * (the Joliet one when there is one): its label (UTF-8) and serial number. 0, or -1. */
int pc5_disc_volume(const uint8_t *descriptors, size_t count, char *label, size_t size, uint32_t *serial);

/* ---- making the discs ready before the game starts ------------------------------------- */

typedef struct Pc5DiscJob {
    char root[PC5_PATH], prefix[PC5_ID], game_dir[PC5_PATH];
    char discs[PC5_DISC_MAX][PC5_PATH];
    int disc_count, at;     /* the disc being made ready */
    Pc5Disc disc;
    int open;
    int stage;              /* within a disc: listing, files, audio, finishing */
    char slot[PC5_PATH];
    struct Pc5DiscWork *work;
    uint64_t done, total;   /* bytes, of every disc not yet ready */
    char error[PC5_ERROR];
} Pc5DiscJob;

/* 1 when a disc must be made ready (then pc5_disc_step until it says 1), 0 when there is
 * nothing to do (no disc image chosen, or every disc is ready already), -1 with why in
 * job->error. */
int pc5_disc_begin(Pc5DiscJob *job, const char *root, const char *prefix, const char *game_dir);
/* Some of the work, for about budget_ms: 0 more to do, 1 done, -1 with why in job->error. */
int pc5_disc_step(Pc5DiscJob *job, int budget_ms);
void pc5_disc_end(Pc5DiscJob *job);
/* The same at once, for a start that has no screen to show it on (a home screen tile): 0 or 1
 * as pc5_disc_begin when done, -1 with why in error. */
int pc5_disc_prepare(const char *root, const char *prefix, const char *game_dir, char *error, size_t size);

/* ---- the game's drive ------------------------------------------------------------------ */

/* As the game starts: with discs ready, the drive given to the game (its letter into *drive)
 * and Wine told of it (the environment); with none, a drive PC5 gave before taken away. 1 when
 * there is a drive, 0 when none, -1 with why in error. */
int pc5_disc_attach(const char *root, const char *prefix, char *drive, char *error, size_t size);
/* Another disc in the drive while the game runs: delta 1 the next, -1 the one before (round).
 * The disc now in it (1 the first), 0 when there is only one, -1 when it couldn't. */
int pc5_disc_switch(const char *root, const char *prefix, int delta);

/* The chosen .reg file into the game's registry, when it is new or changed since: how many
 * values were written, 0 when nothing was to do, -1 with why in error. windows_dir: the game's
 * folder as the game sees it (C:\Games\...), drive: the disc's drive letter, or 0. */
int pc5_disc_registry(const char *root, const char *prefix, const char *game_dir, const char *windows_dir, char drive,
                      char *error, size_t size);
/* A .reg file's text (UTF-16 with its BOM, or 8-bit) as Wine's registry files hold it, into
 * system (HKEY_LOCAL_MACHINE and HKEY_CLASSES_ROOT) and user (HKEY_CURRENT_USER), each value
 * under its key in blocks to append; old_dir/new_dir and the CD paths rewritten as
 * pc5_disc_registry says. How many values, or -1 when it isn't a .reg file. */
int pc5_disc_reg_convert(const uint8_t *data, size_t size, const char *game_dir, const char *windows_dir, char drive,
                         Pc5Buf *system, Pc5Buf *user);

/* CHD (pc5_chd.c): libchdr's reader. */
int pc5_chd_open(Pc5Disc *disc, const char *path);
int pc5_chd_read_frame(Pc5Disc *disc, uint32_t frame, uint8_t out[2352]);
void pc5_chd_close(Pc5Disc *disc);

#endif
