/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: HTTPS GET (pc5_net.h), on mbedTLS 3.6 (Apache-2.0), configured by
 * pc5_mbedtls_config.h. */
#include "pc5_net.h"

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/platform.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { CONNECT_MS = 8000, IO_MS = 15000, REDIRECTS = 4, HEADER_MAX = 64 * 1024, PATH_MAX_URL = 4096 };

static Pc5NetOps ops;
static int have_ops, crypto_state;     /* crypto_state: 0 not tried, 1 ready, -1 failed */
static mbedtls_entropy_context entropy;
static mbedtls_ctr_drbg_context drbg;
static mbedtls_x509_crt roots;
/* GETs, requests and the WebSocket: one at a time. Downloads don't take it; they run side by
 * side, as the random generator and PSA's state lock themselves (MBEDTLS_THREADING_C). */
static pthread_mutex_t net_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t crypto_lock = PTHREAD_MUTEX_INITIALIZER;   /* the setting up, once */
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;      /* a line at a time */

#define USER_AGENT "PC5/" PC5_VERSION " (PS5 homebrew game launcher; +https://github.com/bornaradusin/PC5)"

static void note(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void note(const char *format, ...)
{
    char line[600];
    va_list args;
    if (!have_ops || !ops.log) return;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    pthread_mutex_lock(&log_lock);
    ops.log(line);
    pthread_mutex_unlock(&log_lock);
}

/* A name that found no address isn't asked again for a minute, and says so once: on a console
 * with no network the library's cover search asks four sites for each of 40 games, which was
 * 160 "no address" lines in a third of a second (#746, #805). The minute lets it come back
 * when the network does. */
enum { MISSED_NAMES = 8, MISSED_SECONDS = 60 };
static struct { char host[256]; time_t until; } missed[MISSED_NAMES];
/* One lookup at a time, as downloads run side by side and the console's resolver was only ever
 * asked that way; those waiting then see the miss an earlier one recorded. */
static pthread_mutex_t resolve_lock = PTHREAD_MUTEX_INITIALIZER;

static time_t seconds_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static int resolve_host(const char *host, uint32_t *address)
{
    int result = -1, slot = 0;
    pthread_mutex_lock(&resolve_lock);
    time_t now = seconds_now();
    for (int i = 0; i < MISSED_NAMES; i++)
        if (missed[i].until > now && !strcmp(missed[i].host, host)) goto out;
    if (!ops.resolve(host, address)) {
        result = 0;
        goto out;
    }
    note("PC5 net no address for %s (not asked again for %d s)", host, MISSED_SECONDS);
    for (int i = 0; i < MISSED_NAMES; i++) {
        if (!strcmp(missed[i].host, host)) { slot = i; break; }
        if (missed[i].until < missed[slot].until) slot = i;
    }
    snprintf(missed[slot].host, sizeof(missed[slot].host), "%s", host);
    missed[slot].until = now + MISSED_SECONDS;
out:
    pthread_mutex_unlock(&resolve_lock);
    return result;
}

void pc5_net_init(const Pc5NetOps *platform)
{
    ops = *platform;
    have_ops = 1;
}

/* ---- what mbedTLS asks of the platform (pc5_mbedtls_config.h) ---------------------------- */

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t length, size_t *written);
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t length, size_t *written)
{
    (void)data;
    *written = 0;
    if (!have_ops || !ops.random || ops.random(output, length)) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *written = length;
    return 0;
}

/* UTC calendar time, for certificate dates (Howard Hinnant's civil_from_days). */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm)
{
    long long t = (long long)*tt, days = t / 86400, rest = t % 86400;
    if (rest < 0) { rest += 86400; days--; }
    long long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    long long d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    memset(tm, 0, sizeof(*tm));
    tm->tm_year = (int)(y + (m <= 2) - 1900);
    tm->tm_mon = (int)m - 1;
    tm->tm_mday = (int)d;
    tm->tm_hour = (int)(rest / 3600);
    tm->tm_min = (int)(rest % 3600 / 60);
    tm->tm_sec = (int)(rest % 60);
    tm->tm_wday = (int)((days % 7 + 11) % 7);   /* 1970-01-01 was a Thursday */
    tm->tm_yday = (int)(doy >= 306 ? doy - 306 : doy + 59 + ((y % 4 == 0 && y % 100) || y % 400 == 0));
    return tm;
}

/* The random generator and the console's roots, once. */
/* mbedTLS's memory from PC5's allocator, where a big block gets pages of its
 * own instead of the title's heap. */
static void *tls_calloc(size_t count, size_t size)
{
    return count && size > SIZE_MAX / count ? NULL : pc5_alloc(count * size);
}

static int crypto_setup(void)
{
    if (crypto_state) return crypto_state > 0;
    crypto_state = -1;
    mbedtls_platform_set_calloc_free(tls_calloc, pc5_free);
    int status = (int)psa_crypto_init();
    if (status) { note("PC5 net psa_crypto_init=%d", status); return 0; }
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    if ((status = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"pc5", 3))) {
        note("PC5 net random seed=-%#x", (unsigned)-status);
        return 0;
    }
    mbedtls_x509_crt_init(&roots);
    /* Every file there is, each adding its roots to the others'. */
    int parsed = 0;
    for (const char *const *file = ops.ca_files; file && *file; file++) {
        Pc5Buf pem = { 0 };
        if (!pc5_read_file(*file, &pem, 4 * 1024 * 1024) && !pc5_buf_terminate(&pem)) {
            /* PEM wants its closing 0 counted. */
            status = mbedtls_x509_crt_parse(&roots, pem.data, pem.len + 1);
            int count = 0;
            for (const mbedtls_x509_crt *c = &roots; c && c->version; c = c->next) count++;
            note("PC5 net roots file=%s certificates=%d refused=%d", *file, count - parsed, status > 0 ? status : 0);
            parsed = count;
        } else {
            note("PC5 net roots file=%s unreadable", *file);
        }
        pc5_buf_free(&pem);
    }
    if (!parsed) return 0;
    crypto_state = 1;
    return 1;
}

