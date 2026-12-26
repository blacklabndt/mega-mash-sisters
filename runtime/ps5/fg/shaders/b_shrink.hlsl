Texture2D<float4> scene : register(t0);
Texture2D<float4> hud : register(t1);
Texture2D<float4> middle : register(t2);
RWTexture2D<float4> dst : register(u0);
RWTexture2D<float4> reducedHud : register(u1);
SamplerState smoothClamp : register(s0);
[numthreads(16,16,1)]
void shrink(uint3 p:SV_DispatchThreadID){
 uint w,h;dst.GetDimensions(w,h);
 if(p.x>=w||p.y>=h)return;
 float2 uv=(float2(p.xy)+.5)/float2(w,h);
 dst[p.xy]=scene.SampleLevel(smoothClamp,uv,0);
 reducedHud[p.xy]=hud.SampleLevel(smoothClamp,uv,0);
}
