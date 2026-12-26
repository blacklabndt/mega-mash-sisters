/* PS5 guest data reservations and write tracking, derived from runtime/ps4/memory.c.
 * User-space data only. Statically linked NRO code lives in the executable.
 * Guest regions occupy 64..164 GiB, scratch and stacks use 176..240 GiB.
 * RADV uses 8..12 GiB and 256..512 GiB on PS5. */
#include <ps5platform/shm.h>
#include <errno.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <windows.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;

/* libkernel, declared by hand (several OpenOrbis prototypes are wrong or take no parameters) */
int32_t ps4_reserve_range(void **addr, size_t len, int32_t flags, size_t align) __asm__("sceKernelReserveVirtualRange");
int32_t ps4_map_direct(void **addr, size_t len, int32_t prot, int32_t flags, off_t phys, size_t align) __asm__("sceKernelMapDirectMemory");
int32_t ps4_allocate_direct(off_t start, off_t end, size_t len, size_t align, int32_t type, off_t *phys) __asm__("sceKernelAllocateDirectMemory");
size_t ps4_direct_memory_size(void) __asm__("sceKernelGetDirectMemorySize");
int32_t ps4_munmap(void *addr, size_t len) __asm__("sceKernelMunmap");
int32_t ps4_mprotect(const void *addr, size_t len, int32_t prot) __asm__("sceKernelMprotect");

/* The kernel calls below, counted and timed for ps5/stall_probe.h (in the processor's own ticks). Off: one load a call. */
enum { MT_MAP, MT_RESERVE, MT_PROTECT, MT_OTHER, MT_KINDS };
static volatile int map_timing;
static struct { u64 calls, ticks, worst; } map_times[MT_KINDS];
static int32_t map_timed(int kind, u64 t0, int32_t r) {
    if (!t0) return r;
    u64 took = __builtin_ia32_rdtsc() - t0, worst = __atomic_load_n(&map_times[kind].worst, __ATOMIC_RELAXED);
    __atomic_add_fetch(&map_times[kind].calls, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&map_times[kind].ticks, took, __ATOMIC_RELAXED);
    while (took > worst && !__atomic_compare_exchange_n(&map_times[kind].worst, &worst, took, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    return r;
}
#define MAP_TIMED(kind, call) ({ u64 t0_ = map_timing ? __builtin_ia32_rdtsc() : 0; map_timed(kind, t0_, call); })
#define ps4_map_direct(...) MAP_TIMED(MT_MAP, (ps4_map_direct)(__VA_ARGS__))
#define ps4_reserve_range(...) MAP_TIMED(MT_RESERVE, (ps4_reserve_range)(__VA_ARGS__))
#define ps4_mprotect(...) MAP_TIMED(MT_PROTECT, (ps4_mprotect)(__VA_ARGS__))
#define ps4_munmap(...) MAP_TIMED(MT_OTHER, (ps4_munmap)(__VA_ARGS__))
#define ps4_allocate_direct(...) MAP_TIMED(MT_OTHER, (ps4_allocate_direct)(__VA_ARGS__))

#define GPAGE 0x1000ull     /* a guest page: what is committed */
#define HPAGE 0x4000ull     /* a host page: what is protected */
#define CHUNK 0x10000ull    /* what is mapped */
#define BLOCK (32ull << 20) /* what is allocated */
#define MAP_FIXED_PS4 0x10
#define PROT_R 0x1
#define PROT_RW 0x3
#define WB_ONION 12

#define HOST_BASE 0x2c00000000ull
#define HOST_END 0x3c00000000ull
#define MAX_AREAS 1024
#define MAX_FREE (1u << 17)   /* freed chunks kept for reuse (8 GiB worth) */

typedef struct Area {
    u64 base, size;
    int watch;
    u8 *committed;   /* a bit a 4 KiB page */
    u8 *dirty;       /* a bit a 4 KiB page (watched areas) */
    u32 *phys;       /* a chunk's direct memory, offset / CHUNK + 1 while mapped (0: not mapped) */
} Area;

static Area areas[MAX_AREAS];   /* sorted by base */
static int nareas;
static volatile int lock_word;
static u64 block_at, block_size, block_used;
static u32 free_chunks[MAX_FREE];
static u32 nfree;
static u64 host_next = HOST_BASE;
static struct { u64 base, size; } host_free[256];   /* released host ranges, for reuse */
static int nhost_free;
static volatile u64 mapped_bytes, failed_maps, faults;

#ifndef PS5_NO_MEMLOCK
/* memlock diagnostic: who holds the lock and since which acquisition, for the freeze report
 * (debug_watchdog.c). Written by the holder only; on cache lines away from lock_word's. */
#include <pthread.h>
#include <pthread_np.h>
/* memlock diagnostic: a look at guest_memory.c's lock, taken without it (the same struct is in debug_watchdog.c) */
typedef struct RtMemlockState {
    pthread_t owner_pt;          /* the holder; 0 when free (or between two of its stores) */
    unsigned long owner_tid;     /* its host thread id, as GetCurrentThreadId's (the last holder's when free) */
    int held, site;
    unsigned long long acquisitions;      /* so far: the same number twice while held is the same hold */
    unsigned long long reentries;         /* times a thread asked for the lock while holding it */
    unsigned long long reenter_address;   /* the first time's: the address that faulted (for another site: its range's start) */
    unsigned long reenter_tid;
    int reenter_held_site, reenter_site;
} RtMemlockState;
void rt_ps4_memlock_state(RtMemlockState *state);
const char *rt_ps4_memlock_site_name(int site);

enum { ML_NONE, ML_FAULT, ML_ALLOC, ML_RELEASE, ML_DECOMMIT, ML_PROTECT, ML_QUERY, ML_PREPARE, ML_STORABLE, ML_GETWATCH, ML_RESETWATCH, ML_COUNT };
static const char *const memlock_names[ML_COUNT] = {
    "?", "rt_ps4_fault (the fault handler)",
    "VirtualAlloc",
    "VirtualFree (release)",
    "VirtualFree (decommit)",
    "VirtualProtect",
    "VirtualQuery",
    "rt_ww_prepare_write",
    "rt_ww_storable",
    "GetWriteWatch",
    "ResetWriteWatch"
};
static struct __attribute__((aligned(128))) {
    pthread_t owner_pt;
    unsigned long owner_tid;
    int site;
    u64 acquisitions;
    /* (written only by a thread that already holds the lock) */
    u64 reentries, reenter_address;
    unsigned long reenter_tid;
    int reenter_held_site, reenter_site;
} memlock;

/* The lock was found taken: by this very thread? Then it never comes free: noted, before spinning. */
static __attribute__((noinline)) void memlock_contended(int site, u64 address) {
    if (__atomic_load_n(&memlock.owner_pt, __ATOMIC_RELAXED) != pthread_self()) return;
    if (!memlock.reentries) {
        memlock.reenter_tid = (unsigned long)pthread_getthreadid_np();
        memlock.reenter_held_site = memlock.site;
        memlock.reenter_site = site;
        memlock.reenter_address = address;
    }
    __atomic_store_n(&memlock.reentries, memlock.reentries + 1, __ATOMIC_RELEASE);
}

static void lock_at(int site, u64 address) {
    if (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE)) {
        memlock_contended(site, address);
        do sched_yield(); while (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE));
    }
    memlock.site = site;
    memlock.owner_tid = (unsigned long)pthread_getthreadid_np();   /* (the thread's own block: no system call) */
    __atomic_store_n(&memlock.acquisitions, memlock.acquisitions + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&memlock.owner_pt, pthread_self(), __ATOMIC_RELEASE);
}
static void unlock(void) {
    __atomic_store_n(&memlock.owner_pt, (pthread_t)0, __ATOMIC_RELAXED);
    __atomic_store_n(&lock_word, 0, __ATOMIC_RELEASE);
}

