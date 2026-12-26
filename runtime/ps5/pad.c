/* DualSense input for the runtime XInput interface. scePadRead sample layout
 * and button numbering follow the Longshot Oberon user-space platform layer. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <stdio.h>
#include "../gpu_menu.h"
#include "pad62.h"

typedef struct { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XPad;
typedef struct { DWORD packet; XPad pad; } XState;
typedef struct { WORD left, right; } XVibration;
struct users { int32_t id[4]; };
struct sample {
    uint32_t buttons;
    uint8_t lx, ly, rx, ry, lt, rt, reserved[66];
    int32_t connected;
    uint64_t timestamp;
    uint8_t tail[32];
};
_Static_assert(sizeof(struct sample) == 120 && offsetof(struct sample, timestamp) == 80, "DualSense ABI");
int sceUserServiceInitialize(const void *);
int sceUserServiceGetInitialUser(int32_t *);
int sceUserServiceGetLoginUserIdList(struct users *);
int scePadInit(void);
int scePadOpen(int32_t, int32_t, int32_t, const void *);
int scePadGetHandle(int32_t, int32_t, int32_t);
int scePadRead(int32_t, void *, int32_t);
int scePadClose(int32_t);
int scePadSetVibrationMode(int32_t, int32_t);
int scePadSetMotionSensorState(int32_t, int32_t);
int scePadSetVibration(int32_t, const void *);
static struct {
    int32_t user, handle;
    int menu_down;
    struct sample last;
} slots[4];
static SRWLOCK lock = SRWLOCK_INIT;
static int initialized;
static int32_t initial_user = -1;

int ps4_pad_start(void) {
    if (!initialized) {
        for (int i = 0; i < 4; i++) slots[i].user = slots[i].handle = -1;
        sceUserServiceInitialize(NULL);
        initialized = sceUserServiceGetInitialUser(&initial_user) >= 0 && scePadInit() >= 0;
    }
    return initialized;
}

static int acquire(unsigned i) {
    struct users users;
    int32_t id = initial_user;
    if (i != 0) {
        if (sceUserServiceGetLoginUserIdList(&users) < 0) return -1;
#ifdef PAD62A
        static int32_t owner62[4] = {-1, -1, -1, -1};   /* users keep their players */
        int32_t had = owner62[i];
        id = pad62_user(owner62, users.id, initial_user, i);
        if (owner62[i] != had) fprintf(stderr, "[pad62] player %u is a user of their own now%s\n", i + 1, had >= 0 ? " (the one before is logged out)" : "");
#else
        unsigned slot = 1;
        id = -1;
        for (unsigned k = 0; k < 4; k++) {
            if (users.id[k] < 0 || users.id[k] == initial_user) continue;
            if (slot++ == i) { id = users.id[k]; break; }
        }
#endif
    }
    if (slots[i].user != id) {
        if (slots[i].handle >= 0) scePadClose(slots[i].handle);
        memset(&slots[i], 0, sizeof slots[i]);
        slots[i].user = id;
        slots[i].handle = -1;
    }
    if (id >= 0 && slots[i].handle < 0) {
        int h = scePadOpen(id, 0, 0, NULL);
        if (h < 0) h = scePadGetHandle(id, 0, 0);
        if (h >= 0) scePadSetVibrationMode(h, 2);
#ifdef PAD62B
        if (h >= 0) {
            int rc = scePadSetMotionSensorState(h, 1);
            fprintf(stderr, "[pad62] player %u: motion sensor on: %#x\n", i + 1, (unsigned)rc);
        }
#endif
        slots[i].handle = h;
    }
    return slots[i].handle;
}

static SHORT axis(uint8_t v, int invert) {
    int n = ((int)v - 128) * (invert ? -258 : 258);
    return (SHORT)(n < -32768 ? -32768 : n > 32767 ? 32767 : n);
}

DWORD ps4_pad_get_state(DWORD i, XState *out) {
    static const struct { uint32_t src; WORD dest; } map[] = {
        {0x4000,0x1000},{0x2000,0x2000},{0x8000,0x4000},{0x1000,0x8000},
        {0x100000,0x20},{8,0x10},{2,0x40},{4,0x80},{0x400,0x100},
        {0x800,0x200},{0x10,1},{0x40,2},{0x80,4},{0x20,8}
    };
    if (i >= 4 || !out) return 1167;
    AcquireSRWLockExclusive(&lock);
    int h = acquire(i);
    struct sample readings[64];
    int count = h < 0 ? -1 : scePadRead(h, readings, 64);
    if (count > 0 && count <= 64) slots[i].last = readings[count - 1];
    struct sample d = slots[i].last;
    int connected = count >= 0 && count <= 64 && d.connected;
    if (!connected || (d.buttons & 0x80000000u)) {
        memset(out, 0, sizeof *out);
        slots[i].menu_down = 0;
    } else {
        memset(out, 0, sizeof *out);
        out->packet = (DWORD)d.timestamp;
        for (unsigned k = 0; k < sizeof map / sizeof map[0]; k++)
            if (d.buttons & map[k].src) out->pad.buttons |= map[k].dest;
        out->pad.lt = d.lt; out->pad.rt = d.rt;
        out->pad.lx = axis(d.lx, 0); out->pad.ly = axis(d.ly, 1);
        out->pad.rx = axis(d.rx, 0); out->pad.ry = axis(d.ry, 1);
        int combo = (d.buttons & 6) == 6;
        if (combo && !slots[i].menu_down) menu_request_toggle();
        slots[i].menu_down = combo;
    }
    ReleaseSRWLockExclusive(&lock);
    return connected ? 0 : 1167;
}

#ifdef PAD62B
/* PAD62B: the last sample's orientation (at 12), acceleration (28) and angular velocity (40), and its time in microseconds. */
_Static_assert(offsetof(struct sample, reserved) == 10 && sizeof(Pad62Raw) == 40, "DualSense motion");
int pad62_sample(unsigned i, Pad62Raw *out, uint64_t *us) {
    if (i >= 4) return 0;
    AcquireSRWLockShared(&lock);
    int ok = initialized && slots[i].handle >= 0 && slots[i].last.connected;
    memcpy(out, slots[i].last.reserved + 2, sizeof *out);
    *us = slots[i].last.timestamp;
    ReleaseSRWLockShared(&lock);
    return ok;
}
#endif

DWORD ps4_pad_set_state(DWORD i, XVibration *v) {
    if (i >= 4 || !v) return 1167;
    uint8_t motors[] = {v->left >> 8, v->right >> 8};
    AcquireSRWLockExclusive(&lock);
    int h = slots[i].handle;
    int ok = h >= 0 && scePadSetVibration(h, motors) >= 0;
    ReleaseSRWLockExclusive(&lock);
    return ok ? 0 : 1167;
}

int ps5_pad_close(void) {
    int result = 0;
    AcquireSRWLockExclusive(&lock);
    if (initialized) {
        for (unsigned i = 0; i < 4; i++) {
            if (slots[i].handle >= 0) {
                int rc = scePadClose(slots[i].handle);
                if (rc < 0) result = rc;
            }
            memset(&slots[i], 0, sizeof slots[i]);
            slots[i].user = slots[i].handle = -1;
        }
    }
    initialized = 0;
    ReleaseSRWLockExclusive(&lock);
    return result;
}
