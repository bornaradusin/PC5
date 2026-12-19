/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a disc image as the game's CD drive (pc5_disc.h). */
#include "pc5_disc.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Ogg Vorbis: stb_vorbis (Sean Barrett, public domain), whose code pc5_chd.c has. */
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include "third_party/stb_vorbis.c"
/* MP3: dr_mp3, whose code pc5_sound.c has; FLAC: dr_flac, whose code pc5_chd.c has (libchdr's). */
#include "third_party/dr_mp3.h"
#include "third_party/libchdr/include/dr_libs/dr_flac.h"

enum {
    RAW = 2352, DATA = 2048, AUDIO_RATE = 44100, FRAME_SAMPLES = RAW / 4,   /* 588 stereo samples */
    LIST_DEPTH = 3, LIST_ENTRIES = 4000,
};

static void fail(char *error, size_t size, const char *format, ...) __attribute__((format(printf, 3, 4)));
static void fail(char *error, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(error, size, format, args);
    va_end(args);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int ends_with(const char *name, const char *ext) { return pc5_ends_with_ci(name, ext); }

static void dir_of(const char *path, char *out, size_t size)
{
    pc5_copy(out, size, path);
    char *slash = strrchr(out, '/');
    if (slash) *slash = 0;
    else pc5_copy(out, size, ".");
}

static const char *base_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static uint64_t file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) ? 0 : (uint64_t)st.st_size;
}

/* ---- the game's choice ------------------------------------------------------------------- */

static int choice_path(const char *root, const char *prefix, char *out, size_t size)
{
    return pc5_format(out, size, "%s/prefixes/%s/pc5/disc-choice.txt", root, prefix);
}

void pc5_disc_choice_load(const char *root, const char *prefix, Pc5DiscChoice *choice)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    memset(choice, 0, sizeof(*choice));
    if (choice_path(root, prefix, path, sizeof(path)) || pc5_read_file(path, &buf, 16384) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return;
    }
    for (char *line = (char *)buf.data; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r') line[n - 1] = 0;
        if (!strncmp(line, "image = ", 8)) pc5_copy(choice->image, sizeof(choice->image), line + 8);
        else if (!strncmp(line, "registry = ", 11)) pc5_copy(choice->registry, sizeof(choice->registry), line + 11);
        line = end;
    }
    pc5_buf_free(&buf);
    /* Only names inside the game's folder. */
    if (strstr(choice->image, "..") || choice->image[0] == '/') choice->image[0] = 0;
    if (strstr(choice->registry, "..") || choice->registry[0] == '/') choice->registry[0] = 0;
}

int pc5_disc_choice_save(const char *root, const char *prefix, const Pc5DiscChoice *choice)
{
    char path[PC5_PATH];
    Pc5Buf text = { 0 };
    if (choice_path(root, prefix, path, sizeof(path))) return -1;
    if (!choice->image[0] && !choice->registry[0]) {
        unlink(path);
        return 0;
    }
    int failed = pc5_buf_printf(&text,
                                "# PC5: this game's disc image and registry file (Triangle, Manage), in its folder\n"
                                "image = %s\nregistry = %s\n", choice->image, choice->registry);
    char dir[PC5_PATH];
    dir_of(path, dir, sizeof(dir));
    if (!failed) failed = pc5_mkdirs(dir) || pc5_write_file(path, text.data, text.len);
    pc5_buf_free(&text);
    return failed ? -1 : 0;
}

/* ---- the images in a game's folder ------------------------------------------------------- */

static const char *const image_exts[] = { ".m3u", ".cue", ".ccd", ".mds", ".chd", ".iso", ".nrg", ".img", ".bin", ".mdf" };

typedef struct Listing {
    char (*names)[PC5_PATH];
    int count, max, entries;
    char (*named)[PC5_PATH];  /* files a .cue, .ccd, .mds or .m3u names: not listed apart */
    int named_count, named_max;
} Listing;

static void name_used(Listing *l, const char *relative_dir, const char *name)
{
    if (l->named_count >= l->named_max || !name[0]) return;
    if (relative_dir[0]) pc5_format(l->named[l->named_count], PC5_PATH, "%s/%s", relative_dir, name);
    else pc5_copy(l->named[l->named_count], PC5_PATH, name);
    for (char *p = l->named[l->named_count]; *p; p++)
        if (*p == '\\') *p = '/';
    l->named_count++;
}

/* The files a sheet beside them names, so that the sheet is listed and not them. */
static void sheet_names(Listing *l, const char *dir, const char *relative_dir, const char *name)
{
    char path[PC5_PATH], base[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (pc5_join(path, sizeof(path), dir, name)) return;
    pc5_copy(base, sizeof(base), name);
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    if (ends_with(name, ".ccd")) {
        char other[PC5_PATH];
        static const char *const with[] = { ".img", ".sub", ".IMG", ".SUB" };
        for (size_t i = 0; i < 4; i++)
            if (!pc5_format(other, sizeof(other), "%s%s", base, with[i])) name_used(l, relative_dir, other);
        return;
    }
    if (ends_with(name, ".mds")) {
        char other[PC5_PATH];
        if (!pc5_format(other, sizeof(other), "%s.mdf", base)) name_used(l, relative_dir, other);
        if (!pc5_format(other, sizeof(other), "%s.MDF", base)) name_used(l, relative_dir, other);
        return;
    }
    if (pc5_read_file(path, &buf, 1u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return;
    }
    int m3u = ends_with(name, ".m3u");
    for (char *line = (char *)buf.data; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        while (*line == ' ' || *line == '\t') line++;
        if (m3u) {
            if (line[0] && line[0] != '#') name_used(l, relative_dir, line);
        } else if (!strncasecmp(line, "FILE ", 5)) {
            char file[PC5_PATH];
            const char *p = line + 5, *q;
            if (*p == '"' && (q = strchr(p + 1, '"'))) {
                size_t len = (size_t)(q - p - 1) < sizeof(file) - 1 ? (size_t)(q - p - 1) : sizeof(file) - 1;
                memcpy(file, p + 1, len);
                file[len] = 0;
            } else {
                pc5_copy(file, sizeof(file), p);
                char *space = strrchr(file, ' ');
                if (space) *space = 0;
            }
            name_used(l, relative_dir, file);
        }
        line = end;
    }
    pc5_buf_free(&buf);
}

static int listing_walk(Listing *l, const char *dir, const char *relative_dir, int depth, int reg, int pass)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return 0;
    while ((e = readdir(d)) && l->entries++ < LIST_ENTRIES) {
        char path[PC5_PATH], relative[PC5_PATH];
        struct stat st;
        if (e->d_name[0] == '.' || pc5_join(path, sizeof(path), dir, e->d_name) || stat(path, &st)) continue;
        if (relative_dir[0] ? pc5_format(relative, sizeof(relative), "%s/%s", relative_dir, e->d_name)
                            : pc5_format(relative, sizeof(relative), "%s", e->d_name))
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < LIST_DEPTH && strcasecmp(e->d_name, "__pc5")) listing_walk(l, path, relative, depth + 1, reg, pass);
            continue;
        }
        if (reg) {
            if (pass == 1 && ends_with(e->d_name, ".reg") && l->count < l->max) pc5_copy(l->names[l->count++], PC5_PATH, relative);
            continue;
        }
        if (pass == 0) {
            if (ends_with(e->d_name, ".cue") || ends_with(e->d_name, ".m3u") || ends_with(e->d_name, ".ccd") ||
                ends_with(e->d_name, ".mds"))
                sheet_names(l, dir, relative_dir, e->d_name);
            continue;
        }
        int image = 0;
        for (size_t i = 0; i < sizeof(image_exts) / sizeof(image_exts[0]); i++) image |= ends_with(e->d_name, image_exts[i]);
        if (!image || l->count >= l->max) continue;
        int named = 0;
        for (int i = 0; i < l->named_count && !named; i++) named = !pc5_casecmp(l->named[i], relative);
        /* A .bin, .img or .mdf alone (a sheet names those it goes with) is listed only when it
         * is big enough to be a disc. */
        if (named) continue;
        if ((ends_with(e->d_name, ".bin") || ends_with(e->d_name, ".img") || ends_with(e->d_name, ".mdf")) &&
            st.st_size < 16 * 2048 + 2048)
            continue;
        pc5_copy(l->names[l->count++], PC5_PATH, relative);
    }
    closedir(d);
    return 0;
}

static int by_name(const void *a, const void *b) { return pc5_casecmp((const char *)a, (const char *)b); }

int pc5_disc_list(const char *game_dir, int reg, char names[][PC5_PATH], int max)
{
    Listing l = { names, 0, max, 0, NULL, 0, 256 };
    l.named = pc5_alloc(sizeof(*l.named) * (size_t)l.named_max);
    if (!l.named) return 0;
    if (!reg) listing_walk(&l, game_dir, "", 0, 0, 0);
    l.entries = 0;
    listing_walk(&l, game_dir, "", 0, reg, 1);
    pc5_free(l.named);
    qsort(names, (size_t)l.count, PC5_PATH, by_name);
    return l.count;
}

/* ---- reading an image -------------------------------------------------------------------- */

static int add_file(Pc5Disc *disc, const char *path)
{
    for (int i = 0; i < disc->file_count; i++)
        if (!strcmp(disc->files[i], path)) return i;
    if (disc->file_count >= PC5_DISC_FILES) return -1;
    pc5_copy(disc->files[disc->file_count], PC5_PATH, path);
    return disc->file_count++;
}

/* A file a sheet names, beside it: as named, then without regard to case (a sheet made on
 * Windows names "Track 01.bin" for "track 01.BIN"). */
static int beside(const char *sheet, const char *name, char *out, size_t size)
{
    char dir[PC5_PATH], clean[PC5_PATH];
    pc5_copy(clean, sizeof(clean), name);
    for (char *p = clean; *p; p++)
        if (*p == '\\') *p = '/';
    const char *last = clean[0] && clean[1] == ':' ? base_of(clean) : clean;   /* "C:/..." from a PC: its name */
    dir_of(sheet, dir, sizeof(dir));
    if (pc5_join(out, size, dir, last)) return -1;
    if (pc5_is_file(out)) return 0;
    /* the name's last part, any case, in the sheet's folder */
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = -1;
    if (!d) return -1;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, base_of(last)) && !pc5_join(out, size, dir, e->d_name)) {
            found = 0;
            break;
        }
    closedir(d);
    return found;
}

static uint32_t msf(const char *text)
{
    unsigned m = 0, s = 0, f = 0;
    if (sscanf(text, "%u:%u:%u", &m, &s, &f) != 3) return 0;
    return (m * 60u + s) * 75u + f;
}

static uint32_t frames_for(uint64_t samples, uint32_t rate)
{
    if (!rate) return 0;
    uint64_t at_44k = rate == AUDIO_RATE ? samples : (samples * AUDIO_RATE + rate - 1) / rate;
    return (uint32_t)((at_44k + FRAME_SAMPLES - 1) / FRAME_SAMPLES);
}

/* An audio file's length in CD frames, read from its header (decoded later). */
static int audio_length(const char *path, Pc5DiscSource source, uint32_t *frames)
{
    *frames = 0;
    if (source == PC5_SOURCE_WAV) {
        FILE *f = fopen(path, "rb");
        uint8_t h[12], chunk[8];
        uint32_t rate = 0, channels = 0, bits = 0;
        uint64_t data = 0;
        if (!f) return -1;
        if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
            fclose(f);
            return -1;
        }
        while (fread(chunk, 1, 8, f) == 8) {
            uint32_t size = chunk[4] | chunk[5] << 8 | chunk[6] << 16 | (uint32_t)chunk[7] << 24;
            if (!memcmp(chunk, "fmt ", 4)) {
                uint8_t fmt[16];
                if (size < 16 || fread(fmt, 1, 16, f) != 16) break;
                channels = fmt[2] | fmt[3] << 8;
                rate = fmt[4] | fmt[5] << 8 | fmt[6] << 16 | (uint32_t)fmt[7] << 24;
                bits = fmt[14] | fmt[15] << 8;
                if (fseek(f, (long)(size - 16 + (size & 1)), SEEK_CUR)) break;
            } else if (!memcmp(chunk, "data", 4)) {
                data = size;
                break;
            } else if (fseek(f, (long)(size + (size & 1)), SEEK_CUR)) {
                break;
            }
        }
        fclose(f);
        if (!rate || !channels || !bits || !data) return -1;
        *frames = frames_for(data / (channels * ((bits + 7) / 8)), rate);
        return 0;
    }
    if (source == PC5_SOURCE_OGG) {
        int err = 0;
        stb_vorbis *v = stb_vorbis_open_filename(path, &err, NULL);
        if (!v) return -1;
        stb_vorbis_info info = stb_vorbis_get_info(v);
        *frames = frames_for(stb_vorbis_stream_length_in_samples(v), info.sample_rate);
        stb_vorbis_close(v);
        return *frames ? 0 : -1;
    }
    if (source == PC5_SOURCE_MP3) {
        drmp3 mp3;
        if (!drmp3_init_file(&mp3, path, NULL)) return -1;
        *frames = frames_for(drmp3_get_pcm_frame_count(&mp3), mp3.sampleRate);
        drmp3_uninit(&mp3);
        return *frames ? 0 : -1;
    }
    if (source == PC5_SOURCE_FLAC) {
        /* STREAMINFO: "fLaC", a block header, then its rate (20 bits) and samples (36 bits). */
        uint8_t s[42];
        FILE *f = fopen(path, "rb");
        if (!f) return -1;
        size_t got = fread(s, 1, sizeof(s), f);
        fclose(f);
        if (got != sizeof(s) || memcmp(s, "fLaC", 4) || (s[4] & 0x7f) != 0) return -1;
        const uint8_t *info = s + 8;
        uint32_t rate = (uint32_t)info[10] << 12 | (uint32_t)info[11] << 4 | info[12] >> 4;
        uint64_t total = (uint64_t)(info[13] & 15) << 32 | (uint32_t)info[14] << 24 | (uint32_t)info[15] << 16 |
                         (uint32_t)info[16] << 8 | info[17];
        *frames = frames_for(total, rate);
        return *frames ? 0 : -1;
    }
    return -1;
}