const char *rt_ps4_memlock_site_name(int site) { return memlock_names[site > 0 && site < ML_COUNT ? site : 0]; }

void rt_ps4_memlock_state(RtMemlockState *state) {   /* (never takes the lock) */
    state->owner_pt = __atomic_load_n(&memlock.owner_pt, __ATOMIC_ACQUIRE);
    state->held = __atomic_load_n(&lock_word, __ATOMIC_ACQUIRE) != 0;
    state->acquisitions = __atomic_load_n(&memlock.acquisitions, __ATOMIC_ACQUIRE);
    state->owner_tid = __atomic_load_n(&memlock.owner_tid, __ATOMIC_RELAXED);
    state->site = __atomic_load_n(&memlock.site, __ATOMIC_RELAXED);
    state->reentries = __atomic_load_n(&memlock.reentries, __ATOMIC_ACQUIRE);
    state->reenter_tid = memlock.reenter_tid;
    state->reenter_held_site = memlock.reenter_held_site;
    state->reenter_site = memlock.reenter_site;
    state->reenter_address = memlock.reenter_address;
}
#else
static void unlock(void) { __atomic_store_n(&lock_word, 0, __ATOMIC_RELEASE); }
#define lock_at(site, address) do { while (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE)) sched_yield(); } while (0)
#endif

/* lockfix50: the stacks of guest threads and fibers are mapped by the fault handler on first touch, under
 * the lock: a thread that holds it must not be the first to touch a chunk of its own. So before taking
 * it, the stack from here down to STACK_MARGIN below is touched: less than a chunk, so its two ends
 * reach every chunk of it. Only stacks from the host range (rt_ps4_stack) are mapped like that; no
 * other is touched. A stack chunk once mapped stays so while its thread or fiber runs. Not for the
 * fault handler, which runs on the thread's signal stack. (PS5_NO_LOCKFIX50: no stack is touched.) */
