/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: Inno Setup installers unpacked (pc5_inno.h). The formats as innoextract reads them
 * (https://constexpr.org/innoextract/, Daniel Scharrer, zlib licence): its loader, setup data
 * versions, header, entry and data layouts, slices, chunks, call instruction filters and GOG
 * Galaxy parts, written again in C, for Inno Setup 5.0.0 to 6.4.0; 6.4.2 to 7.1 from Inno Setup's
 * own record definitions (Modern, below). Checked against Inno Setup's own installers, 5.3.11 to
 * 7.1.1: every file read to its checksum. */
#include "pc5_inno.h"
#include "pc5_cab.h"
#include "pc5_i18n.h"

#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/md5.h"
#include "mbedtls/sha1.h"
#include "mbedtls/sha256.h"

#define V(a, b, c) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8))
#define VX(a, b, c, d) (V(a, b, c) | (uint32_t)(d))

enum { HEADER_MAX = 256u << 20, PART_MAX = 512u << 20, IO = 1u << 20 };
enum { COMP_STORED, COMP_ZLIB, COMP_BZIP2, COMP_LZMA1, COMP_LZMA2 };
enum { SUM_NONE, SUM_MD5, SUM_SHA1, SUM_SHA256 };
enum { FILTER_NONE = 0, FILTER_4108 = 4108, FILTER_5200 = 5200, FILTER_5309 = 5309 };

static void fail(char *error, size_t size, const char *text)
{
    if (error && size) pc5_copy(error, size, text);
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

/* a's first n bytes are b's, case aside */
static int prefix_ci(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (!a[i] || pc5_lower((unsigned char)a[i]) != pc5_lower((unsigned char)b[i])) return 0;
    return 1;
}

/* n bytes from where the file is at: 0, or -1 (it ends first, or can't be read) */
static int read_full(int fd, void *out, size_t n)
{
    uint8_t *p = out;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int read_at(int fd, uint64_t at, void *out, size_t n)
{
    if (lseek(fd, (off_t)at, SEEK_SET) < 0) return -1;
    return read_full(fd, out, n);
}

/* ---- the loader: where the setup data is -------------------------------------------------- */

/* The file offset of RT_RCDATA resource id (its first language) in the PE file f, or 0. */
static uint64_t pe_resource(int f, uint32_t id, uint32_t *size_out)
{
    uint8_t h[24 + 112 + 16 * 8], sec[40], dir[16], ent[8];
    if (read_at(f, 0, h, 64) || h[0] != 'M' || h[1] != 'Z') return 0;
    uint32_t pe = le32(h + 0x3c);
    if (read_at(f, pe, h, 24 + 112 + 16 * 8) || memcmp(h, "PE\0\0", 4)) return 0;
    unsigned sections = le16(h + 6), opt_size = le16(h + 20), magic = le16(h + 24);
    unsigned dirs_at = magic == 0x20b ? 24 + 112 : magic == 0x10b ? 24 + 96 : 0;
    if (!dirs_at || dirs_at + 3 * 8 > 24u + opt_size) return 0;
    uint32_t rsrc_rva = le32(h + dirs_at + 2 * 8);
    if (!rsrc_rva) return 0;
    /* where an RVA is in the file */
    uint64_t table = (uint64_t)pe + 24 + opt_size, rsrc = 0;
    uint32_t sec_rva = 0, sec_raw = 0, sec_len = 0;
    for (unsigned i = 0; i < sections && i < 96; i++) {
        if (read_at(f, table + 40ull * i, sec, 40)) return 0;
        uint32_t va = le32(sec + 12), vsize = le32(sec + 8), raw_size = le32(sec + 16), raw = le32(sec + 20);
        uint32_t len = vsize > raw_size ? vsize : raw_size;
        if (rsrc_rva >= va && rsrc_rva < va + len) {
            sec_rva = va;
            sec_raw = raw;
            sec_len = len;
            rsrc = (uint64_t)raw + (rsrc_rva - va);
        }
    }
    if (!rsrc) return 0;
    /* type 10, then name id, then the first language */
    uint64_t at = rsrc;
    const uint32_t want[2] = { 10, id };
    for (int level = 0; level < 3; level++) {
        if (read_at(f, at, dir, 16)) return 0;
        unsigned named = le16(dir + 12), ids = le16(dir + 14), found = 0;
        for (unsigned i = 0; i < named + ids && i < 4096; i++) {
            if (read_at(f, at + 16 + 8ull * i, ent, 8)) return 0;
            uint32_t name = le32(ent), off = le32(ent + 4);
            if (level < 2 && ((name & 0x80000000u) || name != want[level])) continue;
            if (level < 2 && !(off & 0x80000000u)) return 0;
            if (level == 2 && (off & 0x80000000u)) return 0;
            at = rsrc + (off & 0x7fffffffu);
            found = 1;
            break;
        }
        if (!found) return 0;
    }
    if (read_at(f, at, ent, 8)) return 0;
    uint32_t data_rva = le32(ent), data_size = le32(ent + 4);
    if (data_rva < sec_rva || data_rva - sec_rva >= sec_len) return 0;
    *size_out = data_size;
    return (uint64_t)sec_raw + (data_rva - sec_rva);
}

typedef struct Loader {
    uint64_t header_offset, data_offset;
} Loader;

static uint32_t crc_more(uint32_t crc, const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = 1;
    }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
    return ~crc;
}

/* 0 found, -1 not an installer, -2 a loader newer or older than PC5 reads */
static int loader_at(int f, uint64_t at, Loader *out)
{
    static const uint8_t magic_4106[12] = { 'r', 'D', 'l', 'P', 't', 'S', '0', '7', 0x87, 'e', 'V', 'x' };
    static const uint8_t magic_5105a[12] = { 'r', 'D', 'l', 'P', 't', 'S', 0xcd, 0xe6, 0xd7, '{', 0x0b, '*' };
    static const uint8_t magic_5105b[12] = { 'n', 'S', '5', 'W', '7', 'd', 'T', 0x83, 0xaa, 0x1b, 0x0f, 'j' };
    uint8_t b[64];
    if (read_at(f, at, b, 12 + 4 * 9)) return -1;
    int v5105 = !memcmp(b, magic_5105a, 12) || !memcmp(b, magic_5105b, 12);
    if (!v5105 && memcmp(b, magic_4106, 12)) return memcmp(b, "rDlPtS", 6) ? -1 : -2;
    if (v5105 && le32(b + 12) == 2) {
        /* Inno Setup 6.5 and later: a table with 64-bit offsets, laid out as Delphi aligns it */
        if (read_at(f, at, b, 64) || crc_more(0, b, 60) != le32(b + 60)) return -1;
        out->header_offset = le64(b + 40);
        out->data_offset = le64(b + 48);
        return 0;
    }
    if (v5105 && le32(b + 12) != 1) return -2;
    size_t p = 12;
    if (v5105) p += 4;   /* revision */
    p += 4;              /* unused */
    p += 4;              /* exe offset */
    p += 4;              /* exe uncompressed size */
    p += 4;              /* exe checksum */
    out->header_offset = le32(b + p);
    out->data_offset = le32(b + p + 4);
    p += 8;
    if (crc_more(0, b, p) != le32(b + p)) return -1;
    return 0;
}

/* 0, -1 not an installer, -2 a loader PC5 doesn't read */
static int find_loader(int f, Loader *out)
{
    uint8_t b[12];
    if (!read_at(f, 0x30, b, 12) && !memcmp(b, "Inno", 4) && le32(b + 4) == ~le32(b + 8)) return loader_at(f, le32(b + 4), out);
    uint32_t size = 0;
    uint64_t at = pe_resource(f, 11111, &size);
    if (!at || size < 44) return -1;
    return loader_at(f, at, out);
}

/* ---- setup data versions ------------------------------------------------------------------ */

typedef struct Known {
    const char *name;
    uint32_t value;
    int unicode;
} Known;

static const Known versions[] = {
    { "Inno Setup Setup Data (5.0.0)", V(5, 0, 0), 0 },
    { "Inno Setup Setup Data (5.0.1)", V(5, 0, 1), 0 },
    { "Inno Setup Setup Data (5.0.3)", V(5, 0, 3), 0 },
    { "Inno Setup Setup Data (5.0.4)", V(5, 0, 4), 0 },
    { "Inno Setup Setup Data (5.1.0)", V(5, 1, 0), 0 },
    { "Inno Setup Setup Data (5.1.2)", V(5, 1, 2), 0 },
    { "Inno Setup Setup Data (5.1.7)", V(5, 1, 7), 0 },
    { "Inno Setup Setup Data (5.1.10)", V(5, 1, 10), 0 },
    { "Inno Setup Setup Data (5.1.13)", V(5, 1, 13), 0 },
    { "Inno Setup Setup Data (5.2.0)", V(5, 2, 0), 0 },
    { "Inno Setup Setup Data (5.2.1)", V(5, 2, 1), 0 },
    { "Inno Setup Setup Data (5.2.3)", V(5, 2, 3), 0 },
    { "Inno Setup Setup Data (5.2.5)", V(5, 2, 5), 0 },
    { "Inno Setup Setup Data (5.2.5) (u)", V(5, 2, 5), 1 },
    { "Inno Setup Setup Data (5.3.0)", V(5, 3, 0), 0 },
    { "Inno Setup Setup Data (5.3.0) (u)", V(5, 3, 0), 1 },
    { "Inno Setup Setup Data (5.3.3)", V(5, 3, 3), 0 },
    { "Inno Setup Setup Data (5.3.3) (u)", V(5, 3, 3), 1 },
    { "Inno Setup Setup Data (5.3.5)", V(5, 3, 5), 0 },
    { "Inno Setup Setup Data (5.3.5) (u)", V(5, 3, 5), 1 },
    { "Inno Setup Setup Data (5.3.6)", V(5, 3, 6), 0 },
    { "Inno Setup Setup Data (5.3.6) (u)", V(5, 3, 6), 1 },
    { "Inno Setup Setup Data (5.3.7)", V(5, 3, 7), 0 },
    { "Inno Setup Setup Data (5.3.7) (u)", V(5, 3, 7), 1 },
    { "Inno Setup Setup Data (5.3.8)", V(5, 3, 8), 0 },
    { "Inno Setup Setup Data (5.3.8) (u)", V(5, 3, 8), 1 },
    { "Inno Setup Setup Data (5.3.9)", V(5, 3, 9), 0 },
    { "Inno Setup Setup Data (5.3.9) (u)", V(5, 3, 9), 1 },
    { "Inno Setup Setup Data (5.3.10)", V(5, 3, 10), 0 },
    { "Inno Setup Setup Data (5.3.10) (u)", V(5, 3, 10), 1 },
    { "", VX(5, 3, 10, 1), 0 },
    { "", VX(5, 3, 10, 1), 1 },
    { "Inno Setup Setup Data (5.4.2)", V(5, 4, 2), 0 },
    { "Inno Setup Setup Data (5.4.2) (u)", V(5, 4, 2), 1 },
    { "", VX(5, 4, 2, 1), 0 },
    { "", VX(5, 4, 2, 1), 1 },
    { "Inno Setup Setup Data (5.5.0)", V(5, 5, 0), 0 },
    { "Inno Setup Setup Data (5.5.0) (u)", V(5, 5, 0), 1 },
    { "", VX(5, 5, 0, 1), 0 },
    { "", VX(5, 5, 0, 1), 1 },
    { "Inno Setup Setup Data (5.5.6)", V(5, 5, 6), 0 },
    { "Inno Setup Setup Data (5.5.6) (u)", V(5, 5, 6), 1 },
    { "Inno Setup Setup Data (5.5.7)", V(5, 5, 7), 0 },
    { "Inno Setup Setup Data (5.5.7) (u)", V(5, 5, 7), 1 },
    { "Inno Setup Setup Data (5.5.7) (U)", V(5, 5, 7), 1 },
    { "Inno Setup Setup Data (5.5.8) (u)", V(5, 5, 7), 1 },
    { "", VX(5, 5, 7, 1), 0 },
    { "", VX(5, 5, 7, 1), 1 },
    { "Inno Setup Setup Data (5.6.0)", V(5, 6, 0), 0 },
    { "Inno Setup Setup Data (5.6.0) (u)", V(5, 6, 0), 1 },
    { "Inno Setup Setup Data (5.6.2)", V(5, 6, 2), 0 },
    { "Inno Setup Setup Data (5.6.2) (u)", V(5, 6, 2), 1 },
    { "Inno Setup Setup Data (6.0.0) (u)", V(6, 0, 0), 1 },
    { "Inno Setup Setup Data (6.1.0) (u)", V(6, 1, 0), 1 },
    { "Inno Setup Setup Data (6.3.0)", V(6, 3, 0), 1 },
    { "Inno Setup Setup Data (6.4.0)", V(6, 4, 0), 1 },
    { "Inno Setup Setup Data (6.4.0.1)", VX(6, 4, 0, 1), 1 },
    /* read by the table below (Modern), from Inno Setup's own record definitions */
    { "Inno Setup Setup Data (6.4.2)", V(6, 4, 2), 1 },
    { "Inno Setup Setup Data (6.4.3)", V(6, 4, 3), 1 },
    { "Inno Setup Setup Data (6.5.0)", V(6, 5, 0), 1 },
    { "Inno Setup Setup Data (6.5.2)", V(6, 5, 2), 1 },
    { "Inno Setup Setup Data (6.6.0)", V(6, 6, 0), 1 },
    { "Inno Setup Setup Data (6.6.1)", V(6, 6, 1), 1 },
    { "Inno Setup Setup Data (6.7.0)", V(6, 7, 0), 1 },
    { "Inno Setup Setup Data (7.0.0.3)", VX(7, 0, 0, 3), 1 },
    { "Inno Setup Setup Data (7.1.1)", V(7, 1, 1), 1 },
};
enum { VERSIONS = sizeof(versions) / sizeof(versions[0]) };

typedef struct Ver {
    uint32_t v;
    int unicode;
} Ver;

/* The next version with the same strings after v, or 0. */
static uint32_t version_next(Ver ver)
{
    for (int i = 0; i < VERSIONS; i++)
        if (versions[i].value > ver.v && versions[i].value <= VX(6, 4, 0, 1) && versions[i].unicode == ver.unicode)
            return versions[i].value;
    return 0;
}

/* Versions setup wrote without a new data version of their own: tried in turn. */
static int version_ambiguous(uint32_t v)
{
    return v == V(5, 3, 10) || v == V(5, 4, 2) || v == V(5, 5, 0) || v == V(5, 5, 7) || v == VX(5, 5, 7, 1);
}

static void version_text(Ver ver, char *out, size_t size)
{
    unsigned a = ver.v >> 24, b = (ver.v >> 16) & 0xff, c = (ver.v >> 8) & 0xff, d = ver.v & 0xff;
    if (d) pc5_format(out, size, "%u.%u.%u.%u%s", a, b, c, d, ver.unicode && a < 6 ? " (unicode)" : "");
    else pc5_format(out, size, "%u.%u.%u%s", a, b, c, ver.unicode && a < 6 ? " (unicode)" : "");
}

/* 0 known, 1 not known but in the range read (tried as ambiguous), -1 not Inno Setup, -2 too
 * old, -3 too new. */
static int version_parse(const uint8_t raw[64], Ver *out)
{
    char text[65];
    memcpy(text, raw, 64);
    text[64] = 0;
    for (int i = 0; i < VERSIONS; i++)
        if (versions[i].name[0] && !strcmp(text, versions[i].name)) {
            out->v = versions[i].value;
            out->unicode = versions[i].unicode;
            return 0;
        }
    if (!strstr(text, "Inno Setup")) return -1;
    if (!strncmp(text, "i1.", 3) || !strncmp(text, "i2.", 3)) return -2;
    for (const char *p = strchr(text, '('); p; p = strchr(p + 1, '(')) {
        unsigned a, b, c, d = 0;
        if (sscanf(p, "(%u.%u.%u.%u", &a, &b, &c, &d) < 3 || a > 255 || b > 255 || c > 255 || d > 255) continue;
        out->v = VX(a, b, c, d);
        out->unicode = a >= 6 || strstr(text, "(u)") || strstr(text, "(U)");
        if (out->v < V(5, 0, 0)) return -2;
        if (out->v > VX(6, 4, 0, 1)) return -3;   /* the newer ones only as they are listed */
        return 1;
    }
    return -1;
}

/* ---- the setup data ----------------------------------------------------------------------- */

typedef struct Rd {
    const uint8_t *p;
    size_t n, at;
    int bad;
} Rd;

static const uint8_t *rd_take(Rd *r, size_t n)
{
    if (r->bad || n > r->n - r->at) {
        r->bad = 1;
        return NULL;
    }
    const uint8_t *p = r->p + r->at;
    r->at += n;
    return p;
}
static void rd_skip(Rd *r, size_t n) { (void)rd_take(r, n); }
static uint8_t rd_u8(Rd *r) { const uint8_t *p = rd_take(r, 1); return p ? p[0] : 0; }
static uint32_t rd_u32(Rd *r) { const uint8_t *p = rd_take(r, 4); return p ? le32(p) : 0; }
static uint64_t rd_u64(Rd *r) { const uint8_t *p = rd_take(r, 8); return p ? le64(p) : 0; }
/* a string's bytes, as stored (length, then the bytes) */
static const uint8_t *rd_raw(Rd *r, uint32_t *len)
{
    *len = rd_u32(r);
    return rd_take(r, *len);
}
static void rd_str_skip(Rd *r)
{
    uint32_t len;
    (void)rd_raw(r, &len);
}

/* windows-1252's 0x80 to 0x9f */
static const uint16_t cp1252[32] = { 0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160,
                                     0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
                                     0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178 };

static int put_utf8(Pc5Buf *b, uint32_t c)
{
    uint8_t u[4];
    size_t n;
    if (c < 0x80) u[0] = (uint8_t)c, n = 1;
    else if (c < 0x800) u[0] = (uint8_t)(0xc0 | c >> 6), u[1] = (uint8_t)(0x80 | (c & 63)), n = 2;
    else if (c < 0x10000) u[0] = (uint8_t)(0xe0 | c >> 12), u[1] = (uint8_t)(0x80 | ((c >> 6) & 63)), u[2] = (uint8_t)(0x80 | (c & 63)), n = 3;
    else u[0] = (uint8_t)(0xf0 | c >> 18), u[1] = (uint8_t)(0x80 | ((c >> 12) & 63)), u[2] = (uint8_t)(0x80 | ((c >> 6) & 63)),
         u[3] = (uint8_t)(0x80 | (c & 63)), n = 4;
    return pc5_buf_put(b, u, n);
}

typedef struct Setup Setup;

/* The installer's text in UTF-8, kept in s->text: its offset there (0 is ""), or 0 on a failure. */
static uint32_t text_add(Setup *s, const uint8_t *raw, uint32_t len, int utf16);

typedef struct IFile {
    uint32_t dest, languages, check, before, after, components;
    uint32_t location;
    int temp, dont_copy, uninst;
    /* GOG Galaxy: a file in parts (the first part's entry carries it, the others are dropped) */
    int galaxy, galaxy_dropped;
    uint64_t galaxy_size;
    uint32_t galaxy_first, galaxy_parts;   /* in s->parts */
    uint32_t galaxy_languages;             /* its check_if_install languages ("en-US#de-DE#") */
    uint32_t galaxy_arch;                  /* and architectures ("32#", "64#") */
} IFile;

typedef struct IData {
    uint32_t first_slice, last_slice;
    uint64_t chunk_offset;
    uint64_t offset, size, chunk_size;
    uint8_t sum[32];
    int sum_type, filter, compression, encrypted;
    uint64_t galaxy_size;   /* a GOG Galaxy part: its size inflated, else 0 */
} IData;

typedef struct IDir {
    uint32_t name, languages, check;
    int temp;
} IDir;

typedef struct Part {
    uint32_t data;      /* its data entry */
    uint64_t at;        /* where it goes in the file */
} Part;

struct Setup {
    Ver ver;
    Pc5Buf text;
    uint32_t app_name, publisher, publisher_url, support_url, updates_url, base_name;
    int compression, encrypted, mode64;
    uint32_t slices_per_disk;
    uint32_t *languages;
    uint32_t language_count;
    IFile *files;
    uint32_t file_count;
    IDir *dirs;
    uint32_t dir_count;
    IData *data;
    uint32_t data_count;
    Part *parts;
    uint32_t part_count;
    int gog;
};

static uint32_t text_add(Setup *s, const uint8_t *raw, uint32_t len, int utf16)
{
    if (!len || !raw) return 0;
    uint32_t at = (uint32_t)s->text.len;
    if (utf16) {
        for (uint32_t i = 0; i + 1 < len; i += 2) {
            uint32_t c = le16(raw + i);
            if (c >= 0xd800 && c < 0xdc00 && i + 3 < len) {
                uint32_t low = le16(raw + i + 2);
                if (low >= 0xdc00 && low < 0xe000) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                    i += 2;
                }
            }
            if (!c) c = '?';
            if (put_utf8(&s->text, c)) return 0;
        }
    } else {
        for (uint32_t i = 0; i < len; i++) {
            uint32_t c = raw[i];
            if (c >= 0x80 && c < 0xa0) c = cp1252[c - 0x80];
            if (!c) c = '?';
            if (put_utf8(&s->text, c)) return 0;
        }
    }
    if (pc5_buf_put(&s->text, "", 1)) return 0;
    return at;
}

static const char *T_(const Setup *s, uint32_t at) { return at ? (const char *)s->text.data + at : ""; }

/* an encoded string (UTF-16 in a Unicode installer) */
static uint32_t rd_text(Rd *r, Setup *s)
{
    uint32_t len;
    const uint8_t *raw = rd_raw(r, &len);
    return text_add(s, raw, len, s->ver.unicode);
}

/* Flag sets: a byte for every 8 flags, 3 bytes padded to 4. */
static void rd_flags(Rd *r, int count, uint8_t *out, int max)
{
    int bytes = (count + 7) / 8;
    memset(out, 0, (size_t)max);
    for (int i = 0; i < bytes; i++) {
        uint8_t b = rd_u8(r);
        if (i < max) out[i] = b;
    }
    if (bytes == 3) rd_skip(r, 1);
}
static int flag(const uint8_t *flags, int index) { return index >= 0 && (flags[index / 8] >> (index % 8)) & 1; }

static void rd_winver(Rd *r) { rd_skip(r, 20); }   /* two versions: build, minor, major, NT's too, service pack */

/* components, tasks, languages, check, after and before install */
static void rd_condition(Rd *r, Setup *s, uint32_t *components, uint32_t *languages, uint32_t *check, uint32_t *after,
                         uint32_t *before)
{
    uint32_t c = rd_text(r, s);
    if (components) *components = c;
    rd_str_skip(r);   /* tasks */
    uint32_t l = rd_text(r, s);
    if (languages) *languages = l;
    uint32_t k = rd_text(r, s);
    if (check) *check = k;
    uint32_t a = rd_text(r, s);
    if (after) *after = a;
    uint32_t b = rd_text(r, s);
    if (before) *before = b;
}

static int parse_header(Rd *r, Setup *s, uint32_t counts[16])
{
    const uint32_t v = s->ver.v;
    s->app_name = rd_text(r, s);
    rd_str_skip(r);                         /* AppVerName */
    rd_str_skip(r);                         /* AppId */
    rd_str_skip(r);                         /* AppCopyright */
    s->publisher = rd_text(r, s);
    s->publisher_url = rd_text(r, s);
    if (v >= V(5, 1, 13)) rd_str_skip(r);   /* AppSupportPhone */
    s->support_url = rd_text(r, s);
    s->updates_url = rd_text(r, s);
    rd_str_skip(r);                         /* AppVersion */
    rd_str_skip(r);                         /* DefaultDirName */
    rd_str_skip(r);                         /* DefaultGroupName */
    s->base_name = rd_text(r, s);           /* OutputBaseFilename */
    if (v < V(5, 2, 5)) for (int i = 0; i < 3; i++) rd_str_skip(r);   /* license, info before and after */
    rd_str_skip(r);                         /* UninstallFilesDir */
    rd_str_skip(r);                         /* UninstallDisplayName */
    rd_str_skip(r);                         /* UninstallDisplayIcon */
    rd_str_skip(r);                         /* AppMutex */
    rd_str_skip(r);                         /* DefaultUserInfoName */
    rd_str_skip(r);                         /* DefaultUserInfoOrg */
    rd_str_skip(r);                         /* DefaultUserInfoSerial */
    if (v < V(5, 2, 5)) rd_str_skip(r);     /* compiled code */
    for (int i = 0; i < 4; i++) rd_str_skip(r);   /* AppReadmeFile, AppContact, AppComments, AppModifyPath */
    if (v >= V(5, 3, 8)) rd_str_skip(r);    /* CreateUninstallRegKey */
    if (v >= V(5, 3, 10)) rd_str_skip(r);   /* Uninstallable */
    if (v >= V(5, 5, 0)) rd_str_skip(r);    /* CloseApplicationsFilter */
    if (v >= V(5, 5, 6)) rd_str_skip(r);    /* SetupMutex */
    if (v >= V(5, 6, 1)) rd_str_skip(r), rd_str_skip(r);   /* ChangesEnvironment, ChangesAssociations */
    uint32_t arch64_expr = 0;
    if (v >= V(6, 3, 0)) {
        rd_str_skip(r);                      /* ArchitecturesAllowed */
        arch64_expr = rd_text(r, s);         /* ArchitecturesInstallIn64BitMode */
    }
    if (v >= V(5, 2, 5)) for (int i = 0; i < 3; i++) rd_str_skip(r);
    if (v >= V(5, 2, 1) && v < V(5, 3, 10)) rd_str_skip(r);   /* uninstaller signature */
    if (v >= V(5, 2, 5)) rd_str_skip(r);    /* compiled code */
    if (!s->ver.unicode) rd_skip(r, 32);    /* lead bytes */
    for (int i = 0; i < 15; i++) counts[i] = rd_u32(r);
    /* languages, messages, permissions, types, components, tasks, directories, files, data,
     * icons, ini, registry, delete, uninstall delete, run; then uninstall run */
    counts[15] = rd_u32(r);
    rd_winver(r);                            /* MinVersion, OnlyBelowVersion */
    if (v < VX(6, 4, 0, 1)) rd_skip(r, 8);   /* BackColor, BackColor2 */
    if (v < V(5, 5, 7)) rd_skip(r, 4);       /* WizardImageBackColor */
    if (v < V(5, 0, 4)) rd_skip(r, 4);       /* WizardSmallImageBackColor */
    if (v >= V(6, 0, 0)) rd_skip(r, 1 + 8);  /* WizardStyle, WizardSizePercent */
    if (v >= V(5, 5, 7)) rd_skip(r, 1);      /* WizardImageAlphaFormat */
    rd_skip(r, v >= V(6, 4, 0) ? 4 : v >= V(5, 3, 9) ? 20 : 16);   /* password hash */
    rd_skip(r, v >= V(6, 4, 0) ? 44 : 8);   /* password salt */
    rd_skip(r, 8);                           /* ExtraDiskSpaceRequired */
    s->slices_per_disk = rd_u32(r);
    rd_skip(r, 1);                           /* UninstallLogMode */
    rd_skip(r, 1);                           /* DirExistsWarning */
    rd_skip(r, 1);                           /* PrivilegesRequired */
    if (v >= V(5, 7, 0)) rd_skip(r, 1);      /* PrivilegesRequiredOverridesAllowed */
    rd_skip(r, 2);                           /* ShowLanguageDialog, LanguageDetectionMethod */
    uint8_t comp = rd_u8(r);
    if (v >= V(5, 3, 9)) s->compression = comp == 0 ? COMP_STORED : comp == 1 ? COMP_ZLIB : comp == 2 ? COMP_BZIP2 : comp == 3 ? COMP_LZMA1 : comp == 4 ? COMP_LZMA2 : -1;
    else s->compression = comp == 0 ? COMP_STORED : comp == 1 ? COMP_ZLIB : comp == 2 ? COMP_BZIP2 : comp == 3 ? COMP_LZMA1 : -1;
    if (s->compression < 0) return -1;
    if (v >= V(6, 3, 0)) {
        const char *e = T_(s, arch64_expr);
        s->mode64 = strstr(e, "x64") || strstr(e, "arm64") || strstr(e, "win64");
    } else if (v >= V(5, 1, 0)) {
        rd_skip(r, 1);                       /* ArchitecturesAllowed */
        s->mode64 = (rd_u8(r) & (1 << 2)) != 0;   /* in 64-bit mode on x64 */
    }
    if (v >= V(5, 2, 1) && v < V(5, 3, 10)) rd_skip(r, 8);
    if (v >= V(5, 3, 3)) rd_skip(r, 2);      /* DisableDirPage, DisableProgramGroupPage */
    if (v >= V(5, 5, 0)) rd_skip(r, 8);      /* UninstallDisplaySize */
    else if (v >= V(5, 3, 6)) rd_skip(r, 4);
    if (v == VX(5, 3, 10, 1) || v == VX(5, 4, 2, 1) || v == VX(5, 5, 0, 1)) rd_skip(r, 1);
    /* the options */
    int n = 0, encryption = -1;
    n++;                                     /* DisableStartupPrompt */
    if (v < V(5, 3, 10)) n++;                /* Uninstallable */
    n++;                                     /* CreateAppDir */
    if (v < V(5, 3, 3)) n++;                 /* DisableDirPage */
    if (v < V(5, 3, 3)) n++;                 /* DisableProgramGroupPage */
    n++;                                     /* AllowNoIcons */
    n++;                                     /* AlwaysRestart */
    n++;                                     /* AlwaysUsePersonalGroup */
    if (v < VX(6, 4, 0, 1)) n += 4;          /* WindowVisible, ShowCaption, Resizable, StartMaximized */
    n++;                                     /* EnableDirDoesntExistWarning */
    n++;                                     /* Password */
    n++;                                     /* AllowRootDirectory */
    n++;                                     /* DisableFinishedPage */
    if (v < V(5, 6, 1)) n++;                 /* ChangesAssociations */
    if (v < V(5, 3, 8)) n++;                 /* CreateUninstallRegKey */
    n++;                                     /* UsePreviousAppDir */
    if (v < VX(6, 4, 0, 1)) n++;             /* BackColorHorizontal */
    n += 3;                                  /* UsePreviousGroup, UpdateUninstallLogAppName, UsePreviousSetupType */
    n += 6;                                  /* DisableReadyMemo ... DisableReadyPage */
    n += 2;                                  /* AlwaysShowDirOnReadyPage, AlwaysShowGroupOnReadyPage */
    n++;                                     /* AllowUNCPath */
    n += 2;                                  /* UserInfoPage, UsePreviousUserInfo */
    n++;                                     /* UninstallRestartComputer */
    n++;                                     /* RestartIfNeededByRun */
    n++;                                     /* ShowTasksTreeLines */
    n++;                                     /* AllowCancelDuringInstall */
    n++;                                     /* WizardImageStretch */
    n += 2;                                  /* AppendDefaultDirName, AppendDefaultGroupName */
    encryption = n++;                        /* EncryptionUsed */
    if (v >= V(5, 0, 4) && v < V(5, 6, 1)) n++;   /* ChangesEnvironment */
    if (v >= V(5, 1, 7) && !s->ver.unicode) n++;  /* ShowUndisplayableLanguages */
    if (v >= V(5, 1, 13)) n++;               /* SetupLogging */
    if (v >= V(5, 2, 1)) n++;                /* SignedUninstaller */
    if (v >= V(5, 3, 8)) n++;                /* UsePreviousLanguage */
    if (v >= V(5, 3, 9)) n++;                /* DisableWelcomePage */
    if (v >= V(5, 5, 0)) n += 3;             /* CloseApplications, RestartApplications, AllowNetworkDrive */
    if (v >= V(5, 5, 7)) n++;                /* ForceCloseApplications */
    if (v >= V(6, 0, 0)) n += 3;             /* AppNameHasConsts, UsePreviousPrivileges, WizardResizable */
    if (v >= V(6, 3, 0)) n++;                /* UninstallLogging */
    uint8_t flags[8];
    rd_flags(r, n, flags, sizeof(flags));
    s->encrypted = flag(flags, encryption);
    return r->bad ? -1 : 0;
}

static int parse_language(Rd *r, Setup *s, uint32_t *name)
{
    const uint32_t v = s->ver.v;
    *name = rd_text(r, s);
    rd_str_skip(r);                          /* LanguageName */
    if (v == VX(5, 5, 7, 1)) rd_str_skip(r);
    for (int i = 0; i < 4; i++) rd_str_skip(r);   /* fonts */
    rd_str_skip(r);                          /* data */
    for (int i = 0; i < 3; i++) rd_str_skip(r);   /* license, info before and after */
    rd_skip(r, 4);                           /* LanguageID */
    if (!s->ver.unicode) rd_skip(r, 4);      /* LanguageCodePage */
    else if (v < V(5, 3, 0)) rd_skip(r, 4);
    rd_skip(r, 4 * 4);                       /* font sizes */
    if (v == VX(5, 5, 7, 1)) rd_skip(r, 4);
    if (v >= V(5, 2, 3)) rd_skip(r, 1);      /* RightToLeft */
    return r->bad ? -1 : 0;
}

static void skip_message(Rd *r) { rd_str_skip(r); rd_str_skip(r); rd_skip(r, 4); }
static void skip_permission(Rd *r) { rd_str_skip(r); }
static void skip_type(Rd *r)
{
    for (int i = 0; i < 4; i++) rd_str_skip(r);   /* name, description, languages, check */
    rd_winver(r);
    rd_skip(r, 1 + 1 + 8);                   /* flags, type, size */
}
static void skip_component(Rd *r)
{
    for (int i = 0; i < 5; i++) rd_str_skip(r);   /* name, description, types, languages, check */
    rd_skip(r, 8 + 4 + 1);                   /* extra disk space, level, used */
    rd_winver(r);
    rd_skip(r, 1 + 8);                       /* flags, size */
}
static void skip_task(Rd *r)
{
    for (int i = 0; i < 6; i++) rd_str_skip(r);
    rd_skip(r, 4 + 1);
    rd_winver(r);
    rd_skip(r, 1);
}

static void parse_dir(Rd *r, Setup *s, IDir *d)
{
    uint8_t flags[1];
    d->name = rd_text(r, s);
    rd_condition(r, s, NULL, &d->languages, &d->check, NULL, NULL);
    rd_skip(r, 4);                           /* attributes */
    rd_winver(r);
    rd_skip(r, 2);                           /* permission */
    rd_flags(r, s->ver.v >= V(5, 2, 0) ? 5 : 3, flags, 1);
    d->temp = flag(flags, 1);                /* DeleteAfterInstall */
}

static void parse_file(Rd *r, Setup *s, IFile *f)
{
    const uint32_t v = s->ver.v;
    uint8_t flags[4];
    rd_str_skip(r);                          /* source */
    f->dest = rd_text(r, s);
    rd_str_skip(r);                          /* font name */
    if (v >= V(5, 2, 5)) rd_str_skip(r);     /* strong assembly name */
    rd_condition(r, s, &f->components, &f->languages, &f->check, &f->after, &f->before);
    rd_winver(r);
    f->location = rd_u32(r);
    rd_skip(r, 4 + 8 + 2);                   /* attributes, external size, permission */
    int n = 24;                              /* ConfirmOverwrite ... DontVerifyChecksum */
    if (v >= V(5, 0, 3)) n++;                /* UninsNoSharedFilePrompt */
    if (v >= V(5, 1, 0)) n++;                /* CreateAllSubDirs */
    if (v >= V(5, 1, 2)) n += 2;             /* 32bit, 64bit */
    if (v >= V(5, 2, 0)) n += 3;             /* ExternalSizePreset, SetNtfsCompression, UnsetNtfsCompression */
    if (v >= V(5, 2, 5)) n++;                /* GacInstall */
    rd_flags(r, n, flags, sizeof(flags));
    f->temp = flag(flags, 3);                /* DeleteAfterInstall */
    f->dont_copy = flag(flags, 19);          /* DontCopy */
    f->uninst = rd_u8(r) != 0;               /* the uninstaller, made by setup */
}

static void skip_icon(Rd *r, Setup *s)
{
    const uint32_t v = s->ver.v;
    for (int i = 0; i < 6; i++) rd_str_skip(r);
    for (int i = 0; i < 6; i++) rd_str_skip(r);   /* condition */
    if (v >= V(5, 3, 5)) rd_str_skip(r);
    if (v >= V(6, 1, 0)) rd_skip(r, 16);
    rd_winver(r);
    rd_skip(r, 4 + 4 + 1 + 2 + 1);           /* icon index, show command, close on exit, hotkey, flags */
}
static void skip_ini(Rd *r)
{
    for (int i = 0; i < 4 + 6; i++) rd_str_skip(r);
    rd_winver(r);
    rd_skip(r, 1);
}
static void skip_registry(Rd *r, Setup *s)
{
    uint8_t flags[2];
    for (int i = 0; i < 3 + 6; i++) rd_str_skip(r);
    rd_winver(r);
    rd_skip(r, 4 + 2 + 1);                   /* hive, permission, type */
    rd_flags(r, s->ver.v >= V(5, 1, 0) ? 12 : 10, flags, 2);
}
static void skip_delete(Rd *r)
{
    for (int i = 0; i < 1 + 6; i++) rd_str_skip(r);
    rd_winver(r);
    rd_skip(r, 1);
}
static void skip_run(Rd *r, Setup *s)
{
    const uint32_t v = s->ver.v;
    uint8_t flags[2];
    int strings = 5 + (v >= V(5, 1, 13)) + 1;   /* name, parameters, working dir, run once id, status, verb, description */
    for (int i = 0; i < strings + 6; i++) rd_str_skip(r);
    rd_winver(r);
    rd_skip(r, 4 + 1);                       /* show command, wait */
    int n = 7;                               /* ShellExec ... HideWizard */
    if (v >= V(5, 1, 10)) n += 2;
    if (v >= V(5, 2, 0)) n++;
    if (v >= V(6, 1, 0)) n++;
    if (v >= V(6, 3, 0)) n++;
    rd_flags(r, n, flags, 2);
}

static void parse_data(Rd *r, Setup *s, IData *d)
{
    const uint32_t v = s->ver.v;
    uint8_t flags[2];
    d->first_slice = rd_u32(r);
    d->last_slice = rd_u32(r);
    d->chunk_offset = rd_u32(r);
    d->offset = rd_u64(r);
    d->size = rd_u64(r);
    d->chunk_size = rd_u64(r);
    size_t sum = v >= V(6, 4, 0) ? 32 : v >= V(5, 3, 9) ? 20 : 16;
    const uint8_t *p = rd_take(r, sum);
    if (p) memcpy(d->sum, p, sum);
    d->sum_type = v >= V(6, 4, 0) ? SUM_SHA256 : v >= V(5, 3, 9) ? SUM_SHA1 : SUM_MD5;
    rd_skip(r, 8 + 8);                       /* time, file version */
    int n = 8;                               /* VersionInfoValid ... ChunkCompressed */
    if (v >= V(5, 1, 13)) n++;               /* SolidBreak */
    if (v >= V(5, 5, 7) && v < V(6, 3, 0)) n += 2;   /* Sign, SignOnce */
    rd_flags(r, n, flags, 2);
    if (v >= V(6, 3, 0)) rd_skip(r, 1);      /* sign mode */
    d->encrypted = flag(flags, 6);
    d->compression = flag(flags, 7) ? s->compression : COMP_STORED;
    d->filter = !flag(flags, 4) ? FILTER_NONE : v < V(5, 2, 0) ? FILTER_4108 : v < V(5, 3, 9) ? FILTER_5200 : FILTER_5309;
}

/* One of the setup data's blocks, from at: its bytes, and where the next starts. 0, or -1. */
static int read_block(int f, uint64_t at, int wide, Pc5Buf *out, uint64_t *next)
{
    /* its CRC-32, then the size stored (64-bit from Inno Setup 6.7) and whether it is compressed */
    uint8_t h[13];
    size_t hn = wide ? 13 : 9;
    if (read_at(f, at, h, hn) || crc_more(0, h + 4, hn - 4) != le32(h)) return -1;
    uint64_t wide_size = wide ? le64(h + 4) : le32(h + 4);
    int compressed = h[hn - 1] != 0;
    if (wide_size > HEADER_MAX) return -1;
    uint32_t stored = (uint32_t)wide_size;
    uint8_t *raw = pc5_alloc(stored + 1u);
    Pc5Buf plain = { 0 };
    int r = -1;
    if (!raw || read_full(f, raw, stored)) goto done;
    /* chunks of 4096 bytes, each after its CRC-32 */
    for (uint32_t p = 0; p < stored;) {
        if (stored - p < 5) goto done;
        uint32_t len = stored - p - 4 < 4096 ? stored - p - 4 : 4096;
        if (crc_more(0, raw + p + 4, len) != le32(raw + p)) goto done;
        if (pc5_buf_put(&plain, raw + p + 4, len)) goto done;
        p += 4 + len;
    }
    if (!compressed) {
        *out = plain;
        plain = (Pc5Buf){ 0 };
        r = 0;
    } else {
        /* LZMA1: its five properties' bytes, then the data, to its end */
        if (plain.len < 5) goto done;
        Pc5LzmaStream *z = pc5_lzma_stream_new(0, plain.data);
        if (!z) goto done;
        size_t in_at = 5;
        Pc5Buf made = { 0 };
        for (;;) {
            if (pc5_buf_reserve(&made, 1 << 16)) break;
            size_t in = plain.len - in_at, room = made.cap - made.len - 1;
            if (made.len + room > HEADER_MAX) room = HEADER_MAX - made.len;
            if (!room) break;
            int st = pc5_lzma_stream_run(z, plain.data + in_at, &in, made.data + made.len, &room);
            in_at += in;
            made.len += room;
            if (st < 0) break;
            if (st == 1 || (!in && !room)) { r = 0; break; }
        }
        pc5_lzma_stream_free(z);
        if (r) pc5_buf_free(&made);
        else *out = made;
    }
    *next = at + hn + stored;
done:
    pc5_free(raw);
    pc5_buf_free(&plain);
    return r;
}

static void setup_free(Setup *s)
{
    pc5_buf_free(&s->text);
    pc5_free(s->languages);
    pc5_free(s->files);
    pc5_free(s->dirs);
    pc5_free(s->data);
    pc5_free(s->parts);
    memset(s, 0, sizeof(*s));
}

/* ---- Inno Setup 6.4 and later --------------------------------------------------------------- */

/* How each data version stores its records: each is its strings (length, then UTF-16), its
 * AnsiStrings, then the rest of the packed record as it is in memory. Computed from
 * Shared.Struct.pas of each release (https://github.com/jrsoftware/issrc): the record sizes,
 * and the offsets of the fields PC5 reads. */
typedef struct Rec {
    uint8_t strings, ansi, tail;
} Rec;

typedef struct Modern {
    uint32_t v;
    int loader2, encryption_header, wide_blocks;
    Rec header;
    int counts, compress_at, slices_at, options_at, encryption_bit;   /* encryption_bit -1: in the encryption header */
    int s_base, s_arch64, s_7zip;                                     /* header strings, -1 none */
    Rec language, message, permission, type, component, task, dir, issig, file, icon, ini, registry, del, run, location;
    int file_location_at, file_options_at, file_type_at;
    int location_wide, location_flags_at, flag_call, flag_encrypted, flag_compressed;
    int wizard;   /* the wizard's picture lists: 2, 4 or 6 (from 4, a count of -1 is "the same as before") */
} Modern;

static const Modern moderns[] = {
    { VX(6, 4, 0, 1), 0, 0, 0, { 32, 4, 177 }, 16, 160, 150, 171, 31, 12, 31, -1,
      { 6, 4, 21 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 0, 0, 0 },
      { 10, 0, 43 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 87 },
      20, 38, 42, 0, 84, 4, 6, 7, 2 },
    { V(6, 4, 2), 0, 0, 0, { 33, 4, 177 }, 16, 160, 150, 171, 31, 12, 31, -1,
      { 6, 4, 21 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 0, 0, 0 },
      { 10, 0, 43 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 87 },
      20, 38, 42, 0, 84, 4, 6, 7, 2 },
    { V(6, 4, 3), 0, 0, 0, { 33, 4, 177 }, 16, 160, 150, 171, 31, 12, 31, -1,
      { 6, 4, 21 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 0, 0, 0 },
      { 10, 0, 43 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 85 },
      20, 38, 42, 0, 84, 2, 3, 4, 2 },
    { V(6, 5, 0), 1, 1, 0, { 34, 4, 133 }, 17, 116, 106, 127, -1, 12, 31, 33,
      { 6, 4, 21 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 77 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 85 },
      53, 71, 76, 0, 84, 2, 3, 4, 2 },
    { V(6, 5, 2), 1, 1, 0, { 34, 4, 141 }, 17, 124, 114, 135, -1, 12, 31, 33,
      { 6, 4, 21 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 77 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 89 },
      53, 71, 76, 1, 88, 2, 3, 4, 2 },
    { V(6, 6, 0), 1, 1, 0, { 34, 4, 149 }, 17, 132, 122, 143, -1, 12, 31, 33,
      { 4, 4, 19 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 77 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 89 },
      53, 71, 76, 1, 88, 2, 3, 4, 4 },
    { V(6, 6, 1), 1, 1, 0, { 34, 4, 150 }, 17, 133, 123, 144, -1, 12, 31, 33,
      { 4, 4, 19 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 42 }, { 6, 0, 26 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 77 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 89 },
      53, 71, 76, 1, 88, 2, 3, 4, 4 },
    { V(6, 7, 0), 1, 1, 1, { 39, 4, 162 }, 17, 143, 133, 154, -1, 12, 31, 33,
      { 4, 4, 19 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 39 }, { 6, 0, 23 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 80 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 29 }, { 7, 0, 21 }, { 13, 0, 27 }, { 0, 0, 89 },
      53, 71, 79, 1, 88, 2, 3, 4, 6 },
    { VX(7, 0, 0, 3), 1, 1, 1, { 39, 4, 166 }, 17, 147, 137, 158, -1, 12, 31, 33,
      { 4, 4, 19 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 39 }, { 6, 0, 23 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 81 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 30 }, { 7, 0, 21 }, { 14, 0, 28 }, { 0, 0, 89 },
      53, 72, 80, 1, 88, 2, 3, 4, 6 },
    { V(7, 1, 1), 1, 1, 1, { 38, 4, 166 }, 17, 147, 137, 158, -1, -1, 30, 32,
      { 4, 4, 19 }, { 2, 0, 4 }, { 0, 1, 0 }, { 4, 0, 30 }, { 5, 0, 39 }, { 6, 0, 23 }, { 7, 0, 27 }, { 3, 0, 0 },
      { 15, 1, 81 }, { 13, 0, 48 }, { 10, 0, 21 }, { 9, 0, 30 }, { 7, 0, 21 }, { 14, 0, 28 }, { 0, 0, 89 },
      53, 72, 80, 1, 88, 2, 3, 4, 6 },
};
enum { MODERNS = sizeof(moderns) / sizeof(moderns[0]) };

/* 6.4.0.1 is read as innoextract reads it; the tests read it through the table too, the two
 * agreeing. */
static int table_for_6401;

static const Modern *modern_for(uint32_t v)
{
    for (int i = 0; i < MODERNS; i++)
        if (moderns[i].v == v && (v != VX(6, 4, 0, 1) || table_for_6401)) return &moderns[i];
    return NULL;
}

/* A record: its strings (those at the indexes in want kept, in out), its AnsiStrings skipped, and
 * its tail, or NULL when the block ends early. */
static const uint8_t *rd_rec(Rd *r, Setup *s, Rec rec, const int *want, uint32_t *out, int wanted)
{
    for (int i = 0; i < rec.strings; i++) {
        int kept = 0;
        for (int k = 0; k < wanted && !kept; k++)
            if (want[k] == i) {
                out[k] = rd_text(r, s);
                kept = 1;
            }
        if (!kept) rd_str_skip(r);
    }
    for (int i = 0; i < rec.ansi; i++) rd_str_skip(r);
    return rd_take(r, rec.tail);
}

static void rd_recs(Rd *r, Setup *s, Rec rec, uint32_t count)
{
    for (uint32_t i = 0; i < count && !r->bad; i++) (void)rd_rec(r, s, rec, NULL, NULL, 0);
}

static int parse_modern(Setup *s, const Modern *m, const Pc5Buf *one, const Pc5Buf *two)
{
    Rd r = { one->data, one->len, 0, 0 };
    uint32_t counts[17] = { 0 };
    const int hw[8] = { 0, 4, 5, 7, 8, m->s_base, m->s_arch64, m->s_7zip };
    uint32_t hs[8] = { 0 };
    const uint8_t *t = rd_rec(&r, s, m->header, hw, hs, 8);
    if (!t) return -1;
    s->app_name = hs[0];
    s->publisher = hs[1];
    s->publisher_url = hs[2];
    s->support_url = hs[3];
    s->updates_url = hs[4];
    s->base_name = m->s_base >= 0 ? hs[5] : 0;
    const char *arch = T_(s, hs[6]);
    s->mode64 = strstr(arch, "x64") || strstr(arch, "arm64") || strstr(arch, "win64");
    int sevenzip = m->s_7zip >= 0 && hs[7];
    /* languages, messages, permissions, types, components, tasks, directories, ISSig keys
     * (from 6.5), files, file locations, icons, ini, registry, delete, uninstall delete, run,
     * uninstall run */
    for (int i = 0, k = 0; i < 17; i++) {
        if (i == 7 && m->counts == 16) continue;
        counts[i] = le32(t + 4 * k++);
        if (counts[i] > 4000000u) return -1;
    }
    uint8_t comp = t[m->compress_at];
    s->compression = comp == 0 ? COMP_STORED : comp == 1 ? COMP_ZLIB : comp == 2 ? COMP_BZIP2 : comp == 3 ? COMP_LZMA1
                     : comp == 4 ? COMP_LZMA2 : -1;
    if (s->compression < 0) return -1;
    s->slices_per_disk = le32(t + m->slices_at);
    if (m->encryption_bit >= 0) s->encrypted = flag(t + m->options_at, m->encryption_bit);
    s->language_count = counts[0];
    s->dir_count = counts[6];
    s->file_count = counts[8];
    s->data_count = counts[9];
    s->languages = pc5_alloc(sizeof(uint32_t) * (counts[0] + 1));
    s->dirs = pc5_alloc(sizeof(IDir) * (counts[6] + 1));
    s->files = pc5_alloc(sizeof(IFile) * (counts[8] + 1));
    s->data = pc5_alloc(sizeof(IData) * (counts[9] + 1));
    if (!s->languages || !s->dirs || !s->files || !s->data) return -1;
    const int lw[1] = { 0 };
    for (uint32_t i = 0; i < counts[0] && !r.bad; i++) (void)rd_rec(&r, s, m->language, lw, &s->languages[i], 1);
    rd_recs(&r, s, m->message, counts[1]);
    rd_recs(&r, s, m->permission, counts[2]);
    rd_recs(&r, s, m->type, counts[3]);
    rd_recs(&r, s, m->component, counts[4]);
    rd_recs(&r, s, m->task, counts[5]);
    const int dw[3] = { 0, 3, 4 };   /* DirName, Languages, Check */
    for (uint32_t i = 0; i < counts[6] && !r.bad; i++) {
        uint32_t d[3] = { 0 };
        const uint8_t *dt = rd_rec(&r, s, m->dir, dw, d, 3);
        if (!dt) break;
        s->dirs[i].name = d[0];
        s->dirs[i].languages = d[1];
        s->dirs[i].check = d[2];
        s->dirs[i].temp = flag(dt + m->dir.tail - 1, 1);   /* Options, its last byte: DeleteAfterInstall */
    }
    rd_recs(&r, s, m->issig, counts[7]);
    const int fw[6] = { 1, 4, 6, 7, 8, 9 };   /* DestName, Components, Languages, Check, AfterInstall, BeforeInstall */
    for (uint32_t i = 0; i < counts[8] && !r.bad; i++) {
        uint32_t f[6] = { 0 };
        const uint8_t *ft = rd_rec(&r, s, m->file, fw, f, 6);
        if (!ft) break;
        IFile *x = &s->files[i];
        x->dest = f[0];
        x->components = f[1];
        x->languages = f[2];
        x->check = f[3];
        x->after = f[4];
        x->before = f[5];
        x->location = le32(ft + m->file_location_at);
        x->temp = flag(ft + m->file_options_at, 3);         /* DeleteAfterInstall */
        x->dont_copy = flag(ft + m->file_options_at, 19);   /* DontCopy */
        x->uninst = ft[m->file_type_at] != 0;
    }
    rd_recs(&r, s, m->icon, counts[10]);
    rd_recs(&r, s, m->ini, counts[11]);
    rd_recs(&r, s, m->registry, counts[12]);
    rd_recs(&r, s, m->del, counts[13] + counts[14]);
    rd_recs(&r, s, m->run, counts[15] + counts[16]);
    for (int list = 0; list < m->wizard && !r.bad; list++) {
        uint32_t n = rd_u32(&r);
        if (n == 0xffffffffu && m->wizard > 2) continue;
        if (n > 1000) return -1;
        for (uint32_t i = 0; i < n; i++) rd_str_skip(&r);
    }
    if (s->compression == COMP_BZIP2 || s->compression == COMP_ZLIB) rd_str_skip(&r);   /* decompressor DLL */
    if (sevenzip) rd_str_skip(&r);                                                     /* 7-Zip DLL */
    if (r.bad || r.at != r.n) return -1;
    Rd d = { two->data, two->len, 0, 0 };
    const int w = m->location_wide ? 4 : 0;
    for (uint32_t i = 0; i < s->data_count && !d.bad; i++) {
        const uint8_t *e = rd_take(&d, m->location.tail);
        if (!e) break;
        IData *x = &s->data[i];
        x->first_slice = le32(e);
        x->last_slice = le32(e + 4);
        x->chunk_offset = w ? le64(e + 8) : le32(e + 8);
        x->offset = le64(e + 12 + w);
        x->size = le64(e + 20 + w);
        x->chunk_size = le64(e + 28 + w);
        memcpy(x->sum, e + 36 + w, 32);
        x->sum_type = SUM_SHA256;
        const uint8_t *fl = e + m->location_flags_at;
        x->encrypted = flag(fl, m->flag_encrypted);
        x->compression = flag(fl, m->flag_compressed) ? s->compression : COMP_STORED;
        x->filter = flag(fl, m->flag_call) ? FILTER_5309 : FILTER_NONE;
    }
    if (d.bad || d.at != d.n) return -1;
    return 0;
}

/* Both blocks parsed for s->ver: 0, or -1 (the wrong version, or damaged). */
static int parse_blocks(Setup *s, const Pc5Buf *one, const Pc5Buf *two)
{
    Rd r = { one->data, one->len, 0, 0 };
    uint32_t counts[16];
    Ver ver = s->ver;
    setup_free(s);
    s->ver = ver;
    if (pc5_buf_put(&s->text, "", 1)) return -1;   /* offset 0: "" */
    if (parse_header(&r, s, counts)) return -1;
    for (int i = 0; i < 16; i++)
        if (counts[i] > 4000000u) return -1;
    s->language_count = counts[0];
    s->languages = pc5_alloc(sizeof(uint32_t) * (counts[0] + 1));
    s->dir_count = counts[6];
    s->dirs = pc5_alloc(sizeof(IDir) * (counts[6] + 1));
    s->file_count = counts[7];
    s->files = pc5_alloc(sizeof(IFile) * (counts[7] + 1));
    s->data_count = counts[8];
    s->data = pc5_alloc(sizeof(IData) * (counts[8] + 1));
    if (!s->languages || !s->dirs || !s->files || !s->data) return -1;
    for (uint32_t i = 0; i < counts[0] && !r.bad; i++) parse_language(&r, s, &s->languages[i]);
    for (uint32_t i = 0; i < counts[1] && !r.bad; i++) skip_message(&r);
    for (uint32_t i = 0; i < counts[2] && !r.bad; i++) skip_permission(&r);
    for (uint32_t i = 0; i < counts[3] && !r.bad; i++) skip_type(&r);
    for (uint32_t i = 0; i < counts[4] && !r.bad; i++) skip_component(&r);
    for (uint32_t i = 0; i < counts[5] && !r.bad; i++) skip_task(&r);
    for (uint32_t i = 0; i < counts[6] && !r.bad; i++) parse_dir(&r, s, &s->dirs[i]);
    for (uint32_t i = 0; i < counts[7] && !r.bad; i++) parse_file(&r, s, &s->files[i]);
    for (uint32_t i = 0; i < counts[9] && !r.bad; i++) skip_icon(&r, s);
    for (uint32_t i = 0; i < counts[10] && !r.bad; i++) skip_ini(&r);
    for (uint32_t i = 0; i < counts[11] && !r.bad; i++) skip_registry(&r, s);
    for (uint32_t i = 0; i < counts[12] + counts[13] && !r.bad; i++) skip_delete(&r);
    for (uint32_t i = 0; i < counts[14] + counts[15] && !r.bad; i++) skip_run(&r, s);
    /* the wizard's pictures (large and small), then the DLLs setup carries */
    for (int pictures = 0; pictures < 2 && !r.bad; pictures++) {
        uint32_t count = s->ver.v >= V(5, 6, 0) ? rd_u32(&r) : 1;
        if (count > 1000) return -1;
        for (uint32_t i = 0; i < count; i++) rd_str_skip(&r);
    }
    if (s->compression == COMP_BZIP2 || s->compression == COMP_ZLIB) rd_str_skip(&r);   /* decompressor DLL */
    if (s->encrypted && s->ver.v < V(6, 4, 0)) rd_str_skip(&r);                       /* decryption DLL */
    if (r.bad || r.at != r.n) return -1;
    Rd d = { two->data, two->len, 0, 0 };
    for (uint32_t i = 0; i < s->data_count && !d.bad; i++) parse_data(&d, s, &s->data[i]);
    if (d.bad || d.at != d.n) return -1;
    return 0;
}

static int contains_ci(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (; *text; text++) {
        size_t k = 0;
        while (k < n && text[k] && pc5_lower((unsigned char)text[k]) == pc5_lower((unsigned char)word[k])) k++;
        if (k == n) return 1;
    }
    return 0;
}

/* ---- GOG Galaxy installers: files in parts -------------------------------------------------- */

/* The arguments of a call `name(a, 'b', ...)` in code: how many (at most max), each in out (an
 * offset in s->text), or 0 when code isn't that call. */
static int call_args(Setup *s, const char *code_in, const char *name, uint32_t *out, int max)
{
    char *code = pc5_alloc(strlen(code_in) + 1);
    char *arg = pc5_alloc(strlen(code_in) + 1);
    int count = 0;
    if (!code || !arg) goto done;
    strcpy(code, code_in);
    const char *p = code;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    size_t n = strlen(name);
    if (strncmp(p, name, n)) goto done;
    p += n;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '(') goto done;
    p++;
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) { count = 0; goto done; }
        size_t len = 0;
        if (*p == '\'') {
            p++;
            for (;;) {
                if (!*p) { count = 0; goto done; }
                if (*p == '\'') {
                    if (p[1] == '\'') { arg[len++] = '\''; p += 2; continue; }
                    p++;
                    break;
                }
                arg[len++] = *p++;
            }
        } else {
            while (*p && !strchr(" \t\r\n(),'", *p)) arg[len++] = *p++;
        }
        arg[len] = 0;
        uint32_t at = text_add(s, (const uint8_t *)arg, (uint32_t)len, 0);
        if (count < max) out[count] = at;
        count++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ')') break;
        if (*p != ',') { count = 0; goto done; }
        p++;
    }
