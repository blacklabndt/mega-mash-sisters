/* PREPARE: the shaders most scenes share, made once before the game starts (part of gpu_d3d11.c, PS5, with
 * gpu_scene_warm.h; PS5_NO_PREPARE: without).
 *
 * A console that has not met a shader takes 0.2-0.7 s for it, and a match's load is too short for its thousands: 3,600
 * made during the load and the fight held the picture for 24 s and cost the fight its frame rate. So at the first start
 * the index's list of them (rebuild tool, shaders/scene_index.py: in several files, or in the effects every scene shares) is made at the
 * end of the renderer's init: the game waits in its first call to the renderer, nothing else runs, and the picture is
 * a progress bar. OPTIONS goes on with the game at once; the rest is offered again at the next start.
 *
 * What stays is the translation cache's and the driver's files; later starts make nothing here. The game goes on in the
 * process that made them, where DXVK keeps each shader's library until the device goes (some 400 MB in all).
 * SSBU_PREPARE_RESTART=1 asks the system to start the game again instead: not shown to work on the console.
 *
 * "<cache dir>-prepared.bin" has the list's identity (pack and index), what is done, and the size the two caches had: a
 * new pack, or caches that were emptied since, start it again. SSBU_PREPARE=0: never; 2: all of it again. */
#include <dirent.h>
#define PREPARE_THREADS 12         /* (SSBU_PREPARE_THREADS) */
#define PREPARE_DRIVER 1           /* to be raised with a driver or DXVK whose caches do not take the older ones' files */
#define PREPARE_STUCK_MS 60000     /* no shader finished for so long: the game goes on */
#define PREPARE_SKIP (1ull << 10)  /* (NpadButton PLUS: OPTIONS) */
#define PREPARE_THREADS_MAX 16
typedef struct { char magic[8]; u32 version, count; u64 key, translated, driver; u32 done, settled; } PrepareMark;   /* (settled: its end line is in a log that stays) */
static u8 *prepare_bits;           /* (bit n: the list's n-th is made) */
static volatile LONG prepare_next, prepare_done, prepare_stop, prepare_running;
static volatile LONG64 prepare_weight;
static u32 prepare_settled;

static u64 prepare_cost(u32 program) {   /* (the driver's time goes by a program's size) */
    u32 bytes = scene_programs[program].bytes;
    return bytes < 3000 ? 3000 : bytes;
}
static int prepare_has(u32 n) { return __atomic_load_n(&prepare_bits[n / 8], __ATOMIC_RELAXED) >> (n & 7) & 1; }

static DWORD WINAPI prepare_worker(void *arg) {
    struct Compiler *me = arg;
    me->thread = GetCurrentThreadId();
    SetThreadDescription(GetCurrentThread(), L"shader preparing");
    while (!prepare_stop) {
        u32 n = (u32)InterlockedIncrement(&prepare_next) - 1;
        if (n >= scene_nprepare) break;
        if (prepare_has(n)) continue;
        u32 program = scene_prepare[n];
        AcquireSRWLockExclusive(&jobs_lock);
        u8 was = scene_where[program];   /* (its file's load does not queue it again) */
        if (was < SCENE_CLASSES) scene_waiting[was]--;
        scene_where[program] = SCENE_POPPED;
        ReleaseSRWLockExclusive(&jobs_lock);
        scene_make(me, program);
        __atomic_or_fetch(&prepare_bits[n / 8], (u8)(1u << (n & 7)), __ATOMIC_RELEASE);
        InterlockedAdd64(&prepare_weight, (LONG64)prepare_cost(program));
        InterlockedIncrement(&prepare_done);
    }
    InterlockedDecrement(&prepare_running);
    return 0;
}

/* The bytes in a folder and those below it. */
static u64 prepare_folder(const char *path, int depth) {
    DIR *d = path && *path ? opendir(path) : NULL;
    if (!d) return 0;
    u64 sum = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char at[1100];
        struct stat st;
        snprintf(at, sizeof at, "%s/%s", path, e->d_name);
        if (stat(at, &st)) continue;
        if (S_ISDIR(st.st_mode)) sum += depth ? prepare_folder(at, depth - 1) : 0;
        else sum += (u64)st.st_size;
    }
    closedir(d);
    return sum;
}
static u64 prepare_translated(void) { return prepare_folder(getenv("DXVK_SHADER_CACHE_PATH"), 1); }
static u64 prepare_driver(void) { return prepare_folder(getenv("MESA_SHADER_CACHE_DIR"), 4); }

static void prepare_path(char *path, size_t n) { snprintf(path, n, "%s-prepared.bin", cache_dir()); }

