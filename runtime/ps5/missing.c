/* Functions the merged runtime calls that neither the PS5's libraries nor the port's window layer have. */
#include <errno.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

/* gpu_window.h, for --warm-shaders: SDL's video system elsewhere, nothing to start here. 1: started. */
int rt_video_init(void) { return 1; }

/* host.c, before the renderer: Mesa's cache folder on a Linux desktop. The port's RADV keeps none there. */
void gfx_mesa_cache_early(void) {}

/* As POSIX has it: the error is returned, not set in errno. */
int clock_nanosleep(clockid_t clock, int flags, const struct timespec *want, struct timespec *left) {
    struct timespec wait = *want;
    if (!(flags & TIMER_ABSTIME)) return nanosleep(&wait, left) ? errno : 0;
    for (;;) {
        struct timespec now;
        if (clock_gettime(clock, &now)) return errno;
        wait.tv_sec = want->tv_sec - now.tv_sec;
        wait.tv_nsec = want->tv_nsec - now.tv_nsec;
        if (wait.tv_nsec < 0) wait.tv_nsec += 1000000000, wait.tv_sec--;
        if (wait.tv_sec < 0 || (!wait.tv_sec && !wait.tv_nsec)) return 0;
        if (nanosleep(&wait, NULL)) return errno;
    }
}

/* REVIEW: no file is ever found. */
int glob(const char *pattern, int flags, int (*failed)(const char *, int), glob_t *found) {
    (void)pattern, (void)flags, (void)failed;
    found->gl_pathc = 0;
    found->gl_pathv = NULL;
    return GLOB_NOMATCH;
}
void globfree(glob_t *found) { found->gl_pathc = 0; found->gl_pathv = NULL; }

/* REVIEW: hard links are refused; what the callers do then was not tested. */
int link(const char *from, const char *to) {
    (void)from, (void)to;
    errno = EOPNOTSUPP;
    return -1;
}

/* The next four are in the SDK's stub libraries, but no build that has run on a console imported them. Made here
 * from functions that such builds did import, so that the loader is not asked for them. */
long long atoll(const char *s) { return strtoll(s, NULL, 10); }
double hypot(double x, double y) { return __builtin_sqrt(x * x + y * y); }   /* (gpu_menu.c: stick positions) */
int fgetc(FILE *f) {
    unsigned char c;
    return (fread)(&c, 1, 1, f) == 1 ? c : EOF;
}
/* Only the netplay links wait with it (net_region.c, net_relay.c, hle_rb_link.c), and netplay is off (ps5/entry.c):
 * it fails. Turning netplay on needs the console's own. */
int select(int n, fd_set *readable, fd_set *writable, fd_set *failed, struct timeval *wait) {
    (void)n, (void)readable, (void)writable, (void)failed, (void)wait;
    errno = ENOSYS;
    return -1;
}