static int crypto_ready(void)
{
    pthread_mutex_lock(&crypto_lock);
    int ready = crypto_setup();
    pthread_mutex_unlock(&crypto_lock);
    return ready;
}

/* Random bytes from mbedTLS's generator (seeded from the console's): 0, or -1. */
int pc5_net_random(void *data, size_t size)
{
    pthread_mutex_lock(&net_lock);
    int failed = !crypto_ready();
    for (size_t at = 0; !failed && at < size; at += 1024) {
        size_t n = size - at < 1024 ? size - at : 1024;
        failed = mbedtls_ctr_drbg_random(&drbg, (unsigned char *)data + at, n) != 0;
    }
    pthread_mutex_unlock(&net_lock);
    return failed ? -1 : 0;
}

/* ---- the socket under TLS -------------------------------------------------------------------- */

static int bio_send(void *context, const unsigned char *data, size_t size)
{
    int got = ops.send(*(int *)context, data, size, IO_MS);
    return got > 0 ? got : -0x004E;   /* MBEDTLS_ERR_NET_SEND_FAILED */
}

static int bio_recv(void *context, unsigned char *data, size_t size)
{
    int got = ops.recv(*(int *)context, data, size, IO_MS);
    return got >= 0 ? got : -0x004C;  /* MBEDTLS_ERR_NET_RECV_FAILED */
}

int pc5_url_split(const char *url, char *host, size_t host_size, uint16_t *port, char *path, size_t path_size)
{
    const char *at, *slash, *colon;
    size_t host_length;

    if (strncmp(url, "https://", 8)) return -1;
    at = url + 8;
    slash = strchr(at, '/');
    if (!slash) slash = at + strlen(at);
    colon = memchr(at, ':', (size_t)(slash - at));
    host_length = (size_t)((colon ? colon : slash) - at);
    if (!host_length || host_length >= host_size) return -1;
    memcpy(host, at, host_length);
    host[host_length] = 0;
    *port = 443;
    if (colon) {
        long value = strtol(colon + 1, NULL, 10);
        if (value <= 0 || value > 65535) return -1;
        *port = (uint16_t)value;
    }
    return pc5_format(path, path_size, "%s", *slash ? slash : "/");
}

/* A TLS connection to host:port, checked against the roots. */
typedef struct Tls {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    int sock;
} Tls;

static void tls_close(Tls *t)
{
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    if (t->sock >= 0) ops.close(t->sock);
    t->sock = -1;
}

/* Connects and shakes hands with host:port: 0, or -1 (closed again). bio_context, send_fn and
 * recv_fn: NULL for the socket's own. */
static int tls_open(Tls *t, const char *host, uint16_t port, void *bio_context,
                    int (*send_fn)(void *, const unsigned char *, size_t), int (*recv_fn)(void *, unsigned char *, size_t))
{
    uint32_t address = 0;
    int r;

    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    t->sock = -1;
    if (resolve_host(host, &address)) goto fail;
    if ((t->sock = ops.connect(address, port, CONNECT_MS)) < 0) {
        note("PC5 net can't connect to %s:%u", host, (unsigned)port);
        goto fail;
    }
    if (mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT))
        goto fail;
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&t->conf, &roots, NULL);
    mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &drbg);
    if (mbedtls_ssl_setup(&t->ssl, &t->conf) || mbedtls_ssl_set_hostname(&t->ssl, host)) goto fail;
    mbedtls_ssl_set_bio(&t->ssl, bio_context ? bio_context : &t->sock, send_fn ? send_fn : bio_send,
                        recv_fn ? recv_fn : bio_recv, NULL);
    while ((r = mbedtls_ssl_handshake(&t->ssl))) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            char why[120];
            uint32_t flags = mbedtls_ssl_get_verify_result(&t->ssl);
            mbedtls_strerror(r, why, sizeof(why));
            note("PC5 net handshake with %s failed: -%#x %s (verify %#x)", host, (unsigned)-r, why, (unsigned)flags);
            goto fail;
        }
    }
    return 0;
fail:
    tls_close(t);
    return -1;
}

static int tls_write_all(Tls *t, const void *data, size_t size)
{
    const unsigned char *p = data;
    for (size_t done = 0; done < size;) {
        int r = mbedtls_ssl_write(&t->ssl, p + done, size - done);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r <= 0) return -1;
        done += (size_t)r;
    }
    return 0;
}

/* Sends "GET path", with an Authorization header when authorization isn't NULL, and extra (whole
 * header lines, each ending in \r\n, checked by the caller) when it isn't NULL; keep: the
 * connection is asked to stay open after the answer. 0, or -1. */
static int send_get(Tls *t, const char *host, const char *path, const char *authorization, const char *extra, int keep)
{
    Pc5Buf request = { 0 };
    int failed = pc5_buf_printf(&request,
                                "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: */*\r\n%s%s%s%s"
                                "Accept-Encoding: identity\r\n%s\r\n", path, host,
                                authorization ? "Authorization: " : "", authorization ? authorization : "",
                                authorization ? "\r\n" : "", extra ? extra : "", keep ? "" : "Connection: close\r\n") ||
                 tls_write_all(t, request.data, request.len);
    if (request.data) memset(request.data, 0, request.len);   /* the key isn't left in memory */
    pc5_buf_free(&request);
    return failed ? -1 : 0;
}

