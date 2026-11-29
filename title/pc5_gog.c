/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: GOG: the account, the library and the shared pieces (pc5_gog.h). After Playden's src/gog
 * (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden contributors),
 * written again in C for PC5. */
#include "pc5_gog_base.h"
#include "pc5_cab.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

char gog_root[PC5_PATH];
Pc5GogHttp gog_http;

static pthread_mutex_t session_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    int loaded, signed_in;
    char refresh[4100], user_id[24], name[260];
    char access[4100];
    time_t expires;
} session;

void gog_say(const char *format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    fprintf(stderr, "%s\n", line);
}

void pc5_gog_init(const char *root, const Pc5GogHttp *http)
{
    pc5_copy(gog_root, sizeof(gog_root), root ? root : "");
    if (http) gog_http = *http;
}

/* ---- MD5 (RFC 1321) --------------------------------------------------------------------- */

static const uint32_t md5_k[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};
static const uint8_t md5_r[64] = { 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                   5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                                   4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                   6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };

static void md5_block(GogMd5 *m, const uint8_t *p)
{
    uint32_t w[16], a = m->a, b = m->b, c = m->c, d = m->d;
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] | (uint32_t)p[i * 4 + 1] << 8 | (uint32_t)p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
        else { f = c ^ (b | ~d); g = (7 * i) % 16; }
        uint32_t t = d;
        d = c;
        c = b;
        uint32_t x = a + f + md5_k[i] + w[g];
        b = b + ((x << md5_r[i]) | (x >> (32 - md5_r[i])));
        a = t;
    }
    m->a += a;
    m->b += b;
    m->c += c;
    m->d += d;
}

void gog_md5_init(GogMd5 *m)
{
    memset(m, 0, sizeof(*m));
    m->a = 0x67452301;
    m->b = 0xefcdab89;
    m->c = 0x98badcfe;
    m->d = 0x10325476;
}

void gog_md5_update(GogMd5 *m, const void *data, size_t size)
{
    const uint8_t *p = data;
    m->length += size;
    while (size) {
        size_t take = 64 - m->used;
        if (take > size) take = size;
        memcpy(m->block + m->used, p, take);
        m->used += take;
        p += take;
        size -= take;
        if (m->used == 64) {
            md5_block(m, m->block);
            m->used = 0;
        }
    }
}

void gog_md5_final(GogMd5 *m, uint8_t digest[16])
{
    uint64_t bits = m->length * 8;
    uint8_t pad = 0x80, zero = 0, length[8];
    gog_md5_update(m, &pad, 1);
    while (m->used != 56) gog_md5_update(m, &zero, 1);
    for (int i = 0; i < 8; i++) length[i] = (uint8_t)(bits >> (8 * i));
    gog_md5_update(m, length, 8);
    uint32_t words[4] = { m->a, m->b, m->c, m->d };
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) digest[i * 4 + j] = (uint8_t)(words[i] >> (8 * j));
}

void gog_md5(const void *data, size_t size, uint8_t digest[16])
{
    GogMd5 m;
    gog_md5_init(&m);
    gog_md5_update(&m, data, size);
    gog_md5_final(&m, digest);
}

void gog_hex(const uint8_t *bytes, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 15];
    }
    out[n * 2] = 0;
}

void pc5_gog_md5_hex(const void *data, size_t size, char out[33])
{
    uint8_t digest[16];
    gog_md5(data, size, digest);
    gog_hex(digest, 16, out);
}

int gog_is_md5(const char *text)
{
    if (!text || strlen(text) != 32) return 0;
    for (const char *p = text; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return 0;
    return 1;
}

int gog_galaxy(const char *hash, char *out, size_t size)
{
    if (strlen(hash) < 4) return -1;
    return pc5_format(out, size, "%.2s/%.2s/%s", hash, hash + 2, hash);
}

int gog_encode(const char *text, char *out, size_t size)
{
    static const char digits[] = "0123456789ABCDEF";
    size_t at = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        int plain = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' ||
                    *p == '.' || *p == '_' || *p == '~';
        if (at + (plain ? 1 : 3) >= size) return -1;
        if (plain) out[at++] = (char)*p;
        else {
            out[at++] = '%';
            out[at++] = digits[*p >> 4];
            out[at++] = digits[*p & 15];
        }
    }
    out[at] = 0;
    return 0;
}

