/* ---- IME59 (off: PS5_NO_IME59): the PS5's own on-screen keyboard answers nn::swkbd::ShowKeyboard --------------------
 * Two parts. The first is plain logic (what the Switch's configuration means for the PS5's dialog, what may be typed, one
 * whole question from opening to answer) and calls the system through a table, so that it can be tested on a PC
 * (with IME59_TEST). The second (not with IME59_TEST) finds the dialog's module and fills in the table.
 *
 * Where the PS5 side comes from. The SDK here has the library's symbols (libSceImeDialog.so) but no header. Layouts and
 * constants are those of three open sources that agree: OpenOrbis' _types/ime_dialog.h and _types/sysmodule.h, shadPS4's
 * ime_common.h and ime_dialog.cpp (PS4), and ps5-ezremote-client's sceImeDialog.h (used on the PS5).
 * [ASSUMED n]: known from the PS4 only, or not checked on this console. */
#include <stddef.h>
#include <stdint.h>

enum { IME59_DEFAULT = 0, IME59_LATIN = 1, IME59_NUMBER = 4 };                  /* SceImeType */
enum { IME59_MULTILINE = 1, IME59_PASSWORD = 4 };                               /* option bits [ASSUMED 1: as on the PS4] */
enum { IME59_NONE = 0, IME59_RUNNING = 1, IME59_FINISHED = 2 };                 /* sceImeDialogGetStatus */
enum { IME59_END_OK = 0, IME59_END_CANCELLED = 1, IME59_END_ABORTED = 2 };      /* the result's first word */
#define IME59_BUSY 0x80BC0001u   /* [ASSUMED 2: the PS4's code for "the last one is not closed yet"] */

typedef struct Ime59Param {
    int32_t user;
    uint32_t type;
    uint64_t languages;            /* 0: those of the console */
    uint32_t enter_label, input_method;
    void *filter;
    uint32_t option, max_length;   /* (UTF-16 units, without the final 0) */
    uint16_t *text;                /* in: the initial text; out: the answer */
    float x, y;                    /* on a 1920 x 1080 screen [ASSUMED 3: whatever the output's size] */
    uint32_t halign, valign;       /* 0 left/top, 1 centre, 2 right/bottom */
    const uint16_t *placeholder, *title;
    int8_t reserved[16];
} Ime59Param;
typedef struct Ime59Result { uint32_t end; int8_t reserved[12]; } Ime59Result;
_Static_assert(sizeof(Ime59Param) == 96 && offsetof(Ime59Param, option) == 32 && offsetof(Ime59Param, text) == 40 &&
               offsetof(Ime59Param, placeholder) == 64 && offsetof(Ime59Param, reserved) == 80, "SceImeDialogParam");
_Static_assert(sizeof(Ime59Result) == 16, "SceImeDialogResult");

/* What the game asks for (nn::swkbd::KeyboardConfig; its offsets are in hle_applet.c) */
typedef struct Ime59Ask {
    const uint16_t *header, *sub, *guide, *initial;
    uint32_t mode;                 /* KeyboardMode: 1 numbers, 2 letters without accents; the rest: any keyboard */
    uint32_t invalid;              /* InvalidCharFlag */
    uint32_t password;
    uint16_t left, right;          /* the number pad's two extra keys, 0 none */
    int32_t min_len, max_len, multiline;
    uint32_t room;                 /* characters the answer's buffer takes, 0 not known */
} Ime59Ask;

/* The system, as the logic sees it. Calls return < 0 for an error. */
typedef struct Ime59Sys {
    int32_t (*init)(const Ime59Param *);
    int32_t (*status)(void);
    int32_t (*result)(Ime59Result *);
    int32_t (*term)(void);
    int32_t (*abort)(void);
    void (*sleep)(uint32_t ms);
    int32_t (*escape)(void);       /* the player holds the way out (see ime59_escape) */
    void (*fail)(int32_t step, int32_t code);   /* a step that failed */
} Ime59Sys;
enum { IME59_F_MODULE, IME59_F_SYMBOL, IME59_F_USER, IME59_F_INIT, IME59_F_STATUS, IME59_F_RESULT, IME59_F_TERM, IME59_F_STEPS };

