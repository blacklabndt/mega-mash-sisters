/* PS5: what the display queue's consumer (ipc_vi.c's vsync thread) measures of each picture. Included by ipc_vi.c only.
 *
 * Measuring only: nothing here changes when a picture is taken, shown or given back. Two lines, every 300 refreshes:
 *
 * [fg53-lat]    the old port's line, same keys: enq_acq (queued to taken), enq_disp (queued to the return of the Present that
 *               shows it, mean and longest), deq_disp (handed to the game to that return). mode=plain: no frame generation,
 *               so fg, aa, gen, lagged, starts and exits are 0. Scan-out comes after the Present's return and is not in it.
 * [vi-cadence]  ticks: refreshes; shown: pictures; empty: refreshes with nothing queued; undrawn: pictures taken while the
 *               submission that draws them had not finished on the GPU thread (they may show the buffer's old content);
 *               long: shown over 1.5 refreshes after the one before; gap_max: the longest of those times; wake_max: the
 *               vsync thread's longest delay from one refresh to the next; gpu_wait, present: mean and longest times;
 *               depth: pictures still queued behind the one taken, summed. Times in us. */
#ifndef PS5_PACING_H
#define PS5_PACING_H

#define PACE_REFRESH_NS 16683333ull   /* 1001 / 60000 s */

static u64 pace_dequeued_at[SLOTS];   /* (under the queue's lock) when DequeueBuffer handed the slot out */
static struct {
    u64 taken, queued, dequeued;      /* the picture being shown; taken 0: none */
    u64 last_tick, last_shown;
    u32 total, ticks, shown, empty, undrawn, over, depth;
    u64 gap_max, wake_max, gpu_sum, gpu_max, present_sum, present_max;
    u32 acquired, displayed;
    u64 acquire_sum, display_sum, display_max, full_sum;
} pace;

static void pace_dequeued(int slot) { pace_dequeued_at[slot] = rt_now_ns(); }

/* (vsync thread, under the queue's lock, right after the take) slot -1: nothing to show at this refresh */
static void pace_take(int slot, int drawn, int depth) {
    u64 now = rt_now_ns();
    if (pace.last_tick && now - pace.last_tick > pace.wake_max) pace.wake_max = now - pace.last_tick;
    pace.last_tick = now;
    pace.ticks++;
    pace.taken = 0;
    if (slot < 0) { pace.empty++; return; }
    pace.taken = now;
    pace.queued = queue.slots[slot].queued_at;
    pace.dequeued = pace_dequeued_at[slot];
    pace.undrawn += !drawn;
    pace.depth += (u32)depth;
    if (pace.queued && now >= pace.queued && now - pace.queued < 500000000ull) { pace.acquire_sum += now - pace.queued; pace.acquired++; }
}

/* (vsync thread) the picture's Present has returned; start: before the wait for the GPU thread, waited: after it */
static void pace_shown(u64 start, u64 waited) {
    u64 now = rt_now_ns();
    if (!pace.taken) return;
    pace.shown++;
    if (pace.last_shown) {
        u64 gap = now - pace.last_shown;
        if (gap > pace.gap_max) pace.gap_max = gap;
        pace.over += gap > PACE_REFRESH_NS * 3 / 2;
    }
    pace.last_shown = now;
    pace.gpu_sum += waited - start;
    if (waited - start > pace.gpu_max) pace.gpu_max = waited - start;
    pace.present_sum += now - waited;
    if (now - waited > pace.present_max) pace.present_max = now - waited;
    if (pace.queued && pace.dequeued && pace.dequeued <= pace.queued && now >= pace.queued && now - pace.dequeued < 500000000ull) {
        u64 t = now - pace.queued;
        pace.display_sum += t;
        pace.full_sum += now - pace.dequeued;
        if (t > pace.display_max) pace.display_max = t;
        pace.displayed++;
    }
}

/* (vsync thread, once a refresh, after the refresh has been signalled to the game) */
static void pace_report(void) {
    if (pace.ticks < 300) return;
    pace.total += pace.ticks;
#define PACE_US(sum, n) (unsigned long long)((n) ? (sum) / (n) / 1000 : 0)
#ifndef PS5_FRAME_GEN   /* (the frame generation layer prints its own) */
    fprintf(stderr, "[fg53-lat] mode=plain frame=%u n=%u fg=0 aa=0 gen=0 lagged=0 starts=0 exits=0 enq_acq_us=%llu enq_disp_us=%llu max_us=%llu deq_disp_us=%llu\n",
            pace.total, pace.displayed, PACE_US(pace.acquire_sum, pace.acquired), PACE_US(pace.display_sum, pace.displayed),
            (unsigned long long)(pace.display_max / 1000), PACE_US(pace.full_sum, pace.displayed));
#endif
    fprintf(stderr, "[vi-cadence] ticks=%u shown=%u empty=%u undrawn=%u long=%u gap_max=%llu wake_max=%llu gpu_wait=%llu gpu_wait_max=%llu present=%llu present_max=%llu depth=%u\n",
            pace.ticks, pace.shown, pace.empty, pace.undrawn, pace.over, (unsigned long long)(pace.gap_max / 1000),
            (unsigned long long)(pace.wake_max / 1000), PACE_US(pace.gpu_sum, pace.shown), (unsigned long long)(pace.gpu_max / 1000),
            PACE_US(pace.present_sum, pace.shown), (unsigned long long)(pace.present_max / 1000), pace.depth);
#undef PACE_US
    u32 total = pace.total;
    u64 tick = pace.last_tick, shown = pace.last_shown;
    memset(&pace, 0, sizeof pace);
    pace.total = total; pace.last_tick = tick; pace.last_shown = shown;
}
#endif