uint64_t gog_id(const char *text)
{
    uint64_t value = 0;
    size_t n = text ? strlen(text) : 0;
    if (!n || n > 20 || text[0] == '0') return 0;
    for (size_t i = 0; i < n; i++) {
        if (text[i] < '0' || text[i] > '9') return 0;
        uint64_t digit = (uint64_t)(text[i] - '0');
        if (value > (UINT64_MAX - digit) / 10) return 0;
        value = value * 10 + digit;
    }
    return value;
}

uint64_t gog_json_id(const Pc5Json *json, uint32_t token)
{
    char text[32];
    if (!token || (json->tokens[token].type != PC5_JSON_NUMBER && json->tokens[token].type != PC5_JSON_STRING)) return 0;
    if (pc5_json_text(json, token, text, sizeof(text))) return 0;
    return gog_id(text);
}

void gog_json_str(const Pc5Json *json, uint32_t object, const char *key, char *out, size_t size)
{
    uint32_t t = object ? pc5_json_get(json, object, key) : 0;
    out[0] = 0;
    if (t && json->tokens[t].type == PC5_JSON_STRING && pc5_json_text(json, t, out, size)) out[0] = 0;
}

int gog_json_u64(const Pc5Json *json, uint32_t token, uint64_t *out)
{
    char text[32];
    *out = 0;
    if (!token || (json->tokens[token].type != PC5_JSON_NUMBER && json->tokens[token].type != PC5_JSON_STRING)) return -1;
    if (pc5_json_text(json, token, text, sizeof(text))) return -1;
    if (!strcmp(text, "0")) return 0;
    uint64_t v = gog_id(text);
    if (!v) return -1;
    *out = v;
    return 0;
}

int gog_json_true(const Pc5Json *json, uint32_t token)
{
    return token && json->tokens[token].type == PC5_JSON_LITERAL && json->tokens[token].end - json->tokens[token].start == 4 &&
           !strncmp(json->text + json->tokens[token].start, "true", 4);
}

int gog_sleep_ms(int ms, volatile int *cancel)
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

/* ---- zlib ------------------------------------------------------------------------------- */

static uint32_t adler32(const uint8_t *data, size_t size)
{
    uint32_t a = 1, b = 0;
    while (size) {
        size_t n = size > 5552 ? 5552 : size;
        size -= n;
        while (n--) {
            a += *data++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}

long pc5_gog_zlib(const uint8_t *in, size_t size, uint8_t *out, size_t out_size)
{
    if (size < 6) return -1;
    if ((in[0] & 0x0f) != 8 || (in[0] >> 4) > 7 || ((unsigned)in[0] * 256 + in[1]) % 31 || (in[1] & 0x20)) return -1;
    long made = pc5_inflate(in + 2, size - 6, NULL, 0, out, out_size);
    if (made < 0) return -1;
    const uint8_t *t = in + size - 4;
    uint32_t want = (uint32_t)t[0] << 24 | (uint32_t)t[1] << 16 | (uint32_t)t[2] << 8 | t[3];
    if (adler32(out, (size_t)made) != want) return -1;
    return made;
}

int gog_unzlib(const uint8_t *in, size_t size, size_t cap, Pc5Buf *out)
{
    size_t room = size * 8 < (1u << 20) ? (1u << 20) : size * 8;
    out->len = 0;
    for (;;) {
        if (room > cap) room = cap;
        if (pc5_buf_reserve(out, room + 1)) return -1;
        long made = pc5_gog_zlib(in, size, out->data, room);
        if (made >= 0) {
            out->len = (size_t)made;
            return pc5_buf_terminate(out);
        }
        if (room >= cap) return -1;
        room *= 4;
    }
}

/* ---- paths ------------------------------------------------------------------------------ */

int pc5_gog_path(const char *raw, char *out, size_t size)
{
    char work[1100];
    size_t n = strlen(raw);
    if (!n || n > 1024) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c < 0x20 || c == 0x7f) return -1;
        work[i] = c == '\\' ? '/' : (char)c;
    }
    work[n] = 0;
    char *p = work;
    if (*p == '/') p++;
    if (!*p || *p == '/') return -1;
    for (char *part = p;;) {
        char *slash = strchr(part, '/');
        size_t len = slash ? (size_t)(slash - part) : strlen(part);
        if (!len || len > 255) return -1;
        if ((len == 1 && part[0] == '.') || (len == 2 && part[0] == '.' && part[1] == '.')) return -1;
        for (size_t i = 0; i < len; i++)
            if (strchr(":*?\"<>|", part[i])) return -1;
        if (part[len - 1] == '.' || part[len - 1] == ' ') return -1;
        if (part == p && !strncasecmp(part, ".pc5", 4)) return -1;   /* PC5's own notes */
        if (!slash) break;
        part = slash + 1;
    }
    return pc5_format(out, size, "%s", p);
}