done:
    pc5_free(code);
    pc5_free(arg);
    return count > max ? max : count;
}

static int is_gog(const Setup *s)
{
    return contains_ci(T_(s, s->publisher), "GOG.com") || contains_ci(T_(s, s->publisher_url), "www.gog.com") ||
           contains_ci(T_(s, s->support_url), "www.gog.com") || contains_ci(T_(s, s->updates_url), "www.gog.com");
}

/* The parts of GOG Galaxy files joined to their first part's entry. 0, or -1. */
static int galaxy_parse(Setup *s)
{
    if (!(s->gog = is_gog(s))) return 0;
    s->parts = pc5_alloc(sizeof(Part) * (s->file_count + 1));
    if (!s->parts) return -1;
    IFile *start = NULL;
    uint32_t remaining = 0;
    for (uint32_t i = 0; i < s->file_count; i++) {
        IFile *f = &s->files[i];
        uint32_t a[3] = { 0, 0, 0 };
        int n = call_args(s, T_(s, f->before), "before_install", a, 3);
        if (!n) n = call_args(s, T_(s, f->before), "before_install_dependency", a, 3);
        if (n) {
            if (n >= 2 && a[1]) f->dest = a[1];   /* the parts are named after their MD5: the file's name */
            remaining = n >= 3 ? (uint32_t)strtoul(T_(s, a[2]), NULL, 10) : 1;
            if (!remaining) remaining = 1;
            start = f;
            f->galaxy = 1;
            f->galaxy_first = s->part_count;
            f->galaxy_parts = 0;
            f->galaxy_size = 0;
        }
        uint32_t b[3] = { 0, 0, 0 };
        int m = call_args(s, T_(s, f->after), "after_install", b, 3);
        if (!m) m = call_args(s, T_(s, f->after), "after_install_dependency", b, 3);
        if (m) {
            if (!start || !remaining || f->location >= s->data_count || m < 3) {
                remaining = 0;
                start = NULL;
            } else {
                remaining--;
                IData *d = &s->data[f->location];
                d->galaxy_size = strtoull(T_(s, b[2]), NULL, 10);
                s->parts[s->part_count].data = f->location;
                s->parts[s->part_count].at = start->galaxy_size;
                s->part_count++;
                start->galaxy_parts++;
                start->galaxy_size += d->galaxy_size;
                if (f != start) f->galaxy_dropped = 1;
            }
        } else if (n || remaining) {
            remaining = 0;
            if (start) start->galaxy = 0;   /* not in parts after all: an ordinary file */
            start = NULL;
        }
        /* check_if_install(languages, architectures, windows) */
        uint32_t c[3] = { 0, 0, 0 };
        int k = call_args(s, T_(s, f->check), "check_if_install", c, 3);
        if (k >= 1) f->galaxy_languages = c[0];
        if (k >= 2) f->galaxy_arch = c[1];
        if (k) f->check = 0;
        if (!k && call_args(s, T_(s, f->check), "check_if_install_dependency", c, 1)) f->check = 0;
    }
    return 0;
}

