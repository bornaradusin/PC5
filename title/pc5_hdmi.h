/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The console's HDMI output for a game whose Resolution is ultrawide (pc5_hdmi_ps5.c),
 * asked of libSceAvSetting: 2560x1080 at 59.94 or 119.88 Hz (modes 80 and 83) and
 * 3440x1440 at 59.94 or 119.88 Hz (modes 81 and 84). */
#ifndef PC5_HDMI_H
#define PC5_HDMI_H

/* Asks for width x height (2560x1080 or 3440x1440) at 119.88 Hz when hz120, else at 59.94 Hz:
 * 0 when the console accepted, else its error or one of PC5's own (PC5_HDMI_...), the output
 * then as it was. A size that is neither is PC5_HDMI_BAD_MODE, and nothing is asked. Accepted
 * is not applied: the console also answers 0 and sends its 16:9 mode where it holds that the
 * monitor doesn't take this one; RADV looks at the output before it draws for it
 * (patches/radv 0020). Call it with the title's VideoOut open. Waits PC5_HDMI_WAIT_MS at most
 * for each request. */
int pc5_hdmi_set_ultrawide(int width, int height, int hz120, void (*log)(const char *line));

/* Back to 1920x1080 at 59.94 Hz, as the game ends, if pc5_hdmi_set_ultrawide was accepted for
 * any of the ultrawide modes; else nothing. */
void pc5_hdmi_restore(void);

enum {
    PC5_HDMI_NO_LIBRARY = -1,   /* libSceIpmi or libSceAvSetting didn't load */
    PC5_HDMI_NO_SYMBOL = -2,
    PC5_HDMI_NO_THREAD = -3,
    PC5_HDMI_TIMEOUT = -4,
    PC5_HDMI_BAD_MODE = -5,     /* not an ultrawide size PC5 asks for */
    PC5_HDMI_WAIT_MS = 10000    /* a mode change took 4.3 s on the console */
};

#endif