void gog_fold(const char *text, char *out, size_t size)
{
    size_t i = 0;
    for (; text[i] && i + 1 < size; i++) out[i] = (char)((text[i] >= 'A' && text[i] <= 'Z') ? text[i] + 32 : text[i]);
    out[i] = 0;
}

int gog_parent_dirs(const char *path)
{
    char dir[PC5_PATH];
    if (pc5_format(dir, sizeof(dir), "%s", path)) return -1;
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    *slash = 0;
    return dir[0] ? pc5_mkdirs(dir) : 0;
}

void gog_folder_name(const char *title, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = title; *p && at + 1 < size; p++) {
        unsigned char c = (unsigned char)*p;
        out[at++] = (c < 0x20 || strchr(":*?\"<>|/\\", c)) ? ' ' : (char)c;
    }
    out[at] = 0;
    while (at && (out[at - 1] == ' ' || out[at - 1] == '.')) out[--at] = 0;
    size_t start = 0;
    while (out[start] == ' ' || out[start] == '.') start++;
    memmove(out, out + start, strlen(out + start) + 1);
    if (!out[0]) pc5_copy(out, size, "GOG game");
}

int gog_write_whole(const char *path, const void *data, size_t size)
{
    char part[PC5_PATH + 16];
    if (pc5_format(part, sizeof(part), "%s.part", path) || gog_parent_dirs(path)) return -1;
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

/* ---- the account --------------------------------------------------------------------------- */

static int session_path(char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/gog/session.txt", gog_root);
}

static void session_load(void)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (session.loaded) return;
    session.loaded = 1;
    if (session_path(path, sizeof(path)) || pc5_read_file(path, &buf, 16384) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return;
    }
    char *lines[3] = { 0 }, *at = (char *)buf.data;
    for (int i = 0; i < 3 && at; i++) {
        char *end = strchr(at, '\n');
        if (end) *end++ = 0;
        lines[i] = at;
        at = end;
    }
    if (lines[0] && lines[1] && lines[2] && lines[0][0] && gog_id(lines[1])) {
        pc5_copy(session.refresh, sizeof(session.refresh), lines[0]);
        pc5_copy(session.user_id, sizeof(session.user_id), lines[1]);
        pc5_copy(session.name, sizeof(session.name), lines[2]);
        session.signed_in = 1;
    }
    memset(buf.data, 0, buf.len);
    pc5_buf_free(&buf);
}

static void session_save(void)
{
    char path[PC5_PATH], dir[PC5_PATH];
    Pc5Buf buf = { 0 };
    if (session_path(path, sizeof(path)) || pc5_format(dir, sizeof(dir), "%s/pc5/gog", gog_root) || pc5_mkdirs(dir)) return;
    chmod(dir, 0700);
    if (pc5_buf_printf(&buf, "%s\n%s\n%s\n", session.refresh, session.user_id, session.name) ||
        gog_write_whole(path, buf.data, buf.len))
        gog_say("PC5 GOG the sign-in couldn't be kept for the next start");
    chmod(path, 0600);
    if (buf.data) memset(buf.data, 0, buf.len);
    pc5_buf_free(&buf);
}

static void session_forget(void)
{
    char path[PC5_PATH];
    memset(&session, 0, sizeof(session));
    session.loaded = 1;
    if (!session_path(path, sizeof(path))) unlink(path);
}

