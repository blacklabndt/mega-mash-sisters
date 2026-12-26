/* PS4 (the SSBU port): what the Linux platform layer (runtime/linux) takes from Linux and the PS4's
 * C library (FreeBSD's, by way of OpenOrbis) spells differently or lacks. Included before
 * everything else in every runtime file (tools/ps4/build_ps4.py: -include). */
#pragma once
#ifdef __ORBIS__
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A thread's id (Linux: the kernel's, from gettid): libkernel's for the calling thread. */
int ps4_gettid(void) __asm__("scePthreadGetthreadid");
static inline pid_t gettid(void) { return (pid_t)ps4_gettid(); }

/* futimens' "leave this time as it is" (FreeBSD's values; the C library's headers lack them) */
#ifndef UTIME_OMIT
#define UTIME_NOW (-1L)
#define UTIME_OMIT (-2L)
#endif

/* runtime/ps4/memory.c: a fault the guest's memory takes care of (a committed page mapped on its
 * first touch, a write the protecting write watch notes): 1 when the access can be retried. */
int rt_ps4_fault(void *address, int writing);
/* The guest's memory: direct memory mapped so far, chunk mappings that failed (out of memory). */
unsigned long long rt_ps4_mapped_bytes(void);
unsigned long long rt_ps4_failed_maps(void);

/* runtime/ps4/memory.c: memory that runs code (the NRO libraries: elfload.c). `run` is where it runs,
 * `write` where it is written (the same memory; another address for direct memory mapped twice, whose run
 * range rt_ps4_exec_protect maps segment by segment: prot 1 read, 2 write, 4 execute). */
typedef struct Ps4ExecMemory { unsigned char *run, *write; int source; unsigned long long size; long long phys; } Ps4ExecMemory;
int rt_ps4_exec_alloc(size_t size, Ps4ExecMemory *m);
int rt_ps4_exec_protect(const Ps4ExecMemory *m, unsigned long long offset, unsigned long long size, int prot);
const char *rt_ps4_exec_name(const Ps4ExecMemory *m);

/* Relative paths: the runtime names its files from its working folder (dump/modules/..., save/,
 * reports/, display.ini) and the PS4 resolves none of them, chdir or not (v00.04: "cannot open
 * dump/modules/main.reloc.bin" with /data/SSBU the working folder). Each relative path is taken
 * as /data/SSBU's (runtime/ps4/start.c); absolute ones go as they are. (A few buffers a thread,
 * in turn: a call may take two paths.) */
const char *rt_ps4_path(const char *path);

#ifdef __cplusplus
}
#endif

#ifndef __cplusplus   /* (the C files' calls: the system headers first, then the calls redirected) */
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
#endif