/* ---- connections kept for the next download from the same host ------------------------------- */

enum { IDLE_MAX = 8, IDLE_SECONDS = 20 };
static struct { Tls *tls; char host[256]; uint16_t port; time_t since; } idle[IDLE_MAX];
static pthread_mutex_t idle_lock = PTHREAD_MUTEX_INITIALIZER;

static void connection_free(Tls *t)
{
    if (!t) return;
    tls_close(t);
    pc5_free(t);
}

static Tls *connection_open(const char *host, uint16_t port)
{
    Tls *t = pc5_alloc(sizeof(Tls));
    if (t && tls_open(t, host, port, NULL, NULL, NULL)) {
        pc5_free(t);
        t = NULL;
    }
    return t;
}

/* A kept connection to host:port that the server hasn't closed, or NULL; those kept too long
 * are closed. */
static Tls *idle_take(const char *host, uint16_t port)
{
    Tls *found = NULL;
    time_t now = seconds_now();
    pthread_mutex_lock(&idle_lock);
    for (int i = 0; i < IDLE_MAX; i++) {
        if (!idle[i].tls) continue;
        int mine = !found && idle[i].port == port && !strcmp(idle[i].host, host);
        if (now - idle[i].since >= IDLE_SECONDS || (mine && ops.readable && ops.readable(idle[i].tls->sock))) {
            connection_free(idle[i].tls);
            idle[i].tls = NULL;
        } else if (mine) {
            found = idle[i].tls;
            idle[i].tls = NULL;
        }
    }
    pthread_mutex_unlock(&idle_lock);
    return found;
}

/* Keeps t for later; the one kept longest makes room. */
static void idle_put(Tls *t, const char *host, uint16_t port)
{
    pthread_mutex_lock(&idle_lock);
    int slot = 0;
    for (int i = 0; i < IDLE_MAX; i++) {
        if (!idle[i].tls) { slot = i; break; }
        if (idle[i].since < idle[slot].since) slot = i;
    }
    connection_free(idle[slot].tls);
    idle[slot].tls = t;
    snprintf(idle[slot].host, sizeof(idle[slot].host), "%s", host);
    idle[slot].port = port;
    idle[slot].since = seconds_now();
    pthread_mutex_unlock(&idle_lock);
}

void pc5_net_close_idle(void)
{
    pthread_mutex_lock(&idle_lock);
    for (int i = 0; i < IDLE_MAX; i++) {
        connection_free(idle[i].tls);
        idle[i].tls = NULL;
    }
    pthread_mutex_unlock(&idle_lock);
}

/* Up to size bytes of the answer: how many, 0 at its end, -1 on an error. lenient: an
 * error once something came is its end too (some servers close without notifying). */
static int tls_read(Tls *t, uint8_t *data, size_t size, int lenient)
{
    for (;;) {
        int r = mbedtls_ssl_read(&t->ssl, data, size);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) return 0;
#ifdef MBEDTLS_ERR_SSL_CONN_EOF
        if (r == MBEDTLS_ERR_SSL_CONN_EOF) return 0;
#endif
        if (r < 0) return lenient ? 0 : -1;
        return r;
    }
}

/* One request: the raw answer (headers and body) into answer. */
static int exchange(const char *host, uint16_t port, const char *path, const char *authorization, Pc5Buf *answer,
                    size_t max)
{
    Tls t;
    int r;

    if (tls_open(&t, host, port, NULL, NULL, NULL)) return -1;
    if (send_get(&t, host, path, authorization, NULL, 0)) { tls_close(&t); return -1; }
    answer->len = 0;
    for (;;) {
        if (pc5_buf_reserve(answer, 32 * 1024)) { tls_close(&t); return -1; }
        r = tls_read(&t, answer->data + answer->len, 32 * 1024, answer->len > 0);
        if (r < 0) { tls_close(&t); return -1; }
        if (r == 0) break;
        answer->len += (size_t)r;
        if (answer->len > max + HEADER_MAX) { tls_close(&t); return -1; }
    }
    mbedtls_ssl_close_notify(&t.ssl);
    tls_close(&t);
    return 0;
}

static int header_value_once(const char *headers, const char *name, char *out, size_t size)
{
    size_t length = strlen(name);
    int found = 0;
    for (const char *line = strstr(headers, "\r\n"); line && line[2]; line = strstr(line + 2, "\r\n")) {
        const char *p = line + 2;
        size_t k = 0;
        while (k < length && p[k] && pc5_lower((unsigned char)p[k]) == pc5_lower((unsigned char)name[k])) k++;
        if (k == length && p[k] == ':') {
            if (found) {
                pc5_copy(out, size, "\x01");
                return 0;
            }
            p += k + 1;
            while (*p == ' ' || *p == '\t') p++;
            size_t n = 0;
            while (p[n] && p[n] != '\r' && n + 1 < size) { out[n] = p[n]; n++; }
            out[n] = 0;
            if (p[n] && p[n] != '\r') return -1;
            found = 1;
        }
    }
    return found ? 0 : -1;
}

static int header_value(const char *headers, const char *name, char *out, size_t size)
{
    size_t length = strlen(name);
    for (const char *line = strstr(headers, "\r\n"); line && line[2]; line = strstr(line + 2, "\r\n")) {
        const char *p = line + 2;
        size_t k = 0;
        while (k < length && p[k] && pc5_lower((unsigned char)p[k]) == pc5_lower((unsigned char)name[k])) k++;
        if (k == length && p[k] == ':') {
            p += k + 1;
            while (*p == ' ' || *p == '\t') p++;
            size_t n = 0;
            while (p[n] && p[n] != '\r' && n + 1 < size) { out[n] = p[n]; n++; }
            out[n] = 0;
            return p[n] && p[n] != '\r' ? -1 : 0;   /* longer than out: as if it weren't there */
        }
    }
    return -1;
}

