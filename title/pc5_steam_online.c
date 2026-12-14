/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: native Steam Online session bridge (pc5_steam_online.h).
 * Maintains a logged-in Steam CM WebSocket session on a background thread, announces
 * ClientGamesPlayed(appid), fetches AppOwnershipTicket + GC tokens, constructs and activates
 * real Valve Auth Session Tickets via ClientAuthList, and serves them over 127.0.0.1 to
 * PC5's steam_api64.dll proxy; the encrypted app tickets some games sign in with instead
 * (ClientRequestEncryptedAppTicket) the same way. */
#include "pc5_steam_online.h"
#include "pc5_steam_base.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef PW_PC5
int sceNetSocket(const char *name, int domain, int type, int protocol);
int sceNetBind(int socket, const struct sockaddr *address, socklen_t length);
int sceNetListen(int socket, int backlog);
int sceNetAccept(int socket, struct sockaddr *address, socklen_t *length);
int sceNetGetsockname(int socket, struct sockaddr *address, socklen_t *length);
int sceNetSetsockopt(int socket, int level, int option, const void *value, socklen_t length);
int sceNetSend(int socket, const void *buf, size_t len, int flags);
int sceNetRecv(int socket, void *buf, size_t len, int flags);
int ps5log_ps5_close(int socket_id);
int ps5log_ps5_poll(struct pollfd *descriptors, unsigned long count, int timeout_milliseconds);
#define SO_SOCKET() sceNetSocket("pc5-steam-online", AF_INET, SOCK_STREAM, 0)
#define SO_BIND(fd, a, l) sceNetBind((fd), (a), (l))
#define SO_LISTEN(fd, b) sceNetListen((fd), (b))
#define SO_ACCEPT(fd, a, l) sceNetAccept((fd), (a), (l))
#define SO_GETSOCKNAME(fd, a, l) sceNetGetsockname((fd), (a), (l))
#define SO_SETSOCKOPT(fd, lv, opt, v, l) sceNetSetsockopt((fd), (lv), (opt), (v), (l))
#define SO_SEND(fd, b, l) sceNetSend((fd), (b), (l), 0)
#define SO_RECV(fd, b, l) sceNetRecv((fd), (b), (l), 0)
#define SO_POLL(p, n, ms) ps5log_ps5_poll((p), (n), (ms))
#define SO_CLOSE(fd) ps5log_ps5_close((fd))
#else
#define SO_SOCKET() socket(AF_INET, SOCK_STREAM, 0)
#define SO_BIND(fd, a, l) bind((fd), (a), (l))
#define SO_LISTEN(fd, b) listen((fd), (b))
#define SO_ACCEPT(fd, a, l) accept((fd), (a), (l))
#define SO_GETSOCKNAME(fd, a, l) getsockname((fd), (a), (l))
#define SO_SETSOCKOPT(fd, lv, opt, v, l) setsockopt((fd), (lv), (opt), (v), (l))
#define SO_SEND(fd, b, l) send((fd), (b), (l), 0)
#define SO_RECV(fd, b, l) recv((fd), (b), (l), 0)
#define SO_POLL(p, n, ms) poll((p), (n), (ms))
#define SO_CLOSE(fd) close((fd))
#endif

enum {
    MAX_ACTIVE_TICKETS = 16,
    MAX_AUTH_PREFIX = 64,
    MAX_OWNERSHIP_TICKET = 4096,
    MAX_SESSION_TICKET = 4200,
    MAX_APP_DATA = 512,         /* a game's own bytes inside an encrypted app ticket */
    MAX_APP_TICKET = 2048,
    APP_TICKET_KEEP_MS = 60000, /* Steam gives one a minute for an app */
};

typedef struct ActiveTicket {
    uint32_t handle;
    uint32_t appid;
    uint32_t crc;
    uint8_t prefix[MAX_AUTH_PREFIX];
    size_t prefix_len;
} ActiveTicket;

