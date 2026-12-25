/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The console's HDMI mode for an ultrawide monitor (pc5_hdmi.h). libSceAvSetting's calls go
 * to the console's AV service, which can take seconds or not answer: they run on a thread of
 * their own, and the game starts without them when they take too long. */
#include "pc5_hdmi.h"

#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int32_t sceKernelLoadStartModule(const char *path, size_t argc, const void *argv, uint32_t flags, const void *option,
                                 int *result);
int sceKernelDlsym(int32_t handle, const char *symbol, void **address);

/* What sceAvControlChangeOutputMode takes for the picture: 0xff is any. */
typedef struct HdmiVideo {
    uint32_t encoding, range, colorimetry, depth;
    uint32_t refresh, resolution;
    uint32_t content, aspect;
    uint32_t reserved[4];       /* all ones, or the service refuses it */
} HdmiVideo;
_Static_assert(sizeof(HdmiVideo) == 0x30, "the service's video request is 0x30 bytes");
_Static_assert(offsetof(HdmiVideo, refresh) == 0x10 && offsetof(HdmiVideo, aspect) == 0x1c, "and its fields' places");

/* The service's resolution and refresh codes (SceSysAvControl's encoder): res 0x10 is
 * 2560x1080 (mode 80 at ref 3, mode 83 at ref 0xd), res 0x11 is 3440x1440 (mode 81 at ref 3,
 * mode 84 at ref 0xd); aspect 3 is 21:9, which res 0x10 and 0x11 need to be matched. */
enum { HDMI_ANY = 0xff, HDMI_PRIMARY = 0x7000, HDMI_REFRESH_5994 = 3, HDMI_REFRESH_11988 = 0x0d,
       HDMI_1920X1080 = 0x0b, HDMI_2560X1080 = 0x10, HDMI_3440X1440 = 0x11,
       HDMI_ASPECT_21_9 = 3, HDMI_STACK = 1 << 20 };

/* A request's thread: running until it is done, or until nobody waits for it any more. */
enum { HDMI_RUNNING, HDMI_DONE, HDMI_ABANDONED };
typedef struct HdmiRequest {
    int state, result, restore, finished;
    uint32_t resolution, refresh;
    int width, height, hz120;
} HdmiRequest;

static struct {
    void (*log)(const char *line);
    int (*init)(void);
    int (*change)(uint64_t device, const void *audio, const void *video, uint64_t options);
    int accepted;
    int started;                /* a request's thread was started and may still be in the service */
} hdmi;
/* Static: a thread given up on still has its own. */
static HdmiRequest hdmi_ask = { .finished = 1 }, hdmi_back = { .restore = 1, .finished = 1 };

static void hdmi_say(const char *format, ...)
{
    char line[200];
    va_list arguments;
    if (!hdmi.log) return;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    hdmi.log(line);
}

static int hdmi_change(uint32_t resolution, uint32_t refresh, uint32_t aspect)
{
    const HdmiVideo video = { .encoding = HDMI_ANY, .range = HDMI_ANY, .colorimetry = HDMI_ANY, .depth = HDMI_ANY,
                              .refresh = refresh, .resolution = resolution, .content = HDMI_ANY,
                              .aspect = aspect, .reserved = { ~0u, ~0u, ~0u, ~0u } };
    return hdmi.change(HDMI_PRIMARY, NULL, &video, 0);
}

static int hdmi_find(void)
{
    void *init = NULL, *change = NULL;
    int result = 0;
    int32_t ipmi, setting;

    if (hdmi.change) return 0;
    /* First: libSceAvSetting's imports from it are bound as that one loads, and its first call
     * would crash without them. */
    ipmi = sceKernelLoadStartModule("/system/common/lib/libSceIpmi.sprx", 0, NULL, 0, NULL, &result);
    if (ipmi < 0) {
        hdmi_say("PC5 HDMI: libSceIpmi didn't load (0x%08x)", (unsigned)ipmi);
        return PC5_HDMI_NO_LIBRARY;
    }
    setting = sceKernelLoadStartModule("/system/common/lib/libSceAvSetting.sprx", 0, NULL, 0, NULL, &result);
    if (setting < 0) {
        hdmi_say("PC5 HDMI: libSceAvSetting didn't load (0x%08x)", (unsigned)setting);
        return PC5_HDMI_NO_LIBRARY;
    }
    if (sceKernelDlsym(setting, "sceAvSettingInit", &init) || sceKernelDlsym(setting, "sceAvControlChangeOutputMode", &change) ||
        !init || !change) {
        hdmi_say("PC5 HDMI: libSceAvSetting has no sceAvSettingInit or sceAvControlChangeOutputMode");
        return PC5_HDMI_NO_SYMBOL;
    }
    hdmi.init = (int (*)(void))(uintptr_t)init;
    hdmi.change = (int (*)(uint64_t, const void *, const void *, uint64_t))(uintptr_t)change;
    return 0;
}

