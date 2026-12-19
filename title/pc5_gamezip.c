/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a game's .zip unpacked (pc5_gamezip.h). The layout is PKWARE's APPNOTE.TXT (the end of
 * the directory, ZIP64's records and extra field, the central and local headers); deflate is
 * RFC 1951, decoded as a stream through a 64 KiB window, so a file of any size takes little
 * memory. */
#include "pc5_gamezip.h"
#include "pc5_files.h"
#include "pc5_i18n.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    CHUNK = 1 << 20,                     /* read and written at a time */
    DIRECTORY_MAX = 256 << 20,           /* the zip's directory, read whole */
    NAME_MAX_BYTES = PC5_PATH - 160,     /* room for where it goes */
};

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static void fail(char *error, size_t size, const char *text)
{
    if (error && size && !error[0]) pc5_copy(error, size, text);
}

static int read_at(int fd, void *data, size_t size, uint64_t offset)
{
    for (size_t got = 0; got < size;) {
        ssize_t n = pread(fd, (uint8_t *)data + got, size - got, (off_t)(offset + got));
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

static int write_all(int fd, const void *data, size_t size)
{
    for (size_t done = 0; done < size;) {
        ssize_t n = write(fd, (const uint8_t *)data + done, size - done);
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

/* ---- CRC-32, a piece at a time ---- */
static uint32_t crc_table[256];

static uint32_t crc_update(uint32_t crc, const uint8_t *data, size_t size)
{
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    crc = ~crc;
    for (size_t i = 0; i < size; i++) crc = crc_table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

/* ---- names ---- */

/* Code page 437's upper half, as Unicode. */
static const uint16_t cp437[128] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7, 0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9, 0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba, 0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
    0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
    0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4, 0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248, 0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0,
};

/* Is data (size bytes) well-formed UTF-8, with no overlong forms, surrogates or 0 bytes? */
static int utf8_ok(const uint8_t *p, size_t size)
{
    for (size_t i = 0; i < size;) {
        uint8_t c = p[i];
        size_t n = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
        if (!n || !c || i + n > size) return 0;
        uint32_t cp = n == 1 ? c : n == 2 ? c & 0x1fu : n == 3 ? c & 0x0fu : c & 0x07u;
        for (size_t k = 1; k < n; k++) {
            if ((p[i + k] & 0xc0) != 0x80) return 0;
            cp = cp << 6 | (p[i + k] & 0x3fu);
        }
        if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10ffff)) ||
            (cp >= 0xd800 && cp <= 0xdfff))
            return 0;
        i += n;
    }
    return 1;
}

int pc5_gamezip_name(const uint8_t *raw, size_t length, int utf8, char *out, size_t out_size, char *error, size_t size)
{
    size_t at = 0;
    if (error && size) error[0] = 0;
    if (!length || out_size < 2) {
        fail(error, size, N_("The zip has a file with no name."));
        return -1;
    }
    if (utf8 && !utf8_ok(raw, length)) {
        fail(error, size, N_("The zip has a name that isn't proper UTF-8."));
        return -1;
    }
    for (size_t i = 0; i < length; i++) {
        uint32_t c = raw[i];
        if (!c) {
            fail(error, size, N_("The zip has a name that isn't proper UTF-8."));
            return -1;
        }
        if (!utf8 && c >= 0x80) c = cp437[c - 0x80];
        if (c == '\\') c = '/';   /* zips made on Windows by older tools */
        uint8_t bytes[3];
        size_t n = 1;
        if (utf8 || c < 0x80) bytes[0] = (uint8_t)c;
        else if (c < 0x800) { bytes[0] = (uint8_t)(0xc0 | c >> 6); bytes[1] = (uint8_t)(0x80 | (c & 0x3f)); n = 2; }
        else { bytes[0] = (uint8_t)(0xe0 | c >> 12); bytes[1] = (uint8_t)(0x80 | (c >> 6 & 0x3f)); bytes[2] = (uint8_t)(0x80 | (c & 0x3f)); n = 3; }
        if (at + n >= out_size || at + n > NAME_MAX_BYTES) {
            fail(error, size, N_("The zip has a name too long for the console."));
            return -1;
        }
        memcpy(out + at, bytes, n);
        at += n;
    }
    out[at] = 0;
    /* each part: a name a folder can have, never "", "." or ".." (so never absolute, never
     * outside the game's folder), nor a drive ("C:", refused for its ':') */
    int folder = out[at - 1] == '/';
    if (folder) out[--at] = 0;
    for (char *part = out; part;) {
        char *slash = strchr(part, '/'), why[PC5_ERROR];
        if (slash) *slash = 0;
        int bad = pc5_files_name_ok(part, why, sizeof(why));
        if (slash) *slash = '/';
        if (bad) {
            if (error && size) snprintf(error, size, N_("The zip has a name PC5 won't unpack: %.120s"), out);
            return -1;
        }
        part = slash ? slash + 1 : NULL;
    }
    if (folder) { out[at++] = '/'; out[at] = 0; }
    return 0;
}

/* ---- the directory ---- */

typedef struct Entry {
    uint64_t size, packed, local;
    uint32_t crc, name;          /* name: its offset in Zip.names */
    uint16_t method;
    uint8_t folder, skip;
} Entry;

typedef struct Zip {
    int fd;
    uint64_t file_size, directory_at;
    Entry *entries;
    uint32_t count;
    char *names;                 /* each entry's name, converted, 0-terminated */
    size_t strip;                /* the top folder's "<name>/", taken off every name */
    Pc5GameZipInfo info;
} Zip;

static void zip_close(Zip *z)
{
    if (z->fd >= 0) close(z->fd);
    pc5_free(z->entries);
    pc5_free(z->names);
    memset(z, 0, sizeof(*z));
    z->fd = -1;
}

/* The end of the directory: where the directory is, how big, how many entries. */
static int find_directory(Zip *z, uint64_t *at, uint64_t *size, uint64_t *count, char *error, size_t esize)
{
    enum { TAIL = 65535 + 22 };
    uint8_t *tail = pc5_alloc(TAIL);
    uint64_t take = z->file_size < TAIL ? z->file_size : TAIL;
    int64_t found = -1;
    int r = -1;
    if (!tail) { fail(error, esize, N_("Out of memory")); return -1; }
    if (z->file_size < 22 || read_at(z->fd, tail, (size_t)take, z->file_size - take)) goto bad;
    for (int64_t i = (int64_t)take - 22; i >= 0; i--)
        if (le32(tail + i) == 0x06054b50u && (uint64_t)i + 22 + le16(tail + i + 20) <= take) { found = i; break; }
    if (found < 0) goto bad;
    const uint8_t *end = tail + found;
    uint64_t end_at = z->file_size - take + (uint64_t)found;
    uint16_t disk = le16(end + 4), directory_disk = le16(end + 6);
    *count = le16(end + 10);
    *size = le32(end + 12);
    *at = le32(end + 16);
    if (*count == 0xffff || *size == 0xffffffffu || *at == 0xffffffffu) {
        /* ZIP64: its locator just before, then its own end record */
        uint8_t locator[20], record[56];
        if (end_at < 20 || read_at(z->fd, locator, 20, end_at - 20) || le32(locator) != 0x07064b50u) goto bad;
        uint64_t record_at = le64(locator + 8);
        if (le32(locator + 16) > 1) goto parts;
        if (record_at + 56 > end_at - 20 || read_at(z->fd, record, 56, record_at) || le32(record) != 0x06064b50u) goto bad;
        disk = (uint16_t)(le32(record + 16) ? 1 : 0);
        directory_disk = (uint16_t)(le32(record + 20) ? 1 : 0);
        *count = le64(record + 32);
        *size = le64(record + 40);
        *at = le64(record + 48);
        end_at = record_at;
    }
    if (disk || directory_disk) goto parts;
    if (*at > end_at || *size > end_at - *at) goto bad;
    if (*size > DIRECTORY_MAX) {
        fail(error, esize, N_("The zip has too many files for PC5 to unpack it."));
        goto out;
    }
    r = 0;
    goto out;
parts:
    fail(error, esize, N_("This zip is in several parts; PC5 needs the game in one .zip."));
    goto out;
bad:
    fail(error, esize, N_("This isn't a zip PC5 can read, or it isn't all there."));
out:
    pc5_free(tail);
    return r;
}

static int ends_with_ci(const char *text, const char *end)
{
    size_t n = strlen(text), m = strlen(end);
    return n >= m && !pc5_casecmp(text + n - m, end);
}

/* The zip's name without .zip, as the game's when it has no one top folder. */
static void zip_base_name(const char *path, char *out, size_t size)
{
    const char *slash = strrchr(path, '/');
    pc5_copy(out, size, slash ? slash + 1 : path);
    size_t n = strlen(out);
    if (n > 4 && ends_with_ci(out, ".zip")) out[n - 4] = 0;
    char why[PC5_ERROR];
    if (!out[0] || pc5_files_name_ok(out, why, sizeof(why))) pc5_copy(out, size, "Game");
}

static int zip_open(const char *path, Zip *z, char *error, size_t esize)
{
    struct stat st;
    uint8_t *directory = NULL;
    uint64_t at = 0, size = 0, count = 0;
    Pc5Buf names = { 0 };
    int r = -1;

    memset(z, 0, sizeof(*z));
    z->fd = -1;
    if (error && esize) error[0] = 0;
    if ((z->fd = open(path, O_RDONLY)) < 0 || fstat(z->fd, &st)) {
        fail(error, esize, N_("PC5 can't open the zip."));
        goto out;
    }
    z->file_size = (uint64_t)st.st_size;
    if (find_directory(z, &at, &size, &count, error, esize)) goto out;
    if (!count || count > size / 46) {
        fail(error, esize, count ? N_("This isn't a zip PC5 can read, or it isn't all there.") : N_("The zip is empty."));
        goto out;
    }
    z->directory_at = at;
    if (!(directory = pc5_alloc((size_t)size + 1)) || !(z->entries = pc5_alloc(sizeof(Entry) * (size_t)count))) {
        fail(error, esize, N_("Out of memory"));
        goto out;
    }
    if (read_at(z->fd, directory, (size_t)size, at)) {
        fail(error, esize, N_("This isn't a zip PC5 can read, or it isn't all there."));
        goto out;
    }
    z->count = (uint32_t)count;
    const uint8_t *p = directory, *limit = directory + size;
    char name[PC5_PATH], top[PC5_PATH] = "";
    int one_top = 1, any = 0;
    for (uint32_t i = 0; i < z->count; i++) {
        Entry *e = &z->entries[i];
        if (limit - p < 46 || le32(p) != 0x02014b50u) {
            fail(error, esize, N_("This isn't a zip PC5 can read, or it isn't all there."));
            goto out;
        }
        uint16_t flags = le16(p + 8), name_length = le16(p + 28), extra = le16(p + 30), comment = le16(p + 32);
        uint32_t disk = le16(p + 34);
        e->method = le16(p + 10);
        e->crc = le32(p + 16);
        e->packed = le32(p + 20);
        e->size = le32(p + 24);
        e->local = le32(p + 42);
        if ((size_t)(limit - p) < 46u + name_length + extra + comment) {
            fail(error, esize, N_("This isn't a zip PC5 can read, or it isn't all there."));
            goto out;
        }
        /* ZIP64's sizes and offset, for those set to their largest */
        const uint8_t *x = p + 46 + name_length, *x_end = x + extra;
        while (x_end - x >= 4) {
            uint16_t id = le16(x), n = le16(x + 2);
            const uint8_t *v = x + 4;
            if (x_end - v < n) break;
            if (id == 0x0001) {
                const uint8_t *v_end = v + n;
                if (e->size == 0xffffffffu) { if (v_end - v < 8) goto bad_entry; e->size = le64(v); v += 8; }
                if (e->packed == 0xffffffffu) { if (v_end - v < 8) goto bad_entry; e->packed = le64(v); v += 8; }
                if (e->local == 0xffffffffu) { if (v_end - v < 8) goto bad_entry; e->local = le64(v); v += 8; }
                if (disk == 0xffff) { if (v_end - v < 4) goto bad_entry; disk = le32(v); }
            }
            x = v + n;
        }
        if (pc5_gamezip_name(p + 46, name_length, (flags & 0x800) != 0, name, sizeof(name), error, esize)) goto out;
        if (flags & 0x41) {
            fail(error, esize, N_("This zip is protected with a password, so PC5 can't unpack it."));
            goto out;
        }
        if (disk) {
            fail(error, esize, N_("This zip is in several parts; PC5 needs the game in one .zip."));
            goto out;
        }
        size_t n = strlen(name);
        e->folder = name[n - 1] == '/';
        /* what a Mac adds to the zips it makes: left out */
        e->skip = !strncmp(name, "__MACOSX/", 9) || !strcmp(name, "__MACOSX/");
        if (!e->folder && !e->skip) {
            if (e->method != 0 && e->method != 8) {
                if (error && esize)
                    snprintf(error, esize,
                             N_("The zip's files are packed in a way PC5 can't unpack (method %u). Make the zip again "
                                "with Store or Deflate."),
                             (unsigned)e->method);
                goto out;
            }
            if ((e->method == 0 && e->packed != e->size) || e->local >= at || e->packed > at - e->local ||
                at - e->local - e->packed < 30)
                goto bad_entry;
            if (z->info.bytes + e->size < z->info.bytes) goto bad_entry;
            z->info.bytes += e->size;
            z->info.files++;
            z->info.programs += ends_with_ci(name, ".exe");
        } else if (e->folder && !e->skip) {
            z->info.folders++;
        }
        if (!e->skip) {
            /* one folder at the top holding everything? */
            char *slash = strchr(name, '/');
            size_t first = slash ? (size_t)(slash - name) : n;
            if (!slash) one_top = 0;   /* a file at the top */
            if (!any) {
                memcpy(top, name, first);
                top[first] = 0;
                any = 1;
            } else if (strlen(top) != first || memcmp(top, name, first)) {
                one_top = 0;
            }
        }
        if (names.len > UINT32_MAX - PC5_PATH) goto bad_entry;
        e->name = (uint32_t)names.len;
        if (pc5_buf_put(&names, (const uint8_t *)name, n + 1)) {
            fail(error, esize, N_("Out of memory"));
            goto out;
        }
        p += 46 + name_length + extra + comment;
    }
    if (!z->info.files) {
        fail(error, esize, N_("The zip is empty."));
        goto out;
    }
    if (one_top && any && strlen(top) < PC5_NAME) {
        z->info.top = 1;
        z->strip = strlen(top) + 1;
        pc5_copy(z->info.name, sizeof(z->info.name), top);
        if (z->info.folders) z->info.folders--;   /* the top folder is the game's folder itself */
    } else {
        zip_base_name(path, z->info.name, sizeof(z->info.name));
    }
    z->names = (char *)names.data;
    names.data = NULL;
    r = 0;
    goto out;
bad_entry:
    fail(error, esize, N_("This isn't a zip PC5 can read, or it isn't all there."));
out:
    pc5_free(directory);
    pc5_buf_free(&names);
    if (r) zip_close(z);
    return r;
}

int pc5_gamezip_is_zip(const char *path)
{
    Zip z;
    uint64_t at, size, count;
    struct stat st;
    if (!ends_with_ci(path, ".zip")) return 0;
    memset(&z, 0, sizeof(z));
    if ((z.fd = open(path, O_RDONLY)) < 0) return 0;
    int ok = !fstat(z.fd, &st) && S_ISREG(st.st_mode);
    if (ok) z.file_size = (uint64_t)st.st_size;
    ok = ok && !find_directory(&z, &at, &size, &count, NULL, 0) && count;
    close(z.fd);
    return ok;
}

int pc5_gamezip_read(const char *path, Pc5GameZipInfo *info, char *error, size_t size)
{
    Zip z;
    if (zip_open(path, &z, error, size)) return -1;
    *info = z.info;
    zip_close(&z);
    return 0;
}

/* ---- unpacking ---- */

typedef struct Out {
    int fd;
    uint8_t *window;             /* 64 KiB: the last 32 KiB always kept for deflate's copies */
    uint64_t total, flushed, limit;
    uint32_t crc;
    Pc5InnoProgress *progress;
    int failed, cancelled;
} Out;

static int out_flush(Out *o)
{
    size_t n = (size_t)(o->total - o->flushed);
    if (!n) return 0;
    const uint8_t *data = o->window + (o->flushed & 0xffff);
    o->crc = crc_update(o->crc, data, n);
    if (write_all(o->fd, data, n)) { o->failed = 1; return -1; }
    o->flushed = o->total;
    if (o->progress) {
        o->progress->done += n;
        if (o->progress->cancel) { o->cancelled = 1; return -1; }
    }
    return 0;
}

static int out_byte(Out *o, uint8_t b)
{
    if (o->total >= o->limit) return -1;   /* more than the directory says */
    o->window[o->total & 0xffff] = b;
    o->total++;
    return (o->total & 0x7fff) ? 0 : out_flush(o);
}

typedef struct In {
    int fd;
    uint64_t at, left;           /* in the zip: where the rest is, how much */
    uint8_t *buffer;
    size_t have, pos;
    uint64_t bits;
    int count, ended;
} In;

static int in_byte(In *in)
{
    if (in->pos == in->have) {
        size_t n = in->left < CHUNK ? (size_t)in->left : CHUNK;
        if (!n || read_at(in->fd, in->buffer, n, in->at)) { in->ended = 1; return -1; }
        in->at += n;
        in->left -= n;
        in->have = n;
        in->pos = 0;
    }
    return in->buffer[in->pos++];
}

static int need(In *in, int n)
{
    while (in->count < n) {
        int b = in_byte(in);
        if (b < 0) return -1;
        in->bits |= (uint64_t)b << in->count;
        in->count += 8;
    }
    return 0;
}

static int bits(In *in, int n)
{
    if (need(in, n)) return -1;
    int v = (int)(in->bits & ((1u << n) - 1));
    in->bits >>= n;
    in->count -= n;
    return v;
}

enum { FAST = 9 };
typedef struct Huff {
    uint16_t count[16];
    uint16_t symbol[288];
    uint16_t fast[1 << FAST];    /* length << 9 | symbol for codes of FAST bits at most, 0 else */
} Huff;

/* 0 complete, 1 incomplete (allowed for one code, or none), -1 impossible. */
static int huff_build(Huff *h, const uint8_t *length, int n)
{
    uint16_t offs[16], next[16];
    int left = 1;
    memset(h->count, 0, sizeof(h->count));
    memset(h->fast, 0, sizeof(h->fast));
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (length[i]) h->symbol[offs[length[i]]++] = (uint16_t)i;
    /* canonical codes, reversed (deflate sends them first bit first) */
    uint16_t code = 0;
    next[0] = 0;
    for (int len = 1; len < 16; len++) {
        code = (uint16_t)((code + (len > 1 ? h->count[len - 1] : 0)) << 1);
        next[len] = code;
    }
    for (int i = 0; i < n; i++) {
        int len = length[i];
        if (!len) continue;
        uint32_t c = next[len]++, r = 0;
        for (int k = 0; k < len; k++) r |= ((c >> k) & 1u) << (len - 1 - k);
        if (len <= FAST)
            for (uint32_t fill = r; fill < (1u << FAST); fill += 1u << len) h->fast[fill] = (uint16_t)(len << 9 | i);
    }
    return left > 0;
}

static int decode(In *in, const Huff *h)
{
    (void)need(in, FAST);   /* fewer at the stream's very end: the slow way then */
    if (in->count >= 1) {
        uint16_t e = h->fast[in->bits & ((1u << FAST) - 1)];
        if (e && (e >> 9) <= in->count) {
            in->bits >>= e >> 9;
            in->count -= e >> 9;
            return e & 0x1ff;
        }
    }
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        int b = bits(in, 1);
        if (b < 0) return -1;
        code |= b;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const uint16_t len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                       35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int codes(In *in, Out *o, const Huff *lens, const Huff *dists)
{
    for (;;) {
        int sym = decode(in, lens);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (out_byte(o, (uint8_t)sym)) return -1;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int extra = bits(in, len_extra[sym]);
            int d = decode(in, dists);
            if (extra < 0 || d < 0 || d >= 30) return -1;
            int dextra = bits(in, dist_extra[d]);
            if (dextra < 0) return -1;
            uint64_t len = len_base[sym] + (uint64_t)extra, dist = dist_base[d] + (uint64_t)dextra;
            if (dist > o->total) return -1;
            for (; len; len--)
                if (out_byte(o, o->window[(o->total - dist) & 0xffff])) return -1;
        }
    }
}

static int inflate_stream(In *in, Out *o, Huff *lens, Huff *dists)
{
    int last;
    do {
        last = bits(in, 1);
        int type = bits(in, 2);
        if (last < 0 || type < 0) return -1;
        if (type == 0) {
            in->bits >>= in->count & 7;   /* to the next byte */
            in->count -= in->count & 7;
            int len = bits(in, 16), nlen = bits(in, 16);
            if (len < 0 || nlen < 0 || (len ^ 0xffff) != nlen) return -1;
            for (; len; len--) {
                int b = bits(in, 8);
                if (b < 0 || out_byte(o, (uint8_t)b)) return -1;
            }
        } else if (type == 1) {
            uint8_t l[288 + 30];
            for (int i = 0; i < 144; i++) l[i] = 8;
            for (int i = 144; i < 256; i++) l[i] = 9;
            for (int i = 256; i < 280; i++) l[i] = 7;
            for (int i = 280; i < 288; i++) l[i] = 8;
            huff_build(lens, l, 288);
            for (int i = 0; i < 30; i++) l[i] = 5;
            huff_build(dists, l, 30);
            if (codes(in, o, lens, dists)) return -1;
        } else if (type == 2) {
            static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            uint8_t l[288 + 30];
            int nlen = bits(in, 5), ndist = bits(in, 5), ncode = bits(in, 4);
            if (nlen < 0 || ndist < 0 || ncode < 0) return -1;
            nlen += 257;
            ndist += 1;
            ncode += 4;
            if (nlen > 286 || ndist > 30) return -1;
            memset(l, 0, sizeof(l));
            for (int i = 0; i < ncode; i++) {
                int v = bits(in, 3);
                if (v < 0) return -1;
                l[order[i]] = (uint8_t)v;
            }
            if (huff_build(lens, l, 19) != 0) return -1;
            for (int index = 0; index < nlen + ndist;) {
                int sym = decode(in, lens), len = 0, repeat;
                if (sym < 0) return -1;
                if (sym < 16) { l[index++] = (uint8_t)sym; continue; }
                if (sym == 16) {
                    if (!index) return -1;
                    len = l[index - 1];
                    repeat = bits(in, 2);
                    if (repeat < 0) return -1;
                    repeat += 3;
                } else if (sym == 17) {
                    repeat = bits(in, 3);
                    if (repeat < 0) return -1;
                    repeat += 3;
                } else {
                    repeat = bits(in, 7);
                    if (repeat < 0) return -1;
                    repeat += 11;
                }
                if (index + repeat > nlen + ndist) return -1;
                while (repeat--) l[index++] = (uint8_t)len;
            }
            if (!l[256]) return -1;
            int err = huff_build(lens, l, nlen);
            if (err < 0 || (err > 0 && nlen - lens->count[0] != 1)) return -1;
            err = huff_build(dists, l + nlen, ndist);
            if (err < 0 || (err > 0 && ndist - dists->count[0] != 1)) return -1;
            if (codes(in, o, lens, dists)) return -1;
        } else {
            return -1;
        }
    } while (!last);
    return 0;
}

/* Folders base/rel's parts ("" for none). */
static int make_folders(const char *base, const char *rel)
{
    char path[PC5_PATH];
    if (!rel[0]) return pc5_is_dir(base) ? 0 : -1;
    if (pc5_format(path, sizeof(path), "%s/%s", base, rel)) return -1;
    size_t at = strlen(base) + 1;
    for (char *slash = strchr(path + at, '/');; slash = strchr(slash + 1, '/')) {
        if (slash) *slash = 0;
        if (!pc5_is_dir(path) && mkdir(path, 0777) && !(errno == EEXIST && pc5_is_dir(path))) return -1;
        if (!slash) return 0;
        *slash = '/';
    }
}

int pc5_gamezip_unpack(const char *path, const char *dest, Pc5InnoProgress *progress, char *error, size_t size)
{
    Zip z;
    In in;
    Out o;
    Huff *huff = NULL;
    int r = -1, fd = -1;
    char shown[PC5_PATH] = "";

    memset(&in, 0, sizeof(in));
    memset(&o, 0, sizeof(o));
    if (zip_open(path, &z, error, size)) return -1;
    if (progress) {
        progress->total = z.info.bytes;
        progress->files = z.info.files;
    }
    in.buffer = pc5_alloc(CHUNK);
    o.window = pc5_alloc(1 << 16);
    huff = pc5_alloc(sizeof(Huff) * 2);
    if (!in.buffer || !o.window || !huff) {
        fail(error, size, N_("Out of memory"));
        goto out;
    }
    if (pc5_mkdirs(dest)) goto write_failed;
    for (uint32_t i = 0; i < z.count; i++) {
        const Entry *e = &z.entries[i];
        const char *name = z.names + e->name;
        char rel[PC5_PATH], target[PC5_PATH];
        if (e->skip) continue;
        if (progress && progress->cancel) { r = 1; goto out; }
        if (strlen(name) < z.strip) continue;   /* the top folder itself */
        pc5_copy(rel, sizeof(rel), name + z.strip);
        if (!rel[0]) continue;
        pc5_copy(shown, sizeof(shown), rel);
        size_t n = strlen(rel);
        if (e->folder) {
            rel[n - 1] = 0;
            if (make_folders(dest, rel)) goto write_failed;
            continue;
        }
        char *slash = strrchr(rel, '/');
        if (slash) *slash = 0;
        if (make_folders(dest, slash ? rel : "")) goto write_failed;
        if (slash) *slash = '/';
        if (pc5_join(target, sizeof(target), dest, rel)) goto damaged;
        /* its data, after its local header (whose name and extra field may be longer or shorter) */
        uint8_t local[30];
        if (read_at(z.fd, local, sizeof(local), e->local) || le32(local) != 0x04034b50u) goto damaged;
        uint64_t data_at = e->local + 30 + le16(local + 26) + le16(local + 28);
        if (data_at > z.directory_at || e->packed > z.directory_at - data_at) goto damaged;
        if ((fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0) goto write_failed;
        o.fd = fd;
        o.total = o.flushed = 0;
        o.limit = e->size;
        o.crc = 0;
        o.progress = progress;
        o.failed = o.cancelled = 0;
        if (e->method == 0) {
            for (uint64_t at = 0; at < e->size;) {
                size_t take = e->size - at < CHUNK ? (size_t)(e->size - at) : CHUNK;
                if (read_at(z.fd, in.buffer, take, data_at + at)) goto damaged;
                o.crc = crc_update(o.crc, in.buffer, take);
                if (write_all(fd, in.buffer, take)) goto write_failed;
                at += take;
                o.total = o.flushed = at;
                if (progress) {
                    progress->done += take;
                    if (progress->cancel) { r = 1; goto out; }
                }
            }
        } else {
            in.fd = z.fd;
            in.at = data_at;
            in.left = e->packed;
            in.have = in.pos = 0;
            in.bits = 0;
            in.count = 0;
            in.ended = 0;
            int bad = inflate_stream(&in, &o, &huff[0], &huff[1]);
            if (o.cancelled) { r = 1; goto out; }
            if (o.failed) goto write_failed;
            if (bad || out_flush(&o)) {
                if (o.cancelled) { r = 1; goto out; }
                if (o.failed) goto write_failed;
                goto damaged;
            }
        }
        if (o.total != e->size || o.crc != e->crc) goto damaged;
        if (close(fd)) { fd = -1; goto write_failed; }
        fd = -1;
        if (progress) progress->files_done++;
    }
    r = 0;
    goto out;
damaged:
    if (error && size && !error[0])
        snprintf(error, size, N_("The zip is damaged: %.160s doesn't unpack as the zip says it should."), shown);
    goto out;
write_failed:
    if (error && size && !error[0]) snprintf(error, size, N_("Files can't be written on the drive (%s)."), strerror(errno));
out:
    if (fd >= 0) close(fd);
    pc5_free(in.buffer);
    pc5_free(o.window);
    pc5_free(huff);
    zip_close(&z);
    return r;
}