typedef struct OnlineAuth {
    uint32_t h_steam_pipe;
    uint32_t conn_count;
    uint32_t next_handle;
    uint32_t auth_seq_me;
    uint32_t auth_seq_them;
    ActiveTicket active[MAX_ACTIVE_TICKETS];
    int active_count;
    /* Cached ownership ticket for the current appid */
    uint32_t cached_appid;
    uint8_t cached_ownership[MAX_OWNERSHIP_TICKET];
    size_t cached_ownership_len;
    /* The last encrypted app ticket, and what it was asked for with */
    uint32_t app_ticket_appid;
    uint8_t app_data[MAX_APP_DATA];
    size_t app_data_len;
    uint8_t app_ticket[MAX_APP_TICKET];
    size_t app_ticket_len;
    uint64_t app_ticket_ms;
} OnlineAuth;

struct Pc5SteamOnline {
    pthread_t thread;
    int started;
    volatile int stop;
    int listen_fd;
    uint16_t port;
    uint32_t appid;
    char token[33];
    uint64_t steamid;
    char account[PC5_NAME];
    Cm *cm;
    OnlineAuth auth;
};

static uint64_t mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

/* ---- Steam CM protocol helpers ---- */

static int send_games_played(Cm *cm, uint32_t appid)
{
    Pc5Buf body = { 0 }, gp = { 0 };
    int failed = 0;
    if (appid != 0) {
        failed = pb_fixed64(&gp, 2, (uint64_t)appid) ||
                 pb_bytes(&body, 1, gp.data, gp.len) ||
                 pb_varint(&body, 2, 16); /* k_EOSTypeWin10 */
    } else {
        failed = pb_varint(&body, 2, 16);
    }
    if (!failed) failed = cm_send_msg(cm, EMSG_CLIENT_GAMES_PLAYED, &body);
    pc5_buf_free(&gp);
    pc5_buf_free(&body);
    return failed ? -1 : 0;
}

typedef struct OwnershipReply {
    uint32_t eresult;
    uint32_t app_id;
    uint8_t *out;
    size_t max_out;
    size_t len;
} OwnershipReply;

static int on_ownership_reply(void *ctx, const uint8_t *body, size_t size)
{
    OwnershipReply *rep = (OwnershipReply *)ctx;
    PbReader r;
    PbField f;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) rep->eresult = (uint32_t)f.value;
        else if (f.field == 2 && f.wire == 0) rep->app_id = (uint32_t)f.value;
        else if (f.field == 3 && f.wire == 2 && f.size <= rep->max_out) {
            memcpy(rep->out, f.data, f.size);
            rep->len = f.size;
        }
    }
    return 1;
}

static int fetch_ownership_ticket(Cm *cm, OnlineAuth *auth, uint32_t appid,
                                  const uint8_t **out_ptr, size_t *out_len,
                                  char *error, size_t err_size)
{
    if (auth->cached_appid == appid && auth->cached_ownership_len > 0) {
        *out_ptr = auth->cached_ownership;
        *out_len = auth->cached_ownership_len;
        return 0;
    }
    Pc5Buf req = { 0 };
    if (pb_varint(&req, 1, appid)) {
        pc5_buf_free(&req);
        snprintf(error, err_size, "Out of memory encoding ownership ticket request.");
        return -1;
    }
    OwnershipReply rep = {
        .eresult = 2,
        .app_id = 0,
        .out = auth->cached_ownership,
        .max_out = sizeof(auth->cached_ownership),
        .len = 0,
    };
    int hdr_eresult = 1;
    int r = cm_job(cm, EMSG_CLIENT_GET_APP_OWNERSHIP_TICKET, NULL, &req,
                   on_ownership_reply, &rep, &hdr_eresult, 10000);
    pc5_buf_free(&req);
    if (r != 0) {
        snprintf(error, err_size, "Timed out waiting for AppOwnershipTicket (appid %u).", appid);
        return -1;
    }
    if (hdr_eresult != 1 || rep.eresult != 1 || rep.len == 0) {
        snprintf(error, err_size, "AppOwnershipTicket rejected (hdr=%d, eresult=%u, len=%zu).",
                 hdr_eresult, rep.eresult, rep.len);
        return -1;
    }
    auth->cached_appid = appid;
    auth->cached_ownership_len = rep.len;
    *out_ptr = auth->cached_ownership;
    *out_len = auth->cached_ownership_len;
    return 0;
}

typedef struct AuthListAck {
    uint32_t message_sequence;
    int acked_count;
} AuthListAck;