/* ---- which files, where ------------------------------------------------------------------- */

static const struct { const char *steam; const char *names[6]; } language_names[] = {
    { "english", { "english", "en-US", "en", NULL } },
    { "german", { "german", "de-DE", "de", NULL } },
    { "french", { "french", "fr-FR", "fr", NULL } },
    { "italian", { "italian", "it-IT", "it", NULL } },
    { "spanish", { "spanish", "es-ES", "es", NULL } },
    { "latam", { "latam", "es-MX", "spanish", "es-ES", NULL } },
    { "brazilian", { "brazilianportuguese", "brazilian", "pt-BR", "portuguese", NULL } },
    { "portuguese", { "portuguese", "pt-PT", "pt", NULL } },
    { "russian", { "russian", "ru-RU", "ru", NULL } },
    { "polish", { "polish", "pl-PL", "pl", NULL } },
    { "japanese", { "japanese", "ja-JP", "ja", NULL } },
    { "koreana", { "korean", "ko-KR", "ko", NULL } },
    { "schinese", { "chinesesimplified", "simplifiedchinese", "chinese", "zh-Hans", "zh-CN", NULL } },
    { "tchinese", { "chinesetraditional", "traditionalchinese", "zh-Hant", "zh-TW", NULL } },
    { "czech", { "czech", "cs-CZ", "cs", NULL } },
    { "dutch", { "dutch", "nl-NL", "nl", NULL } },
    { "turkish", { "turkish", "tr-TR", "tr", NULL } },
    { "hungarian", { "hungarian", "hu-HU", "hu", NULL } },
    { "swedish", { "swedish", "sv-SE", "sv", NULL } },
    { "danish", { "danish", "da-DK", "da", NULL } },
    { "finnish", { "finnish", "fi-FI", "fi", NULL } },
    { "norwegian", { "norwegian", "nb-NO", "no", NULL } },
    { "ukrainian", { "ukrainian", "uk-UA", "uk", NULL } },
    { "greek", { "greek", "el-GR", "el", NULL } },
    { "romanian", { "romanian", "ro-RO", "ro", NULL } },
};
enum { LANGUAGE_NAMES = sizeof(language_names) / sizeof(language_names[0]) };