/* 1: the file is this list's, and prepare_bits has what it says is done. */
static int prepare_load(u64 key) {
    char path[1100];
    prepare_path(path, sizeof path);
    long size = 0;
    u8 *all = cache_read_loose(path, &size);
    PrepareMark m;
    u32 bytes = (scene_nprepare + 7) / 8;
    const char *why = NULL;
    if (!all) why = "the first start";
    else if (size != (long)(sizeof m + bytes)) why = "another list";
    else {
        memcpy(&m, all, sizeof m);
        u64 translated = prepare_translated(), driver = prepare_driver();
        if (memcmp(m.magic, "SSBUPREP", 8) || m.version != 1 || m.count != scene_nprepare || m.key != key) why = "another list";
        else if (translated < m.translated / 2 || driver < m.driver / 2) why = "the caches were emptied";
        else {
            memcpy(prepare_bits, all + sizeof m, bytes);
            prepare_settled = m.settled;
        }
    }
    free(all);
    if (why) fprintf(stderr, "[prepare] nothing kept: %s\n", why);
    return !why;
}
static int prepare_save(u64 key) {
    char path[1100], pending[1110];
    prepare_path(path, sizeof path);
    snprintf(pending, sizeof pending, "%s.tmp", path);
    u32 bytes = (scene_nprepare + 7) / 8;
    PrepareMark m = {{'S', 'S', 'B', 'U', 'P', 'R', 'E', 'P'}, 1, scene_nprepare, key, prepare_translated(), prepare_driver(), (u32)prepare_done, prepare_settled};
    FILE *f = fopen(pending, "wb");
    int ok = f && fwrite(&m, 1, sizeof m, f) == sizeof m && fwrite(prepare_bits, 1, bytes, f) == bytes;
    if (f && fclose(f)) ok = 0;
    if (ok) ok = MoveFileExA(pending, path, 1 /* MOVEFILE_REPLACE_EXISTING */) != 0;
    static int told;
    if (!ok && !told++) fprintf(stderr, "[prepare] cannot write %s: errno %d\n", path, errno);
    return ok;
}

/* The bar on a black picture. */
static HRESULT prepare_show(const char *text, float progress) {
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    HRESULT hr = IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&back);
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)back, NULL, &rtv);
    if (SUCCEEDED(hr) && rtv) {
        const float black[4] = {0, 0, 0, 1};
        D3D11_TEXTURE2D_DESC bd;
        unsigned x, y, w = 0, h = 0;
        ID3D11Texture2D_GetDesc(back, &bd);
        display_fit(bd.Width, bd.Height, &x, &y, &w, &h);
        ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, black);
        overlay_message(text, progress);
        overlay_present(dev, ctx, rtv, x, y, w, h, 0, NULL);
        overlay_message(NULL, -1);
        ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, NULL);
    }
    if (rtv) ID3D11RenderTargetView_Release(rtv);
    if (back) ID3D11Texture2D_Release(back);
    if (FAILED(hr)) return hr;
    UINT sync = display_present_sync() && !(display_present_flags() & 0x200u) ? 1 : 0;
    return IDXGISwapChain1_Present(swapchain, sync, display_present_flags());
}

static u64 prepare_buttons(void) {
    u64 all = 0;
    PadState p;
    for (u32 i = 0; i < PAD_SLOTS; i++) if (pad_get(i, &p)) all |= p.buttons;
    return all;
}

/* The end line of a preparation, for the log of the start after it (a restart begins the log anew). */
static void prepare_note(const char *text) {
    char path[1100], line[400];
    snprintf(path, sizeof path, "%s-prepared.txt", cache_dir());
    FILE *f = fopen(path, text ? "wb" : "rb");
    if (!f) return;
    if (text) fwrite(text, 1, strlen(text), f);
    else {
        size_t n = fread(line, 1, sizeof line - 1, f);
        line[n] = 0;
        fprintf(stderr, "[prepare] the last one: %s\n", line);
    }
    fclose(f);
}
void settings_restart(void);   /* hle_settings.c */

