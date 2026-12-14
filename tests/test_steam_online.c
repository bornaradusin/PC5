/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's Steam Online bridge, asked over 127.0.0.1 as the steam_api64.dll proxy asks it, with
 * Steam made up in memory: the encrypted app ticket (what the game puts in it, the one a minute,
 * a refusal, an ended session) and the auth session ticket beside it. */
#include "../title/pc5_steam_base.h"
#include "../title/pc5_steam_online.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

enum { APPID = 2694490 };

/* ---- the connection manager --------------------------------------------------------------------- */

/* The bridge's thread receives while the test queues, so the queue has a lock. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Pc5Buf answers[16];
static unsigned answered, received;

static int refuse;          /* the eresult for the next app ticket; 0: give it */
static int app_requests;
static uint32_t asked_appid;
static uint8_t asked_data[1024];
static size_t asked_len;
static int asked_has_data;

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void answer(int emsg, uint64_t job, const Pc5Buf *body)
{
    Pc5Buf header = { 0 };
    uint8_t head[8];
    pthread_mutex_lock(&lock);
    Pc5Buf *frame = &answers[answered % 16];
    if (job) pb_fixed64(&header, 11, job);
    put32(head, (uint32_t)emsg | 0x80000000u);
    put32(head + 4, (uint32_t)header.len);
    frame->len = 0;
    pc5_buf_put(frame, head, 8);
    if (header.len) pc5_buf_put(frame, header.data, header.len);
    if (body->len) pc5_buf_put(frame, body->data, body->len);
    answered++;
    pthread_mutex_unlock(&lock);
    pc5_buf_free(&header);
}

static void *fake_ws_open(const char *url, char *error, size_t size)
{
    (void)url;
    (void)error;
    (void)size;
    return answers;
}

static int fake_ws_send(void *ws, const void *data, size_t size)
{
    (void)ws;
    const uint8_t *p = data;
    uint32_t emsg = le32(p) & 0x7fffffffu, header = le32(p + 4);
    PbReader r;
    PbField f;
    uint64_t job = 0;
    pb_reader(&r, p + 8, header);
    while (pb_next(&r, &f) > 0)
        if (f.field == 10 && f.wire == 1) job = f.value;
    const uint8_t *request = p + 8 + header;
    size_t request_size = size - 8 - header;
    Pc5Buf body = { 0 };
    if (emsg == EMSG_LOGON) {
        pb_varint(&body, 1, 1);
        pb_varint(&body, 3, 3600);
        answer(EMSG_LOGON_RESPONSE, 0, &body);
        body.len = 0;
        answer(EMSG_LICENSE_LIST, 0, &body);
        pb_bytes(&body, 2, "gc-token-of-twenty..", 20);
        answer(EMSG_CLIENT_GAME_CONNECT_TOKENS, 0, &body);
    } else if (emsg == EMSG_CLIENT_ENCRYPTED_APP_TICKET) {
        app_requests++;
        asked_len = 0;
        asked_has_data = 0;
        pb_reader(&r, request, request_size);
        while (pb_next(&r, &f) > 0) {
            if (f.field == 1 && f.wire == 0) asked_appid = (uint32_t)f.value;
            if (f.field == 2 && f.wire == 2 && f.size <= sizeof(asked_data)) {
                memcpy(asked_data, f.data, f.size);
                asked_len = f.size;
                asked_has_data = 1;
            }
        }
        pb_varint(&body, 1, asked_appid);
        pb_varint(&body, 2, refuse ? (uint64_t)refuse : 1);
        if (!refuse) {
            Pc5Buf ticket = { 0 };
            pb_varint(&ticket, 1, 2);
            pb_varint(&ticket, 4, (uint64_t)app_requests);
            if (asked_len) pb_bytes(&ticket, 5, asked_data, asked_len);
            pb_bytes(&body, 3, ticket.data, ticket.len);
            pc5_buf_free(&ticket);
        }
        answer(EMSG_CLIENT_ENCRYPTED_APP_TICKET_RESPONSE, job, &body);
    } else if (emsg == EMSG_CLIENT_GET_APP_OWNERSHIP_TICKET) {
        pb_varint(&body, 1, 1);
        pb_varint(&body, 2, APPID);
        pb_bytes(&body, 3, "ownership", 9);
        answer(EMSG_CLIENT_GET_APP_OWNERSHIP_TICKET_RESPONSE, job, &body);
    } else if (emsg == EMSG_CLIENT_AUTH_LIST) {
        pb_varint(&body, 3, 1);
        answer(EMSG_CLIENT_AUTH_LIST_ACK, job, &body);
    }
    pc5_buf_free(&body);
    return 0;
}