static int set_mode(const char *type, Pc5DiscTrackMode *mode, uint32_t *size)
{
    static const struct { const char *name; Pc5DiscTrackMode mode; uint32_t size; } modes[] = {
        { "AUDIO", PC5_TRACK_AUDIO, 2352 }, { "MODE1/2048", PC5_TRACK_MODE1_2048, 2048 },
        { "MODE1/2352", PC5_TRACK_MODE1_2352, 2352 }, { "MODE2/2352", PC5_TRACK_MODE2_2352, 2352 },
        { "MODE2/2336", PC5_TRACK_MODE2_2336, 2336 }, { "MODE2/2048", PC5_TRACK_MODE2_2048, 2048 },
        { "CDG", PC5_TRACK_AUDIO, 2448 }, { "MODE1/2448", PC5_TRACK_MODE1_2352, 2448 },
        { "MODE2/2448", PC5_TRACK_MODE2_2352, 2448 }, { "CDI/2352", PC5_TRACK_MODE2_2352, 2352 },
        { "CDI/2336", PC5_TRACK_MODE2_2336, 2336 },
    };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
        if (!strcasecmp(type, modes[i].name)) {
            *mode = modes[i].mode;
            *size = modes[i].size;
            return 0;
        }
    return -1;
}

/* A .cue sheet: its files (BINARY, MOTOROLA, WAVE, MP3; an .ogg, .flac or .mp3 named as WAVE
 * too, as cue+iso+ogg sets do) and tracks. Read, then laid out: a track starts (its index 1)
 * where its file starts on the disc, after the PREGAP silence of it and the tracks before it,
 * at its INDEX 01 in the file; it lasts until the next one starts (the table of contents'
 * way), its sectors in the file until its file ends. */
typedef struct CueFile { int file; Pc5DiscSource source; int swap; } CueFile;
typedef struct CueTrack { int number, cue_file; char type[32]; uint32_t index1, pregap; int has_index1; } CueTrack;

static int open_cue(Pc5Disc *disc, const char *path)
{
    Pc5Buf buf = { 0 };
    CueFile files[PC5_DISC_FILES];
    CueTrack tracks[PC5_DISC_TRACKS];
    int file_count = 0, track_count = 0;
    if (pc5_read_file(path, &buf, 1u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        fail(disc->error, sizeof(disc->error), "Can't read %s", base_of(path));
        return -1;
    }
    char *text = (char *)buf.data;
    if ((uint8_t)text[0] == 0xef && (uint8_t)text[1] == 0xbb && (uint8_t)text[2] == 0xbf) text += 3;
    int status = 0;
    for (char *line = text, *end; line && *line && !status; line = end) {
        end = strchr(line, '\n');
        if (end) *end++ = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
        while (*line == ' ' || *line == '\t') line++;
        if (!strncasecmp(line, "FILE ", 5)) {
            char name[PC5_PATH], full[PC5_PATH], kind[32] = "";
            const char *p = line + 5, *q;
            if (*p == '"' && (q = strchr(p + 1, '"'))) {
                size_t len = (size_t)(q - p - 1) < sizeof(name) - 1 ? (size_t)(q - p - 1) : sizeof(name) - 1;
                memcpy(name, p + 1, len);
                name[len] = 0;
                sscanf(q + 1, "%31s", kind);
            } else {
                pc5_copy(name, sizeof(name), p);
                char *space = strrchr(name, ' ');
                if (space) {
                    pc5_copy(kind, sizeof(kind), space + 1);
                    *space = 0;
                }
            }
            if (file_count >= PC5_DISC_FILES) {
                fail(disc->error, sizeof(disc->error), "%s names too many files", base_of(path));
                status = -1;
            } else if (beside(path, name, full, sizeof(full))) {
                fail(disc->error, sizeof(disc->error), "%s names %s, which isn't beside it", base_of(path), name);
                status = -1;
            } else if (!strcasecmp(kind, "AIFF")) {
                fail(disc->error, sizeof(disc->error), "%s has an AIFF track, which PC5 can't read", base_of(path));
                status = -1;
            } else {
                CueFile *f = &files[file_count++];
                f->file = add_file(disc, full);
                f->swap = !strcasecmp(kind, "MOTOROLA");
                f->source = ends_with(full, ".ogg") ? PC5_SOURCE_OGG : ends_with(full, ".mp3") ? PC5_SOURCE_MP3
                          : ends_with(full, ".flac") ? PC5_SOURCE_FLAC
                          : (!strcasecmp(kind, "WAVE") || ends_with(full, ".wav")) ? PC5_SOURCE_WAV
                          : !strcasecmp(kind, "MP3") ? PC5_SOURCE_MP3 : PC5_SOURCE_RAW;
                if (f->file < 0) {
                    fail(disc->error, sizeof(disc->error), "%s names too many files", base_of(path));
                    status = -1;
                }
            }
        } else if (!strncasecmp(line, "TRACK ", 6)) {
            CueTrack *t = &tracks[track_count];
            if (track_count >= PC5_DISC_TRACKS || !file_count) {
                fail(disc->error, sizeof(disc->error), "%s: a track before its file, or too many", base_of(path));
                status = -1;
                continue;
            }
            memset(t, 0, sizeof(*t));
            if (sscanf(line + 6, "%d %31s", &t->number, t->type) != 2) {
                fail(disc->error, sizeof(disc->error), "%s: a track PC5 can't read (%s)", base_of(path), line);
                status = -1;
                continue;
            }
            t->cue_file = file_count - 1;
            track_count++;
        } else if (track_count && !strncasecmp(line, "PREGAP ", 7)) {
            tracks[track_count - 1].pregap += msf(line + 7);
        } else if (track_count && !strncasecmp(line, "INDEX ", 6)) {
            int index = -1;
            char at[32] = "";
            if (sscanf(line + 6, "%d %31s", &index, at) == 2 && index == 1 && tracks[track_count - 1].cue_file == file_count - 1) {
                tracks[track_count - 1].index1 = msf(at);
                tracks[track_count - 1].has_index1 = 1;
            }
        }
    }
    pc5_buf_free(&buf);
    if (status) return -1;
    if (!track_count) {
        fail(disc->error, sizeof(disc->error), "%s has no tracks", base_of(path));
        return -1;
    }
    uint32_t cursor = 0, pregaps = 0, end_of_disc = 0;
    for (int f = 0; f < file_count; f++) {
        uint32_t file_frames = 0;
        const char *full = disc->files[files[f].file];
        int first = -1;
        for (int t = 0; t < track_count; t++)
            if (tracks[t].cue_file == f) {
                first = t;
                break;
            }
        if (first < 0) continue;
        if (files[f].source == PC5_SOURCE_RAW) {
            uint32_t size;
            Pc5DiscTrackMode mode;
            if (set_mode(tracks[first].type, &mode, &size)) size = RAW;
            file_frames = (uint32_t)(file_size(full) / size);
        } else if (audio_length(full, files[f].source, &file_frames)) {
            fail(disc->error, sizeof(disc->error), "%s: can't read the audio file %s", base_of(path), base_of(full));
            return -1;
        }
        for (int t = first; t < track_count && tracks[t].cue_file == f; t++) {
            Pc5DiscTrack *k = &disc->tracks[disc->track_count++];
            memset(k, 0, sizeof(*k));
            k->number = tracks[t].number;
            k->file = files[f].file;
            k->source = files[f].source;
            k->swap = files[f].swap;
            if (set_mode(tracks[t].type, &k->mode, &k->sector_size)) {
                fail(disc->error, sizeof(disc->error), "%s: track %d is %s, which PC5 can't read", base_of(path),
                     tracks[t].number, tracks[t].type);
                return -1;
            }
            if (k->source != PC5_SOURCE_RAW && k->mode != PC5_TRACK_AUDIO) {
                fail(disc->error, sizeof(disc->error), "%s: data track %d in an audio file", base_of(path), k->number);
                return -1;
            }
            if (k->source != PC5_SOURCE_RAW) k->sector_size = RAW;
            pregaps += tracks[t].pregap;
            k->start = cursor + pregaps + tracks[t].index1;
            k->offset = (uint64_t)tracks[t].index1 * k->sector_size;
            end_of_disc = cursor + pregaps + file_frames;
        }
        cursor += file_frames;
    }
    for (int t = 0; t < disc->track_count; t++) {
        uint32_t next = t + 1 < disc->track_count ? disc->tracks[t + 1].start : end_of_disc;
        disc->tracks[t].length = next > disc->tracks[t].start ? next - disc->tracks[t].start : 0;
    }
    disc->leadout = end_of_disc;
    return 0;
}

/* An image of the data track alone (.iso, or a .bin or .img with no sheet): its sectors 2048
 * bytes (an ISO), or 2352 (a raw copy, mode 1 or mode 2), told by where the volume descriptor
 * is. */
static int open_plain(Pc5Disc *disc, const char *path, uint64_t offset)
{
    FILE *f = fopen(path, "rb");
    uint8_t buf[32];
    static const struct { uint32_t size, at; Pc5DiscTrackMode mode; } kinds[] = {
        { 2048, 0, PC5_TRACK_MODE1_2048 }, { 2352, 16, PC5_TRACK_MODE1_2352 }, { 2352, 24, PC5_TRACK_MODE2_2352 },
        { 2336, 8, PC5_TRACK_MODE2_2336 }, { 2448, 16, PC5_TRACK_MODE1_2352 }, { 2448, 24, PC5_TRACK_MODE2_2352 },
    };
    if (!f) {
        fail(disc->error, sizeof(disc->error), "Can't open %s", base_of(path));
        return -1;
    }
    uint64_t size = file_size(path);
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        uint64_t at = offset + 16ull * kinds[i].size + kinds[i].at;
        if (fseeko(f, (off_t)at, SEEK_SET) || fread(buf, 1, 6, f) != 6) continue;
        if (memcmp(buf + 1, "CD001", 5) && memcmp(buf + 1, "BEA01", 5)) continue;
        fclose(f);
        Pc5DiscTrack *t = &disc->tracks[0];
        memset(t, 0, sizeof(*t));
        t->number = 1;
        t->mode = kinds[i].mode;
        t->sector_size = kinds[i].size;
        t->offset = offset;
        t->file = add_file(disc, path);
        t->length = (uint32_t)((size - offset) / kinds[i].size);
        disc->track_count = 1;
        disc->leadout = t->length;
        return 0;
    }
    fclose(f);
    fail(disc->error, sizeof(disc->error), "%s isn't a disc image PC5 knows (no ISO 9660 volume in it)", base_of(path));
    return -1;
}