int pc5_gog_code_from_paste(const char *paste, char *code, size_t size)
{
    static const char prefix[] = "https://embed.gog.com/on_login_success";
    char work[4100];
    size_t n;
    code[0] = 0;
    if (!paste) return -1;
    while (*paste == ' ' || (*paste >= '\t' && *paste <= '\r')) paste++;
    n = strlen(paste);
    while (n && (paste[n - 1] == ' ' || (paste[n - 1] >= '\t' && paste[n - 1] <= '\r'))) n--;
    if (!n || n >= sizeof(work)) return -1;
    memcpy(work, paste, n);
    work[n] = 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)work[i] < 0x20 || work[i] == 0x7f) return -1;
    if (strncmp(work, prefix, sizeof(prefix) - 1)) {
        /* the code alone */
        if (n < 16 || n > 1024) return -1;
        for (size_t i = 0; i < n; i++) {
            char c = work[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                  c == '_' || c == '~'))
                return -1;
        }
        return pc5_format(code, size, "%s", work);
    }
    char *rest = work + sizeof(prefix) - 1, *hash = strchr(rest, '#');
    if (hash) *hash = 0;
    if (*rest != '?') return -1;
    for (char *pair = rest + 1; pair && *pair;) {
        char *amp = strchr(pair, '&');
        if (amp) *amp = 0;
        if (!strncmp(pair, "code=", 5) && pair[5]) {
            char decoded[1100];
            size_t at = 0;
            for (const char *p = pair + 5; *p; p++) {
                if (at + 1 >= sizeof(decoded)) return -1;
                if (*p == '%') {
                    int hi = isxdigit((unsigned char)p[1]) ? (isdigit((unsigned char)p[1]) ? p[1] - '0' : (p[1] | 0x20) - 'a' + 10) : -1;
                    int lo = hi >= 0 && isxdigit((unsigned char)p[2]) ? (isdigit((unsigned char)p[2]) ? p[2] - '0' : (p[2] | 0x20) - 'a' + 10) : -1;
                    if (lo < 0) return -1;
                    decoded[at++] = (char)(hi * 16 + lo);
                    p += 2;
                } else {
                    decoded[at++] = *p;
                }
            }
            decoded[at] = 0;
            if (!at || at > 1024) return -1;
            for (size_t i = 0; i < at; i++) {
                char c = decoded[i];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                      c == '_' || c == '~'))
                    return -1;
            }
            return pc5_format(code, size, "%s", decoded);
        }
        pair = amp ? amp + 1 : NULL;
    }
    return -1;
}

/* GOG's token answer: 0 taken, 1 rejected (the code or the sign-in is no good), -1 no answer
 * or one that can't be read. */