static uint32_t ime59_len(const uint16_t *s) { uint32_t n = 0; while (s && s[n]) n++; return n; }

/* May this character be in the answer? InvalidCharFlag: 1 space, 2 @, 3 %, 4 /, 5 \, 6 digits, 7 not in a download code,
 * 8 not in a Mii's nickname (@ % \, as libnx has it). Download codes: capitals and digits without I and O. */
static int ime59_allowed(const Ime59Ask *a, uint16_t c) {
    uint32_t f = a->invalid;
    int digit = c >= '0' && c <= '9';
    if (c == '\n') return a->multiline != 0;
    if (c < 0x20 || (c >= 0x7F && c < 0xA0) || c >= 0xFFFE) return 0;
    if (c >= 0xD800 && c < 0xE000) return 0;   /* (emoji and the like: no key of the Switch's keyboard types them) */
    if (a->mode == 1 && !digit && !(c == a->left || c == a->right)) return 0;
    if ((f & 1u << 1) && (c == ' ' || c == 0x3000)) return 0;
    if ((f & 1u << 2) && c == '@') return 0;
    if ((f & 1u << 3) && c == '%') return 0;
    if ((f & 1u << 4) && c == '/') return 0;
    if ((f & 1u << 5) && c == '\\') return 0;
    if ((f & 1u << 6) && digit) return 0;
    if ((f & 1u << 7) && !digit && !(c >= 'A' && c <= 'Z' && c != 'I' && c != 'O')) return 0;
    if ((f & 1u << 8) && (c == '@' || c == '%' || c == '\\')) return 0;
    return 1;
}

/* The text with only what is allowed, at most `max` long. Returns how many characters that can be seen were taken out. */
static uint32_t ime59_clean(const Ime59Ask *a, uint16_t *s, uint32_t max) {
    uint32_t o = 0, removed = 0;
    for (uint32_t i = 0; s[i]; i++) {
        uint16_t c = s[i];
        if ((a->invalid & 1u << 7) && c >= 'a' && c <= 'z') c = (uint16_t)(c - 32);
        if (!ime59_allowed(a, c)) { removed += c >= 0x20; continue; }
        if (o < max) s[o++] = c;
    }
    s[o] = 0;
    return removed;
}

static uint32_t ime59_max(const Ime59Ask *a) {
    uint32_t max = a->max_len > 0 && a->max_len <= 1000 ? (uint32_t)a->max_len : 1000;
    if (a->room && a->room < max) max = a->room;
    return max;
}

static void ime59_map(const Ime59Ask *a, Ime59Param *p) {
    uint8_t *z = (uint8_t *)p;
    for (uint32_t i = 0; i < sizeof *p; i++) z[i] = 0;
    p->type = a->mode == 1 ? IME59_NUMBER : a->mode == 2 ? IME59_LATIN : IME59_DEFAULT;
    /* The dialog refuses a password with several lines, or with the default keyboard, and numbers with several lines. */
    if (a->password) {
        p->option |= IME59_PASSWORD;
        if (p->type == IME59_DEFAULT) p->type = IME59_LATIN;
    } else if (a->multiline && p->type != IME59_NUMBER) p->option |= IME59_MULTILINE;
    p->max_length = ime59_max(a);
    p->x = 960; p->y = 540;
    p->halign = p->valign = 1;
}