/* CloneCD: the .ccd's [TRACK n] (MODE, INDEX 1), the .img's whole sectors. */
static int open_ccd(Pc5Disc *disc, const char *path)
{
    char img[PC5_PATH], base[PC5_PATH];
    Pc5Buf buf = { 0 };
    pc5_copy(base, sizeof(base), base_of(path));
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    char name[PC5_PATH];
    if (pc5_format(name, sizeof(name), "%s.img", base) || beside(path, name, img, sizeof(img))) {
        fail(disc->error, sizeof(disc->error), "%s's .img isn't beside it", base_of(path));
        return -1;
    }
    if (pc5_read_file(path, &buf, 1u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        fail(disc->error, sizeof(disc->error), "Can't read %s", base_of(path));
        return -1;
    }
    int file = add_file(disc, img);
    Pc5DiscTrack *t = NULL;
    for (char *line = (char *)buf.data, *end; line && *line; line = end) {
        end = strchr(line, '\n');
        if (end) *end++ = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        int number, value;
        if (sscanf(line, "[TRACK %d]", &number) == 1 && disc->track_count < PC5_DISC_TRACKS) {
            t = &disc->tracks[disc->track_count++];
            memset(t, 0, sizeof(*t));
            t->number = number;
            t->file = file;
            t->sector_size = RAW;
            t->mode = PC5_TRACK_MODE1_2352;
        } else if (line[0] == '[') {
            t = NULL;
        } else if (t && sscanf(line, "MODE=%d", &value) == 1) {
            t->mode = value == 0 ? PC5_TRACK_AUDIO : value == 2 ? PC5_TRACK_MODE2_2352 : PC5_TRACK_MODE1_2352;
        } else if (t && sscanf(line, "INDEX 1=%d", &value) == 1) {
            t->start = (uint32_t)value;
            t->offset = (uint64_t)value * RAW;
        }
    }
    pc5_buf_free(&buf);
    if (!disc->track_count) {
        fail(disc->error, sizeof(disc->error), "%s has no tracks", base_of(path));
        return -1;
    }
    disc->leadout = (uint32_t)(file_size(img) / RAW);
    for (int i = 0; i < disc->track_count; i++) {
        uint32_t next = i + 1 < disc->track_count ? disc->tracks[i + 1].start : disc->leadout;
        disc->tracks[i].length = next > disc->tracks[i].start ? next - disc->tracks[i].start : 0;
    }
    return 0;
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* Alcohol 120%: the .mds descriptor (as cdemu's libmirage reads it) and its .mdf. */
static int open_mds(Pc5Disc *disc, const char *path)
{
    Pc5Buf buf = { 0 };
    if (pc5_read_file(path, &buf, 16u << 20) || buf.len < 0x58 || memcmp(buf.data, "MEDIA DESCRIPTOR", 16)) {
        pc5_buf_free(&buf);
        fail(disc->error, sizeof(disc->error), "%s isn't an Alcohol 120%% descriptor PC5 can read", base_of(path));
        return -1;
    }
    const uint8_t *m = buf.data;
    size_t len = buf.len;
    int sessions = le16(m + 20);
    uint32_t session_at = le32(m + 0x50);
    char mdf[PC5_PATH], name[PC5_PATH], base[PC5_PATH];
    pc5_copy(base, sizeof(base), base_of(path));
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    for (int s = 0; s < sessions && session_at + 24u * (unsigned)(s + 1) <= len; s++) {
        const uint8_t *session = m + session_at + 24u * (unsigned)s;
        int blocks = session[10];
        uint32_t tracks_at = le32(session + 20);
        for (int b = 0; b < blocks && tracks_at + 80u * (unsigned)(b + 1) <= len; b++) {
            const uint8_t *k = m + tracks_at + 80u * (unsigned)b;
            int point = k[4];
            if (point < 1 || point > 99 || disc->track_count >= PC5_DISC_TRACKS) continue;
            /* its file: the footer's name, "*.mdf" for the .mds's own name */
            uint32_t footer = le32(k + 52);
            mdf[0] = 0;
            if (footer && footer + 16 <= len) {
                uint32_t name_at = le32(m + footer);
                int wide = le32(m + footer + 4) != 0;
                if (name_at && name_at < len) {
                    size_t i = 0;
                    if (wide) {
                        for (; name_at + 2 * i + 1 < len && le16(m + name_at + 2 * i) && i < sizeof(name) - 1; i++)
                            name[i] = (char)(le16(m + name_at + 2 * i) < 128 ? le16(m + name_at + 2 * i) : '_');
                    } else {
                        for (; name_at + i < len && m[name_at + i] && i < sizeof(name) - 1; i++) name[i] = (char)m[name_at + i];
                    }
                    name[i] = 0;
                    if (name[0] == '*') {
                        char ext[16];
                        pc5_copy(ext, sizeof(ext), name + 1);
                        pc5_format(name, sizeof(name), "%s%s", base, ext);
                    }
                    beside(path, name, mdf, sizeof(mdf));
                }
            }
            if (!mdf[0]) {
                pc5_format(name, sizeof(name), "%s.mdf", base);
                if (beside(path, name, mdf, sizeof(mdf))) {
                    pc5_buf_free(&buf);
                    fail(disc->error, sizeof(disc->error), "%s's .mdf isn't beside it", base_of(path));
                    return -1;
                }
            }
            Pc5DiscTrack *t = &disc->tracks[disc->track_count++];
            memset(t, 0, sizeof(*t));
            t->number = point;
            t->file = add_file(disc, mdf);
            int mode = k[0] & 0x0f;
            t->sector_size = le16(k + 16);
            if (!t->sector_size) t->sector_size = 2048;
            t->mode = mode == 0x09 ? PC5_TRACK_AUDIO
                    : t->sector_size == 2048 ? (mode == 0x0c ? PC5_TRACK_MODE2_2048 : PC5_TRACK_MODE1_2048)
                    : t->sector_size == 2336 ? PC5_TRACK_MODE2_2336
                    : (mode == 0x0b || mode == 0x0c || mode == 0x0d) ? PC5_TRACK_MODE2_2352 : PC5_TRACK_MODE1_2352;
            t->start = le32(k + 36);
            t->offset = le64(k + 40);
            uint32_t extra = le32(k + 12);
            if (extra && extra + 8 <= len) t->length = le32(m + extra + 4);
        }
    }
    pc5_buf_free(&buf);
    if (!disc->track_count) {
        fail(disc->error, sizeof(disc->error), "%s has no tracks PC5 can read", base_of(path));
        return -1;
    }
    for (int i = 0; i < disc->track_count; i++) {
        Pc5DiscTrack *t = &disc->tracks[i];
        if (!t->length) {
            uint64_t size = file_size(disc->files[t->file]);
            t->length = size > t->offset ? (uint32_t)((size - t->offset) / t->sector_size) : 0;
            if (i + 1 < disc->track_count && disc->tracks[i + 1].start > t->start)
                t->length = disc->tracks[i + 1].start - t->start;
        }
        uint32_t end = t->start + t->length;
        if (end > disc->leadout) disc->leadout = end;
    }
    return 0;
}

/* Nero: the chunks its footer points to. DAOI/DAOX (disc at once) or ETNF/ETN2 (track at
 * once) say where each track is and its sector size; CUES/CUEX its index 1 on the disc. */
static int open_nrg(Pc5Disc *disc, const char *path)
{
    FILE *f = fopen(path, "rb");
    uint8_t tail[12];
    uint64_t size = file_size(path), at = 0;
    int v2 = 0;
    if (!f || size < 12 || fseeko(f, (off_t)(size - 12), SEEK_SET) || fread(tail, 1, 12, f) != 12) {
        if (f) fclose(f);
        fail(disc->error, sizeof(disc->error), "Can't read %s", base_of(path));
        return -1;
    }
    if (!memcmp(tail, "NER5", 4)) {
        v2 = 1;
        at = be64(tail + 4);
    } else if (!memcmp(tail + 4, "NERO", 4)) {
        at = be32(tail + 8);
    } else {
        fclose(f);
        fail(disc->error, sizeof(disc->error), "%s isn't a Nero image PC5 can read", base_of(path));
        return -1;
    }
    int file = add_file(disc, path);
    uint32_t cue_starts[PC5_DISC_TRACKS + 1] = { 0 };
    int have_cue = 0;
    for (int chunks = 0; chunks < 64 && at + 8 <= size; chunks++) {
        uint8_t head[8];
        if (fseeko(f, (off_t)at, SEEK_SET) || fread(head, 1, 8, f) != 8) break;
        uint32_t chunk = be32(head + 4);
        if (!memcmp(head, "END!", 4) || chunk > (16u << 20)) break;
        uint8_t *data = malloc(chunk ? chunk : 1);
        if (!data || fread(data, 1, chunk, f) != chunk) {
            free(data);
            break;
        }
        if (!memcmp(head, "CUEX", 4) || !memcmp(head, "CUES", 4)) {
            for (uint32_t i = 0; i + 8 <= chunk; i += 8) {
                int track = (data[i + 1] >> 4) * 10 + (data[i + 1] & 15), index = (data[i + 2] >> 4) * 10 + (data[i + 2] & 15);
                if (index != 1 || track < 1 || track > PC5_DISC_TRACKS) continue;
                if (!memcmp(head, "CUEX", 4)) {
                    int32_t lba = (int32_t)be32(data + i + 4);
                    cue_starts[track] = lba > 0 ? (uint32_t)lba : 0;
                } else {
                    cue_starts[track] = (uint32_t)(data[i + 5] * 60 + data[i + 6]) * 75u + data[i + 7];
                    cue_starts[track] = cue_starts[track] >= 150 ? cue_starts[track] - 150 : 0;
                }
                have_cue = 1;
            }
        } else if (!memcmp(head, "DAOI", 4) || !memcmp(head, "DAOX", 4)) {
            int wide = !memcmp(head, "DAOX", 4);
            uint32_t entry = wide ? 42 : 30;
            for (uint32_t i = 22; i + entry <= chunk && disc->track_count < PC5_DISC_TRACKS; i += entry) {
                const uint8_t *e = data + i;
                Pc5DiscTrack *t = &disc->tracks[disc->track_count++];
                memset(t, 0, sizeof(*t));
                t->number = disc->track_count;
                t->file = file;
                t->sector_size = be16(e + 12);
                int mode = e[14];
                uint64_t start = wide ? be64(e + 26) : be32(e + 22), end = wide ? be64(e + 34) : be32(e + 26);
                t->mode = mode == 0x07 || mode == 0x10 ? PC5_TRACK_AUDIO : mode == 0x00 ? PC5_TRACK_MODE1_2048
                        : mode == 0x02 ? PC5_TRACK_MODE2_2048 : mode == 0x03 ? PC5_TRACK_MODE2_2336
                        : mode == 0x06 || mode == 0x11 ? PC5_TRACK_MODE2_2352 : PC5_TRACK_MODE1_2352;
                if (!t->sector_size) t->sector_size = 2048;
                t->offset = start;
                t->length = end > start ? (uint32_t)((end - start) / t->sector_size) : 0;
            }
        } else if (!memcmp(head, "ETNF", 4) || !memcmp(head, "ETN2", 4)) {
            int wide = !memcmp(head, "ETN2", 4);
            uint32_t entry = wide ? 32 : 20;
            for (uint32_t i = 0; i + entry <= chunk && disc->track_count < PC5_DISC_TRACKS; i += entry) {
                const uint8_t *e = data + i;
                Pc5DiscTrack *t = &disc->tracks[disc->track_count++];
                memset(t, 0, sizeof(*t));
                t->number = disc->track_count;
                t->file = file;
                uint64_t offset = wide ? be64(e) : be32(e), length = wide ? be64(e + 8) : be32(e + 4);
                uint32_t mode = wide ? be32(e + 16) : be32(e + 8), lba = wide ? be32(e + 20) : be32(e + 12);
                t->mode = mode == 7 || mode == 0x10 ? PC5_TRACK_AUDIO : mode == 0 ? PC5_TRACK_MODE1_2048
                        : mode == 3 ? PC5_TRACK_MODE2_2336 : mode == 6 || mode == 0x11 ? PC5_TRACK_MODE2_2352
                        : mode == 2 ? PC5_TRACK_MODE2_2048 : PC5_TRACK_MODE1_2352;
                t->sector_size = mode == 0 || mode == 2 ? 2048 : mode == 3 ? 2336 : mode >= 0x0f ? 2448 : 2352;
                t->offset = offset;
                t->length = (uint32_t)(length / t->sector_size);
                t->start = lba;
            }
        }
        free(data);
        at += 8 + chunk;
        (void)v2;
    }
    fclose(f);
    if (!disc->track_count) {
        fail(disc->error, sizeof(disc->error), "%s has no tracks PC5 can read", base_of(path));
        return -1;
    }
    /* Where each starts on the disc: its index 1 from the cue chunk, else one after another. */
    uint32_t cursor = 0;
    for (int i = 0; i < disc->track_count; i++) {
        Pc5DiscTrack *t = &disc->tracks[i];
        if (have_cue && cue_starts[t->number]) t->start = cue_starts[t->number];
        else if (!t->start) t->start = cursor;
        cursor = t->start + t->length;
        if (cursor > disc->leadout) disc->leadout = cursor;
    }
    return 0;
}

int pc5_disc_m3u(const char *path, char discs[][PC5_PATH], int max)
{
    if (!ends_with(path, ".m3u")) {
        if (max < 1) return 0;
        pc5_copy(discs[0], PC5_PATH, path);
        return 1;
    }
    Pc5Buf buf = { 0 };
    int count = 0;
    if (pc5_read_file(path, &buf, 1u << 20) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return 0;
    }
    char *text = (char *)buf.data;
    if ((uint8_t)text[0] == 0xef && (uint8_t)text[1] == 0xbb && (uint8_t)text[2] == 0xbf) text += 3;
    for (char *line = text, *end; line && *line && count < max; line = end) {
        end = strchr(line, '\n');
        if (end) *end++ = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        while (*line == ' ' || *line == '\t') line++;
        if (!line[0] || line[0] == '#') continue;
        if (!beside(path, line, discs[count], PC5_PATH)) count++;
    }
    pc5_buf_free(&buf);
    return count;
}

int pc5_disc_open(Pc5Disc *disc, const char *path)
{
    memset(disc, 0, sizeof(*disc));
    disc->open_index = -1;
    disc->chd_hunk_at = -1;
    pc5_copy(disc->path, sizeof(disc->path), path);
    if (!pc5_is_file(path)) {
        fail(disc->error, sizeof(disc->error), "%s isn't there", base_of(path));
        return -1;
    }
    char sheet[PC5_PATH], base[PC5_PATH];
    int status;
    if (ends_with(path, ".cue")) status = open_cue(disc, path);
    else if (ends_with(path, ".ccd")) status = open_ccd(disc, path);
    else if (ends_with(path, ".mds")) status = open_mds(disc, path);
    else if (ends_with(path, ".nrg")) status = open_nrg(disc, path);
    else if (ends_with(path, ".chd")) status = pc5_chd_open(disc, path);
    else if (ends_with(path, ".img") || ends_with(path, ".bin") || ends_with(path, ".mdf")) {
        /* its sheet beside it, when there is one with its name */
        pc5_copy(base, sizeof(base), base_of(path));
        char *dot = strrchr(base, '.');
        if (dot) *dot = 0;
        static const char *const sheets[] = { ".cue", ".ccd", ".mds" };
        status = 1;
        for (size_t i = 0; i < 3 && status == 1; i++) {
            char name[PC5_PATH];
            if (!pc5_format(name, sizeof(name), "%s%s", base, sheets[i]) && !beside(path, name, sheet, sizeof(sheet)))
                status = i == 0 ? open_cue(disc, sheet) : i == 1 ? open_ccd(disc, sheet) : open_mds(disc, sheet);
        }
        if (status == 1) status = open_plain(disc, path, 0);
    } else status = open_plain(disc, path, 0);
    if (status) return -1;
    for (int i = 0; i < disc->track_count; i++)
        if (disc->tracks[i].sector_size == 2448 || disc->tracks[i].sector_size == 2368) {
            /* whole sectors with their subchannel after each: the sector's own 2352 first */
        }
    return 0;
}

void pc5_disc_close(Pc5Disc *disc)
{
    if (disc->open_file) fclose(disc->open_file);
    disc->open_file = NULL;
    disc->open_index = -1;
    if (disc->chd) pc5_chd_close(disc);
}

static FILE *source_file(Pc5Disc *disc, int index)
{
    if (disc->open_index == index && disc->open_file) return disc->open_file;
    if (disc->open_file) fclose(disc->open_file);
    disc->open_file = index >= 0 && index < disc->file_count ? fopen(disc->files[index], "rb") : NULL;
    disc->open_index = disc->open_file ? index : -1;
    return disc->open_file;
}

/* A track's sector as stored: whole (2352, from a raw file or a CHD) into raw, or as many
 * bytes as its file keeps of it. How many bytes, 0 past what its file has, -1 on error. */
static int read_stored(Pc5Disc *disc, const Pc5DiscTrack *track, uint32_t sector, uint8_t *out, size_t size)
{
    if (sector < track->start || sector >= track->start + track->length) return 0;
    uint32_t index = sector - track->start;
    if (track->source == PC5_SOURCE_CHD) {
        if (size < RAW || pc5_chd_read_frame(disc, track->chd_frame + index, out)) return -1;
        return RAW;
    }
    if (track->source != PC5_SOURCE_RAW) return -1;
    FILE *f = source_file(disc, track->file);
    uint32_t keep = track->sector_size == 2448 || track->sector_size == 2368 ? RAW : track->sector_size;
    if (!f || keep > size) return -1;
    if (fseeko(f, (off_t)(track->offset + (uint64_t)index * track->sector_size), SEEK_SET)) return 0;
    size_t got = fread(out, 1, keep, f);
    return got == keep ? (int)keep : 0;
}

int pc5_disc_read_data(Pc5Disc *disc, const Pc5DiscTrack *track, uint32_t sector, uint8_t out[2048])
{
    uint8_t raw[RAW];
    int got = read_stored(disc, track, sector, raw, sizeof(raw));
    if (got <= 0) return -1;
    size_t at = 0;
    switch (track->mode) {
    case PC5_TRACK_MODE1_2048:
    case PC5_TRACK_MODE2_2048: at = 0; break;
    case PC5_TRACK_MODE2_2336: at = 8; break;
    case PC5_TRACK_MODE1_2352: at = 16; break;
    case PC5_TRACK_MODE2_2352: at = 24; break;
    default: return -1;
    }
    if (track->source == PC5_SOURCE_RAW && track->mode != PC5_TRACK_MODE1_2352 && track->mode != PC5_TRACK_MODE2_2352 &&
        track->mode != PC5_TRACK_MODE2_2336)
        at = 0;
    if (at + DATA > (size_t)got) return -1;
    memcpy(out, raw + at, DATA);
    return 0;
}

int pc5_disc_read_audio(Pc5Disc *disc, const Pc5DiscTrack *track, uint32_t sector, uint8_t out[2352])
{
    int got = read_stored(disc, track, sector, out, RAW);
    if (got < 0) return -1;
    if (got < RAW) memset(out + (got > 0 ? got : 0), 0, (size_t)(RAW - (got > 0 ? got : 0)));
    if (track->swap)
        for (int i = 0; i + 1 < RAW; i += 2) {
            uint8_t b = out[i];
            out[i] = out[i + 1];
            out[i + 1] = b;
        }
    return 0;
}

/* ---- what Windows says of the disc --------------------------------------------------------- */

static void trim(char *text)
{
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == 0)) text[--n] = 0;
}

/* UCS-2 (big-endian, as on a disc) to UTF-8. */
static void ucs2_utf8(const uint8_t *in, size_t chars, char *out, size_t size)
{
    size_t at = 0;
    for (size_t i = 0; i < chars; i++) {
        unsigned c = (unsigned)in[2 * i] << 8 | in[2 * i + 1];
        if (!c) break;
        if (c < 0x80) {
            if (at + 1 >= size) break;
            out[at++] = (char)c;
        } else if (c < 0x800) {
            if (at + 2 >= size) break;
            out[at++] = (char)(0xc0 | c >> 6);
            out[at++] = (char)(0x80 | (c & 0x3f));
        } else {
            if (at + 3 >= size) break;
            out[at++] = (char)(0xe0 | c >> 12);
            out[at++] = (char)(0x80 | ((c >> 6) & 0x3f));
            out[at++] = (char)(0x80 | (c & 0x3f));
        }
    }
    out[at < size ? at : size - 1] = 0;
}

static int joliet(const uint8_t *d)
{
    return d[0] == 2 && d[88] == 0x25 && d[89] == 0x2f && (d[90] == 0x40 || d[90] == 0x43 || d[90] == 0x45);
}

int pc5_disc_volume(const uint8_t *descriptors, size_t count, char *label, size_t size, uint32_t *serial)
{
    const uint8_t *best = NULL;
    int best_type = 0;
    label[0] = 0;
    *serial = 0;
    /* Wine's mountmgr: the descriptor of the highest type before the set's end. */
    for (size_t i = 0; i < count; i++) {
        const uint8_t *d = descriptors + i * DATA;
        if (memcmp(d + 1, "CD001", 5)) continue;
        if (d[0] == 0xff) break;
        if (d[0] > best_type) {
            best_type = d[0];
            best = d;
        }
    }
    if (!best) return -1;
    if (joliet(best)) {
        ucs2_utf8(best + 40, 16, label, size);
    } else {
        char ascii[33];
        memcpy(ascii, best + 40, 32);
        ascii[32] = 0;
        pc5_copy(label, size, ascii);
    }
    trim(label);
    uint8_t sum[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < DATA; i += 4) {
        sum[0] = (uint8_t)(sum[0] + best[i]);
        sum[1] = (uint8_t)(sum[1] + best[i + 1]);
        sum[2] = (uint8_t)(sum[2] + best[i + 2]);
        sum[3] = (uint8_t)(sum[3] + best[i + 3]);
    }
    /* Windows NT's order (Wine's, for a program that isn't Windows 9x). */
    *serial = (uint32_t)sum[0] << 24 | (uint32_t)sum[1] << 16 | (uint32_t)sum[2] << 8 | sum[3];
    return 0;
}

/* An audio CD's serial number, as Wine's mcicda and mountmgr make it from the table of
 * contents. */
static uint32_t audio_serial(const Pc5Disc *disc)
{
    uint32_t serial = 0;
    for (int i = 0; i < disc->track_count; i++) {
        uint32_t f = disc->tracks[i].start + 150;
        serial += (f / 4500u) << 16 | ((f / 75u) % 60u) << 8 | (f % 75u);
    }
    if (disc->track_count && disc->track_count < 3) {
        uint32_t first = disc->tracks[0].start + 150, magic = first % 75u;
        serial += magic + (disc->leadout + 150 - first);
    }
    return serial;
}

/* UDF (a DVD, which Wine reads by UDF before ISO 9660): its label from the primary volume
 * descriptor the anchor points to, its serial from the file set descriptor, as Wine's mountmgr. */
static int udf_volume(Pc5Disc *disc, const Pc5DiscTrack *track, char *label, size_t size, uint32_t *serial)
{
    uint8_t s[DATA];
    const uint32_t anchors[] = { 256, track->length ? track->length - 1 : 0, track->length > 257 ? track->length - 257 : 0, 512 };
    uint32_t pvd_at = 0;
    for (size_t i = 0; i < 4 && !pvd_at; i++) {
        if (pc5_disc_read_data(disc, track, track->start + anchors[i], s) || s[0] != 2 || s[1] != 0) continue;
        uint32_t at = le32(s + 20);
        if (pc5_disc_read_data(disc, track, track->start + at, s) || s[0] != 1 || s[1] != 0) return -1;
        pvd_at = at;
    }
    if (!pvd_at) return -1;
    /* the label: a d-string of 32 bytes at 24, 8 or 16 bits a character */
    if (s[24] == 8) {
        size_t n = s[24 + 31];
        if (n > 31) n = 31;
        char text[32];
        memcpy(text, s + 25, n ? n - 1 : 0);
        text[n ? n - 1 : 0] = 0;
        pc5_copy(label, size, text);
    } else if (s[24] == 16) {
        size_t n = s[24 + 31];
        ucs2_utf8(s + 25, n > 1 ? (n - 1) / 2 : 0, label, size);
    }
    trim(label);
    /* the file set descriptor: in the partition the partition descriptor after the PVD says */
    uint32_t fsd = 257;
    for (uint32_t i = pvd_at + 1; i < pvd_at + 64; i++) {
        if (pc5_disc_read_data(disc, track, track->start + i, s)) break;
        if (s[0] == 8 && s[1] == 0) break;
        if (s[0] == 5 && s[1] == 0) {
            uint32_t start = le32(s + 188), length = le32(s + 192);
            for (uint32_t j = start; j < start + length && j < start + 4096; j++)
                if (!pc5_disc_read_data(disc, track, track->start + j, s) && s[0] == 0 && s[1] == 1) {
                    fsd = j;
                    break;
                }
            break;
        }
    }
    if (pc5_disc_read_data(disc, track, track->start + fsd, s)) return -1;
    uint8_t sum[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < DATA; i += 4)
        for (int k = 0; k < 4; k++) sum[k] = (uint8_t)(sum[k] + s[i + k]);
    *serial = (uint32_t)sum[3] << 24 | (uint32_t)sum[2] << 16 | (uint32_t)sum[1] << 8 | sum[0];
    return 0;
}

/* ---- the data track's files (ISO 9660, Joliet names when it has them) -------------------- */

typedef struct Entry {
    char *path;              /* relative, UTF-8, '/' between */
    uint32_t lba;
    uint64_t size;
    int dir;
    int extents;             /* a file in several extents: this one and the next extents-1 */
} Entry;

typedef struct Decoder Decoder;

typedef struct Pc5DiscWork {
    Entry *entries;
    int count, cap, next;
    uint64_t copied;
    FILE *out;
    const Pc5DiscTrack *data;
    int joliet;
    char label[64];
    uint32_t serial;
    uint64_t data_bytes;
    /* audio */
    int track;               /* the audio track being written */
    uint32_t frame;          /* of it */
    uint32_t audio_frames;   /* written before it */
    uint8_t frames[RAW * 75]; /* a second of CD audio being written */
    FILE *audio;
    Decoder *decoder;
    char toc[8192];
    size_t toc_len;
} Pc5DiscWork;

static void work_free(Pc5DiscWork *w)
{
    if (!w) return;
    for (int i = 0; i < w->count; i++) free(w->entries[i].path);
    free(w->entries);
    if (w->out) fclose(w->out);
    if (w->audio) fclose(w->audio);
    pc5_free(w);
}

static int add_entry(Pc5DiscWork *w, const char *path, uint32_t lba, uint64_t size, int dir)
{
    if (w->count >= 400000) return -1;
    if (w->count == w->cap) {
        int cap = w->cap ? w->cap * 2 : 256;
        Entry *grown = realloc(w->entries, sizeof(*grown) * (size_t)cap);
        if (!grown) return -1;
        w->entries = grown;
        w->cap = cap;
    }
    Entry *e = &w->entries[w->count];
    e->path = strdup(path);
    if (!e->path) return -1;
    e->lba = lba;
    e->size = size;
    e->dir = dir;
    e->extents = 1;
    w->count++;
    return 0;
}

/* A sector of the data track by its address on the disc (one relative to the track, as some
 * images keep a later session's, when it is before the track). */
static int data_sector(Pc5Disc *disc, const Pc5DiscTrack *track, uint32_t lba, uint8_t out[2048])
{
    if (lba < track->start) lba += track->start;
    return pc5_disc_read_data(disc, track, lba, out);
}

/* A record's name: Joliet's UCS-2, or ISO 9660's d-characters, without ";1" and a lone "." at
 * the end. "" for "." and "..". Names that can't be on the console's file system are kept
 * apart with '_'. */
static void record_name(const uint8_t *r, int is_joliet, char *out, size_t size)
{
    int n = r[32];
    const uint8_t *name = r + 33;
    out[0] = 0;
    if (n == 1 && (name[0] == 0 || name[0] == 1)) return;
    if (is_joliet) ucs2_utf8(name, (size_t)n / 2, out, size);
    else {
        size_t len = (size_t)n < size - 1 ? (size_t)n : size - 1;
        memcpy(out, name, len);
        out[len] = 0;
    }
    char *semi = strrchr(out, ';');
    if (semi) *semi = 0;
    size_t len = strlen(out);
    if (len > 1 && out[len - 1] == '.') out[--len] = 0;
    for (char *p = out; *p; p++)
        if (*p == '/' || *p == '\\' || (unsigned char)*p < 0x20) *p = '_';
    if (!strcmp(out, ".") || !strcmp(out, "..")) pc5_copy(out, size, "_");
}

static int walk_directory(Pc5Disc *disc, Pc5DiscWork *w, uint32_t lba, uint32_t size, const char *path, int depth)
{
    uint8_t sector[DATA];
    if (depth > 32) return 0;
    uint32_t sectors = (size + DATA - 1) / DATA;
    if (sectors > 4096) sectors = 4096;
    for (uint32_t s = 0; s < sectors; s++) {
        if (data_sector(disc, w->data, lba + s, sector)) return -1;
        for (uint32_t at = 0; at < DATA;) {
            const uint8_t *r = sector + at;
            if (!r[0]) break;   /* the rest of the sector is empty */
            if (at + r[0] > DATA || r[0] < 34) break;
            char name[512], child[PC5_PATH];
            record_name(r, w->joliet, name, sizeof(name));
            uint32_t extent = le32(r + 2), length = le32(r + 10);
            int flags = r[25];
            at += r[0];
            if (!name[0]) continue;
            if (path[0] ? pc5_format(child, sizeof(child), "%s/%s", path, name) : pc5_format(child, sizeof(child), "%s", name))
                continue;
            if (flags & 0x02) {
                if (add_entry(w, child, extent, 0, 1) || walk_directory(disc, w, extent, length, child, depth + 1)) return -1;
            } else {
                /* a file in several extents: its records follow one another, the last without 0x80 */
                if (w->count && !strcmp(w->entries[w->count - 1].path, child) && !w->entries[w->count - 1].dir) {
                    Entry *prev = &w->entries[w->count - 1];
                    (void)prev;
                }
                if (add_entry(w, child, extent, length, 0)) return -1;
                w->data_bytes += length;
            }
        }
    }
    return 0;
}

/* The descriptors, label, serial and files of the data track. */
static int read_volume(Pc5Disc *disc, Pc5DiscWork *w, char *error, size_t size)
{
    uint8_t *descriptors = pc5_alloc((size_t)DATA * 32);
    size_t count = 0;
    int udf = 0;
    if (!descriptors) return -1;
    for (uint32_t i = 16; i < 48; i++) {
        uint8_t *d = descriptors + count * DATA;
        if (pc5_disc_read_data(disc, w->data, w->data->start + i, d)) break;
        if (!memcmp(d + 1, "BEA01", 5)) udf = 1;
        if (!memcmp(d + 1, "CD001", 5)) {
            count++;
            if (d[0] == 0xff) break;
        } else if (count && memcmp(d + 1, "BEA01", 5) && memcmp(d + 1, "NSR0", 4) && memcmp(d + 1, "TEA01", 5)) {
            break;
        }
    }
    const uint8_t *primary = NULL, *jol = NULL;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *d = descriptors + i * DATA;
        if (d[0] == 1 && !primary) primary = d;
        if (joliet(d) && !jol) jol = d;
    }
    if (udf && !udf_volume(disc, w->data, w->label, sizeof(w->label), &w->serial)) {
        /* labelled as Wine labels a UDF disc */
    } else if (pc5_disc_volume(descriptors, count, w->label, sizeof(w->label), &w->serial)) {
        pc5_free(descriptors);
        fail(error, size, "The disc's data track has no ISO 9660 file system PC5 can read");
        return -1;
    }
    const uint8_t *use = jol ? jol : primary;
    if (!use) {
        pc5_free(descriptors);
        fail(error, size, "The disc's data track has no ISO 9660 file system PC5 can read (a UDF-only disc)");
        return -1;
    }
    w->joliet = use == jol;
    const uint8_t *root = use + 156;
    uint32_t lba = le32(root + 2), length = le32(root + 10);
    pc5_free(descriptors);
    if (walk_directory(disc, w, lba, length, "", 0)) {
        fail(error, size, "Can't read the disc's folders (sector %u)", (unsigned)lba);
        return -1;
    }
    return 0;
}

