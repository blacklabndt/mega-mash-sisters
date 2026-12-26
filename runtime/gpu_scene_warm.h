/* SCENEWARM: a match's shaders made while the match loads (part of gpu_d3d11.c, PS5; PS5_NO_SCENE_WARM: without).
 *
 * The driver compiles a shader the first time this console makes it (a large effect program: 0.3-0.7 s), and its draws
 * are skipped meanwhile: a new stage's background was black for seconds. The game reads a match's effect and material
 * files 8-14 s before its first picture, so the read is the notice: "<cache dir>-scenes.bin", made with the shader pack
 * on the player's PC (rebuild tool, shaders/scene_index.py), says which programs of the pack each file of data.arc brings. Those go to the
 * compiler threads as prewarm jobs, in three classes: 0 the materials (few, and whole backgrounds hang on them), 1 the
 * other files' (effects) that several files have, 2 those in one file only (play uses 5-30 % of them; after the used list's).
 * What is not done when the scene's first picture comes is waited for there, before the fight, SCENE_HOLD_MS at most;
 * after that a draw is skipped until its shaders are ready, as before. Without the file nothing changes.
 * The first start makes the most shared ones beforehand (gpu_prepare.h), so the wait is short.
 *
 * During a fight (game_battle_on: its first battle frame until it is over) nothing of this runs: no job starts, the extra
 * threads sleep until the fight is over, the game's own queue is as without this file, a file read and a shader taken
 * are only noted down, and what was queued goes on after it. The "fight over" line counts what ran all the same. */
#define SCENE_CLASSES 3
#define SCENE_HOLD_MS 6000       /* (SSBU_SCENE_HOLD_MS) */
#define SCENE_MAX 5000           /* (SSBU_SCENE_MAX) programs made ahead in one run: DXVK keeps each one's memory, some 60-100 KB */
#define SCENE_REST_MAX 1500      /* of class 2 */
#define SCENE_THREADS 4          /* (SSBU_SCENE_THREADS) more compiler threads, only while no fight is on */
#define SCENE_LATE 8192          /* reads noted down during a fight */
#define SCENE_NOTES 1024         /* shaders taken during a fight, for the used list */
#define SCENE_EARLY 4096
typedef struct { u64 offset; u32 stored, first, count, kind; } SceneFile;
typedef struct { u64 hash, tables; u32 vs_outputs, stage, bytes, zero; } SceneProgram;
enum { SCENE_POPPED = SCENE_CLASSES, SCENE_NEW };
static const SceneFile *scene_files;
static const SceneProgram *scene_programs;
static const u32 *scene_refs;
static const u32 *scene_prepare;        /* (what the first start makes: gpu_prepare.h) */
static u32 scene_nfiles, scene_nprograms, scene_nprepare;
static u64 scene_key;                   /* (the index's bytes, and the pack's size and table) */
static u8 *scene_seen, *scene_where;    /* (per file; per program: its class while queued, SCENE_POPPED after) */
static u32 *scene_ring[SCENE_CLASSES], scene_head[SCENE_CLASSES], scene_tail[SCENE_CLASSES];   /* (all below under jobs_lock) */
static volatile LONG scene_waiting[SCENE_CLASSES], scene_running[SCENE_CLASSES];
static volatile LONG scene_made[SCENE_CLASSES], scene_fresh, scene_files_read, scene_given, scene_missed;
static volatile LONG64 scene_driver_ns;
static LONG scene_max = SCENE_MAX, scene_left_out;
static u64 scene_hold_ms = SCENE_HOLD_MS;
/* reads before the index is open, and how much the game reads now (under scene_lock) */
static SRWLOCK scene_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE scene_cv = CONDITION_VARIABLE_INIT;   /* (the extra threads', compiler_main) */
static struct { u64 pos, size; } scene_early[SCENE_EARLY];
static u32 scene_nearly;
static volatile LONG scene_open_done;
static u64 scene_io_at, scene_io_bytes, scene_io_before;
int game_battle_on(void);   /* hle_fight_test.c */
static struct { u64 pos, size; } scene_late[SCENE_LATE];   /* (under scene_lock) */
static char (*scene_notes)[1200];
static volatile LONG scene_nlate, scene_nnotes, scene_late_lost;
/* what ran during the fight that is on (scene_present says it at its end) */
static volatile LONG fight_started, fight_wakeups, fight_reads;
static volatile LONG64 fight_hook_ns, scene_last_end_ns;

