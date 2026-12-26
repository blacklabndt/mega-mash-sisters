/*
 * PS5 Platform - the title heap (include/ps5platform/heap.h).
 * Copyright (C) 2026 Mihawk
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copied from the PS5 payload SDK of mihawk-99 (revision 55a2de04e336) and
 * CHANGED for this port on 2026-12-14: reserve_range tries fixed places that
 * leave the game's own memory free; and on 2026-12-25: the bytes in use are
 * kept as a running total, so the statistics no longer walk every block.
 * It may differ from the original elsewhere.
 *
 * One reserved range holds every segment dlmalloc maps (src/dlmalloc/
 * mspace.c). A segment is direct memory allocated for it and mapped at a
 * fixed address in the range, first fit; when dlmalloc returns one, it is
 * unmapped, the range is reserved again under it, and the direct memory is
 * released. dlmalloc joins a segment to the one before it when the two are
 * adjacent, so a return can span several of the segments recorded here.
 *
 * The heap is several dlmalloc mspaces, its arenas, which map their
 * segments from the one range. A thread allocates from the arena it was
 * given at its first allocation, round robin, so threads allocating at once
 * wait on each other only when they share one: with one lock over the heap,
 * RADV's shader compiles took twice as long on eight threads (measured on the
 * host, 2026-09-28), and a title compiles pipelines on several. Each block
 * records its arena (dlmalloc's FOOTERS), so a free or realloc from any
 * thread goes to the arena the block came from. Arenas map and return
 * segments under a lock of the table's own.
 */
#include "ps5platform/heap.h"

#include "placement.h"
#include <ps5platform/shm.h>
#include "ps5platform/kernel.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

/* src/dlmalloc/mspace.c */
typedef void *mspace;
mspace create_mspace(size_t capacity, int locked);
void *mspace_malloc(mspace space, size_t bytes);
void *mspace_calloc(mspace space, size_t count, size_t bytes);
void *mspace_realloc(mspace space, void *pointer, size_t bytes);
void *mspace_memalign(mspace space, size_t alignment, size_t bytes);
size_t mspace_usable_size(const void *pointer);
void mspace_free(mspace space, void *pointer);
size_t ps5p_mspace_in_use(mspace space);
int ps5p_mspace_trim(mspace space);


/* Enough segments of the arenas' 2 MiB granularity (src/dlmalloc/mspace.c) to
 * fill the whole range: 16 GiB / 2 MiB. */
#define HEAP_MAX_SEGMENTS 8192
/* Left unmapped between two mappings, so that dlmalloc never joins them into
 * one segment. It gives a segment back only whole, and one that grew by
 * joining is held by any block left anywhere in it: after a title had compiled
 * its shaders its heap stayed at 3.4 GiB mapped with 0.7 GiB in use, and the
 * game beside it ran out of direct memory. Apart, the segments nothing is left
 * in go back wherever they lie (2.2 GiB mapped in the same run). */
#define HEAP_GAP HEAP_UNIT
#define HEAP_UNIT PS5P_DIRECT_UNIT
#define HEAP_PROTECTION (PS5_KERNEL_PROT_CPU_READ | PS5_KERNEL_PROT_CPU_WRITE)

struct heap_segment {
   size_t offset;
   size_t bytes;
   int64_t direct_start;
};

/* Sorted by offset. */
static struct heap_segment segments[HEAP_MAX_SEGMENTS];
static unsigned segment_count;
static size_t mapped_bytes, peak_bytes;
static unsigned long long libc_fallbacks;

static uintptr_t range_base;
static size_t range_bytes;

#define HEAP_ARENAS 8

/* 0 none, 1 in progress, 2 ready, 3 refused. */
static int range_state;
static mspace arenas[HEAP_ARENAS];
static int arena_states[HEAP_ARENAS];
static unsigned arena_next;
static pthread_key_t arena_key;
static pthread_once_t arena_key_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t segment_lock = PTHREAD_MUTEX_INITIALIZER;

static bool
reserve_range(void)
{
   /* These CPU windows leave the translated guest, scratch and both GPU
    * windows free. Only accept a normal exact reservation of the full heap. */
   static const uintptr_t candidate_gib[] = {32, 16, 48, 240};
   for (size_t i = 0; i < sizeof candidate_gib / sizeof candidate_gib[0]; ++i) {
      uintptr_t base = candidate_gib[i] << 30;
      if (ps5_vrange_reserve_at((void *)base, PS5_HEAP_RANGE) == 0) {
         range_base = base;
         range_bytes = PS5_HEAP_RANGE;
         return true;
      }
   }
   return false;
}