/* A line for the dialog: `first` (ASCII, or NULL), then the texts there are, on one line. */
enum { IME59_LINE = 128 };   /* [ASSUMED 4: a longer title is not needed, and may be refused] */
static void ime59_line(uint16_t *out, const char *first, const uint16_t *a, const uint16_t *b) {
    uint32_t o = 0;
    for (; first && *first && o + 1 < IME59_LINE; first++) out[o++] = (uint8_t)*first;
    const uint16_t *parts[2] = {a, b};
    for (int k = 0; k < 2; k++) {
        const uint16_t *s = parts[k];
        if (!s || !*s) continue;
        for (const char *sep = o ? " - " : ""; *sep && o + 1 < IME59_LINE; sep++) out[o++] = (uint8_t)*sep;
        for (; *s && o + 1 < IME59_LINE; s++) out[o++] = *s < 0x20 ? ' ' : *s;
    }
    if (o && out[o - 1] >= 0xD800 && out[o - 1] < 0xDC00) o--;   /* (not half a character) */
    out[o] = 0;
}

static void ime59_too_short(char *out, uint32_t min) {   /* "At least 3 characters" */
    const char *a = "At least ", *b = min == 1 ? " character" : " characters";
    char digits[12];
    uint32_t n = 0;
    while (*a) *out++ = *a++;
    do digits[n++] = (char)('0' + min % 10); while ((min /= 10) != 0);
    while (n) *out++ = digits[--n];
    while (*b) *out++ = *b++;
    *out = 0;
}

/* Close a dialog that is not wanted any more. */
static void ime59_drop(const Ime59Sys *s) {
    s->abort();
    for (int i = 0; i < 60 && s->status() == IME59_RUNNING; i++) s->sleep(16);
    s->term();
}

/* One question: 1 answered (text and *len), 0 the player backed out, -1 the dialog did not work. `text` holds IME59_TEXT
 * characters and stays the caller's until this returns; the dialog is always closed then. */
enum { IME59_TEXT = 1024 };
static int ime59_question(const Ime59Sys *s, const Ime59Ask *a, int32_t user, uint16_t *text, uint32_t *len) {
    static uint16_t title[IME59_LINE], hint[IME59_LINE];
    char why[48];
    const char *message = NULL;
    uint32_t max = ime59_max(a), min = a->min_len > 0 && (uint32_t)a->min_len <= max ? (uint32_t)a->min_len : 0, n = 0;
    for (; n < max && a->initial && a->initial[n]; n++) text[n] = a->initial[n];
    text[n] = 0;
    for (;;) {
        Ime59Param p;
        ime59_map(a, &p);
        p.user = user;
        p.text = text;
        for (uint32_t i = ime59_len(text); i < IME59_TEXT; i++) text[i] = 0;
        ime59_line(title, message, a->header, a->sub);
        if (!title[0]) ime59_line(title, a->guide && a->guide[0] ? NULL : "Enter text", a->guide, NULL);
        ime59_line(hint, NULL, a->guide, NULL);
        p.title = title;
        p.placeholder = hint[0] ? hint : NULL;
        int32_t rc = 0;
        for (int i = 0; i < 120 && (uint32_t)(rc = s->init(&p)) == IME59_BUSY; i++) s->sleep(16);   /* (the last one is closing) */
        if (rc < 0) { s->fail(IME59_F_INIT, rc); return -1; }
        /* Once a frame. Only this guest thread waits: the threads that draw and present are others. */
        int none = 0;
        for (;;) {
            s->sleep(16);
            int32_t st = s->status();
            if (st == IME59_FINISHED) break;
            if (st == IME59_RUNNING) none = 0;
            else if (st < 0 || st > IME59_FINISHED || ++none > 120) {   /* (2 seconds without a dialog) */
                s->fail(IME59_F_STATUS, st);
                ime59_drop(s);
                return -1;
            }
            if (s->escape()) { ime59_drop(s); return 0; }
        }
        Ime59Result r = {0};
        int32_t got = s->result(&r), closed = s->term();
        if (closed < 0) s->fail(IME59_F_TERM, closed);
        if (got < 0) { s->fail(IME59_F_RESULT, got); return -1; }
        if (r.end != IME59_END_OK) return 0;   /* (backed out, or the system closed it) */
        text[IME59_TEXT - 1] = 0;
        uint32_t removed = ime59_clean(a, text, max);
        n = ime59_len(text);
        if (removed) message = "Some characters can't be used here";
        else if (n < min) { ime59_too_short(why, min); message = why; }
        else { *len = n; return 1; }
        if (closed < 0) return -1;   /* (it could not be opened again) */
    }
}

