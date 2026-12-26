#define C_DEFAULT_WAVE 0
#define C_FULL_PRECISION 0
#include "classic-bridge.inc"
#include "aa.h"
// Dedicated command buffer and history. All ten textures are owned by
// the renderer for its entire lifetime. Never reuse an in-flight allocator.
static NativeAA taa;
static FfxCreatePipelineFunc original_create;
static FfxErrorCode c_create(FfxInterface* api,FfxEffect effect,FfxPass pass,uint32_t flags,
 const FfxPipelineDescription* desc,FfxUInt32 context,FfxPipelineState* out){
 const unsigned requested=flags;
 // Only remove flags for optional comparison builds. Never force unsupported features.
 if(C_DEFAULT_WAVE)flags&=~(1u<<6);
 if(C_FULL_PRECISION)flags&=~(1u<<7);
 auto rc=original_create(api,effect,pass,flags,desc,context,out);
 fprintf(stderr,"[aa-pipeline] pass=%u requested=%u fp16=%u wave64_request=%u rc=%d\n",
 (unsigned)pass,requested,(flags>>7)&1,(flags>>6)&1,(int)rc);
 return rc;
}
// Render-thread recording only. Worker callbacks hold permanent slot pointers.
static_assert(FFX_MAX_QUEUED_FRAMES>=3,"Insufficient descriptor lifetime");
static Fsr31Bridge aaSlots[3]{};
static unsigned aaNext;
static bool broken;
extern "C" int aa_prepare(Fsr31Bridge *fg, int enabled, float *x, float *y){
 auto& ab=aaSlots[aaNext];
 *x=*y=0;
 if(!enabled||!fg||broken){taa.toggle(false);return 0;}
 if(!taa.ready){
  broken=true;
  for(auto& ab:aaSlots){
  ab.vk=fg->vk;ab.vkctx=fg->vkctx;ab.interop=fg->interop;ab.phys=fg->phys;ab.device=fg->device;ab.queue=fg->queue;ab.family=fg->family;
  VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pc.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;pc.queueFamilyIndex=ab.family;
  if(ab.vk.CreateCommandPool(ab.device,&pc,nullptr,&ab.pool))return -1;
  VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ca.commandPool=ab.pool;ca.commandBufferCount=1;
  if(ab.vk.AllocateCommandBuffers(ab.device,&ca,&ab.cmd))return -1;
  VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if(ab.vk.CreateFence(ab.device,&fc,nullptr,&ab.fence))return -1;
  if(fg->pc.pool){   // FG53T: its own two timestamps for each command buffer
   ab.pc.reset=fg->pc.reset;ab.pc.stamp=fg->pc.stamp;ab.pc.read=fg->pc.read;ab.pc.period=fg->pc.period;
   auto make=(PFN_vkCreateQueryPool)resolveDevice(ab.device,"vkCreateQueryPool");
   VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
   q.queryType=VK_QUERY_TYPE_TIMESTAMP;q.queryCount=6;
   if(!make||make(ab.device,&q,nullptr,&ab.pc.pool)!=VK_SUCCESS)ab.pc.pool=VK_NULL_HANDLE;
  }
  }
  auto bytes=ffxGetScratchMemorySizeVK(ab.phys,2);
  if(!bytes||bytes>128*1024*1024||!(ab.scratch=std::calloc(1,bytes)))return -1;
  if(ffxGetInterfaceVK(&ab.api,ffxGetDeviceVK(&ab.vkctx),ab.scratch,bytes,2)!=FFX_OK||!ab.api.fpCreatePipeline)return -1;
  FfxDeviceCapabilities caps{};
  if(ab.api.fpGetDeviceCapabilities&&ab.api.fpGetDeviceCapabilities(&ab.api,&caps)==FFX_OK)
    fprintf(stderr,"[aa-caps] fp16=%d min=%u max=%u\n",(int)caps.fp16Supported,caps.waveLaneCountMin,caps.waveLaneCountMax);
  original_create=ab.api.fpCreatePipeline;ab.api.fpCreatePipeline=c_create;
  if(!taa.init(ab.api))return -1;
  broken=false;
 }
 int ok=waitGpu(&ab,0);
 if(!ok && enabled==3){
   static unsigned attempts,recovered,over;
   static uint64_t totalUs,maxUs;
   const auto start=qp_clock();
   do {
     qp_yield();
     if(qp_clock()-start>=500000)break;
     ok=waitGpu(&ab,0);
   } while(!ok);
   uint64_t us=(qp_clock()-start)/1000;
   totalUs+=us;if(us>maxUs)maxUs=us;if(us>500)++over;
   if(ok==1)++recovered;
   if(++attempts%100==0)fprintf(stderr,"[i-aa] attempts=%u recovered=%u over=%u mean_us=%llu max_us=%llu\n",attempts,recovered,over,(unsigned long long)(totalUs/attempts),(unsigned long long)maxUs);
 }
 if(ok!=1){if(ok<0||enabled>=2)taa.toggle(false);return ok;}
 if(ab.vk.ResetCommandBuffer(ab.cmd,0)!=VK_SUCCESS)return -1;
 taa.toggle(true);FfxFloatCoords2D j{};
 if(!taa.jitter(j))return -1;
 *x=j.x;*y=j.y;return 1;
}
static unsigned menu56_us;   // MENU56: the AA resolve's GPU time (FG53T's timestamps), smoothed
extern "C" unsigned menu56_aa_cost(void){return __atomic_load_n(&menu56_us,__ATOMIC_RELAXED);}
extern "C" int aa_resolve(ID3D11Texture2D** t,float x,float y,float nearz,float farz,float fov,int cut){
 auto& ab=aaSlots[aaNext];
 if(!taa.enabled||broken||ab.inFlight)return -1;
 Frame a{&ab},b{&ab};
 const FfxSurfaceFormat fm[]={FFX_SURFACE_FORMAT_R8G8B8A8_UNORM,FFX_SURFACE_FORMAT_R32_FLOAT,FFX_SURFACE_FORMAT_R16G16_FLOAT,FFX_SURFACE_FORMAT_R8G8B8A8_UNORM,FFX_SURFACE_FORMAT_R32_FLOAT,FFX_SURFACE_FORMAT_R16G16_FLOAT,FFX_SURFACE_FORMAT_R32_UINT,FFX_SURFACE_FORMAT_R8_UNORM};
 const VkFormat expected[]={VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R32_SFLOAT,VK_FORMAT_R16G16_SFLOAT,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R32_SFLOAT,VK_FORMAT_R16G16_SFLOAT,VK_FORMAT_R32_UINT,VK_FORMAT_R8_UNORM};
 auto at=[&](int k)->Surface&{return k<5?a.s[k]:b.s[k-5];};
 for(int k=0;k<8;k++){
  auto& s=at(k);
  if(!acquire(&ab,t[k],s)||s.info.format!=expected[k]||s.info.extent.width!=3840||s.info.extent.height!=2160||s.layout==VK_IMAGE_LAYOUT_UNDEFINED)return -2;
  for(int i=0;i<k;i++)if(at(i).image==s.image)return -3;
  if(!mappedState(s.layout,&s.state)){
   ab.interop->TransitionSurfaceLayout(s.surf,&kLevel0,s.layout,VK_IMAGE_LAYOUT_GENERAL);
   s.transitioned=true;s.state=FFX_RESOURCE_STATE_UNORDERED_ACCESS;
  }
 }
 auto begin=qp_clock();
 ab.interop->FlushRenderingCommands();
 auto flushed=qp_clock();
 FfxResource r[8]{};
 for(int k=0;k<8;k++){
  auto& s=at(k);auto im=s.image;auto layout=s.layout;
  if(!query(&ab,s)||s.image!=im||(!s.transitioned&&s.layout!=layout)){s.layout=layout;return -4;}
  s.layout=layout;
  r[k]=ffxImage(s,fm[k],k>=3&&k<=6?FFX_RESOURCE_USAGE_UAV:FFX_RESOURCE_USAGE_READ_ONLY,L"Native AA");
 }
 broken=true;
 VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 if(ab.vk.BeginCommandBuffer(ab.cmd,&bi))return -5;
 static unsigned timed53;   // FG53T
 if(ab.pc.pool&&ab.pc.used[0]){   // MENU56: this buffer's last pair; its fence has signalled
  uint64_t t56[2]{};
  if(ab.pc.read(ab.device,ab.pc.pool,0,2,sizeof t56,t56,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS&&t56[1]>t56[0]){
   unsigned us=unsigned(double(t56[1]-t56[0])*ab.pc.period/1000.),was=menu56_us;
   if(us&&us<100000)__atomic_store_n(&menu56_us,was?(was*7+us)/8:us,__ATOMIC_RELAXED);
  }
 }
 ab.pc.start(ab.device,ab.cmd,0);ab.pc.serial[0]=++timed53;
 FfxFsr3UpscalerDispatchDescription d{};
 d.commandList=ffxGetCommandListVK(ab.cmd);d.color=r[0];d.depth=r[1];d.motionVectors=r[2];d.output=r[3];d.dilatedDepth=r[4];d.dilatedMotionVectors=r[5];d.reconstructedPrevNearestDepth=r[6];d.reactive=r[7];
 d.jitterOffset={x,y};d.cameraNear=nearz;d.cameraFar=farz;d.cameraFovAngleVertical=fov;d.frameTimeDelta=16.667f;d.viewSpaceToMetersFactor=1;d.reset=cut;
 auto startRecord=qp_clock();
 d_barrier(&ab,true);
 if(taa.record(d)!=FFX_OK)return -6;
 d_barrier(&ab,false);
 auto recorded=qp_clock();
 ab.aa37=1;
 ab.pc.end(ab.cmd,0);   // FG53T
 if(ab.vk.EndCommandBuffer(ab.cmd)||submit(&ab,1u))return -7;
 aaNext=(aaNext+1u)%3u;
 static unsigned sample;
 auto end=qp_clock();
 if(++sample%61==0||end-begin>2000000)
  fprintf(stderr,"[aa-time] n=%u flush_us=%llu views_us=%llu record_us=%llu submit_us=%llu\n",
  sample,(flushed-begin)/1000,(startRecord-flushed)/1000,(recorded-startRecord)/1000,(end-recorded)/1000);
 broken=false;return 1;
}
