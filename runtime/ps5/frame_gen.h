/* PS5 frame generation: what the display queue (ipc_vi.c, frame_gen_vi.h), the refresh clock (gpu_display.c), the GPU
 * thread (gpu_queue.c) and the renderer's side (gpu_d3d11.c's layer) give each other. Only with PS5_FRAME_GEN.
 *
 * The vsync thread does all the presenting: the real picture at the refresh (59.94 a second), the generated one at the
 * midpoint before it, from inside display_wait_tick. The GPU thread draws, and dispatches the interpolation once a
 * picture's last draw is in. Times are rt_now_ns. */
#ifndef PS5_FRAME_GEN_H
#define PS5_FRAME_GEN_H
#include "host.h"

/* the renderer's side: called by the vsync thread */
int lm_armed(void);                                    /* frame generation is running: a midpoint to schedule */
unsigned lm_wake_offset(void);                         /* us before the refresh to signal it to the game (0: at it) */
unsigned lm_probe_lead(void);                          /* us before the midpoint to look for the generated picture first */
void lm_set_target(long long delta_ns);                /* the next midpoint, from now */
int lm_midpoint(u64 guest, int final, u64 queued);     /* show the generated picture before `guest`; 1: not ready, ask again */
int lm_before_claim(u64 guest, u64 now);               /* `guest`'s last draw is still expected: worth a short wait */
int lm_prime_queue(void);                              /* asks once for one refresh of hold (generated pictures come late) */
int lm_retry_ok(void);                                 /* that is still so */
void ac24_scan(u64 epoch, u64 mark, u64 submitted, u64 retired, u64 reached, u64 waited, unsigned depth, u64 guest);

/* the display queue's side */
int lm_peek(int final);                                /* (gpu_display.c, at the midpoint) lm_midpoint for the oldest queued picture */
void lm_signal_once(void);                             /* (gpu_display.c) the refresh signalled to the game early */
u64 lm_epoch(void);                                    /* pictures taken so far */
/* (the GPU thread) where a buffer is: 0, 1, 2 the oldest queued and those behind it, -2 on screen, -1 unknown; not queued yet:
 * the place it will get. *snapshot: bits for the traces */
int lm_position(u64 guest, u64 *epoch, unsigned *snapshot);
extern u64 lat53_enq, lat53_acq, lat53_deq;            /* (vsync thread) the picture being shown: queued, taken, handed to the game */

/* the GPU thread's side (gpu_queue.c) */
u64 ac24_submit(void);                                 /* submissions queued so far */
u64 ac24_retire(void);                                 /* and run */
u64 ac24_running(void);                                /* the number of the one running, 0: none */

/* the event trace (fg/trace.h): empty functions without PS5_TRACE */
unsigned pick37(unsigned mask);                        /* the frame number, 0: not traced */
void event37(unsigned frame, unsigned kind, unsigned id, u64 a, u64 b, u64 c, u64 d, u64 e);
u64 clock42(void);
void start42(unsigned id, u64 submit, u64 pick);       /* a submission starts on this thread */
void end42(void);
unsigned latest42(void);                               /* the last picture queued (numbered as they were handed out) */
#endif
