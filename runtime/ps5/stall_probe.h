// SPDX-License-Identifier: GPL-3.0-or-later
/* The stall probe (part of gpu_d3d11.c, PS5; a test's: SSBU_STALL_PROBE=1, off otherwise). The game stops for 0.7-0.9 s at
 * a time while other threads go on; this shows which kind of work is held up then. A thread of the lowest priority does a
 * few small things one after the other, five rounds a second, and says once a second how long each took:
 *   map, unmap  a 64 KB chunk of the probe's own mapped and given back (guest_memory.c)
 *   open, write, close   200 bytes into a file of its own beside the shader cache
 *   write2      the same in the settings' folder, in one
 *   read        64 KB of the shader pack, another place each time
 *   alloc       256 bytes and 300 KB allocated, touched and freed
 *   cpu         a fixed loop with no memory and no system call: long only when the thread did not run
 *   lock        the renderer's lock taken and let go
 *   sleep       how much longer than asked the pause between the rounds was
 * and beside them the calls the game's own memory made to the kernel in that second. A held-up kind has a large max while
 * cpu and sleep stay small; all of them large: the thread did not run, which says nothing about the others. */
#ifndef PS5_STALL_PROBE_H
#define PS5_STALL_PROBE_H
void rt_ps4_map_timing(int on);
void rt_ps4_map_times(unsigned long long calls[4], unsigned long long ticks[4], unsigned long long worst[4]);
int rt_ps4_probe_map(unsigned long long *map_ticks, unsigned long long *back_ticks);
int scePthreadSetprio(pthread_t thread, int priority);

enum { SP_MAP, SP_UNMAP, SP_OPEN, SP_WRITE, SP_CLOSE, SP_WRITE2, SP_READ, SP_ALLOC, SP_CPU, SP_LOCK, SP_SLEEP, SP_KINDS };
#define SP_ROUND_MS 200
#define SP_LOWEST 767   /* (the system's lowest for an app's threads) */
static struct { u64 sum, max; u32 n; } sp[SP_KINDS];
static volatile u64 sp_sink;

static void sp_note(int kind, u64 us) {
    sp[kind].sum += us;
    sp[kind].n++;
    if (us > sp[kind].max) sp[kind].max = us;
}
static u64 sp_since(u64 *t) {   /* (us since *t, which becomes now) */
    u64 now = rt_clock_ns(), us = (now - *t) / 1000;
    *t = now;
    return us;
}