static int on_auth_list_ack(void *ctx, const uint8_t *body, size_t size)
{
    AuthListAck *ack = (AuthListAck *)ctx;
    PbReader r;
    PbField f;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) ack->acked_count++;
        else if (f.field == 3 && f.wire == 0) ack->message_sequence = (uint32_t)f.value;
    }
    return 1;
}

static int send_auth_list(Cm *cm, OnlineAuth *auth, uint32_t force_appid, char *error, size_t err_size)
{
    Pc5Buf req = { 0 };
    uint32_t prev_seq = auth->auth_seq_me;
    uint32_t new_seq = ++auth->auth_seq_me;
    int failed = pb_varint(&req, 1, (uint64_t)cm_gc_token_count(cm)) ||
                 pb_varint(&req, 2, prev_seq) ||
                 pb_varint(&req, 3, auth->auth_seq_them);

    uint32_t appids[MAX_ACTIVE_TICKETS + 1];
    int appid_count = 0;

    for (int i = 0; i < auth->active_count && !failed; i++) {
        const ActiveTicket *t = &auth->active[i];
        Pc5Buf tbuf = { 0 };
        failed = pb_varint(&tbuf, 1, 0) ||                  /* estate = 0 (our ticket) */
                 pb_fixed64(&tbuf, 3, 0) ||                 /* steamid = 0 (our ticket) */
                 pb_fixed64(&tbuf, 4, (uint64_t)t->appid) ||/* gameid */
                 pb_varint(&tbuf, 5, auth->h_steam_pipe) || /* h_steam_pipe */
                 pb_varint(&tbuf, 6, t->crc) ||             /* ticket_crc */
                 pb_bytes(&tbuf, 7, t->prefix, t->prefix_len) ||
                 pb_bytes(&req, 4, tbuf.data, tbuf.len);
        pc5_buf_free(&tbuf);

        int seen = 0;
        for (int j = 0; j < appid_count; j++)
            if (appids[j] == t->appid) seen = 1;
        if (!seen && appid_count < MAX_ACTIVE_TICKETS) appids[appid_count++] = t->appid;
    }

    if (force_appid != 0) {
        int seen = 0;
        for (int j = 0; j < appid_count; j++)
            if (appids[j] == force_appid) seen = 1;
        if (!seen) appids[appid_count++] = force_appid;
    }

    for (int i = 0; i < appid_count && !failed; i++)
        failed = pb_varint(&req, 5, appids[i]);
    if (!failed) failed = pb_varint(&req, 6, new_seq);

    if (failed) {
        pc5_buf_free(&req);
        snprintf(error, err_size, "Out of memory encoding ClientAuthList.");
        return -1;
    }

    AuthListAck ack = { 0 };
    int hdr_eresult = 1;
    int r = cm_job(cm, EMSG_CLIENT_AUTH_LIST, NULL, &req, on_auth_list_ack, &ack, &hdr_eresult, 10000);
    pc5_buf_free(&req);
    if (r != 0 || hdr_eresult != 1) {
        snprintf(error, err_size, "ClientAuthList failed (r=%d, eresult=%d).", r, hdr_eresult);
        return -1;
    }
    if (ack.message_sequence) auth->auth_seq_them = ack.message_sequence;
    steam_say("PC5 Steam Online: ClientAuthList acked (seq=%u, tickets=%d)", ack.message_sequence, ack.acked_count);
    return 0;
}