/* ---- audio tracks as CD audio ------------------------------------------------------------- */

enum { DECODE_FRAMES = 4096 };

struct Decoder {
    Pc5DiscSource source;
    FILE *wav;
    uint32_t wav_left;       /* bytes of samples */
    int wav_bits, wav_float, wav_block;
    stb_vorbis *ogg;
    drmp3 *mp3;
    drflac *flac;
    FILE *flac_file;
    uint32_t rate;
    int channels;
    int16_t in[DECODE_FRAMES * 2];
    int16_t wide[DECODE_FRAMES * 8]; /* a read's frames, all its channels */
    uint8_t raw[DECODE_FRAMES * 32]; /* a WAV read's bytes */
    uint32_t in_count, in_at;
    double position;         /* between cur and next, for the resampling */
    int16_t cur[2], next[2];
    int primed, tail;        /* both read; the input's last frame is in cur */
    int ended;
};

static size_t flac_read(void *user, void *out, size_t bytes) { return fread(out, 1, bytes, (FILE *)user); }
static drflac_bool32 flac_seek(void *user, int offset, drflac_seek_origin origin)
{
    int whence = origin == DRFLAC_SEEK_SET ? SEEK_SET : origin == DRFLAC_SEEK_CUR ? SEEK_CUR : SEEK_END;
    return fseek((FILE *)user, offset, whence) == 0;
}
static drflac_bool32 flac_tell(void *user, drflac_int64 *at)
{
    long here = ftell((FILE *)user);
    if (here < 0) return 0;
    *at = here;
    return 1;
}

