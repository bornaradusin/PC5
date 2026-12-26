/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pc5_hdmi.c against a pretend uw-patcher: what it is asked, what the log says, what is undone. */
#include "pc5_hdmi.h"
#include "pc5_uw_hdmi_client.h"

#include <pthread.h>

static int checks, failed;
#define CHECK(what) do { checks++; if (!(what)) { failed++; \
    printf("tests/test_hdmi.c:%d: %s\n  asked: %s\n  log: %s\n", __LINE__, #what, asked, logged); } } while (0)

static char logged[4096], asked[1024];
static void log_line(const char *line)
{
    snprintf(logged + strlen(logged), sizeof(logged) - strlen(logged), "%s\n", line);
}

/* Answers one connection after the other with these lines; a NULL ends it, "" closes unanswered. */
static const char *const *answers;
static int listener;
static void *patcher(void *unused)
{
    (void)unused;
    for (int i = 0; answers[i]; i++) {
        char line[128];
        const int fd = accept(listener, NULL, NULL);
        const ssize_t got = recv(fd, line, sizeof(line) - 1, 0);
        line[got > 0 ? got : 0] = 0;
        snprintf(asked + strlen(asked), sizeof(asked) - strlen(asked), "%s", line);
        /* in two pieces, as a stream may bring it */
        if (*answers[i]) {
            send(fd, answers[i], 3, MSG_NOSIGNAL);
            send(fd, answers[i] + 3, strlen(answers[i]) - 3, MSG_NOSIGNAL);
        }
        close(fd);
    }
    return NULL;
}
static pthread_t thread;
static void start(const char *const *lines)
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons(UW_HDMI_PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    const int on = 1;
    logged[0] = asked[0] = 0;
    answers = lines;
    listener = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (bind(listener, (struct sockaddr *)&at, sizeof(at)) || listen(listener, 4)) {
        perror("test_hdmi: listen");
        exit(1);
    }
    pthread_create(&thread, NULL, patcher, NULL);
}
static void stop(void)
{
    pthread_join(thread, NULL);
    close(listener);
}

#define PONG "OK PONG proto=1 patch=1 ipmi=1\n"

int main(void)
{
    static const struct { int width, height, hz120; const char *set, *reply, *say; } modes[] = {
        { 2560, 1080, 0, "PING\nSET 2560 1080 59.94\n", "OK mode=80 w=2560 h=1080 hz=59.94 rc=0x0 active=80\n", "uw-patcher OK mode=80 2560x1080@59.94 (" },
        { 2560, 1080, 1, "PING\nSET 2560 1080 119.88\n", "OK mode=83 w=2560 h=1080 hz=119.88 rc=0x0 active=83\n", "uw-patcher OK mode=83 2560x1080@119.88 (" },
        { 3440, 1440, 0, "PING\nSET 3440 1440 59.94\n", "OK mode=81 w=3440 h=1440 hz=59.94 rc=0x0 active=81\n", "uw-patcher OK mode=81 3440x1440@59.94 (" },
        { 3440, 1440, 1, "PING\nSET 3440 1440 119.88\n", "OK mode=84 w=3440 h=1440 hz=119.88 rc=0x0 active=84\n", "uw-patcher OK mode=84 3440x1440@119.88 (" },
    };

    /* No uw-patcher: said at once, and there is nothing to undo. */
    CHECK(pc5_hdmi_set_ultrawide(3440, 1440, 0, log_line) == PC5_HDMI_NO_PATCHER);
    CHECK(strstr(logged, "PC5 HDMI: uw-patcher not reachable on 127.0.0.1:") && strstr(logged, "output stays 16:9"));
    logged[0] = 0;
    pc5_hdmi_restore();
    CHECK(!logged[0]);
    CHECK(pc5_hdmi_set_ultrawide(3840, 1600, 0, log_line) == PC5_HDMI_BAD_MODE);

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        start((const char *const[]){ PONG, modes[i].reply, NULL });
        CHECK(!pc5_hdmi_set_ultrawide(modes[i].width, modes[i].height, modes[i].hz120, log_line));
        stop();
        CHECK(!strcmp(asked, modes[i].set) && strstr(logged, modes[i].say) && strstr(logged, "patch=1 ipmi=1"));
        start((const char *const[]){ "OK mode=47 rc=0x0\n", NULL });
        pc5_hdmi_restore();
        stop();
        CHECK(!strcmp(asked, "RESTORE\n") && strstr(logged, "PC5 HDMI: 16:9 again, uw-patcher OK mode=47 rc=0x0"));
        logged[0] = 0;
        pc5_hdmi_restore();     /* once */
        CHECK(!logged[0]);
    }

    /* Refused: the console's own error where there is one, the whole line in the log. */
    start((const char *const[]){ PONG, "ERR rc=0x802a000b reason=console_refused active=47\n", PONG, "ERR rc=0x0 reason=not_applied active=8\n",
                                 PONG, "ERR rc=0xffffffff reason=patch_not_applied\n", NULL });
    CHECK(pc5_hdmi_set_ultrawide(3440, 1440, 1, log_line) == (int)0x802a000b);
    CHECK(pc5_hdmi_set_ultrawide(3440, 1440, 0, log_line) == PC5_HDMI_REFUSED);
    CHECK(pc5_hdmi_set_ultrawide(3440, 1440, 0, log_line) == PC5_HDMI_REFUSED);
    stop();
    CHECK(strstr(logged, "uw-patcher ERR rc=0x802a000b reason=console_refused active=47") && strstr(logged, "reason=not_applied active=8"));
    logged[0] = 0;
    pc5_hdmi_restore();
    CHECK(!logged[0]);

    /* The connection breaks after SET, or something else has the port. */
    start((const char *const[]){ PONG, "", "OK mode=47 rc=0x0\n", "HTTP/1.1 400 Bad Request\r\n\r\n", NULL });
    CHECK(pc5_hdmi_set_ultrawide(2560, 1080, 0, log_line) == PC5_HDMI_NO_ANSWER);
    pc5_hdmi_restore();
    CHECK(strstr(asked, "RESTORE\n") && strstr(logged, "16:9 again"));
    CHECK(pc5_hdmi_set_ultrawide(2560, 1080, 0, log_line) == PC5_HDMI_NO_ANSWER && strstr(logged, "can't be read"));
    stop();

    /* What the console sends now, for PC5's own screens: nothing changes, and nothing is logged. */
    {
        int width = 1, height = 1;
        logged[0] = 0;
        CHECK(pc5_hdmi_output(&width, &height) == PC5_HDMI_NO_PATCHER && !width && !height);
        start((const char *const[]){ "OK proto=1 patch=1 ipmi=1 mode=81 prev=47 w=3440 h=1440 hz=59.94 site=eb0c\n",
                                     "OK proto=1 patch=1 ipmi=1 mode=200 prev=-1 w=0 h=0 hz=0\n",
                                     "ERR rc=0xffffffff reason=busy\n", "", NULL });
        CHECK(!pc5_hdmi_output(&width, &height) && width == 3440 && height == 1440);
        CHECK(pc5_hdmi_output(&width, &height) == PC5_HDMI_NO_ANSWER && !width);
        CHECK(pc5_hdmi_output(&width, &height) == PC5_HDMI_NO_ANSWER && !width);
        CHECK(pc5_hdmi_output(&width, &height) == PC5_HDMI_NO_ANSWER && !width);
        stop();
        CHECK(!strcmp(asked, "STATUS\nSTATUS\nSTATUS\nSTATUS\n") && !logged[0]);
        pc5_hdmi_restore();     /* nothing to undo */
        CHECK(!logged[0]);
    }

    printf("test_hdmi: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
