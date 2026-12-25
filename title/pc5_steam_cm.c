/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: a connection to one of Steam's connection managers (CMs), over a WebSocket: each message a
 * binary frame (EMsg with its protobuf flag, a CMsgProtoBufHeader, the body), Multi messages unpacked
 * (gzip inside), jobs matched to their answers by job id, heartbeats while logged on, and the
 * licenses Steam pushes after the logon. After Playden's src/steam/backend/cm_client
 * (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden contributors),
 * written again in C for PC5. */
#include "pc5_steam_base.h"
#include <strings.h>
#include <time.h>

#define ANONYMOUS_STEAMID 0x0110000100000000ull
#define PROTO_MASK 0x80000000u

enum { MAX_MESSAGE = 8 << 20, LICENSES = 16384, MAX_GC_TOKENS = 32, MAX_GC_TOKEN_LEN = 32 };

struct Cm {
    void *ws;
    uint64_t steamid;
    int32_t session;
    uint64_t next_job;
    int logged_on;
    int heartbeat_s;
    time_t last_heartbeat;
    uint32_t public_ip;
    uint64_t connect_ms;
    volatile int *cancel;
    /* the logon's answer */
    int logon_done, logon_eresult;
    /* the licenses */
    SteamLicense *licenses;
    int license_count, licenses_done;
    /* GC tokens pushed by Steam CM for auth session tickets */
    uint8_t gc_tokens[MAX_GC_TOKENS][MAX_GC_TOKEN_LEN];
    size_t gc_token_lens[MAX_GC_TOKENS];
    int gc_token_count;
    /* a job waiting: its id, and what to do with an answer */
    uint64_t waiting_job;
    int (*on_answer)(void *, const uint8_t *, size_t);
    void *answer_context;
    int job_done, job_eresult;
};

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

/* ---- sending ---- */

static int cm_send(Cm *cm, int emsg, uint64_t job, const char *target, const Pc5Buf *body)
{
    Pc5Buf header = { 0 }, frame = { 0 };
    int failed = pb_fixed64(&header, 1, cm->steamid) || pb_int32(&header, 2, cm->session);
    if (!failed && job) failed = pb_fixed64(&header, 10, job);
    if (!failed && target) failed = pb_string(&header, 12, target);
    uint8_t head[8];
    uint32_t e = (uint32_t)emsg | PROTO_MASK, n = (uint32_t)header.len;
    for (int i = 0; i < 4; i++) {
        head[i] = (uint8_t)(e >> (8 * i));
        head[4 + i] = (uint8_t)(n >> (8 * i));
    }
    if (!failed) failed = pc5_buf_put(&frame, head, 8) || (header.len && pc5_buf_put(&frame, header.data, header.len)) ||
                          (body && body->len && pc5_buf_put(&frame, body->data, body->len));
    if (!failed) failed = steam_net.ws_send(cm->ws, frame.data, frame.len);
    pc5_buf_free(&header);
    pc5_buf_free(&frame);
    return failed ? -1 : 0;
}

/* ---- receiving ---- */

typedef struct Header {
    uint64_t steamid, job_target;
    int32_t session;
    int has_target, eresult;
} Header;

static int parse_header(const uint8_t *data, size_t size, Header *h)
{
    PbReader r;
    PbField f;
    int got;
    memset(h, 0, sizeof(*h));
    h->eresult = 1;   /* absent: OK */
    pb_reader(&r, data, size);
    while ((got = pb_next(&r, &f)) > 0) {
        if (f.field == 1 && f.wire == 1) h->steamid = f.value;
        else if (f.field == 2 && f.wire == 0) h->session = (int32_t)f.value;
        else if (f.field == 11 && f.wire == 1) { h->job_target = f.value; h->has_target = 1; }
        else if (f.field == 13 && f.wire == 0) h->eresult = (int32_t)f.value;
    }
    return got < 0 ? -1 : 0;
}

