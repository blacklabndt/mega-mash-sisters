// The source of expand_cs.h (entry point "expand"). The command, with the options of the other shaders here:
//   fxc /nologo /O3 /T cs_5_0 /E expand /Fh expand_cs.h /Vn overlay_code scale.hlsl
// "shrink" is the first form of the shader in b_shrink.hlsl, which took its place.
Texture2D<float4> scene : register(t0);
Texture2D<float4> hud : register(t1);
Texture2D<float4> middle : register(t2);
RWTexture2D<float4> dst : register(u0);
SamplerState smoothClamp : register(s0);
[numthreads(16,16,1)]
void shrink(uint3 p:SV_DispatchThreadID){
 uint w,h;dst.GetDimensions(w,h);
 if(p.x>=w||p.y>=h)return;
 dst[p.xy]=scene.SampleLevel(smoothClamp,(float2(p.xy)+.5)/float2(w,h),0);
}
[numthreads(16,16,1)]
void expand(uint3 p:SV_DispatchThreadID){
 uint w,h;dst.GetDimensions(w,h);
 if(p.x>=w||p.y>=h)return;
 float4 a=scene[p.xy],b=hud[p.xy];
 float4 gen=middle.SampleLevel(smoothClamp,(float2(p.xy)+.5)/float2(w,h),0);
 dst[p.xy]=any(a.rgb!=b.rgb)?b:gen;
}
