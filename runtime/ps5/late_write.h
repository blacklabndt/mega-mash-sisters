// SPDX-License-Identifier: GPL-3.0-or-later
/* Small files' writes kept off the threads that draw and load (part of gpu_d3d11.c, PS5).
 *
 * After a few thousand small writes in one process the console takes 0.5-1 s for each further one, whatever its size. The
 * driver's shader cache makes two for every entry and holds, meanwhile, the lock that a shader's load takes: a load behind
 * one waited 1.9 s, and the picture with it. So here the driver's entries stay in memory - a load finds them there - and a
 * thread writes them together, one write to each of the cache's two files, every 10 s (60 s in a fight) or 4 MB. The files
 * are append-only by design: the driver reads what others appended the next time it misses a key.
 * The list of used programs (gpu_d3d11.c used_note) goes the same way; DXVK's own cache does in ps5/dxvk.
 * What was gathered in the last seconds before the game is closed is not kept: it is made again when next needed.
 * SSBU_LATE_WRITE=0: every entry written at once, as before.
 *
 * And the time that open, write, pwrite, rename and fsync take, by folder ([io-time], said for a second with a call of 50 ms
 * and more; SSBU_IO_TIME=1: for every second with a call), the slow ones by name ([io-slow]). Called through the link's
 * --wrap; what the system's own library writes for a FILE is not seen here. All is said by the thread below: the log's
 * writer goes through the same calls. */
#ifndef PS5_LATE_WRITE_H
#define PS5_LATE_WRITE_H
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <unistd.h>

int game_battle_on(void);   /* hle_fight_test.c */

static int late_on(void) {
    static int on = -1;
    if (on < 0) { const char *set = getenv("SSBU_LATE_WRITE"); on = !(set && *set == '0'); }
    return on;
}

/* ---- the time of the calls -------------------------------------------------------------- */
int __real_open(const char *path, int flags, ...);
ssize_t __real_write(int fd, const void *data, size_t size);
ssize_t __real_pwrite(int fd, const void *data, size_t size, off_t at);
int __real_rename(const char *from, const char *to);
int __real_fsync(int fd);

enum { IO_MESA, IO_DXVK, IO_DUMP, IO_CONFIG, IO_SAVE, IO_OTHER, IO_FOLDERS };
#define IO_FDS 1024
#define IO_SLOW_NS 50000000ull
static struct { char path[96]; int folder; } io_file[IO_FDS];   /* (of descriptors opened for writing) */
static struct { u64 calls, bytes, ns, worst; } io_sum[IO_FOLDERS];
static struct { const char *what; char path[96]; u64 ns, bytes; u32 thread; } io_slow[16];
static u32 io_slow_next;
static SRWLOCK io_lock = SRWLOCK_INIT;

