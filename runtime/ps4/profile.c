/* The sampling profiler on the PS4: the port's (port/ps4_profile.cpp in the SSBU repo), which samples
 * the game's own threads for a few seconds and writes /data/SSBU/profiles/profile_<n>.txt (its
 * addresses named on the PC: scripts/profile.py). Started by F6's callers (L3+R3: pad.c) and, here,
 * when the frame rate drops: under 30 frames a second for two seconds in a row starts one (one a
 * half minute at most, six a run), and one is taken a minute after the first frame for comparison.
 * SSBU_AUTO_PROFILE=0: only L3+R3 (the SSBU port's default since v00.15: v00.13's 409 s freeze and
 * v00.14's crash both came during or just after one). The freeze reports' thread stacks: every
 * guest thread's, walked from its own registers (kernel.c, host.c). */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "../debug_profile.h"

_Bool ps4_profile_start(double seconds, const char *reason);   /* port/ps4_profile.cpp */
int ps4_profile_running(void);
void kernel_thread_stacks(void (*line)(const char *text));     /* kernel.c */

void profile_start(double seconds) {
    if (!ps4_profile_start(seconds, "asked for (L3+R3)")) fprintf(stderr, "[profile] one is running already\n");
    else fprintf(stderr, "[profile] sampling for %.0f s (asked for)\n", seconds);
}
int profile_running(void) { return ps4_profile_running(); }
int profile_dump_threads(void (*line)(const char *text)) {
    kernel_thread_stacks(line);
    return 1;
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* (gpu_d3d11.c, at each present) */
void hitch_present(void) {
    static int on = -1, slow_windows, taken, baseline_done;
    static double first, window, last_profile = -1e9;
    static unsigned frames;
    if (on < 0) {
        const char *v = getenv("SSBU_AUTO_PROFILE");
        on = !v || atoi(v) != 0;
    }
    if (!on) return;
    double t = now_s();
    if (!first) first = window = t;
    frames++;
    if (t - window < 1.0) return;
    double fps = frames / (t - window);
    frames = 0;
    window = t;
    slow_windows = fps < 30.0 ? slow_windows + 1 : 0;
    char reason[96];
    if (slow_windows >= 2 && taken < 6 && t - last_profile >= 30.0) {
        snprintf(reason, sizeof reason, "slow: %.1f frames a second, %.0f s after the first frame", fps, t - first);
    } else if (!baseline_done && t - first >= 60.0 && fps >= 30.0) {
        snprintf(reason, sizeof reason, "for comparison: %.1f frames a second, %.0f s after the first frame", fps, t - first);
        baseline_done = 1;
    } else {
        return;
    }
    if (ps4_profile_start(5.0, reason)) {
        taken++;
        last_profile = t;
        slow_windows = 0;
        fprintf(stderr, "[profile] sampling for 5 s (%s)\n", reason);
    }
}
