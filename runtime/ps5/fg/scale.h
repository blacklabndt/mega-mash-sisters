#define FG_W 1920
#define FG_H 1080
static ID3D11ComputeShader *overlay_cs;
static ID3D11SamplerState *classic_sampler;
static ID3D11ShaderResourceView *cin_views[4],*cin_scene,*cin_color;
static ID3D11Texture2D *cin_tex[4];
static ID3D11UnorderedAccessView *hud_out[3];
static int classic_views(void){
 for(int i=0;i<4;i++){
  if(!cin_tex[i]){
   if(FAILED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)lm.scene,NULL,&cin_views[i])))return 0;
   cin_tex[i]=lm.scene;
  }
  if(cin_tex[i]==lm.scene){cin_scene=cin_views[i];return 1;}
 }
 return 0;
}
#include "shaders/b_shrink.h"
#include "shaders/expand_cs.h"
static ID3D11Texture2D *small_in[2],*small_out[3];
static ID3D11ShaderResourceView *small_srv[3];
static ID3D11UnorderedAccessView *small_uav[2];
static ID3D11ComputeShader *shrink_cs;
static unsigned scale_down,scale_up;
/* Below 3840x2160 (lm_w x lm_h) the generated picture is put together at the size the game draws at, HUD and all, like the
 * game's own pictures, and then scaled to the output (scale_out) as d3d11_present does theirs: the two must look the same. */