static int io_folder(const char *path) {
    static const char *const PARTS[IO_OTHER] = {"/mesa/", "/dxvk/", "/dump/", "/config/", "/save/"};
    for (int i = 0; i < IO_OTHER; i++) if (path && strstr(path, PARTS[i])) return i;
    return IO_OTHER;
}
static void io_note(const char *what, const char *path, int folder, u64 bytes, u64 t0) {
    u64 ns = rt_clock_ns() - t0;
    AcquireSRWLockExclusive(&io_lock);
    io_sum[folder].calls++;
    io_sum[folder].bytes += bytes;
    io_sum[folder].ns += ns;
    if (ns > io_sum[folder].worst) io_sum[folder].worst = ns;
    if (ns >= IO_SLOW_NS && io_slow_next < 16) {
        size_t n = path ? strlen(path) : 0;
        io_slow[io_slow_next].what = what;
        snprintf(io_slow[io_slow_next].path, sizeof io_slow[0].path, "%s", !path ? "?" : n > 95 ? path + n - 95 : path);
        io_slow[io_slow_next].ns = ns;
        io_slow[io_slow_next].bytes = bytes;
        io_slow[io_slow_next++].thread = (u32)GetCurrentThreadId();
    }
    ReleaseSRWLockExclusive(&io_lock);
}
int __wrap_open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
    va_end(ap);
    if ((flags & O_ACCMODE) == O_RDONLY) return __real_open(path, flags, mode);
    u64 t0 = rt_clock_ns();
    int fd = __real_open(path, flags, mode), err = errno, folder = io_folder(path);
    if (fd >= 0 && fd < IO_FDS) {
        size_t n = strlen(path);
        snprintf(io_file[fd].path, sizeof io_file[fd].path, "%s", n > 95 ? path + n - 95 : path);
        io_file[fd].folder = folder;
    }
    io_note("open", path, folder, 0, t0);
    errno = err;
    return fd;
}
static void io_fd_note(const char *what, int fd, ssize_t done, u64 t0) {
    int known = fd >= 0 && fd < IO_FDS && io_file[fd].path[0], err = errno;
    io_note(what, known ? io_file[fd].path : NULL, known ? io_file[fd].folder : IO_OTHER, done > 0 ? (u64)done : 0, t0);
    errno = err;
}
ssize_t __wrap_write(int fd, const void *data, size_t size) {
    u64 t0 = rt_clock_ns();
    ssize_t r = __real_write(fd, data, size);
    io_fd_note("write", fd, r, t0);
    return r;
}
ssize_t __wrap_pwrite(int fd, const void *data, size_t size, off_t at) {
    u64 t0 = rt_clock_ns();
    ssize_t r = __real_pwrite(fd, data, size, at);
    io_fd_note("pwrite", fd, r, t0);
    return r;
}
int __wrap_fsync(int fd) {
    u64 t0 = rt_clock_ns();
    int r = __real_fsync(fd);
    io_fd_note("fsync", fd, 0, t0);
    return r;
}
int __wrap_rename(const char *from, const char *to) {
    u64 t0 = rt_clock_ns();
    int r = __real_rename(from, to), err = errno;
    io_note("rename", to, io_folder(to), 0, t0);
    errno = err;
    return r;
}
static void io_say(void) {   /* (the thread below, once a second) */
    static const char *const NAMES[IO_FOLDERS] = {"mesa", "dxvk", "dump", "config", "save", "other"};
    static int always = -1;
    if (always < 0) { const char *set = getenv("SSBU_IO_TIME"); always = set && atoi(set) > 0; }
    __typeof__(io_sum[0]) sum[IO_FOLDERS];
    __typeof__(io_slow[0]) slow[16];
    AcquireSRWLockExclusive(&io_lock);
    u32 nslow = io_slow_next;
    memcpy(sum, io_sum, sizeof sum);
    memcpy(slow, io_slow, sizeof slow);
    memset(io_sum, 0, sizeof io_sum);
    io_slow_next = 0;
    ReleaseSRWLockExclusive(&io_lock);
    char line[600];
    int o = 0, wanted = 0;
    for (int i = 0; i < IO_FOLDERS; i++) {
        if (!sum[i].calls) continue;
        wanted |= always || sum[i].worst >= IO_SLOW_NS;
        o += snprintf(line + o, sizeof line - (size_t)o, "%s %s %llu calls %llu bytes %llu us worst %llu us", o ? ";" : "", NAMES[i], (unsigned long long)sum[i].calls,
                      (unsigned long long)sum[i].bytes, (unsigned long long)(sum[i].ns / 1000), (unsigned long long)(sum[i].worst / 1000));
    }
    if (wanted) fprintf(stderr, "[io-time]%s\n", line);
    for (u32 i = 0; i < nslow; i++)
        fprintf(stderr, "[io-slow] %s %llu us, %llu bytes, thread %u, %s\n", slow[i].what, (unsigned long long)(slow[i].ns / 1000), (unsigned long long)slow[i].bytes,
                slow[i].thread, slow[i].path);
}

/* ---- the driver's shader cache ----------------------------------------------------------- */
/* (util/fossilize_db.h of the driver; the db itself is only a name here) */
bool __real_foz_prepare(void *db, char *cache_path);
void __real_foz_destroy(void *db);
void *__real_foz_read_entry(void *db, const u8 *key, size_t *size);
bool __real_foz_write_entry(void *db, const u8 *key, const void *blob, size_t size);
u32 util_hash_crc32(const void *data, size_t size);

typedef struct { u32 payload_size, format, crc, uncompressed_size; } FozHeader;
#define FOZ_KEY 20
#define FOZ_NAME 40   /* (the key in hexadecimal, before each entry) */
#define LATE_SLOTS 4096
#define LATE_DBS 4
#define LATE_BYTES (4u << 20)          /* written as soon as there is so much */
#define LATE_FIGHT_BYTES (32u << 20)   /* ... in a fight */
#define LATE_FULL (96u << 20)          /* no more kept: the driver writes the next itself */
#define LATE_MS 10000
#define LATE_FIGHT_MS 60000
typedef struct LateEntry { struct LateEntry *slot, *after; int file; u32 size; u8 key[FOZ_KEY]; u8 data[]; } LateEntry;
static struct { void *db; char data[600], index[600]; int data_fd, index_fd; } late_file[LATE_DBS];
static int late_files;
static LateEntry *late_slots[LATE_SLOTS], *late_first, *late_last;   /* (by key; in the order they came) */
static u64 late_bytes, late_oldest;
static SRWLOCK late_lock = SRWLOCK_INIT, late_flushing = SRWLOCK_INIT;
static volatile LONG late_started;
static void late_start(void);