static int token_request(const char *query, char *error, size_t size)
{
    char url[6000];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0, result = -1;
    if (pc5_format(url, sizeof(url), "https://auth.gog.com/token?client_id=" GOG_CLIENT_ID
                   "&client_secret=" GOG_CLIENT_SECRET "&%s", query)) {
        snprintf(error, size, "%s", "The sign-in is too long.");
        return -1;
    }
    if (!gog_http.get || gog_http.get(gog_http.context, url, NULL, &buf, 65536, &status)) {
        snprintf(error, size, "%s", "GOG didn't answer. Check the console's internet connection.");
        goto out;
    }
    if (pc5_buf_terminate(&buf)) goto out;
    if (status == 401 || (status == 400 && strstr((char *)buf.data, "invalid_grant"))) {
        snprintf(error, size, "%s", "GOG didn't accept the sign-in. Sign in again.");
        result = 1;
        goto out;
    }
    if (status != 200 || pc5_json_parse(&json, (char *)buf.data, buf.len, 256)) {
        snprintf(error, size, "GOG answered with an error (%d). Try again later.", status);
        goto out;
    }
    char access[4100], refresh[4100], user[32];
    gog_json_str(&json, 0, "access_token", access, sizeof(access));
    gog_json_str(&json, 0, "refresh_token", refresh, sizeof(refresh));
    uint64_t uid = gog_json_id(&json, pc5_json_get(&json, 0, "user_id"));
    double expires = pc5_json_number(&json, pc5_json_get(&json, 0, "expires_in"), 3600);
    if (!access[0] || !refresh[0] || !uid) {
        snprintf(error, size, "%s", "GOG's answer was missing the sign-in.");
        goto out;
    }
    if (expires < 60) expires = 60;
    if (expires > 86400) expires = 86400;
    snprintf(user, sizeof(user), "%llu", (unsigned long long)uid);
    pc5_copy(session.access, sizeof(session.access), access);
    pc5_copy(session.refresh, sizeof(session.refresh), refresh);
    pc5_copy(session.user_id, sizeof(session.user_id), user);
    session.expires = time(NULL) + (time_t)expires;
    memset(access, 0, sizeof(access));
    memset(refresh, 0, sizeof(refresh));
    result = 0;
out:
    memset(url, 0, sizeof(url));
    if (buf.data) memset(buf.data, 0, buf.len);
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

int pc5_gog_sign_in(const char *code, char *error, size_t size)
{
    char encoded[3200], query[3600], auth[4200];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0, result = -1;

    error[0] = 0;
    if (gog_encode(code, encoded, sizeof(encoded)) ||
        pc5_format(query, sizeof(query), "grant_type=authorization_code&redirect_uri=%s&code=%s",
                   "https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient", encoded)) {
        snprintf(error, size, "%s", "That isn't a GOG sign-in.");
        return -1;
    }
    pthread_mutex_lock(&session_lock);
    session_load();
    if (token_request(query, error, size)) goto out;
    if (pc5_format(auth, sizeof(auth), "Bearer %s", session.access) ||
        gog_http.get(gog_http.context, "https://embed.gog.com/userData.json", auth, &buf, 1 << 20, &status) ||
        status != 200 || pc5_buf_terminate(&buf) || pc5_json_parse(&json, (char *)buf.data, buf.len, 70000)) {
        snprintf(error, size, "%s", "GOG didn't say who is signed in. Try again.");
        goto out;
    }
    gog_json_str(&json, 0, "username", session.name, sizeof(session.name));
    if (!session.name[0]) pc5_copy(session.name, sizeof(session.name), "GOG");
    session.signed_in = 1;
    session_save();
    gog_say("PC5 GOG signed in");
    result = 0;
out:
    if (result) {
        memset(session.access, 0, sizeof(session.access));
        if (!session.signed_in) memset(&session, 0, sizeof(session)), session.loaded = 1;
    }
    memset(auth, 0, sizeof(auth));
    memset(query, 0, sizeof(query));
    pthread_mutex_unlock(&session_lock);
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

int pc5_gog_signed_in(char *name, size_t size)
{
    pthread_mutex_lock(&session_lock);
    session_load();
    int in = session.signed_in;
    if (name) pc5_copy(name, size, in ? session.name : "");
    pthread_mutex_unlock(&session_lock);
    return in;
}

void pc5_gog_sign_out(void)
{
    pthread_mutex_lock(&session_lock);
    session_forget();
    pthread_mutex_unlock(&session_lock);
    gog_say("PC5 GOG signed out");
}

int pc5_gog_bearer(char *out, size_t size, int *signed_out, char *error, size_t error_size)
{
    int result = -1;
    if (signed_out) *signed_out = 0;
    pthread_mutex_lock(&session_lock);
    session_load();
    if (!session.signed_in) {
        if (signed_out) *signed_out = 1;
        snprintf(error, error_size, "%s", "Sign in to GOG first.");
        goto out;
    }
    if (!session.access[0] || session.expires - time(NULL) < 600) {
        char encoded[8400], query[8600];
        if (gog_encode(session.refresh, encoded, sizeof(encoded)) ||
            pc5_format(query, sizeof(query), "grant_type=refresh_token&refresh_token=%s", encoded))
            goto out;
        int r = token_request(query, error, error_size);
        memset(encoded, 0, sizeof(encoded));
        memset(query, 0, sizeof(query));
        if (r > 0) {
            session_forget();
            if (signed_out) *signed_out = 1;
            snprintf(error, error_size, "%s", "GOG ended the sign-in. Sign in to GOG again.");
            goto out;
        }
        if (r < 0) goto out;
        session_save();   /* GOG gives a new refresh token each time */
    }
    result = pc5_format(out, size, "Bearer %s", session.access);
out:
    pthread_mutex_unlock(&session_lock);
    return result;
}

/* After a 401: the token is asked for again next time. */
static void bearer_spoilt(void)
{
    pthread_mutex_lock(&session_lock);
    memset(session.access, 0, sizeof(session.access));
    pthread_mutex_unlock(&session_lock);
}

int gog_get(const char *url, int bearer, Pc5Buf *out, size_t max, int *status, int *signed_out, char *error, size_t size)
{
    char auth[4200];
    int so = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (bearer && pc5_gog_bearer(auth, sizeof(auth), &so, error, size)) {
            if (signed_out) *signed_out = so;
            return -1;
        }
        int r = gog_http.get(gog_http.context, url, bearer ? auth : NULL, out, max, status);
        memset(auth, 0, sizeof(auth));
        if (r) {
            snprintf(error, size, "%s", "GOG didn't answer. Check the console's internet connection.");
            return -1;
        }
        if (*status == 401 && bearer && !attempt) {
            bearer_spoilt();
            continue;
        }
        if (*status == 401 && bearer) {
            if (signed_out) *signed_out = 1;
            snprintf(error, size, "%s", "GOG ended the sign-in. Sign in to GOG again.");
            return -1;
        }
        return pc5_buf_terminate(out);
    }
    return -1;
}

/* ---- the library ------------------------------------------------------------------------- */

/* What GOG's games database says of a product, kept in products/<id>.txt: its kind (g a game
 * PC5 lists, h hidden: DLC, not for Windows, not in the library), title and cover. */
typedef struct Product {
    char kind;
    char title[PC5_NAME];
    char cover[PC5_PATH];
} Product;

static int product_path(uint64_t id, char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/gog/products/%llu.txt", gog_root, (unsigned long long)id);
}

static int product_load(uint64_t id, Product *p)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    memset(p, 0, sizeof(*p));
    if (product_path(id, path, sizeof(path)) || pc5_read_file(path, &buf, 16384) || pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return -1;
    }
    char *line = (char *)buf.data, *lines[3] = { 0 };
    for (int i = 0; i < 3 && line; i++) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        lines[i] = line;
        line = end;
    }
    int ok = lines[0] && lines[1] && lines[2] && (lines[0][0] == 'g' || lines[0][0] == 'h');
    if (ok) {
        p->kind = lines[0][0];
        pc5_copy(p->title, sizeof(p->title), lines[1]);
        pc5_copy(p->cover, sizeof(p->cover), lines[2]);
    }
    pc5_buf_free(&buf);
    return ok ? 0 : -1;
}

