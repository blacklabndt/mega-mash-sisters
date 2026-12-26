// SPDX-License-Identifier: GPL-3.0-or-later
/* PS5: what the diagnostics themselves take of the threads a picture waits for. host.c has the functions.
 *
 * Every line printed is timed where all prints pass (host.c's log ring: formatting, the ring's lock and the copy), and the
 * diagnostics that do more than print are timed around their work with diag_note. Every 300 presented frames:
 *
 * [diag-cost] draw_us, present_us: spent in diagnostics since the last line on the thread that draws, and on the one that
 *             presents (the game's pictures and the generated ones); frame_max_us: the most by both together between two of
 *             the game's presents; worst_us, worst: the longest single one on either thread, and which;
 *             other_us, other_max_us, other: all the remaining threads' (the first a sum over them, which no picture waits
 *             for unless they hold a lock meanwhile), the longest and which; lines: printed by all.
 *             Not in it: counters kept while drawing, and the writes to the disk ([log54]: a thread of its own). */
#ifndef PS5_DIAG_COST_H
#define PS5_DIAG_COST_H
#if defined(SSBU_PS5) && defined(SSBU_GAME_DATA_DIRECTORY)
enum { DIAG_DRAW, DIAG_PRESENT, DIAG_OTHER, DIAG_ROLES };
void diag_role(int role);                                   /* the calling thread is that one */
void diag_note(const char *what, unsigned long long ns);    /* `what` took ns on the calling thread; a string that stays */
void diag_frame(unsigned long long frame);                  /* after each present of the game's */
#else
#define DIAG_DRAW 0
#define DIAG_PRESENT 1
#define diag_role(role) ((void)0)
#define diag_note(what, ns) ((void)(ns))
#define diag_frame(frame) ((void)0)
#endif
#endif
