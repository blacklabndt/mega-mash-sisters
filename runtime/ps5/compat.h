#pragma once
#include <sys/types.h>
#include <pthread.h>
#include <pthread_np.h>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>
#include <stdlib.h>
int rt_ps4_fault(void *address, int writing);
#undef R_OK
#undef W_OK
#undef X_OK
static inline pid_t gettid(void) { return (pid_t)pthread_getthreadid_np(); }
#ifndef __cplusplus
#include <errno.h>
static inline int ps5_getentropy(void *buf, size_t size) {
    if (size > 256) { errno = EIO; return -1; }
    arc4random_buf(buf, size);
    return 0;
}
#define getentropy ps5_getentropy
#endif

#ifndef __cplusplus
#include <sys/uio.h>
ssize_t ps5_readv_self(pid_t, const struct iovec *, unsigned long, const struct iovec *, unsigned long, unsigned long);
#define process_vm_readv ps5_readv_self
#endif
unsigned long long rt_ps4_mapped_bytes(void);
unsigned long long rt_ps4_failed_maps(void);

#if !defined(__cplusplus) && !defined(PS5_RAW_IO)
const char *rt_ps4_path(const char *path);
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#undef R_OK   /* (access()'s modes: unused here, and kernel.c's result codes have the names) */
#undef W_OK
#undef X_OK
#define fopen(p, m) fopen(rt_ps4_path(p), m)
#define open(p, ...) open(rt_ps4_path(p), __VA_ARGS__)
#define stat(p, s) stat(rt_ps4_path(p), s)
#define lstat(p, s) lstat(rt_ps4_path(p), s)
#define mkdir(p, m) mkdir(rt_ps4_path(p), m)
#define rmdir(p) rmdir(rt_ps4_path(p))
#define unlink(p) unlink(rt_ps4_path(p))
#define remove(p) remove(rt_ps4_path(p))
#define rename(a, b) rename(rt_ps4_path(a), rt_ps4_path(b))
#define opendir(p) opendir(rt_ps4_path(p))

/* Reads into guest memory (module images, the shared fonts, a socket's data into the guest's buffer): the
 * kernel cannot fault the lazily mapped pages in, so they are mapped first (runtime/ps4/memory.c; for any
 * other memory a lookup that finds nothing). */
#include <sys/socket.h>
void rt_ww_prepare_write(void *p, size_t n);
static inline size_t rt_ps4_fread(void *b, size_t s, size_t n, FILE *f) { rt_ww_prepare_write(b, s * n); return fread(b, s, n, f); }
static inline ssize_t rt_ps4_recv(int fd, void *b, size_t n, int fl) { rt_ww_prepare_write(b, n); return recv(fd, b, n, fl); }
static inline ssize_t rt_ps4_recvfrom(int fd, void *b, size_t n, int fl, struct sockaddr *a, socklen_t *al) {
    rt_ww_prepare_write(b, n);
    return recvfrom(fd, b, n, fl, a, al);
}
#define fread(b, s, n, f) rt_ps4_fread(b, s, n, f)
#define recv(fd, b, n, fl) rt_ps4_recv(fd, b, n, fl)
#define recvfrom(fd, b, n, fl, a, al) rt_ps4_recvfrom(fd, b, n, fl, a, al)
#endif

#ifndef __cplusplus
#include <fnmatch.h>
#include <fcntl.h>
int ps5_filename_match(const char *pattern, const char *name, int flags);
int ps5_file_advice(int fd, off_t offset, off_t len, int advice);
#define fnmatch ps5_filename_match
#define posix_fadvise ps5_file_advice
#endif
