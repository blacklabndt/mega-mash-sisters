/* Bridge from the coherence guard to fg-control.h (FgInputs).
 *
 * Writes the five data-validity fields fg_allow() consumes. The other
 * FgInputs fields (amd_ready, offline_match, refresh, timing) are untouched.
 *   history_valid  verdict is FC_ACCEPT
 *   cut            scene cut, camera cut or producer cut hint
 *   depth_valid    depth and camera clean
 *   motion_valid   motion and camera clean
 *   hud_valid      colour and pre-HUD clean and distinct resources
 * The per-input fields describe only their own inputs; any FC_REJECT or
 * FC_PRIME still clears history_valid, which fg_allow() checks first. */
#ifndef FSR31_COHERENCE_FG_H
#define FSR31_COHERENCE_FG_H

#include "fsr31_coherence.h"
#include "fg-control.h"

static inline void fc_fill_fg_inputs(const FcResult* r, FgInputs* f) {
  const uint32_t cam = r->slot_reject[FC_SLOT_CAMERA] |
                       r->slot_reject[FC_SLOT_FRAME];
  f->history_valid = r->verdict == FC_ACCEPT;
  f->cut = (r->reset & (FC_RESET_SCENE_CUT | FC_RESET_CAMERA_CUT |
                        FC_RESET_CUT_HINT)) != 0;
  f->depth_valid = !cam && !r->slot_reject[FC_SLOT_DEPTH];
  f->motion_valid = !cam && !r->slot_reject[FC_SLOT_MOTION];
  f->hud_valid = r->hud_separated;
}

#endif
