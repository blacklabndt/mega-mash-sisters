// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
// A generated picture drawn below 3840x2160, scaled to it as the game's own are at the present: the same FSR 1 (EASU, then
// RCAS) as gpu_d3d11.c's FSR_HLSL, or the same plain stretch, as compute shaders. A change there belongs here too.
//   fxc /nologo /O3 /T cs_5_0 /E easu_cs  /Fh easu_cs.h  /Vn easu_code  fsr1_cs.hlsl
//   fxc /nologo /O3 /T cs_5_0 /E rcas_cs  /Fh rcas_cs.h  /Vn rcas_code  fsr1_cs.hlsl
//   fxc /nologo /O3 /T cs_5_0 /E plain_cs /Fh plain_cs.h /Vn plain_code fsr1_cs.hlsl
// FSR 1: AMD FidelityFX Super Resolution 1.0 (ffx_fsr1.h, MIT license).
Texture2D<float4> fsr_in : register(t0);
RWTexture2D<unorm float4> dst : register(u0);
SamplerState smoothClamp : register(s0);
cbuffer F : register(b0) { float4 easu0; int4 easu_max; float4 rcas0; int4 rcas_max; };
float3 fsr_load(int2 p, int2 last) { return fsr_in.Load(int3(clamp(p, int2(0, 0), last), 0)).rgb; }
float rcp_lo(float a) { return asfloat(0x7ef07ebbu - asuint(a)); }
float rsq_lo(float a) { return asfloat(0x5f347d74u - (asuint(a) >> 1)); }
float rcp_med(float a) { float b = asfloat(0x7ef19fffu - asuint(a)); return b * (-b * a + 2.0); }
float luma2(float3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }
void easu_set(inout float2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE) {
  float lenX = rcp_lo(max(abs(lD - lC), abs(lC - lB))); float dirX = lD - lB;
  dir.x += dirX * w; lenX = saturate(abs(dirX) * lenX); len += lenX * lenX * w;
  float lenY = rcp_lo(max(abs(lE - lC), abs(lC - lA))); float dirY = lE - lA;
  dir.y += dirY * w; lenY = saturate(abs(dirY) * lenY); len += lenY * lenY * w; }
void easu_tap(inout float3 aC, inout float aW, float2 off, float2 dir, float2 len, float lob, float clp, float3 c) {
  float2 v = float2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len;
  float d2 = min(v.x * v.x + v.y * v.y, clp);
  float wB = 2.0 / 5.0 * d2 - 1.0, wA = lob * d2 - 1.0;
  wB *= wB; wA *= wA; wB = 25.0 / 16.0 * wB - (25.0 / 16.0 - 1.0);
  float w = wB * wA; aC += c * w; aW += w; }
