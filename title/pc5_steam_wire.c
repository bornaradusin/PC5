/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: Steam's wire formats (pc5_steam_base.h): protobuf, base64, SHA-1, gzip and zip, Steam's
 * Adler-32, binary KeyValues and text VDF. After Playden's src/steam/backend
 * (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden contributors),
 * written again in C for PC5. */
#include "pc5_steam_base.h"
#include <errno.h>
#include <stdarg.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

char steam_root[PC5_PATH];
Pc5SteamNet steam_net;

void steam_say(const char *format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (steam_net.log) steam_net.log(line);
    else fprintf(stderr, "%s\n", line);
}

int steam_sleep_ms(int ms, volatile int *cancel)
{
    while (ms > 0) {
        if (cancel && *cancel) return -1;
        int step = ms > 200 ? 200 : ms;
        struct timespec t = { 0, (long)step * 1000000L };
        nanosleep(&t, NULL);
        ms -= step;
    }
    return 0;
}

void pc5_steam_store_init(const char *root, const Pc5SteamNet *net)
{
    pc5_copy(steam_root, sizeof(steam_root), root ? root : "");
    if (net) steam_net = *net;
}

/* ---- protobuf ---------------------------------------------------------------------------- */

static int put_varint(Pc5Buf *b, uint64_t v)
{
    uint8_t bytes[10];
    size_t n = 0;
    do {
        uint8_t byte = (uint8_t)(v & 0x7f);
        v >>= 7;
        bytes[n++] = (uint8_t)(byte | (v ? 0x80 : 0));
    } while (v);
    return pc5_buf_put(b, bytes, n);
}

int pb_varint(Pc5Buf *b, uint32_t field, uint64_t value)
{
    return put_varint(b, (uint64_t)field << 3) || put_varint(b, value);
}

int pb_int32(Pc5Buf *b, uint32_t field, int32_t value)
{
    return pb_varint(b, field, (uint64_t)(int64_t)value);
}

int pb_fixed32(Pc5Buf *b, uint32_t field, uint32_t value)
{
    uint8_t bytes[4] = { (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
    return put_varint(b, (uint64_t)field << 3 | 5) || pc5_buf_put(b, bytes, 4);
}

int pb_fixed64(Pc5Buf *b, uint32_t field, uint64_t value)
{
    uint8_t bytes[8];
    for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)(value >> (8 * i));
    return put_varint(b, (uint64_t)field << 3 | 1) || pc5_buf_put(b, bytes, 8);
}

int pb_bytes(Pc5Buf *b, uint32_t field, const void *data, size_t size)
{
    return put_varint(b, (uint64_t)field << 3 | 2) || put_varint(b, size) || (size && pc5_buf_put(b, data, size));
}

int pb_string(Pc5Buf *b, uint32_t field, const char *text)
{
    return pb_bytes(b, field, text, strlen(text));
}

void pb_reader(PbReader *r, const void *data, size_t size)
{
    r->p = data;
    r->end = r->p + size;
}

static int get_varint(PbReader *r, uint64_t *v)
{
    *v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (r->p >= r->end) return -1;
        uint8_t byte = *r->p++;
        *v |= (uint64_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) return 0;
    }
    return -1;
}

int pb_next(PbReader *r, PbField *f)
{
    uint64_t key;
    memset(f, 0, sizeof(*f));
    if (r->p >= r->end) return 0;
    if (get_varint(r, &key) || (key >> 3) == 0 || (key >> 3) > 0x1fffffff) return -1;
    f->field = (uint32_t)(key >> 3);
    f->wire = (int)(key & 7);
    switch (f->wire) {
    case 0:
        return get_varint(r, &f->value) ? -1 : 1;
    case 1:
        if (r->end - r->p < 8) return -1;
        for (int i = 0; i < 8; i++) f->value |= (uint64_t)r->p[i] << (8 * i);
        r->p += 8;
        return 1;
    case 5:
        if (r->end - r->p < 4) return -1;
        for (int i = 0; i < 4; i++) f->value |= (uint64_t)r->p[i] << (8 * i);
        r->p += 4;
        return 1;
    case 2: {
        uint64_t n;
        if (get_varint(r, &n) || n > (uint64_t)(r->end - r->p)) return -1;
        f->data = r->p;
        f->size = (size_t)n;
        r->p += n;
        return 1;
    }
    default:
        return -1;
    }
}