/* (under jobs_lock) */
static void scene_push(u32 program, u32 kind) {
    u8 was = scene_where[program];
    if (was == SCENE_POPPED || (was != SCENE_NEW && was <= kind)) return;
    if (was != SCENE_NEW) scene_waiting[was]--;   /* (its older place in the queue is passed over) */
    scene_where[program] = (u8)kind;
    scene_ring[kind][scene_tail[kind]++] = program;   /* (once a class at most: a ring holds every program) */
    scene_waiting[kind]++;
    if (kind < 2) scene_fresh++;
}

static void scene_take_read(u64 pos, u64 size) {
    u32 lo = 0, hi = scene_nfiles;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (scene_files[mid].offset < pos) lo = mid + 1; else hi = mid;
    }
    int any = 0;
    for (; lo < scene_nfiles && scene_files[lo].offset < pos + size; lo++) {
        if (scene_seen[lo]) continue;
        const SceneFile *f = &scene_files[lo];
        AcquireSRWLockExclusive(&jobs_lock);
        if (!scene_seen[lo]) {
            scene_seen[lo] = 1;
            scene_files_read++;
            for (u32 i = 0; i < f->count; i++) scene_push(scene_refs[f->first + i], f->kind);
            any = 1;
        }
        ReleaseSRWLockExclusive(&jobs_lock);
    }
    if (any && !game_battle_on()) {
        WakeAllConditionVariable(&jobs_cv);
        WakeAllConditionVariable(&scene_cv);
    }
}

/* (hle_fs.c, any thread of the game) size bytes of data.arc at pos are being read. */
void gfx_rom_read(u64 pos, u64 size) {
    LONG open = scene_open_done;
    if (open < 0) return;
    if (open > 0 && game_battle_on()) {   /* (looked up after the fight: scene_catch_up) */
        u64 t0 = rt_clock_ns();
        LONG n = InterlockedIncrement(&scene_nlate) - 1;
        if (n < SCENE_LATE) {
            scene_late[n].pos = pos;
            __atomic_store_n(&scene_late[n].size, size, __ATOMIC_RELEASE);
        } else InterlockedIncrement(&scene_late_lost);
        InterlockedIncrement(&fight_reads);
        InterlockedAdd64(&fight_hook_ns, (LONG64)(rt_clock_ns() - t0));
        return;
    }
    AcquireSRWLockExclusive(&scene_lock);
    u64 now = GetTickCount64();
    if (now - scene_io_at >= 500) {
        scene_io_before = now - scene_io_at < 1000 ? scene_io_bytes : 0;
        scene_io_bytes = 0;
        scene_io_at = now;
    }
    scene_io_bytes += size;
    open = scene_open_done;
    if (!open && scene_nearly < SCENE_EARLY) {
        scene_early[scene_nearly].pos = pos;
        scene_early[scene_nearly++].size = size;
    }
    ReleaseSRWLockExclusive(&scene_lock);
    if (open > 0) scene_take_read(pos, size);
}

/* The game is still loading: over 2 MB read in the last half second or so. */
static int scene_loading(void) {
    AcquireSRWLockExclusive(&scene_lock);
    u64 ago = GetTickCount64() - scene_io_at;
    u64 bytes = ago < 500 ? scene_io_bytes + scene_io_before : ago < 1000 ? scene_io_bytes : 0;
    ReleaseSRWLockExclusive(&scene_lock);
    return bytes > 2u << 20;
}