static void *
heap_map_locked(size_t bytes)
{
   bytes = ps5p_round_up(bytes, HEAP_UNIT);
   if (bytes == 0 || segment_count >= HEAP_MAX_SEGMENTS)
      return (void *)-1;

   unsigned slot = 0;
   size_t offset = 0;
   for (; slot < segment_count; slot++) {
      if (segments[slot].offset - offset >= bytes + HEAP_GAP)
         break;
      offset = segments[slot].offset + segments[slot].bytes + HEAP_GAP;
   }
   if (offset > range_bytes || range_bytes - offset < bytes)
      return (void *)-1;

   int64_t start = -1;
   if (ps5p_allocate_direct(bytes, &start) != 0)
      return (void *)-1;
   void *const at = (void *)(range_base + offset);
   void *mapped = at;
   if (sceKernelMapDirectMemory(&mapped, bytes, HEAP_PROTECTION, PS5_KERNEL_MAP_FIXED, start,
                                HEAP_UNIT) != 0 ||
       mapped != at) {
      sceKernelReleaseDirectMemory(start, bytes);
      return (void *)-1;
   }

   memmove(&segments[slot + 1], &segments[slot],
           (segment_count - slot) * sizeof(segments[0]));
   segments[slot] = (struct heap_segment){.offset = offset, .bytes = bytes, .direct_start = start};
   segment_count++;
   mapped_bytes += bytes;
   if (mapped_bytes > peak_bytes)
      peak_bytes = mapped_bytes;
   return at;
}

void *
ps5p_heap_map(size_t bytes)
{
   pthread_mutex_lock(&segment_lock);
   void *const at = heap_map_locked(bytes);
   pthread_mutex_unlock(&segment_lock);
   return at;
}

static int
heap_unmap_locked(void *address, size_t bytes)
{
   if ((uintptr_t)address < range_base)
      return -1;
   const size_t offset = (uintptr_t)address - range_base;
   unsigned first = 0;
   while (first < segment_count && segments[first].offset < offset)
      first++;
   if (first == segment_count || segments[first].offset != offset)
      return -1;
   /* The segments must tile the span exactly: dlmalloc returns whole
    * segments, joined or not, and treats a refusal as nothing returned. */
   unsigned last = first;
   size_t covered = 0;
   while (last < segment_count && covered < bytes &&
          segments[last].offset == offset + covered) {
      covered += segments[last].bytes;
      last++;
   }
   if (covered != bytes)
      return -1;

   for (unsigned i = first; i < last; i++) {
      void *at = (void *)(range_base + segments[i].offset);
      sceKernelMunmap(at, segments[i].bytes);
      sceKernelReserveVirtualRange(&at, segments[i].bytes, PS5_KERNEL_MAP_FIXED, PS5P_PAGE);
      sceKernelReleaseDirectMemory(segments[i].direct_start, segments[i].bytes);
      mapped_bytes -= segments[i].bytes;
   }
   memmove(&segments[first], &segments[last], (segment_count - last) * sizeof(segments[0]));
   segment_count -= last - first;
   return 0;
}

int
ps5p_heap_unmap(void *address, size_t bytes)
{
   pthread_mutex_lock(&segment_lock);
   const int result = heap_unmap_locked(address, bytes);
   pthread_mutex_unlock(&segment_lock);
   return result;
}