#define STACK_MARGIN 0x8000ull
_Static_assert(STACK_MARGIN < CHUNK, "one touch at each end must reach every chunk");
static inline __attribute__((always_inline)) void stack_ready(void) {
#ifndef PS5_NO_LOCKFIX50
    u64 sp;
    __asm__ volatile("movq %%rsp, %0" : "=r"(sp));
    if (sp - HOST_BASE < HOST_END - HOST_BASE)
        __asm__ volatile("testb $0, (%0)\n\ttestb $0, (%1)" : : "r"(sp), "r"(sp - STACK_MARGIN) : "cc", "memory");
#endif
}

static int bit(const u8 *map, u64 i) { return map[i >> 3] >> (i & 7) & 1; }
static void set_bit(u8 *map, u64 i) { map[i >> 3] |= (u8)(1u << (i & 7)); }
static void clear_bit(u8 *map, u64 i) { map[i >> 3] &= (u8)~(1u << (i & 7)); }
static u64 round_down(u64 v, u64 to) { return v & ~(to - 1); }
static u64 round_up(u64 v, u64 to) { return (v + to - 1) & ~(to - 1); }

unsigned long long rt_ps4_mapped_bytes(void) { return mapped_bytes; }
unsigned long long rt_ps4_failed_maps(void) { return failed_maps; }

/* The area holding [lo, hi), or NULL. (Under the lock.) */
static Area *area_of(u64 lo, u64 hi) {
    int a = 0, b = nareas;
    while (a < b) {
        int m = (a + b) / 2;
        if (areas[m].base + areas[m].size <= lo) a = m + 1; else b = m;
    }
    if (a < nareas && areas[a].base <= lo && hi <= areas[a].base + areas[a].size) return &areas[a];
    return NULL;
}

/* ---- direct memory -------------------------------------------------------------------------- */
#define NO_PHYS UINT32_MAX

static u32 take_phys(void) {
    if (nfree) return free_chunks[--nfree];
    if (block_used == block_size) {
        off_t phys = 0;
        u64 size = BLOCK;
        while (ps4_allocate_direct(0, (off_t)ps4_direct_memory_size(), size, CHUNK, WB_ONION, &phys) != 0)
            if ((size /= 2) < CHUNK) return NO_PHYS;
        block_at = (u64)phys;
        block_size = size;
        block_used = 0;
    }
    u64 at = block_at + block_used;
    block_used += CHUNK;
    return (u32)(at / CHUNK);
}

static void give_phys(u32 phys) {
    if (nfree < MAX_FREE) free_chunks[nfree++] = phys;
}

static void reserve_back(u64 addr, u64 size) {
    void *p = (void *)(uintptr_t)addr;
    ps4_reserve_range(&p, size, MAP_FIXED_PS4, 0);
}

static u64 host_range(u64 size);

/* Direct memory comes with whatever was there before: a chunk's is zeroed through a window of its
 * own first, then mapped where it goes. Up to v00.16 it was mapped there and zeroed in place, and
 * any other thread could reach it in between (it was mapped: nothing faulted): a write it made
 * there was zeroed with the rest - the game's memory lost (the likely cause of v00.14's resource
 * read as zeros and of v00.16's stop, FreeMemoryPages handed a range the game never had) - or, in
 * a watched area, written while the chunk was still all writable, went unseen. (Under the lock.) */
static u64 zero_window;

static int zero_phys(u32 phys) {
    if (!zero_window) zero_window = host_range(CHUNK);
    if (!zero_window) return 0;
    void *w = (void *)(uintptr_t)zero_window;

    if (ps4_map_direct(&w, CHUNK, PROT_RW, MAP_FIXED_PS4, (off_t)phys * (off_t)CHUNK, CHUNK) != 0 || w != (void *)(uintptr_t)zero_window) {
        reserve_back(zero_window, CHUNK);
        return 0;
    }
    memset(w, 0, CHUNK);

    reserve_back(zero_window, CHUNK);
    return 1;
}

/* Maps chunk `ci` of `a`, zeroed: read-only in a watched area from the start (but for host pages
 * with written pages), else read-write. (Under the lock.) */