static int fake_ws_recv(void *ws, Pc5Buf *out, size_t max, int timeout_ms)
{
    (void)ws;
    (void)max;
    (void)timeout_ms;
    int got = 0;
    pthread_mutex_lock(&lock);
    if (received != answered) {
        Pc5Buf *a = &answers[received++ % 16];
        out->len = 0;
        got = pc5_buf_put(out, a->data, a->len) ? -1 : 1;
    }
    pthread_mutex_unlock(&lock);
    if (!got) {
        struct timespec a_while = { 0, 2000000 };
        nanosleep(&a_while, NULL);
    }
    return got;
}

static void fake_ws_close(void *ws) { (void)ws; }

static int fake_get(void *context, const char *url, Pc5Buf *out, size_t max, int *status)
{
    (void)context;
    (void)url;
    (void)max;
    *status = 200;
    out->len = 0;
    return pc5_buf_puts(out, "{\"response\":{\"serverlist\":[{\"endpoint\":\"cm.test:443\"}]}}");
}

static int fake_random(void *data, size_t size)
{
    memset(data, 7, size);
    return 0;
}


/* ---- the proxy's side --------------------------------------------------------------------------- */

typedef struct Reply {
    int status;
    uint8_t body[8192];
    size_t len;
    char head[1024];
} Reply;

static void ask(uint16_t port, const char *token, const char *method, const char *path, Reply *reply)
{
    memset(reply, 0, sizeof(*reply));
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = { 0 };
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s < 0 || connect(s, (struct sockaddr *)&addr, sizeof(addr))) {
        if (s >= 0) close(s);
        return;
    }
    char request[4096];
    int n = snprintf(request, sizeof(request), "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nX-PC5-Token: %s\r\nConnection: close\r\n\r\n",
                     method, path, token);
    uint8_t raw[8192];
    size_t got = 0;
    if (send(s, request, (size_t)n, 0) == n) {
        ssize_t r;
        while (got < sizeof(raw) && (r = recv(s, raw + got, sizeof(raw) - got, 0)) > 0) got += (size_t)r;
    }
    close(s);
    for (size_t i = 0; i + 4 <= got; i++)
        if (!memcmp(raw + i, "\r\n\r\n", 4)) {
            snprintf(reply->head, sizeof(reply->head), "%.*s", (int)i, (const char *)raw);
            sscanf(reply->head, "HTTP/1.1 %d", &reply->status);
            reply->len = got - i - 4;
            memcpy(reply->body, raw + i + 4, reply->len);
            break;
        }
}

/* "/appticket?appid=N&data=<count bytes of value, as hex>" */
static const char *ticket_path(int value, size_t count)
{
    static char path[4096];
    int n = snprintf(path, sizeof(path), "/appticket?appid=%d&data=", APPID);
    for (size_t i = 0; i < count; i++)
        n += snprintf(path + n, sizeof(path) - (size_t)n, "%02x", (uint8_t)(value + (int)i));
    return path;
}

/* The EncryptedAppTicket the made-up Steam answers: its count of requests and the game's bytes. */
static int is_ticket(const Reply *reply, int number, int value, size_t count)
{
    PbReader r;
    PbField f;
    int got_number = 0;
    size_t got_len = 0;
    int right = 1;
    pb_reader(&r, reply->body, reply->len);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 4 && f.wire == 0) got_number = (int)f.value;
        if (f.field == 5 && f.wire == 2) {
            got_len = f.size;
            for (size_t i = 0; i < f.size; i++)
                if (f.data[i] != (uint8_t)(value + (int)i)) right = 0;
        }
    }
    return reply->status == 200 && right && got_number == number && got_len == count;
}