static void decoder_free(Decoder *d)
{
    if (!d) return;
    if (d->wav) fclose(d->wav);
    if (d->ogg) stb_vorbis_close(d->ogg);
    if (d->mp3) {
        drmp3_uninit(d->mp3);
        free(d->mp3);
    }
    if (d->flac) drflac_close(d->flac);
    if (d->flac_file) fclose(d->flac_file);
    free(d);
}

static Decoder *decoder_open(const char *path, Pc5DiscSource source)
{
    Decoder *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->source = source;
    if (source == PC5_SOURCE_WAV) {
        uint8_t h[12], chunk[8];
        d->wav = fopen(path, "rb");
        if (!d->wav || fread(h, 1, 12, d->wav) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) goto fail;
        while (fread(chunk, 1, 8, d->wav) == 8) {
            uint32_t size = le32(chunk + 4);
            if (!memcmp(chunk, "fmt ", 4)) {
                uint8_t fmt[16];
                if (size < 16 || fread(fmt, 1, 16, d->wav) != 16) goto fail;
                int tag = le16(fmt);
                d->channels = le16(fmt + 2);
                d->rate = le32(fmt + 4);
                d->wav_block = le16(fmt + 12);
                d->wav_bits = le16(fmt + 14);
                if (tag == 0xfffe && size >= 26) {
                    uint8_t ext[10];
                    if (fread(ext, 1, 10, d->wav) != 10) goto fail;
                    tag = le16(ext + 8);
                    size -= 10;
                }
                d->wav_float = tag == 3;
                if ((tag != 1 && tag != 3) || fseek(d->wav, (long)(size - 16 + (size & 1)), SEEK_CUR)) goto fail;
            } else if (!memcmp(chunk, "data", 4)) {
                d->wav_left = size;
                break;
            } else if (fseek(d->wav, (long)(size + (size & 1)), SEEK_CUR)) {
                goto fail;
            }
        }
        if (!d->rate || d->channels < 1 || !d->wav_block || !d->wav_left) goto fail;
    } else if (source == PC5_SOURCE_OGG) {
        int err = 0;
        d->ogg = stb_vorbis_open_filename(path, &err, NULL);
        if (!d->ogg) goto fail;
        stb_vorbis_info info = stb_vorbis_get_info(d->ogg);
        d->rate = info.sample_rate;
        d->channels = 2;   /* stb_vorbis mixes to the channels asked for */
    } else if (source == PC5_SOURCE_MP3) {
        d->mp3 = malloc(sizeof(*d->mp3));
        if (!d->mp3 || !drmp3_init_file(d->mp3, path, NULL)) {
            free(d->mp3);
            d->mp3 = NULL;
            goto fail;
        }
        d->rate = d->mp3->sampleRate;
        d->channels = (int)d->mp3->channels;
    } else if (source == PC5_SOURCE_FLAC) {
        d->flac_file = fopen(path, "rb");
        if (!d->flac_file) goto fail;
        d->flac = drflac_open(flac_read, flac_seek, flac_tell, d->flac_file, NULL);
        if (!d->flac) goto fail;
        d->rate = d->flac->sampleRate;
        d->channels = d->flac->channels;
    } else {
        goto fail;
    }
    if (!d->rate || d->channels < 1) goto fail;
    return d;
fail:
    decoder_free(d);
    return NULL;
}

static int16_t clamp16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

/* Up to max frames of the file's own rate, as 16-bit stereo: how many, 0 at its end. */
static uint32_t decoder_pull(Decoder *d, int16_t *out, uint32_t max)
{
    if (d->source == PC5_SOURCE_OGG) {
        int got = stb_vorbis_get_samples_short_interleaved(d->ogg, 2, out, (int)max * 2);
        return got > 0 ? (uint32_t)got : 0;
    }
    int16_t *mixed = out;
    int16_t *wide = d->wide;
    uint32_t got = 0;
    int ch = d->channels > 8 ? 8 : d->channels;
    if (max > DECODE_FRAMES) max = DECODE_FRAMES;
    if (d->source == PC5_SOURCE_MP3) {
        if (d->channels > 2) return 0;
        got = (uint32_t)drmp3_read_pcm_frames_s16(d->mp3, max, wide);
    } else if (d->source == PC5_SOURCE_FLAC) {
        if (d->channels > 8) return 0;
        got = (uint32_t)drflac_read_pcm_frames_s16(d->flac, max, wide);
    } else {
        uint8_t *raw = d->raw;
        uint32_t frames = max, block = (uint32_t)d->wav_block;
        if (block * frames > sizeof(d->raw)) frames = (uint32_t)(sizeof(d->raw) / block);
        if (frames * block > d->wav_left) frames = d->wav_left / block;
        if (!frames) return 0;
        size_t bytes = fread(raw, 1, (size_t)frames * block, d->wav);
        frames = (uint32_t)(bytes / block);
        d->wav_left -= frames * block;
        int bytes_per = d->wav_bits / 8;
        for (uint32_t f = 0; f < frames; f++)
            for (int c = 0; c < ch; c++) {
                const uint8_t *s = raw + (size_t)f * block + (size_t)c * (size_t)bytes_per;
                int32_t v;
                if (d->wav_float && d->wav_bits == 32) {
                    float x;
                    memcpy(&x, s, 4);
                    v = (int32_t)(x * 32767.0f);
                } else if (d->wav_bits == 8) v = ((int32_t)s[0] - 128) << 8;
                else if (d->wav_bits == 16) v = (int16_t)le16(s);
                else if (d->wav_bits == 24) v = (int32_t)((uint32_t)s[0] << 8 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 24) >> 16;
                else if (d->wav_bits == 32) v = (int32_t)le32(s) >> 16;
                else v = 0;
                wide[f * (uint32_t)ch + (uint32_t)c] = clamp16(v);
            }
        got = frames;
    }
    for (uint32_t f = 0; f < got; f++) {
        if (ch == 1) {
            mixed[2 * f] = mixed[2 * f + 1] = wide[f];
        } else if (ch == 2) {
            mixed[2 * f] = wide[2 * f];
            mixed[2 * f + 1] = wide[2 * f + 1];
        } else {
            /* more channels: front left and right */
            mixed[2 * f] = wide[f * (uint32_t)ch];
            mixed[2 * f + 1] = wide[f * (uint32_t)ch + 1];
        }
    }
    return got;
}

/* One frame of the input, the next one each call; 0 at its end. */
static int decoder_next(Decoder *d, int16_t frame[2])
{
    if (d->in_at >= d->in_count) {
        if (d->ended) return 0;
        d->in_count = decoder_pull(d, d->in, DECODE_FRAMES);
        d->in_at = 0;
        if (!d->in_count) {
            d->ended = 1;
            return 0;
        }
    }
    frame[0] = d->in[2 * d->in_at];
    frame[1] = d->in[2 * d->in_at + 1];
    d->in_at++;
    return 1;
}

/* count stereo samples at 44.1 kHz (linear between the file's own when its rate is another):
 * how many before its end, the rest silent. */
static uint32_t decoder_read(Decoder *d, int16_t *out, uint32_t count)
{
    uint32_t made = 0;
    if (d->rate == AUDIO_RATE) {
        for (; made < count; made++)
            if (!decoder_next(d, out + 2 * made)) break;
    } else {
        double step = (double)d->rate / AUDIO_RATE;
        if (!d->primed) {
            d->primed = 1;
            if (!decoder_next(d, d->cur)) d->ended = 2;
            else if (!decoder_next(d, d->next)) {
                d->next[0] = d->cur[0];
                d->next[1] = d->cur[1];
                d->tail = 1;
            }
        }
        for (; made < count && d->ended != 2; made++) {
            double t = d->position;
            out[2 * made] = (int16_t)(d->cur[0] + (d->next[0] - d->cur[0]) * t);
            out[2 * made + 1] = (int16_t)(d->cur[1] + (d->next[1] - d->cur[1]) * t);
            d->position += step;
            while (d->position >= 1.0 && d->ended != 2) {
                d->position -= 1.0;
                if (d->tail) {
                    d->ended = 2;
                    break;
                }
                d->cur[0] = d->next[0];
                d->cur[1] = d->next[1];
                if (!decoder_next(d, d->next)) {
                    d->next[0] = d->cur[0];
                    d->next[1] = d->cur[1];
                    d->tail = 1;
                }
            }
        }
    }
    if (made < count) memset(out + 2 * made, 0, (size_t)(count - made) * 4);
    return made;
}

static void le_samples(int16_t *samples, uint32_t count)
{
    uint8_t *b = (uint8_t *)samples;
    for (uint32_t i = 0; i < count; i++) {
        uint16_t v = (uint16_t)samples[i];
        b[2 * i] = (uint8_t)v;
        b[2 * i + 1] = (uint8_t)(v >> 8);
    }
}

/* ---- making a disc ready ------------------------------------------------------------------ */

enum { STAGE_OPEN, STAGE_FILES, STAGE_AUDIO, STAGE_FINISH, STAGE_NEXT };
#define DISC_STAMP_VERSION "pc5-disc 1"

static int disc_dir(const char *root, const char *prefix, char *out, size_t size)
{
    return pc5_format(out, size, "%s/prefixes/%s/pc5/disc", root, prefix);
}

static int read_number(const char *path)
{
    Pc5Buf buf = { 0 };
    int n = 0;
    if (!pc5_read_file(path, &buf, 64) && !pc5_buf_terminate(&buf)) n = atoi((char *)buf.data);
    pc5_buf_free(&buf);
    return n;
}

/* Where disc n (1 the first) is kept: "drive" when it is in the drive, else "slot<n>". */
static int slot_path(const char *root, const char *prefix, int n, char *out, size_t size)
{
    char dir[PC5_PATH], drive[PC5_PATH];
    if (disc_dir(root, prefix, dir, sizeof(dir)) || pc5_format(drive, sizeof(drive), "%s/drive/slot.txt", dir)) return -1;
    if (read_number(drive) == n) return pc5_format(out, size, "%s/drive", dir);
    return pc5_format(out, size, "%s/slot%d", dir, n);
}

static int remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) {
        if (unlink(path)) {
            chmod(path, 0644);
            return unlink(path);
        }
        return 0;
    }
    DIR *d = opendir(path);
    struct dirent *e;
    int status = 0;
    if (!d) return -1;
    while ((e = readdir(d))) {
        char child[PC5_PATH];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (pc5_join(child, sizeof(child), path, e->d_name) || remove_tree(child)) status = -1;
    }
    closedir(d);
    if (rmdir(path)) status = -1;
    return status;
}

/* What a disc is made from (each file's name, size and time): a disc made from the same is
 * ready. */
static int disc_stamp(const char *image, Pc5Buf *out)
{
    Pc5Disc *disc = pc5_alloc(sizeof(*disc));
    struct stat st;
    if (!disc) return -1;
    int failed = pc5_buf_printf(out, "%s\n%s\n", DISC_STAMP_VERSION, image);
    if (!stat(image, &st)) failed |= pc5_buf_printf(out, "%lld %lld\n", (long long)st.st_size, (long long)st.st_mtime);
    if (!pc5_disc_open(disc, image))
        for (int i = 0; i < disc->file_count; i++)
            if (!stat(disc->files[i], &st))
                failed |= pc5_buf_printf(out, "%s %lld %lld\n", base_of(disc->files[i]), (long long)st.st_size,
                                         (long long)st.st_mtime);
    pc5_disc_close(disc);
    pc5_free(disc);
    return failed ? -1 : 0;
}

static int disc_ready(const char *root, const char *prefix, int n, const char *image)
{
    char slot[PC5_PATH], path[PC5_PATH];
    Pc5Buf want = { 0 }, have = { 0 };
    int ready = 0;
    if (!slot_path(root, prefix, n, slot, sizeof(slot)) && !pc5_join(path, sizeof(path), slot, "stamp.txt") &&
        !disc_stamp(image, &want) && !pc5_read_file(path, &have, 1u << 20))
        ready = have.len == want.len && !memcmp(have.data, want.data, want.len);
    pc5_buf_free(&want);
    pc5_buf_free(&have);
    return ready;
}

static int chosen_discs(const char *root, const char *prefix, const char *game_dir, char discs[][PC5_PATH], int max)
{
    Pc5DiscChoice choice;
    char image[PC5_PATH];
    pc5_disc_choice_load(root, prefix, &choice);
    if (!choice.image[0] || pc5_join(image, sizeof(image), game_dir, choice.image)) return 0;
    return pc5_disc_m3u(image, discs, max);
}

int pc5_disc_begin(Pc5DiscJob *job, const char *root, const char *prefix, const char *game_dir)
{
    memset(job, 0, sizeof(*job));
    pc5_copy(job->root, sizeof(job->root), root);
    pc5_copy(job->prefix, sizeof(job->prefix), prefix);
    pc5_copy(job->game_dir, sizeof(job->game_dir), game_dir);
    job->disc_count = chosen_discs(root, prefix, game_dir, job->discs, PC5_DISC_MAX);
    if (!job->disc_count) {
        Pc5DiscChoice choice;
        pc5_disc_choice_load(root, prefix, &choice);
        if (choice.image[0]) {
            fail(job->error, sizeof(job->error), "The disc image %s isn't in the game's folder any more, or lists no disc",
                 choice.image);
            return -1;
        }
        return 0;
    }
    job->at = 0;
    while (job->at < job->disc_count && disc_ready(root, prefix, job->at + 1, job->discs[job->at])) job->at++;
    if (job->at >= job->disc_count) return 0;
    job->stage = STAGE_OPEN;
    return 1;
}