static void product_keep(uint64_t id, const Product *p)
{
    char path[PC5_PATH], text[PC5_NAME + PC5_PATH + 16];
    if (product_path(id, path, sizeof(path)) ||
        pc5_format(text, sizeof(text), "%c\n%s\n%s\n", p->kind, p->title, p->cover))
        return;
    gog_write_whole(path, text, strlen(text));
}

/* A localised text ({"en-US": ..., "*": ...}) or a plain one. */
static void localised(const Pc5Json *json, uint32_t token, char *out, size_t size)
{
    out[0] = 0;
    if (!token) return;
    if (json->tokens[token].type == PC5_JSON_STRING) {
        if (pc5_json_text(json, token, out, size)) out[0] = 0;
        return;
    }
    if (json->tokens[token].type != PC5_JSON_OBJECT) return;
    uint32_t t = pc5_json_get(json, token, "en-US");
    if (!t) t = pc5_json_get(json, token, "*");
    if (t && json->tokens[t].type == PC5_JSON_STRING && pc5_json_text(json, t, out, size)) out[0] = 0;
}

static void art_url(const Pc5Json *json, uint32_t game, const char *key, char *out, size_t size)
{
    char format[PC5_PATH];
    uint32_t art = game ? pc5_json_get(json, game, key) : 0;
    out[0] = 0;
    gog_json_str(json, art, "url_format", format, sizeof(format));
    if (strncmp(format, "https://images.gog.com/", 23)) return;
    char *f = strstr(format, "{formatter}"), *e = strstr(format, "{ext}");
    if (!f || !e || e < f) return;
    char head[PC5_PATH];
    snprintf(head, sizeof(head), "%.*s", (int)(f - format), format);
    pc5_format(out, size, "%s.jpg%s", head, e + 5);
}