/* The installer's languages: its own (galaxy 0), or GOG Galaxy's (from check_if_install), each once. */
static int all_languages(Setup *s, int galaxy, const char **out, int max)
{
    int n = 0;
    if (!galaxy) {
        for (uint32_t i = 0; i < s->language_count && n < max; i++) out[n++] = T_(s, s->languages[i]);
        return n;
    }
    for (uint32_t i = 0; i < s->file_count; i++) {
        const char *list = T_(s, s->files[i].galaxy_languages);
        char name[64];
        while (*list) {
            size_t len = strcspn(list, "#");
            const char *word = list;
            list += len + (list[len] == '#');
            if (*word == '!') word++, len--;
            while (len && (*word == ' ')) word++, len--;
            while (len && word[len - 1] == ' ') len--;
            if (!len || len >= sizeof(name)) continue;
            memcpy(name, word, len);
            name[len] = 0;
            int seen = 0;
            for (int k = 0; k < n && !seen; k++) seen = !pc5_casecmp(out[k], name);
            if (!seen && n < max) out[n++] = T_(s, text_add(s, (const uint8_t *)name, (uint32_t)len, 0));
        }
    }
    return n;
}

/* The language to unpack, of the installer's, for the player's (Steam's name): "" for none. */
static const char *choose_language(Setup *s, int galaxy, const char *steam)
{
    const char *have[256];
    int n = all_languages(s, galaxy, have, 256);
    if (!n) return "";
    const char *want[2] = { steam ? steam : "english", "english" };
    for (int w = 0; w < 2; w++)
        for (int l = 0; l < LANGUAGE_NAMES; l++) {
            if (strcmp(language_names[l].steam, want[w])) continue;
            for (int c = 0; language_names[l].names[c]; c++)
                for (int i = 0; i < n; i++)
                    if (!pc5_casecmp(have[i], language_names[l].names[c])) return have[i];
        }
    return have[0];
}