static int create_session_ticket(Cm *cm, OnlineAuth *auth, uint32_t appid,
                                 uint8_t *out, size_t max_out, size_t *out_len,
                                 uint32_t *out_handle, char *error, size_t err_size)
{
    /* Wait up to 5 seconds for Steam CM to push GC tokens if none are queued yet. */
    uint64_t wait_until = mono_ms() + 5000;
    while (cm_gc_token_count(cm) == 0 && mono_ms() < wait_until) {
        if (cm_pump(cm, 100) < 0) {
            snprintf(error, err_size, "Steam CM disconnected while waiting for GC tokens.");
            return -1;
        }
    }
    if (cm_gc_token_count(cm) == 0) {
        snprintf(error, err_size, "No GC tokens received from Steam CM.");
        return -1;
    }

    const uint8_t *ownership = NULL;
    size_t ownership_len = 0;
    if (fetch_ownership_ticket(cm, auth, appid, &ownership, &ownership_len, error, err_size) != 0)
        return -1;

    uint8_t gc_token[32];
    size_t gc_len = 0;
    if (cm_take_gc_token(cm, gc_token, sizeof(gc_token), &gc_len) != 0) {
        snprintf(error, err_size, "Failed to pop GC token.");
        return -1;
    }

    size_t prefix_len = 4 + gc_len + 4 + 24;
    size_t total_len = prefix_len + 4 + ownership_len;
    if (prefix_len > MAX_AUTH_PREFIX || total_len > max_out) {
        snprintf(error, err_size, "Auth session ticket too large (%zu bytes).", total_len);
        return -1;
    }

    uint64_t now = mono_ms();
    uint64_t base = cm_connect_ms(cm);
    uint32_t elapsed = (now >= base) ? (uint32_t)(now - base) : 1;
    uint32_t conn = ++auth->conn_count;

    uint8_t *p = out;
    put_le32(p, (uint32_t)gc_len); p += 4;
    memcpy(p, gc_token, gc_len); p += gc_len;
    put_le32(p, 24); p += 4;
    put_le32(p, 1); p += 4;
    put_le32(p, 2); p += 4;
    put_le32(p, cm_public_ip(cm)); p += 4;
    put_le32(p, 0); p += 4;
    put_le32(p, elapsed); p += 4;
    put_le32(p, conn); p += 4;
    put_le32(p, (uint32_t)ownership_len); p += 4;
    memcpy(p, ownership, ownership_len);

    uint32_t crc = pc5_crc32(out, prefix_len);
    uint32_t handle = ++auth->next_handle;
    if (handle == 0) handle = ++auth->next_handle;

    if (auth->active_count >= MAX_ACTIVE_TICKETS) {
        memmove(&auth->active[0], &auth->active[1], (MAX_ACTIVE_TICKETS - 1) * sizeof(ActiveTicket));
        auth->active_count = MAX_ACTIVE_TICKETS - 1;
    }
    ActiveTicket *slot = &auth->active[auth->active_count++];
    slot->handle = handle;
    slot->appid = appid;
    slot->crc = crc;
    memcpy(slot->prefix, out, prefix_len);
    slot->prefix_len = prefix_len;

    if (send_auth_list(cm, auth, appid, error, err_size) != 0) {
        auth->active_count--;
        return -1;
    }

    *out_len = total_len;
    *out_handle = handle;
    steam_say("PC5 Steam Online: issued ticket handle=%u appid=%u len=%zu crc=0x%08x (tokens left=%d)",
              handle, appid, total_len, crc, cm_gc_token_count(cm));
    return 0;
}

static int cancel_session_ticket(Cm *cm, OnlineAuth *auth, uint32_t handle, char *error, size_t err_size)
{
    int idx = -1;
    for (int i = 0; i < auth->active_count; i++) {
        if (auth->active[i].handle == handle) { idx = i; break; }
    }
    if (idx < 0) return 0;
    uint32_t appid = auth->active[idx].appid;
    if (idx + 1 < auth->active_count)
        memmove(&auth->active[idx], &auth->active[idx + 1],
                (size_t)(auth->active_count - idx - 1) * sizeof(ActiveTicket));
    auth->active_count--;
    return send_auth_list(cm, auth, appid, error, err_size);
}

typedef struct AppTicketReply {
    uint32_t eresult;
    uint8_t *out;
    size_t max_out;
    size_t len;
} AppTicketReply;

static int on_app_ticket_reply(void *ctx, const uint8_t *body, size_t size)
{
    AppTicketReply *rep = (AppTicketReply *)ctx;
    PbReader r;
    PbField f;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 2 && f.wire == 0) rep->eresult = (uint32_t)f.value;
        else if (f.field == 3 && f.wire == 2 && f.size <= rep->max_out) {
            memcpy(rep->out, f.data, f.size);
            rep->len = f.size;
        }
    }
    return 1;
}

/* What ISteamUser::GetEncryptedAppTicket hands a game is the EncryptedAppTicket message Steam
 * answers with, as it is: the game sends it to its own server, which holds the key to it. */
