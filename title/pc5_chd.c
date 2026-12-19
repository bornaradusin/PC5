/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: MAME's compressed disc images (.chd), for a game's disc image (pc5_disc.h): libchdr
 * (Romain Tisserand and others, BSD licence, title/third_party/libchdr) with the miniz, LZMA
 * and dr_flac it carries, unchanged, their warnings left to them. Its Zstandard is PC5's own
 * (pc5_zstd.c). And stb_vorbis, for a disc's .ogg tracks. */
#include "pc5_disc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wdeclaration-after-statement"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
#endif
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define CHD_EXPORT
#include "third_party/libchdr/deps/lzma-26.02/src/LzmaDec.c"
#include "third_party/libchdr/deps/miniz-3.1.2/miniz.c"
#include "third_party/libchdr/src/libchdr_bitstream.c"
#include "third_party/libchdr/src/libchdr_cdrom.c"
#include "third_party/libchdr/src/libchdr_chd.c"
#include "third_party/libchdr/src/libchdr_codec_avhuff.c"
#include "third_party/libchdr/src/libchdr_codec_cdfl.c"
#include "third_party/libchdr/src/libchdr_codec_cdlz.c"
#include "third_party/libchdr/src/libchdr_codec_cdzl.c"
#include "third_party/libchdr/src/libchdr_codec_cdzs.c"
#include "third_party/libchdr/src/libchdr_codec_flac.c"
#include "third_party/libchdr/src/libchdr_codec_huff.c"
#include "third_party/libchdr/src/libchdr_codec_lzma.c"
#include "third_party/libchdr/src/libchdr_codec_zlib.c"
#include "third_party/libchdr/src/libchdr_codec_zstd.c"
#include "third_party/libchdr/src/libchdr_flac.c"
#include "third_party/libchdr/src/libchdr_huffman.c"
/* Ogg Vorbis, for a disc's audio tracks (pc5_disc.c): stb_vorbis (Sean Barrett, public domain). */
#define STB_VORBIS_NO_PUSHDATA_API
#include "third_party/stb_vorbis.c"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static const struct { const char *type; Pc5DiscTrackMode mode; } chd_types[] = {
    { "AUDIO", PC5_TRACK_AUDIO },             { "MODE1_RAW", PC5_TRACK_MODE1_2352 },
    { "MODE1", PC5_TRACK_MODE1_2048 },        { "MODE2_RAW", PC5_TRACK_MODE2_2352 },
    { "MODE2_FORM1", PC5_TRACK_MODE2_2048 },  { "MODE2_FORM_MIX", PC5_TRACK_MODE2_2336 },
    { "MODE2_FORM2", PC5_TRACK_MODE2_2336 },  { "MODE2", PC5_TRACK_MODE2_2336 },
};