static void take_licenses(Cm *cm, const uint8_t *body, size_t size)
{
    PbReader r;
    PbField f;
    int eresult = 1;
    pb_reader(&r, body, size);
    cm->license_count = 0;
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) eresult = (int)f.value;
        if (f.field != 2 || f.wire != 2 || cm->license_count >= LICENSES) continue;
        PbReader l;
        PbField g;
        uint32_t package = 0, flags = 0, owner = 0, change = 0;
        int32_t limit = 0, used = 0;
        uint64_t token = 0;
        pb_reader(&l, f.data, f.size);
        while (pb_next(&l, &g) > 0) {
            if (g.field == 1 && g.wire == 0) package = (uint32_t)g.value;
            else if (g.field == 4 && g.wire == 0) limit = (int32_t)g.value;
            else if (g.field == 5 && g.wire == 0) used = (int32_t)g.value;
            else if (g.field == 7 && g.wire == 0) flags = (uint32_t)g.value;
            else if (g.field == 11 && g.wire == 0) change = (uint32_t)g.value;
            else if (g.field == 12 && g.wire == 0) owner = (uint32_t)g.value;
            else if (g.field == 17 && g.wire == 0) token = g.value;
        }
        if (flags & (0x02 | 0x04 | 0x08 | 0x10 | 0x20 | 0x400 | 0x800 | 0x2000 | 0x40000)) continue;
        if (limit > 0 && used >= limit) continue;
        int borrowed = (flags & 0x4000) || (owner && owner != (uint32_t)(cm->steamid & 0xffffffffu));
        /* one license per package: the account's own over a borrowed one */
        int found = -1;
        for (int i = 0; i < cm->license_count; i++)
            if (cm->licenses[i].package == package) found = i;
        if (found >= 0) {
            if (cm->licenses[found].borrowed && !borrowed) cm->licenses[found] = (SteamLicense){ package, token, 0, change };
            continue;
        }
        cm->licenses[cm->license_count++] = (SteamLicense){ package, token, borrowed, change };
    }
    if (eresult != 1) cm->license_count = 0;
    cm->licenses_done = 1;
}

static int handle(Cm *cm, const uint8_t *frame, size_t size, int depth);

static int handle_multi(Cm *cm, const uint8_t *body, size_t size, int depth)
{
    PbReader r;
    PbField f;
    uint64_t unzipped = 0;
    const uint8_t *payload = NULL;
    size_t payload_size = 0;
    Pc5Buf plain = { 0 };
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) unzipped = f.value;
        if (f.field == 2 && f.wire == 2) { payload = f.data; payload_size = f.size; }
    }
    if (!payload) return 0;
    if (unzipped) {
        if (unzipped > (uint64_t)MAX_MESSAGE || steam_gunzip(payload, payload_size, (size_t)unzipped, &plain) || plain.len != unzipped) {
            pc5_buf_free(&plain);
            return -1;
        }
        payload = plain.data;
        payload_size = plain.len;
    }
    int result = 0;
    for (size_t at = 0; at + 4 <= payload_size && !result;) {
        uint32_t n = (uint32_t)payload[at] | (uint32_t)payload[at + 1] << 8 | (uint32_t)payload[at + 2] << 16 |
                     (uint32_t)payload[at + 3] << 24;
        at += 4;
        if (n > payload_size - at) { result = -1; break; }
        result = handle(cm, payload + at, n, depth + 1);
        at += n;
    }
    pc5_buf_free(&plain);
    return result;
}

