#pragma once
#include <stdint.h>
typedef struct {
 int amd_ready,offline_match,history_valid,motion_valid,depth_valid,hud_valid;
 int cut,refresh_mhz,queue_depth;
 uint64_t remaining_ns,estimated_ns;
} FgInputs;
typedef struct {int requested,active; unsigned stable; const char* reason;} FgState;
static inline void fg_toggle(FgState* s){
 s->requested=!s->requested; s->active=0;s->stable=0;s->reason="Waiting for game data";
}
static inline int fg_allow(FgState* s,FgInputs f){
 s->active=0;
 const char* reason=0;
 if(!s->requested)reason="Off";
 else if(!f.offline_match)reason="Offline match required";
 else if(f.refresh_mhz<119000||f.refresh_mhz>121000)reason="120 Hz required";
 else if(!f.amd_ready)reason="AMD unavailable";
 else if(f.cut||!f.history_valid)reason="Resetting history";
 else if(!f.motion_valid)reason="No verified motion";
 else if(!f.depth_valid)reason="No verified depth";
 else if(!f.hud_valid)reason="No HUD separation";
 if(reason){s->reason=reason;s->stable=0;return 0;}
 if(s->stable<30)++s->stable;
 if(s->stable<30){s->reason="Checking history";return 0;}
 // Never hold a real frame waiting for a late intermediate frame.
 if(f.queue_depth!=0 || !f.estimated_ns || f.remaining_ns<=500000 ||
    f.estimated_ns>=f.remaining_ns-500000){s->reason="Native (timing)";return 0;}
 s->reason="Ready";
 return 1;
}
extern FgState fg_state;