[numthreads(16,16,1)]
void easu_cs(uint3 id : SV_DispatchThreadID) {
  uint out_w, out_h; dst.GetDimensions(out_w, out_h);
  if (id.x >= out_w || id.y >= out_h) return;
  float2 pp = float2(id.xy) * easu0.xy + easu0.zw, fp = floor(pp); pp -= fp;
  int2 f = int2(fp), m = easu_max.xy;
  float3 b = fsr_load(f + int2(0, -1), m), c = fsr_load(f + int2(1, -1), m);
  float3 e = fsr_load(f + int2(-1, 0), m), F = fsr_load(f, m), g = fsr_load(f + int2(1, 0), m), h = fsr_load(f + int2(2, 0), m);
  float3 I = fsr_load(f + int2(-1, 1), m), j = fsr_load(f + int2(0, 1), m), k = fsr_load(f + int2(1, 1), m), l = fsr_load(f + int2(2, 1), m);
  float3 n = fsr_load(f + int2(0, 2), m), o = fsr_load(f + int2(1, 2), m);
  float bL = luma2(b), cL = luma2(c), eL = luma2(e), fL = luma2(F), gL = luma2(g), hL = luma2(h);
  float iL = luma2(I), jL = luma2(j), kL = luma2(k), lL = luma2(l), nL = luma2(n), oL = luma2(o);
  float2 dir = 0; float len = 0;
  easu_set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
  easu_set(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
  easu_set(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
  easu_set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);
  float dirR = dir.x * dir.x + dir.y * dir.y; bool zro = dirR < 1.0 / 32768.0;
  dirR = zro ? 1.0 : rsq_lo(dirR); dir.x = zro ? 1.0 : dir.x; dir *= dirR;
  len = len * 0.5; len *= len;
  float stretch = (dir.x * dir.x + dir.y * dir.y) * rcp_lo(max(abs(dir.x), abs(dir.y)));
  float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
  float lob = 0.5 + (1.0 / 4.0 - 0.04 - 0.5) * len, clp = rcp_lo(lob);
  float3 aC = 0; float aW = 0;
  easu_tap(aC, aW, float2(0, -1) - pp, dir, len2, lob, clp, b);
  easu_tap(aC, aW, float2(1, -1) - pp, dir, len2, lob, clp, c);
  easu_tap(aC, aW, float2(-1, 1) - pp, dir, len2, lob, clp, I);
  easu_tap(aC, aW, float2(0, 1) - pp, dir, len2, lob, clp, j);
  easu_tap(aC, aW, float2(0, 0) - pp, dir, len2, lob, clp, F);
  easu_tap(aC, aW, float2(-1, 0) - pp, dir, len2, lob, clp, e);
  easu_tap(aC, aW, float2(1, 1) - pp, dir, len2, lob, clp, k);
  easu_tap(aC, aW, float2(2, 1) - pp, dir, len2, lob, clp, l);
  easu_tap(aC, aW, float2(2, 0) - pp, dir, len2, lob, clp, h);
  easu_tap(aC, aW, float2(1, 0) - pp, dir, len2, lob, clp, g);
  easu_tap(aC, aW, float2(1, 2) - pp, dir, len2, lob, clp, o);
  easu_tap(aC, aW, float2(0, 2) - pp, dir, len2, lob, clp, n);
  float3 mn = min(min(F, g), min(j, k)), mx = max(max(F, g), max(j, k));
  dst[id.xy] = float4(min(mx, max(mn, aC / aW)), 1); }
[numthreads(16,16,1)]
void rcas_cs(uint3 id : SV_DispatchThreadID) {
  int2 p = int2(id.xy) - rcas_max.zw, m = rcas_max.xy;
  if (any(p > m)) return;
  float3 b = fsr_load(p + int2(0, -1), m), d = fsr_load(p + int2(-1, 0), m), e = fsr_load(p, m);
  float3 f = fsr_load(p + int2(1, 0), m), h = fsr_load(p + int2(0, 1), m);
  float3 mn4 = min(min(b, d), min(f, h)), mx4 = max(max(b, d), max(f, h));
  float3 hitMin = min(mn4, e) / max(4.0 * mx4, 1.0 / 65536.0);
  float3 hitMax = (1.0 - max(mx4, e)) / min(4.0 * mn4 - 4.0, -1.0 / 65536.0);
  float3 lobe3 = max(-hitMin, hitMax);
  float lobe = max(-(0.25 - 1.0 / 16.0), min(max(lobe3.r, max(lobe3.g, lobe3.b)), 0.0)) * rcas0.x;
  float rcpL = rcp_med(4.0 * lobe + 1.0);
  dst[id.xy] = float4((lobe * b + lobe * d + lobe * h + lobe * f + e) * rcpL, 1); }
[numthreads(16,16,1)]
void plain_cs(uint3 id : SV_DispatchThreadID) {
  uint out_w, out_h; dst.GetDimensions(out_w, out_h);
  if (id.x >= out_w || id.y >= out_h) return;
  dst[id.xy] = float4(fsr_in.SampleLevel(smoothClamp, (float2(id.xy) + 0.5) / float2(out_w, out_h), 0).rgb, 1); }