static int map_chunk(Area *a, u64 ci) {
    u32 phys = take_phys();
    if (phys == NO_PHYS) { failed_maps++; return 0; }
    if (!zero_phys(phys)) { give_phys(phys); failed_maps++; return 0; }
    u64 addr = a->base + ci * CHUNK;

    void *at = (void *)(uintptr_t)addr;
    int32_t r = ps4_map_direct(&at, CHUNK, a->watch ? PROT_R : PROT_RW, MAP_FIXED_PS4, (off_t)phys * (off_t)CHUNK, CHUNK);
    if (r != 0 && a->watch) {   /* (should read-only be refused: read-write, then read-only at once) */
        at = (void *)(uintptr_t)addr;
        if ((r = ps4_map_direct(&at, CHUNK, PROT_RW, MAP_FIXED_PS4, (off_t)phys * (off_t)CHUNK, CHUNK)) == 0) ps4_mprotect(at, CHUNK, PROT_R);
    }
    if (r != 0 || at != (void *)(uintptr_t)addr) {
        reserve_back(addr, CHUNK);
        give_phys(phys);
        failed_maps++;
        return 0;
    }
    if (a->watch) {
        /* host pages some of whose committed pages are written are writable */
        for (u64 h = 0; h < CHUNK; h += HPAGE) {
            u64 first = (ci * CHUNK + h) / GPAGE, written = 0;
            for (u64 g = 0; g < HPAGE / GPAGE; g++) written |= (u64)bit(a->dirty, first + g);
            if (written) ps4_mprotect((void *)(uintptr_t)(addr + h), HPAGE, PROT_RW);
        }
    }
    a->phys[ci] = phys + 1;
    mapped_bytes += CHUNK;
    return 1;
}

static void unmap_chunk(Area *a, u64 ci) {
    u64 addr = a->base + ci * CHUNK;

    reserve_back(addr, CHUNK);
    give_phys(a->phys[ci] - 1);
    a->phys[ci] = 0;
    mapped_bytes -= CHUNK;
}

/* A write to host page `h` (offset in `a`) of a watched area: its committed pages are written. */
static void open_page(Area *a, u64 h) {
    for (u64 g = h / GPAGE; g < (h + HPAGE) / GPAGE; g++)
        if (bit(a->committed, g)) set_bit(a->dirty, g);
    ps4_mprotect((void *)(uintptr_t)(a->base + h), HPAGE, PROT_RW);
}

/* ---- the fault handler's part --------------------------------------------------------------- */
static __thread u64 last_fault;
static __thread u32 repeats;

int rt_ps4_fault(void *address, int writing) {
    u64 addr = (u64)(uintptr_t)address;
    lock_at(ML_FAULT, addr);   /* memlock diagnostic */
    Area *a = area_of(addr, addr + 1);
    if (!a || !bit(a->committed, (addr - a->base) / GPAGE)) { unlock(); return 0; }
    u64 off = addr - a->base, ci = off / CHUNK;
    int ok = 0, mapped = 0;
    if (!a->phys[ci]) {
        faults++;
        ok = map_chunk(a, ci);   /* (a write to a watched one faults again, into the case below) */
    } else if (a->watch && writing) {
        open_page(a, round_down(off, HPAGE));
        ok = 1;
    } else mapped = 1;
    unlock();
    if (mapped) {   /* lockfix50: (after the lock: a thread's first use of these allocates) */
        /* mapped by another thread between the access and now: retried. The same address faulting
         * again and again on a mapped page is a real protection fault. */
        repeats = last_fault == addr ? repeats + 1 : 0;
        last_fault = addr;
        ok = repeats < 4;
    }
    return ok;
}

/* ---- the stall probe's part (ps5/stall_probe.h) ---------------------------------------------- */
void rt_ps4_map_timing(int on) { map_timing = on; }

/* The calls since the last time asked, by kind (map, reserve, protect, the others): how many, their ticks, the worst's. */
void rt_ps4_map_times(unsigned long long calls[4], unsigned long long ticks[4], unsigned long long worst[4]) {
    _Static_assert(MT_KINDS == 4, "the callers' arrays");
    for (int k = 0; k < MT_KINDS; k++) {
        calls[k] = __atomic_exchange_n(&map_times[k].calls, 0, __ATOMIC_RELAXED);
        ticks[k] = __atomic_exchange_n(&map_times[k].ticks, 0, __ATOMIC_RELAXED);
        worst[k] = __atomic_exchange_n(&map_times[k].worst, 0, __ATOMIC_RELAXED);
    }
}

/* One chunk of the probe's own mapped and given back, as a game's chunk is, without the lock: only the kernel's part.
 * For one thread. Not counted above. 1: both took. */
int rt_ps4_probe_map(unsigned long long *map_ticks, unsigned long long *back_ticks) {
    static u64 window;
    static u32 chunk = NO_PHYS;
    if (!window || chunk == NO_PHYS) {
        stack_ready();
        lock_at(ML_ALLOC, 0);
        if (!window) window = host_range(CHUNK);
        if (chunk == NO_PHYS) chunk = take_phys();
        unlock();
        if (!window || chunk == NO_PHYS) return 0;
    }
    void *at = (void *)(uintptr_t)window;
    u64 t0 = __builtin_ia32_rdtsc();
    int32_t r = (ps4_map_direct)(&at, CHUNK, PROT_RW, MAP_FIXED_PS4, (off_t)chunk * (off_t)CHUNK, CHUNK);
    u64 t1 = __builtin_ia32_rdtsc();
    void *back = (void *)(uintptr_t)window;
    int32_t b = (ps4_reserve_range)(&back, CHUNK, MAP_FIXED_PS4, 0);
    *map_ticks = t1 - t0;
    *back_ticks = __builtin_ia32_rdtsc() - t1;
    return r == 0 && b == 0;
}