static int handle(Cm *cm, const uint8_t *frame, size_t size, int depth)
{
    if (depth > 16 || size < 8) return -1;
    uint32_t emsg = (uint32_t)frame[0] | (uint32_t)frame[1] << 8 | (uint32_t)frame[2] << 16 | (uint32_t)frame[3] << 24;
    uint32_t hlen = (uint32_t)frame[4] | (uint32_t)frame[5] << 8 | (uint32_t)frame[6] << 16 | (uint32_t)frame[7] << 24;
    if (!(emsg & PROTO_MASK)) return 0;   /* not ours to read */
    emsg &= ~PROTO_MASK;
    if (hlen > size - 8) return -1;
    Header h;
    if (parse_header(frame + 8, hlen, &h)) return -1;
    const uint8_t *body = frame + 8 + hlen;
    size_t body_size = size - 8 - hlen;
    switch (emsg) {
    case EMSG_MULTI:
        return handle_multi(cm, body, body_size, depth);
    case EMSG_LOGON_RESPONSE: {
        PbReader r;
        PbField f;
        int eresult = 2, hb = 0, legacy = 0;
        uint32_t pub_ip = 0, dep_ip = 0;
        pb_reader(&r, body, body_size);
        while (pb_next(&r, &f) > 0) {
            if (f.field == 1 && f.wire == 0) eresult = (int32_t)f.value;
            else if (f.field == 2 && f.wire == 0) legacy = (int32_t)f.value;
            else if (f.field == 3 && f.wire == 0) hb = (int32_t)f.value;
            else if (f.field == 4 && f.wire == 0) dep_ip = (uint32_t)f.value;
            else if (f.field == 15 && f.wire == 2) {
                PbReader ipr;
                PbField ipf;
                pb_reader(&ipr, f.data, f.size);
                while (pb_next(&ipr, &ipf) > 0)
                    if (ipf.field == 1 && ipf.wire == 5) pub_ip = (uint32_t)ipf.value;
            }
        }
        cm->logon_eresult = eresult;
        cm->logon_done = 1;
        if (eresult == 1) {
            if (h.steamid) cm->steamid = h.steamid;
            if (h.session) cm->session = h.session;
            cm->heartbeat_s = hb > 0 ? hb : legacy > 0 ? legacy : 9;
            cm->public_ip = pub_ip ? pub_ip : dep_ip;
            cm->connect_ms = now_ms();
            cm->logged_on = 1;
            cm->last_heartbeat = time(NULL);
        }
        return 0;
    }
    case EMSG_CLIENT_GAME_CONNECT_TOKENS: {
        PbReader r;
        PbField f;
        pb_reader(&r, body, body_size);
        while (pb_next(&r, &f) > 0) {
            if (f.field == 2 && f.wire == 2 && f.size > 0 && f.size <= MAX_GC_TOKEN_LEN) {
                if (cm->gc_token_count >= MAX_GC_TOKENS) {
                    memmove(cm->gc_tokens[0], cm->gc_tokens[1], (MAX_GC_TOKENS - 1) * MAX_GC_TOKEN_LEN);
                    memmove(&cm->gc_token_lens[0], &cm->gc_token_lens[1], (MAX_GC_TOKENS - 1) * sizeof(size_t));
                    cm->gc_token_count = MAX_GC_TOKENS - 1;
                }
                memcpy(cm->gc_tokens[cm->gc_token_count], f.data, f.size);
                cm->gc_token_lens[cm->gc_token_count] = f.size;
                cm->gc_token_count++;
            }
        }
        return 0;
    }
    case EMSG_LOGGED_OFF: {
        PbReader r;
        PbField f;
        int eresult = 2;
        pb_reader(&r, body, body_size);
        while (pb_next(&r, &f) > 0)
            if (f.field == 1 && f.wire == 0) eresult = (int32_t)f.value;
        cm->logged_on = 0;
        if (!cm->logon_done) {
            cm->logon_done = 1;
            cm->logon_eresult = eresult;
        }
        return 0;
    }
    case EMSG_LICENSE_LIST:
        take_licenses(cm, body, body_size);
        return 0;
    default:
        if (cm->waiting_job && h.has_target && h.job_target == cm->waiting_job) {
            cm->job_eresult = h.eresult;
            if (h.eresult != 1 || !cm->on_answer || cm->on_answer(cm->answer_context, body, body_size)) cm->job_done = 1;
        }
        return 0;
    }
}

/* Reads and handles what comes for up to wait_ms; sends the heartbeat when it is due. 0, or -1. */
static int pump(Cm *cm, int wait_ms)
{
    Pc5Buf message = { 0 };
    if (cm->logged_on && time(NULL) - cm->last_heartbeat >= cm->heartbeat_s) {
        if (cm_send(cm, EMSG_HEARTBEAT, 0, NULL, NULL)) return -1;
        cm->last_heartbeat = time(NULL);
    }
    int r = steam_net.ws_recv(cm->ws, &message, MAX_MESSAGE, wait_ms);
    if (r < 0) {
        pc5_buf_free(&message);
        return -1;
    }
    if (r > 0 && handle(cm, message.data, message.len, 0)) steam_say("PC5 Steam a message from Steam couldn't be read");
    pc5_buf_free(&message);
    return 0;
}