/* ---- base64, hex, SHA-1 -------------------------------------------------------------------- */

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int steam_base64(const uint8_t *in, size_t n, char *out, size_t out_size)
{
    size_t at = 0;
    if ((n + 2) / 3 * 4 + 1 > out_size) return -1;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[at++] = b64[v >> 18 & 63];
        out[at++] = b64[v >> 12 & 63];
        out[at++] = i + 1 < n ? b64[v >> 6 & 63] : '=';
        out[at++] = i + 2 < n ? b64[v & 63] : '=';
    }
    out[at] = 0;
    return 0;
}

static int b64_value(char c, int url)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == (url ? '-' : '+')) return 62;
    if (c == (url ? '_' : '/')) return 63;
    return -1;
}

static long unbase64(const char *in, size_t size, uint8_t *out, size_t out_size, int url)
{
    uint32_t bits = 0;
    int have = 0, pad = 0;
    size_t at = 0;
    for (size_t i = 0; i < size; i++) {
        char c = in[i];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        if (c == '=' && !url) { pad++; continue; }
        if (pad) return -1;
        int v = b64_value(c, url);
        if (v < 0) return -1;
        bits = bits << 6 | (uint32_t)v;
        have += 6;
        if (have >= 8) {
            have -= 8;
            if (at >= out_size) return -1;
            out[at++] = (uint8_t)(bits >> have);
        }
    }
    return (long)at;
}

long steam_unbase64(const char *in, size_t size, uint8_t *out, size_t out_size)
{
    return unbase64(in, size, out, out_size, 0);
}

long steam_unbase64url(const char *in, size_t size, uint8_t *out, size_t out_size)
{
    return unbase64(in, size, out, out_size, 1);
}

void steam_hex(const uint8_t *bytes, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 15];
    }
    out[n * 2] = 0;
}

int steam_unhex(const char *hex, uint8_t *out, size_t out_size)
{
    size_t n = strlen(hex);
    if (n % 2 || n / 2 > out_size) return -1;
    for (size_t i = 0; i < n / 2; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            char c = hex[i * 2 + k];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return -1;
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
    }
    return (int)(n / 2);
}

