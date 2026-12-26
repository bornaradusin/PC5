/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The console's HDMI output for a game whose Resolution is ultrawide (pc5_hdmi.c), asked of
 * uw-patcher.elf on 127.0.0.1:9440: 2560x1080 at 59.94 or 119.88 Hz (modes 80 and 83) and
 * 3440x1440 at 59.94 or 119.88 Hz (modes 81 and 84). Without uw-patcher running, the output
 * stays 16:9. */
#ifndef PC5_HDMI_H
#define PC5_HDMI_H

/* Asks for width x height (2560x1080 or 3440x1440) at 119.88 Hz when hz120, else at 59.94 Hz:
 * 0 when the console sends it, else its error or one of PC5's own (PC5_HDMI_...), the output
 * then as it was. A size that is neither is PC5_HDMI_BAD_MODE, and nothing is asked. RADV looks
 * at the output itself before it draws for it (patches/radv 0020). Call it with the title's
 * VideoOut open. Waits half a second for uw-patcher, and 14 s at most for the mode: a change
 * took 4.3 s on the console. */
int pc5_hdmi_set_ultrawide(int width, int height, int hz120, void (*log)(const char *line));

/* Back to the mode from before, as the game ends, if pc5_hdmi_set_ultrawide was accepted (or
 * was not answered) for any of the ultrawide modes; else nothing. */
void pc5_hdmi_restore(void);

/* The size the console sends now, as uw-patcher reads it, for PC5's own screens (the prospero-win
 * presenter's pw_videoout_ps5_ask): 0 and the size, or one of the errors below, which are
 * ordinary (uw-patcher isn't running) and not logged. Changes nothing; waits a second and a
 * half at most, and without uw-patcher not at all, as the console refuses the connection. */
int pc5_hdmi_output(int *width, int *height);

enum {
    PC5_HDMI_NO_PATCHER = -1,   /* uw-patcher isn't running */
    PC5_HDMI_REFUSED = -2,      /* uw-patcher said no, without an error of the console's */
    PC5_HDMI_NO_ANSWER = -3,    /* the connection broke, or it wasn't uw-patcher's answer */
    PC5_HDMI_TIMEOUT = -4,
    PC5_HDMI_BAD_MODE = -5      /* not an ultrawide size PC5 asks for */
};

#endif