/* ---- opening ---- */

Cm *cm_open(volatile int *cancel, char *error, size_t size)
{
    Pc5Buf buf = { 0 };
    Pc5Json json = { 0 };
    int status = 0;
    char endpoints[4][260];
    int count = 0;
    error[0] = 0;
    if (!steam_net.get || !steam_net.ws_open ||
        steam_net.get(steam_net.context,
                      "https://api.steampowered.com/ISteamDirectory/GetCMListForConnect/v1/?cmtype=websockets&maxcount=16&format=json",
                      &buf, 256 * 1024, &status) ||
        status != 200 || pc5_buf_terminate(&buf) || pc5_json_parse(&json, (char *)buf.data, buf.len, 20000)) {
        snprintf(error, size, "%s", "Steam's list of servers didn't come. Check the internet connection.");
        pc5_buf_free(&buf);
        pc5_json_free(&json);
        return NULL;
    }
    uint32_t list = pc5_json_get(&json, pc5_json_get(&json, 0, "response"), "serverlist");
    for (uint32_t i = 0; list && count < 4; i++) {
        uint32_t s = pc5_json_item(&json, list, i);
        char ep[260];
        if (!s) break;
        uint32_t e = pc5_json_get(&json, s, "endpoint");
        if (!e || pc5_json_text(&json, e, ep, sizeof(ep)) || !ep[0]) continue;
        int ok = 1;
        for (const char *p = ep; *p; p++)
            if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '.' || *p == ':' ||
                  *p == '-'))
                ok = 0;
        if (ok) pc5_copy(endpoints[count++], sizeof(endpoints[0]), ep);
    }
    pc5_buf_free(&buf);
    pc5_json_free(&json);
    Cm *cm = pc5_alloc(sizeof(Cm));
    if (!cm || !(cm->licenses = pc5_alloc(sizeof(SteamLicense) * LICENSES))) {
        pc5_free(cm);
        snprintf(error, size, "%s", "Out of memory.");
        return NULL;
    }
    cm->steamid = ANONYMOUS_STEAMID;
    cm->cancel = cancel;
    for (int i = 0; i < count && !cm->ws; i++) {
        char url[300], why[160];
        if (snprintf(url, sizeof(url), "wss://%s/cmsocket/", endpoints[i]) >= (int)sizeof(url)) continue;   /* too long: not a CM */
        cm->ws = steam_net.ws_open(url, why, sizeof(why));
        if (!cm->ws) steam_say("PC5 Steam CM %s: %s", endpoints[i], why);
    }
    if (!cm->ws) {
        snprintf(error, size, "%s", "PC5 couldn't connect to Steam's servers. Try again later.");
        pc5_free(cm->licenses);
        pc5_free(cm);
        return NULL;
    }
    Pc5Buf hello = { 0 };
    if (pb_varint(&hello, 1, 65580) || cm_send(cm, EMSG_HELLO, 0, NULL, &hello)) {
        pc5_buf_free(&hello);
        cm_close(cm);
        snprintf(error, size, "%s", "Steam's server closed the connection.");
        return NULL;
    }
    pc5_buf_free(&hello);
    return cm;
}