/* (under jobs_lock) the class a thread may take a job of now, -1: none, or a fight is on */
static int scene_class(void) {
    if (game_battle_on()) return -1;
    for (int c = 0; c < SCENE_CLASSES; c++) if (scene_head[c] != scene_tail[c]) return c;
    return -1;
}
/* What a fight noted down (an extra thread, or the render thread at the fight's end if there is none). */
static void scene_catch_up(void) {
    static SRWLOCK one = SRWLOCK_INIT;
    if (!scene_nlate && !scene_nnotes) return;
    AcquireSRWLockExclusive(&one);
    LONG n = scene_nlate;
    for (LONG i = 0; i < n && i < SCENE_LATE; i++) {
        u64 size = __atomic_exchange_n(&scene_late[i].size, 0, __ATOMIC_ACQUIRE);
        if (size) scene_take_read(scene_late[i].pos, size);
    }
    scene_fresh = 0;   /* (the fight's own files: no scene to wait for) */
    InterlockedCompareExchange(&scene_nlate, 0, n);   /* (another was added meanwhile: looked at again next time) */
    LONG k = InterlockedExchange(&scene_nnotes, 0);
    for (LONG i = 0; i < k && i < SCENE_NOTES; i++) {
        if (!scene_notes[i][0]) continue;
        cache_touch(scene_notes[i]);
        used_note(scene_notes[i]);
        scene_notes[i][0] = 0;
    }
    ReleaseSRWLockExclusive(&one);
}
/* (find_shader_ex, scene_give) The game has a shader made ahead: into the used list, after the fight if one is on. */
static void scene_took(const char *path) {
    if (scene_open_done > 0 && scene_notes && game_battle_on()) {
        u64 t0 = rt_clock_ns();
        LONG n = InterlockedIncrement(&scene_nnotes) - 1;
        if (n < SCENE_NOTES) snprintf(scene_notes[n], sizeof scene_notes[n], "%s", path);
        InterlockedAdd64(&fight_hook_ns, (LONG64)(rt_clock_ns() - t0));
        return;
    }
    cache_touch(path);
    used_note(path);
}
/* (under jobs_lock) a program of the class; ~0: its place was an old one */
static u32 scene_pop(int c) {
    u32 program = scene_ring[c][scene_head[c]++];
    if (scene_where[program] != c) return ~0u;
    scene_where[program] = SCENE_POPPED;
    scene_waiting[c]--;
    scene_running[c]++;
    return program;
}

/* (on the calling thread) Makes the program as a prewarm job; 0: it was made or asked for already. */
static int scene_make(struct Compiler *me, u32 program) {
    const SceneProgram *w = &scene_programs[program];
    Shader *s = w->stage < 2 ? calloc(1, sizeof *s) : NULL;
    if (!s) return 0;
    s->hash = w->hash; s->table_hash = w->tables; s->vs_outputs = w->vs_outputs;
    s->stage = w->stage ? SHADER_PIXEL : SHADER_VERTEX;
    s->scene = 1;
    snprintf(s->name, sizeof s->name, "%s_%016llx", w->stage ? "ps" : "vs", (unsigned long long)w->hash);
    AcquireSRWLockExclusive(&prewarm_lock);
    Prewarm *p = prewarm_slot(s->stage, s->hash, s->vs_outputs, s->table_hash, 1);
    int mine = p && p->state == PW_EMPTY;
    if (mine) p->state = PW_QUEUED;
    ReleaseSRWLockExclusive(&prewarm_lock);
    if (mine) {
        s->prewarm = p;
        me->since_ms = GetTickCount64();
        me->job = s;
        u64 t0 = rt_clock_ns();
        prewarm_job(me, s);
        InterlockedAdd64(&scene_driver_ns, (LONG64)(rt_clock_ns() - t0));
        me->step = STEP_IDLE;
        me->job = NULL;
    }
    free(s);
    return mine;
}