static DWORD WINAPI stall_probe_main(void *arg) {
    static const char *const NAMES[SP_KINDS] = {"map", "unmap", "open", "write", "close", "write2", "read", "alloc", "cpu", "lock", "sleep"};
    (void)arg;
    SetThreadDescription(GetCurrentThread(), L"stall probe");
    int low = scePthreadSetprio(pthread_self(), SP_LOWEST);
    char path[1100], path2[1100], pack[1100];
    static char part[200], block[65536];
    snprintf(path, sizeof path, "%s-stall.tmp", cache_dir());
    snprintf(path2, sizeof path2, "%s-stall.tmp", display_ini_path());
    snprintf(pack, sizeof pack, "%s-pacing.pak", cache_dir());
    struct stat st;
    long pack_size = stat(pack, &st) ? 0 : (long)st.st_size;
    u64 place = rt_clock_ns();
    rt_ps4_map_timing(1);
    u64 start = rt_clock_ns(), said = start, said_ticks = __builtin_ia32_rdtsc();
    double ticks_us = 0;   /* the processor's ticks in a microsecond, by the last second's */
    u32 failed = 0;
    fprintf(stderr, "[stall-probe] on: a round every %d ms, lowest priority %s (%#x)\n", SP_ROUND_MS, low ? "REFUSED" : "set", (unsigned)low);
    {   /* (the first second's scale) */
        Sleep(50);
        u64 now = rt_clock_ns();
        ticks_us = (double)(__builtin_ia32_rdtsc() - said_ticks) * 1000.0 / (double)(now - said);
    }
    for (;;) {
        u64 t = rt_clock_ns();
        unsigned long long map = 0, back = 0;
        if (!rt_ps4_probe_map(&map, &back)) failed++;
        sp_note(SP_MAP, (u64)((double)map / ticks_us));
        sp_note(SP_UNMAP, (u64)((double)back / ticks_us));
        t = rt_clock_ns();
        FILE *f = fopen(path, "wb");
        sp_note(SP_OPEN, sp_since(&t));
        if (f) { fwrite(part, 1, sizeof part, f); fflush(f); }
        sp_note(SP_WRITE, sp_since(&t));
        if (f) fclose(f);
        sp_note(SP_CLOSE, sp_since(&t));
        f = fopen(path2, "wb");
        if (f) { fwrite(part, 1, sizeof part, f); fclose(f); }
        sp_note(SP_WRITE2, sp_since(&t));
        f = pack_size > (long)sizeof block ? fopen(pack, "rb") : NULL;
        if (f) {
            place = place * 6364136223846793005ull + 1442695040888963407ull;
            fseek(f, (long)((place >> 16) % (u64)(pack_size - (long)sizeof block)), SEEK_SET);
            if (!fread(block, 1, sizeof block, f)) pack_size = 0;
            fclose(f);
        }
        sp_note(SP_READ, sp_since(&t));
        volatile char *a = malloc(256), *b = malloc(300 << 10);
        if (a) a[0] = 1;
        if (b) for (u32 i = 0; i < 300u << 10; i += 4096) b[i] = 1;
        free((void *)b);
        free((void *)a);
        sp_note(SP_ALLOC, sp_since(&t));
        u64 x = t | 1;
        for (int i = 0; i < 500000; i++) x = x * 6364136223846793005ull + 1442695040888963407ull;
        sp_sink = x;
        sp_note(SP_CPU, sp_since(&t));
        enter();
        leave();
        sp_note(SP_LOCK, sp_since(&t));
        Sleep(SP_ROUND_MS);
        u64 slept = sp_since(&t);
        sp_note(SP_SLEEP, slept > SP_ROUND_MS * 1000 ? slept - SP_ROUND_MS * 1000 : 0);

        u64 now = rt_clock_ns();
        if (now - said < 1000000000ull) continue;
        u64 ticks = __builtin_ia32_rdtsc();
        ticks_us = (double)(ticks - said_ticks) * 1000.0 / (double)(now - said);
        unsigned long long calls[4], took[4], worst[4];
        rt_ps4_map_times(calls, took, worst);
        char line[700];
        int o = snprintf(line, sizeof line, "[stall-probe] %.1f s, %.2f s, %u rounds; mean/max us:", (now - start) / 1e9, (now - said) / 1e9, sp[SP_CPU].n);
        for (int k = 0; k < SP_KINDS; k++)
            o += snprintf(line + o, sizeof line - (size_t)o, " %s %llu/%llu", NAMES[k], (unsigned long long)(sp[k].n ? sp[k].sum / sp[k].n : 0),
                          (unsigned long long)sp[k].max);
        snprintf(line + o, sizeof line - (size_t)o,
                 "; the game's calls, count total/worst us: map %llu %.0f/%.0f reserve %llu %.0f/%.0f protect %llu %.0f/%.0f other %llu %.0f/%.0f%s",
                 calls[0], (double)took[0] / ticks_us, (double)worst[0] / ticks_us, calls[1], (double)took[1] / ticks_us, (double)worst[1] / ticks_us,
                 calls[2], (double)took[2] / ticks_us, (double)worst[2] / ticks_us, calls[3], (double)took[3] / ticks_us, (double)worst[3] / ticks_us,
                 failed ? " (own map FAILED)" : "");
        fprintf(stderr, "%s\n", line);
        memset(sp, 0, sizeof sp);
        failed = 0;
        said = now;
        said_ticks = ticks;
    }
}

static void stall_probe_start(void) {
    const char *set = getenv("SSBU_STALL_PROBE");
    if (!set || atoi(set) <= 0) return;
    HANDLE t = CreateThread(NULL, 0, stall_probe_main, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else fprintf(stderr, "[stall-probe] no thread\n");
}
#endif