/* (the end of init) */
static void prepare_run(void) {
    if (scene_open_done <= 0 || !scene_nprepare) return;
    const char *set = getenv("SSBU_PREPARE");
    int mode = set && *set ? atoi(set) : 1;
    if (!mode) { fprintf(stderr, "[prepare] off (SSBU_PREPARE=0)\n"); return; }
    if (!(prepare_bits = calloc((scene_nprepare + 7) / 8 + 1, 1))) return;
    u64 key = scene_key * 1099511628211ull ^ PREPARE_DRIVER;
    if (mode != 2) prepare_load(key);
    u32 before = 0;
    u64 weight = 0;
    for (u32 n = 0; n < scene_nprepare; n++) {
        if (prepare_has(n)) before++;
        else weight += prepare_cost(scene_prepare[n]);
    }
    prepare_done = (LONG)before;
    if (before == scene_nprepare) {
        fprintf(stderr, "[prepare] done at an earlier start: %u shaders\n", before);
        if (!prepare_settled) {   /* (the first start after one that ended with a restart) */
            prepare_note(NULL);
            prepare_settled = 1;
            prepare_save(key);
        }
        return;
    }
    prepare_settled = 0;

    static struct Compiler workers[PREPARE_THREADS_MAX];
    set = getenv("SSBU_PREPARE_THREADS");
    int want = set && *set ? atoi(set) : PREPARE_THREADS, threads = 0;
    if (want > PREPARE_THREADS_MAX) want = PREPARE_THREADS_MAX;
    watchdog_pause(1);   /* (the wait is not a freeze) */
    for (; threads < want; threads++) {
        InterlockedIncrement(&prepare_running);
        HANDLE t = CreateThread(NULL, COMPILER_STACK, prepare_worker, &workers[threads], STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!t) { InterlockedDecrement(&prepare_running); break; }
        CloseHandle(t);
    }
    fprintf(stderr, "[prepare] start: %u shaders, %u of them done before, %d threads\n", scene_nprepare, before, threads);
    u64 t0 = GetTickCount64(), said = t0, moved = t0;
    LONG said_done = prepare_done, moved_done = prepare_done;
    u64 held = ~0ull;   /* (buttons down since before the bar came do not count) */
    const char *end = "completed";
    HRESULT shown = S_OK;
    while (prepare_running > 0) {
        u64 now = GetTickCount64();
        LONG done = prepare_done;
        double part = weight ? (double)prepare_weight / (double)weight : 1, spent = (now - t0) / 1000.0;
        char text[160], left[48] = "";
        if (spent > 8 && part > 0.02) {
            int s = (int)(spent * (1 - part) / part);
            if (s >= 90) snprintf(left, sizeof left, " - about %d minutes left", (s + 30) / 60);
            else snprintf(left, sizeof left, " - about %d seconds left", (s + 9) / 10 * 10);
        }
        snprintf(text, sizeof text, "Preparing shaders, first start only\n%d%%%s\nOPTIONS: skip", (int)(part * 100), left);
        HRESULT hr = prepare_show(text, (float)part);
        if (FAILED(hr) && SUCCEEDED(shown)) fprintf(stderr, "[prepare] cannot show the progress (%#lx); it goes on\n", (unsigned long)hr);
        shown = hr;
        u64 buttons = prepare_buttons();
        if (buttons & ~held & PREPARE_SKIP) { end = "skipped"; break; }
        held = buttons;
        if (done != moved_done) { moved_done = done; moved = now; }
        if (now - moved > PREPARE_STUCK_MS) { end = "aborted, no shader finished for 60 s"; break; }
        if (now - said >= 5000) {
            fprintf(stderr, "[prepare] progress: %ld/%u, %.0f%% of the work, %.1f shaders a second, %.0f s so far\n", (long)done, scene_nprepare, part * 100,
                    (done - said_done) * 1000.0 / (double)(now - said), spent);
            prepare_save(key);
            said = now;
            said_done = done;
        }
        Sleep(50);
    }
    InterlockedExchange(&prepare_stop, 1);   /* (a thread still at a shader ends after it) */
    late_flush();   /* (ps5/late_write.h: the driver's entries still in memory, before the mark that says they are made) */
    int saved = prepare_save(key), whole =prepare_done >= (LONG)scene_nprepare;
    double spent = (GetTickCount64() - t0) / 1000.0;
    W54(warm54_report("prepare");)
    char line[300];
    snprintf(line, sizeof line, "%s, %ld/%u in %.1f s, %.1f shaders a second; caches %llu MB translated, %llu MB driver", end, (long)prepare_done,
             scene_nprepare, spent, spent > 0 ? (prepare_done - (LONG)before) / spent : 0.0, (unsigned long long)(prepare_translated() >> 20),
             (unsigned long long)(prepare_driver() >> 20));
    fprintf(stderr, "[prepare] end: %s\n", line);
    scene_driver_ns = 0;   /* (the [scene] lines' average is of the later ones) */

    /* For a test: the game starts again in a process without the thousands of shaders DXVK keeps. Not when the file that
     * ends this did not get written, nor with SSBU_PREPARE=2: it would come here each time. */
    set = getenv("SSBU_PREPARE_RESTART");
    int again = set && atoi(set) > 0;
    if (whole && saved && mode != 2 && again) {
        prepare_note(line);
        fprintf(stderr, "[prepare] restarting the game\n");
        prepare_show("Shaders ready. Restarting the game\nIf it closes, start it again", -1);
        Sleep(2000);   /* (what DXVK and the driver still write) */
        settings_restart();
        for (int i = 0; i < 100; i++) {   /* (the system ends this process) */
            prepare_show("Shaders ready. Restarting the game\nIf it closes, start it again", -1);
            Sleep(100);
        }
        fprintf(stderr, "[prepare] still here 10 s after the restart was asked for: this process goes on\n");
    }
    if (whole) {
        prepare_settled = 1;   /* (its end line is in this log) */
        prepare_save(key);
        fprintf(stderr, "[prepare] the game goes on in this process\n");
    }
    prepare_show("Starting the game", -1);
    watchdog_pause(0);
}
