// SPDX-License-Identifier: GPL-3.0-or-later
// Native AA: AMD's FSR 3.1 upscaler at the size of the screen (bridge/aa.h).
#define FFX_CPU
#include "aa.h"
bool NativeAA::init(FfxInterface api){
 if(ready)return false;
 FfxFsr3UpscalerContextDescription c{};
 c.backendInterface=api;
 c.maxRenderSize=c.maxUpscaleSize={3840,2160};
 if(ffxFsr3UpscalerGetUpscaleRatioFromQualityMode(FFX_FSR3UPSCALER_QUALITY_MODE_NATIVEAA)!=1.f)return false;
 ready=ffxFsr3UpscalerContextCreate(&ctx,&c)==FFX_OK;
 return ready;
}
bool NativeAA::jitter(FfxFloatCoords2D& out){
 out={};
 if(!ready||!enabled)return false;
 int n=ffxFsr3UpscalerGetJitterPhaseCount(3840,3840);
 return n>0 && ffxFsr3UpscalerGetJitterOffset(&out.x,&out.y,phase%n,n)==FFX_OK;
}
FfxErrorCode NativeAA::record(FfxFsr3UpscalerDispatchDescription d){
 FfxFloatCoords2D j{};
 if(!jitter(j)||!d.commandList||d.jitterOffset.x!=j.x||d.jitterOffset.y!=j.y||
    d.color.resource==d.output.resource||!(d.cameraNear>0&&d.cameraFar>d.cameraNear&&d.cameraFovAngleVertical>0&&d.frameTimeDelta>0)){
    reset=true;return FFX_ERROR_INVALID_ARGUMENT;
 }
 const FfxResource* rs[]={&d.color,&d.depth,&d.motionVectors,&d.output,&d.dilatedDepth,&d.dilatedMotionVectors,&d.reconstructedPrevNearestDepth};
 for(auto r:rs)if(!r->resource||r->description.width!=3840||r->description.height!=2160){reset=true;return FFX_ERROR_INVALID_ARGUMENT;}
 d.reset|=reset;d.renderSize=d.upscaleSize={3840,2160};
 d.preExposure=1;d.motionVectorScale={1,1};d.enableSharpening=false;
 auto rc=ffxFsr3UpscalerContextDispatch(&ctx,&d);
 reset=rc!=FFX_OK;if(!reset)++phase;
 return rc;
}
FfxErrorCode NativeAA::release(){
 toggle(false);if(!ready)return FFX_OK;
 auto rc=ffxFsr3UpscalerContextDestroy(&ctx);ready=rc!=FFX_OK;return rc;
}
