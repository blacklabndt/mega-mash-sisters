// fsr31_reproject.hlsl - camera-only motion vectors for AMD FSR 3.1 frame interpolation.
// GPU twin of fsr31r_pixel() in fsr31_reproject.c; conventions are in fsr31_reproject.h.
// Entry CSMain, cs_5_0 (fxc) or cs_6_0 (dxc, -spirv for Vulkan). 8x8 threads:
// dispatch ceil(width / 8) x ceil(height / 8) x 1. Constants come from fsr31r_setup().

#define FSR31R_CB_RESET    1u
#define FSR31R_CB_REVERSED 2u
#define FSR31R_CB_FG_DEPTH 4u
#define FSR31R_CB_FG_MASK  8u
#define FSR31R_MIN_W       1e-6f

#define FSR31R_PX_VALID      0u
#define FSR31R_PX_FOREGROUND 1u
#define FSR31R_PX_INVALID    2u
#define FSR31R_PX_RESET      3u

// 128 bytes, same layout as Fsr31rConstants. R rows are float4 rows of R = prev * inverse(cur).
cbuffer Fsr31rConstants : register(b0)
{
    float4 R0;
    float4 R1;
    float4 R2;
    float4 R3;
    float4 Viewport;  // width, height, 1 / width, 1 / height
    float4 Ndc;       // z_scale, z_bias, y_sign, max_motion_px
    float4 Misc;      // jitter delta x, jitter delta y, fg depth, 0
    uint4  Flags;     // FSR31R_CB_* in x
};

Texture2D<float>     Depth     : register(t0);  // stored depth, R32_FLOAT view of the depth buffer
RWTexture2D<float2> Motion : register(u0);
RWTexture2D<float> ReducedDepth : register(u1);
float nearest(uint2 p) {
    uint2 t=2*p;
    float d0=Depth.Load(int3(t,0));
    float d1=Depth.Load(int3(t+uint2(1,0),0));
    float d2=Depth.Load(int3(t+uint2(0,1),0));
    float d3=Depth.Load(int3(t+uint2(1,1),0));
    return min(min(d0,d1), min(d2,d3));
}
// Bit test, so the NaN / inf guards survive compiler float relaxations.
bool Finite(float v)
{
    return (asuint(v) & 0x7f800000u) != 0x7f800000u;
}

uint Reproject(uint2 p, out float2 motion)
{
    uint flags = Flags.x;
    motion = float2(0.0f, 0.0f);
    if ((flags & FSR31R_CB_RESET) != 0u)
        return FSR31R_PX_RESET;
    float d = nearest(p);
    if (!Finite(d) || !(d >= 0.0f && d <= 1.0f))
        return FSR31R_PX_INVALID;
    if ((flags & FSR31R_CB_FG_MASK) != 0u && 0u != 0u)
        return FSR31R_PX_FOREGROUND;
    if ((flags & FSR31R_CB_FG_DEPTH) != 0u) {
        float cut = Misc.z;
        bool nearer = (flags & FSR31R_CB_REVERSED) != 0u ? d > cut : d < cut;
        if (nearer)
            return FSR31R_PX_FOREGROUND;
    }

    float px = (float)p.x + 0.5f;
    float py = (float)p.y + 0.5f;
    float ysign = Ndc.z;
    float4 n = float4(px * 2.0f * Viewport.z - 1.0f,
                      ysign * (1.0f - py * 2.0f * Viewport.w),
                      d * Ndc.x + Ndc.y,
                      1.0f);

    float hx = dot(R0, n);
    float hy = dot(R1, n);
    float hw = dot(R3, n);
    if (!Finite(hw) || !(hw > FSR31R_MIN_W))
        return FSR31R_PX_INVALID;

    float qx = (hx / hw * 0.5f + 0.5f) * Viewport.x;
    float qy = (0.5f - ysign * hy / hw * 0.5f) * Viewport.y;
    float mx = qx - px - Misc.x;
    float my = qy - py - Misc.y;
    if (!Finite(mx) || !Finite(my) || !(abs(mx) <= Ndc.w && abs(my) <= Ndc.w))
        return FSR31R_PX_INVALID;
    motion = float2(mx, my);
    return FSR31R_PX_VALID;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)Viewport.x || id.y >= (uint)Viewport.y)
        return;
    float2 motion;
    uint status = Reproject(id.xy, motion);
    Motion[id.xy] = status == FSR31R_PX_VALID ? motion : float2(0,0);
    ReducedDepth[id.xy] = nearest(id.xy);
}
