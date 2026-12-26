#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../ps4/data_directory.h"

int sceSystemServiceHideSplashScreen(void);

static void set_default(const char *key, const char *value) {
    const char *existing = getenv(key);
    if ((!existing || !*existing) && setenv(key, value, 1))
        fprintf(stderr, "[boot] cannot set %s: %s\n", key, strerror(errno));
}

static void cache_directory(const char *key, const char *path) {
    const char *override = getenv(key);
    if (override && *override) path = override;
    struct stat st;
    if ((mkdir(path, 0777) && errno != EEXIST) || stat(path, &st) || !S_ISDIR(st.st_mode) || access(path, 2)) {
        fprintf(stderr, "[boot] %s cache directory is unavailable: %s\n", key, path);
        return;
    }
    set_default(key, path);
    fprintf(stderr, "[boot] %s=%s\n", key, path);
}

void ps4_port_start(void) {
    const char *config = SSBU_GAME_DATA_DIRECTORY "/dxvk.conf";
    fprintf(stderr, "[boot] starting PS5 game runtime\n");
    cache_directory("DXVK_SHADER_CACHE_PATH", SSBU_GAME_DATA_DIRECTORY "/dxvk");
    cache_directory("MESA_SHADER_CACHE_DIR", SSBU_GAME_DATA_DIRECTORY "/mesa");
    set_default("MESA_DISK_CACHE_SINGLE_FILE", "1");
    set_default("DXVK_LOG_PATH", SSBU_GAME_DATA_DIRECTORY);
    set_default("DXVK_CONFIG_FILE", config);
    /* DXVK applies its inline options after its file. A user config must
     * be able to override these defaults. */
    config = getenv("DXVK_CONFIG_FILE");
    if (!config || access(config, 0))
        set_default("DXVK_CONFIG", "dxvk.enableGraphicsPipelineLibrary = True");
#ifdef SSBU_ROSTER_TIMING
    set_default("SSBU_TIMING_ONLY", "1");
#ifdef SSBU_TEST_NO_LUT
    set_default("DXVK_SHADER_CACHE","0");
    fprintf(stderr,"[boot] DXVK_SHADER_CACHE=%s\n",getenv("DXVK_SHADER_CACHE"));
#endif
#endif
    set_default("SSBU_COMPILE_THREADS", "4");
    const char *options = getenv("DXVK_CONFIG");
    const char *workers = getenv("SSBU_COMPILE_THREADS");
    fprintf(stderr, "[boot] DXVK options: %s; shader workers: %s\n",
            options ? options : (config ? config : "automatic"), workers ? workers : "automatic");
    /* Keep the game-level shader cache relative. rt_ps4_path then reads
     * dump/shadercache.pak from /app0 and writes newly compiled shaders
     * into /data/SSBU. */
    fprintf(stderr, "[boot] shader pack: %s\n", rt_ps4_path("dump/shadercache.pak"));
    int rc = sceSystemServiceHideSplashScreen();
    if (rc < 0) fprintf(stderr, "[boot] could not dismiss the splash screen (%#x)\n", (unsigned)rc);
}

/* FindFirstFile matches Win32 '*' and '?' in a single directory entry. */
int ps5_filename_match(const char *pattern, const char *name, int flags) {
    if (flags) return 1;
    const char *star = NULL, *retry = NULL;
    while (*name) {
        if (*pattern == '*') {
            star = ++pattern;
            retry = name;
        } else if (*pattern == '?' || *pattern == *name) {
            ++pattern; ++name;
        } else if (star) {
            pattern = star;
            name = ++retry;
        } else return 1;
    }
    while (*pattern == '*') ++pattern;
    return *pattern != 0;
}

/* Optional filesystem advice, ignored by CreateFile when unsupported. */
int ps5_file_advice(int fd, off_t offset, off_t len, int advice) {
    (void)fd; (void)offset; (void)len; (void)advice;
    return ENOTSUP;
}