static int fetch_app_ticket(Cm *cm, OnlineAuth *auth, uint32_t appid, const uint8_t *data, size_t data_len,
                            const uint8_t **out, size_t *out_len, char *error, size_t err_size)
{
    if (auth->app_ticket_len && auth->app_ticket_appid == appid && auth->app_data_len == data_len &&
        !memcmp(auth->app_data, data, data_len) && mono_ms() - auth->app_ticket_ms < APP_TICKET_KEEP_MS) {
        *out = auth->app_ticket;
        *out_len = auth->app_ticket_len;
        return 0;
    }
    if (!cm_logged_on(cm)) {
        snprintf(error, err_size, "PC5's Steam session has ended (signed in somewhere else?).");
        return -1;
    }
    Pc5Buf req = { 0 };
    if (pb_varint(&req, 1, appid) || (data_len && pb_bytes(&req, 2, data, data_len))) {
        pc5_buf_free(&req);
        snprintf(error, err_size, "Out of memory encoding the app ticket request.");
        return -1;
    }
    uint8_t ticket[MAX_APP_TICKET];
    AppTicketReply rep = { .eresult = 2, .out = ticket, .max_out = sizeof(ticket) };
    int hdr_eresult = 1;
    int r = cm_job(cm, EMSG_CLIENT_ENCRYPTED_APP_TICKET, NULL, &req, on_app_ticket_reply, &rep, &hdr_eresult, 7000);
    pc5_buf_free(&req);
    if (r != 0) {
        snprintf(error, err_size, "Steam didn't answer the app ticket request (appid %u).", appid);
        return -1;
    }
    if (hdr_eresult != 1 || rep.eresult != 1 || rep.len == 0) {
        snprintf(error, err_size, "Steam refused the app ticket (hdr=%d, eresult=%u)%s.", hdr_eresult, rep.eresult,
                 rep.eresult == 25 ? ": it gives one a minute" : "");
        return -1;
    }
    memcpy(auth->app_ticket, ticket, rep.len);
    auth->app_ticket_len = rep.len;
    auth->app_ticket_appid = appid;
    if (data_len) memcpy(auth->app_data, data, data_len);
    auth->app_data_len = data_len;
    auth->app_ticket_ms = mono_ms();
    *out = auth->app_ticket;
    *out_len = auth->app_ticket_len;
    return 0;
}

/* ---- Local HTTP bridge (127.0.0.1) ---- */

static void send_all(int fd, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    while (len > 0) {
        ssize_t n = SO_SEND(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        p += n;
        len -= (size_t)n;
    }
}

static void send_text(int fd, int status, const char *reason, const char *body)
{
    char hdr[256];
    size_t blen = body ? strlen(body) : 0;
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %d %s\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                        status, reason, blen);
    if (hlen > 0) send_all(fd, hdr, (size_t)hlen);
    if (blen > 0) send_all(fd, body, blen);
}

static int parse_query_u32(const char *path, const char *key, uint32_t *out)
{
    const char *q = strchr(path, '?');
    if (!q) return -1;
    size_t klen = strlen(key);
    const char *p = q + 1;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            *out = (uint32_t)strtoul(p + klen + 1, NULL, 10);
            return 0;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return -1;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* The bytes of key=<lower-case hex> in a path's query, and how many; -1: absent, odd or too long. */
static int parse_query_hex(const char *path, const char *key, uint8_t *out, size_t max)
{
    const char *p = strchr(path, '?');
    size_t klen = strlen(key), n = 0;
    while (p) {
        p++;
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            for (p += klen + 1; *p && *p != '&'; p += 2) {
                int high = hex_digit(p[0]), low = high < 0 ? -1 : hex_digit(p[1]);
                if (low < 0 || n == max) return -1;
                out[n++] = (uint8_t)(high << 4 | low);
            }
            return (int)n;
        }
        p = strchr(p, '&');
    }
    return -1;
}

static void send_ticket(int fd, uint32_t handle, const uint8_t *ticket, size_t len)
{
    char hdr[256];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/octet-stream\r\n"
                        "X-PC5-Handle: %u\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        handle, len);
    if (hlen > 0) send_all(fd, hdr, (size_t)hlen);
    send_all(fd, ticket, len);
}