/* GOG's games database on product id: 0 (p filled), 1 it has none, -1 no answer. */
static int product_fetch(uint64_t id, Product *p)
{
    char url[128], kind[16];
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0, result = -1;
    memset(p, 0, sizeof(*p));
    snprintf(url, sizeof(url), "https://gamesdb.gog.com/platforms/gog/external_releases/%llu", (unsigned long long)id);
    if (!gog_http.get || gog_http.get(gog_http.context, url, NULL, &buf, 2 << 20, &status)) goto out;
    if (status == 404) { result = 1; goto out; }
    if (status != 200 || pc5_buf_terminate(&buf) || pc5_json_parse(&json, (char *)buf.data, buf.len, 70000)) goto out;
    if (gog_json_id(&json, pc5_json_get(&json, 0, "external_id")) != id) { result = 1; goto out; }
    uint32_t game = pc5_json_get(&json, 0, "game");
    gog_json_str(&json, 0, "type", kind, sizeof(kind));
    int shown = (!strcmp(kind, "game") || !strcmp(kind, "mod")) && game &&
                gog_json_true(&json, pc5_json_get(&json, game, "visible_in_library"));
    int windows = 0;
    uint32_t systems = pc5_json_get(&json, 0, "supported_operating_systems");
    for (uint32_t i = 0; systems && json.tokens[systems].type == PC5_JSON_ARRAY; i++) {
        uint32_t s = pc5_json_item(&json, systems, i);
        char name[32];
        if (!s) break;
        if (json.tokens[s].type == PC5_JSON_STRING) pc5_json_text(&json, s, name, sizeof(name));
        else gog_json_str(&json, s, "slug", name, sizeof(name));
        if (!strcmp(name, "windows")) windows = 1;
    }
    localised(&json, pc5_json_get(&json, 0, "title"), p->title, sizeof(p->title));
    if (!p->title[0] && game) localised(&json, pc5_json_get(&json, game, "title"), p->title, sizeof(p->title));
    for (char *c = p->title; *c; c++)
        if ((unsigned char)*c < 0x20) *c = ' ';
    if (!p->title[0]) { result = 1; goto out; }
    art_url(&json, game, "vertical_cover", p->cover, sizeof(p->cover));
    if (!p->cover[0]) art_url(&json, game, "cover", p->cover, sizeof(p->cover));
    p->kind = shown && windows ? 'g' : 'h';
    result = 0;
out:
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

static int title_order(const void *a, const void *b)
{
    return pc5_casecmp(((const Pc5GogGame *)a)->title, ((const Pc5GogGame *)b)->title);
}

void pc5_gog_library_free(Pc5GogLibrary *library)
{
    pc5_free(library->games);
    pc5_free(library->owned);
    memset(library, 0, sizeof(*library));
}

static int library_from_owned(Pc5GogLibrary *library)
{
    library->games = pc5_alloc(sizeof(Pc5GogGame) * (size_t)(library->owned_count + 1));
    if (!library->games) return -1;
    for (int i = 0; i < library->owned_count; i++) {
        Product p;
        if (product_load(library->owned[i], &p) || p.kind != 'g') continue;
        Pc5GogGame *g = &library->games[library->count++];
        g->id = library->owned[i];
        pc5_copy(g->title, sizeof(g->title), p.title);
        pc5_copy(g->cover, sizeof(g->cover), p.cover);
    }
    qsort(library->games, (size_t)library->count, sizeof(Pc5GogGame), title_order);
    return 0;
}

int pc5_gog_library_cached(Pc5GogLibrary *library)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    memset(library, 0, sizeof(*library));
    if (pc5_format(path, sizeof(path), "%s/pc5/gog/owned.txt", gog_root) || pc5_read_file(path, &buf, 8 << 20) ||
        pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return 0;
    }
    int lines = 0;
    for (size_t i = 0; i < buf.len; i++) lines += buf.data[i] == '\n';
    library->owned = pc5_alloc(sizeof(uint64_t) * (size_t)(lines + 1));
    if (!library->owned) { pc5_buf_free(&buf); return -1; }
    for (char *line = (char *)buf.data; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        uint64_t id = gog_id(line);
        if (id) library->owned[library->owned_count++] = id;
        line = end;
    }
    pc5_buf_free(&buf);
    return library_from_owned(library);
}