/* ---- reservations --------------------------------------------------------------------------- */
/* lockfix50: an area's maps, allocated before the lock is taken and freed after it is let go. */
typedef struct AreaMaps { u8 *committed, *dirty; u32 *phys; } AreaMaps;

static void free_maps(AreaMaps *m) { free(m->committed); free(m->dirty); free(m->phys); *m = (AreaMaps){0}; }

static void make_maps(AreaMaps *m, u64 size, int watch) {   /* (all NULL if there is no memory) */
    u64 pages = size / GPAGE, chunks = size / CHUNK;
    m->committed = calloc(1, pages / 8 + 1);
    m->dirty = watch ? calloc(1, pages / 8 + 1) : NULL;
    m->phys = calloc(chunks + 1, sizeof *m->phys);
    if (!m->committed || !m->phys || (watch && !m->dirty)) free_maps(m);
}

/* (The area has the maps from then on.) */
static Area *add_area(u64 base, u64 size, int watch, AreaMaps *maps) {
    if (nareas == MAX_AREAS) { fprintf(stderr, "[mem] too many reservations\n"); return NULL; }
    if (!maps->committed) return NULL;
    int i = nareas;
    while (i > 0 && areas[i - 1].base > base) { areas[i] = areas[i - 1]; i--; }
    areas[i] = (Area){base, size, watch, maps->committed, maps->dirty, maps->phys};
    nareas++;
    return &areas[i];
}

/* The host range, reserved whole on first use: what is handed out of it is ours already. */
static int host_reserved;

/* The user-space SDK validates fixed allocations. Keep each reservation at
 * or below the largest single reservation that another PS5 title is known to use. */
static int reserve_area(u64 base, u64 size) {
    const u64 piece = 16ull << 30;
    u64 done = 0;
    while (done < size) {
        u64 bytes = size - done < piece ? size - done : piece;
        int error = ps5_vrange_reserve_at((void *)(uintptr_t)(base + done), bytes);
        if (error) {
            SetLastError((DWORD)error);
            while (done) {
                done -= piece;
                ps5_vrange_release((void *)(uintptr_t)(base + done), piece);
            }
            return 0;
        }
        done += bytes;
    }
    return 1;
}
static u64 host_range(u64 size) {
    if (!host_reserved) {

        host_reserved = reserve_area(HOST_BASE, HOST_END - HOST_BASE) ? 1 : -1;
        if (host_reserved < 0) fprintf(stderr, "[mem] cannot reserve the host range [%#llx, %#llx)\n", HOST_BASE, HOST_END);
    }
    if (host_reserved < 0) return 0;
    for (int i = 0; i < nhost_free; i++)
        if (host_free[i].size >= size) {
            u64 at = host_free[i].base;
            host_free[i].base += size;
            host_free[i].size -= size;
            if (!host_free[i].size) host_free[i] = host_free[--nhost_free];
            return at;
        }
    if (host_next + size > HOST_END) return 0;
    u64 at = host_next;
    host_next += size;
    return at;
}

static void commit_pages(Area *a, u64 lo, u64 hi) {
    for (u64 g = (lo - a->base) / GPAGE; g < (hi - a->base) / GPAGE; g++) {
        if (bit(a->committed, g)) continue;
        set_bit(a->committed, g);
        if (a->watch) {
            /* a page newly committed under a host page already writable is reported written: its
             * writes would go unseen otherwise */
            u64 ci = g * GPAGE / CHUNK;
            u64 first = round_down(g * GPAGE, HPAGE) / GPAGE;
            int written = 0;   /* lockfix50: (any page of the host page, not only its first) */
            for (u64 k = 0; k < HPAGE / GPAGE; k++) written |= bit(a->dirty, first + k);
            if (a->phys[ci] && written) set_bit(a->dirty, g);
            else clear_bit(a->dirty, g);
        }
    }
}