static int toc_line(Pc5DiscWork *w, const char *format, ...) __attribute__((format(printf, 2, 3)));
static int toc_line(Pc5DiscWork *w, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(w->toc + w->toc_len, sizeof(w->toc) - w->toc_len, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof(w->toc) - w->toc_len) return -1;
    w->toc_len += (size_t)n;
    return 0;
}

static int stage_open(Pc5DiscJob *job)
{
    const char *image = job->discs[job->at];
    char path[PC5_PATH];
    if (pc5_disc_open(&job->disc, image)) {
        pc5_copy(job->error, sizeof(job->error), job->disc.error);
        return -1;
    }
    job->open = 1;
    job->work = pc5_alloc(sizeof(*job->work));
    if (!job->work) return -1;
    Pc5DiscWork *w = job->work;
    if (slot_path(job->root, job->prefix, job->at + 1, job->slot, sizeof(job->slot))) return -1;
    remove_tree(job->slot);
    if (pc5_join(path, sizeof(path), job->slot, "data") || pc5_mkdirs(path)) {
        fail(job->error, sizeof(job->error), "Can't make %s", job->slot);
        return -1;
    }
    for (int i = 0; i < job->disc.track_count && !w->data; i++)
        if (job->disc.tracks[i].mode != PC5_TRACK_AUDIO) w->data = &job->disc.tracks[i];
    if (w->data && read_volume(&job->disc, w, job->error, sizeof(job->error))) return -1;
    if (!w->data) {
        pc5_copy(w->label, sizeof(w->label), "Audio CD");
        w->serial = audio_serial(&job->disc);
    }
    /* the table of contents: its tracks, and where each audio track is in audio.raw */
    uint32_t audio_frames = 0;
    uint64_t total = w->data_bytes;
    toc_line(w, "# PC5: disc %d of %d, %s\nfirst %d\nlast %d\nleadout %u\n", job->at + 1, job->disc_count, base_of(image),
             job->disc.tracks[0].number, job->disc.tracks[job->disc.track_count - 1].number, (unsigned)job->disc.leadout);
    for (int i = 0; i < job->disc.track_count; i++) {
        const Pc5DiscTrack *t = &job->disc.tracks[i];
        int audio = t->mode == PC5_TRACK_AUDIO;
        toc_line(w, "track %d %s %u %u %u\n", t->number, audio ? "audio" : "data", (unsigned)t->start, (unsigned)t->length,
                 audio ? (unsigned)audio_frames : 0u);
        if (audio) audio_frames += t->length;
    }
    total += (uint64_t)audio_frames * RAW;
    job->total += total;
    uint64_t free_bytes;
    if (!pc5_free_bytes(job->slot, &free_bytes) && free_bytes < total + (64u << 20)) {
        char need[32], have[32];
        pc5_size_text(total, need, sizeof(need));
        pc5_size_text(free_bytes, have, sizeof(have));
        fail(job->error, sizeof(job->error), "The disc needs %s free where PC5 keeps it, and %s is", need, have);
        return -1;
    }
    w->track = 0;
    return 0;
}

/* Files, a few megabytes at a time. */
static int stage_files(Pc5DiscJob *job, uint64_t until)
{
    Pc5DiscWork *w = job->work;
    uint8_t sector[DATA];
    char path[PC5_PATH];
    while (w->next < w->count) {
        Entry *e = &w->entries[w->next];
        if (pc5_format(path, sizeof(path), "%s/data/%s", job->slot, e->path)) {
            w->next++;
            continue;
        }
        if (e->dir) {
            pc5_mkdirs(path);
            w->next++;
            continue;
        }
        if (!w->out) {
            /* the next extent of a file in several goes on after the first */
            int more = w->next > 0 && !w->entries[w->next - 1].dir && !strcmp(w->entries[w->next - 1].path, e->path);
            char dir[PC5_PATH];
            dir_of(path, dir, sizeof(dir));
            pc5_mkdirs(dir);
            w->out = fopen(path, more ? "ab" : "wb");
            if (!w->out) {
                fail(job->error, sizeof(job->error), "Can't write the disc's file %s", e->path);
                return -1;
            }
            w->copied = 0;
        }
        while (w->copied < e->size) {
            uint32_t s = (uint32_t)(w->copied / DATA);
            if (data_sector(&job->disc, w->data, e->lba + s, sector)) {
                fail(job->error, sizeof(job->error), "Can't read the disc's file %s (sector %u)", e->path, (unsigned)(e->lba + s));
                return -1;
            }
            size_t n = e->size - w->copied < DATA ? (size_t)(e->size - w->copied) : DATA;
            if (fwrite(sector, 1, n, w->out) != n) {
                fail(job->error, sizeof(job->error), "Can't write the disc's file %s (is the drive full?)", e->path);
                return -1;
            }
            w->copied += n;
            job->done += n;
            if ((w->copied & ((1u << 20) - 1)) == 0 && now_ms() >= until) return 0;
        }
        if (fclose(w->out)) {
            w->out = NULL;
            fail(job->error, sizeof(job->error), "Can't write the disc's file %s", e->path);
            return -1;
        }
        w->out = NULL;
        int last_extent = w->next + 1 >= w->count || strcmp(w->entries[w->next + 1].path, e->path);
        if (last_extent) chmod(path, 0444);   /* read-only, as on a disc */
        w->next++;
        if (now_ms() >= until) return 0;
    }
    return 1;
}

/* Audio tracks, a few seconds of music at a time. */
static int stage_audio(Pc5DiscJob *job, uint64_t until)
{
    Pc5DiscWork *w = job->work;
    char path[PC5_PATH];
    if (!w->audio) {
        if (pc5_join(path, sizeof(path), job->slot, "audio.raw") || !(w->audio = fopen(path, "wb"))) {
            fail(job->error, sizeof(job->error), "Can't write the disc's audio");
            return -1;
        }
    }
    uint8_t *frames = w->frames;
    while (w->track < job->disc.track_count) {
        const Pc5DiscTrack *t = &job->disc.tracks[w->track];
        if (t->mode != PC5_TRACK_AUDIO) {
            w->track++;
            continue;
        }
        if (t->source != PC5_SOURCE_RAW && t->source != PC5_SOURCE_CHD && !w->decoder) {
            w->decoder = decoder_open(job->disc.files[t->file], t->source);
            if (!w->decoder) {
                fail(job->error, sizeof(job->error), "Can't read the audio file %s", base_of(job->disc.files[t->file]));
                return -1;
            }
            /* its index 1 later in the file: what comes before is skipped */
            uint32_t skip = (uint32_t)(t->offset / RAW) * FRAME_SAMPLES;
            for (uint32_t done = 0; done < skip;) {
                uint32_t n = skip - done < RAW * 75 / 4 ? skip - done : RAW * 75 / 4;
                decoder_read(w->decoder, (int16_t *)frames, n);
                done += n;
            }
        }
        while (w->frame < t->length) {
            uint32_t n = t->length - w->frame < 75 ? t->length - w->frame : 75;
            if (t->source == PC5_SOURCE_RAW || t->source == PC5_SOURCE_CHD) {
                for (uint32_t i = 0; i < n; i++)
                    if (pc5_disc_read_audio(&job->disc, t, t->start + w->frame + i, frames + (size_t)i * RAW))
                        memset(frames + (size_t)i * RAW, 0, RAW);
            } else {
                decoder_read(w->decoder, (int16_t *)frames, n * FRAME_SAMPLES);
                le_samples((int16_t *)frames, n * FRAME_SAMPLES * 2);
            }
            if (fwrite(frames, RAW, n, w->audio) != n) {
                fail(job->error, sizeof(job->error), "Can't write the disc's audio (is the drive full?)");
                return -1;
            }
            w->frame += n;
            job->done += (uint64_t)n * RAW;
            if (now_ms() >= until) return 0;
        }
        decoder_free(w->decoder);
        w->decoder = NULL;
        w->frame = 0;
        w->track++;
    }
    if (fclose(w->audio)) {
        w->audio = NULL;
        fail(job->error, sizeof(job->error), "Can't write the disc's audio");
        return -1;
    }
    w->audio = NULL;
    return 1;
}

static int stage_finish(Pc5DiscJob *job)
{
    Pc5DiscWork *w = job->work;
    char path[PC5_PATH], text[128];
    Pc5Buf stamp = { 0 };
    uint64_t size = w->data_bytes;
    int failed = pc5_join(path, sizeof(path), job->slot, "toc.txt") || pc5_write_file(path, w->toc, w->toc_len);
    failed |= pc5_join(path, sizeof(path), job->slot, "label.txt") || pc5_write_file(path, w->label, strlen(w->label));
    snprintf(text, sizeof(text), "%08x\n", (unsigned)w->serial);
    failed |= pc5_join(path, sizeof(path), job->slot, "serial.txt") || pc5_write_file(path, text, strlen(text));
    snprintf(text, sizeof(text), "%llu\n", (unsigned long long)size);
    failed |= pc5_join(path, sizeof(path), job->slot, "size.txt") || pc5_write_file(path, text, strlen(text));
    snprintf(text, sizeof(text), "%d\n", job->at + 1);
    failed |= pc5_join(path, sizeof(path), job->slot, "slot.txt") || pc5_write_file(path, text, strlen(text));
    /* last: the stamp says it is ready */
    failed |= disc_stamp(job->discs[job->at], &stamp) || pc5_join(path, sizeof(path), job->slot, "stamp.txt") ||
              pc5_write_file(path, stamp.data, stamp.len);
    pc5_buf_free(&stamp);
    if (failed) fail(job->error, sizeof(job->error), "Can't write the disc's table of contents");
    return failed ? -1 : 0;
}

int pc5_disc_step(Pc5DiscJob *job, int budget_ms)
{
    uint64_t until = now_ms() + (uint64_t)(budget_ms > 0 ? budget_ms : 1);
    for (;;) {
        int r;
        switch (job->stage) {
        case STAGE_OPEN:
            if (stage_open(job)) return -1;
            job->stage = STAGE_FILES;
            break;
        case STAGE_FILES:
            r = stage_files(job, until);
            if (r < 0) return -1;
            if (!r) return 0;
            job->stage = STAGE_AUDIO;
            break;
        case STAGE_AUDIO:
            r = stage_audio(job, until);
            if (r < 0) return -1;
            if (!r) return 0;
            job->stage = STAGE_FINISH;
            break;
        case STAGE_FINISH:
            if (stage_finish(job)) return -1;
            job->stage = STAGE_NEXT;
            break;
        default:
            if (job->work) {
                decoder_free(job->work->decoder);
                work_free(job->work);
                job->work = NULL;
            }
            if (job->open) pc5_disc_close(&job->disc);
            job->open = 0;
            do job->at++;
            while (job->at < job->disc_count && disc_ready(job->root, job->prefix, job->at + 1, job->discs[job->at]));
            if (job->at >= job->disc_count) {
                char dir[PC5_PATH], path[PC5_PATH], text[16];
                snprintf(text, sizeof(text), "%d\n", job->disc_count);
                if (!disc_dir(job->root, job->prefix, dir, sizeof(dir)) && !pc5_join(path, sizeof(path), dir, "count.txt"))
                    pc5_write_file(path, text, strlen(text));
                return 1;
            }
            job->stage = STAGE_OPEN;
            break;
        }
        if (now_ms() >= until) return 0;
    }
}

void pc5_disc_end(Pc5DiscJob *job)
{
    if (job->work) {
        decoder_free(job->work->decoder);
        work_free(job->work);
        job->work = NULL;
    }
    if (job->open) pc5_disc_close(&job->disc);
    job->open = 0;
}

int pc5_disc_prepare(const char *root, const char *prefix, const char *game_dir, char *error, size_t size)
{
    Pc5DiscJob *job = pc5_alloc(sizeof(*job));
    if (!job) return -1;
    int r = pc5_disc_begin(job, root, prefix, game_dir);
    while (r == 1) {
        int s = pc5_disc_step(job, 1000);
        if (s < 0) r = -1;
        else if (s == 1) break;
    }
    if (r < 0) pc5_copy(error, size, job->error);
    pc5_disc_end(job);
    pc5_free(job);
    return r;
}

/* ---- the game's drive ---------------------------------------------------------------------- */

#define LINK_TABLE ".pw-symlinks"

/* The dosdevices link table without the drive PC5 gave (its target in the disc folder), and
 * the letter for it: the one it had, else D: or the first after it no other link uses. */
static int drive_links(const char *dosdevices, const char *target_dir, Pc5Buf *kept, char *letter)
{
    char table[PC5_PATH];
    Pc5Buf old = { 0 };
    int used[26] = { 0 };
    char had = 0;
    if (pc5_join(table, sizeof(table), dosdevices, LINK_TABLE)) return -1;
    if (!pc5_read_file(table, &old, 65536) && !pc5_buf_terminate(&old)) {
        for (char *line = (char *)old.data, *next; line && *line; line = next) {
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            char *tab = strchr(line, '\t');
            if (tab && tab - line == 2 && line[1] == ':' && line[0] >= 'a' && line[0] <= 'z' &&
                !strncmp(tab + 1, target_dir, strlen(target_dir))) {
                had = line[0];
                continue;
            }
            if (tab && line[1] == ':' && line[0] >= 'a' && line[0] <= 'z') used[line[0] - 'a'] = 1;
            if (pc5_buf_puts(kept, line) || pc5_buf_puts(kept, "\n")) {
                pc5_buf_free(&old);
                return -1;
            }
        }
    }
    pc5_buf_free(&old);
    /* a real link (one Wine made, as on a computer) counts as used too */
    DIR *d = opendir(dosdevices);
    struct dirent *e;
    if (d) {
        while ((e = readdir(d)))
            if (strlen(e->d_name) == 2 && e->d_name[1] == ':' && e->d_name[0] >= 'a' && e->d_name[0] <= 'z')
                used[e->d_name[0] - 'a'] = 1;
        closedir(d);
    }
    *letter = 0;
    if (had && !used[had - 'a']) *letter = had;
    for (int c = 'd'; !*letter && c <= 'y'; c++)
        if (!used[c - 'a']) *letter = (char)c;
    return 0;
}

