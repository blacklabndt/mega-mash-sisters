// SPDX-License-Identifier: GPL-3.0-or-later
/* PS5: the sizes the game can draw at (display.ini "resolution"; the settings menu's Resolution row; SSBU_RESOLUTION and the
 * hands-free test's RESOLUTION= for one run). The output is 3840x2160 whatever is chosen; a smaller picture is scaled to it.
 * The first entry is the default. The older key, render_scale, is not read for this: a display.ini written before this
 * key was there (render_scale = 1, 0.85 ... 0.5) comes up at 3840x2160, as it did then. No runtime header is needed here. */
#ifndef PS5_RESOLUTION_H
#define PS5_RESOLUTION_H
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct Ps5Resolution { unsigned w, h; const char *value, *name; } Ps5Resolution;
enum { PS5_RESOLUTIONS = 3, PS5_RESOLUTION_4K = 0 };
static const Ps5Resolution PS5_RESOLUTION[PS5_RESOLUTIONS] = {
    {3840, 2160, "2160", "3840 x 2160"},
    {2560, 1440, "1440", "2560 x 1440"},
    {1920, 1080, "1080", "1920 x 1080"},
};

/* "2160", "1440" or "1080", or with the width ("2560x1440"); -1 for anything else */
static inline int ps5_resolution_parse(const char *v) {
    char full[16];
    for (int i = 0; v && i < PS5_RESOLUTIONS; i++) {
        snprintf(full, sizeof full, "%ux%u", PS5_RESOLUTION[i].w, PS5_RESOLUTION[i].h);
        if (!strcmp(v, PS5_RESOLUTION[i].value) || !strcmp(v, full)) return i;
    }
    return -1;
}
/* the next one (dir > 0) or the one before, round */
static inline int ps5_resolution_step(int i, int dir) {
    return ((i + dir) % PS5_RESOLUTIONS + PS5_RESOLUTIONS) % PS5_RESOLUTIONS;
}
/* how many times the game's own 1920x1080 */
static inline float ps5_resolution_scale(int i) { return (float)PS5_RESOLUTION[i].h / 1080.0f; }

/* What the log says of a w x h picture on an out_w x out_h output; FSR 1's modes are named by their ratio per axis. */
static inline void ps5_resolution_scaling(char *out, size_t size, unsigned w, unsigned h, unsigned out_w, unsigned out_h, int fsr, float sharpness) {
    float ratio = h ? (float)out_h / (float)h : 0;
    if (w == out_w && h == out_h) snprintf(out, size, "none");
    else if (w > out_w || h > out_h) snprintf(out, size, "shrunk");
    else if (!fsr) snprintf(out, size, "bilinear (%.2fx)", ratio);
    else snprintf(out, size, "FSR 1 (%s%.2fx, sharpness %.1f)",
                  fabsf(ratio - 1.5f) < 0.01f ? "quality, " : fabsf(ratio - 2.0f) < 0.01f ? "performance, " : "", ratio, sharpness);
}
#endif