/* (on a compiler thread) */
static void scene_job(struct Compiler *me, u32 program, int c) {
    if (!scene_max) return;   /* (SSBU_SCENE_MAX=0: all of this but the shaders themselves, to measure) */
    if (game_battle_on()) InterlockedIncrement(&fight_started);
    LONG made = scene_made[0] + scene_made[1] + scene_made[2];
    if (c == 2 && (scene_made[2] >= SCENE_REST_MAX || made >= scene_max)) return;
    if (made >= scene_max + (c == 0 ? 1000 : 0)) {
        if (InterlockedIncrement(&scene_left_out) == 1)
            fprintf(stderr, "[scene] %ld shaders made ahead in this run, the most allowed (SSBU_SCENE_MAX); the rest at their first use\n", (long)made);
        return;
    }
    if (scene_make(me, program)) InterlockedIncrement(&scene_made[c]);
    InterlockedExchange64(&scene_last_end_ns, (LONG64)rt_clock_ns());
}

/* The game asks for a program a prewarm job is making right now: that job gives it the object (scene_give), instead of
 * a second compile beside it. */
static int scene_ask(Shader *s) {
    if (!prewarm_table) return 0;
    if (game_battle_on() && !(scene_running[0] | scene_running[1] | scene_running[2])) return 0;   /* (none is being made) */
    int waits = 0;
    AcquireSRWLockExclusive(&prewarm_lock);
    Prewarm *p = prewarm_slot(s->stage, s->hash, s->vs_outputs, s->table_hash, 0);
    if (p && p->state == PW_LOADING && !p->waiter) {
        s->cached = 1;
        s->asked_ms = GetTickCount64();
        InterlockedIncrement(&compiles_pending);
        p->waiter = s;
        waits = 1;
    }
    ReleaseSRWLockExclusive(&prewarm_lock);
    if (waits) InterlockedIncrement(&scene_given);
    return waits;
}
static void enqueue_shader(Shader *s);
static void scene_give(Shader *s, void *obj) {
    if (obj) {
        char path[1200];
        cache_path(s, path, sizeof path);
        scene_took(path);
        s->obj = obj;
        free(s->hlsl);
        s->hlsl = NULL;
        InterlockedIncrement64((volatile LONG64 *)&gfx_stat_shaders);
        InterlockedExchange(&s->state, 1);
    } else {   /* (as a failed prewarm: compiled from its HLSL) */
        s->cached = 0;
        enqueue_shader(s);
    }
    InterlockedDecrement(&compiles_pending);
}

