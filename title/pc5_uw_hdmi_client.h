/* SPDX-License-Identifier: MIT */
/* uw_hdmi_client.h -- ask uw-patcher.elf (v3 or later) for a native ultrawide HDMI mode.
 *
 * One header, C99 or C++, no dependency beyond the system's sockets. It works from inside a
 * title's sandbox, because all it needs is a TCP connection to 127.0.0.1:9440.
 *
 *     #include "uw_hdmi_client.h"
 *
 *     if (uw_hdmi_set(3440, 1440, 59.94) == 0) {
 *         ... draw 3440x1440 frames, keep flipping ...
 *         uw_hdmi_restore();
 *     } else {
 *         printf("still 16:9: %s\n", uw_hdmi_last()->line);
 *     }
 *
 * Every call returns 0 or one of UW_HDMI_E_... below; uw_hdmi_last() has the details. A mode
 * change takes about 4.3 s, so call these from a thread that may wait. The state is one per
 * source file that includes this header and is not locked: use it from one thread at a time.
 *
 * Call uw_hdmi_set with your VideoOut port open and keep presenting: the console sends no
 * picture on a new mode when nothing flips. The protocol is in UW-DAEMON-PROTOCOL.md.
 *
 * A program whose sockets are not the POSIX ones defines all of UW_HDMI_SOCKET ...
 * UW_HDMI_POLL before the include. Each must behave as its POSIX namesake does, errno too. */
#ifndef UW_HDMI_CLIENT_H
#define UW_HDMI_CLIENT_H

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>

#ifndef UW_HDMI_PORT
#define UW_HDMI_PORT 9440
#endif
#ifndef UW_HDMI_CONNECT_MS
#define UW_HDMI_CONNECT_MS 500
#endif
#ifndef UW_HDMI_QUERY_MS
#define UW_HDMI_QUERY_MS 3000       /* PING, STATUS, MODES */
#endif
#ifndef UW_HDMI_CHANGE_MS
#define UW_HDMI_CHANGE_MS 14000     /* SET, SET_MODE, RESTORE, QUIT: uw-patcher answers in 10 s at most */
#endif

#ifndef UW_HDMI_SOCKET
#include <fcntl.h>
#include <unistd.h>
#ifdef MSG_NOSIGNAL
#define UW_HDMI_SEND_FLAGS MSG_NOSIGNAL
#else
#define UW_HDMI_SEND_FLAGS 0
#endif
#define UW_HDMI_SOCKET() socket(AF_INET, SOCK_STREAM, 0)
#define UW_HDMI_NONBLOCK(fd) fcntl((fd), F_SETFL, O_NONBLOCK)
#define UW_HDMI_CONNECT(fd, address, length) connect((fd), (address), (length))
#define UW_HDMI_GETSOCKOPT(fd, level, option, value, length) getsockopt((fd), (level), (option), (value), (length))
#define UW_HDMI_SEND(fd, data, size) send((fd), (data), (size), UW_HDMI_SEND_FLAGS)
#define UW_HDMI_RECV(fd, data, size) recv((fd), (data), (size), 0)
#define UW_HDMI_CLOSE(fd) close((fd))
#define UW_HDMI_POLL(item, ms) poll((item), 1, (ms))
#endif

enum {
    UW_HDMI_OK = 0,
    UW_HDMI_E_UNREACHABLE = -1,     /* uw-patcher isn't running (uw_hdmi_last()->error is the errno) */
    UW_HDMI_E_TIMEOUT = -2,         /* connected, but no answer in time: the output may still change */
    UW_HDMI_E_IO = -3,
    UW_HDMI_E_BAD_REPLY = -4,
    UW_HDMI_E_REFUSED = -5          /* an ERR line: uw_hdmi_last()->rc and ->line */
};

typedef struct uw_hdmi_reply {
    int result;                     /* what the call returned */
    int error;                      /* errno of a connection that failed, else 0 */
    unsigned rc;                    /* the console's code; 0xffffffff: it was not asked */
    int proto, patch, ipmi;         /* -1 where the reply has none */
    int mode, prev, active;         /* HDMI mode numbers; -1 where unknown or absent */
    int w, h;
    int hz100;                      /* 5994 is 59.94 Hz */
    char reason[48];                /* of an ERR line */
    char line[384];                 /* the reply as it came, without its newline */
} uw_hdmi_reply;

