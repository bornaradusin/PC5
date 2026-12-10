/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: HTTPS GET, for covers. HTTP/1.1 over TLS (mbedTLS), checked against
 * the console's own root certificates, following redirects. The sockets, the
 * name lookups and the random bytes come from the platform: the console's
 * (pc5_net_ps5.c) or the host's in the tests. */
#ifndef PC5_NET_H
#define PC5_NET_H
#include "pc5.h"

typedef struct Pc5NetOps {
    /* The IPv4 address of host, in network order; 0 or -1. */
    int (*resolve)(const char *host, uint32_t *address);
    /* A connected TCP socket, or -1, within timeout_ms. */
    int (*connect)(uint32_t address, uint16_t port, int timeout_ms);
    /* Bytes sent or received (0: closed), or -1; each waits at most timeout_ms. */
    int (*send)(int socket, const void *data, size_t size, int timeout_ms);
    int (*recv)(int socket, void *data, size_t size, int timeout_ms);
    void (*close)(int socket);
    /* Random bytes from the system; 0 or -1. */
    int (*random)(void *data, size_t size);
    /* PEM file(s) of root certificates, tried in order; NULL ends the list. */
    const char *const *ca_files;
    void (*log)(const char *line);
    /* Nonzero when something (data, or the other end's close) waits on an idle connection;
     * NULL: not asked. */
    int (*readable)(int socket);
} Pc5NetOps;

/* Sets the platform up (once). */
void pc5_net_init(const Pc5NetOps *ops);
/* GET url (https:// only) into out, at most max bytes; *status the final
 * HTTP status. 0 when an answer came, -1 when none did (no network, no name,
 * a certificate that doesn't check out). */
int pc5_net_get(void *context, const char *url, Pc5Buf *out, size_t max, int *status);
/* The same with "Authorization: <authorization>" (an API key's), sent to url's host only and
 * never logged; -1 for one with a line break. */
int pc5_net_get_authorized(void *context, const char *url, const char *authorization, Pc5Buf *out, size_t max,
                           int *status);
/* GET url (https:// only), following redirects, its body handed to sink as it arrives
 * when the final status is 200 (Content-Length or chunked). 0 with *status the final
 * HTTP status (nothing reaches sink for another status), -1 when no full answer came
 * or sink stopped it. Downloads run side by side, each on a connection of its own, and
 * keep it for the next one from the same host. */
int pc5_net_download(void *context, const char *url, const Pc5Sink *sink, int *status);
/* Closes the connections downloads kept, when no more of them are expected soon. */
void pc5_net_close_idle(void);

/* The same with "Authorization: <authorization>" (NULL: none) and headers (NULL: none; whole
 * lines, each ending in "\r\n", such as "Range: bytes=0-1023\r\n"), both sent to url's host only.
 * With headers, a 206 (the part asked for) reaches sink as a 200 would. -1 for a header that
 * isn't whole printable lines. */
int pc5_net_download_with(void *context, const char *url, const char *authorization, const char *headers,
                          const Pc5Sink *sink, int *status);

/* A GET or a POST (body of body_size bytes, with "Content-Type: <content_type>" when it isn't
 * NULL) to url (https:// only, no redirect followed) into out (at most max bytes); *status the
 * HTTP status; the answer's header_name header (when it isn't NULL) into header_out: "" when it
 * isn't there, a single byte 1 when it is there twice. 0 when an answer came, -1 when none did. */
int pc5_net_request(void *context, const char *method, const char *url, const char *content_type, const void *body,
                    size_t body_size, Pc5Buf *out, size_t max, int *status, const char *header_name, char *header_out,
                    size_t header_size);
/* POST body to url (https:// only) with "Authorization: <authorization>" (NULL: none) and
 * "Content-Type: <content_type>" (NULL: none). 0 when an answer came, -1 when none did. */
int pc5_net_post_authorized(void *context, const char *url, const char *authorization, const char *content_type,
                            const void *body, size_t body_size, Pc5Buf *out, size_t max, int *status);

/* A WebSocket (RFC 6455) over TLS: wss://host[:port]/path, checked against the roots like any
 * other address. One binary message is sent whole; a message read is its frames joined (a ping is
 * answered, a close or a text message ends it). Each call holds the network's lock only while it
 * reads or writes, so other requests go on between them. */
typedef struct Pc5Ws Pc5Ws;
Pc5Ws *pc5_ws_open(const char *url, char *error, size_t size);
int pc5_ws_send(Pc5Ws *ws, const void *data, size_t size);
/* 1 a message (in out, at most max bytes), 0 none came within timeout_ms, -1 closed or failed. */
int pc5_ws_recv(Pc5Ws *ws, Pc5Buf *out, size_t max, int timeout_ms);
void pc5_ws_close(Pc5Ws *ws);

/* Random bytes from the TLS's generator, seeded from the console's: 0, or -1. */
int pc5_net_random(void *data, size_t size);

/* For the tests: parse "https://host[:port]/path". */
int pc5_url_split(const char *url, char *host, size_t host_size, uint16_t *port, char *path, size_t path_size);

#endif
