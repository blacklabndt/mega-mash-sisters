#pragma once
#include <FidelityFX/host/ffx_fsr3upscaler.h>
struct NativeAA {
 FfxFsr3UpscalerContext ctx{};
 bool ready=false,enabled=false,reset=true;
 unsigned phase=0;
 bool init(FfxInterface api);
 void toggle(bool on){if(enabled!=on){reset=true;phase=0;} enabled=on&&ready;}
 bool jitter(FfxFloatCoords2D& out);
 FfxErrorCode record(FfxFsr3UpscalerDispatchDescription d);
 FfxErrorCode release();
};
