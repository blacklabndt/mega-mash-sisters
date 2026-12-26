#pragma once
#define FFX_CPU
#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_opticalflow.h>
#include "../fg-control.h"
#include "../fsr31_coherence_fg.h"
// Render-thread only. The owner retains these five shared textures until the
// last submission completes. Real frames and the 60Hz simulation stay independent.
static inline bool reject_budget(FgInputs f){return f.queue_depth!=0 || !f.estimated_ns || f.remaining_ns<=500000 ||
    f.estimated_ns>=f.remaining_ns-500000;}
static inline int fg_allow_replay(FgState* s,FgInputs f){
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
 if(s->stable<4)++s->stable;
 // The first coherent frame seeds history. Only consecutive validated pairs can generate.
 // Never hold a real frame waiting for a late intermediate frame.
 if(reject_budget(f)){s->reason="Native (timing)";return 0;}
 s->reason="Ready";
 return 1;
}

static unsigned gapPrimed57;   // FG57
struct AmdHistory {
 FfxResource flow{},scd{},depth{},motion{},previous{};
 uint64_t last=0;
 bool primed=false;
 unsigned cold=0,first=0,gap=0,deadline=0,invalid=0;
 FcHistory coherence{};
};
struct AmdSource {
 FcFrame evidence{};
 FfxFrameInterpolationPrepareDescription prepare{};
 FfxResource color{},scene{},output{};
 FfxBackbufferTransferFunction transfer{};
 float minNits=0,maxNits=0;
};
enum class AmdFrame { Native, Priming, Recorded, DiscardCommandBuffer };
inline AmdFrame recordAmdFrame(FgState& control,FgInputs gates,AmdHistory& h,
 FfxOpticalflowContext* optical,FfxFrameInterpolationContext* interpolation,const AmdSource& src){
 auto p=src.prepare;
 auto c=src.color;
 auto scene=src.scene;
 auto dst=src.output;
 // A valid metadata record must describe exactly the resources we submit.
 auto reject=[&](){fc_history_reset(&h.coherence);h.primed=false;control.stable=0;control.active=0;control.reason="Frame mismatch";return AmdFrame::Native;};
 auto e=src.evidence;
 auto matches=[&](int slot,const FfxResource& r){
   const auto& im=e.image[slot];
   return im.alloc.handle==(uintptr_t)r.resource && im.width==r.description.width && im.height==r.description.height;
 };
 if(!matches(FC_SLOT_COLOR,c)||!matches(FC_SLOT_PREHUD,scene)||!matches(FC_SLOT_DEPTH,p.depth)||
    !matches(FC_SLOT_MOTION,p.motionVectors)||e.output.handle!=(uintptr_t)dst.resource||e.frame!=p.frameID||
    e.frame_time_ms!=p.frameTimeDelta||e.camera.mv_scale_x!=p.motionVectorScale.x||e.camera.mv_scale_y!=p.motionVectorScale.y||
    e.camera.near_z!=p.cameraNear||e.camera.far_z!=p.cameraFar||e.camera.fov_y!=p.cameraFovAngleVertical||
    e.exclusive_count>FC_MAX_EXCLUSIVE-5)return reject();
 for(auto r:{h.flow,h.scd,h.depth,h.motion,h.previous})e.exclusive[e.exclusive_count++]={(uintptr_t)r.resource,0,0};
 FcConfig cfg{};fc_config_default(&cfg);cfg.display_w=1920;cfg.display_h=1080;cfg.render_w=p.renderSize.width;cfg.render_h=p.renderSize.height;
 FcResult audit{};
 if(fc_check(&cfg,&h.coherence,&e,&audit)==FC_REJECT)return reject();
 if(audit.verdict!=FC_ACCEPT||!gates.history_valid){
    static unsigned reports;
    if(reports++<64)fprintf(stderr,"[history] serial=%llu reset_bits=%u source_valid=%d stable=%u\n",(unsigned long long)p.frameID,(unsigned)audit.reset,gates.history_valid,control.stable);
 }
 // FG57C: only a skipped frame before this one. It can seed the history now (reset below, so it is not shown).
 const bool gap57=audit.verdict==FC_PRIME&&audit.reset==FC_RESET_FRAME_GAP&&gates.history_valid&&control.stable>=2;
 gates.history_valid &= audit.verdict==FC_ACCEPT||gap57;
 gates.hud_valid &= audit.hud_separated;
 if(!(p.frameID%600))fprintf(stderr,"[hist-block] id=%llu cold=%u first=%u gap=%u deadline=%u invalid=%u\n",(unsigned long long)p.frameID,h.cold,h.first,h.gap,h.deadline,h.invalid);
 if(!fg_allow_replay(&control,gates)){
   if(control.stable && reject_budget(gates))++h.deadline;else ++h.invalid;
   h.primed=false;return AmdFrame::Native;
 }
 auto valid=[&](FfxResource r){return r.resource && r.description.width==1920 && r.description.height==1080;};
 auto grid=[&](FfxResource r){return r.resource && r.description.width==p.renderSize.width && r.description.height==p.renderSize.height;};
 if(!optical||!interpolation||!p.commandList||!valid(c)||!valid(scene)||!valid(dst)||
    dst.resource==c.resource||dst.resource==scene.resource||!grid(p.depth)||!grid(p.motionVectors)||
    !((p.renderSize.width==1920&&p.renderSize.height==1080)||(p.renderSize.width==1920&&p.renderSize.height==1080))||!h.flow.resource||!h.scd.resource||
    !grid(h.depth)||!grid(h.motion)||!grid(h.previous)||!(p.cameraNear>0&&p.cameraFar>p.cameraNear)||
    !(p.cameraFovAngleVertical>0&&p.cameraFovAngleVertical<3.142f)||!(p.frameTimeDelta>0&&p.frameTimeDelta<25)||
    !p.motionVectorScale.x||!p.motionVectorScale.y){
  h.primed=false;control.reason="Invalid inputs";return AmdFrame::Native;
 }
 const bool reset=gap57||control.stable<2||!h.primed||p.frameID!=h.last+1;   // FG57C
 if(reset){
   if(!h.primed)++h.cold;
   if(control.stable<2)++h.first;
   if(p.frameID!=h.last+1)++h.gap;
 }
 h.primed=false;
 p.dilatedDepth=h.depth;p.dilatedMotionVectors=h.motion;p.reconstructedPrevDepth=h.previous;
 auto fail=[&](){control.reason="AMD dispatch failed";return AmdFrame::DiscardCommandBuffer;};
 if(ffxFrameInterpolationPrepare(interpolation,&p)!=FFX_OK)return fail();
 FfxOpticalflowDispatchDescription of{};
 of.commandList=p.commandList;of.color=scene;of.reset=reset;of.backbufferTransferFunction=src.transfer;
 of.minMaxLuminance={src.minNits,src.maxNits};of.opticalFlowVector=h.flow;of.opticalFlowSCD=h.scd;
 if(ffxOpticalflowContextDispatch(optical,&of)!=FFX_OK)return fail();
 FfxFrameInterpolationDispatchDescription fi{};
 fi.commandList=p.commandList;fi.displaySize={1920,1080};fi.renderSize=p.renderSize;
 fi.currentBackBuffer=c;if(c.resource!=scene.resource)fi.currentBackBuffer_HUDLess=scene;fi.output=dst;
 fi.interpolationRect.width=1920;fi.interpolationRect.height=1080;
 fi.opticalFlowVector=h.flow;fi.opticalFlowSceneChangeDetection=h.scd;
 fi.opticalFlowBufferSize={h.flow.description.width,h.flow.description.height};
 fi.opticalFlowScale={1.f/1920,1.f/1080};fi.opticalFlowBlockSize=8;
 fi.cameraNear=p.cameraNear;fi.cameraFar=p.cameraFar;fi.cameraFovAngleVertical=p.cameraFovAngleVertical;
 fi.viewSpaceToMetersFactor=p.viewSpaceToMetersFactor;fi.frameTimeDelta=p.frameTimeDelta;
 fi.reset=reset;fi.frameID=p.frameID;fi.backBufferTransferFunction=src.transfer;
 fi.minMaxLuminance[0]=src.minNits;fi.minMaxLuminance[1]=src.maxNits;
 fi.dilatedDepth=h.depth;fi.dilatedMotionVectors=h.motion;fi.reconstructedPrevDepth=h.previous;
 if(ffxFrameInterpolationDispatch(interpolation,&fi)!=FFX_OK)return fail();
 h.primed=true;h.last=p.frameID;
 gapPrimed57+=gap57;   // FG57C
 // Only the presenter can mark active after successful presentation.
 control.reason=reset?"Priming":"Pending display";
 return reset?AmdFrame::Priming:AmdFrame::Recorded;
}