static int write_links(const char *dosdevices, const Pc5Buf *text)
{
    char table[PC5_PATH];
    Pc5Buf old = { 0 };
    if (pc5_join(table, sizeof(table), dosdevices, LINK_TABLE)) return -1;
    int same = !pc5_read_file(table, &old, 65536) && old.len == text->len && !memcmp(old.data, text->data, text->len);
    pc5_buf_free(&old);
    if (same) return 0;
    if (!text->len) {
        unlink(table);
        return 0;
    }
    return pc5_write_file(table, text->data, text->len);
}

int pc5_disc_attach(const char *root, const char *prefix, char *drive, char *error, size_t size)
{
    char dir[PC5_PATH], dosdevices[PC5_PATH], path[PC5_PATH], meta[PC5_PATH * 2], text[32];
    Pc5Buf links = { 0 };
    char letter = 0;
    *drive = 0;
    unsetenv("PC5_DISC_DRIVE");
    unsetenv("PC5_DISC_META");
    unsetenv("PC5_DISC_COUNT");
    if (disc_dir(root, prefix, dir, sizeof(dir)) ||
        pc5_format(dosdevices, sizeof(dosdevices), "%s/prefixes/%s/dosdevices", root, prefix)) {
        fail(error, size, "The game's folder path is too long");
        return -1;
    }
    Pc5DiscChoice choice;
    pc5_disc_choice_load(root, prefix, &choice);
    int count = 0;
    if (!pc5_join(path, sizeof(path), dir, "count.txt")) count = read_number(path);
    if (drive_links(dosdevices, dir, &links, &letter)) {
        pc5_buf_free(&links);
        fail(error, size, "Can't read the game's drives");
        return -1;
    }
    if (!choice.image[0] || count < 1) {
        /* no disc: a drive PC5 gave before taken away */
        int failed = pc5_is_dir(dosdevices) && write_links(dosdevices, &links);
        pc5_buf_free(&links);
        if (failed) {
            fail(error, size, "Can't take the disc's drive away");
            return -1;
        }
        return 0;
    }
    if (!letter) {
        pc5_buf_free(&links);
        fail(error, size, "The game uses every drive letter, none is left for the disc");
        return -1;
    }
    /* disc 1 in the drive the first time, else the one left in it */
    char drive_dir[PC5_PATH];
    if (pc5_join(drive_dir, sizeof(drive_dir), dir, "drive") || pc5_join(path, sizeof(path), drive_dir, "slot.txt")) {
        pc5_buf_free(&links);
        return -1;
    }
    int in = read_number(path);
    if (in < 1 || in > count || !pc5_is_dir(drive_dir)) {
        char slot[PC5_PATH];
        if (pc5_is_dir(drive_dir) && in >= 1) {
            pc5_format(slot, sizeof(slot), "%s/slot%d", dir, in);
            rename(drive_dir, slot);
        }
        if (pc5_format(slot, sizeof(slot), "%s/slot1", dir) || rename(slot, drive_dir)) {
            pc5_buf_free(&links);
            fail(error, size, "Can't put the disc in the drive: %s", strerror(errno));
            return -1;
        }
        in = 1;
    }
    int failed = pc5_mkdirs(dosdevices) || pc5_buf_printf(&links, "%c:\t%s/data\n", letter, drive_dir) ||
                 write_links(dosdevices, &links);
    pc5_buf_free(&links);
    if (failed) {
        fail(error, size, "Can't give the game the disc's drive");
        return -1;
    }
    /* Wine's way to the table of contents: the console's path as a Windows one */
    size_t at = 0;
    at += (size_t)snprintf(meta, sizeof(meta), "\\\\?\\unix");
    for (const char *p = drive_dir; *p && at + 2 < sizeof(meta); p++) meta[at++] = *p == '/' ? '\\' : *p;
    meta[at] = 0;
    text[0] = (char)(letter - 'a' + 'A');
    text[1] = 0;
    setenv("PC5_DISC_DRIVE", text, 1);
    setenv("PC5_DISC_META", meta, 1);
    snprintf(text, sizeof(text), "%d", count);
    setenv("PC5_DISC_COUNT", text, 1);
    *drive = (char)(letter - 'a' + 'A');
    return 1;
}

int pc5_disc_switch(const char *root, const char *prefix, int delta)
{
    char dir[PC5_PATH], drive_dir[PC5_PATH], path[PC5_PATH], from[PC5_PATH], to[PC5_PATH];
    if (disc_dir(root, prefix, dir, sizeof(dir)) || pc5_join(path, sizeof(path), dir, "count.txt")) return -1;
    int count = read_number(path);
    if (count < 2) return count == 1 ? 0 : -1;
    if (pc5_join(drive_dir, sizeof(drive_dir), dir, "drive") || pc5_join(path, sizeof(path), drive_dir, "slot.txt")) return -1;
    int in = read_number(path);
    if (in < 1 || in > count) return -1;
    int next = ((in - 1 + delta) % count + count) % count + 1;
    if (pc5_format(from, sizeof(from), "%s/slot%d", dir, in) || pc5_format(to, sizeof(to), "%s/slot%d", dir, next) ||
        !pc5_is_dir(to))
        return -1;
    if (rename(drive_dir, from)) return -1;
    if (rename(to, drive_dir)) {
        rename(from, drive_dir);
        return -1;
    }
    return next;
}

/* ---- a .reg file into the game's registry ----------------------------------------------- */

/* The file as UTF-16 code units: UTF-16LE with its BOM (Registry Editor 5), else UTF-8 when it
 * is, else 8-bit (Windows-1252, REGEDIT4 on a Western Windows). */
static uint16_t *reg_units(const uint8_t *data, size_t size, size_t *count)
{
    uint16_t *units = malloc((size + 1) * sizeof(*units));
    size_t n = 0;
    if (!units) return NULL;
    if (size >= 2 && data[0] == 0xff && data[1] == 0xfe) {
        for (size_t i = 2; i + 1 < size; i += 2) units[n++] = (uint16_t)(data[i] | data[i + 1] << 8);
    } else {
        int utf8 = 1;
        size_t start = size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf ? 3 : 0;
        for (size_t i = start; i < size && utf8;) {
            uint8_t c = data[i];
            size_t extra = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 9;
            if (extra == 9 || i + extra >= size) utf8 = extra == 0 && i < size;
            for (size_t k = 1; k <= extra && utf8; k++) utf8 = (data[i + k] & 0xc0) == 0x80;
            i += extra + 1;
        }
        static const uint16_t cp1252[32] = { 0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160,
                                             0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
                                             0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178 };
        for (size_t i = start; i < size;) {
            uint8_t c = data[i];
            if (!utf8 || c < 0x80) {
                units[n++] = !utf8 && c >= 0x80 && c < 0xa0 ? cp1252[c - 0x80] : c;
                i++;
                continue;
            }
            uint32_t cp;
            size_t extra = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : 3;
            cp = c & (0x3f >> extra);
            for (size_t k = 1; k <= extra; k++) cp = cp << 6 | (data[i + k] & 0x3f);
            i += extra + 1;
            if (cp >= 0x10000) {
                cp -= 0x10000;
                units[n++] = (uint16_t)(0xd800 | cp >> 10);
                units[n++] = (uint16_t)(0xdc00 | (cp & 0x3ff));
            } else units[n++] = (uint16_t)cp;
        }
    }
    *count = n;
    return units;
}

typedef struct RegText { uint16_t *s; size_t n, cap; } RegText;

static int text_put(RegText *t, uint16_t c)
{
    if (t->n == t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 256;
        uint16_t *grown = realloc(t->s, cap * sizeof(*grown));
        if (!grown) return -1;
        t->s = grown;
        t->cap = cap;
    }
    t->s[t->n++] = c;
    return 0;
}

static uint16_t lower16(uint16_t c) { return c >= 'A' && c <= 'Z' ? (uint16_t)(c + 32) : c; }

static int starts_ci(const uint16_t *s, size_t n, const char *with)
{
    size_t k = strlen(with);
    if (n < k) return 0;
    for (size_t i = 0; i < k; i++)
        if (lower16(s[i]) != (uint16_t)tolower((unsigned char)with[i])) return 0;
    return 1;
}

/* A path, as code units, rewritten: from the old folder to the new, and a path on the old CD
 * drive to the disc's. */
typedef struct RegPaths {
    uint16_t old_dir[PC5_PATH];
    size_t old_len;
    uint16_t new_dir[PC5_PATH];
    size_t new_len;
    char old_cd;             /* the drive letter the CD had where the file was made, or 0 */
    char cd;                 /* the disc's now, or 0 */
} RegPaths;

static int rewrite(const RegPaths *p, const uint16_t *s, size_t n, RegText *out)
{
    out->n = 0;
    for (size_t i = 0; i < n;) {
        int at_start = i == 0 || s[i - 1] == '"' || s[i - 1] == ' ' || s[i - 1] == ';' || s[i - 1] == '=';
        if (at_start && p->old_len && n - i >= p->old_len) {
            size_t k = 0;
            while (k < p->old_len && lower16(s[i + k]) == lower16(p->old_dir[k])) k++;
            if (k == p->old_len && (i + k == n || s[i + k] == '\\' || s[i + k] == '"' || s[i + k] == ' ' || s[i + k] == ';')) {
                for (size_t j = 0; j < p->new_len; j++)
                    if (text_put(out, p->new_dir[j])) return -1;
                i += k;
                continue;
            }
        }
        if (at_start && p->old_cd && p->cd && n - i >= 2 && lower16(s[i]) == (uint16_t)p->old_cd && s[i + 1] == ':' &&
            (i + 2 == n || s[i + 2] == '\\' || s[i + 2] == '"' || s[i + 2] == ' ')) {
            if (text_put(out, (uint16_t)p->cd) || text_put(out, ':')) return -1;
            i += 2;
            continue;
        }
        if (text_put(out, s[i++])) return -1;
    }
    return 0;
}

/* Code units as Wine's registry files keep a string: \\ \" and \x for the rest. */
static int put_wine_string(Pc5Buf *b, const uint16_t *s, size_t n)
{
    int failed = 0;
    for (size_t i = 0; i < n && !failed; i++) {
        uint16_t c = s[i];
        if (c == '\\') failed = pc5_buf_puts(b, "\\\\");
        else if (c == '"') failed = pc5_buf_puts(b, "\\\"");
        else if (c == '\n') failed = pc5_buf_puts(b, "\\n");
        else if (c == '\r') failed = pc5_buf_puts(b, "\\r");
        else if (c == '\t') failed = pc5_buf_puts(b, "\\t");
        else if (c < 0x20 || c > 0x7e) failed = pc5_buf_printf(b, "\\x%04x", c);
        else failed = pc5_buf_printf(b, "%c", (char)c);
    }
    return failed;
}

/* A .reg string between quotes from s[*i] (after the opening one): its units, \\ and \" undone. */
static int reg_string(const uint16_t *s, size_t n, size_t *i, RegText *out)
{
    out->n = 0;
    while (*i < n && s[*i] != '"') {
        uint16_t c = s[(*i)++];
        if (c == '\\' && *i < n) c = s[(*i)++];
        if (text_put(out, c)) return -1;
    }
    if (*i >= n) return -1;
    (*i)++;
    return 0;
}

/* The old install folder and CD drive, from the values that name them. */
static void guess_paths(const uint16_t *s, size_t n, const char *game_dir, RegPaths *p)
{
    const char *folder = strrchr(game_dir, '/');
    folder = folder ? folder + 1 : game_dir;
    size_t best = 0;
    int best_named = 0;
    uint16_t value[PC5_PATH];
    static const char *const hints[] = { "path", "dir", "install", "folder", "root", "location", "home" };
    static const char *const cd_hints[] = { "cd", "source", "disc", "disk", "media", "drive" };
    for (size_t i = 0; i + 4 < n; i++) {
        if (s[i] != '"' || (i && s[i - 1] != '\n')) continue;
        /* "name"="X:\..." at a line's start, its \\ and \" undone */
        size_t j = i + 1, name_start = j;
        while (j < n && s[j] != '"' && s[j] != '\n') j++;
        if (j + 3 >= n || s[j] != '"' || s[j + 1] != '=' || s[j + 2] != '"') continue;
        size_t name_len = j - name_start, len = 0;
        for (size_t k = j + 3; k < n && s[k] != '"' && s[k] != '\n' && len < PC5_PATH - 1; k++) {
            if (s[k] == '\\' && k + 1 < n && (s[k + 1] == '\\' || s[k + 1] == '"')) k++;
            value[len++] = s[k];
        }
        if (len < 2 || !((value[0] | 32) >= 'a' && (value[0] | 32) <= 'z') || value[1] != ':') continue;
        int named = 0, cd_name = 0;
        for (size_t h = 0; h < sizeof(hints) / sizeof(hints[0]) && !named; h++)
            for (size_t a = 0; a + strlen(hints[h]) <= name_len && !named; a++)
                named = starts_ci(s + name_start + a, name_len - a, hints[h]);
        for (size_t h = 0; h < sizeof(cd_hints) / sizeof(cd_hints[0]) && !cd_name; h++)
            for (size_t a = 0; a + strlen(cd_hints[h]) <= name_len && !cd_name; a++)
                cd_name = starts_ci(s + name_start + a, name_len - a, cd_hints[h]);
        if (!named && !cd_name) continue;
        while (len > 2 && value[len - 1] == '\\') len--;
        /* a drive's root ("D:\") is the CD's, and a value named for it */
        if (len == 2 || cd_name) {
            if (!p->old_cd) p->old_cd = (char)(value[0] | 32);
            continue;
        }
        /* the install folder: one whose last part is the game folder's name first, else the
         * shortest a path value names */
        size_t last = len;
        while (last > 0 && value[last - 1] != '\\') last--;
        int is_named = strlen(folder) == len - last && starts_ci(value + last, len - last, folder);
        if (!best || (is_named && !best_named) || (is_named == best_named && len < best)) {
            best = len;
            best_named = is_named;
            memcpy(p->old_dir, value, len * sizeof(uint16_t));
            p->old_len = len;
        }
    }
    if (p->old_cd && p->old_len && lower16(p->old_dir[0]) == (uint16_t)p->old_cd) p->old_len = 0;
}