LPVOID VirtualAlloc(LPVOID address, SIZE_T size, DWORD type, DWORD protect) {
    (void)protect;   /* (read-write: nothing here asks otherwise of committed memory) */
    if (!size) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    u64 lo = round_down((u64)(uintptr_t)address, GPAGE), hi = round_up((u64)(uintptr_t)address + size, GPAGE);
    AreaMaps maps = {0};
    if ((type & MEM_RESERVE) || !address)   /* (the size it takes below) */
        make_maps(&maps, round_up(hi - (address ? round_down(lo, CHUNK) : lo), CHUNK), (type & MEM_WRITE_WATCH) != 0);
    stack_ready();   /* lockfix50 */
    lock_at(ML_ALLOC, lo);   /* memlock diagnostic */
    if ((type & MEM_RESERVE) || !address) {
        u64 bytes = round_up(hi - lo, CHUNK);
        if (!address) lo = host_range(bytes);
        else {
            lo = round_down(lo, CHUNK);
            bytes = round_up(hi - lo, CHUNK);

            if (area_of(lo, lo + 1)) {
                unlock(); free_maps(&maps); SetLastError(ERROR_INVALID_ADDRESS); return NULL;
            }
            if (!reserve_area(lo, bytes)) { unlock(); free_maps(&maps); return NULL; }
        }
        Area *a = lo ? add_area(lo, bytes, (type & MEM_WRITE_WATCH) != 0, &maps) : NULL;
        if (!a) {
            if (address && lo) {
                const u64 piece = 16ull << 30;
                for (u64 offset = 0; offset < bytes; offset += piece) {
                    u64 remaining = bytes - offset;
                    ps5_vrange_release((void *)(uintptr_t)(lo + offset), remaining < piece ? remaining : piece);
                }
            }
            unlock(); free_maps(&maps); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return NULL;
        }
        if (type & MEM_COMMIT) commit_pages(a, lo, lo + round_up(size, GPAGE));
        unlock();
        return (void *)(uintptr_t)lo;
    }
    Area *a = area_of(lo, hi);
    if (!a || !(type & MEM_COMMIT)) { unlock(); SetLastError(a ? ERROR_INVALID_PARAMETER : ERROR_INVALID_ADDRESS); return NULL; }
    commit_pages(a, lo, hi);
    unlock();
    return (void *)(uintptr_t)lo;
}

/* Decommits [lo, hi) of `a`: chunks left with nothing committed go back, the rest have the pages
 * zeroed (as Windows reads a recommitted page as zeros). (Under the lock.) */
static void decommit(Area *a, u64 lo, u64 hi) {
    for (u64 g = (lo - a->base) / GPAGE; g < (hi - a->base) / GPAGE; g++) {
        clear_bit(a->committed, g);
        if (a->watch) clear_bit(a->dirty, g);
    }
    for (u64 ci = (lo - a->base) / CHUNK; ci * CHUNK < hi - a->base; ci++) {
        if (!a->phys[ci]) continue;
        int any = 0;
        for (u64 g = ci * CHUNK / GPAGE; g < (ci + 1) * CHUNK / GPAGE && !any; g++) any = bit(a->committed, g);
        if (!any) { unmap_chunk(a, ci); continue; }
        u64 c = a->base + ci * CHUNK, from = lo > c ? lo : c, to = hi < c + CHUNK ? hi : c + CHUNK;
        if (a->watch)   /* (only the host pages zeroed opened, as written: a committed page beside them then counts
                         * as written too - never a write another thread makes meanwhile unseen) */
            for (u64 h = round_down(from, HPAGE); h < to; h += HPAGE) open_page(a, h - a->base);
        else
            ps4_mprotect((void *)(uintptr_t)c, CHUNK, PROT_RW);
        memset((void *)(uintptr_t)from, 0, to - from);
        if (a->watch)   /* (back to read-only where nothing committed is written) */
            for (u64 h = 0; h < CHUNK; h += HPAGE) {
                u64 first = (c - a->base + h) / GPAGE, written = 0;
                for (u64 g = 0; g < HPAGE / GPAGE; g++) written |= (u64)bit(a->dirty, first + g);
                if (!written) ps4_mprotect((void *)(uintptr_t)(c + h), HPAGE, PROT_R);
            }
    }
}