/* Expressions: words, `and`, `or`, `not`, brackets; two words side by side are `or` (a language
 * list, "english german"). A word is a language (language set) or a Check function: true, false
 * or not known (2), which stays not known through `not`. */
typedef struct Expr {
    const char *p;
    const char *language;
    int mode64;
} Expr;

static int ex_or(Expr *e);

static void ex_space(Expr *e)
{
    while (*e->p == ' ' || *e->p == '\t') e->p++;
}

static int ex_word(Expr *e, char *out, size_t size)
{
    size_t n = 0;
    ex_space(e);
    while (*e->p && (pc5_lower((unsigned char)*e->p) != *e->p || (*e->p >= 'a' && *e->p <= 'z') ||
                     (*e->p >= '0' && *e->p <= '9') || *e->p == '_' || *e->p == '-' || (unsigned char)*e->p >= 0x80)) {
        if (n + 1 < size) out[n++] = *e->p;
        e->p++;
    }
    out[n] = 0;
    return (int)n;
}

static int ex_is(Expr *e, const char *word)
{
    ex_space(e);
    size_t n = strlen(word);
    for (size_t i = 0; i < n; i++)
        if (pc5_lower((unsigned char)e->p[i]) != word[i]) return 0;
    char c = e->p[n];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') return 0;
    e->p += n;
    return 1;
}

static int ex_atom(Expr *e)
{
    char word[64];
    ex_space(e);
    if (ex_is(e, "not")) {
        int v = ex_atom(e);
        return v == 2 ? 2 : !v;
    }
    if (*e->p == '(') {
        e->p++;
        int v = ex_or(e);
        ex_space(e);
        if (*e->p == ')') e->p++;
        return v;
    }
    if (!ex_word(e, word, sizeof(word))) {
        if (*e->p) e->p++;
        return 2;
    }
    ex_space(e);
    if (*e->p == '(') {   /* a call's arguments: not looked at */
        int depth = 0;
        do {
            if (*e->p == '(') depth++;
            else if (*e->p == ')') depth--;
            e->p++;
        } while (*e->p && depth);
    }
    if (e->language) return !pc5_casecmp(word, e->language);
    if (!pc5_casecmp(word, "Is64BitInstallMode")) return e->mode64;
    if (!pc5_casecmp(word, "IsWin64") || !pc5_casecmp(word, "IsX64") || !pc5_casecmp(word, "IsX64OS") ||
        !pc5_casecmp(word, "IsX64Compatible") || !pc5_casecmp(word, "IsX86Compatible"))
        return 1;
    if (!pc5_casecmp(word, "IsARM64") || !pc5_casecmp(word, "IsArm32Compatible") || !pc5_casecmp(word, "IsIA64") ||
        !pc5_casecmp(word, "IsX86") || !pc5_casecmp(word, "IsX86OS"))
        return 0;
    if (!pc5_casecmp(word, "True")) return 1;
    if (!pc5_casecmp(word, "False")) return 0;
    return 2;
}

static int ex_and(Expr *e)
{
    int v = ex_atom(e);
    while (ex_is(e, "and")) {
        int w = ex_atom(e);
        v = (!v || !w) ? 0 : (v == 2 || w == 2) ? 2 : 1;
    }
    return v;
}

static int ex_or(Expr *e)
{
    int v = ex_and(e);
    for (;;) {
        ex_space(e);
        if (!*e->p || *e->p == ')') break;
        if (!ex_is(e, "or") && !e->language) {   /* something not read: not known */
            e->p += strlen(e->p);
            return v == 1 ? 1 : 2;
        }
        int w = ex_and(e);
        v = (v == 1 || w == 1) ? 1 : (v == 2 || w == 2) ? 2 : 0;
    }
    return v;
}

int pc5_inno_match(const char *expression, const char *language, int mode64)
{
    Expr e = { expression ? expression : "", language, mode64 };
    ex_space(&e);
    if (!*e.p) return 1;
    return ex_or(&e) != 0;
}

/* GOG Galaxy's "en-US#!de-DE#" for language: any word the language is (or, negated, isn't); no
 * words, or no language chosen, is any. */
static int galaxy_language_match(const char *list, const char *language)
{
    int words = 0, any = 0;
    char name[64];
    while (*list) {
        size_t len = strcspn(list, "#");
        const char *word = list;
        list += len + (list[len] == '#');
        int negated = *word == '!';
        if (negated) word++, len--;
        while (len && *word == ' ') word++, len--;
        while (len && word[len - 1] == ' ') len--;
        if (!len || len >= sizeof(name)) continue;
        memcpy(name, word, len);
        name[len] = 0;
        words++;
        if (negated ? pc5_casecmp(name, language) != 0 : !pc5_casecmp(name, language)) any = 1;
    }
    return !words || !language[0] || any;
}

/* GOG Galaxy's "32#" or "64#": 1 when a file for these is wanted (64-bit when the installer has
 * 64-bit files). */
static int galaxy_arch_match(const char *list, int has64)
{
    if (!*list || !strcmp(list, "32#64#")) return 1;
    int want32 = 0, want64 = 0;
    while (*list) {
        size_t len = strcspn(list, "#");
        int negated = *list == '!';
        const char *word = list + negated;
        size_t wl = len - (size_t)negated;
        if (wl == 2 && !strncmp(word, "32", 2)) {
            if (negated) want64 = 1;
            else want32 = 1;
        }
        if (wl == 2 && !strncmp(word, "64", 2)) {
            if (negated) want32 = 1;
            else want64 = 1;
        }
        list += len + (list[len] == '#');
    }
    if (want64) return 1;
    return want32 && !has64;
}