/* Once, by whichever thread asks first; the others wait for it. */
static bool
once(int *state, bool (*make)(void *), void *context)
{
   int seen = __atomic_load_n(state, __ATOMIC_ACQUIRE);
   if (seen == 0 &&
       __atomic_compare_exchange_n(state, &seen, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      __atomic_store_n(state, make(context) ? 2 : 3, __ATOMIC_RELEASE);
   /* A real-time waiter must let a preempted initializer run. sched_yield
    * need not schedule a lower-priority owner on the same CPU. */
   while ((seen = __atomic_load_n(state, __ATOMIC_ACQUIRE)) == 1) {
      const struct timespec pause = {0, 50000};
      nanosleep(&pause, NULL);
   }
   return seen == 2;
}

static bool
make_range(void *unused)
{
   (void)unused;
   return reserve_range();
}

static bool
make_arena(void *slot)
{
   mspace *const arena = slot;
   *arena = create_mspace(0, 1);
   return *arena != NULL;
}

static mspace
arena(unsigned index)
{
   return once(&arena_states[index], make_arena, &arenas[index]) ? arenas[index] : NULL;
}

static void
make_arena_key(void)
{
   pthread_key_create(&arena_key, NULL);
}

/* The calling thread's arena: given at its first allocation (the key's
 * values are the arena's index plus one), made when first given. An arena
 * that cannot be made leaves its threads the first one. */
static mspace
title_heap(void)
{
   if (!once(&range_state, make_range, NULL))
      return NULL;
   pthread_once(&arena_key_once, make_arena_key);
   uintptr_t slot = (uintptr_t)pthread_getspecific(arena_key);
   if (slot == 0) {
      slot = __atomic_fetch_add(&arena_next, 1, __ATOMIC_RELAXED) % HEAP_ARENAS + 1;
      pthread_setspecific(arena_key, (void *)slot);
   }
   const mspace space = arena((unsigned)slot - 1);
   return space || slot == 1 ? space : arena(0);
}

/* A block's own arena frees and resizes it, whichever is named (FOOTERS). */
static mspace
any_arena(void)
{
   return arenas[0];
}

bool
ps5_heap_owns(const void *pointer)
{
   if (__atomic_load_n(&range_state, __ATOMIC_ACQUIRE) != 2)
      return false;
   return (uintptr_t)pointer - range_base < range_bytes;
}

/* The bytes in use, kept as they are taken and given back, so that a report need not count them. In several slots by
 * the block's address: arenas have segments of their own, so threads of different arenas rarely share a slot. */
#define TALLY_SLOTS 16
static struct {
   _Alignas(64) int64_t bytes;
} tally[TALLY_SLOTS];

static void
tally_add(const void *pointer, int64_t bytes)
{
   __atomic_fetch_add(&tally[(uintptr_t)pointer >> 21 & (TALLY_SLOTS - 1)].bytes, bytes, __ATOMIC_RELAXED);
}

/* A block of the caller's, with its two words of dlmalloc's (FOOTERS). */
static size_t
block_bytes(const void *pointer)
{
   return mspace_usable_size(pointer) + 2 * sizeof(size_t);
}

static void *
tally_taken(void *pointer)
{
   if (pointer)
      tally_add(pointer, (int64_t)block_bytes(pointer));
   return pointer;
}

void
ps5_heap_stats(struct ps5_heap_stats *stats)
{
   const bool ready = __atomic_load_n(&range_state, __ATOMIC_ACQUIRE) == 2;
   stats->range_base = ready ? range_base : 0;
   stats->range_bytes = ready ? range_bytes : 0;
   /* Read without the segment lock: a report, not a decision. */
   stats->mapped_bytes = mapped_bytes;
   stats->peak_bytes = peak_bytes;
   stats->segments = segment_count;
   stats->arenas = 0;
   for (unsigned i = 0; i < HEAP_ARENAS; i++)
      stats->arenas += __atomic_load_n(&arena_states[i], __ATOMIC_ACQUIRE) == 2;
   stats->libc_fallbacks = __atomic_load_n(&libc_fallbacks, __ATOMIC_RELAXED);
   /* The running total: no arena is locked or walked. Slightly under the count below, which has the arenas' own
    * records too. */
   int64_t total = 0;
   for (unsigned i = 0; i < TALLY_SLOTS; i++)
      total += __atomic_load_n(&tally[i].bytes, __ATOMIC_RELAXED);
   stats->in_use_bytes = total > 0 ? (size_t)total : 0;
}

/* The blocks in use counted one by one, for diagnosis only: 13 to 24 ms on the console with 0.5 to 0.7 GB in use, and an
 * arena's own allocations and frees wait while it is counted. */
size_t
ps5p_heap_count_in_use(void)
{
   size_t bytes = 0;
   for (unsigned i = 0; i < HEAP_ARENAS; i++)
      if (__atomic_load_n(&arena_states[i], __ATOMIC_ACQUIRE) == 2)
         bytes += ps5p_mspace_in_use(arenas[i]);
   return bytes;
}

void
ps5_heap_trim(void)
{
   for (unsigned i = 0; i < HEAP_ARENAS; i++)
      if (__atomic_load_n(&arena_states[i], __ATOMIC_ACQUIRE) == 2)
         ps5p_mspace_trim(arenas[i]);
}

void
ps5p_heap_count_fallback(void)
{
   __atomic_fetch_add(&libc_fallbacks, 1, __ATOMIC_RELAXED);
}

/* ------------------------------------------------------------ the heap */

void *
ps5_heap_malloc(size_t bytes)
{
   const mspace space = title_heap();
   return space ? tally_taken(mspace_malloc(space, bytes)) : NULL;
}

void *
ps5_heap_calloc(size_t count, size_t bytes)
{
   const mspace space = title_heap();
   return space ? tally_taken(mspace_calloc(space, count, bytes)) : NULL;
}

void *
ps5_heap_memalign(size_t alignment, size_t bytes)
{
   const mspace space = title_heap();
   return space ? tally_taken(mspace_memalign(space, alignment, bytes)) : NULL;
}

void *
ps5_heap_realloc(void *pointer, size_t bytes)
{
   if (!pointer)
      return ps5_heap_malloc(bytes);
   const size_t before = block_bytes(pointer);
   void *const moved = mspace_realloc(any_arena(), pointer, bytes);
   if (moved) {   /* (not resized: the old block is still there) */
      tally_add(pointer, -(int64_t)before);
      tally_taken(moved);
   }
   return moved;
}

void
ps5_heap_free(void *pointer)
{
   if (!pointer)
      return;
   tally_add(pointer, -(int64_t)block_bytes(pointer));   /* (first: afterwards the block is no longer ours to read) */
   mspace_free(any_arena(), pointer);
}

size_t
ps5_heap_usable_size(const void *pointer)
{
   return pointer ? mspace_usable_size(pointer) : 0;
}

