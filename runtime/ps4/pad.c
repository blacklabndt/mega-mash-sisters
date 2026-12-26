/* The PS4's controllers for hle_pad.c: DualShock 4s through libScePad, behind the XInput backend's
 * two calls (XInputGetState, XInputSetState). Pad i is the i-th signed-in user's (up to 4);
 * users who sign in later are found when their pad is next asked for (every half second while
 * missing, hle_pad.c). The DualShock 4's buttons have XInput's positions - Cross the bottom one,
 * Circle the right, Square the left, Triangle the top; Options is Start, the touch pad click Back -
 * and L2/R2 are its analog triggers. */
#include <stdint.h>
#include <string.h>

#include <orbis/Pad.h>
#include <orbis/UserService.h>

#include <windows.h>

#include "../gpu_menu.h"

typedef struct { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XPad;   /* (hle_pad.c's) */
typedef struct { DWORD packet; XPad pad; } XState;
typedef struct { WORD left, right; } XVibration;

#define PADS 4
static struct { int32_t user; int handle; } pads[PADS] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
static SRWLOCK pads_lock = SRWLOCK_INIT;
static int started;

int ps4_pad_start(void) {
    if (started) return started > 0;
    sceUserServiceInitialize(NULL);
    started = scePadInit() == 0 ? 1 : -1;
    return started > 0;
}

/* The pad of the i-th signed-in user, opened on first use. */
static int handle_of(DWORD i) {
    if (i >= PADS) return -1;
    AcquireSRWLockExclusive(&pads_lock);
    OrbisUserServiceLoginUserIdList list;
    memset(&list, 0, sizeof list);
    int32_t user = -1;
    if (sceUserServiceGetLoginUserIdList(&list) == 0) {
        int n = 0;
        for (int k = 0; k < ORBIS_USER_SERVICE_MAX_LOGIN_USERS; k++)
            if (list.userId[k] != -1 && n++ == (int)i) { user = list.userId[k]; break; }
    }
    if (pads[i].user != user && pads[i].handle >= 0) { scePadClose(pads[i].handle); pads[i].handle = -1; }
    pads[i].user = user;
    if (user != -1 && pads[i].handle < 0) pads[i].handle = scePadOpen(user, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
    int h = pads[i].handle;
    ReleaseSRWLockExclusive(&pads_lock);
    return h;
}

/* 0..255 (128 the centre) to -32768..32767; `flip` turns it over (XInput's +y is up, the DualShock's down) */
static SHORT axis(uint8_t v, int flip) {
    int a = ((int)v - 128) * 258;
    if (flip) a = -a;
    return (SHORT)(a < -32768 ? -32768 : a > 32767 ? 32767 : a);
}

/* 0 with the pad's state, else its absence (ERROR_DEVICE_NOT_CONNECTED). */
DWORD ps4_pad_get_state(DWORD i, XState *out) {
    int h = handle_of(i);
    OrbisPadData d;
    memset(&d, 0, sizeof d);
    if (h < 0 || scePadReadState(h, &d) != 0 || !d.connected) return 1167;
    static const struct { uint32_t ds4; WORD x; } MAP[] = {
        {ORBIS_PAD_BUTTON_CROSS, 0x1000}, {ORBIS_PAD_BUTTON_CIRCLE, 0x2000}, {ORBIS_PAD_BUTTON_SQUARE, 0x4000},
        {ORBIS_PAD_BUTTON_TRIANGLE, 0x8000}, {ORBIS_PAD_BUTTON_TOUCH_PAD, 0x0020}, {ORBIS_PAD_BUTTON_OPTIONS, 0x0010},
        {ORBIS_PAD_BUTTON_L3, 0x0040}, {ORBIS_PAD_BUTTON_R3, 0x0080}, {ORBIS_PAD_BUTTON_L1, 0x0100},
        {ORBIS_PAD_BUTTON_R1, 0x0200}, {ORBIS_PAD_BUTTON_UP, 0x0001}, {ORBIS_PAD_BUTTON_DOWN, 0x0002},
        {ORBIS_PAD_BUTTON_LEFT, 0x0004}, {ORBIS_PAD_BUTTON_RIGHT, 0x0008},
    };
    memset(out, 0, sizeof *out);
    out->packet = d.timestamp;
    for (unsigned k = 0; k < sizeof MAP / sizeof *MAP; k++)
        if (d.buttons & MAP[k].ds4) out->pad.buttons |= MAP[k].x;
    out->pad.lt = d.analogButtons.l2;
    out->pad.rt = d.analogButtons.r2;
    out->pad.lx = axis(d.leftStick.x, 0);
    out->pad.ly = axis(d.leftStick.y, 1);
    out->pad.rx = axis(d.rightStick.x, 0);
    out->pad.ry = axis(d.rightStick.y, 1);
    /* L3+R3 pressed together: the settings menu, opened or closed (gpu_menu.c; its Graphics page also
     * saves a 10 s profile, debug_profile.h) - from any of the pads, each with its own press */
    static int combo_held[PADS];
    int combo = (d.buttons & (ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3)) == (ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3);
    if (combo && !combo_held[i]) menu_request_toggle();
    combo_held[i] = combo;
    return 0;
}

DWORD ps4_pad_set_state(DWORD i, XVibration *v) {
    if (i >= PADS || pads[i].handle < 0) return 1167;
    OrbisPadVibeParam vibe = {(uint8_t)(v->left >> 8), (uint8_t)(v->right >> 8)};   /* (large motor, small motor) */
    return scePadSetVibration(pads[i].handle, &vibe) == 0 ? 0 : 1167;
}