/* A file's place under {app}, with '/' ("bin/game.exe"), or -1 for one that goes elsewhere. */
static int app_path(const char *dest, int galaxy, char *out, size_t size)
{
    const char *p = dest;
    if (prefix_ci(p, "{app}", 5)) {
        p += 5;
        if (*p && *p != '\\' && *p != '/') return -1;
    } else if (!galaxy || *p == '{') {
        return -1;
    }
    size_t n = 0;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        size_t len = strcspn(p, "\\/");
        if ((len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.')) return -1;
        if (memchr(p, '{', len) || memchr(p, ':', len)) return -1;
        if (n + len + 2 > size) return -1;
        if (n) out[n++] = '/';
        for (size_t i = 0; i < len; i++) {
            char c = p[i];
            out[n++] = (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*' || (unsigned char)c < 32) ? '_' : c;
        }
        p += len;
    }
    out[n] = 0;
    return n ? 0 : -1;
}

typedef struct Pick {
    uint32_t file;
    uint32_t path;          /* in s->text: its place under {app} */
} Pick;

typedef struct Plan {
    Pick *picks;
    uint32_t count;
    uint64_t bytes;
    const char *language;          /* of the installer's own languages, "" for none */
    const char *galaxy_language;   /* of GOG Galaxy's ("en-US"), "" for none */
} Plan;

static const Setup *sort_setup;
static int pick_cmp(const void *pa, const void *pb)
{
    const Pick *a = pa, *b = pb;
    int c = pc5_casecmp(T_(sort_setup, a->path), T_(sort_setup, b->path));
    if (c) return c;
    return a->file < b->file ? -1 : a->file > b->file;
}

/* The files to unpack, once each (of two for the same place, the later, as setup would leave). */
static int plan_make(Setup *s, const char *steam_language, Plan *plan, char *error, size_t size)
{
    memset(plan, 0, sizeof(*plan));
    plan->language = choose_language(s, 0, steam_language);
    plan->galaxy_language = choose_language(s, 1, steam_language);
    int has64 = 0;
    for (uint32_t i = 0; i < s->file_count; i++) {
        const char *a = T_(s, s->files[i].galaxy_arch);
        if (strstr(a, "64") && !strstr(a, "!64")) has64 = 1;
    }
    plan->picks = pc5_alloc(sizeof(Pick) * (s->file_count + 1));
    if (!plan->picks) {
        fail(error, size, N_("Out of memory"));
        return -1;
    }
    char path[PC5_PATH];
    for (uint32_t i = 0; i < s->file_count; i++) {
        IFile *f = &s->files[i];
        if (f->uninst || f->temp || f->dont_copy || f->galaxy_dropped) continue;
        if (!f->galaxy && f->location >= s->data_count) continue;   /* an external file: setup copies it from the PC */
        if (f->galaxy && f->galaxy_parts == 0 && f->galaxy_size) continue;
        if (f->languages && !pc5_inno_match(T_(s, f->languages), plan->language[0] ? plan->language : NULL, s->mode64))
            continue;
        if (f->galaxy_languages && !galaxy_language_match(T_(s, f->galaxy_languages), plan->galaxy_language))
            continue;
        if (f->galaxy_arch && !galaxy_arch_match(T_(s, f->galaxy_arch), has64)) continue;
        if (f->check && !pc5_inno_match(T_(s, f->check), NULL, s->mode64)) continue;
        if (app_path(T_(s, f->dest), f->galaxy || s->gog, path, sizeof(path))) continue;
        uint32_t at = text_add(s, (const uint8_t *)path, (uint32_t)strlen(path), 0);
        if (!at) {
            fail(error, size, N_("Out of memory"));
            return -1;
        }
        plan->picks[plan->count].file = i;
        plan->picks[plan->count].path = at;
        plan->count++;
    }
    sort_setup = s;
    qsort(plan->picks, plan->count, sizeof(Pick), pick_cmp);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < plan->count; i++) {
        if (i + 1 < plan->count && !pc5_casecmp(T_(s, plan->picks[i].path), T_(s, plan->picks[i + 1].path))) continue;
        plan->picks[kept++] = plan->picks[i];
    }
    plan->count = kept;
    for (uint32_t i = 0; i < plan->count; i++) {
        const IFile *f = &s->files[plan->picks[i].file];
        if (f->galaxy) {
            plan->bytes += f->galaxy_size;
            for (uint32_t p = 0; p < f->galaxy_parts; p++)
                if (s->data[s->parts[f->galaxy_first + p].data].encrypted) goto encrypted;
        } else {
            plan->bytes += s->data[f->location].size;
            if (s->data[f->location].encrypted) goto encrypted;
        }
    }
    return 0;
encrypted:
    fail(error, size, N_("This installer is protected with a password, so PC5 can't unpack it."));
    return -1;
}

/* ---- reading an installer ----------------------------------------------------------------- */

typedef struct Opened {
    int fd;
    Loader loader;
    Setup s;
    uint64_t data_end;   /* where the setup data's blocks end */
} Opened;

static void opened_close(Opened *o)
{
    if (o->fd >= 0) close(o->fd);
    setup_free(&o->s);
    memset(o, 0, sizeof(*o));
    o->fd = -1;
}

static int opened_open(Opened *o, const char *path, char *error, size_t size)
{
    uint8_t raw[64];
    Pc5Buf one = { 0 }, two = { 0 };
    uint64_t next = 0, end = 0;
    memset(o, 0, sizeof(*o));
    if ((o->fd = open(path, O_RDONLY)) < 0) {
        fail(error, size, N_("PC5 can't open the installer."));
        return -1;
    }
    int found = find_loader(o->fd, &o->loader);
    if (found == -2) {
        fail(error, size, N_("This installer was made with a version of Inno Setup PC5 can't read yet."));
        goto bad;
    }
    if (found) {
        fail(error, size, N_("This isn't an Inno Setup installer."));
        goto bad;
    }
    if (read_at(o->fd, o->loader.header_offset, raw, 64)) {
        fail(error, size, N_("The installer ends early: is it all there?"));
        goto bad;
    }
    Ver ver;
    int known = version_parse(raw, &ver);
    if (known == -1) {
        fail(error, size, N_("This isn't an Inno Setup installer."));
        goto bad;
    }
    if (known == -2) {
        fail(error, size, N_("This installer was made with Inno Setup 4 or older, which PC5 doesn't unpack."));
        goto bad;
    }
    if (known == -3) {
        fail(error, size, N_("This installer was made with a version of Inno Setup PC5 can't read yet (newer than 7.1)."));
        goto bad;
    }
    const Modern *m = modern_for(ver.v);
    uint64_t blocks = o->loader.header_offset + 64;
    if (m && m->encryption_header) {
        /* Inno Setup 6.5 and later: its CRC-32, then whether files (1) or everything (2) is encrypted */
        uint8_t e[4 + 49];
        if (read_at(o->fd, blocks, e, sizeof(e)) || crc_more(0, e + 4, 49) != le32(e)) {
            fail(error, size, N_("The installer's setup data is damaged: is it all there?"));
            goto bad;
        }
        if (e[4] == 2) {
            fail(error, size, N_("This installer is protected with a password, so PC5 can't unpack it."));
            goto bad;
        }
        blocks += sizeof(e);
    }
    if (read_block(o->fd, blocks, m && m->wide_blocks, &one, &next) || read_block(o->fd, next, m && m->wide_blocks, &two, &end)) {
        fail(error, size, N_("The installer's setup data is damaged: is it all there?"));
        goto bad;
    }
    o->data_end = end;
    /* the data version, then those setup wrote without a new one of their own */
    int ambiguous = known == 1 || version_ambiguous(ver.v);
    if (m) {
        o->s.ver = ver;
        setup_free(&o->s);
        o->s.ver = ver;
        if (pc5_buf_put(&o->s.text, "", 1) || parse_modern(&o->s, m, &one, &two)) {
            fail(error, size, N_("PC5 couldn't read the installer's list of files."));
            goto bad;
        }
    }
    for (; !m;) {
        o->s.ver = ver;
        if (!parse_blocks(&o->s, &one, &two)) break;
        uint32_t later = ambiguous ? version_next(ver) : 0;
        if (!later) {
            fail(error, size, N_("PC5 couldn't read the installer's list of files."));
            goto bad;
        }
        ver.v = later;
        ambiguous = 1;
    }
    if (galaxy_parse(&o->s)) {
        fail(error, size, N_("Out of memory"));
        goto bad;
    }
    pc5_buf_free(&one);
    pc5_buf_free(&two);
    return 0;
bad:
    pc5_buf_free(&one);
    pc5_buf_free(&two);
    opened_close(o);
    return -1;
}

int pc5_inno_is_setup(const char *path)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (!pc5_ends_with_ci(name, ".exe") || prefix_ci(name, "unins", 5)) return 0;
    int f = open(path, O_RDONLY);
    if (f < 0) return 0;
    Loader loader;
    uint8_t raw[64];
    Ver ver;
    int yes = !find_loader(f, &loader) && !read_at(f, loader.header_offset, raw, 64) && version_parse(raw, &ver) >= 0;
    close(f);
    return yes;
}

int pc5_inno_read(const char *path, const char *language, Pc5InnoInfo *info, char *error, size_t size)
{
    Opened o;
    Plan plan;
    memset(info, 0, sizeof(*info));
    if (opened_open(&o, path, error, size)) return -1;
    if (plan_make(&o.s, language, &plan, error, size)) {
        pc5_free(plan.picks);
        opened_close(&o);
        return -1;
    }
    const char *name = T_(&o.s, o.s.app_name);
    if (!strchr(name, '{')) pc5_copy(info->name, sizeof(info->name), name);
    version_text(o.s.ver, info->version, sizeof(info->version));
    pc5_copy(info->language, sizeof(info->language), plan.galaxy_language[0] ? plan.galaxy_language : plan.language);
    info->bytes = plan.bytes;
    info->files = plan.count;
    info->gog = o.s.gog;
    pc5_free(plan.picks);
    opened_close(&o);
    return 0;
}

/* ---- slices: where the files' data is ------------------------------------------------------ */

typedef struct Slices {
    int exe;               /* the installer: its data, when it holds it (data_offset) */
    int f;                 /* the slice open, -1 none */
    int slice;             /* which, -1 none */
    uint64_t size, pos;    /* its size and where reading is in it */
    uint64_t data_offset;
    char dir[PC5_PATH], base[PC5_NAME], base2[PC5_NAME];
    uint32_t per_disk;
} Slices;

/* dir/name, its name's case as the drive has it */
static int find_ci(const char *dir, const char *name, char *out, size_t size)
{
    if (!pc5_join(out, size, dir, name) && pc5_is_file(out)) return 0;
    DIR *d = opendir(dir);
    struct dirent *e;
    int r = -1;
    if (!d) return -1;
    while ((e = readdir(d)))
        if (!pc5_casecmp(e->d_name, name) && !pc5_join(out, size, dir, e->d_name)) {
            r = 0;
            break;
        }
    closedir(d);
    return r;
}

static int slice_open(Slices *sl, int slice, char *error, size_t size)
{
    if (sl->slice == slice) return 0;
    if (sl->data_offset) {
        if (slice) {
            fail(error, size, N_("The installer's data is damaged."));
            return -1;
        }
        off_t end = lseek(sl->exe, 0, SEEK_END);
        if (end < 0) return -1;
        sl->f = sl->exe;
        sl->size = (uint64_t)end;
        sl->slice = 0;
        sl->pos = 0;
        return 0;
    }
    if (sl->f >= 0 && sl->f != sl->exe) close(sl->f);
    sl->f = -1;
    sl->slice = -1;
    char name[PC5_NAME + 16], path[PC5_PATH];
    const char *bases[2] = { sl->base, sl->base2 };
    for (int b = 0; b < 2 && sl->f < 0; b++) {
        if (!bases[b][0]) continue;
        if (sl->per_disk <= 1) pc5_format(name, sizeof(name), "%s-%d.bin", bases[b], slice + 1);
        else pc5_format(name, sizeof(name), "%s-%u%c.bin", bases[b], (unsigned)slice / sl->per_disk + 1, 'a' + (int)((unsigned)slice % sl->per_disk));
        if (!find_ci(sl->dir, name, path, sizeof(path))) sl->f = open(path, O_RDONLY);
    }
    if (sl->f < 0) {
        char text[PC5_NAME + 120];
        if (sl->per_disk <= 1) pc5_tf(text, sizeof(text), "A part of the installer (%s-%d.bin) is missing: put it beside the installer.", sl->base, slice + 1);
        else pc5_tf(text, sizeof(text), "A part of the installer (%s-%u%c.bin) is missing: put it beside the installer.", sl->base,
                    (unsigned)slice / sl->per_disk + 1, 'a' + (int)((unsigned)slice % sl->per_disk));
        fail(error, size, text);
        return -1;
    }
    /* idska32 and its 32-bit size, or (Inno Setup 6.5.2 and later) idskb32 and a 64-bit one */
    uint8_t h[16];
    int wide = 0;
    if (read_full(sl->f, h, 12) || (memcmp(h, "idska32\x1a", 8) && memcmp(h, "idska16\x1a", 8) &&
                                     !(wide = !memcmp(h, "idskb32\x1a", 8))) ||
        (wide && read_full(sl->f, h + 12, 4))) {
        fail(error, size, N_("A part of the installer (.bin) is damaged."));
        return -1;
    }
    sl->size = wide ? le64(h + 8) : le32(h + 8);
    sl->slice = slice;
    sl->pos = wide ? 16 : 12;
    return 0;
}

static int slice_seek(Slices *sl, int slice, uint64_t offset, char *error, size_t size)
{
    if (slice_open(sl, slice, error, size)) return -1;
    offset += sl->data_offset;
    if (offset > sl->size || lseek(sl->f, (off_t)offset, SEEK_SET) < 0) {
        fail(error, size, N_("The installer's data is damaged."));
        return -1;
    }
    sl->pos = offset;
    return 0;
}

/* n bytes on from where reading is, over the slices: how many, or -1 */
static long slice_read(Slices *sl, uint8_t *out, size_t n, char *error, size_t size)
{
    size_t got = 0;
    while (got < n) {
        if (sl->pos >= sl->size) {
            if (sl->data_offset) break;
            if (slice_open(sl, sl->slice + 1, error, size)) return -1;
            continue;
        }
        size_t want = n - got;
        if (want > sl->size - sl->pos) want = (size_t)(sl->size - sl->pos);
        ssize_t r = read(sl->f, out + got, want);
        if (r <= 0) {
            fail(error, size, N_("PC5 couldn't read the installer: is the drive still plugged in?"));
            return -1;
        }
        got += (size_t)r;
        sl->pos += (uint64_t)r;
    }
    return (long)got;
}

static void slices_close(Slices *sl)
{
    if (sl->f >= 0 && sl->f != sl->exe) close(sl->f);
    sl->f = -1;
}

/* ---- deflate, streamed --------------------------------------------------------------------- */

typedef int (*Sink)(void *context, const uint8_t *data, size_t n);   /* 0 go on, 1 enough, -1 failed */

typedef struct Inflate {
    long (*get)(void *context, uint8_t *out, size_t n);
    void *context;
    uint8_t in[1 << 16];
    size_t in_at, in_len;
    int in_end;
    uint32_t bits;
    int count;
    uint8_t window[32768];
    uint32_t wpos;
    uint8_t out[1 << 16];
    size_t out_len;
    Sink sink;
    void *sink_context;
    int stop, failed;
} Inflate;

typedef struct Huff {
    short count[16];
    short symbol[320];
} Huff;

static int inf_byte(Inflate *s)
{
    if (s->in_at == s->in_len) {
        if (s->in_end) return -1;
        long n = s->get(s->context, s->in, sizeof(s->in));
        if (n <= 0) {
            s->in_end = 1;
            return -1;
        }
        s->in_len = (size_t)n;
        s->in_at = 0;
    }
    return s->in[s->in_at++];
}