/* The body of a raw answer, in place: chunks joined, or cut to its length. */
static int take_body(Pc5Buf *answer, size_t header_length, const char *headers)
{
    char value[64];
    uint8_t *body = answer->data + header_length;
    size_t length = answer->len - header_length;

    if (!header_value(headers, "Transfer-Encoding", value, sizeof(value)) && strstr(value, "chunked")) {
        size_t in = 0, out = 0;
        for (;;) {
            char *end;
            if (in >= length) return -1;
            unsigned long size = strtoul((char *)body + in, &end, 16);
            const char *eol = strstr((char *)body + in, "\r\n");
            if (!eol || end == (char *)body + in) return -1;
            in = (size_t)((const uint8_t *)eol - body) + 2;
            if (!size) break;
            if (size > length - in) return -1;
            memmove(answer->data + out, body + in, size);
            out += size;
            in += size + 2;
        }
        answer->len = out;
    } else {
        if (!header_value(headers, "Content-Length", value, sizeof(value))) {
            size_t declared = (size_t)strtoull(value, NULL, 10);
            if (declared > length) return -1;   /* cut short */
            length = declared;
        }
        memmove(answer->data, body, length);
        answer->len = length;
    }
    return pc5_buf_terminate(answer);
}

static int redirected(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

/* Where a redirect from https://host:port/path to location goes, into next: 0, or -1
 * when it doesn't fit. */
static int follow(const char *host, uint16_t port, char *path, const char *location, char *next, size_t size)
{
    if (!strncmp(location, "https://", 8)) return pc5_format(next, size, "%s", location);
    if (!strncmp(location, "http://", 7)) return pc5_format(next, size, "https://%s", location + 7);
    if (!strncmp(location, "//", 2)) return pc5_format(next, size, "https:%s", location);
    if (location[0] == '/') return pc5_format(next, size, "https://%s:%u%s", host, (unsigned)port, location);
    /* Beside the request's own path, its query left out. */
    char *query = strchr(path, '?'), *slash;
    if (query) *query = 0;
    if ((slash = strrchr(path, '/'))) slash[1] = 0;
    return pc5_format(next, size, "https://%s:%u%s%s", host, (unsigned)port, path, location);
}

static int get_locked(const char *url, const char *authorization, Pc5Buf *out, size_t max, int *status)
{
    char host[256], path[PATH_MAX_URL], next[PATH_MAX_URL + 300], location[PATH_MAX_URL];
    uint16_t port;

    out->len = 0;
    *status = 0;
    if (!have_ops || !crypto_ready()) return -1;
    if (pc5_format(next, sizeof(next), "%s", url)) return -1;
    for (int hop = 0; hop <= REDIRECTS; hop++) {
        if (pc5_url_split(next, host, sizeof(host), &port, path, sizeof(path))) {
            note("PC5 net not an https address: %.200s", next);
            return -1;
        }
        /* The key goes to the host asked only, not to one it redirects to. */
        if (exchange(host, port, path, hop ? NULL : authorization, out, max)) return -1;
        if (pc5_buf_terminate(out)) return -1;
        char *end = strstr((char *)out->data, "\r\n\r\n");
        if (!end || strncmp((char *)out->data, "HTTP/1.", 7) || out->len < 12) {
            note("PC5 net %s answered with no HTTP headers", host);
            return -1;
        }
        *end = 0;
        size_t header_length = (size_t)(end - (char *)out->data) + 4;
        *status = atoi((char *)out->data + 9);
        if (redirected(*status) && !header_value((char *)out->data, "Location", location, sizeof(location))) {
            if (follow(host, port, path, location, next, sizeof(next))) {
                note("PC5 net %s: a redirect too long to follow", host);
                return -1;
            }
            continue;
        }
        if (take_body(out, header_length, (char *)out->data)) {
            note("PC5 net %s: the answer was cut short", host);
            return -1;
        }
        if (out->len > max) return -1;
        return 0;
    }
    note("PC5 net too many redirects from %.200s", url);
    return -1;
}

int pc5_net_get(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    (void)context;
    pthread_mutex_lock(&net_lock);
    int result = get_locked(url, NULL, out, max, status);
    pthread_mutex_unlock(&net_lock);
    return result;
}

int pc5_net_get_authorized(void *context, const char *url, const char *authorization, Pc5Buf *out, size_t max,
                           int *status)
{
    (void)context;
    for (const char *p = authorization; *p; p++)
        if (*p < ' ' || *p > '~') return -1;   /* nothing that would end the header's line */
    pthread_mutex_lock(&net_lock);
    int result = get_locked(url, authorization, out, max, status);
    pthread_mutex_unlock(&net_lock);
    return result;
}

/* ---- a download, a piece at a time ----------------------------------------------------------- */

enum { STREAM_BUFFER = 64 * 1024 };

/* The answer as it arrives: buf[start, end) not used yet. */
typedef struct Stream {
    Tls *tls;
    uint8_t *buf;
    size_t start, end;
    int ended;
    uint64_t received;
} Stream;

static int stopped(const Pc5Sink *sink)
{
    return sink->stop && sink->stop(sink->context);
}

/* More of the answer after what is there: 1, 0 at its end, -1 on an error. */
static int stream_fill(Stream *s)
{
    if (s->ended) return 0;
    if (s->start == s->end) s->start = s->end = 0;
    if (s->end == STREAM_BUFFER) {
        if (!s->start) return -1;   /* a line longer than the buffer */
        memmove(s->buf, s->buf + s->start, s->end - s->start);
        s->end -= s->start;
        s->start = 0;
    }
    int r = tls_read(s->tls, s->buf + s->end, STREAM_BUFFER - s->end, 0);
    if (r < 0) return -1;
    if (r == 0) { s->ended = 1; return 0; }
    s->end += (size_t)r;
    s->received += (uint64_t)r;
    return 1;
}

/* The next line (its CRLF taken off) into out. */
static int stream_line(Stream *s, char *out, size_t size)
{
    for (;;) {
        for (size_t i = s->start; i + 1 < s->end; i++) {
            if (s->buf[i] != '\r' || s->buf[i + 1] != '\n') continue;
            size_t n = i - s->start;
            if (n >= size) return -1;
            memcpy(out, s->buf + s->start, n);
            out[n] = 0;
            s->start = i + 2;
            return 0;
        }
        if (s->end - s->start > 4096 || stream_fill(s) <= 0) return -1;
    }
}

/* count bytes of the body to sink (all of it, to the end, when count is UINT64_MAX). */
static int stream_body(Stream *s, uint64_t count, const Pc5Sink *sink)
{
    while (count) {
        if (stopped(sink)) return -1;
        if (s->start == s->end) {
            int r = stream_fill(s);
            if (r < 0) return -1;
            if (r == 0) return count == UINT64_MAX ? 0 : -1;   /* cut short */
        }
        size_t n = s->end - s->start;
        if ((uint64_t)n > count) n = (size_t)count;
        if (sink->write(sink->context, s->buf + s->start, n)) return -1;
        s->start += n;
        if (count != UINT64_MAX) count -= n;
    }
    return 0;
}

/* The headers read into s->buf, ended where the body begins (s->start): 0, or -1 when no
 * full headers came. */
static int stream_headers(Stream *s)
{
    for (;;) {
        s->buf[s->end] = 0;
        char *end = s->end ? strstr((char *)s->buf, "\r\n\r\n") : NULL;
        if (end) {
            *end = 0;
            s->start = (size_t)(end - (char *)s->buf) + 4;
            return 0;
        }
        if (s->end >= STREAM_BUFFER || stream_fill(s) <= 0) return -1;
    }
}

/* One request: its status, the Location of a redirect, and a 200's body to sink. It goes on a
 * kept connection when there is one, and the connection is kept again once the whole answer
 * was read. */
static int stream_exchange(const char *host, uint16_t port, const char *path, const char *authorization,
                           const char *extra, const Pc5Sink *sink, int *status, char *location, size_t location_size)
{
    Tls *t;
    Stream s = { NULL, NULL, 0, 0, 0, 0 };
    char value[64];
    int result = -1, keep = 0;

    location[0] = 0;
    if (!(s.buf = pc5_alloc(STREAM_BUFFER + 1))) return -1;
    t = idle_take(host, port);
    for (int reused = t != NULL;; reused = 0) {
        if (!t && !(t = connection_open(host, port))) goto out;
        s.tls = t;
        s.start = s.end = 0;
        s.ended = 0;
        if (!send_get(t, host, path, authorization, extra, 1) && !stream_headers(&s)) break;
        /* A kept connection the server has closed since fails before it answers: a new one. */
        if (!reused || s.received) {
            note("PC5 net %s answered with no HTTP headers", host);
            goto out;
        }
        connection_free(t);
        t = NULL;
    }
    char *headers = (char *)s.buf;
    if (strncmp(headers, "HTTP/1.", 7) || strlen(headers) < 12) {
        note("PC5 net %s answered with no HTTP headers", host);
        goto out;
    }
    *status = atoi(headers + 9);
    if (redirected(*status)) {
        if (header_value(headers, "Location", location, location_size)) location[0] = 0;
        result = 0;
        goto out;
    }
    /* 206: the part a Range header asked for (pc5_net_download_with). */
    if (*status != 200 && !(*status == 206 && extra)) { result = 0; goto out; }
    uint64_t length = UINT64_MAX;   /* to the connection's end */
    int chunked = !header_value(headers, "Transfer-Encoding", value, sizeof(value)) && strstr(value, "chunked");
    int framed = chunked;
    if (!chunked && !header_value(headers, "Content-Length", value, sizeof(value))) {
        length = strtoull(value, NULL, 10);
        framed = 1;
    }
    /* The connection can be used again when the server keeps it and the body says where it ends. */
    int stays = framed && headers[7] == '1' &&
                (header_value(headers, "Connection", value, sizeof(value)) || !strstr(value, "close"));
    /* The headers' text is overwritten by the body from here. */
    if (sink->begin && sink->begin(sink->context, !chunked && framed ? length : 0)) goto out;
    if (chunked) {
        char line[256];
        for (;;) {
            if (stream_line(&s, line, sizeof(line))) goto cut;
            char *end;
            uint64_t size = strtoull(line, &end, 16);
            if (end == line) goto cut;
            if (!size) break;
            if (stream_body(&s, size, sink) || stream_line(&s, line, sizeof(line)) || line[0]) goto cut;
        }
        /* The trailers, up to the empty line: not needed, but read before the next answer. */
        while (stays && !stream_line(&s, line, sizeof(line)))
            if (!line[0]) { keep = 1; break; }
    } else {
        if (stream_body(&s, length, sink)) goto cut;
        keep = stays;
    }
    /* Nothing more than the answer came. */
    keep = keep && s.start == s.end && !mbedtls_ssl_check_pending(&t->ssl);
    result = 0;
    if (!keep) mbedtls_ssl_close_notify(&t->ssl);
    goto out;
cut:
    if (!stopped(sink)) note("PC5 net %s: the download was cut short", host);
out:
    if (keep) idle_put(t, host, port);
    else connection_free(t);
    pc5_free(s.buf);
    return result;
}

/* Whole printable header lines, each ending in \r\n, nothing that would end the request early. */
static int headers_ok(const char *lines)
{
    if (!lines) return 1;
    size_t n = strlen(lines);
    if (n < 2 || lines[n - 2] != '\r' || lines[n - 1] != '\n') return 0;
    for (size_t i = 0; i < n; i++) {
        if (lines[i] == '\r') {
            if (lines[i + 1] != '\n' || i == 0 || lines[i - 1] == '\n') return 0;   /* no empty line */
            i++;
            continue;
        }
        if (lines[i] < ' ' || lines[i] > '~') return 0;
    }
    return 1;
}

static int download_url(const char *url, const char *authorization, const char *extra, const Pc5Sink *sink,
                        int *status);

int pc5_net_download(void *context, const char *url, const Pc5Sink *sink, int *status)
{
    (void)context;
    return download_url(url, NULL, NULL, sink, status);
}

int pc5_net_download_with(void *context, const char *url, const char *authorization, const char *headers,
                          const Pc5Sink *sink, int *status)
{
    (void)context;
    *status = 0;
    if (authorization)
        for (const char *p = authorization; *p; p++)
            if (*p < ' ' || *p > '~') return -1;   /* nothing that would end the header's line */
    if (!headers_ok(headers)) return -1;
    return download_url(url, authorization, headers, sink, status);
}

static int download_url(const char *url, const char *authorization, const char *extra, const Pc5Sink *sink,
                        int *status)
{
    char host[256], path[PATH_MAX_URL], next[PATH_MAX_URL + 300], location[PATH_MAX_URL];
    uint16_t port;
    int result = -1;

    *status = 0;
    if (!have_ops || !crypto_ready() || pc5_format(next, sizeof(next), "%s", url)) return -1;
    for (int hop = 0; hop <= REDIRECTS; hop++) {
        if (pc5_url_split(next, host, sizeof(host), &port, path, sizeof(path))) {
            note("PC5 net not an https address: %.200s", next);
            goto out;
        }
        /* The key and the extra headers go to the host asked only, not to one it redirects to:
         * a CDN's signed address needs neither. */
        if (stream_exchange(host, port, path, hop ? NULL : authorization, hop ? NULL : extra, sink, status, location,
                            sizeof(location)))
            goto out;
        if (redirected(*status) && location[0]) {
            if (follow(host, port, path, location, next, sizeof(next))) {
                note("PC5 net %s: a redirect too long to follow", host);
                goto out;
            }
            continue;
        }
        result = 0;
        goto out;
    }
    note("PC5 net too many redirects from %.200s", url);
out:
    return result;
}

/* ---- any request, and an answer's header (pc5_net_request) ------------------------------- */

static int request_locked(const char *method, const char *url, const char *authorization, const char *content_type,
                          const void *body, size_t body_size, Pc5Buf *out, size_t max, int *status,
                          const char *header_name, char *header_out, size_t header_size)
{
    char host[256], path[PATH_MAX_URL];
    Pc5Buf head = { 0 };
    uint16_t port;
    Tls t;

    out->len = 0;
    *status = 0;
    if (header_out && header_size) header_out[0] = 0;
    if (!have_ops || !crypto_ready()) return -1;
    if (pc5_url_split(url, host, sizeof(host), &port, path, sizeof(path))) {
        note("PC5 net not an https address: %.200s", url);
        return -1;
    }
    if (pc5_buf_printf(&head,
                       "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: */*\r\n"
                       "Accept-Encoding: identity\r\nConnection: close\r\n%s%s%s%s%s%s",
                       method, path, host, authorization ? "Authorization: " : "", authorization ? authorization : "",
                       authorization ? "\r\n" : "", content_type ? "Content-Type: " : "", content_type ? content_type : "",
                       content_type ? "\r\n" : "")) {
        if (head.data) memset(head.data, 0, head.len);
        pc5_buf_free(&head);
        return -1;
    }
    if (body || !strcmp(method, "POST")) {
        if (pc5_buf_printf(&head, "Content-Length: %llu\r\n", (unsigned long long)body_size)) {
            if (head.data) memset(head.data, 0, head.len);
            pc5_buf_free(&head);
            return -1;
        }
    }
    if (pc5_buf_puts(&head, "\r\n")) {
        if (head.data) memset(head.data, 0, head.len);
        pc5_buf_free(&head);
        return -1;
    }
    if (tls_open(&t, host, port, NULL, NULL, NULL)) {
        if (head.data) memset(head.data, 0, head.len);
        pc5_buf_free(&head);
        return -1;
    }
    int failed = tls_write_all(&t, head.data, head.len) || (body_size && tls_write_all(&t, body, body_size));
    if (head.data) memset(head.data, 0, head.len);
    pc5_buf_free(&head);
    if (failed) { tls_close(&t); return -1; }
    for (;;) {
        if (pc5_buf_reserve(out, 32 * 1024)) { tls_close(&t); return -1; }
        int r = tls_read(&t, out->data + out->len, 32 * 1024, out->len > 0);
        if (r < 0) { tls_close(&t); return -1; }
        if (r == 0) break;
        out->len += (size_t)r;
        if (out->len > max + HEADER_MAX) { tls_close(&t); return -1; }
    }
    mbedtls_ssl_close_notify(&t.ssl);
    tls_close(&t);
    if (pc5_buf_terminate(out)) return -1;
    char *end = strstr((char *)out->data, "\r\n\r\n");
    if (!end || strncmp((char *)out->data, "HTTP/1.", 7) || out->len < 12) {
        note("PC5 net %s answered with no HTTP headers", host);
        return -1;
    }
    *end = 0;
    *status = atoi((char *)out->data + 9);
    if (header_name && header_out && header_size) {
        /* the header once; twice is as good as malformed: header_out "\x01" */
        char first[256];
        if (!header_value_once((char *)out->data, header_name, first, sizeof(first)))
            pc5_copy(header_out, header_size, first);
    }
    if (take_body(out, (size_t)(end - (char *)out->data) + 4, (char *)out->data)) {
        note("PC5 net %s: the answer was cut short", host);
        return -1;
    }
    return out->len > max ? -1 : 0;
}

int pc5_net_request(void *context, const char *method, const char *url, const char *content_type, const void *body,
                    size_t body_size, Pc5Buf *out, size_t max, int *status, const char *header_name, char *header_out,
                    size_t header_size)
{
    (void)context;
    if (!method || (strcmp(method, "GET") && strcmp(method, "POST"))) return -1;
    if (content_type)
        for (const char *p = content_type; *p; p++)
            if (*p < ' ' || *p > '~') return -1;
    pthread_mutex_lock(&net_lock);
    int result = request_locked(method, url, NULL, content_type, body, body_size, out, max, status, header_name,
                                header_out, header_size);
    pthread_mutex_unlock(&net_lock);
    return result;
}

int pc5_net_post_authorized(void *context, const char *url, const char *authorization, const char *content_type,
                            const void *body, size_t body_size, Pc5Buf *out, size_t max, int *status)
{
    (void)context;
    if (authorization)
        for (const char *p = authorization; *p; p++)
            if (*p < ' ' || *p > '~') return -1;
    if (content_type)
        for (const char *p = content_type; *p; p++)
            if (*p < ' ' || *p > '~') return -1;
    pthread_mutex_lock(&net_lock);
    int result = request_locked("POST", url, authorization, content_type, body, body_size, out, max, status, NULL,
                                NULL, 0);
    pthread_mutex_unlock(&net_lock);
    return result;
}

/* ---- WebSocket (RFC 6455), a client over TLS (pc5_ws_*) ---------------------------------- */

struct Pc5Ws {
    Tls t;
    int opened;              /* the TLS connection is open */
    int timeout_ms;
    uint8_t *in;              /* bytes read but not used yet */
    size_t in_have;
    int closed;
};

static int ws_bio_send(void *context, const unsigned char *data, size_t size)
{
    Pc5Ws *ws = context;
    int got = ops.send(ws->t.sock, data, size, IO_MS);
    return got > 0 ? got : -0x004E;
}

/* A wait that runs out is no error: mbedTLS is told to read again later. */
static int ws_bio_recv(void *context, unsigned char *data, size_t size)
{
    Pc5Ws *ws = context;
    int got = ops.recv(ws->t.sock, data, size, ws->timeout_ms);
    if (got > 0) return got;
    if (got == 0) return 0;
    return MBEDTLS_ERR_SSL_WANT_READ;
}

static const char base64_digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void base64_of(const uint8_t *in, size_t n, char *out)
{
    size_t at = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[at++] = base64_digits[v >> 18 & 63];
        out[at++] = base64_digits[v >> 12 & 63];
        out[at++] = i + 1 < n ? base64_digits[v >> 6 & 63] : '=';
        out[at++] = i + 2 < n ? base64_digits[v & 63] : '=';
    }
    out[at] = 0;
}