static void handle_http_client(Pc5SteamOnline *o, int fd)
{
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    SO_SETSOCKOPT(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    SO_SETSOCKOPT(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char req[2048];
    size_t total = 0;
    while (total + 1 < sizeof(req)) {
        ssize_t n = SO_RECV(fd, req + total, sizeof(req) - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
        req[total] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    if (total == 0) return;

    /* Verify local token if configured. */
    if (o->token[0]) {
        char expect[80];
        snprintf(expect, sizeof(expect), "X-PC5-Token: %s", o->token);
        if (!strstr(req, expect)) {
            send_text(fd, 403, "Forbidden", "invalid token\n");
            return;
        }
    }

    char method[16] = { 0 }, path[1200] = { 0 }; /* MAX_APP_DATA in hex, and the rest */
    if (sscanf(req, "%15s %1199s", method, path) != 2) {
        send_text(fd, 400, "Bad Request", "malformed request\n");
        return;
    }

    if (strcmp(method, "GET") == 0 && strncmp(path, "/info", 5) == 0) {
        char body[256];
        uint32_t ip = cm_public_ip(o->cm);
        snprintf(body, sizeof(body), "%llu\n%s\n%u.%u.%u.%u\n%u\n",
                 (unsigned long long)o->steamid, o->account,
                 (ip >> 24) & 0xff, (ip >> 16) & 0xff, (ip >> 8) & 0xff, ip & 0xff,
                 o->appid);
        send_text(fd, 200, "OK", body);
        return;
    }

    if (strcmp(method, "POST") == 0 && strncmp(path, "/ticket", 7) == 0) {
        uint32_t appid = o->appid;
        parse_query_u32(path, "appid", &appid);
        uint8_t ticket[MAX_SESSION_TICKET];
        size_t tlen = 0;
        uint32_t handle = 0;
        char err[256] = { 0 };
        if (create_session_ticket(o->cm, &o->auth, appid, ticket, sizeof(ticket), &tlen, &handle, err, sizeof(err)) != 0) {
            steam_say("PC5 Steam Online: ticket error: %s", err);
            send_text(fd, 502, "Bad Gateway", err);
            return;
        }
        send_ticket(fd, handle, ticket, tlen);
        return;
    }

    if (strcmp(method, "POST") == 0 && strncmp(path, "/appticket", 10) == 0) {
        uint32_t appid = o->appid;
        parse_query_u32(path, "appid", &appid);
        uint8_t data[MAX_APP_DATA];
        int data_len = parse_query_hex(path, "data", data, sizeof(data));
        if (data_len < 0) {
            send_text(fd, 400, "Bad Request", "bad data\n");
            return;
        }
        const uint8_t *ticket = NULL;
        size_t tlen = 0;
        char err[256] = { 0 };
        if (fetch_app_ticket(o->cm, &o->auth, appid, data, (size_t)data_len, &ticket, &tlen, err, sizeof(err)) != 0) {
            steam_say("PC5 Steam Online: app ticket error: %s", err);
            send_text(fd, 502, "Bad Gateway", err);
            return;
        }
        steam_say("PC5 Steam Online: app ticket appid=%u data=%d len=%zu", appid, data_len, tlen);
        send_ticket(fd, 0, ticket, tlen);
        return;
    }

    if (strcmp(method, "POST") == 0 && strncmp(path, "/cancel", 7) == 0) {
        uint32_t handle = 0;
        if (parse_query_u32(path, "handle", &handle) != 0 || handle == 0) {
            send_text(fd, 400, "Bad Request", "missing handle\n");
            return;
        }
        char err[256] = { 0 };
        if (cancel_session_ticket(o->cm, &o->auth, handle, err, sizeof(err)) != 0) {
            send_text(fd, 502, "Bad Gateway", err);
            return;
        }
        send_text(fd, 200, "OK", "ok\n");
        return;
    }

    send_text(fd, 404, "Not Found", "not found\n");
}

static void *bridge_thread(void *arg)
{
    Pc5SteamOnline *o = (Pc5SteamOnline *)arg;
    /* The account's Steam ID stays out: a session's log goes into reports. */
    steam_say("PC5 Steam Online: bridge listening on 127.0.0.1:%u for appid %u", (unsigned)o->port, o->appid);
    while (!o->stop) {
        struct pollfd pfd = { .fd = o->listen_fd, .events = POLLIN };
        int pr = SO_POLL(&pfd, 1, 50);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            int cfd = SO_ACCEPT(o->listen_fd, NULL, NULL);
            if (cfd >= 0) {
                handle_http_client(o, cfd);
                SO_CLOSE(cfd);
            }
        }
        if (o->cm && cm_logged_on(o->cm)) {
            if (cm_pump(o->cm, 50) < 0) {
                steam_say("PC5 Steam Online: CM connection dropped");
                break;
            }
        }
    }
    if (o->cm && cm_logged_on(o->cm)) {
        send_games_played(o->cm, 0);
        cm_pump(o->cm, 100);
    }
    return NULL;
}

Pc5SteamOnline *pc5_steam_online_start(uint32_t appid, uint16_t bind_port, uint16_t *out_port,
                                       char *out_token, size_t token_size,
                                       uint64_t *out_steamid, char *out_account, size_t account_size,
                                       char *error, size_t error_size)
{
    if (error && error_size) error[0] = 0;
    if (appid == 0) {
        if (error && error_size) snprintf(error, error_size, "Invalid Steam AppID (0).");
        return NULL;
    }

    Pc5SteamOnline *o = pc5_alloc(sizeof(Pc5SteamOnline));
    if (!o) {
        if (error && error_size) snprintf(error, error_size, "Out of memory.");
        return NULL;
    }
    o->listen_fd = -1;
    o->appid = appid;
    o->auth.h_steam_pipe = 1;

    char refresh[4200] = { 0 };
    uint64_t saved_sid = 0;
    if (steam_session(o->account, sizeof(o->account), refresh, sizeof(refresh), &saved_sid) != 0) {
        if (error && error_size) snprintf(error, error_size, "Not signed in to Steam in PC5.");
        pc5_free(o);
        return NULL;
    }
    memset(refresh, 0, sizeof(refresh));

    int signed_out = 0;
    o->cm = steam_connect(&o->stop, error, error_size, &signed_out);
    if (!o->cm) {
        pc5_free(o);
        return NULL;
    }
    o->steamid = cm_steamid(o->cm) ? cm_steamid(o->cm) : saved_sid;

    /* Pump briefly for GC tokens that Steam pushes right after logon, then announce GamesPlayed. */
    uint64_t wait_until = mono_ms() + 3000;
    while (cm_gc_token_count(o->cm) == 0 && mono_ms() < wait_until) {
        if (cm_pump(o->cm, 100) < 0) break;
    }
    send_games_played(o->cm, appid);

    uint8_t rnd[16];
    if (steam_random(rnd, sizeof(rnd)) == 0)
        steam_hex(rnd, sizeof(rnd), o->token);

    int fd = SO_SOCKET();
    if (fd < 0) {
        if (error && error_size) snprintf(error, error_size, "Failed to create loopback socket.");
        cm_close(o->cm);
        pc5_free(o);
        return NULL;
    }
    int one = 1;
    SO_SETSOCKOPT(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = { 0 };
#ifdef PW_PC5
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(bind_port);
    if (SO_BIND(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || SO_LISTEN(fd, 8) != 0) {
        if (error && error_size) snprintf(error, error_size, "Failed to bind 127.0.0.1:%u.", (unsigned)bind_port);
        SO_CLOSE(fd);
        cm_close(o->cm);
        pc5_free(o);
        return NULL;
    }
    socklen_t alen = sizeof(addr);
    if (SO_GETSOCKNAME(fd, (struct sockaddr *)&addr, &alen) == 0)
        o->port = ntohs(addr.sin_port);
    o->listen_fd = fd;

    if (pthread_create(&o->thread, NULL, bridge_thread, o) != 0) {
        if (error && error_size) snprintf(error, error_size, "Failed to start Steam Online thread.");
        SO_CLOSE(fd);
        cm_close(o->cm);
        pc5_free(o);
        return NULL;
    }
    o->started = 1;

    if (out_port) *out_port = o->port;
    if (out_token && token_size) pc5_copy(out_token, token_size, o->token);
    if (out_steamid) *out_steamid = o->steamid;
    if (out_account && account_size) pc5_copy(out_account, account_size, o->account);
    return o;
}

void pc5_steam_online_stop(Pc5SteamOnline *online)
{
    if (!online) return;
    online->stop = 1;
    if (online->started) pthread_join(online->thread, NULL);
    if (online->listen_fd >= 0) SO_CLOSE(online->listen_fd);
    if (online->cm) cm_close(online->cm);
    pc5_free(online);
}