static int inf_bits(Inflate *s, int need, uint32_t *out)
{
    while (s->count < need) {
        int b = inf_byte(s);
        if (b < 0) return -1;
        s->bits |= (uint32_t)b << s->count;
        s->count += 8;
    }
    *out = s->bits & ((1u << need) - 1);
    s->bits >>= need;
    s->count -= need;
    return 0;
}

static int inf_flush(Inflate *s)
{
    if (s->out_len && !s->stop) {
        int r = s->sink(s->sink_context, s->out, s->out_len);
        if (r < 0) s->failed = 1;
        if (r) s->stop = 1;
    }
    s->out_len = 0;
    return s->stop ? -1 : 0;
}

static int inf_put(Inflate *s, uint8_t b)
{
    s->window[s->wpos++ & 32767] = b;
    s->out[s->out_len++] = b;
    if (s->out_len == sizeof(s->out)) return inf_flush(s);
    return 0;
}

static int inf_decode(Inflate *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        uint32_t b;
        if (inf_bits(s, 1, &b)) return -1;
        code |= (int)b;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inf_build(Huff *h, const short *length, int n)
{
    short offs[16];
    for (int len = 0; len < 16; len++) h->count[len] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (length[i]) h->symbol[offs[length[i]]++] = (short)i;
    return left;
}

static int inf_codes(Inflate *s, const Huff *lencode, const Huff *distcode)
{
    static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    for (;;) {
        int symbol = inf_decode(s, lencode);
        if (symbol < 0) return -1;
        if (symbol < 256) {
            if (inf_put(s, (uint8_t)symbol)) return -1;
        } else if (symbol == 256) {
            return 0;
        } else {
            symbol -= 257;
            if (symbol >= 29) return -1;
            uint32_t e;
            if (inf_bits(s, lext[symbol], &e)) return -1;
            uint32_t len = (uint32_t)lbase[symbol] + e;
            symbol = inf_decode(s, distcode);
            if (symbol < 0 || symbol >= 30) return -1;
            if (inf_bits(s, dext[symbol], &e)) return -1;
            uint32_t dist = (uint32_t)dbase[symbol] + e;
            if (dist > s->wpos || dist > 32768) return -1;
            while (len--)
                if (inf_put(s, s->window[(s->wpos - dist) & 32767])) return -1;
        }
    }
}

static int inf_run(Inflate *s)
{
    static Huff fixed_len, fixed_dist;
    static int fixed_ready;
    if (!fixed_ready) {
        short lengths[288];
        int i = 0;
        for (; i < 144; i++) lengths[i] = 8;
        for (; i < 256; i++) lengths[i] = 9;
        for (; i < 280; i++) lengths[i] = 7;
        for (; i < 288; i++) lengths[i] = 8;
        inf_build(&fixed_len, lengths, 288);
        for (i = 0; i < 30; i++) lengths[i] = 5;
        inf_build(&fixed_dist, lengths, 30);
        fixed_ready = 1;
    }
    uint32_t last = 0, type;
    do {
        if (inf_bits(s, 1, &last) || inf_bits(s, 2, &type)) return -1;
        if (type == 0) {
            s->bits = 0;
            s->count = 0;
            int a = inf_byte(s), b = inf_byte(s), c = inf_byte(s), d = inf_byte(s);
            if (a < 0 || b < 0 || c < 0 || d < 0) return -1;
            uint32_t len = (uint32_t)(a | b << 8);
            if (len != (~(uint32_t)(c | d << 8) & 0xffff)) return -1;
            while (len--) {
                int x = inf_byte(s);
                if (x < 0 || inf_put(s, (uint8_t)x)) return -1;
            }
        } else if (type == 1) {
            if (inf_codes(s, &fixed_len, &fixed_dist)) return -1;
        } else if (type == 2) {
            static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            short lengths[320];
            Huff lencode, distcode;
            uint32_t nlen, ndist, ncode, x;
            if (inf_bits(s, 5, &nlen) || inf_bits(s, 5, &ndist) || inf_bits(s, 4, &ncode)) return -1;
            nlen += 257;
            ndist += 1;
            ncode += 4;
            if (nlen > 286 || ndist > 30) return -1;
            uint32_t i = 0;
            for (; i < ncode; i++) {
                if (inf_bits(s, 3, &x)) return -1;
                lengths[order[i]] = (short)x;
            }
            for (; i < 19; i++) lengths[order[i]] = 0;
            if (inf_build(&lencode, lengths, 19)) return -1;
            for (i = 0; i < nlen + ndist;) {
                int symbol = inf_decode(s, &lencode);
                if (symbol < 0) return -1;
                if (symbol < 16) {
                    lengths[i++] = (short)symbol;
                } else {
                    short len = 0;
                    if (symbol == 16) {
                        if (!i || inf_bits(s, 2, &x)) return -1;
                        len = lengths[i - 1];
                        x += 3;
                    } else if (symbol == 17) {
                        if (inf_bits(s, 3, &x)) return -1;
                        x += 3;
                    } else {
                        if (inf_bits(s, 7, &x)) return -1;
                        x += 11;
                    }
                    if (i + x > nlen + ndist) return -1;
                    while (x--) lengths[i++] = len;
                }
            }
            if (!lengths[256]) return -1;
            int err = inf_build(&lencode, lengths, (int)nlen);
            if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) return -1;
            err = inf_build(&distcode, lengths + nlen, (int)ndist);
            if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) return -1;
            if (inf_codes(s, &lencode, &distcode)) return -1;
        } else {
            return -1;
        }
    } while (!last);
    return inf_flush(s);
}

/* ---- undoing the call instruction filter ---------------------------------------------------- */

typedef struct Unfilter {
    int kind;
    uint32_t addr, addr_offset, offset;
    int left, got;
    uint8_t buf[4];
} Unfilter;

static void unfilter_start(Unfilter *u, int kind)
{
    memset(u, 0, sizeof(*u));
    u->kind = kind;
    u->addr_offset = 5;
}

/* in (n bytes) undone into out (room for n + 4): how many bytes out */
static size_t unfilter_run(Unfilter *u, const uint8_t *in, size_t n, uint8_t *out)
{
    size_t made = 0;
    if (u->kind == FILTER_NONE) {
        memcpy(out, in, n);
        return n;
    }
    if (u->kind == FILTER_4108) {
        for (size_t i = 0; i < n; i++, u->addr_offset++) {
            uint8_t b = in[i];
            if (!u->left) {
                if (b == 0xe8 || b == 0xe9) {
                    u->addr = ~u->addr_offset + 1;
                    u->left = 4;
                }
            } else {
                u->addr += b;
                b = (uint8_t)u->addr;
                u->addr >>= 8;
                u->left--;
            }
            out[made++] = b;
        }
        return made;
    }
    for (size_t i = 0; i < n; i++) {
        uint8_t b = in[i];
        u->offset++;
        if (!u->left) {
            out[made++] = b;
            if ((b == 0xe8 || b == 0xe9) && 0x10000 - ((u->offset - 1) % 0x10000) >= 5) {
                u->left = 4;
                u->got = 0;
            }
            continue;
        }
        u->buf[u->got++] = b;
        if (u->got < 4) continue;
        if (u->buf[3] == 0x00 || u->buf[3] == 0xff) {
            uint32_t addr = u->offset & 0xffffff;
            uint32_t rel = (uint32_t)u->buf[0] | (uint32_t)u->buf[1] << 8 | (uint32_t)u->buf[2] << 16;
            rel -= addr;
            u->buf[0] = (uint8_t)rel;
            u->buf[1] = (uint8_t)(rel >> 8);
            u->buf[2] = (uint8_t)(rel >> 16);
            if (u->kind == FILTER_5309 && (rel & 0x800000)) u->buf[3] = (uint8_t)~u->buf[3];
        }
        memcpy(out + made, u->buf, 4);
        made += 4;
        u->left = 0;
        u->got = 0;
    }
    return made;
}

/* the bytes held back at the file's end */
static size_t unfilter_end(Unfilter *u, uint8_t *out)
{
    size_t made = 0;
    if (u->kind != FILTER_NONE && u->kind != FILTER_4108 && u->left) {
        memcpy(out, u->buf, (size_t)u->got);
        made = (size_t)u->got;
    }
    u->left = 0;
    u->got = 0;
    return made;
}

void pc5_inno_unfilter(int filter, uint8_t *data, size_t size)
{
    Unfilter u;
    uint8_t *out = pc5_alloc(size + 8);
    if (!out) return;
    unfilter_start(&u, filter);
    size_t made = unfilter_run(&u, data, size, out);
    made += unfilter_end(&u, out + made);
    memcpy(data, out, made < size ? made : size);
    pc5_free(out);
}

/* ---- checksums ------------------------------------------------------------------------------ */

typedef struct Sum {
    int type;
    mbedtls_md5_context md5;
    mbedtls_sha1_context sha1;
    mbedtls_sha256_context sha256;
} Sum;

static void sum_start(Sum *s, int type)
{
    s->type = type;
    if (type == SUM_MD5) mbedtls_md5_init(&s->md5), mbedtls_md5_starts(&s->md5);
    else if (type == SUM_SHA1) mbedtls_sha1_init(&s->sha1), mbedtls_sha1_starts(&s->sha1);
    else if (type == SUM_SHA256) mbedtls_sha256_init(&s->sha256), mbedtls_sha256_starts(&s->sha256, 0);
}
static void sum_add(Sum *s, const uint8_t *p, size_t n)
{
    if (s->type == SUM_MD5) mbedtls_md5_update(&s->md5, p, n);
    else if (s->type == SUM_SHA1) mbedtls_sha1_update(&s->sha1, p, n);
    else if (s->type == SUM_SHA256) mbedtls_sha256_update(&s->sha256, p, n);
}
/* 1 when it is want */
static int sum_check(Sum *s, const uint8_t *want)
{
    uint8_t got[32];
    size_t n = 0;
    if (s->type == SUM_MD5) mbedtls_md5_finish(&s->md5, got), mbedtls_md5_free(&s->md5), n = 16;
    else if (s->type == SUM_SHA1) mbedtls_sha1_finish(&s->sha1, got), mbedtls_sha1_free(&s->sha1), n = 20;
    else if (s->type == SUM_SHA256) mbedtls_sha256_finish(&s->sha256, got), mbedtls_sha256_free(&s->sha256), n = 32;
    s->type = SUM_NONE;
    return !n || !memcmp(got, want, n);
}
static void sum_drop(Sum *s)
{
    if (s->type == SUM_MD5) mbedtls_md5_free(&s->md5);
    else if (s->type == SUM_SHA1) mbedtls_sha1_free(&s->sha1);
    else if (s->type == SUM_SHA256) mbedtls_sha256_free(&s->sha256);
    s->type = SUM_NONE;
}

/* ---- unpacking ------------------------------------------------------------------------------ */

/* What a data entry is unpacked to. */
typedef struct Target {
    uint32_t data;
    uint32_t pick;        /* the file (in plan.picks) */
    int galaxy;
    uint64_t at;          /* a GOG Galaxy part: where it goes in the file */
} Target;

typedef struct Job {
    Opened *o;
    Plan *plan;
    const char *dest;
    Pc5InnoProgress *progress;
    Slices sl;
    char *error;
    size_t error_size;
    /* the chunk being read */
    const IData *chunk;
    uint64_t chunk_left;
    /* its entries, in the order their bytes come, and the one being written */
    Target *targets;
    uint32_t target_count, at;
    uint64_t pos;
    int started, fd;
    Sum sum;
    Unfilter unfilter;
    Pc5Buf part;
    uint8_t *work;
    /* other files with the same data as one written: copied once it is */
    uint32_t *same;
} Job;

static const IData *target_data(const Job *j, const Target *t) { return &j->o->s.data[t->data]; }

static int dest_path(Job *j, uint32_t pick, char *out, size_t size)
{
    const char *rel = T_(&j->o->s, j->plan->picks[pick].path);
    if (pc5_join(out, size, j->dest, rel)) return -1;
    char *slash = strrchr(out, '/');
    if (slash) {
        *slash = 0;
        int r = pc5_mkdirs(out);
        *slash = '/';
        if (r) return -1;
    }
    return 0;
}

static int write_all(int fd, const uint8_t *p, size_t n, uint64_t *at)
{
    while (n) {
        ssize_t w = at ? pwrite(fd, p, n, (off_t)*at) : write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
        if (at) *at += (uint64_t)w;
    }
    return 0;
}

static int job_failed(Job *j, const char *text)
{
    fail(j->error, j->error_size, text);
    return -1;
}

static int target_start(Job *j, const Target *t)
{
    const IData *d = target_data(j, t);
    char path[PC5_PATH];
    sum_start(&j->sum, d->sum_type);
    if (t->galaxy) {
        j->part.len = 0;
        if (d->size > PART_MAX || pc5_buf_reserve(&j->part, (size_t)d->size + 1)) return job_failed(j, N_("Out of memory"));
        return 0;
    }
    unfilter_start(&j->unfilter, d->filter);
    if (dest_path(j, t->pick, path, sizeof(path)) || (j->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0)
        return job_failed(j, N_("PC5 couldn't write the game's files: is there room on the console?"));
    return 0;
}

static int target_bytes(Job *j, const Target *t, const uint8_t *p, size_t n)
{
    /* the checksum is of the bytes as the file has them: a GOG Galaxy part's still deflated,
     * a program's with the call instruction filter undone */
    if (t->galaxy) {
        sum_add(&j->sum, p, n);
        return pc5_buf_put(&j->part, p, n) ? job_failed(j, N_("Out of memory")) : 0;
    }
    while (n) {
        size_t take = n < IO ? n : IO;
        size_t made = unfilter_run(&j->unfilter, p, take, j->work);
        sum_add(&j->sum, j->work, made);
        if (write_all(j->fd, j->work, made, NULL)) return job_failed(j, N_("PC5 couldn't write the game's files: is there room on the console?"));
        if (j->progress) j->progress->done += made;
        p += take;
        n -= take;
    }
    return 0;
}

/* the copies of a file another file has the same data as */
static int copy_file(const char *from, const char *to)
{
    int in = open(from, O_RDONLY), out = in < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    uint8_t buf[1 << 16];
    int r = in < 0 || out < 0 ? -1 : 0;
    while (!r) {
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0) r = -1;
        if (n <= 0) break;
        if (write_all(out, buf, (size_t)n, NULL)) r = -1;
    }
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    return r;
}