int pc5_chd_open(Pc5Disc *disc, const char *path)
{
    chd_file *chd = NULL;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    chd_error err = chd_open(path, CHD_OPEN_READ, NULL, &chd);
    if (err != CHDERR_NONE) {
        snprintf(disc->error, sizeof(disc->error), "Can't read %s (%s)", name,
                 err == CHDERR_REQUIRES_PARENT ? "it needs its parent CHD" : chd_error_string(err));
        return -1;
    }
    const chd_header *header = chd_get_header(chd);
    uint32_t unit = header->unitbytes ? header->unitbytes : CD_FRAME_SIZE;
    if (unit < CD_MAX_SECTOR_DATA || !header->hunkbytes || header->hunkbytes % unit) {
        chd_close(chd);
        snprintf(disc->error, sizeof(disc->error), "%s isn't a CD image (a hard disk or a DVD CHD)", name);
        return -1;
    }
    char meta[256];
    uint32_t lba = 0, frame = 0;
    for (uint32_t index = 0; index < PC5_DISC_TRACKS; index++) {
        int number = 0, frames = 0, pregap = 0, postgap = 0;
        char type[32] = "", subtype[32] = "", pgtype[32] = "", pgsub[32] = "";
        uint32_t got = 0;
        memset(meta, 0, sizeof(meta));
        if (chd_get_metadata(chd, CDROM_TRACK_METADATA2_TAG, index, meta, sizeof(meta) - 1, &got, NULL, NULL) == CHDERR_NONE) {
            if (sscanf(meta, CDROM_TRACK_METADATA2_FORMAT, &number, type, subtype, &frames, &pregap, pgtype, pgsub, &postgap) < 4)
                break;
        } else if (chd_get_metadata(chd, CDROM_TRACK_METADATA_TAG, index, meta, sizeof(meta) - 1, &got, NULL, NULL) == CHDERR_NONE) {
            if (sscanf(meta, CDROM_TRACK_METADATA_FORMAT, &number, type, subtype, &frames) != 4) break;
        } else {
            if (index == 0 && chd_get_metadata(chd, GDROM_TRACK_METADATA_TAG, 0, meta, sizeof(meta) - 1, &got, NULL, NULL) == CHDERR_NONE) {
                chd_close(chd);
                snprintf(disc->error, sizeof(disc->error), "%s is a Dreamcast GD-ROM, not a PC's CD", name);
                return -1;
            }
            break;
        }
        Pc5DiscTrack *t = &disc->tracks[disc->track_count];
        memset(t, 0, sizeof(*t));
        size_t k = 0;
        for (; k < sizeof(chd_types) / sizeof(chd_types[0]); k++)
            if (!strcmp(type, chd_types[k].type)) break;
        if (k == sizeof(chd_types) / sizeof(chd_types[0]) || frames <= 0) {
            chd_close(chd);
            snprintf(disc->error, sizeof(disc->error), "%s: track %d is %s, which PC5 can't read", name, number, type);
            return -1;
        }
        t->number = number;
        t->mode = chd_types[k].mode;
        t->source = PC5_SOURCE_CHD;
        t->sector_size = CD_MAX_SECTOR_DATA;
        t->swap = t->mode == PC5_TRACK_AUDIO;   /* a CHD keeps CD audio big-endian */
        /* the pregap: in the CHD's frames when its type starts with V, else silence not kept;
         * the first track's is before sector 0 */
        uint32_t gap = pregap > 0 ? (uint32_t)pregap : 0, in_file = pgtype[0] == 'V' ? gap : 0;
        t->chd_frame = frame + in_file;
        t->length = (uint32_t)frames - (in_file < (uint32_t)frames ? in_file : 0);
        t->start = disc->track_count ? lba + gap : 0;
        lba = t->start + t->length + (postgap > 0 ? (uint32_t)postgap : 0);
        frame += ((uint32_t)frames + CD_TRACK_PADDING - 1) / CD_TRACK_PADDING * CD_TRACK_PADDING;
        disc->track_count++;
    }
    if (!disc->track_count) {
        chd_close(chd);
        snprintf(disc->error, sizeof(disc->error), "%s has no CD tracks", name);
        return -1;
    }
    disc->leadout = lba;
    disc->chd = chd;
    disc->chd_hunk_frames = header->hunkbytes / unit;
    disc->chd_hunk = malloc(header->hunkbytes);
    disc->chd_hunk_at = -1;
    if (!disc->chd_hunk) {
        pc5_chd_close(disc);
        snprintf(disc->error, sizeof(disc->error), "Not enough memory to read %s", name);
        return -1;
    }
    pc5_copy(disc->files[0], PC5_PATH, path);
    disc->file_count = 1;
    return 0;
}

int pc5_chd_read_frame(Pc5Disc *disc, uint32_t frame, uint8_t out[2352])
{
    chd_file *chd = disc->chd;
    if (!chd || !disc->chd_hunk_frames) return -1;
    const chd_header *header = chd_get_header(chd);
    uint32_t unit = header->hunkbytes / disc->chd_hunk_frames, hunk = frame / disc->chd_hunk_frames;
    if (hunk >= header->totalhunks) return -1;
    if (disc->chd_hunk_at != (int64_t)hunk) {
        if (chd_read(chd, hunk, disc->chd_hunk) != CHDERR_NONE) {
            disc->chd_hunk_at = -1;
            return -1;
        }
        disc->chd_hunk_at = hunk;
    }
    memcpy(out, disc->chd_hunk + (size_t)(frame % disc->chd_hunk_frames) * unit, CD_MAX_SECTOR_DATA);
    return 0;
}

void pc5_chd_close(Pc5Disc *disc)
{
    if (disc->chd) chd_close(disc->chd);
    disc->chd = NULL;
    free(disc->chd_hunk);
    disc->chd_hunk = NULL;
    disc->chd_hunk_at = -1;
}