#include "shaders/easu_cs.h"
#include "shaders/rcas_cs.h"
#include "shaders/plain_cs.h"
static ID3D11Texture2D *made_tex,*easu_tex;                 /* the picture at the game's size; between the two FSR passes */
static ID3D11UnorderedAccessView *made_uav,*easu_uav;
static ID3D11ShaderResourceView *made_srv,*easu_srv;
static ID3D11ComputeShader *easu_cs,*rcas_cs,*plain_cs;
static ID3D11Buffer *scale_cb;
static unsigned scale_outs;
static int lm_small(void){return lm_w!=3840||lm_h!=2160;}
static int scale_out_init(void){
 if(!lm_small())return 1;
 D3D11_TEXTURE2D_DESC d={lm_w,lm_h,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,0,0};
 D3D11_BUFFER_DESC bd={64,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
 if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&made_tex)))return 0;
 d.Width=3840;d.Height=2160;
 return SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&easu_tex))&&
  SUCCEEDED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)made_tex,NULL,&made_uav))&&
  SUCCEEDED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)easu_tex,NULL,&easu_uav))&&
  SUCCEEDED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)made_tex,NULL,&made_srv))&&
  SUCCEEDED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)easu_tex,NULL,&easu_srv))&&
  SUCCEEDED(ID3D11Device_CreateBuffer(dev,&bd,NULL,&scale_cb))&&
  SUCCEEDED(ID3D11Device_CreateComputeShader(dev,easu_code,sizeof easu_code,NULL,&easu_cs))&&
  SUCCEEDED(ID3D11Device_CreateComputeShader(dev,rcas_code,sizeof rcas_code,NULL,&rcas_cs))&&
  SUCCEEDED(ID3D11Device_CreateComputeShader(dev,plain_code,sizeof plain_code,NULL,&plain_cs));
}
/* made_tex into slot's output. The outputs are set before the inputs: a texture must not be bound as both. */
static int scale_out(unsigned slot){
 if(!lm_small())return 1;
 if(slot>=3||!plain_cs)return 0;
 ID3D11ComputeShader *old=NULL;ID3D11SamplerState *sampler=NULL;ID3D11ShaderResourceView *srv=NULL;ID3D11UnorderedAccessView *uav=NULL;ID3D11Buffer *cb=NULL;
 ID3D11ShaderResourceView *none=NULL;
 int fsr=fsr_selected()&&fsr_cb;
 ID3D11DeviceContext_CSGetShader(ctx,&old,NULL,NULL);
 ID3D11DeviceContext_CSGetSamplers(ctx,0,1,&sampler);
 ID3D11DeviceContext_CSGetShaderResources(ctx,0,1,&srv);
 ID3D11DeviceContext_CSGetUnorderedAccessViews(ctx,0,1,&uav);
 ID3D11DeviceContext_CSGetConstantBuffers(ctx,0,1,&cb);
 ID3D11DeviceContext_CSSetShaderResources(ctx,0,1,&none);
 if(fsr){
  float sx=(float)lm_w/3840,sy=(float)lm_h/2160;
  struct{float easu0[4];int easu_max[4];float rcas0[4];int rcas_max[4];}k={
   {sx,sy,0.5f*sx-0.5f,0.5f*sy-0.5f},{(int)lm_w-1,(int)lm_h-1,0,0},{exp2f(-display_fsr_sharpness()),0,0,0},{3839,2159,0,0}};
  ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource*)scale_cb,0,NULL,&k,0,0);
  ID3D11DeviceContext_CSSetConstantBuffers(ctx,0,1,&scale_cb);
  ID3D11DeviceContext_CSSetShader(ctx,easu_cs,NULL,0);
  ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,1,&easu_uav,NULL);
  ID3D11DeviceContext_CSSetShaderResources(ctx,0,1,&made_srv);
  ID3D11DeviceContext_Dispatch(ctx,240,135,1);
 }else ID3D11DeviceContext_CSSetSamplers(ctx,0,1,&classic_sampler);
 ID3D11DeviceContext_CSSetShader(ctx,fsr?rcas_cs:plain_cs,NULL,0);
 ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,1,&hud_out[slot],NULL);
 ID3D11DeviceContext_CSSetShaderResources(ctx,0,1,fsr?&easu_srv:&made_srv);
 ID3D11DeviceContext_Dispatch(ctx,240,135,1);
 ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,1,&uav,NULL);
 ID3D11DeviceContext_CSSetShaderResources(ctx,0,1,&srv);
 ID3D11DeviceContext_CSSetConstantBuffers(ctx,0,1,&cb);
 ID3D11DeviceContext_CSSetSamplers(ctx,0,1,&sampler);
 ID3D11DeviceContext_CSSetShader(ctx,old,NULL,0);
 if(old)ID3D11ComputeShader_Release(old);
 if(sampler)ID3D11SamplerState_Release(sampler);
 if(srv)ID3D11ShaderResourceView_Release(srv);
 if(uav)ID3D11UnorderedAccessView_Release(uav);
 if(cb)ID3D11Buffer_Release(cb);
 scale_outs++;
 return 1;
}
static int scale_init(void){
 D3D11_SAMPLER_DESC sd={0};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
 sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxAnisotropy=1;sd.ComparisonFunc=D3D11_COMPARISON_NEVER;sd.MaxLOD=1;
 if(FAILED(ID3D11Device_CreateSamplerState(dev,&sd,&classic_sampler)))return 0;
 if(FAILED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)lm.color,NULL,&cin_color)))return 0;
 for(int i=0;i<3;i++)if(FAILED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)slots_fg[i].tex,NULL,&hud_out[i])))return 0;
 if(FAILED(ID3D11Device_CreateComputeShader(dev,overlay_code,sizeof overlay_code,NULL,&overlay_cs)))return 0;
 D3D11_TEXTURE2D_DESC d={FG_W,FG_H,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,0,0};
 if(FAILED(ID3D11Device_CreateComputeShader(dev,shrink_code,sizeof shrink_code,NULL,&shrink_cs)))return 0;
 for(int i=0;i<2;i++){
  if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&small_in[i]))||
     FAILED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)small_in[i],NULL,&small_uav[i])))return 0;
 }
 for(int i=0;i<3;i++){
  if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&small_out[i]))||
     FAILED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)small_out[i],NULL,&small_srv[i])))return 0;
 }
 ID3D11Texture2D *views[]={lm.scene,small_in[0],small_out[0],slots_fg[0].tex};
 for(unsigned j=0;j<4;j++){
  ID3D11Texture2D_GetDesc(views[j],&d);
  fprintf(stderr,"[scale] surface=%u size=%ux%u\n",j,d.Width,d.Height);
  if(d.Width!=((j==1||j==2)?FG_W:j?3840:lm_w)||d.Height!=((j==1||j==2)?FG_H:j?2160:lm_h))return 0;
 }
 if(!scale_out_init()){fprintf(stderr,"[scale] no scaling to 3840x2160: frame generation off\n");return 0;}
 return 1;
}
static int scale_pass(unsigned bank,unsigned slot,int expand,ID3D11ShaderResourceView *hud23){
 if(!classic_sampler||bank>=2||slot>=3)return 0;
 ID3D11ComputeShader *old=NULL;
 ID3D11ShaderResourceView *srv[3]={0},*inputs[3]={cin_scene,hud23?hud23:cin_color,expand?small_srv[slot]:NULL};
 ID3D11UnorderedAccessView *uav[2]={0},*out[2]={expand?(lm_small()?made_uav:hud_out[slot]):small_uav[0],expand?NULL:small_uav[1]};
 unsigned outputs=expand?1:2;
 ID3D11SamplerState *sampler=NULL;
 ID3D11DeviceContext_CSGetShader(ctx,&old,NULL,NULL);
 ID3D11DeviceContext_CSGetSamplers(ctx,0,1,&sampler);
 ID3D11DeviceContext_CSGetShaderResources(ctx,0,3,srv);
 ID3D11DeviceContext_CSGetUnorderedAccessViews(ctx,0,outputs,uav);
 ID3D11DeviceContext_CSSetShader(ctx,expand?overlay_cs:shrink_cs,NULL,0);
 ID3D11DeviceContext_CSSetSamplers(ctx,0,1,&classic_sampler);
 ID3D11DeviceContext_CSSetShaderResources(ctx,0,3,inputs);
 ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,outputs,out,NULL);
 ID3D11DeviceContext_Dispatch(ctx,((expand?lm_w:FG_W)+15)/16,((expand?lm_h:FG_H)+15)/16,1);
 ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,outputs,uav,NULL);
 ID3D11DeviceContext_CSSetShaderResources(ctx,0,3,srv);
 ID3D11DeviceContext_CSSetSamplers(ctx,0,1,&sampler);
 ID3D11DeviceContext_CSSetShader(ctx,old,NULL,0);
 if(old)ID3D11ComputeShader_Release(old);
 if(sampler)ID3D11SamplerState_Release(sampler);
 for(unsigned i=0;i<outputs;i++)if(uav[i])ID3D11UnorderedAccessView_Release(uav[i]);
 for(int i=0;i<3;i++)if(srv[i])ID3D11ShaderResourceView_Release(srv[i]);
 if(expand)scale_up++;else scale_down++;
 return 1;
}