/* The last call's reply. */
static inline uw_hdmi_reply *uw_hdmi_last(void)
{
    static uw_hdmi_reply last;
    return &last;
}

static inline long uw_hdmi__now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* The text after " key=" in a reply, NULL without it. */
static inline const char *uw_hdmi__field(const char *line, const char *key)
{
    const size_t length = strlen(key);
    const char *at = line;
    while ((at = strchr(at, ' ')) != NULL) {
        at++;
        if (!strncmp(at, key, length) && at[length] == '=') return at + length + 1;
    }
    return NULL;
}

static inline int uw_hdmi__number(const char *line, const char *key)
{
    const char *text = uw_hdmi__field(line, key);
    return text ? (int)strtol(text, NULL, 10) : -1;
}

/* 59.94 as 5994, without strtod: a program's locale may want a comma. */
static inline int uw_hdmi__hz100(const char *text)
{
    int whole = 0, part = 0, digits = 0;
    if (!text) return -1;
    while (*text >= '0' && *text <= '9' && whole < 10000) whole = whole * 10 + (*text++ - '0');
    if (*text == '.')
        for (text++; digits < 2 && *text >= '0' && *text <= '9'; digits++) part = part * 10 + (*text++ - '0');
    if (digits == 1) part *= 10;
    return whole * 100 + part;
}

static inline int uw_hdmi__parse(uw_hdmi_reply *reply)
{
    const char *text;
    const int ok = !strncmp(reply->line, "OK", 2) && (!reply->line[2] || reply->line[2] == ' ');
    if (!ok && strncmp(reply->line, "ERR", 3)) return UW_HDMI_E_BAD_REPLY;
    reply->proto = uw_hdmi__number(reply->line, "proto");
    reply->patch = uw_hdmi__number(reply->line, "patch");
    reply->ipmi = uw_hdmi__number(reply->line, "ipmi");
    reply->mode = uw_hdmi__number(reply->line, "mode");
    reply->prev = uw_hdmi__number(reply->line, "prev");
    reply->active = uw_hdmi__number(reply->line, "active");
    reply->w = uw_hdmi__number(reply->line, "w");
    reply->h = uw_hdmi__number(reply->line, "h");
    reply->hz100 = uw_hdmi__hz100(uw_hdmi__field(reply->line, "hz"));
    if ((text = uw_hdmi__field(reply->line, "rc")) != NULL) reply->rc = (unsigned)strtoul(text, NULL, 16);
    if ((text = uw_hdmi__field(reply->line, "reason")) != NULL) {
        size_t length = strcspn(text, " ");
        if (length >= sizeof(reply->reason)) length = sizeof(reply->reason) - 1;
        memcpy(reply->reason, text, length);
        reply->reason[length] = 0;
    }
    return ok ? UW_HDMI_OK : UW_HDMI_E_REFUSED;
}

/* 1 when fd is ready for events, 0 when the time is up, -1 on an error. */
static inline int uw_hdmi__wait(int fd, short events, long deadline)
{
    for (;;) {
        struct pollfd item;
        const long left = deadline - uw_hdmi__now();
        int got;
        if (left <= 0) return 0;
        item.fd = fd;
        item.events = events;
        item.revents = 0;
        got = UW_HDMI_POLL(&item, (int)left);
        if (got > 0) return 1;
        if (got < 0 && errno != EINTR) return -1;
    }
}