static int target_end(Job *j, const Target *t)
{
    const IData *d = target_data(j, t);
    char path[PC5_PATH];
    if (t->galaxy) {
        if (!sum_check(&j->sum, d->sum)) return job_failed(j, N_("A file in the installer is damaged (its checksum is wrong)."));
        /* a zlib stream: its two bytes, then deflate */
        const uint8_t *p = j->part.data;
        size_t n = j->part.len;
        if (n < 2 || (p[0] & 0x0f) != 8 || ((unsigned)p[0] << 8 | p[1]) % 31) return job_failed(j, N_("A file in the installer is damaged."));
        if (d->galaxy_size > PART_MAX) return job_failed(j, N_("Out of memory"));
        uint8_t *plain = pc5_alloc((size_t)d->galaxy_size + 1);
        if (!plain) return job_failed(j, N_("Out of memory"));
        long made = pc5_inflate(p + 2, n - 2, NULL, 0, plain, (size_t)d->galaxy_size);
        int r = 0;
        if (made != (long)d->galaxy_size) r = job_failed(j, N_("A file in the installer is damaged."));
        else {
            int fd = -1;
            uint64_t at = t->at;
            if (dest_path(j, t->pick, path, sizeof(path)) || (fd = open(path, O_WRONLY | O_CREAT, 0666)) < 0 ||
                write_all(fd, plain, (size_t)made, &at))
                r = job_failed(j, N_("PC5 couldn't write the game's files: is there room on the console?"));
            if (fd >= 0) close(fd);
            if (!r && j->progress) j->progress->done += (uint64_t)made;
        }
        pc5_free(plain);
        return r;
    }
    size_t made = unfilter_end(&j->unfilter, j->work);
    int r = 0;
    sum_add(&j->sum, j->work, made);
    if (made && write_all(j->fd, j->work, made, NULL)) r = job_failed(j, N_("PC5 couldn't write the game's files: is there room on the console?"));
    if (j->progress) j->progress->done += made;
    if (close(j->fd) && !r) r = job_failed(j, N_("PC5 couldn't write the game's files: is there room on the console?"));
    j->fd = -1;
    if (!r && !sum_check(&j->sum, d->sum)) r = job_failed(j, N_("A file in the installer is damaged (its checksum is wrong)."));
    if (j->progress) j->progress->files_done++;
    /* other files with these bytes */
    if (!r && j->same) {
        char other[PC5_PATH];
        if (dest_path(j, t->pick, path, sizeof(path))) return job_failed(j, N_("PC5 couldn't write the game's files."));
        for (uint32_t i = 0; i < j->plan->count && !r; i++) {
            if (i == t->pick || j->same[i] != t->pick + 1) continue;
            if (dest_path(j, i, other, sizeof(other)) || copy_file(path, other))
                r = job_failed(j, N_("PC5 couldn't write the game's files: is there room on the console?"));
            else if (j->progress) {
                j->progress->done += d->size;
                j->progress->files_done++;
            }
        }
    }
    return r;
}

/* The chunk's bytes, as they come: given to its entries in turn. */
static int chunk_sink(void *context, const uint8_t *p, size_t n)
{
    Job *j = context;
    if (j->progress && j->progress->cancel) return -1;
    while (j->at < j->target_count) {
        const Target *t = &j->targets[j->at];
        const IData *d = target_data(j, t);
        if (j->pos < d->offset) {
            uint64_t skip = d->offset - j->pos;
            if (!n) return 0;
            if (skip > n) skip = n;
            p += skip;
            n -= (size_t)skip;
            j->pos += skip;
            continue;
        }
        if (j->pos > d->offset && !j->started) return job_failed(j, N_("The installer's data is damaged."));
        if (!j->started) {
            if (target_start(j, t)) return -1;
            j->started = 1;
        }
        uint64_t left = d->offset + d->size - j->pos;
        size_t take = left < n ? (size_t)left : n;
        if (take && target_bytes(j, t, p, take)) return -1;
        p += take;
        n -= take;
        j->pos += take;
        if (j->pos < d->offset + d->size) return 0;
        j->started = 0;
        if (target_end(j, t)) return -1;
        j->at++;
    }
    return 1;
}

static long chunk_get(void *context, uint8_t *out, size_t n)
{
    Job *j = context;
    if (n > j->chunk_left) n = (size_t)j->chunk_left;
    if (!n) return 0;
    long r = slice_read(&j->sl, out, n, j->error, j->error_size);
    if (r > 0) j->chunk_left -= (uint64_t)r;
    return r;
}

/* One chunk read through, its targets (j->targets) written. 0, 1 cancelled, -1. */
static int chunk_run(Job *j)
{
    const IData *c = j->chunk;
    uint8_t magic[4];
    j->at = 0;
    j->pos = 0;
    j->started = 0;
    if (slice_seek(&j->sl, (int)c->first_slice, c->chunk_offset, j->error, j->error_size)) return -1;
    if (slice_read(&j->sl, magic, 4, j->error, j->error_size) != 4 || memcmp(magic, "zlb\x1a", 4))
        return job_failed(j, N_("The installer's data is damaged: is every part of it there?"));
    j->chunk_left = c->chunk_size;
    int r = 0;
    if (c->compression == COMP_STORED) {
        uint8_t *buf = pc5_alloc(IO);
        if (!buf) return job_failed(j, N_("Out of memory"));
        while (!r) {
            long n = chunk_get(j, buf, IO);
            if (n < 0) { r = -1; break; }
            if (!n) break;
            r = chunk_sink(j, buf, (size_t)n);
        }
        pc5_free(buf);
    } else if (c->compression == COMP_LZMA1 || c->compression == COMP_LZMA2) {
        uint8_t props[5];
        size_t np = c->compression == COMP_LZMA1 ? 5 : 1;
        if (chunk_get(j, props, np) != (long)np) return job_failed(j, N_("The installer's data is damaged."));
        Pc5LzmaStream *z = pc5_lzma_stream_new(c->compression == COMP_LZMA2, props);
        uint8_t *in = pc5_alloc(IO), *out = pc5_alloc(IO);
        if (!z || !in || !out) {
            r = job_failed(j, z ? N_("Out of memory") : N_("The installer's data is damaged, or needs more memory than PC5 has."));
        } else {
            size_t in_at = 0, in_len = 0;
            int end = 0;
            while (!r) {
                if (in_at == in_len && !end) {
                    long n = chunk_get(j, in, IO);
                    if (n < 0) { r = -1; break; }
                    if (!n) end = 1;
                    in_at = 0;
                    in_len = (size_t)(n > 0 ? n : 0);
                }
                size_t used = in_len - in_at, made = IO;
                int st = pc5_lzma_stream_run(z, in + in_at, &used, out, &made);
                in_at += used;
                if (st < 0) { r = job_failed(j, N_("The installer's data is damaged.")); break; }
                if (made) r = chunk_sink(j, out, made);
                if (st == 1 || (end && !made && in_at == in_len)) break;
            }
        }
        pc5_lzma_stream_free(z);
        pc5_free(in);
        pc5_free(out);
    } else if (c->compression == COMP_ZLIB) {
        Inflate *s = pc5_alloc(sizeof(*s));
        uint8_t h[2];
        if (!s) return job_failed(j, N_("Out of memory"));
        if (chunk_get(j, h, 2) != 2 || (h[0] & 0x0f) != 8 || ((unsigned)h[0] << 8 | h[1]) % 31) {
            pc5_free(s);
            return job_failed(j, N_("The installer's data is damaged."));
        }
        s->get = chunk_get;
        s->context = j;
        s->sink = chunk_sink;
        s->sink_context = j;
        if (inf_run(s) && !s->stop) r = job_failed(j, N_("The installer's data is damaged."));
        else if (s->failed) r = -1;
        else if (s->stop) r = 1;
        pc5_free(s);
    } else {
        return job_failed(j, N_("This installer's files are compressed with bzip2, which PC5 doesn't unpack."));
    }
    /* empty files at the chunk's very end: no bytes come for them */
    static const uint8_t none[1];
    if (!r && j->at < j->target_count) r = chunk_sink(j, none, 0);
    if (r < 0) {
        if (j->progress && j->progress->cancel) r = 2;
    }
    if (j->started) {
        if (j->fd >= 0) close(j->fd);
        j->fd = -1;
        sum_drop(&j->sum);
        j->started = 0;
    }
    if (r == 2) return 1;
    if (r < 0) return -1;
    if (j->at < j->target_count) return job_failed(j, N_("The installer's data ends early: is every part of it there?"));
    return 0;
}

static const Setup *target_setup;
static int target_cmp(const void *pa, const void *pb)
{
    const Target *a = pa, *b = pb;
    const IData *x = &target_setup->data[a->data], *y = &target_setup->data[b->data];
    if (x->first_slice != y->first_slice) return x->first_slice < y->first_slice ? -1 : 1;
    if (x->chunk_offset != y->chunk_offset) return x->chunk_offset < y->chunk_offset ? -1 : 1;
    if (x->offset != y->offset) return x->offset < y->offset ? -1 : 1;
    return a->data < b->data ? -1 : a->data > b->data;
}

int pc5_inno_unpack(const char *path, const char *language, const char *dest, Pc5InnoProgress *progress, char *error,
                    size_t size)
{
    Opened o;
    Plan plan = { 0 };
    Job j;
    Target *all = NULL;
    int r = -1;
    memset(&j, 0, sizeof(j));
    j.fd = -1;
    j.sl.exe = j.sl.f = -1;
    if (opened_open(&o, path, error, size)) return -1;
    if (plan_make(&o.s, language, &plan, error, size)) goto done;
    Setup *s = &o.s;
    if (progress) {
        progress->total = plan.bytes;
        progress->files = plan.count;
        progress->done = 0;
        progress->files_done = 0;
    }
    if (pc5_mkdirs(dest)) {
        fail(error, size, N_("PC5 couldn't make the game's folder."));
        goto done;
    }
    /* the folders setup makes ([Dirs]) */
    for (uint32_t i = 0; i < s->dir_count; i++) {
        const IDir *d = &s->dirs[i];
        char rel[PC5_PATH], full[PC5_PATH];
        if (d->temp || (d->languages && !pc5_inno_match(T_(s, d->languages), plan.language[0] ? plan.language : NULL, s->mode64)) ||
            (d->check && !pc5_inno_match(T_(s, d->check), NULL, s->mode64)) || app_path(T_(s, d->name), 0, rel, sizeof(rel)))
            continue;
        if (!pc5_join(full, sizeof(full), dest, rel)) pc5_mkdirs(full);
    }
    /* what each data entry goes to: an ordinary file once (others with the same data copy it), a
     * GOG Galaxy file's parts each */
    uint32_t total = 0;
    for (uint32_t i = 0; i < plan.count; i++) {
        const IFile *f = &s->files[plan.picks[i].file];
        total += f->galaxy ? f->galaxy_parts : 1;
    }
    all = pc5_alloc(sizeof(Target) * (total + 1));
    j.same = pc5_alloc(sizeof(uint32_t) * (plan.count + 1));
    j.work = pc5_alloc(IO + 16);
    if (!all || !j.same || !j.work) {
        fail(error, size, N_("Out of memory"));
        goto done;
    }
    j.o = &o;
    j.plan = &plan;
    j.dest = dest;
    uint32_t n = 0;
    for (uint32_t i = 0; i < plan.count; i++) {
        const IFile *f = &s->files[plan.picks[i].file];
        char full[PC5_PATH];
        if (f->galaxy) {
            /* made empty first: its parts are written where they go */
            int fd = -1;
            if (dest_path(&j, i, full, sizeof(full)) || (fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0) {
                fail(error, size, N_("PC5 couldn't write the game's files: is there room on the console?"));
                goto done;
            }
            close(fd);
            if (progress) progress->files_done += !f->galaxy_parts;
            for (uint32_t p = 0; p < f->galaxy_parts; p++) {
                const Part *part = &s->parts[f->galaxy_first + p];
                all[n++] = (Target){ part->data, i, 1, part->at };
            }
            if (progress && f->galaxy_parts) progress->files_done++;   /* counted as its parts come */
            continue;
        }
        /* the first file with this data writes it */
        uint32_t first = UINT32_MAX;
        for (uint32_t k = 0; k < n; k++)
            if (!all[k].galaxy && all[k].data == f->location) { first = all[k].pick; break; }
        if (first != UINT32_MAX) {
            j.same[i] = first + 1;
            continue;
        }
        all[n++] = (Target){ f->location, i, 0, 0 };
    }
    j.progress = progress;
    j.error = error;
    j.error_size = size;
    j.sl.exe = o.fd;
    j.sl.f = -1;
    j.sl.slice = -1;
    j.sl.data_offset = o.loader.data_offset;
    j.sl.per_disk = s->slices_per_disk ? s->slices_per_disk : 1;
    {
        const char *slash = strrchr(path, '/');
        size_t dl = slash ? (size_t)(slash - path) : 0;
        if (dl >= sizeof(j.sl.dir)) dl = sizeof(j.sl.dir) - 1;
        memcpy(j.sl.dir, path, dl);
        j.sl.dir[dl] = 0;
        if (!dl) pc5_copy(j.sl.dir, sizeof(j.sl.dir), ".");
        pc5_copy(j.sl.base, sizeof(j.sl.base), slash ? slash + 1 : path);
        size_t bl = strlen(j.sl.base);
        if (bl > 4 && pc5_ends_with_ci(j.sl.base, ".exe")) j.sl.base[bl - 4] = 0;
        if (pc5_casecmp(T_(s, s->base_name), j.sl.base)) pc5_copy(j.sl.base2, sizeof(j.sl.base2), T_(s, s->base_name));
    }
    target_setup = s;
    qsort(all, n, sizeof(Target), target_cmp);
    /* chunk by chunk: entries whose bytes don't overlap the last's in one pass, the others in
     * another pass over the same chunk */
    uint8_t *done_flags = pc5_alloc(n + 1);
    Target *pass = pc5_alloc(sizeof(Target) * (n + 1));
    if (!done_flags || !pass) {
        pc5_free(done_flags);
        pc5_free(pass);
        fail(error, size, N_("Out of memory"));
        goto done;
    }
    r = 0;
    for (uint32_t i = 0; i < n && !r;) {
        const IData *c = &s->data[all[i].data];
        uint32_t end = i;
        while (end < n && s->data[all[end].data].first_slice == c->first_slice &&
               s->data[all[end].data].chunk_offset == c->chunk_offset)
            end++;
        for (;;) {
            uint32_t count = 0;
            uint64_t reach = 0;
            for (uint32_t k = i; k < end; k++) {
                if (done_flags[k]) continue;
                const IData *d = &s->data[all[k].data];
                if (count && d->offset < reach) continue;
                pass[count++] = all[k];
                done_flags[k] = 1;
                reach = d->offset + d->size;
            }
            if (!count) break;
            j.chunk = c;
            j.targets = pass;
            j.target_count = count;
            r = chunk_run(&j);
            if (r) break;
        }
        i = end;
    }
    pc5_free(done_flags);
    pc5_free(pass);
done:
    if (j.fd >= 0) close(j.fd);
    slices_close(&j.sl);
    pc5_buf_free(&j.part);
    pc5_free(j.work);
    pc5_free(j.same);
    pc5_free(all);
    pc5_free(plan.picks);
    opened_close(&o);
    return r;
}
