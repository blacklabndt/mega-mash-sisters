/* PS5 frame generation, the display queue's half (frame_gen.h). Included by ipc_vi.c only, with PS5_FRAME_GEN. */
#ifndef PS5_FRAME_GEN_VI_H
#define PS5_FRAME_GEN_VI_H
#include "ps5/frame_gen.h"

u64 lat53_enq, lat53_acq, lat53_deq;

/* ---- the traces: pictures numbered as their buffers are handed out ---- */
static unsigned vi_number, vi_number_of[SLOTS], vi_queued_last, vi_blocked;
static u64 vi_dequeued_at[SLOTS], vi_blocked_at;
unsigned latest42(void) { return __atomic_load_n(&vi_queued_last, __ATOMIC_ACQUIRE); }
static void fg_vi_dequeued(int slot) {   /* (under queue.lock) slot -1: the game was told to wait */
    if (slot < 0) { if (!vi_blocked++) vi_blocked_at = rt_now_ns(); return; }
    vi_number_of[slot] = ++vi_number;
    vi_dequeued_at[slot] = rt_now_ns();
    if (vi_blocked) event37(pick37(1), 155, vi_number, vi_blocked_at, vi_dequeued_at[slot], vi_blocked, (u64)slot, 0);
    vi_blocked = 0;
}

/* ---- the queue's order for the GPU thread ----
 * Written under queue.lock, read without it: a reader holds the renderer's lock, and must never wait for queue.lock too.
 * vi_rev is odd while the addresses change. */
static unsigned vi_rev;
static u64 vi_head, vi_second, vi_third, vi_acquired, vi_epoch;

static u64 vi_guest(int slot) {   /* the guest address of a slot's picture (its NvGraphicBuffer), 0 unknown */
    if (slot < 0 || queue.slots[slot].buffer_size < 136) return 0;
    u32 w[34];
    memcpy(w, queue.slots[slot].buffer, sizeof w);
    if (w[3] != 0x47424652 || !w[32] || w[32] >= NVMAP_MAX || !gpu_maps[w[32]].addr) return 0;
    return gpu_maps[w[32]].addr + w[33];
}
static void vi_publish(int taken) {   /* (under queue.lock) taken: a picture was taken for this refresh */
    int at[3] = {-1, -1, -1}, shown_now = -1;
    for (int i = 0; i < SLOTS; i++) {
        if (queue.slots[i].state == ACQUIRED) shown_now = i;
        if (queue.slots[i].state != QUEUED) continue;
        int k = 0;
        while (k < 3 && at[k] >= 0 && queue.slots[at[k]].queued_at <= queue.slots[i].queued_at) k++;
        if (k == 3) continue;
        for (int j = 2; j > k; j--) at[j] = at[j - 1];
        at[k] = i;
    }
    __atomic_add_fetch(&vi_rev, 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&vi_head, vi_guest(at[0]), __ATOMIC_RELEASE);
    __atomic_store_n(&vi_second, vi_guest(at[1]), __ATOMIC_RELEASE);
    __atomic_store_n(&vi_third, vi_guest(at[2]), __ATOMIC_RELEASE);
    __atomic_store_n(&vi_acquired, vi_guest(shown_now), __ATOMIC_RELEASE);
    if (taken) __atomic_add_fetch(&vi_epoch, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&vi_rev, 1, __ATOMIC_SEQ_CST);
}
u64 lm_epoch(void) { return __atomic_load_n(&vi_epoch, __ATOMIC_ACQUIRE); }
int lm_position(u64 guest, u64 *epoch, unsigned *snapshot) {
    for (int tries = 0; tries < 4; tries++) {
        unsigned rev = __atomic_load_n(&vi_rev, __ATOMIC_ACQUIRE);
        if (rev & 1) continue;
        u64 a = __atomic_load_n(&vi_head, __ATOMIC_ACQUIRE), b = __atomic_load_n(&vi_second, __ATOMIC_ACQUIRE);
        u64 d = __atomic_load_n(&vi_third, __ATOMIC_ACQUIRE), c = __atomic_load_n(&vi_acquired, __ATOMIC_ACQUIRE);
        *epoch = lm_epoch();
        if (rev != __atomic_load_n(&vi_rev, __ATOMIC_SEQ_CST)) continue;
        *snapshot = !!a + !!b + !!d + 8 * (b && b == guest) + 16 * (a && a == guest) + 32 * (c && c == guest);
        return a == guest ? 0 : b == guest ? 1 : d == guest ? 2 : c == guest ? -2 : !a ? 0 : !b ? 1 : -1;
    }
    return -1;
}

static void fg_vi_queued(int slot) {   /* (under queue.lock) */
    __atomic_store_n(&vi_queued_last, vi_number_of[slot], __ATOMIC_RELEASE);
    vi_publish(0);
    unsigned f = pick37(1), waiting = 0;
    if (!f) return;
    u64 g = vi_guest(slot);
    event37(f, 150, vi_number_of[slot], vi_dequeued_at[slot], queue.slots[slot].queued_at, g ? (g ^ (g >> 32)) * 2654435761u & 0xffffffffull : 0,
            (u64)slot, queue.slots[slot].gpu_mark);
    for (int i = 0; i < SLOTS; i++) waiting += queue.slots[i].state == QUEUED;
    event37(f, 143, waiting, queue.slots[slot].queued_at, lm_epoch(), queue.slots[slot].gpu_mark, (u64)slot, 0);
}