static int hex_bytes(const uint16_t *s, size_t n, size_t *i, uint8_t **bytes, size_t *count)
{
    size_t cap = 64, len = 0;
    uint8_t *b = malloc(cap);
    if (!b) return -1;
    while (*i < n) {
        uint16_t c = s[*i];
        if (c == ',' || c == ' ' || c == '\t') {
            (*i)++;
            continue;
        }
        if (c == '\\') {   /* continued on the next line */
            while (*i < n && s[*i] != '\n') (*i)++;
            if (*i < n) (*i)++;
            continue;
        }
        if (c == '\r' || c == '\n') break;
        int hi = isxdigit(c) ? (c <= '9' ? c - '0' : (c | 32) - 'a' + 10) : -1;
        int lo = *i + 1 < n && s[*i + 1] < 128 && isxdigit(s[*i + 1])
                     ? (s[*i + 1] <= '9' ? s[*i + 1] - '0' : (s[*i + 1] | 32) - 'a' + 10) : -1;
        if (hi < 0 || lo < 0) break;
        if (len == cap) {
            uint8_t *grown = realloc(b, cap *= 2);
            if (!grown) {
                free(b);
                return -1;
            }
            b = grown;
        }
        b[len++] = (uint8_t)(hi << 4 | lo);
        *i += 2;
    }
    *bytes = b;
    *count = len;
    return 0;
}

int pc5_disc_reg_convert(const uint8_t *data, size_t size, const char *game_dir, const char *windows_dir, char drive,
                         Pc5Buf *system, Pc5Buf *user)
{
    size_t n;
    uint16_t *s = reg_units(data, size, &n);
    if (!s) return -1;
    size_t i = 0;
    while (i < n && (s[i] == 0xfeff || s[i] == ' ' || s[i] == '\r' || s[i] == '\n')) i++;
    int v5 = starts_ci(s + i, n - i, "Windows Registry Editor Version 5.00");
    if (!v5 && !starts_ci(s + i, n - i, "REGEDIT4")) {
        free(s);
        return -1;
    }
    RegPaths paths;
    memset(&paths, 0, sizeof(paths));
    guess_paths(s, n, game_dir, &paths);
    for (const char *w = windows_dir; *w && paths.new_len < PC5_PATH - 1; w++) paths.new_dir[paths.new_len++] = (uint8_t)*w;
    paths.cd = drive ? (char)(drive | 32) : 0;
    if (paths.cd) paths.cd = (char)(paths.cd - 32);   /* written as a capital */
    RegText key = { 0 }, name = { 0 }, value = { 0 }, done = { 0 };
    Pc5Buf *into = NULL;
    Pc5Buf keys[2] = { { 0 }, { 0 } };   /* the key's header lines: the key, its other view */
    Pc5Buf vals = { 0 };                 /* its values, written under both when the next key starts */
    int values = 0, failed = 0, skip = 0;
#define FLUSH_KEY()                                                                                         \
    do {                                                                                                    \
        for (int v = 0; v < 2 && into && !failed; v++)                                                      \
            if (keys[v].len) failed |= pc5_buf_put(into, keys[v].data, keys[v].len) ||                      \
                                        (vals.len && pc5_buf_put(into, vals.data, vals.len));               \
        pc5_buf_free(&vals);                                                                                \
        pc5_buf_free(&keys[0]);                                                                             \
        pc5_buf_free(&keys[1]);                                                                             \
    } while (0)
    while (i < n && !failed) {
        /* a line */
        size_t start = i;
        while (i < n && s[i] != '\n') i++;
        size_t end = i;
        if (i < n) i++;
        while (end > start && (s[end - 1] == '\r' || s[end - 1] == ' ')) end--;
        while (start < end && (s[start] == ' ' || s[start] == '\t')) start++;
        if (start == end || s[start] == ';') continue;
        if (s[start] == '[') {
            FLUSH_KEY();
            into = NULL;
            skip = 1;
            if (end - start < 3 || s[end - 1] != ']' || s[start + 1] == '-') continue;
            const uint16_t *k = s + start + 1;
            size_t len = end - start - 2;
            static const struct { const char *name; int user; const char *under; } roots[] = {
                { "HKEY_LOCAL_MACHINE\\", 0, "" }, { "HKLM\\", 0, "" },
                { "HKEY_CURRENT_USER\\", 1, "" }, { "HKCU\\", 1, "" },
                { "HKEY_CLASSES_ROOT\\", 0, "Software\\Classes\\" }, { "HKCR\\", 0, "Software\\Classes\\" },
            };
            size_t r = 0;
            for (; r < sizeof(roots) / sizeof(roots[0]); r++)
                if (starts_ci(k, len, roots[r].name)) break;
            if (r == sizeof(roots) / sizeof(roots[0])) continue;   /* HKEY_USERS and the like: not the game's */
            size_t at = strlen(roots[r].name);
            into = roots[r].user ? user : system;
            key.n = 0;
            for (const char *u = roots[r].under; *u; u++) failed |= text_put(&key, (uint8_t)*u);
            for (size_t c = at; c < len; c++) failed |= text_put(&key, k[c]);
            /* "SOFTWARE\..." as Wine writes it */
            if (key.n >= 9 && starts_ci(key.s, key.n, "Software\\"))
                for (size_t c = 0; c < 8; c++) key.s[c] = (uint16_t)"Software"[c];
            skip = 0;
            /* HKEY_LOCAL_MACHINE\Software: also its 32-bit view (where a 32-bit game looks on 64-bit
             * Windows) or, from a 64-bit Windows, its own */
            int other = 0;
            RegText view = { 0 };
            if (!roots[r].user && !roots[r].under[0] && starts_ci(key.s, key.n, "Software\\") &&
                !starts_ci(key.s, key.n, "Software\\Classes")) {
                if (starts_ci(key.s, key.n, "Software\\Wow6432Node\\")) {
                    for (const char *u = "Software\\"; *u; u++) failed |= text_put(&view, (uint8_t)*u);
                    for (size_t c = strlen("Software\\Wow6432Node\\"); c < key.n; c++) failed |= text_put(&view, key.s[c]);
                } else {
                    for (const char *u = "Software\\Wow6432Node\\"; *u; u++) failed |= text_put(&view, (uint8_t)*u);
                    for (size_t c = strlen("Software\\"); c < key.n; c++) failed |= text_put(&view, key.s[c]);
                }
                other = 1;
            }
            failed |= pc5_buf_puts(&keys[0], "\n[") || put_wine_string(&keys[0], key.s, key.n) || pc5_buf_puts(&keys[0], "]\n");
            if (other)
                failed |= pc5_buf_puts(&keys[1], "\n[") || put_wine_string(&keys[1], view.s, view.n) ||
                          pc5_buf_puts(&keys[1], "]\n");
            free(view.s);
            continue;
        }
        if (skip || !into) continue;
        /* a value: "name"=... or @=..., which may go on over lines ending in \ */
        size_t p = start;
        name.n = 0;
        if (s[p] == '@') p++;
        else if (s[p] == '"') {
            p++;
            if (reg_string(s, end, &p, &name)) continue;
        } else continue;
        if (p >= end || s[p] != '=') continue;
        p++;
        Pc5Buf line = { 0 };
        int ok = 1;
        if (p < end && s[p] == '"') {
            p++;
            if (reg_string(s, end, &p, &value) || rewrite(&paths, value.s, value.n, &done)) ok = 0;
            else ok = !pc5_buf_puts(&line, "=\"") && !put_wine_string(&line, done.s, done.n) && !pc5_buf_puts(&line, "\"");
        } else if (starts_ci(s + p, end - p, "dword:")) {
            p += 6;
            ok = !pc5_buf_puts(&line, "=dword:");
            for (; p < end && ok; p++) ok = isxdigit(s[p]) && !pc5_buf_printf(&line, "%c", (char)lower16(s[p]));
        } else if (starts_ci(s + p, end - p, "hex")) {
            unsigned type = 3;
            p += 3;
            if (p < end && s[p] == '(') {
                type = 0;
                for (p++; p < end && isxdigit(s[p]); p++)
                    type = type * 16 + (unsigned)(s[p] <= '9' ? s[p] - '0' : (s[p] | 32) - 'a' + 10);
                if (p >= end || s[p] != ')') ok = 0;
                p++;
            }
            if (ok && (p >= end || s[p] != ':')) ok = 0;
            p++;
            /* the hex goes on over lines: read from the whole text */
            size_t at = p;
            uint8_t *bytes = NULL;
            size_t count = 0;
            if (ok && hex_bytes(s, n, &at, &bytes, &count)) ok = 0;
            if (ok && at > i) {
                /* the lines it went on over are read */
                i = at;
                while (i < n && s[i] != '\n') i++;
                if (i < n) i++;
            }
            if (ok && (type == 2 || type == 7) && !v5) {
                /* REGEDIT4's strings are 8-bit: Wine keeps them as UTF-16 */
                uint8_t *wide = malloc(count * 2 + 2);
                if (!wide) ok = 0;
                for (size_t b = 0; ok && b < count; b++) {
                    wide[2 * b] = bytes[b];
                    wide[2 * b + 1] = 0;
                }
                if (ok) {
                    free(bytes);
                    bytes = wide;
                    count *= 2;
                }
            }
            if (ok && (type == 1 || type == 2) && count >= 2) {
                /* a string: as one, its paths rewritten */
                RegText units = { 0 };
                for (size_t b = 0; b + 1 < count && ok; b += 2) {
                    uint16_t c = (uint16_t)(bytes[b] | bytes[b + 1] << 8);
                    if (!c) break;
                    ok = !text_put(&units, c);
                }
                if (ok && !rewrite(&paths, units.s, units.n, &done))
                    ok = type == 1 ? !pc5_buf_puts(&line, "=\"") && !put_wine_string(&line, done.s, done.n) && !pc5_buf_puts(&line, "\"")
                                   : !pc5_buf_puts(&line, "=str(2):\"") && !put_wine_string(&line, done.s, done.n) &&
                                         !pc5_buf_puts(&line, "\"");
                else ok = 0;
                free(units.s);
            } else if (ok) {
                ok = type == 3 ? !pc5_buf_puts(&line, "=hex:") : !pc5_buf_printf(&line, "=hex(%x):", type);
                for (size_t b = 0; b < count && ok; b++) ok = !pc5_buf_printf(&line, b ? ",%02x" : "%02x", bytes[b]);
            }
            free(bytes);
        } else {
            ok = 0;   /* "name"=- (taken away) and what Wine doesn't know */
        }
        if (ok && line.len) {
            Pc5Buf whole = { 0 };
            if (name.n) ok = !pc5_buf_puts(&whole, "\"") && !put_wine_string(&whole, name.s, name.n) && !pc5_buf_puts(&whole, "\"");
            else ok = !pc5_buf_puts(&whole, "@");
            ok = ok && !pc5_buf_put(&whole, line.data, line.len) && !pc5_buf_puts(&whole, "\n");
            /* under the key, and under its other view */
            if (ok) {
                failed |= pc5_buf_put(&vals, whole.data, whole.len);
                values++;
            }
            pc5_buf_free(&whole);
        }
        pc5_buf_free(&line);
    }
    FLUSH_KEY();
#undef FLUSH_KEY
    free(key.s);
    free(name.s);
    free(value.s);
    free(done.s);
    free(s);
    return failed ? -1 : values;
}

int pc5_disc_registry(const char *root, const char *prefix, const char *game_dir, const char *windows_dir, char drive,
                      char *error, size_t size)
{
    Pc5DiscChoice choice;
    char path[PC5_PATH], marker[PC5_PATH], system_reg[PC5_PATH], user_reg[PC5_PATH];
    Pc5Buf data = { 0 }, stamp = { 0 }, old = { 0 }, system = { 0 }, user = { 0 };
    struct stat st;
    pc5_disc_choice_load(root, prefix, &choice);
    if (!choice.registry[0]) return 0;
    if (pc5_join(path, sizeof(path), game_dir, choice.registry) ||
        pc5_format(marker, sizeof(marker), "%s/prefixes/%s/pc5/registry-imported.txt", root, prefix) ||
        pc5_format(system_reg, sizeof(system_reg), "%s/prefixes/%s/system.reg", root, prefix) ||
        pc5_format(user_reg, sizeof(user_reg), "%s/prefixes/%s/user.reg", root, prefix))
        return -1;
    if (stat(path, &st)) {
        fail(error, size, "The registry file %s isn't in the game's folder any more", choice.registry);
        return -1;
    }
    if (!pc5_is_file(system_reg) || !pc5_is_file(user_reg)) return 0;   /* no registry yet: the next start */
    /* once for each file as it is (its name, size and time) and drive */
    if (pc5_buf_printf(&stamp, "%s\n%lld %lld\n%c\n%s\n", choice.registry, (long long)st.st_size, (long long)st.st_mtime,
                       drive ? drive : '-', windows_dir))
        return -1;
    int same = !pc5_read_file(marker, &old, 65536) && old.len == stamp.len && !memcmp(old.data, stamp.data, stamp.len);
    pc5_buf_free(&old);
    if (same) {
        pc5_buf_free(&stamp);
        return 0;
    }
    int values = -1;
    if (pc5_read_file(path, &data, 32u << 20)) fail(error, size, "Can't read the registry file %s", choice.registry);
    else if ((values = pc5_disc_reg_convert(data.data, data.len, game_dir, windows_dir, drive, &system, &user)) < 0)
        fail(error, size, "%s isn't a registry file Windows' Registry Editor wrote", choice.registry);
    pc5_buf_free(&data);
    if (values >= 0) {
        FILE *f;
        int failed = 0;
        if (system.len) {
            if (!(f = fopen(system_reg, "ab"))) failed = 1;
            else {
                failed |= fwrite(system.data, 1, system.len, f) != system.len;
                failed |= fclose(f) != 0;
            }
        }
        if (user.len) {
            if (!(f = fopen(user_reg, "ab"))) failed = 1;
            else {
                failed |= fwrite(user.data, 1, user.len, f) != user.len;
                failed |= fclose(f) != 0;
            }
        }
        if (failed) {
            fail(error, size, "Can't write the game's registry");
            values = -1;
        } else {
            char dir[PC5_PATH];
            dir_of(marker, dir, sizeof(dir));
            if (pc5_mkdirs(dir) || pc5_write_file(marker, stamp.data, stamp.len))
                fail(error, size, "Can't note the registry file as imported");
        }
    }
    pc5_buf_free(&stamp);
    pc5_buf_free(&system);
    pc5_buf_free(&user);
    return values;
}
