/* The logic of PAD62A (a pad that goes and comes back) and PAD62B (motion from the DualSense), with no system calls, so
 * that it also builds as a test on a PC. Used by hle_hid.c and ps5/pad.c. Off: PS5_NO_PAD62A, PS5_NO_PAD62B. */
#ifndef PAD62_H
#define PAD62_H
#include <stdint.h>
#if defined SSBU_PS5 && !defined PS5_NO_PAD62A
#define PAD62A 1
#endif
#if defined SSBU_PS5 && !defined PS5_NO_PAD62B
#define PAD62B 1
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"   /* (each file uses its half) */

/* ---- PAD62A: is a player's controller there? ----------------------------------------------
 * Longer than hle_pad.c's 500 ms between two looks for a missing pad, so that a pad which is gone for one
 * reading is back before the game hears of it. */
#define PAD62_HOLD_MS 750
enum { PAD62_NOTHING, PAD62_LOST, PAD62_GONE, PAD62_BACK };
typedef struct {
    int seen;        /* the pad has been there since launch */
    int away;        /* the pad is not there now */
    int gone;        /* and the game has been told */
    int gc;          /* the kind it last played as */
    uint64_t since;  /* (away) since when, in ms */
} Pad62Slot;

/* One look at a player's pad. Returns what the game sees: 0 no controller, 1 a Pro Controller, 2 a GameCube one.
 * keep: a player who counts as connected before a pad was ever there (player 1 while the pads are being found, as
 * without PAD62A). *event: what to log. */
static int pad62_look(Pad62Slot *s, int there, int gc, int keep, uint64_t now, int *event) {
    *event = PAD62_NOTHING;
    if (there) {
        if (s->away) *event = PAD62_BACK;
        s->seen = 1;
        s->away = s->gone = 0;
        s->gc = gc;
        return gc ? 2 : 1;
    }
    if (!s->seen) return keep ? 1 : 0;
    if (!s->away) { s->away = 1; s->since = now; *event = PAD62_LOST; }
    if (!s->gone && now - s->since >= PAD62_HOLD_MS) { s->gone = 1; *event = PAD62_GONE; }
    return s->gone ? 0 : s->gc ? 2 : 1;
}

/* The user whose pad is player i + 1, -1 for none. ids: the users logged in. Player 1 is the user who started the game; the
 * others keep their player for as long as the game runs, also while they are logged out (without this, a user
 * who leaves moves the users after them to other players). A new user takes a player nobody has had, or
 * the first one whose user is away. */
static int32_t pad62_user(int32_t owner[4], const int32_t ids[4], int32_t initial, unsigned i) {
    owner[0] = initial;
    if (i == 0) return initial;
    for (int k = 0; k < 4; k++) {
        int known = ids[k] < 0 || ids[k] == initial, at = 0;
        for (int p = 1; p < 4 && !known; p++) known = owner[p] == ids[k];
        if (known) continue;
        for (int p = 1; p < 4 && !at; p++) if (owner[p] < 0) at = p;
        for (int p = 1; p < 4 && !at; p++) {
            int here = 0;
            for (int j = 0; j < 4; j++) here |= owner[p] == ids[j];
            if (!here) at = p;
        }
        if (at) owner[at] = ids[k];
    }
    for (int k = 0; k < 4; k++) if (owner[i] >= 0 && owner[i] == ids[k]) return owner[i];
    return -1;
}

/* ---- PAD62B: motion ------------------------------------------------------------------------
 * From the pad (scePad): x to the right, y up out of the pad's face, z towards the player. Lying flat, its acceleration
 * is (0, +1, 0) in G; angular velocity in radians a second; orientation as a quaternion x, y, z, w.
 * To the console (nn::hid): x to the right, y away from the player, z up out of the face. Lying flat, its
 * acceleration is (0, 0, -1) in G (what hle_hid.c has always said); angular velocity in turns a second.
 * Same vector in the two: (x, y, z) -> (x, -z, y), a quarter turn about x (determinant +1: both right-handed), so
 * angular velocity goes the same way. The acceleration also changes sign, as the two rest values say. */
typedef struct { float q[4], accel[3], gyro[3]; } Pad62Raw;
typedef struct { float accel[3], turn[3], dir[9]; } Pad62Motion;

static int pad62_convert(const Pad62Raw *r, Pad62Motion *m) {   /* 0: no sample (the sensor is off) */
    const float *f = (const float *)r;
    for (int i = 0; i < 10; i++) if (!(f[i] > -1000.0f && f[i] < 1000.0f)) return 0;   /* (not a number, too) */
    const float *a = r->accel, *w = r->gyro, turn = 1.0f / 6.28318531f;
    if (a[0] == 0 && a[1] == 0 && a[2] == 0) return 0;
    m->accel[0] = -a[0]; m->accel[1] = a[2]; m->accel[2] = -a[1];
    m->turn[0] = w[0] * turn; m->turn[1] = -w[2] * turn; m->turn[2] = w[1] * turn;
    float x = r->q[0], y = -r->q[2], z = r->q[1], k = r->q[3], n = x * x + y * y + z * z + k * k;
    if (n < 0.25f) { x = y = z = 0; k = n = 1; }
    float s = 2.0f / n;
    /* a row per axis of the controller: where it points in the room */
    m->dir[0] = 1 - s * (y * y + z * z); m->dir[1] = s * (x * y + z * k);     m->dir[2] = s * (x * z - y * k);
    m->dir[3] = s * (x * y - z * k);     m->dir[4] = 1 - s * (x * x + z * z); m->dir[5] = s * (y * z + x * k);
    m->dir[6] = s * (x * z + y * k);     m->dir[7] = s * (y * z - x * k);     m->dir[8] = 1 - s * (x * x + y * y);
    return 1;
}

/* Still for half a second: turning less than 7 degrees a second, and pulled by gravity alone. */
typedef struct { float angle[3]; uint64_t at, moved; int resting; } Pad62Track;
static void pad62_track(Pad62Track *t, const Pad62Motion *m, uint64_t us) {
    if (t->at && us == t->at) return;   /* (the same sample again) */
    float dt = t->at && us > t->at && us - t->at < 100000 ? (float)(us - t->at) / 1e6f : 0;   /* (a gap is not a turn) */
    float w2 = 0, a2 = 0;
    for (int i = 0; i < 3; i++) {
        t->angle[i] += m->turn[i] * dt;
        w2 += m->turn[i] * m->turn[i];
        a2 += m->accel[i] * m->accel[i];
    }
    if (w2 > 0.02f * 0.02f || a2 < 0.9f || a2 > 1.1f || !t->at || us < t->at) t->moved = us;
    t->at = us;
    t->resting = us - t->moved >= 500000;
}
#pragma clang diagnostic pop
#endif