#ifndef IME59_TEST
/* ---- the system ---------------------------------------------------------------------------------------------------- */
#include "pad.h"
int sceUserServiceGetInitialUser(int32_t *user);

static void ime59_fail(int32_t step, int32_t code) {   /* each kind once */
    static const char *const STEPS[IME59_F_STEPS] = {"loading libSceImeDialog", "finding its functions", "sceUserServiceGetInitialUser",
        "sceImeDialogInit", "sceImeDialogGetStatus", "sceImeDialogGetResult", "sceImeDialogTerm"};
    static uint32_t told;
    if (told >> step & 1) return;
    told |= 1u << step;
    fprintf(stderr, "[ime59] failed: %s: %#x\n", STEPS[step], (unsigned)code);
}

static int32_t (*ime59_f_init)(const Ime59Param *, void *);
static int32_t (*ime59_f_status)(void);
static int32_t (*ime59_f_result)(Ime59Result *);
static int32_t (*ime59_f_term)(void);
static int32_t (*ime59_f_abort)(void);

#ifdef IME59_LINK   /* (IME59LINK=1: bound by the link; the console's loader brings the module in with the game) */
int32_t sceImeDialogInit(const Ime59Param *, void *);
int32_t sceImeDialogGetStatus(void);
int32_t sceImeDialogGetResult(Ime59Result *);
int32_t sceImeDialogTerm(void);
int32_t sceImeDialogAbort(void);
static int ime59_load(void) {
    ime59_f_init = sceImeDialogInit; ime59_f_status = sceImeDialogGetStatus; ime59_f_result = sceImeDialogGetResult;
    ime59_f_term = sceImeDialogTerm; ime59_f_abort = sceImeDialogAbort;
    return 1;
}
#else
/* Loaded when first asked for, and found by name, so that a console that refuses it still starts the game. All through
 * libkernel, which the game imports already. */
int sceKernelLoadStartModule(const char *path, size_t args, const void *argp, uint32_t flags, const void *option, int *result);
int sceKernelDlsym(int module, const char *name, void **address);
const char *sceKernelGetFsSandboxRandomWord(void);

/* A system module's handle (also when it is loaded already [ASSUMED 5]), or the last error. */
static int32_t ime59_module(const char *file) {
    char path[256];
    const char *word = sceKernelGetFsSandboxRandomWord();   /* a title sees the system's libraries under /<word> [ASSUMED 6] */
    int32_t h = -1;
    for (int k = 0; k < 2 && h < 0; k++) {
        if (k == 0 && !(word && *word)) continue;
        if (k == 0) snprintf(path, sizeof path, "/%s/common/lib/%s", word, file);
        else snprintf(path, sizeof path, "/system/common/lib/%s", file);
        h = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, NULL);
    }
    return h;
}

static int ime59_load(void) {
    /* The official way first: it also brings in what the dialog itself needs. */
    int32_t (*load)(uint32_t) = NULL;
    int32_t sys = ime59_module("libSceSysmodule.sprx"), said = -1;
    if (sys >= 0 && sceKernelDlsym(sys, "sceSysmoduleLoadModule", (void **)&load) >= 0 && load)
        said = load(0x96);   /* SCE_SYSMODULE_IME_DIALOG [ASSUMED 7: the PS4's number] */
    int32_t h = ime59_module("libSceImeDialog.sprx");
    fprintf(stderr, "[ime59] modules: libSceSysmodule %#x, sceSysmoduleLoadModule(0x96) %#x, libSceImeDialog %#x\n", (unsigned)sys, (unsigned)said,
            (unsigned)h);
    if (h < 0) { ime59_fail(IME59_F_MODULE, h); return 0; }
    const struct { const char *name; void **at; } WANTED[] = {{"sceImeDialogInit", (void **)&ime59_f_init}, {"sceImeDialogGetStatus", (void **)&ime59_f_status},
        {"sceImeDialogGetResult", (void **)&ime59_f_result}, {"sceImeDialogTerm", (void **)&ime59_f_term}, {"sceImeDialogAbort", (void **)&ime59_f_abort}};
    for (unsigned i = 0; i < sizeof WANTED / sizeof *WANTED; i++) {
        int rc = sceKernelDlsym(h, WANTED[i].name, WANTED[i].at);
        if (rc < 0 || !*WANTED[i].at) {
            fprintf(stderr, "[ime59] not found: %s\n", WANTED[i].name);
            ime59_fail(IME59_F_SYMBOL, rc);
            return 0;
        }
    }
    return 1;
}
#endif