static int late_file_of(void *db) {
    for (int i = 0; i < late_files; i++) if (late_file[i].db == db) return i;
    return -1;
}
static LateEntry **late_slot(const u8 *key) { return &late_slots[(key[0] | key[1] << 8) % LATE_SLOTS]; }
static LateEntry *late_find(int file, const u8 *key) {   /* (under late_lock) */
    for (LateEntry *e = *late_slot(key); e; e = e->slot) if (e->file == file && !memcmp(e->key, key, FOZ_KEY)) return e;
    return NULL;
}

bool __wrap_foz_prepare(void *db, char *cache_path) {
    bool ok = __real_foz_prepare(db, cache_path);
    if (!ok || !late_on() || !cache_path) return ok;
    AcquireSRWLockExclusive(&late_lock);
    int n = late_files, same = 0;
    char data[600];
    snprintf(data, sizeof data, "%s/foz_cache.foz", cache_path);
    for (int i = 0; i < n; i++) same |= late_file[i].db != NULL && !strcmp(late_file[i].data, data);
    if (n < LATE_DBS && !same) {   /* (a second one of the same files goes on as it was: it finds what is appended) */
        memcpy(late_file[n].data, data, sizeof data);
        snprintf(late_file[n].index, sizeof late_file[n].index, "%s/foz_cache_idx.foz", cache_path);
        late_file[n].data_fd = (open)(late_file[n].data, O_WRONLY | O_APPEND);
        late_file[n].index_fd = (open)(late_file[n].index, O_WRONLY | O_APPEND);
        if (late_file[n].data_fd >= 0 && late_file[n].index_fd >= 0) {
            late_file[n].db = db;
            late_files = n + 1;
        }
    }
    int taken = late_files > n;
    ReleaseSRWLockExclusive(&late_lock);
    fprintf(stderr, "[late-write] driver cache %s: %s\n", data, taken ? "entries gathered" : "written by the driver");
    if (taken) late_start();
    return ok;
}

static int late_put(int fd, const u8 *data, size_t size) {
    while (size) {
        ssize_t n = write(fd, data, size);
        if (n <= 0) { if (n < 0 && errno == EINTR) continue; return 0; }
        data += n;
        size -= (size_t)n;
    }
    return 1;
}
static void late_name(char *out, const u8 *key) {
    for (int i = 0; i < FOZ_KEY; i++) { out[i * 2] = "0123456789abcdef"[key[i] >> 4]; out[i * 2 + 1] = "0123456789abcdef"[key[i] & 15]; }
}

/* All that is gathered now, into the files. Any thread; one at a time. */
static void late_flush(void) {
    AcquireSRWLockExclusive(&late_flushing);
    AcquireSRWLockExclusive(&late_lock);
    LateEntry *first = late_first, *last = late_last;
    late_oldest = 0;
    int files = late_files;
    ReleaseSRWLockExclusive(&late_lock);
    if (!first) { ReleaseSRWLockExclusive(&late_flushing); return; }
    static u32 lost;
    /* (the entries stay where a load finds them until the files have them; only here are they taken away) */
    for (int f = 0; f < files; f++) {
        size_t bytes = 0, count = 0;
        for (LateEntry *e = first; e; e = e == last ? NULL : e->after)
            if (e->file == f) { bytes += FOZ_NAME + sizeof(FozHeader) + e->size; count++; }
        if (!count) continue;
        size_t index_bytes = count * (FOZ_NAME + sizeof(FozHeader) + sizeof(u64)), o = 0, i = 0;
        u8 *data = malloc(bytes), *index = malloc(index_bytes);
        struct stat st;
        int ok = data && index && !fstat(late_file[f].data_fd, &st);
        for (LateEntry *e = first; ok && e; e = e == last ? NULL : e->after) {
            if (e->file != f) continue;
            char name[FOZ_NAME];
            late_name(name, e->key);
            FozHeader h = {e->size, 1, util_hash_crc32(e->data, e->size), e->size}, x = {sizeof(u64), 1, 0, sizeof(u64)};
            memcpy(data + o, name, FOZ_NAME);
            u64 at = (u64)st.st_size + o + FOZ_NAME;
            memcpy(data + o + FOZ_NAME, &h, sizeof h);
            memcpy(data + o + FOZ_NAME + sizeof h, e->data, e->size);
            o += FOZ_NAME + sizeof h + e->size;
            memcpy(index + i, name, FOZ_NAME);
            memcpy(index + i + FOZ_NAME, &x, sizeof x);
            memcpy(index + i + FOZ_NAME + sizeof x, &at, sizeof at);
            i += FOZ_NAME + sizeof x + sizeof at;
        }
        u64 t0 = rt_clock_ns(), t1 = t0;
        if (ok) ok = late_put(late_file[f].data_fd, data, bytes);   /* (the data before the index that names it) */
        t1 = rt_clock_ns();
        if (ok) ok = late_put(late_file[f].index_fd, index, index_bytes);
        u64 t2 = rt_clock_ns();
        if (!ok && !lost++) fprintf(stderr, "[late-write] driver cache: NOT written, errno %d; %zu entries are made again at a later start\n", errno, count);
        if (ok) fprintf(stderr, "[late-write] driver cache: %zu entries, %zu bytes; data %llu us, index %llu us\n", count, bytes, (unsigned long long)((t1 - t0) / 1000),
                        (unsigned long long)((t2 - t1) / 1000));
        free(data);
        free(index);
    }
    AcquireSRWLockExclusive(&late_lock);
    late_first = last->after;
    if (!late_first) late_last = NULL;
    last->after = NULL;
    for (LateEntry *e = first, *next; e; e = next) {
        next = e->after;
        LateEntry **at = late_slot(e->key);
        while (*at != e) at = &(*at)->slot;
        *at = e->slot;
        late_bytes -= e->size;
        free(e);
    }
    ReleaseSRWLockExclusive(&late_lock);
    ReleaseSRWLockExclusive(&late_flushing);
}