static inline int uw_hdmi__talk(int fd, const char *command, int reply_ms, uw_hdmi_reply *reply)
{
    struct sockaddr_in address;
    long deadline = uw_hdmi__now() + UW_HDMI_CONNECT_MS;
    size_t length = strlen(command), done = 0;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(UW_HDMI_PORT);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (UW_HDMI_NONBLOCK(fd) < 0) {
        reply->error = errno;
        return UW_HDMI_E_UNREACHABLE;
    }
    if (UW_HDMI_CONNECT(fd, (const struct sockaddr *)&address, sizeof(address)) < 0) {
        int failed = 0, ready;
        socklen_t size = sizeof(failed);
        reply->error = errno;
        if (errno != EINPROGRESS && errno != EINTR) return UW_HDMI_E_UNREACHABLE;
        if ((ready = uw_hdmi__wait(fd, POLLOUT, deadline)) <= 0) {
            reply->error = ready ? errno : ETIMEDOUT;
            return UW_HDMI_E_UNREACHABLE;
        }
        if (UW_HDMI_GETSOCKOPT(fd, SOL_SOCKET, SO_ERROR, &failed, &size) < 0) failed = errno;
        reply->error = failed;
        if (failed) return UW_HDMI_E_UNREACHABLE;
    }
    deadline = uw_hdmi__now() + reply_ms;
    while (done < length) {
        const int ready = uw_hdmi__wait(fd, POLLOUT, deadline);
        long sent;
        if (ready <= 0) return ready ? UW_HDMI_E_IO : UW_HDMI_E_TIMEOUT;
        sent = (long)UW_HDMI_SEND(fd, command + done, length - done);
        if (sent < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (sent <= 0) return UW_HDMI_E_IO;
        done += (size_t)sent;
    }
    for (done = 0; done + 1 < sizeof(reply->line);) {
        const int ready = uw_hdmi__wait(fd, POLLIN, deadline);
        char *end;
        long got;
        if (ready <= 0) return ready ? UW_HDMI_E_IO : UW_HDMI_E_TIMEOUT;
        got = (long)UW_HDMI_RECV(fd, reply->line + done, sizeof(reply->line) - 1 - done);
        if (got < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (got <= 0) return UW_HDMI_E_IO;
        done += (size_t)got;
        reply->line[done] = 0;
        if ((end = strchr(reply->line, '\n')) != NULL) {
            *end = 0;
            if (end > reply->line && end[-1] == '\r') end[-1] = 0;
            return uw_hdmi__parse(reply);
        }
    }
    return UW_HDMI_E_BAD_REPLY;
}

/* Sends one command ("STATUS\n") and waits reply_ms at most for its one line. */
static inline int uw_hdmi_request(const char *command, int reply_ms)
{
    uw_hdmi_reply *reply = uw_hdmi_last();
    int fd;

    memset(reply, 0, sizeof(*reply));
    reply->rc = 0xffffffffu;
    reply->proto = reply->patch = reply->ipmi = reply->mode = reply->prev = reply->active = -1;
    reply->w = reply->h = reply->hz100 = -1;
    fd = UW_HDMI_SOCKET();
    if (fd < 0) {
        reply->error = errno;
        return reply->result = UW_HDMI_E_UNREACHABLE;
    }
    reply->result = uw_hdmi__talk(fd, command, reply_ms, reply);
    UW_HDMI_CLOSE(fd);
    return reply->result;
}

/* Is uw-patcher there? uw_hdmi_last()->patch and ->ipmi say whether it can change the mode. */
static inline int uw_hdmi_ping(void) { return uw_hdmi_request("PING\n", UW_HDMI_QUERY_MS); }

/* The mode the console sends now: ->mode, ->w, ->h, ->hz100, and ->prev, the one saved. */
static inline int uw_hdmi_status(void) { return uw_hdmi_request("STATUS\n", UW_HDMI_QUERY_MS); }

/* hz: 59.94 (or 60) and 119.88 (or 120). */
static inline int uw_hdmi_set(int width, int height, double hz)
{
    char command[64];
    const int hz100 = (int)(hz * 100 + 0.5);
    snprintf(command, sizeof(command), "SET %d %d %d.%02d\n", width, height, hz100 / 100, hz100 % 100);
    return uw_hdmi_request(command, UW_HDMI_CHANGE_MS);
}

/* id: one of MODES' numbers (81 is 3440x1440 at 59.94 Hz), or 8 for 1920x1080 at 59.94 Hz. */
static inline int uw_hdmi_set_mode(int id)
{
    char command[32];
    snprintf(command, sizeof(command), "SET_MODE %d\n", id);
    return uw_hdmi_request(command, UW_HDMI_CHANGE_MS);
}

/* Back to the mode from before the first uw_hdmi_set. Nothing changes on a 16:9 output. */
static inline int uw_hdmi_restore(void) { return uw_hdmi_request("RESTORE\n", UW_HDMI_CHANGE_MS); }

#endif /* UW_HDMI_CLIENT_H */
