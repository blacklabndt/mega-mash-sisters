/* The PS4's start (host.c main, as mac_start on macOS): an eboot gets no arguments and starts in
 * /app0, so the game's tree is /data/SSBU - dump/modules (the module images, romfs.cfg, aoc.cfg),
 * dump/fonts, save/, reports/, screenshots/, the *.txt and *.ini settings - and the working
 * folder is that tree, as the port's root is on the other systems. stdout and stderr go to
 * /data/SSBU/ssbu.log (a new one each start; the last one kept as ssbu.old.log). The port's own
 * start (ps4_port_start: the screen opened before any graphics, DXVK's settings) runs first, if
 * it links one in. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "data_directory.h"
#define TREE SSBU_GAME_DATA_DIRECTORY
#ifndef SSBU_START_MARKER
#define SSBU_START_MARKER "/data/ssbu-startup-PPSA99286.log"
#endif

__attribute__((weak)) void ps4_port_start(void);

/* The game's data inside the package, when it was made with it (the SSBU port's build-ssbu.sh
 * SSBU_WITH_DATA=1): /app0/data holds dump/ as the tree has it (romfs.cfg naming /app0/data). */
#define APP_DATA "/app0/data"
static int app_data = -1;
#ifdef SSBU_ROSTER_PROFILE
#define PROFILE TREE "/roster-profile"
#define USER_SAVE "/0123456789abcdeffedcba9876543210/save_data"
static int profile_ready;
static int import_profile_file(const char *leaf, size_t expected) {
    char src[256], dst[256], tmp[272];
    snprintf(src,sizeof src,APP_DATA "/roster-profile/%s",leaf);
    snprintf(dst,sizeof dst,PROFILE USER_SAVE "/%s",leaf);
    snprintf(tmp,sizeof tmp,"%s.import",dst);
    struct stat st;
    if (!stat(dst,&st)) return st.st_size == expected;
    if (errno!=ENOENT || stat(src,&st) || st.st_size!=expected) return 0;
    int in=open(src,O_RDONLY);
    if (in<0) return 0;
    int out=open(tmp,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if (out<0) {close(in);return 0;}
    static unsigned char buf[32768];
    size_t copied=0;
    while (copied<expected) {
        ssize_t n=read(in,buf,sizeof buf);
        if (n<=0 || write(out,buf,n)!=n) break;
        copied+=(size_t)n;
    }
    int ok=copied==expected && fsync(out)==0;
    if (close(out)) ok=0;
    close(in);
    if (ok && !rename(tmp,dst)) return 1;
    unlink(tmp);
    return 0;
}
static void init_roster_profile(void) {
    mkdir(PROFILE,0777);
    mkdir(PROFILE "/0123456789abcdeffedcba9876543210",0777);
    mkdir(PROFILE USER_SAVE,0777);
    mkdir(PROFILE USER_SAVE "/mii",0777);
    mkdir(PROFILE USER_SAVE "/spirits",0777);
    mkdir(PROFILE USER_SAVE "/stage",0777);
    profile_ready=import_profile_file("mii/mii_64.bin",410432)
        && import_profile_file("mii/mii_65.bin",410432)
        && import_profile_file("mii/mii_66.bin",410432)
        && import_profile_file("spirits/spirits_param.bin",1048576)
        && import_profile_file("system_data.bin",5982968);
    fprintf(stderr,"[boot] separate roster profile ready=%d\n",profile_ready);
}
#endif

/* A relative path with its "." and ".." taken out, as text (either slash): the kernel walks ".."
 * only through folders that exist, and the runtime names its folders from dump/modules - the save
 * is dump/modules/../../save/<user> (hle_fs.c), the shader cache dump/modules/../shadercache - so
 * with the game's data in the package, where /data/SSBU/dump/modules need not exist, every save
 * read and write failed: the game started as on its first day each time. */
static void tidy_path(char *out, size_t n, const char *path) {
    size_t len = 0;
    while (*path) {
        const char *end = path;
        while (*end && *end != '/' && *end != '\\') end++;
        size_t part = (size_t)(end - path);
        size_t last = len;
        while (last && out[last - 1] != '/') last--;
        if (part == 2 && path[0] == '.' && path[1] == '.' && len && strcmp(out + last, "..") != 0) {
            len = last ? last - 1 : 0;   /* (back over the last part, and its slash) */
            out[len] = 0;
        } else if (part && !(part == 1 && path[0] == '.') && len + (len ? 1 : 0) + part < n) {
            if (len) out[len++] = '/';
            memcpy(out + len, path, part);
            len += part;
            out[len] = 0;
        }
        path = *end ? end + 1 : end;
    }
    out[len] = 0;
}

/* (ps4_compat.h) a relative path as the tree's: the PS4 resolves no relative path. A file of dump/
 * the package has is read from there; everything else (what is written: caches, saves, logs) is
 * the tree's. */
const char *rt_ps4_path(const char *path) {
    static __thread char bufs[4][1024], tidy[1024];
    static __thread unsigned next;
    if (!path || path[0] == '/') return path;
    char *buf = bufs[next++ % 4];
    tidy[0] = 0;
    tidy_path(tidy, sizeof tidy, path);
    const char *rel = tidy;
#ifdef SSBU_ROSTER_PROFILE
    if (profile_ready && (!strcmp(rel,"save") || !strncmp(rel,"save/",5))) {
        snprintf(buf,sizeof bufs[0],PROFILE "%s",rel+4);
        return buf;
    }
#endif
    if (app_data < 0) {
        struct stat st;
        app_data = stat(APP_DATA "/dump/modules/romfs.cfg", &st) == 0;
    }
    if (app_data && !strncmp(rel, "dump/", 5)) {
        struct stat st;
        snprintf(buf, sizeof bufs[0], APP_DATA "/%s", rel);
        if (stat(buf, &st) == 0) return buf;
    }
    snprintf(buf, sizeof bufs[0], TREE "/%s", rel);
    return buf;
}

void ps4_start(const char **dir, int *options) {
    mkdir(TREE, 0777);
#ifdef SSBU_PS5
    /* Says that the program ran, and why the log could not be opened. */
    int marker = open(SSBU_START_MARKER, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (marker >= 0) {
        static const char entered[] = "Entered game startup\n";
        write(marker, entered, sizeof entered - 1);
        fsync(marker);
    }
#endif
    rename(TREE "/ssbu.log", TREE "/ssbu.old.log");
    int fd = open(TREE "/ssbu.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
#ifdef SSBU_PS5
    int log_error = fd < 0 ? errno : 0;
    if (marker >= 0) {
        char msg[96];
        int len = snprintf(msg, sizeof msg, "Open " TREE "/ssbu.log: errno=%d\n", log_error);
        if (len > 0 && (size_t)len < sizeof msg) write(marker, msg, (size_t)len);
        fsync(marker);
        close(marker);
    }
#endif
#ifdef SSBU_PS5
    /* The native C streams may have been initialized before descriptor
     * redirection. Attach each stream to the title's log explicitly. */
    if (fd >= 0) close(fd);
    static char stdout_lines[4096], stderr_lines[4096];
    if (freopen(TREE "/ssbu.log", "a", stdout)) setvbuf(stdout, stdout_lines, _IOLBF, sizeof stdout_lines);
    if (freopen(TREE "/ssbu.log", "a", stderr)) setvbuf(stderr, stderr_lines, _IOLBF, sizeof stderr_lines);
#else
    if (fd >= 0) {
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        if (fd != STDOUT_FILENO && fd != STDERR_FILENO) close(fd);
    }
    setvbuf(stderr, NULL, _IONBF, 0);
#endif
    if (chdir(TREE)) fprintf(stderr, "[boot] cannot work in %s\n", TREE);
    mkdir(TREE "/save", 0777);
    mkdir(TREE "/dump", 0777);   /* (the shader cache's own files: with the data in the package, nothing else makes it) */
    mkdir(TREE "/reports", 0777);
    mkdir(TREE "/screenshots", 0777);
#ifdef SSBU_ROSTER_PROFILE
    /* A packaged shadercache-new directory shadows directory creation.
       New individual files still resolve to the writable tree. */
    mkdir(TREE "/dump/shadercache-new", 0777);
    init_roster_profile();
#endif
    if (ps4_port_start) ps4_port_start();
    *dir = "dump/modules";
    *options = 1;
}