void __wrap_foz_destroy(void *db) {
    if (late_on()) {
        late_flush();
        AcquireSRWLockExclusive(&late_lock);
        int f = late_file_of(db);
        if (f >= 0) late_file[f].db = NULL;   /* (its place stays taken: entries may name it) */
        ReleaseSRWLockExclusive(&late_lock);
    }
    __real_foz_destroy(db);
}

void *__wrap_foz_read_entry(void *db, const u8 *key, size_t *size) {
    if (late_on()) {
        void *copy = NULL;
        AcquireSRWLockShared(&late_lock);
        int f = late_file_of(db);
        LateEntry *e = f >= 0 ? late_find(f, key) : NULL;
        if (e && (copy = malloc(e->size ? e->size : 1))) {
            memcpy(copy, e->data, e->size);
            if (size) *size = e->size;
        }
        ReleaseSRWLockShared(&late_lock);
        if (copy) return copy;
    }
    return __real_foz_read_entry(db, key, size);
}

bool __wrap_foz_write_entry(void *db, const u8 *key, const void *blob, size_t size) {
    if (!late_on()) return __real_foz_write_entry(db, key, blob, size);
    AcquireSRWLockShared(&late_lock);
    int f = late_file_of(db), there = f >= 0 && late_find(f, key), full = late_bytes >= LATE_FULL;
    ReleaseSRWLockShared(&late_lock);
    if (there) return false;   /* (as the driver's own for an entry it has) */
    if (f < 0 || full || size > LATE_FULL) return __real_foz_write_entry(db, key, blob, size);
    size_t n = 0;
    void *have = __real_foz_read_entry(db, key, &n);
    if (have) { free(have); return false; }
    LateEntry *e = malloc(sizeof *e + size);
    if (!e) return false;
    e->after = NULL;
    e->file = f;
    e->size = (u32)size;
    memcpy(e->key, key, FOZ_KEY);
    memcpy(e->data, blob, size);
    AcquireSRWLockExclusive(&late_lock);
    if (late_find(f, key)) { ReleaseSRWLockExclusive(&late_lock); free(e); return false; }
    LateEntry **at = late_slot(key);
    e->slot = *at;
    *at = e;
    if (late_last) late_last->after = e; else late_first = e;
    late_last = e;
    late_bytes += size;
    if (!late_oldest) late_oldest = GetTickCount64();
    ReleaseSRWLockExclusive(&late_lock);
    return true;
}

/* ---- the thread -------------------------------------------------------------------------- */
static void used_late_flush(void);   /* gpu_d3d11.c */
static DWORD WINAPI late_main(void *arg) {
    (void)arg;
    SetThreadDescription(GetCurrentThread(), L"late writes");
    u64 listed = GetTickCount64(), said = listed;
    for (;;) {
        Sleep(250);
        u64 now = GetTickCount64();
        int fight = game_battle_on();
        AcquireSRWLockShared(&late_lock);
        int due = late_first && (late_bytes >= (fight ? LATE_FIGHT_BYTES : LATE_BYTES) || (late_oldest && now - late_oldest >= (fight ? LATE_FIGHT_MS : LATE_MS)));
        ReleaseSRWLockShared(&late_lock);
        if (due) late_flush();
        if (now - listed >= (u64)(fight ? LATE_FIGHT_MS : LATE_MS)) { used_late_flush(); listed = GetTickCount64(); }
        if (now - said >= 1000) { said = now; io_say(); }
    }
}
static void late_start(void) {
    if (InterlockedExchange(&late_started, 1)) return;
    HANDLE t = CreateThread(NULL, 0, late_main, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else fprintf(stderr, "[late-write] no thread: what is gathered is only written when the game asks\n");
}
#endif