int main(int argc, char **argv)
{
    if (argc != 2) { fprintf(stderr, "usage: test_steam_online WORK_DIR\n"); return 2; }
    const char *work = argv[1];
    char path[PC5_PATH];
    if (pc5_format(path, sizeof(path), "%s/pc5/steam", work) || pc5_mkdirs(path) ||
        pc5_format(path, sizeof(path), "%s/pc5/steam/session.txt", work))
        return 2;
    FILE *session = fopen(path, "w");
    if (!session) return 2;
    fputs("someone\n76561197960265729\nx.eyJzdWIiOiI3NjU2MTE5Nzk2MDI2NTcyOSIsImV4cCI6NDEwMjQ0NDgwMH0.x\n", session);
    fclose(session);

    Pc5SteamNet net = { 0 };
    net.get = fake_get;
    net.ws_open = fake_ws_open;
    net.ws_send = fake_ws_send;
    net.ws_recv = fake_ws_recv;
    net.ws_close = fake_ws_close;
    net.random = fake_random;
    pc5_steam_store_init(work, &net);

    uint16_t port = 0;
    char token[64] = { 0 }, account[PC5_NAME] = { 0 }, error[256] = { 0 };
    uint64_t steamid = 0;
    Pc5SteamOnline *online = pc5_steam_online_start(APPID, 0, &port, token, sizeof(token), &steamid, account,
                                                    sizeof(account), error, sizeof(error));
    CHECK(online && port && token[0], "start: %s", error);
    if (!online) return 1;

    Reply reply;
    ask(port, token, "POST", ticket_path(1, 4), &reply);
    CHECK(is_ticket(&reply, 1, 1, 4), "ticket: %d, %zu bytes", reply.status, reply.len);
    CHECK(app_requests == 1 && asked_appid == APPID && asked_len == 4 && !memcmp(asked_data, "\1\2\3\4", 4),
          "asked Steam: %d times, app %u, %zu bytes", app_requests, asked_appid, asked_len);

    ask(port, token, "POST", ticket_path(1, 4), &reply);
    CHECK(is_ticket(&reply, 1, 1, 4) && app_requests == 1, "the same again within a minute: %d requests", app_requests);

    ask(port, token, "POST", ticket_path(9, 4), &reply);
    CHECK(is_ticket(&reply, 2, 9, 4) && app_requests == 2, "other bytes: %d requests", app_requests);

    ask(port, token, "POST", ticket_path(0, 0), &reply);
    CHECK(is_ticket(&reply, 3, 0, 0) && !asked_has_data, "no bytes: %d, data sent %d", reply.status, asked_has_data);

    ask(port, token, "POST", ticket_path(0, 512), &reply);
    CHECK(is_ticket(&reply, 4, 0, 512) && asked_len == 512, "512 bytes: %d, %zu asked", reply.status, asked_len);

    ask(port, token, "POST", ticket_path(0, 513), &reply);
    CHECK(reply.status == 400 && app_requests == 4, "513 bytes: %d", reply.status);
    ask(port, token, "POST", "/appticket?appid=2694490&data=abc", &reply);
    CHECK(reply.status == 400, "odd hex: %d", reply.status);
    ask(port, token, "POST", "/appticket?appid=2694490", &reply);
    CHECK(reply.status == 400, "no data: %d", reply.status);
    ask(port, "not-the-token", "POST", ticket_path(1, 4), &reply);
    CHECK(reply.status == 403 && app_requests == 4, "another token: %d", reply.status);

    refuse = 25;
    ask(port, token, "POST", ticket_path(5, 4), &reply);
    CHECK(reply.status == 502 && strstr((const char *)reply.body, "one a minute"), "refused: %d %.*s", reply.status,
          (int)reply.len, (const char *)reply.body);
    refuse = 0;

    ask(port, token, "POST", "/ticket?appid=2694490", &reply);
    CHECK(reply.status == 200 && reply.len > 60 && strstr(reply.head, "X-PC5-Handle: 1"), "auth session ticket: %d %zu %s",
          reply.status, reply.len, reply.head);

    Pc5Buf off = { 0 };
    pb_varint(&off, 1, 6);
    answer(EMSG_LOGGED_OFF, 0, &off);
    pc5_buf_free(&off);
    struct timespec a_while = { 0, 300000000 };
    nanosleep(&a_while, NULL);
    int before = app_requests;
    ask(port, token, "POST", ticket_path(6, 4), &reply);
    CHECK(reply.status == 502 && app_requests == before && strstr((const char *)reply.body, "session has ended"),
          "signed off: %d %.*s", reply.status, (int)reply.len, (const char *)reply.body);

    pc5_steam_online_stop(online);
    for (int i = 0; i < 16; i++) pc5_buf_free(&answers[i]);
    printf("test_steam_online: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