int pc5_gog_library_load(Pc5GogLibrary *library, int fresh, void (*progress)(void *, int, int), void *context,
                         char *error, size_t size)
{
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0, signed_out = 0, result = -1;

    memset(library, 0, sizeof(*library));
    if (gog_get("https://embed.gog.com/user/data/games", 1, &buf, 8 << 20, &status, &signed_out, error, size)) goto out;
    if (status != 200 || pc5_json_parse(&json, (char *)buf.data, buf.len, 600000)) {
        snprintf(error, size, "GOG didn't list the games (%d). Try again later.", status);
        goto out;
    }
    uint32_t owned = pc5_json_get(&json, 0, "owned");
    if (!owned || json.tokens[owned].type != PC5_JSON_ARRAY) {
        snprintf(error, size, "%s", "GOG's list of games couldn't be read.");
        goto out;
    }
    uint32_t n = json.tokens[owned].children;
    library->owned = pc5_alloc(sizeof(uint64_t) * (size_t)(n + 1));
    if (!library->owned) goto out;
    Pc5Buf list = { 0 };
    for (uint32_t i = 0; i < n; i++) {
        uint32_t t = pc5_json_item(&json, owned, i);
        uint64_t id = t && json.tokens[t].type == PC5_JSON_NUMBER ? gog_json_id(&json, t) : 0;
        int seen = 0;
        for (int k = 0; id && k < library->owned_count && !seen; k++) seen = library->owned[k] == id;
        if (!id || seen) continue;
        library->owned[library->owned_count++] = id;
        pc5_buf_printf(&list, "%llu\n", (unsigned long long)id);
    }
    char path[PC5_PATH];
    if (!pc5_format(path, sizeof(path), "%s/pc5/gog/owned.txt", gog_root)) gog_write_whole(path, list.data, list.len);
    pc5_buf_free(&list);
    /* Each product's title and cover, one at a time; those known already kept. */
    int misses = 0;
    for (int i = 0; i < library->owned_count; i++) {
        Product p;
        if (progress) progress(context, i, library->owned_count);
        if (!fresh && !product_load(library->owned[i], &p)) continue;
        int r = product_fetch(library->owned[i], &p);
        if (r < 0) {
            if (++misses >= 3) {
                snprintf(error, size, "%s", "GOG's games database didn't answer. Try again later.");
                goto out;
            }
            continue;
        }
        misses = 0;
        if (r > 0) { memset(&p, 0, sizeof(p)); p.kind = 'h'; pc5_copy(p.title, sizeof(p.title), "?"); }
        product_keep(library->owned[i], &p);
    }
    if (progress) progress(context, library->owned_count, library->owned_count);
    result = library_from_owned(library);
out:
    if (result) pc5_gog_library_free(library);
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    return result;
}

int pc5_gog_owns(const Pc5GogLibrary *library, uint64_t id)
{
    for (int i = 0; i < library->owned_count; i++)
        if (library->owned[i] == id) return 1;
    return 0;
}

uint64_t pc5_gog_installed_product(const char *game_dir)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    uint64_t id = 0;
    if (pc5_format(path, sizeof(path), "%s/" GOG_META_DIR "/record.txt", game_dir) || pc5_read_file(path, &buf, 65536) ||
        pc5_buf_terminate(&buf)) {
        pc5_buf_free(&buf);
        return 0;
    }
    const char *p = strstr((char *)buf.data, "product\t");
    if (p) {
        char text[32];
        size_t n = strcspn(p + 8, "\n");
        snprintf(text, sizeof(text), "%.*s", (int)(n < 30 ? n : 30), p + 8);
        id = gog_id(text);
    }
    pc5_buf_free(&buf);
    return id;
}

void pc5_gog_mark_installed(Pc5GogLibrary *library, const char *root)
{
    char dir[PC5_PATH];
    DIR *d;
    struct dirent *e;
    if (pc5_format(dir, sizeof(dir), "%s/prefixes", root) || !(d = opendir(dir))) return;
    while ((e = readdir(d))) {
        char games[PC5_PATH];
        DIR *g;
        struct dirent *f;
        if (e->d_name[0] == '.' || pc5_format(games, sizeof(games), "%s/%s/drive_c/Games", dir, e->d_name) ||
            !(g = opendir(games)))
            continue;
        while ((f = readdir(g))) {
            char folder[PC5_PATH];
            if (f->d_name[0] == '.' || pc5_format(folder, sizeof(folder), "%s/%s", games, f->d_name)) continue;
            uint64_t id = pc5_gog_installed_product(folder);
            for (int i = 0; id && i < library->count; i++)
                if (library->games[i].id == id) {
                    library->games[i].installed = 1;
                    pc5_copy(library->games[i].installed_id, sizeof(library->games[i].installed_id), e->d_name);
                }
        }
        closedir(g);
    }
    closedir(d);
}