void steam_sha1(const void *data, size_t size, uint8_t digest[20])
{
    const uint8_t *in = data;
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    uint8_t block[64];
    uint64_t bits = (uint64_t)size * 8;
    size_t total = ((size + 8) / 64 + 1) * 64;
    for (size_t off = 0; off < total; off += 64) {
        if (off + 64 <= size) memcpy(block, in + off, 64);
        else
            for (size_t i = 0; i < 64; i++) block[i] = off + i < size ? in[off + i] : off + i == size ? 0x80 : 0;
        if (off + 64 == total)
            for (int i = 0; i < 8; i++) block[56 + i] = (uint8_t)(bits >> (56 - 8 * i));
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 | block[i * 4 + 3];
        for (int i = 16; i < 80; i++) {
            uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = x << 1 | x >> 31;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t temp = (a << 5 | a >> 27) + f + e + k + w[i];
            e = d;
            d = c;
            c = b << 30 | b >> 2;
            b = a;
            a = temp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 4; j++) digest[i * 4 + j] = (uint8_t)(h[i] >> (24 - 8 * j));
}

uint32_t pc5_steam_adler0(const void *data, size_t size)
{
    const uint8_t *p = data;
    uint32_t a = 0, b = 0;
    for (size_t i = 0; i < size; i++) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    return b << 16 | a;
}

/* ---- files ------------------------------------------------------------------------------- */

int steam_parent_dirs(const char *path)
{
    char dir[PC5_PATH];
    if (pc5_format(dir, sizeof(dir), "%s", path)) return -1;
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    *slash = 0;
    return dir[0] ? pc5_mkdirs(dir) : 0;
}

int steam_write_whole(const char *path, const void *data, size_t size)
{
    char part[PC5_PATH + 16];
    if (pc5_format(part, sizeof(part), "%s.part", path) || steam_parent_dirs(path)) return -1;
    if (pc5_write_file(part, data, size)) {
        unlink(part);
        return -1;
    }
    if (rename(part, path)) {
        unlink(part);
        return -1;
    }
    return 0;
}

/* ---- gzip and zip -------------------------------------------------------------------------- */

int steam_gunzip(const uint8_t *in, size_t size, size_t cap, Pc5Buf *out)
{
    out->len = 0;
    if (size < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8) return -1;
    uint8_t flags = in[3];
    size_t at = 10;
    if (flags & 4) {
        if (at + 2 > size) return -1;
        at += 2 + ((size_t)in[at] | (size_t)in[at + 1] << 8);
    }
    if (flags & 8) { while (at < size && in[at]) at++; at++; }
    if (flags & 16) { while (at < size && in[at]) at++; at++; }
    if (flags & 2) at += 2;
    if (at + 8 > size) return -1;
    const uint8_t *t = in + size - 8;
    uint32_t crc = (uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24;
    uint32_t isize = (uint32_t)t[4] | (uint32_t)t[5] << 8 | (uint32_t)t[6] << 16 | (uint32_t)t[7] << 24;
    if (isize > cap || pc5_buf_reserve(out, (size_t)isize + 1)) return -1;
    long made = pc5_inflate(in + at, size - 8 - at, NULL, 0, out->data, isize);
    if (made < 0 || (uint32_t)made != isize || pc5_crc32(out->data, (size_t)made) != crc) return -1;
    out->len = (size_t)made;
    return pc5_buf_terminate(out);
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int steam_unzip_first(const uint8_t *in, size_t size, size_t cap, Pc5Buf *out)
{
    out->len = 0;
    if (size < 22) return -1;
    /* the end of the central directory, a comment of up to 64 KiB after it */
    size_t eocd = SIZE_MAX;
    for (size_t back = 0; back <= 65535 + 22 && back + 22 <= size; back++) {
        size_t at = size - 22 - back;
        if (le32(in + at) == 0x06054b50) { eocd = at; break; }
    }
    if (eocd == SIZE_MAX) return -1;
    uint32_t central = le32(in + eocd + 16);
    if (central == 0xffffffffu || (size_t)central + 46 > size || le32(in + central) != 0x02014b50) return -1;
    const uint8_t *c = in + central;
    uint16_t flags = le16(c + 8), method = le16(c + 10);
    uint32_t csize = le32(c + 20), usize = le32(c + 24), local = le32(c + 42);
    if ((flags & 1) || csize == 0xffffffffu || usize == 0xffffffffu || usize > cap || (size_t)local + 30 > size ||
        le32(in + local) != 0x04034b50)
        return -1;
    size_t data = (size_t)local + 30 + le16(in + local + 26) + le16(in + local + 28);
    if (data + csize > size || pc5_buf_reserve(out, (size_t)usize + 1)) return -1;
    if (method == 0) {
        if (csize != usize) return -1;
        memcpy(out->data, in + data, usize);
    } else if (method == 8) {
        long made = pc5_inflate(in + data, csize, NULL, 0, out->data, usize);
        if (made < 0 || (uint32_t)made != usize) return -1;
    } else {
        return -1;
    }
    out->len = usize;
    return pc5_buf_terminate(out);
}

/* ---- binary KeyValues ----------------------------------------------------------------------- */

typedef struct Bkv {
    const uint8_t *p, *end;
    int nodes;
} Bkv;

static const char *bkv_string(Bkv *k)
{
    const uint8_t *start = k->p;
    while (k->p < k->end && *k->p) k->p++;
    if (k->p >= k->end) return NULL;
    k->p++;
    return (const char *)start;
}

/* Walks a section; values under <section> at depth 1 below the root collected. */
static int bkv_walk(Bkv *k, int depth, int collecting, const char *section, uint32_t *ids, int max, int *count)
{
    for (;;) {
        if (k->p >= k->end) return depth ? -1 : 0;
        uint8_t type = *k->p++;
        if (type == 8) return 0;
        const char *key = bkv_string(k);
        if (!key || depth > 32 || ++k->nodes > 100000) return -1;
        switch (type) {
        case 0:
            if (bkv_walk(k, depth + 1, depth == 1 && !strcasecmp(key, section), section, ids, max, count)) return -1;
            break;
        case 1:
            if (!bkv_string(k)) return -1;
            break;
        case 2: case 3: case 4: case 6: {
            if (k->end - k->p < 4) return -1;
            uint32_t v = (uint32_t)k->p[0] | (uint32_t)k->p[1] << 8 | (uint32_t)k->p[2] << 16 | (uint32_t)k->p[3] << 24;
            if (collecting && type == 2 && *count < max) ids[(*count)++] = v;
            k->p += 4;
            break;
        }
        case 7: case 10:
            if (k->end - k->p < 8) return -1;
            k->p += 8;
            break;
        default:
            return -1;
        }
    }
}

int bkv_ids(const uint8_t *data, size_t size, const char *section, uint32_t *ids, int max)
{
    Bkv k = { data, data + size, 0 };
    int count = 0;
    if (bkv_walk(&k, 0, 0, section, ids, max, &count)) return -1;
    return count;
}

/* ---- text VDF ------------------------------------------------------------------------------- */

static int vdf_add(Vdf *v, char *key, char *value)
{
    if (v->count == v->cap) {
        int cap = v->cap ? v->cap * 2 : 256;
        VdfNode *grown = pc5_realloc(v->nodes, sizeof(VdfNode) * (size_t)cap);
        if (!grown) return -1;
        v->nodes = grown;
        v->cap = cap;
    }
    VdfNode *n = &v->nodes[v->count];
    n->key = key;
    n->value = value;
    n->first_child = n->next = -1;
    return v->count++;
}

/* A token from the text at *p, copied (unescaped) into the arena at *w: 1 a string (*out), 2 '{',
 * 3 '}', 0 the end, -1 an error. */
static int vdf_token(const char **p, const char *end, char **w, char **out)
{
    for (;;) {
        while (*p < end && (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n')) (*p)++;
        if (*p + 1 < end && (*p)[0] == '/' && (*p)[1] == '/') {
            while (*p < end && **p != '\n') (*p)++;
            continue;
        }
        break;
    }
    if (*p >= end) return 0;
    if (**p == '{') { (*p)++; return 2; }
    if (**p == '}') { (*p)++; return 3; }
    *out = *w;
    if (**p == '"') {
        (*p)++;
        while (*p < end && **p != '"') {
            if (**p == '\\' && *p + 1 < end) {
                char c = (*p)[1];
                if (c == 'n') *(*w)++ = '\n';
                else if (c == 't') *(*w)++ = '\t';
                else if (c == '\\' || c == '"') *(*w)++ = c;
                else { *(*w)++ = '\\'; *(*w)++ = c; }
                *p += 2;
                continue;
            }
            *(*w)++ = *(*p)++;
        }
        if (*p >= end) return -1;
        (*p)++;
    } else {
        while (*p < end && **p != ' ' && **p != '\t' && **p != '\r' && **p != '\n' && **p != '{' && **p != '}' && **p != '"')
            *(*w)++ = *(*p)++;
    }
    *(*w)++ = 0;
    return 1;
}

static int vdf_section(Vdf *v, const char **p, const char *end, char **w, int parent, int depth)
{
    int last = -1;
    if (depth > 64) return -1;
    for (;;) {
        char *key = NULL, *value = NULL;
        int t = vdf_token(p, end, w, &key);
        if (t == 0) return depth ? -1 : 0;
        if (t == 3) return depth ? 0 : -1;
        if (t != 1) return -1;
        int u = vdf_token(p, end, w, &value);
        int node;
        if (u == 2) {
            if ((node = vdf_add(v, key, NULL)) < 0) return -1;
        } else if (u == 1) {
            if ((node = vdf_add(v, key, value)) < 0) return -1;
        } else {
            return -1;
        }
        if (last >= 0) v->nodes[last].next = node;
        else if (parent >= 0) v->nodes[parent].first_child = node;
        last = node;
        if (u == 2 && vdf_section(v, p, end, w, node, depth + 1)) return -1;
    }
}

int vdf_parse(Vdf *v, const char *text, size_t size)
{
    memset(v, 0, sizeof(*v));
    while (size && !text[size - 1]) size--;   /* trailing NULs */
    /* the arena: each token copied with its NUL, never longer than the text twice */
    if (memchr(text, 0, size) || !(v->text = pc5_alloc(size * 2 + 16))) return -1;
    char *w = v->text;
    /* a root holding the file's top keys */
    if (vdf_add(v, w, NULL) < 0) { vdf_free(v); return -1; }
    *w++ = 0;
    const char *p = text;
    if (vdf_section(v, &p, text + size, &w, 0, 0)) { vdf_free(v); return -1; }
    return 0;
}

void vdf_free(Vdf *v)
{
    pc5_free(v->nodes);
    pc5_free(v->text);
    memset(v, 0, sizeof(*v));
}

int vdf_find(const Vdf *v, int node, const char *path)
{
    char part[128];
    while (node >= 0 && *path) {
        const char *slash = strchr(path, '/');
        size_t n = slash ? (size_t)(slash - path) : strlen(path);
        if (n >= sizeof(part)) return -1;
        memcpy(part, path, n);
        part[n] = 0;
        int child = v->nodes[node].first_child;
        while (child >= 0 && strcasecmp(v->nodes[child].key, part)) child = v->nodes[child].next;
        node = child;
        path = slash ? slash + 1 : path + n;
    }
    return node;
}

const char *vdf_value(const Vdf *v, int node, const char *path)
{
    int n = vdf_find(v, node, path);
    return n >= 0 && v->nodes[n].value ? v->nodes[n].value : "";
}