static u64 scene_hash(u64 h, const u8 *p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
/* The pack's identity: its size and first 64 KB (its header and the start of its table). */
static u64 scene_pack_hash(u64 h) {
    char path[1100];
    snprintf(path, sizeof path, "%s-pacing.pak", cache_dir());
    FILE *f = fopen(path, "rb");
    u8 *part = f ? malloc(65536) : NULL;
    if (part) {
        size_t n = fread(part, 1, 65536, f);
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        h = scene_hash(scene_hash(h, part, n), (const u8 *)&size, sizeof size);
    }
    free(part);
    if (f) fclose(f);
    return h;
}

/* (init, before the compiler threads start) */
static void scene_open(void) {
    char path[1100];
    snprintf(path, sizeof path, "%s-scenes.bin", cache_dir());
    struct { char magic[8]; u32 version, files, refs, programs, start, prepare; } head;
    long size = 0;
    u8 *all = pack_count ? cache_read_loose(path, &size) : NULL;
    int ok = 0;
    if (all && size >= (long)sizeof head) {
        memcpy(&head, all, sizeof head);
        ok = !memcmp(head.magic, "SSBUSCEN", 8) && head.version == 2 && head.start <= head.refs && head.prepare <= head.refs && head.programs &&
             (u64)size == sizeof head + (u64)head.files * sizeof(SceneFile) + (u64)head.refs * 4 + (u64)head.programs * sizeof(SceneProgram);
    }
    if (ok) {
        scene_files = (const SceneFile *)(all + sizeof head);
        scene_refs = (const u32 *)(scene_files + head.files);
        /* (the refs may leave the programs at 4 modulo 8: a copy) */
        SceneProgram *programs = malloc((size_t)head.programs * sizeof *programs);
        if (programs) memcpy(programs, scene_refs + head.refs, (size_t)head.programs * sizeof *programs);
        scene_programs = programs;
        for (u32 i = 0; i < head.files && ok; i++) {
            const SceneFile *f = &scene_files[i];
            ok = f->kind < SCENE_CLASSES && (u64)f->first + f->count <= head.refs && (!i || f->offset >= f[-1].offset);   /* (a file may have two rows) */
        }
        for (u32 i = 0; i < head.refs && ok; i++) ok = scene_refs[i] < head.programs;
        scene_seen = calloc(head.files + 1, 1);
        scene_where = malloc(head.programs);
        for (int c = 0; c < SCENE_CLASSES; c++) if (!(scene_ring[c] = malloc((size_t)head.programs * sizeof(u32)))) ok = 0;
        if (!prewarm_table) prewarm_table = calloc(PREWARM_SLOTS, sizeof *prewarm_table);
        ok = ok && programs && scene_seen && scene_where && prewarm_table;
    }
    if (!ok) {
        fprintf(stderr, "[scene] %s: %s; shaders are made at their first use\n", path, all ? "not one this runtime reads" : "not there");
        free(all);
        InterlockedExchange(&scene_open_done, -1);
        return;
    }
    memset(scene_where, SCENE_NEW, head.programs);
    scene_nprograms = head.programs;
    scene_nfiles = head.files;
    scene_notes = calloc(SCENE_NOTES, sizeof *scene_notes);
    scene_prepare = scene_refs + head.refs - head.prepare;
    scene_nprepare = head.prepare;
    scene_key = scene_pack_hash(scene_hash(14695981039346656037ull, all, (size_t)size));
    const char *set = getenv("SSBU_SCENE_HOLD_MS");
    if (set && *set) scene_hold_ms = strtoull(set, NULL, 10);
    set = getenv("SSBU_SCENE_MAX");
    if (set && *set) scene_max = atoi(set);
    AcquireSRWLockExclusive(&jobs_lock);
    for (u32 i = 0; i < head.start; i++) scene_push(scene_refs[i], 0);
    ReleaseSRWLockExclusive(&jobs_lock);
    AcquireSRWLockExclusive(&scene_lock);
    u32 early = scene_nearly;
    InterlockedExchange(&scene_open_done, 1);   /* (from here a read is taken at once) */
    ReleaseSRWLockExclusive(&scene_lock);
    for (u32 i = 0; i < early; i++) scene_take_read(scene_early[i].pos, scene_early[i].size);
    fprintf(stderr, "[scene] index: %u files, %u shaders (%s); %u reads before it, %ld of its files; hold at most %llu ms\n",
            scene_nfiles, scene_nprograms, path, early, (long)scene_files_read, (unsigned long long)scene_hold_ms);
}

static int scene_nextra;
static DWORD WINAPI compiler_main(void *arg);
static void scene_threads(void) {
    static struct Compiler more[8];
    if (scene_open_done <= 0) return;
    const char *set = getenv("SSBU_SCENE_THREADS");
    int want = set && *set ? atoi(set) : SCENE_THREADS, n = 0;
    for (; n < want && n < 8; n++) {
        more[n].extra = 1;
        HANDLE t = CreateThread(NULL, COMPILER_STACK, compiler_main, &more[n], STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!t) break;
        CloseHandle(t);
    }
    scene_nextra = n;
    fprintf(stderr, "[scene] %d more compiler threads while no fight is on\n", n);
}

extern u64 gfx_skip_shader;
void watchdog_pause(int on);   /* debug_watchdog.c */
/* (the render thread, before each present) */
static void scene_present(void) {
    static int fought;
    static u64 last_skips, part_skips, part_held, budget;
    static LONG part_missed, part_given, running_then;
    static u64 fight_ns, presents;
    if (scene_open_done <= 0) return;
    int fight = game_battle_on() != 0;
    if (fight && fought) { presents++; return; }   /* (all there is to do at a fight's presents) */
    u64 skipped = gfx_skip_shader - last_skips;
    last_skips = gfx_skip_shader;
    if (fight != fought) {
        fought = fight;
        LONG made = scene_made[0] + scene_made[1] + scene_made[2];
        fprintf(stderr, "[scene] %s: draws skipped=%llu, shaders asked for and not there=%ld, given while being made=%ld, held_ms=%llu; so far files=%ld "
                        "materials=%ld effects=%ld one_file=%ld average_us=%llu; to come materials=%ld effects=%ld one_file=%ld pending=%ld\n",
                fight ? "fight starts, since the last one" : "fight over, during it", (unsigned long long)(gfx_skip_shader - part_skips),
                (long)(scene_missed - part_missed), (long)(scene_given - part_given), (unsigned long long)part_held, (long)scene_files_read,
                (long)scene_made[0], (long)scene_made[1], (long)scene_made[2], (unsigned long long)(scene_driver_ns / (made ? made : 1) / 1000),
                (long)scene_waiting[0], (long)scene_waiting[1], (long)scene_waiting[2], (long)compiles_pending);
        part_skips = gfx_skip_shader;
        part_missed = scene_missed;
        part_given = scene_given;
        part_held = 0;
        if (fight) {
            fight_ns = rt_clock_ns();
            running_then = scene_running[0] + scene_running[1] + scene_running[2];
            presents = 0;
            fprintf(stderr, "[scene] during the fight nothing is made ahead; being made at its first frame=%ld\n", (long)running_then);
        } else {
            LONG64 after = scene_last_end_ns - (LONG64)fight_ns;
            fprintf(stderr, "[scene] in the fight: warm compiles started=%ld, extra-thread wakeups=%ld, hooks_us=%llu (%ld reads and %ld shaders noted down); "
                            "%ld begun before it, the last done %lld ms into it; %llu presents\n",
                    (long)fight_started, (long)fight_wakeups, (unsigned long long)(fight_hook_ns / 1000), (long)fight_reads, (long)scene_nnotes,
                    (long)running_then, running_then && after > 0 ? (long long)(after / 1000000) : 0ll, (unsigned long long)presents);
            if (scene_late_lost) fprintf(stderr, "[scene] %ld reads of the fight not noted down (over %d)\n", (long)InterlockedExchange(&scene_late_lost, 0), SCENE_LATE);
            fight_started = fight_wakeups = fight_reads = 0;   /* (cleared here: the next fight counts from its very start) */
            fight_hook_ns = 0;
            if (!scene_nextra) scene_catch_up();
            /* (here the threads that slept through the fight go on) */
            AcquireSRWLockExclusive(&jobs_lock);
            ReleaseSRWLockExclusive(&jobs_lock);
            WakeAllConditionVariable(&jobs_cv);
            WakeAllConditionVariable(&scene_cv);
            budget = 0;   /* (the fight's skips and what it left to make do not hold the pictures after it) */
            scene_fresh = 0;
            return;
        }
    }
    if (fight || !skipped || net_match_now()) return;
    LONG coming = scene_waiting[0] + scene_waiting[1] + scene_running[0] + scene_running[1], asked = compiles_pending;
    if (!coming && !asked) return;
    if (scene_loading()) return;   /* (the loading screen: the scene is not there yet) */
    if (scene_fresh >= 100) { scene_fresh = 0; budget = scene_hold_ms; }   /* (a scene's worth of files since the last time) */
    if (!budget) return;
    u64 t0 = GetTickCount64(), held;
    watchdog_pause(1);
    while ((held = GetTickCount64() - t0) < budget && !game_battle_on() &&
           (compiles_pending || scene_waiting[0] + scene_waiting[1] + scene_running[0] + scene_running[1] > 0)) Sleep(2);
    watchdog_pause(0);
    int capped = held >= budget;
    budget = capped ? 0 : budget - held;
    part_held += held;
    fprintf(stderr, "[scene] held the picture %llu ms: asked=%ld coming=%ld before, asked=%ld coming=%ld after%s\n", (unsigned long long)held,
            (long)asked, (long)coming, (long)compiles_pending,
            (long)(scene_waiting[0] + scene_waiting[1] + scene_running[0] + scene_running[1]), capped ? " (CAP: the rest behind the game)" : "");
}

#ifndef PS5_NO_PREPARE
#include "gpu_prepare.h"
#endif
