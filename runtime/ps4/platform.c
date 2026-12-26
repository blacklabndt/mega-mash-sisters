/* What the PS4 build of the Windows API (runtime/linux/win32.c) needs from the system that Linux
 * has and the PS4 lacks: waiting on an address (Linux's futex) and walking the stack (glibc's
 * backtrace; frame records from a signal handler's context).
 *
 * Waiting on an address: the PS4's kernel has no futex for applications, so waiters sleep on one
 * of 256 condition variables picked by the address. A wake wakes every waiter on its variable -
 * other addresses' too, which then find their value unchanged and wait again (callers loop, as
 * with a futex's spurious wakeups). The value is checked under the variable's lock, which the
 * waker takes before it wakes, so a change between the check and the sleep is never missed. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>

#include <windows.h>

typedef uint64_t u64;

#define BUCKETS 256
static struct Bucket {
    pthread_mutex_t m;
    pthread_cond_t cv;
} buckets[BUCKETS];

__attribute__((constructor)) static void futex_init(void) {
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    for (int i = 0; i < BUCKETS; i++) {
        pthread_mutex_init(&buckets[i].m, NULL);
        pthread_cond_init(&buckets[i].cv, &a);
    }
    pthread_condattr_destroy(&a);
}

static struct Bucket *bucket_of(volatile int *addr) {
    uintptr_t a = (uintptr_t)addr >> 2;
    return &buckets[(a ^ (a >> 8) ^ (a >> 16)) % BUCKETS];
}

const char *rt_futex_mode(void) { return "condition variables by address"; }

/* 1 woken (or not holding `value`), 0 timed out */
int rt_futex_wait(volatile int *addr, int value, DWORD ms) {
    struct Bucket *b = bucket_of(addr);
    struct timespec until;
    if (ms != INFINITE) {
        clock_gettime(CLOCK_MONOTONIC, &until);
        until.tv_sec += ms / 1000;
        until.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    }
    int woken = 1;
    pthread_mutex_lock(&b->m);
    if (__atomic_load_n(addr, __ATOMIC_SEQ_CST) == value) {
        if (ms == INFINITE) pthread_cond_wait(&b->cv, &b->m);
        else if (ms == 0 || pthread_cond_timedwait(&b->cv, &b->m, &until) == ETIMEDOUT) woken = 0;
    }
    pthread_mutex_unlock(&b->m);
    return woken;
}

void rt_futex_wake(volatile int *addr, int all) {
    (void)all;   /* (every waiter on the variable: see the top of the file) */
    struct Bucket *b = bucket_of(addr);
    pthread_mutex_lock(&b->m);
    pthread_cond_broadcast(&b->cv);
    pthread_mutex_unlock(&b->m);
}

/* ---- backtraces --------------------------------------------------------------------------- */
struct Walk {
    void **frames;
    int max, n;
};

static _Unwind_Reason_Code walk_one(struct _Unwind_Context *ctx, void *arg) {
    struct Walk *w = arg;
    if (w->n >= w->max) return _URC_END_OF_STACK;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (!pc) return _URC_END_OF_STACK;
    w->frames[w->n++] = (void *)pc;
    return _URC_NO_REASON;
}

int backtrace(void **frames, int max) {
    struct Walk w = {frames, max, 0};
    _Unwind_Backtrace(walk_one, &w);
    return w.n;
}

/* Whether [p, p + n) can be read (n up to 64), without touching it: the kernel copies it into a
 * pipe and reports EFAULT instead of faulting - for the walks of a crash report, which a fault in
 * the handler would end with nothing more written (memory mapped on first touch reads as not
 * there: runtime/ps4/memory.c). */
static int probe[2] = {-1, -1};

__attribute__((constructor)) static void probe_init(void) {
    if (pipe(probe) != 0) { probe[0] = probe[1] = -1; return; }
    fcntl(probe[0], F_SETFL, O_NONBLOCK);
    fcntl(probe[1], F_SETFL, O_NONBLOCK);
}

int rt_readable(const void *p, size_t n) {
    char drain[64];
    if (probe[0] < 0 || n > sizeof drain) return 0;
    while (read(probe[0], drain, sizeof drain) > 0) {}
    return write(probe[1], p, n) == (ssize_t)n;
}

/* A thread's frames from its registers, for a signal handler (where _Unwind_Backtrace stops at
 * the signal frame): frame records ({the caller's rbp, the return address}, rbp pointing at them -
 * the eboot's code, recompiled and runtime alike, keeps rbp a frame pointer), each checked
 * readable first. One that is not, or not above the last, ends the walk. (lr: x86-64 has none;
 * a function that keeps no frame - a system call's stub - is passed over to its caller.) */
int rt_frame_walk(uint64_t pc, uint64_t lr, uint64_t fp, void **frames, int max) {
    int n = 0;
    if (max <= 0) return 0;
    frames[n++] = (void *)(uintptr_t)pc;
    if (lr && n < max) frames[n++] = (void *)(uintptr_t)lr;
    while (n < max && fp && !(fp & 7) && rt_readable((const void *)(uintptr_t)fp, 16)) {
        const u64 *record = (const u64 *)(uintptr_t)fp;
        u64 next = record[0], ra = record[1];
        if (!ra) break;
        frames[n++] = (void *)(uintptr_t)ra;
        if (next <= fp || next - fp > (256ull << 20)) break;
        fp = next;
    }
    return n;
}