static int32_t ime59_s_init(const Ime59Param *p) { return ime59_f_init(p, NULL); }
static int32_t ime59_s_status(void) { return ime59_f_status(); }
static int32_t ime59_s_result(Ime59Result *r) { return ime59_f_result(r); }
static int32_t ime59_s_term(void) { return ime59_f_term(); }
static int32_t ime59_s_abort(void) { return ime59_f_abort(); }
static void ime59_s_sleep(uint32_t ms) { Sleep(ms); }

/* While the dialog has the controllers the game's reads are empty (pad.c). Should it be up but not to be seen, + and -
 * (Options and the touch pad) held for two seconds are the way out. */
static uint32_t ime59_held;
static int32_t ime59_escape(void) {
    int both = 0;
    PadState p;
    for (u32 i = 0; i < PAD_SLOTS; i++) both |= pad_get(i, &p) && (p.buttons >> 10 & 3) == 3;
    ime59_held = both ? ime59_held + 1 : 0;
    if (ime59_held < 120) return 0;
    ime59_held = 0;
    fprintf(stderr, "[ime59] Options and the touch pad held: closed\n");
    return 1;
}

/* The button that closed the dialog must not also be a press in the game: until all are let go (a second at most). */
static void ime59_let_go(void) {
    int quiet = 0;
    Sleep(50);
    for (int i = 0; i < 60 && quiet < 4; i++) {
        PadState p;
        u64 down = 0;
        for (u32 k = 0; k < PAD_SLOTS; k++) if (pad_get(k, &p)) down |= p.buttons;
        quiet = down ? 0 : quiet + 1;
        Sleep(16);
    }
}

/* 1 answered, 0 backed out, -1 no dialog (the caller answers by itself) */
static int ime59_ask(const Ime59Ask *a, uint16_t *text, uint32_t *len) {
    static int state;   /* 0 not tried, 1 there, -1 not */
    static const Ime59Sys SYS = {ime59_s_init, ime59_s_status, ime59_s_result, ime59_s_term, ime59_s_abort, ime59_s_sleep, ime59_escape, ime59_fail};
    fprintf(stderr, "[ime59] keyboard asked for: %d to %d characters, mode %u, invalid %#x, %s%s%u there\n", (int)a->min_len, (int)a->max_len,
            (unsigned)a->mode, (unsigned)a->invalid, a->multiline ? "several lines, " : "", a->password ? "password, " : "", (unsigned)ime59_len(a->initial));
    if (!state) state = ime59_load() ? 1 : -1;
    if (state < 0) return -1;
    int32_t user = -1;
    int rc = sceUserServiceGetInitialUser(&user);
    if (rc < 0) { ime59_fail(IME59_F_USER, rc); return -1; }
    ime59_held = 0;
    watchdog_pause(1);   /* (the game waits for the dialog: perhaps no frames meanwhile) */
    int ok = ime59_question(&SYS, a, user, text, len);
    ime59_let_go();
    watchdog_pause(0);
    if (ok > 0) fprintf(stderr, "[ime59] answered: %u characters\n", (unsigned)*len);
    else if (!ok) fprintf(stderr, "[ime59] cancelled\n");
    return ok;
}
#endif
/* ---- (IME59) ---- */