/* SHA-1 (for the handshake's accept key). */
static void ws_sha1(const uint8_t *data, size_t size, uint8_t digest[20])
{
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    uint8_t block[64];
    uint64_t bits = (uint64_t)size * 8;
    size_t total = ((size + 8) / 64 + 1) * 64;
    for (size_t off = 0; off < total; off += 64) {
        for (size_t i = 0; i < 64; i++) {
            size_t at = off + i;
            block[i] = at < size ? data[at] : at == size ? 0x80 : 0;
        }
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

Pc5Ws *pc5_ws_open(const char *url, char *error, size_t size)
{
    char host[256], path[1024], request[2048], key[32], expect[64], accept[96];
    uint8_t nonce[16], digest[20];
    uint16_t port = 443;
    Pc5Ws *ws;

    error[0] = 0;
    if (strncmp(url, "wss://", 6)) {
        snprintf(error, size, "%s", "not a wss:// address");
        return NULL;
    }
    char https[1100];
    if (pc5_format(https, sizeof(https), "https://%s", url + 6) || pc5_url_split(https, host, sizeof(host), &port, path, sizeof(path))) {
        snprintf(error, size, "%s", "a WebSocket address that can't be read");
        return NULL;
    }
    if (!(ws = pc5_alloc(sizeof(Pc5Ws)))) {
        snprintf(error, size, "%s", "out of memory");
        return NULL;
    }
    ws->timeout_ms = IO_MS;
    pthread_mutex_lock(&net_lock);
    int ok = have_ops && crypto_ready() && !ops.random(nonce, sizeof(nonce));
    if (ok) {
        base64_of(nonce, sizeof(nonce), key);
        char joined[96];
        snprintf(joined, sizeof(joined), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
        ws_sha1((const uint8_t *)joined, strlen(joined), digest);
        base64_of(digest, sizeof(digest), expect);
        ok = !tls_open(&ws->t, host, port, ws, ws_bio_send, ws_bio_recv);
        ws->opened = ok;
    }
    if (ok) {
        snprintf(request, sizeof(request),
                 "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: " USER_AGENT "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                 path, host, (unsigned)port, key);
        ok = !tls_write_all(&ws->t, request, strlen(request));
    }
    /* the answer's head, a byte at a time up to its empty line: the frames that follow stay */
    Pc5Buf head = { 0 };
    while (ok) {
        uint8_t c;
        int r = mbedtls_ssl_read(&ws->t.ssl, &c, 1);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r <= 0 || pc5_buf_put(&head, &c, 1) || head.len > 16384) { ok = 0; break; }
        if (head.len >= 4 && !memcmp(head.data + head.len - 4, "\r\n\r\n", 4)) break;
    }
    if (ok && (pc5_buf_terminate(&head) || strncmp((char *)head.data, "HTTP/1.1 101", 12) ||
               header_value((char *)head.data, "Sec-WebSocket-Accept", accept, sizeof(accept)) || strcmp(accept, expect)))
        ok = 0;
    pc5_buf_free(&head);
    pthread_mutex_unlock(&net_lock);
    if (!ok) {
        snprintf(error, size, "the WebSocket to %s didn't open", host);
        if (ws->opened) tls_close(&ws->t);
        pc5_free(ws);
        return NULL;
    }
    return ws;
}

static int ws_frame(Pc5Ws *ws, int opcode, const void *data, size_t size)
{
    uint8_t head[14], mask[4];
    size_t n = 0;
    if (ops.random(mask, sizeof(mask))) return -1;
    head[n++] = (uint8_t)(0x80 | opcode);
    if (size < 126) head[n++] = (uint8_t)(0x80 | size);
    else if (size < 65536) {
        head[n++] = 0x80 | 126;
        head[n++] = (uint8_t)(size >> 8);
        head[n++] = (uint8_t)size;
    } else {
        head[n++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) head[n++] = (uint8_t)((uint64_t)size >> (8 * i));
    }
    memcpy(head + n, mask, 4);
    n += 4;
    uint8_t *frame = pc5_alloc(n + size + 1);
    if (!frame) return -1;
    memcpy(frame, head, n);
    const uint8_t *p = data;
    for (size_t i = 0; i < size; i++) frame[n + i] = p[i] ^ mask[i & 3];
    int r = tls_write_all(&ws->t, frame, n + size);
    pc5_free(frame);
    return r;
}

int pc5_ws_send(Pc5Ws *ws, const void *data, size_t size)
{
    if (!ws || ws->closed) return -1;
    pthread_mutex_lock(&net_lock);
    int r = ws_frame(ws, 0x2, data, size);
    pthread_mutex_unlock(&net_lock);
    if (r) ws->closed = 1;
    return r;
}

/* Bytes into ws->in until it has need: 1 has them, 0 the wait ran out, -1 closed. */
static int ws_fill(Pc5Ws *ws, size_t need, int timeout_ms)
{
    while (ws->in_have < need) {
        uint8_t *grown = pc5_realloc(ws->in, need + 4096);
        if (!grown) return -1;
        ws->in = grown;
        ws->timeout_ms = timeout_ms;
        int r = mbedtls_ssl_read(&ws->t.ssl, ws->in + ws->in_have, need + 4096 - ws->in_have);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) return 0;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
        if (r <= 0) return -1;
        ws->in_have += (size_t)r;
    }
    return 1;
}

int pc5_ws_recv(Pc5Ws *ws, Pc5Buf *out, size_t max, int timeout_ms)
{
    if (!ws || ws->closed) return -1;
    out->len = 0;
    pthread_mutex_lock(&net_lock);
    int result = -1;
    for (;;) {
        int r = ws_fill(ws, 2, timeout_ms);
        if (r <= 0) { result = r; goto out; }
        int fin = ws->in[0] & 0x80, opcode = ws->in[0] & 0x0f, masked = ws->in[1] & 0x80;
        uint64_t length = ws->in[1] & 0x7f;
        size_t head = 2;
        if (length == 126) head = 4;
        else if (length == 127) head = 10;
        if (masked) head += 4;
        if ((r = ws_fill(ws, head, IO_MS)) <= 0) { result = -1; goto out; }
        if (length == 126) length = (uint64_t)ws->in[2] << 8 | ws->in[3];
        else if (length == 127) {
            length = 0;
            for (int i = 0; i < 8; i++) length = length << 8 | ws->in[2 + i];
        }
        if (length > max) goto out;
        if ((r = ws_fill(ws, head + (size_t)length, IO_MS)) <= 0) { result = -1; goto out; }
        uint8_t *payload = ws->in + head;
        if (masked)
            for (size_t i = 0; i < (size_t)length; i++) payload[i] ^= ws->in[head - 4 + (i & 3)];
        if (opcode == 0x9) {
            ws_frame(ws, 0xA, payload, (size_t)length);   /* ping: pong */
        } else if (opcode == 0x8) {
            goto out;                                      /* the server closed it */
        } else if (opcode == 0x1) {
            goto out;                                      /* text: not Steam's */
        } else if (opcode == 0x2 || opcode == 0x0) {
            if (out->len + length > max || pc5_buf_put(out, payload, (size_t)length)) goto out;
        }
        memmove(ws->in, ws->in + head + (size_t)length, ws->in_have - head - (size_t)length);
        ws->in_have -= head + (size_t)length;
        if ((opcode == 0x2 || opcode == 0x0) && fin) { result = 1; goto out; }
    }
out:
    pthread_mutex_unlock(&net_lock);
    if (result < 0) ws->closed = 1;
    return result;
}

void pc5_ws_close(Pc5Ws *ws)
{
    if (!ws) return;
    pthread_mutex_lock(&net_lock);
    if (!ws->closed) ws_frame(ws, 0x8, "\x03\xe8", 2);
    mbedtls_ssl_close_notify(&ws->t.ssl);
    tls_close(&ws->t);
    pthread_mutex_unlock(&net_lock);
    pc5_free(ws->in);
    pc5_free(ws);
}
