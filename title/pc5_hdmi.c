/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The console's HDMI mode for an ultrawide monitor (pc5_hdmi.h). PC5 can't ask the console
 * itself: libSceIpmi, which the console's AV service is reached through, doesn't load in a
 * title (0x80020063, its SDK version). uw-patcher.elf, a payload with a process of its own,
 * asks instead: a line of text each way on 127.0.0.1:9440 (pc5_uw_hdmi_client.h, the client
 * uw-patcher has for every homebrew, as it is). */
#include "pc5_hdmi.h"

#ifdef PW_PC5
#include <errno.h>
#include <fcntl.h>
#include "ps5log_ps5_net.h"
int *sceNetErrnoLoc(void);
int sceNetRecv(int socket, void *data, size_t size, int flags);

/* The title's sockets are sceNet's, as everywhere in PC5. */
static long hdmi_receive(int fd, void *data, size_t size)
{
    const int got = sceNetRecv(fd, data, size, 0);
    if (got >= 0) return got;
    if (sceNetErrnoLoc()) errno = *sceNetErrnoLoc();
    return -1;
}
#define UW_HDMI_SOCKET() ps5log_ps5_socket(AF_INET, SOCK_STREAM, 0)
#define UW_HDMI_NONBLOCK(fd) ps5log_ps5_fcntl((fd), F_SETFL, O_NONBLOCK)
#define UW_HDMI_CONNECT(fd, address, length) ps5log_ps5_connect((fd), (address), (length))
#define UW_HDMI_GETSOCKOPT(fd, level, option, value, length) ps5log_ps5_getsockopt((fd), (level), (option), (value), (length))
#define UW_HDMI_SEND(fd, data, size) ps5log_ps5_send((fd), (data), (size), 0)
#define UW_HDMI_RECV(fd, data, size) hdmi_receive((fd), (data), (size))
#define UW_HDMI_CLOSE(fd) ps5log_ps5_close((fd))
#define UW_HDMI_POLL(item, ms) ps5log_ps5_poll((item), 1, (ms))
#endif
#include "pc5_uw_hdmi_client.h"

#include <stdarg.h>
#include <stdio.h>

#define TEXT_OF(number) #number
#define TEXT(number) TEXT_OF(number)
#define PORT_TEXT TEXT(UW_HDMI_PORT)

static struct {
    void (*log)(const char *line);
    int asked;                  /* an ultrawide mode was accepted, or may have been: undone at the end */
} hdmi;

__attribute__((format(printf, 1, 2))) static void hdmi_say(const char *format, ...)
{
    char line[512];
    va_list arguments;
    if (!hdmi.log) return;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    hdmi.log(line);
}

/* Says why a request got no OK line, and what pc5_hdmi_set_ultrawide returns for it. */
static int hdmi_failed(const char *what, int result)
{
    const uw_hdmi_reply *reply = uw_hdmi_last();
    switch (result) {
    case UW_HDMI_E_UNREACHABLE:
        hdmi_say("PC5 HDMI: uw-patcher not reachable on 127.0.0.1:" PORT_TEXT " (errno=%d): output stays 16:9",
                 reply->error);
        return PC5_HDMI_NO_PATCHER;
    case UW_HDMI_E_REFUSED:
        hdmi_say("PC5 HDMI: uw-patcher %s", reply->line);
        /* Accepted by the console but not sent (rc=0x0) is refused too. */
        return reply->rc && reply->rc != 0xffffffffu ? (int)reply->rc : PC5_HDMI_REFUSED;
    case UW_HDMI_E_TIMEOUT:
        hdmi_say("PC5 HDMI: uw-patcher didn't answer %s in time", what);
        return PC5_HDMI_TIMEOUT;
    default:
        hdmi_say("PC5 HDMI: uw-patcher's answer to %s can't be read (%d, \"%s\")", what, result, reply->line);
        return PC5_HDMI_NO_ANSWER;
    }
}

int pc5_hdmi_set_ultrawide(int width, int height, int hz120, void (*log)(const char *line))
{
    const uw_hdmi_reply *reply = uw_hdmi_last();
    int result;

    hdmi.log = log;
    if (!(width == 2560 && height == 1080) && !(width == 3440 && height == 1440)) {
        hdmi_say("PC5 HDMI: %dx%d is not an ultrawide mode PC5 asks for", width, height);
        return PC5_HDMI_BAD_MODE;
    }
    /* Its state goes to the log first: whether the patch is in and the AV service answers. */
    if ((result = uw_hdmi_ping()) != UW_HDMI_OK) return hdmi_failed("PING", result);
    hdmi_say("PC5 HDMI: uw-patcher %s", reply->line);
    result = uw_hdmi_set(width, height, hz120 ? 119.88 : 59.94);
    if (result != UW_HDMI_OK) {
        /* No answer: the mode may still come, so the end of the game puts 16:9 back. */
        if (result != UW_HDMI_E_REFUSED && result != UW_HDMI_E_UNREACHABLE) hdmi.asked = 1;
        return hdmi_failed("SET", result);
    }
    hdmi.asked = 1;
    hdmi_say("PC5 HDMI: uw-patcher OK mode=%d %dx%d@%d.%02d (%s)", reply->mode, reply->w, reply->h, reply->hz100 / 100,
             reply->hz100 % 100, reply->line);
    return 0;
}

int pc5_hdmi_output(int *width, int *height)
{
    const uw_hdmi_reply *reply = uw_hdmi_last();
    const int result = uw_hdmi_request("STATUS\n", 1000);

    *width = *height = 0;
    if (result == UW_HDMI_E_UNREACHABLE) return PC5_HDMI_NO_PATCHER;
    if (result == UW_HDMI_E_TIMEOUT) return PC5_HDMI_TIMEOUT;
    /* 0x0 is a mode uw-patcher has no name for. */
    if (result != UW_HDMI_OK || reply->w <= 0 || reply->h <= 0) return PC5_HDMI_NO_ANSWER;
    *width = reply->w;
    *height = reply->h;
    return 0;
}

void pc5_hdmi_restore(void)
{
    int result;

    if (!hdmi.asked) return;
    hdmi.asked = 0;
    result = uw_hdmi_restore();
    if (result == UW_HDMI_OK) hdmi_say("PC5 HDMI: 16:9 again, uw-patcher %s", uw_hdmi_last()->line);
    else (void)hdmi_failed("RESTORE", result);
}