static int hdmi_ask_ultrawide(const HdmiRequest *request)
{
    int rc = hdmi_find();
    if (rc) return rc;
    if ((rc = hdmi.init()) != 0) {
        hdmi_say("PC5 HDMI: sceAvSettingInit failed (0x%08x)", (unsigned)rc);
        return rc;
    }
    /* Nobody waits any more: the game has started for 16:9. */
    if (__atomic_load_n(&request->state, __ATOMIC_ACQUIRE) != HDMI_RUNNING) return PC5_HDMI_TIMEOUT;
    return hdmi_change(request->resolution, request->refresh, HDMI_ASPECT_21_9);
}

static void *hdmi_thread(void *data)
{
    HdmiRequest *request = data;
    int running = HDMI_RUNNING;

    request->result = request->restore ? hdmi_change(HDMI_1920X1080, HDMI_REFRESH_5994, HDMI_ANY)
                                       : hdmi_ask_ultrawide(request);
    if (!__atomic_compare_exchange_n(&request->state, &running, HDMI_DONE, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) &&
        !request->restore && request->result == 0) {
        /* Accepted too late: the game draws for 16:9. */
        const int rc = hdmi_change(HDMI_1920X1080, HDMI_REFRESH_5994, HDMI_ANY);
        hdmi_say("PC5 HDMI: %dx%d@%s accepted too late, 1920x1080 again (0x%08x)", request->width, request->height,
                 request->hz120 ? "119.88" : "59.94", (unsigned)rc);
    }
    __atomic_store_n(&request->finished, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* A request nobody waited for any more may still be in the service: the next one waits for
 * its thread to end, PC5_HDMI_WAIT_MS at most, so two changes never overlap. */
static int hdmi_settle(void)
{
    if (!hdmi.started) return 0;
    for (int waited = 0; waited < PC5_HDMI_WAIT_MS; waited += 10) {
        if (__atomic_load_n(&hdmi_ask.finished, __ATOMIC_ACQUIRE) && __atomic_load_n(&hdmi_back.finished, __ATOMIC_ACQUIRE))
            return 0;
        usleep(10000);
    }
    return PC5_HDMI_TIMEOUT;
}

static int hdmi_run(HdmiRequest *request)
{
    pthread_attr_t attributes;
    pthread_t thread;
    int running = HDMI_RUNNING, rc;

    if ((rc = hdmi_settle()) != 0) return rc;
    __atomic_store_n(&request->state, HDMI_RUNNING, __ATOMIC_RELEASE);
    __atomic_store_n(&request->finished, 0, __ATOMIC_RELEASE);
    if (pthread_attr_init(&attributes)) return PC5_HDMI_NO_THREAD;
    pthread_attr_setstacksize(&attributes, HDMI_STACK);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    rc = pthread_create(&thread, &attributes, hdmi_thread, request);
    pthread_attr_destroy(&attributes);
    if (rc) {
        __atomic_store_n(&request->finished, 1, __ATOMIC_RELEASE);
        return PC5_HDMI_NO_THREAD;
    }
    hdmi.started = 1;
    for (int waited = 0; waited < PC5_HDMI_WAIT_MS; waited += 10) {
        if (__atomic_load_n(&request->state, __ATOMIC_ACQUIRE) == HDMI_DONE) return request->result;
        usleep(10000);
    }
    /* Done in this very moment counts. */
    if (!__atomic_compare_exchange_n(&request->state, &running, HDMI_ABANDONED, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return request->result;
    return PC5_HDMI_TIMEOUT;
}

int pc5_hdmi_set_ultrawide(int width, int height, int hz120, void (*log)(const char *line))
{
    uint32_t resolution;
    int rc;

    hdmi.log = log;
    if (width == 2560 && height == 1080) resolution = HDMI_2560X1080;
    else if (width == 3440 && height == 1440) resolution = HDMI_3440X1440;
    else {
        hdmi_say("PC5 HDMI: %dx%d is not an ultrawide mode PC5 asks for", width, height);
        return PC5_HDMI_BAD_MODE;
    }
    hdmi_ask.resolution = resolution;
    hdmi_ask.refresh = hz120 ? HDMI_REFRESH_11988 : HDMI_REFRESH_5994;
    hdmi_ask.width = width;
    hdmi_ask.height = height;
    hdmi_ask.hz120 = hz120 != 0;
    rc = hdmi_run(&hdmi_ask);
    if (rc == 0) hdmi.accepted = 1;
    hdmi_say("PC5 HDMI %dx%d@%s %s rc=0x%08x", width, height, hz120 ? "119.88" : "59.94",
             rc == 0 ? "accepted" : "refused", (unsigned)rc);
    return rc;
}

void pc5_hdmi_restore(void)
{
    int rc;

    if (!hdmi.accepted) return;
    hdmi.accepted = 0;
    rc = hdmi_run(&hdmi_back);
    hdmi_say("PC5 HDMI: 1920x1080 at 59.94 Hz again rc=0x%08x", (unsigned)rc);
}