BOOL VirtualFree(LPVOID address, SIZE_T size, DWORD type) {
    u64 lo = round_down((u64)(uintptr_t)address, GPAGE);
    stack_ready();   /* lockfix50 */
    lock_at(type & MEM_RELEASE ? ML_RELEASE : ML_DECOMMIT, lo);   /* memlock diagnostic */
    if (type & MEM_RELEASE) {
        for (int i = 0; i < nareas; i++)
            if (areas[i].base == lo) {
                Area a = areas[i];
                for (u64 ci = 0; ci < a.size / CHUNK; ci++) if (a.phys[ci]) unmap_chunk(&a, ci);
                if (a.base >= HOST_BASE && a.base < HOST_END) {
                    /* (the host range stays reserved: ours, for reuse) */
                    if (nhost_free < 256) { host_free[nhost_free].base = a.base; host_free[nhost_free].size = a.size; nhost_free++; }
                } else ps4_munmap((void *)(uintptr_t)a.base, a.size);
                memmove(&areas[i], &areas[i + 1], sizeof *areas * (size_t)(nareas - i - 1));
                nareas--;
                unlock();
                free(a.committed);   /* lockfix50: (after the lock) */
                free(a.dirty);
                free(a.phys);
                return TRUE;
            }
        unlock();
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    if (type & MEM_DECOMMIT) {
        u64 hi = round_up((u64)(uintptr_t)address + size, GPAGE);
        Area *a = area_of(lo, hi);
        if (a) decommit(a, lo, hi);
        unlock();
        return a ? TRUE : FALSE;
    }
    unlock();
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

static int ps4_prot(DWORD protect) {
    switch (protect & 0xFF) {
    case PAGE_NOACCESS: return 0;
    case PAGE_READONLY: case PAGE_EXECUTE: case PAGE_EXECUTE_READ: return PROT_R;
    default: return PROT_RW;
    }
}

BOOL VirtualProtect(LPVOID address, SIZE_T size, DWORD protect, PDWORD old) {
    if (old) *old = PAGE_READWRITE;
    u64 lo = round_down((u64)(uintptr_t)address, HPAGE), hi = round_up((u64)(uintptr_t)address + size, HPAGE);
    stack_ready();   /* lockfix50 */
    lock_at(ML_PROTECT, lo);   /* memlock diagnostic */
    Area *a = area_of(lo, hi);
    if (!a) {
        unlock();
        return ps4_mprotect((void *)(uintptr_t)lo, hi - lo, ps4_prot(protect)) == 0;
    }
    for (u64 ci = (lo - a->base) / CHUNK; ci * CHUNK < hi - a->base; ci++)
        if (!a->phys[ci] && !map_chunk(a, ci)) { unlock(); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    ps4_mprotect((void *)(uintptr_t)lo, hi - lo, ps4_prot(protect));
    unlock();
    return TRUE;
}

/* The run of pages from the address with the same state: committed or reserved in an area, or
 * the free gap up to the next one. */
SIZE_T VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION *info, SIZE_T length) {
    if (length < sizeof *info) return 0;
    u64 at = round_down((u64)(uintptr_t)address, GPAGE);
    memset(info, 0, sizeof *info);
    stack_ready();   /* lockfix50 */
    lock_at(ML_QUERY, at);   /* memlock diagnostic */
    Area *a = area_of(at, at + 1);
    if (!a) {
        u64 next = ~0ull;
        for (int i = 0; i < nareas; i++) if (areas[i].base > at && areas[i].base < next) next = areas[i].base;
        unlock();
        if (next == ~0ull) return 0;
        info->BaseAddress = (void *)(uintptr_t)at;
        info->RegionSize = next - at;
        info->State = MEM_FREE;
        info->Protect = PAGE_NOACCESS;
        return sizeof *info;
    }
    u64 g = (at - a->base) / GPAGE, end = a->size / GPAGE;
    int state = bit(a->committed, g);
    u64 e = g + 1;
    while (e < end) {
        if (!(e & 7) && e + 8 <= end && a->committed[e >> 3] == (state ? 0xFF : 0)) { e += 8; continue; }
        if (bit(a->committed, e) != state) break;
        e++;
    }
    info->BaseAddress = (void *)(uintptr_t)at;
    info->AllocationBase = (void *)(uintptr_t)a->base;
    info->RegionSize = (e - g) * GPAGE;
    info->State = state ? MEM_COMMIT : MEM_RESERVE;
    info->Protect = state ? PAGE_READWRITE : PAGE_NOACCESS;
    info->Type = MEM_PRIVATE;
    unlock();
    return sizeof *info;
}

/* ---- the write watch ------------------------------------------------------------------------ */
const char *rt_ww_mode(void) { return "page protection (direct memory mapped on first touch)"; }

int rt_ww_fault(void *address) { return rt_ps4_fault(address, 1); }

/* Before a system call writes [p, p + n): its committed pages mapped, and written (opened) where
 * watched. */
void rt_ww_prepare_write(void *p, size_t n) {
    if (!n) return;
    u64 lo = (u64)(uintptr_t)p, hi = lo + n;
    stack_ready();   /* lockfix50 */
    lock_at(ML_PREPARE, lo);   /* memlock diagnostic */
    for (u64 at = round_down(lo, GPAGE); at < hi;) {
        Area *a = area_of(at, at + 1);
        if (!a) { at += GPAGE; continue; }
        u64 end = hi < a->base + a->size ? hi : a->base + a->size;
        for (u64 ci = (at - a->base) / CHUNK; a->base + ci * CHUNK < end; ci++) {
            u64 c = a->base + ci * CHUNK;
            int any = 0;
            for (u64 g = ci * CHUNK / GPAGE; g < (ci + 1) * CHUNK / GPAGE && !any; g++) any = bit(a->committed, g);
            if (!any || (!a->phys[ci] && !map_chunk(a, ci))) continue;
            if (a->watch)
                for (u64 h = c > round_down(at, HPAGE) ? c : round_down(at, HPAGE); h < end && h < c + CHUNK; h += HPAGE)
                    open_page(a, h - a->base);
        }
        at = end;
    }
    unlock();
}

/* Whether stores to all of [p, p + n) can go through (committed memory of ours): else an EFAULT
 * is real. */
int rt_ww_storable(const void *p, size_t n) {
    u64 lo = round_down((u64)(uintptr_t)p, GPAGE), hi = round_up((u64)(uintptr_t)p + n, GPAGE);
    stack_ready();   /* lockfix50 */
    lock_at(ML_STORABLE, lo);   /* memlock diagnostic */
    Area *a = area_of(lo, hi);
    int ok = a != NULL;
    for (u64 g = a ? (lo - a->base) / GPAGE : 0; ok && g < (hi - (a ? a->base : 0)) / GPAGE; g++) ok = bit(a->committed, g);
    unlock();
    return ok;
}

UINT GetWriteWatch(DWORD flags, PVOID base, SIZE_T size, PVOID *addresses, ULONG_PTR *count, ULONG *granularity) {
    u64 lo = round_down((u64)(uintptr_t)base, GPAGE), hi = round_up((u64)(uintptr_t)base + size, GPAGE);
    if (granularity) *granularity = (ULONG)GPAGE;
    stack_ready();   /* lockfix50 */
    lock_at(ML_GETWATCH, lo);   /* memlock diagnostic */
    Area *a = area_of(lo, hi);
    if (!a || !a->watch || !count) { unlock(); SetLastError(ERROR_INVALID_PARAMETER); return 1; }
    ULONG_PTR cap = *count, n = 0;
    u64 first = (lo - a->base) / GPAGE, last = (hi - a->base) / GPAGE, run = ~0ull;
    for (u64 g = first; g < last && n < cap;) {
        if (!(g & 7) && g + 8 <= last && !a->dirty[g >> 3]) { g += 8; continue; }
        if (bit(a->dirty, g)) {
            addresses[n++] = (void *)(uintptr_t)(a->base + g * GPAGE);
            if (flags & WRITE_WATCH_FLAG_RESET) {
                clear_bit(a->dirty, g);
                u64 h = round_down(g * GPAGE, HPAGE);
                if (h != run && a->phys[h / CHUNK]) {   /* (each host page made read-only once) */
                    ps4_mprotect((void *)(uintptr_t)(a->base + h), HPAGE, PROT_R);
                    run = h;
                }
            }
        }
        g++;
    }
    unlock();
    *count = n;
    return 0;
}

UINT ResetWriteWatch(LPVOID base, SIZE_T size) {
    u64 lo = round_down((u64)(uintptr_t)base, GPAGE), hi = round_up((u64)(uintptr_t)base + size, GPAGE);
    stack_ready();   /* lockfix50 */
    lock_at(ML_RESETWATCH, lo);   /* memlock diagnostic */
    Area *a = area_of(lo, hi);
    if (!a || !a->watch) { unlock(); return 1; }
    for (u64 h = round_down(lo - a->base, HPAGE); h < hi - a->base; h += HPAGE) {
        int written = 0;
        for (u64 g = h / GPAGE; g < (h + HPAGE) / GPAGE; g++) {
            if (g * GPAGE >= lo - a->base && g * GPAGE < hi - a->base && bit(a->dirty, g)) { clear_bit(a->dirty, g); written = 1; }
        }
        if (!written) continue;
        int still = 0;   /* (pages of the host page outside the range keep it writable) */
        for (u64 g = h / GPAGE; g < (h + HPAGE) / GPAGE; g++) still |= bit(a->dirty, g);
        if (!still && a->phys[h / CHUNK]) ps4_mprotect((void *)(uintptr_t)(a->base + h), HPAGE, PROT_R);
    }
    unlock();
    return 0;
}

/* ---- thread and fiber stacks ---------------------------------------------------------------- */
/* A stack of `size` from the host range: all committed but its lowest chunk (the guard: an
 * overflow faults), its top `eager` bytes mapped now (system calls with buffers on the stack
 * cannot fault them in). The reservation's base, for VirtualFree(MEM_RELEASE); NULL if none. */
void *rt_ps4_stack(size_t size, size_t eager) {
    size = (size_t)round_up(size < (1u << 20) ? (1u << 20) : size, CHUNK) + CHUNK;
    u8 *base = VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_READWRITE);
    if (!base) return NULL;
    VirtualAlloc(base + CHUNK, size - CHUNK, MEM_COMMIT, PAGE_READWRITE);
    if (eager > size - CHUNK) eager = size - CHUNK;
    rt_ww_prepare_write(base + size - eager, eager);
    return base;
}