int cm_logon(Cm *cm, const char *account, const char *refresh, char *error, size_t size)
{
    Pc5Buf body = { 0 }, ip = { 0 }, machine = { 0 };
    int failed = pb_fixed32(&ip, 1, steam_login_id()) || steam_machine_id(&machine) || pb_varint(&body, 1, 65580) ||
                 pb_varint(&body, 3, 0) || pb_varint(&body, 5, 1771) || pb_string(&body, 6, "english") ||
                 pb_int32(&body, 7, 0) || pb_varint(&body, 8, 1) || pb_bytes(&body, 11, ip.data, ip.len) ||
                 pb_bytes(&body, 30, machine.data, machine.len) || pb_string(&body, 50, account) ||
                 pb_string(&body, 96, "PC5") || pb_varint(&body, 102, 1) || pb_string(&body, 108, refresh);
    if (!failed) failed = cm_send(cm, EMSG_LOGON, 0, NULL, &body);
    if (body.data) memset(body.data, 0, body.len);
    pc5_buf_free(&body);
    pc5_buf_free(&ip);
    pc5_buf_free(&machine);
    if (failed) {
        snprintf(error, size, "%s", "Steam's server closed the connection.");
        return -1;
    }
    uint64_t until = now_ms() + 20000;
    /* the logon's answer, then the licenses Steam sends right after it */
    while ((!cm->logon_done || (cm->logged_on && !cm->licenses_done)) && now_ms() < until) {
        if (cm->cancel && *cm->cancel) return -1;
        if (pump(cm, 250)) {
            snprintf(error, size, "%s", "Steam's server closed the connection.");
            return -1;
        }
    }
    if (!cm->logon_done) {
        snprintf(error, size, "%s", "Steam didn't answer the sign-in. Try again later.");
        return -1;
    }
    switch (cm->logon_eresult) {
    case 1:
        if (!cm->licenses_done) {
            snprintf(error, size, "%s", "Steam didn't send the account's licenses. Try again later.");
            return -1;
        }
        return 0;
    case 5: case 15: case 26: case 27: case 63: case 65: case 88:
        snprintf(error, size, "%s", "Steam ended the sign-in. Sign in to Steam again.");
        return 1;
    default:
        snprintf(error, size, "Steam refused the connection (%d). Try again in a few minutes.", cm->logon_eresult);
        return -1;
    }
}

int cm_job(Cm *cm, int emsg, const char *target, const Pc5Buf *body, int (*on_answer)(void *, const uint8_t *, size_t),
           void *context, int *eresult, int timeout_ms)
{
    uint64_t job = ++cm->next_job;
    cm->waiting_job = job;
    cm->on_answer = on_answer;
    cm->answer_context = context;
    cm->job_done = 0;
    cm->job_eresult = 1;
    if (cm_send(cm, emsg, job, target, body)) return -1;
    uint64_t until = now_ms() + (uint64_t)timeout_ms;
    while (!cm->job_done && now_ms() < until) {
        if (cm->cancel && *cm->cancel) break;
        if (pump(cm, 250)) break;
    }
    cm->waiting_job = 0;
    if (eresult) *eresult = cm->job_eresult;
    return cm->job_done ? 0 : -1;
}

int cm_send_msg(Cm *cm, int emsg, const Pc5Buf *body)
{
    return cm_send(cm, emsg, 0, NULL, body);
}

int cm_pump(Cm *cm, int wait_ms)
{
    return pump(cm, wait_ms);
}

const SteamLicense *cm_licenses(Cm *cm, int *count)
{
    *count = cm->license_count;
    return cm->licenses;
}

uint64_t cm_steamid(Cm *cm)
{
    return cm->steamid;
}

uint32_t cm_public_ip(Cm *cm)
{
    return cm->public_ip;
}

uint64_t cm_connect_ms(Cm *cm)
{
    return cm->connect_ms;
}

int cm_logged_on(Cm *cm)
{
    return cm->logged_on;
}

int cm_gc_token_count(Cm *cm)
{
    return cm->gc_token_count;
}

int cm_take_gc_token(Cm *cm, uint8_t *out, size_t max_len, size_t *out_len)
{
    if (cm->gc_token_count <= 0) return -1;
    size_t n = cm->gc_token_lens[0];
    if (n > max_len) return -1;
    memcpy(out, cm->gc_tokens[0], n);
    *out_len = n;
    cm->gc_token_count--;
    if (cm->gc_token_count > 0) {
        memmove(cm->gc_tokens[0], cm->gc_tokens[1], (size_t)cm->gc_token_count * MAX_GC_TOKEN_LEN);
        memmove(&cm->gc_token_lens[0], &cm->gc_token_lens[1], (size_t)cm->gc_token_count * sizeof(size_t));
    }
    return 0;
}

void cm_close(Cm *cm)
{
    if (!cm) return;
    if (cm->ws) steam_net.ws_close(cm->ws);
    pc5_free(cm->licenses);
    pc5_free(cm);
}