/* ---- the refresh signalled early, the midpoint ---- */
static int vi_signalled;   /* (vsync thread) this refresh was signalled already */
void lm_signal_once(void) {
    if (vi_signalled) return;
    vi_signalled = 1;
    kernel_signal_event(queue.vsync_event);
}
int lm_peek(int final) {
    int first = -1;
    queue_lock();
    for (int i = 0; i < SLOTS; i++)
        if (queue.slots[i].state == QUEUED && (first < 0 || queue.slots[i].queued_at < queue.slots[first].queued_at)) first = i;
    u64 guest = vi_guest(first), at = first >= 0 ? queue.slots[first].queued_at : 0;
    queue_unlock();
    return lm_midpoint(guest, final, at);
}

/* ---- one refresh of hold, and buffers given back at once ----
 * When generated pictures keep coming too late for their midpoint, one refresh shows nothing new, so one more picture is
 * queued from then on ([rephase]); for the next 600 refreshes the buffer on screen goes back to the game as soon as its
 * Present returned (it is copied into the swap chain by then), so that the third buffer is not missed. */
static struct { unsigned pending, quiet, burst, holds, misses, claims, claims_early; int prime, retire; u64 from; } fgq;
static struct { u64 submitted, retired, guest; unsigned depth; } fgq_scan;

static void fg_vi_refresh(void) {   /* (vsync thread, right after display_wait_tick, no lock held) */
    int armed = lm_armed();
    u64 from = rt_now_ns(), head = __atomic_load_n(&vi_head, __ATOMIC_ACQUIRE);
    fgq.from = from;
    if (armed && lm_before_claim(head, from)) {   /* (up to 0.9 ms for the last draw of the picture about to be taken) */
        fgq.claims++;
        for (;;) {
            SwitchToThread();
            u64 now = rt_now_ns();
            if (!lm_before_claim(head, now)) { fgq.claims_early++; break; }
            if (now - from >= 900000) break;
        }
        if (fgq.claims % 120 == 0) fprintf(stderr, "[claim] attempts=%u ended_early=%u\n", fgq.claims, fgq.claims_early);
    }
    int request = lm_prime_queue();
    if (fgq.quiet) fgq.quiet--;
    if (!armed) fgq.pending = fgq.burst = 0;
    if (request && !fgq.quiet) fgq.pending = 6;
    fgq.prime = fgq.pending && lm_retry_ok();
    if (fgq.pending) fgq.pending--;
    if (fgq.prime) fgq.burst = 600;
    fgq.retire = fgq.burst != 0;
    if (fgq.burst) fgq.burst--;
}
static int fg_vi_hold(void) {   /* (under queue.lock, before the take) 1: show nothing new at this refresh */
    if (!fgq.retire) return 0;
    int waiting = 0, active = 0, available = 0, hold = 0;
    for (int i = 0; i < SLOTS; i++) {
        if (!queue.slots[i].has_buffer) continue;
        waiting += queue.slots[i].state == QUEUED;
        active += queue.slots[i].state == ACQUIRED;
        available += queue.slots[i].state == FREE || queue.slots[i].state == DEQUEUED;
    }
    if (!waiting) return 0;
    if (waiting >= 3) { fgq.retire = 0; fgq.burst = 0; }
    if (fgq.prime) {
        if (waiting == 1 && available && active <= 1) { hold = 1; fgq.retire = 0; fgq.pending = 0; fgq.quiet = 120; fgq.holds++; }
        else fgq.misses++;
        fprintf(stderr, "[rephase] held=%u missed=%u pending=%u queued=%d active=%d available=%d\n", fgq.holds, fgq.misses, fgq.pending, waiting, active, available);
    }
    return hold;
}
static void fg_vi_taken(int slot, u64 dequeued) {   /* (under queue.lock, after the take) slot -1: none */
    if (slot >= 0) {
        lat53_enq = queue.slots[slot].queued_at; lat53_acq = rt_now_ns(); lat53_deq = dequeued;
        fgq_scan.submitted = ac24_submit(); fgq_scan.retired = ac24_retire();
        fgq_scan.guest = vi_guest(slot); fgq_scan.depth = (unsigned)shown_left;
    }
    vi_publish(slot >= 0);
    unsigned f = pick37(1), waiting = 0, available = 0, active = 0;
    if (!f) return;
    for (int i = 0; i < SLOTS; i++) {   /* (after the take: the old trace counted before it) */
        if (!queue.slots[i].has_buffer) continue;
        waiting += queue.slots[i].state == QUEUED;
        available += queue.slots[i].state == FREE || queue.slots[i].state == DEQUEUED;
        active += queue.slots[i].state == ACQUIRED;
    }
    if (slot >= 0) event37(f, 151, vi_number_of[slot], rt_now_ns(), lm_epoch(), waiting, available, active);
    event37(f, 141, waiting + 16 * available + 256 * active + 4096 * (slot >= 0) + 8192 * !!fgq.prime + 16384 * !!fgq.retire,
            fgq.from, rt_now_ns(), lm_epoch(), slot >= 0 ? rt_now_ns() - queue.slots[slot].queued_at : 0, slot >= 0 ? shown_mark : 0);
}
static void fg_vi_drawn(u64 start, u64 waited) {   /* (vsync thread, what was submitted before the picture was queued has run) */
    ac24_scan(lm_epoch(), shown_mark, fgq_scan.submitted, fgq_scan.retired, ac24_retire(), waited - start, fgq_scan.depth, fgq_scan.guest);
    event37(pick37(1), 142, fgq_scan.depth, start, waited, lm_epoch(), fgq_scan.submitted, fgq_scan.retired);
}
static void fg_vi_presented(void) {   /* (vsync thread, the Present returned, before the game hears of a free buffer) */
    if (!fgq.retire || shown_slot < 0) return;
    queue_lock();
    if (queue.slots[shown_slot].state == ACQUIRED) { queue.slots[shown_slot].state = FREE; vi_publish(0); }
    queue_unlock();
}
#endif
