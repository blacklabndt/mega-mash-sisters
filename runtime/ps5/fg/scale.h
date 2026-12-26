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
  if(d.Width!=((j==1||j==2)?FG_W:3840)||d.Height!=((j==1||j==2)?FG_H:2160))return 0;
 }
 return 1;
}
static int scale_pass(unsigned bank,unsigned slot,int expand,ID3D11ShaderResourceView *hud23){
 if(!classic_sampler||bank>=2||slot>=3)return 0;
 ID3D11ComputeShader *old=NULL;
 ID3D11ShaderResourceView *srv[3]={0},*inputs[3]={cin_scene,hud23?hud23:cin_color,expand?small_srv[slot]:NULL};
 ID3D11UnorderedAccessView *uav[2]={0},*out[2]={expand?hud_out[slot]:small_uav[0],expand?NULL:small_uav[1]};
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
 ID3D11DeviceContext_Dispatch(ctx,expand?240:(FG_W+15)/16,expand?135:(FG_H+15)/16,1);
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
