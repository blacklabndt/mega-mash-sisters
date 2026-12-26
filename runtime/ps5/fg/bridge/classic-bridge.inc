extern "C" unsigned long long qp_clock();
extern "C" void qp_yield();
extern "C" void qp_record(unsigned,unsigned,unsigned long long,unsigned long long,unsigned long long,unsigned long long);
extern "C" void draw_stage(const char*);
#ifndef FFX_CPU
#define FFX_CPU
#endif
#include <d3d11.h>
#include <d3d11_4.h>
#include <vulkan/vulkan.h>
#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include "classic-frame.hpp"
#include "../fsr31_bridge.h"
#include <cstdlib>
#include <cstring>
#include <new>

extern "C" bool amdBindDriver(VkInstance, VkDevice, PFN_vkGetInstanceProcAddr);

namespace {

// DXVK IDXGIVkInteropDevice / IDXGIVkInteropSurface: their vtables and GUIDs as in DXVK's dxgi_interfaces.h.
struct InteropSurface;
struct InteropDevice : IUnknown {
  virtual void STDMETHODCALLTYPE GetVulkanHandles(VkInstance*, VkPhysicalDevice*, VkDevice*) = 0;
  virtual void STDMETHODCALLTYPE GetSubmissionQueue(VkQueue*, uint32_t*) = 0;
  virtual void STDMETHODCALLTYPE TransitionSurfaceLayout(InteropSurface*, const VkImageSubresourceRange*, VkImageLayout, VkImageLayout) = 0;
  virtual void STDMETHODCALLTYPE FlushRenderingCommands() = 0;
  virtual void STDMETHODCALLTYPE LockSubmissionQueue() = 0;
  virtual void STDMETHODCALLTYPE ReleaseSubmissionQueue() = 0;
};
struct InteropSurface : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetDevice(InteropDevice**) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetVulkanImageInfo(VkImage*, VkImageLayout*, VkImageCreateInfo*) = 0;
};
const GUID kInteropDevice = {0xe2ef5fa5, 0xdc21, 0x4af7, {0x90, 0xc4, 0xf6, 0x7e, 0xf6, 0xa0, 0x93, 0x23}};
const GUID kInteropSurface = {0x5546cf8c, 0x77e7, 0x4341, {0xb0, 0x5d, 0x8d, 0x4d, 0x50, 0x00, 0xe7, 0x7d}};

enum : uint32_t { kDisplayW = 1920, kDisplayH = 1080, kRenderW = 1920, kRenderH = 1080 };
enum : unsigned { kContexts = 3, kHold = 4, kHistory = 5, kMaxRebuilds = 3 };
const uint64_t kTeardownNs = 5000000000ull;

// FFX resolves device entry points without user data, hence one bridge per process.
PFN_vkGetDeviceProcAddr gDeviceProc;
bool gLive;
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL resolveDevice(VkDevice d, const char* name) {
  auto fn = gDeviceProc(d, name);
  if (!fn && !std::strcmp(name, "vkGetBufferMemoryRequirements2KHR"))
    fn = gDeviceProc(d, "vkGetBufferMemoryRequirements2");
  return fn;
}

struct Vk {
  PFN_vkCreateCommandPool CreateCommandPool;
  PFN_vkDestroyCommandPool DestroyCommandPool;
  PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
  PFN_vkResetCommandBuffer ResetCommandBuffer;
  PFN_vkBeginCommandBuffer BeginCommandBuffer;
  PFN_vkEndCommandBuffer EndCommandBuffer;
  PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
  PFN_vkCreateFence CreateFence;
  PFN_vkDestroyFence DestroyFence;
  PFN_vkWaitForFences WaitForFences;
  PFN_vkResetFences ResetFences;
  PFN_vkQueueSubmit QueueSubmit;
};

// Bridge slots; FC slot order differs and is mapped in dispatch.
enum Slot { kScene, kColor, kMotion, kDepth, kOutput, kSlots };

struct Surface {
  ID3D11Texture2D* tex;
  InteropSurface* surf;
  VkImage image;
  VkImageLayout layout;      // DXVK default layout, restored afterwards
  VkImageCreateInfo info;
  FfxResourceStates state;   // state declared to FFX
  bool transitioned;         // moved to GENERAL through DXVK interop
  int same;                  // earlier slot with the same image, or -1
};

}  // namespace

struct DBand {
 unsigned n=0,mean=0,dev=0,value=5000000,last=0;
 void observe(unsigned ns,unsigned seq){
    if(ns<100000||ns>20000000)return;
    unsigned delta=mean>ns?mean-ns:ns-mean;
    dev=n?(7*dev+delta)/8:0;
    mean=n?(7*mean+ns)/8:ns;
    if(n<64)n++;
    last=seq;
    if(n<4)return;
    // Reserve 1.5 ms for unsampled phases. The separate 0.5 ms guard remains.
    unsigned want=mean+dev+1500000;
    if(want<4000000)want=4000000;
    if(want>5750000)want=5750000;
    if(want>value+75000)value+=100000;
    else if(want+75000<value)value-=100000;
    if(value<4000000)value=4000000;
    if(value>5750000)value=5750000;
 }
};
struct PassClock {
 DBand bands[4]{};
 unsigned mode=0,savedMode=0,validBits=0;
 bool usable=false;
 VkQueryPool pool{};
 PFN_vkCmdResetQueryPool reset{};
 PFN_vkCmdWriteTimestamp stamp{};
 PFN_vkGetQueryPoolResults read{};
 float period{};
 bool used[3]{};
 unsigned n[3]{},serial[3]{};
 void init(VkInstance i,VkPhysicalDevice p,VkDevice d,PFN_vkGetInstanceProcAddr lookup){
  auto props=(PFN_vkGetPhysicalDeviceProperties)lookup(i,"vkGetPhysicalDeviceProperties");
  auto make=(PFN_vkCreateQueryPool)resolveDevice(d,"vkCreateQueryPool");
  reset=(PFN_vkCmdResetQueryPool)resolveDevice(d,"vkCmdResetQueryPool");
  stamp=(PFN_vkCmdWriteTimestamp)resolveDevice(d,"vkCmdWriteTimestamp");
  read=(PFN_vkGetQueryPoolResults)resolveDevice(d,"vkGetQueryPoolResults");
  if(!props||!reset||!stamp||!read||!make)return;
  VkPhysicalDeviceProperties info{};props(p,&info);period=info.limits.timestampPeriod;
  VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  q.queryType=VK_QUERY_TYPE_TIMESTAMP;q.queryCount=6;
  if(period>0 && make(d,&q,nullptr,&pool)!=VK_SUCCESS)pool=VK_NULL_HANDLE;
  fprintf(stderr,"[gt] available=%d period=%f\n",!!pool,period);
 }
 // Read only after the owning command buffer's fence has retired.
 void start(VkDevice d,VkCommandBuffer c,unsigned slot){
  if(!pool)return;
  if(used[slot]){
   uint64_t t[2]{};
   if(read(d,pool,slot*2,2,sizeof t,t,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS&&t[1]>=t[0]){
    if(serial[slot]%31==0)fprintf(stderr,"[gt] slot=%u seq=%u start=%llu end=%llu us=%.2f\n",slot,serial[slot],(unsigned long long)t[0],(unsigned long long)t[1],double(t[1]-t[0])*period/1000.);
   }
  }
  used[slot]=false;reset(c,pool,slot*2,2);
  stamp(c,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,pool,slot*2);
 }
 void end(VkCommandBuffer c,unsigned slot){
  if(pool){stamp(c,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,pool,slot*2+1);used[slot]=true;}
 }
};


struct Fsr31Bridge {
  ID3D11DeviceContext4 *outputContext{};
  ID3D11Fence *outputFence{};
  uint64_t outputValue{};
  PassClock pc;
  InteropDevice* interop;
  VkInstance instance;
  VkPhysicalDevice phys;
  VkDevice device;
  VkQueue queue;
  uint32_t family;
  VkDeviceContext vkctx;
  Vk vk;
  VkCommandPool pool;
  VkCommandBuffer cmd;
  VkFence fence;
  bool inFlight;
  struct Split {
    VkQueue queue{};uint32_t family{};
    VkSemaphore input{},done{};PFN_vkDestroySemaphore destroy{};
    bool open=false;
  } split;
  int pendingSubmit=0;
  unsigned submittedCount=0;
  uint64_t queuedNs=0, queueWait=0, submitDelay=0;
  unsigned origin37=0,serial37=0,aa37=0;
  uint64_t frameTimeoutNs;
  ID3D11Texture2D* held[kHold][kSlots];
  unsigned holdNext;
  // AMD state, rebuilt as a unit.
  void* scratch;
  FfxInterface api;
  uint32_t shared;
  bool sharedLive, ofLive, fiLive;
  FfxOpticalflowContext of;
  FfxFrameInterpolationContext fi;
  FfxResourceInternal ids[kHistory];
  unsigned idCount;
  AmdHistory history;
  bool amdReady, rebuild, leaked, disabled;
  unsigned failures;
  const char* error;
};

namespace {

bool fail(Fsr31Bridge* b, const char* why) {
  b->error = why;
  return false;
}

void native(Fsr31Bridge* b, FgState* control, const char* reason) {
  fc_history_reset(&b->history.coherence);
  b->history.primed = false;
  if (control) {
    control->active = 0;
    control->stable = 0;
    control->reason = reason;
  }
}

void d_barrier(Fsr31Bridge* b,bool entry) {
  // The FSR side only uses dispatch, indirect argument fetch, copies and clears.
  const VkPipelineStageFlags work=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
    VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
  const VkPipelineStageFlags all=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  m.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b->vk.CmdPipelineBarrier(b->cmd,entry?all:work,entry?work:all,
                           0, 1, &m, 0, nullptr, 0, nullptr);
}

// The interpolation's and the AA's jobs since the last report: from the hand-over until the queue's thread sent them to the
// GPU. That thread also sends the presents, and waits in them for a free image. All under the renderer's lock.
struct Submits { unsigned jobs,over1,over4; uint64_t sum,max; } submits;

// 1 idle, 0 timeout, -1 device error.
int waitGpu(Fsr31Bridge* b, uint64_t ns) {
  if (!b->inFlight) return 1;
  const auto queuedStart=qp_clock();
  int pending=__atomic_load_n(&b->pendingSubmit,__ATOMIC_ACQUIRE);
  while(pending==1||pending==3){
    if(!ns||qp_clock()-queuedStart>=ns)return 0;
    qp_yield();
    pending=__atomic_load_n(&b->pendingSubmit,__ATOMIC_ACQUIRE);
  }
  if(pending<0)return -1;
  if(pending==2){
    __atomic_store_n(&b->pendingSubmit,0,__ATOMIC_RELEASE);
    submits.jobs++;submits.sum+=b->submitDelay;
    submits.over1+=b->submitDelay>1000000;submits.over4+=b->submitDelay>4000000;
    if(b->submitDelay>submits.max)submits.max=b->submitDelay;
    if(!(++b->submittedCount%300))
      fprintf(stderr,"[series-queue] n=%u delay_us=%llu wait_us=%llu\n",b->submittedCount,(unsigned long long)b->submitDelay/1000,(unsigned long long)b->queueWait/1000);
  }
  VkResult rc = b->vk.WaitForFences(b->device, 1, &b->fence, VK_TRUE, ns);
  if (rc == VK_TIMEOUT) return 0;
  if (rc != VK_SUCCESS) return -1;
  if (b->vk.ResetFences(b->device, 1, &b->fence) != VK_SUCCESS) return -1;
  b->inFlight = false;
  return 1;
}

void releaseHeld(Fsr31Bridge* b, unsigned ring) {
  for (auto& t : b->held[ring])
    if (t) { t->Release(); t = nullptr; }
}

extern "C" int series_enqueue(void*,void (*)(void*),void*);
// One interpolation job at a time. The graphics-side acquire fence retires
// both semaphore submissions, the compute command, and both semaphore waits.
extern "C" int aa_queue_enabled();
static VkQueue split_lookup(VkDevice device,uint32_t* family){
  if(!aa_queue_enabled())return VK_NULL_HANDLE;
  auto get=(PFN_vkGetDeviceQueue)resolveDevice(device,"vkGetDeviceQueue");
  VkQueue queue=VK_NULL_HANDLE;
  *family=1;
  if(get)get(device,1,1,&queue);
  return queue;
}
static void splitDispose(Fsr31Bridge* b) {
  auto& x=b->split;
  if(x.destroy) for(auto sem:{x.input,x.done})if(sem)x.destroy(b->device,sem,nullptr);
  x={};
}
static bool splitInit(Fsr31Bridge* b) {
  auto& x=b->split;
  x.queue=split_lookup(b->device,&x.family);
  if(!x.queue || x.queue==b->queue || x.family==b->family)return false;
  auto make=(PFN_vkCreateSemaphore)resolveDevice(b->device,"vkCreateSemaphore");
  x.destroy=(PFN_vkDestroySemaphore)resolveDevice(b->device,"vkDestroySemaphore");
  if(!make||!x.destroy)return false;
  VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  if(make(b->device,&si,nullptr,&x.input)!=VK_SUCCESS||
     make(b->device,&si,nullptr,&x.done)!=VK_SUCCESS)return false;
  return true;
}
// The linked DXVK's changed allocator (dxvk_image.cpp) creates these exact UAVs in
// concurrent mode despite the interop query reporting exclusive sharing.
static bool splitShared(const Surface& s){
  return (s.info.usage&VK_IMAGE_USAGE_STORAGE_BIT) && s.layout==VK_IMAGE_LAYOUT_GENERAL &&
    s.info.extent.width==1920 && s.info.extent.height==1080 &&
    (s.info.format==VK_FORMAT_R8G8B8A8_UNORM || s.info.format==VK_FORMAT_R32_SFLOAT ||
     s.info.format==VK_FORMAT_R16G16_SFLOAT);
}
static VkResult splitSubmit(Fsr31Bridge* b,VkQueue q,VkCommandBuffer* cmd,VkSemaphore wait,VkSemaphore signal,VkFence fence){
  VkPipelineStageFlags stages=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=cmd?1:0;info.pCommandBuffers=cmd;
  if(wait){info.waitSemaphoreCount=1;info.pWaitSemaphores=&wait;info.pWaitDstStageMask=&stages;}
  if(signal){info.signalSemaphoreCount=1;info.pSignalSemaphores=&signal;}
  auto result=b->vk.QueueSubmit(q,1,&info,fence);
  if(result!=VK_SUCCESS)fprintf(stderr,"[split-error] compute=%d wait=%d signal=%d result=%d\n",q==b->split.queue,!!wait,!!signal,(int)result);
  return result;
}
// Callbacks run on the same ordered CS. No graphics queue lock held between callbacks.
static VkResult splitStart(Fsr31Bridge* b){
  auto& x=b->split;
  auto rc=splitSubmit(b,b->queue,nullptr,VK_NULL_HANDLE,x.input,VK_NULL_HANDLE);
  if(rc!=VK_SUCCESS)return rc;
  return splitSubmit(b,x.queue,&b->cmd,x.input,x.done,VK_NULL_HANDLE);
}
static void splitEnd(void* ptr){
  auto b=static_cast<Fsr31Bridge*>(ptr);
  if(__atomic_load_n(&b->pendingSubmit,__ATOMIC_ACQUIRE)!=3)return;
  auto& x=b->split;
  b->interop->LockSubmissionQueue();
  auto rc=splitSubmit(b,b->queue,nullptr,x.done,VK_NULL_HANDLE,b->fence);
  b->interop->ReleaseSubmissionQueue();
  __atomic_store_n(&b->pendingSubmit,rc==VK_SUCCESS?2:-1,__ATOMIC_RELEASE);
}
extern "C" int split_active(Fsr31Bridge* b){return b&&b->split.queue;}
extern "C" int split_join(Fsr31Bridge* b){
  if(!split_active(b)||!b->split.open)return 1;
  b->split.open=false;
  // Flush all independent draws before the return semaphore wait.
  b->interop->FlushRenderingCommands();
  int state=__atomic_load_n(&b->pendingSubmit,__ATOMIC_ACQUIRE);
  if(state!=3){fprintf(stderr,"[split-error] join state=%d\n",state);return 0;}
  if(!series_enqueue(b->interop,splitEnd,b))splitEnd(b);
  return __atomic_load_n(&b->pendingSubmit,__ATOMIC_ACQUIRE)>=0;
}

extern "C" unsigned pick37(unsigned),sample37(unsigned);
extern "C" unsigned long long qp_clock(void);
extern "C" void event37(unsigned,unsigned,unsigned,unsigned long long,unsigned long long,unsigned long long,unsigned long long,unsigned long long);


extern "C" int ordered40(VkDevice,void(*)(void*,int),void*);
static void execute40(void* data,int lost){
  auto b=static_cast<Fsr31Bridge*>(data);
  if(lost){__atomic_store_n(&b->pendingSubmit,-1,__ATOMIC_RELEASE);return;}
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=1;info.pCommandBuffers=&b->cmd;
  auto start=qp_clock();
  auto rc=b->vk.QueueSubmit(b->queue,1,&info,b->fence);
  auto end=qp_clock();
  if(b->origin37)event37(b->origin37,147+b->aa37,b->serial37,b->queuedNs,start,end,rc,0);
  b->queueWait=0;b->submitDelay=start-b->queuedNs;
  __atomic_store_n(&b->pendingSubmit,rc==VK_SUCCESS?2:-1,__ATOMIC_RELEASE);
}
static void series_submit(void* data){
  auto b=static_cast<Fsr31Bridge*>(data);
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=1;info.pCommandBuffers=&b->cmd;
  if(!b->split.queue){
    unsigned origin=b->origin37,serial=b->serial37,aa=b->aa37;
    auto start40=qp_clock();
    if(ordered40(b->device,execute40,b)){
      if(origin)event37(origin,149,serial,start40,qp_clock(),aa,0,0);
      return;
    }
  }
  auto start=qp_clock();
  b->interop->LockSubmissionQueue();
  auto acquired=qp_clock();
  VkResult result=b->split.queue?splitStart(b):b->vk.QueueSubmit(b->queue,1,&info,b->fence);
  auto end37=b->origin37?qp_clock():0;
  b->interop->ReleaseSubmissionQueue();
  if(b->origin37)event37(b->origin37,10+b->aa37,b->serial37,b->queuedNs,start,acquired,end37,qp_clock());
  b->queueWait=acquired-start;
  b->submitDelay=start-b->queuedNs;
  __atomic_store_n(&b->pendingSubmit,result==VK_SUCCESS?(b->split.queue?3:2):-1,__ATOMIC_RELEASE);
}
// Submit cmd under the DXVK lock. DXVK's pending work is already flushed.
VkResult submit(Fsr31Bridge* b,unsigned serial=0,uint64_t flush=0) {
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = 1;
  si.pCommandBuffers = &b->cmd;
 if(serial){
    if(b->split.queue)b->split.open=true;
    b->origin37=sample37(1);b->serial37=serial;
    b->queuedNs=qp_clock();
    __atomic_store_n(&b->pendingSubmit,1,__ATOMIC_RELEASE);
    if(series_enqueue(b->interop,series_submit,b)){b->inFlight=true;return VK_SUCCESS;}
    if(b->split.queue){
       series_submit(b);
       b->inFlight=true;
       return VK_SUCCESS;
    }
    __atomic_store_n(&b->pendingSubmit,0,__ATOMIC_RELEASE);
 }
 auto q0=qp_clock();
  b->interop->LockSubmissionQueue();
 auto q1=qp_clock();
  VkResult rc = b->vk.QueueSubmit(b->split.queue?b->split.queue:b->queue, 1, &si, b->fence);
 auto q2=qp_clock();
  b->interop->ReleaseSubmissionQueue();
 auto q3=qp_clock();
  if(sample37(1))event37(sample37(1),13+b->aa37,serial,q0,q0,q1,q2,q3);
 if(serial)qp_record(serial,0,flush,q1-q0,q2-q1,q3-q2);
  if (rc == VK_SUCCESS) b->inFlight = true;
  return rc;
}

// Requires the GPU to be idle for our submissions.
void destroyAmd(Fsr31Bridge* b) {
  bool ok = true;
  for (unsigned k = b->idCount; k-- > 0;)
    ok &= b->api.fpDestroyResource(&b->api, b->ids[k], b->shared) == FFX_OK;
  b->idCount = 0;
  if (b->sharedLive) ok &= b->api.fpDestroyBackendContext(&b->api, b->shared) == FFX_OK;
  if (b->fiLive) ok &= ffxFrameInterpolationContextDestroy(&b->fi) == FFX_OK;
  if (b->ofLive) ok &= ffxOpticalflowContextDestroy(&b->of) == FFX_OK;
  b->sharedLive = b->fiLive = b->ofLive = false;
  if (ok) std::free(b->scratch);
  else b->leaked = true;  // backend may still reference its scratch memory
  b->scratch = nullptr;
  b->history = AmdHistory{};
  fc_history_reset(&b->history.coherence);
  b->amdReady = false;
}

bool buildAmd(Fsr31Bridge* b) {
  size_t size = ffxGetScratchMemorySizeVK(b->phys, kContexts);
  if (!size || size > 128u * 1024 * 1024) return fail(b, "AMD scratch size");
  b->scratch = std::calloc(1, size);
  if (!b->scratch) return fail(b, "AMD scratch allocation");
  if (ffxGetInterfaceVK(&b->api, ffxGetDeviceVK(&b->vkctx), b->scratch, size, kContexts) != FFX_OK)
    return fail(b, "AMD interface");

  FfxOpticalflowContextDescription od{};
  od.backendInterface = b->api;
  od.resolution = {kDisplayW, kDisplayH};
  if (ffxOpticalflowContextCreate(&b->of, &od) != FFX_OK) return fail(b, "AMD optical flow context");
  b->ofLive = true;

  FfxFrameInterpolationContextDescription fd{};
  fd.maxRenderSize = {kRenderW, kRenderH};
  fd.displaySize = od.resolution;
  fd.backendInterface = b->api;
  fd.backBufferFormat = fd.previousInterpolationSourceFormat = FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
  if (ffxFrameInterpolationContextCreate(&b->fi, &fd) != FFX_OK) return fail(b, "AMD interpolation context");
  b->fiLive = true;

  if (b->api.fpCreateBackendContext(&b->api, FFX_EFFECT_SHAREDRESOURCES, nullptr, &b->shared) != FFX_OK)
    return fail(b, "AMD shared context");
  b->sharedLive = true;

  FfxOpticalflowSharedResourceDescriptions os{};
  FfxFrameInterpolationSharedResourceDescriptions is{};
  if (ffxOpticalflowGetSharedResourceDescriptions(&b->of, &os) != FFX_OK ||
      ffxFrameInterpolationGetSharedResourceDescriptions(&b->fi, &is) != FFX_OK)
    return fail(b, "AMD shared descriptions");
  const FfxCreateResourceDescription desc[kHistory] = {
      os.opticalFlowVector, os.opticalFlowSCD, is.dilatedDepth, is.dilatedMotionVectors,
      is.reconstructedPrevNearestDepth};
  FfxResource r[kHistory]{};
  for (unsigned k = 0; k < kHistory; ++k) {
    if (b->api.fpCreateResource(&b->api, &desc[k], b->shared, &b->ids[k]) != FFX_OK)
      return fail(b, "AMD history allocation");
    b->idCount = k + 1;
    r[k] = b->api.fpGetResource(&b->api, b->ids[k]);
    if (!r[k].resource || r[k].description.type != FFX_RESOURCE_TYPE_TEXTURE2D)
      return fail(b, "AMD history resource");
    // Handed to FFX as external resources each frame, kept in GENERAL (as in the probe).
    r[k].description.flags = FFX_RESOURCE_FLAGS_NONE;
    r[k].state = FFX_RESOURCE_STATE_UNORDERED_ACCESS;
  }

  // One-time UNDEFINED -> GENERAL for the history images.
  if (b->vk.ResetCommandBuffer(b->cmd, 0) != VK_SUCCESS) return fail(b, "Command buffer reset");
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (b->vk.BeginCommandBuffer(b->cmd, &begin) != VK_SUCCESS) return fail(b, "Command buffer begin");
  VkImageMemoryBarrier ib[kHistory]{};
  for (unsigned k = 0; k < kHistory; ++k) {
    ib[k].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    ib[k].srcQueueFamilyIndex = ib[k].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib[k].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib[k].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib[k].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    ib[k].image = reinterpret_cast<VkImage>(r[k].resource);
    ib[k].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  }
  b->vk.CmdPipelineBarrier(b->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                           0, 0, nullptr, 0, nullptr, kHistory, ib);
  if (b->vk.EndCommandBuffer(b->cmd) != VK_SUCCESS) return fail(b, "Command buffer end");
  if (submit(b) != VK_SUCCESS) return fail(b, "History initialisation submit");
  if (waitGpu(b, kTeardownNs) != 1) return fail(b, "History initialisation wait");

  b->history = AmdHistory{r[0], r[1], r[2], r[3], r[4]};
  fc_history_reset(&b->history.coherence);
  b->amdReady = true;
  return true;
}

// Rebuild after a discarded recording: FFX's tracked states no longer match the GPU.
bool rebuildAmd(Fsr31Bridge* b) {
  if (waitGpu(b, kTeardownNs) != 1) return fail(b, "GPU did not finish before rebuild");
  destroyAmd(b);
  if (b->leaked) return fail(b, "AMD teardown failed");
  b->rebuild = false;
  if (buildAmd(b)) return true;
  const char* why = b->error;
  if (waitGpu(b, kTeardownNs) == 1) destroyAmd(b);
  b->error = why;
  b->rebuild = true;
  return false;
}

bool mappedState(VkImageLayout l, FfxResourceStates* s) {
  switch (l) {
    case VK_IMAGE_LAYOUT_GENERAL: *s = FFX_RESOURCE_STATE_UNORDERED_ACCESS; return true;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: *s = FFX_RESOURCE_STATE_COMPUTE_READ; return true;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: *s = FFX_RESOURCE_STATE_COPY_SRC; return true;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: *s = FFX_RESOURCE_STATE_COPY_DEST; return true;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: *s = FFX_RESOURCE_STATE_RENDER_TARGET; return true;
    default: return false;
  }
}

bool query(Fsr31Bridge* b, Surface& s) {
  s.info = VkImageCreateInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  return s.surf->GetVulkanImageInfo(&s.image, &s.layout, &s.info) == S_OK && s.image;
}

bool acquire(Fsr31Bridge* b, ID3D11Texture2D* tex, Surface& s) {
  s = Surface{};
  s.tex = tex;
  s.same = -1;
  if (!tex) return fail(b, "Missing texture");
  if (FAILED(tex->QueryInterface(kInteropSurface, reinterpret_cast<void**>(&s.surf))) || !s.surf)
    return fail(b, "Texture has no Vulkan interop");
  InteropDevice* owner = nullptr;
  if (s.surf->GetDevice(&owner) != S_OK || !owner) return fail(b, "Texture device unavailable");
  const bool mine = owner == b->interop;
  owner->Release();
  if (!mine) return fail(b, "Texture belongs to another device");
  if (!query(b, s)) return fail(b, "Vulkan image unavailable");
  return true;
}

bool validate(Fsr31Bridge* b, const Surface& s, Slot k) {
  const auto& i = s.info;
  const bool display = k == kScene || k == kColor || k == kOutput;
  if (i.imageType != VK_IMAGE_TYPE_2D || i.arrayLayers != 1 || i.samples != VK_SAMPLE_COUNT_1_BIT ||
      i.extent.depth != 1 || i.mipLevels < 1)
    return fail(b, "Unsupported image shape");
  if (i.extent.width != (display ? kDisplayW : kRenderW) || i.extent.height != (display ? kDisplayH : kRenderH))
    return fail(b, "Unexpected image size");
  if (s.layout == VK_IMAGE_LAYOUT_UNDEFINED || s.layout == VK_IMAGE_LAYOUT_PREINITIALIZED)
    return fail(b, "Image has no defined layout");
  const bool mutableFmt = (i.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) != 0;
  switch (k) {
    case kScene:
    case kColor:
      if (!(i.format == VK_FORMAT_R8G8B8A8_UNORM || (i.format == VK_FORMAT_R8G8B8A8_SRGB && mutableFmt)))
        return fail(b, "Colour must be RGBA8 UNORM or typeless");
      break;
    case kOutput:
      if (i.format != VK_FORMAT_R8G8B8A8_UNORM || !(i.usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return fail(b, "Output must be an RGBA8 UNORM UAV");
      return true;
    case kMotion:
      if (i.format != VK_FORMAT_R16G16_SFLOAT) return fail(b, "Motion must be RG16F");
      break;
    case kDepth:
      if (i.format != VK_FORMAT_R32_SFLOAT) return fail(b, "Depth must be R32F");
      break;
    default:
      return false;
  }
  if (!(i.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return fail(b, "Input is not a shader resource");
  return true;
}

FfxResource ffxImage(const Surface& s, FfxSurfaceFormat format, FfxResourceUsage usage, const wchar_t* name) {
  FfxResourceDescription d{};
  d.type = FFX_RESOURCE_TYPE_TEXTURE2D;
  d.format = format;  // RGBA8 is viewed as UNORM even on typeless (mutable) images
  d.width = s.info.extent.width;
  d.height = s.info.extent.height;
  d.depth = 1;
  d.mipCount = 1;
  d.flags = FFX_RESOURCE_FLAGS_NONE;
  d.usage = usage;
  return ffxGetResourceVK(reinterpret_cast<void*>(s.image), d, name, s.state);
}

const VkImageSubresourceRange kLevel0 = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

// Undo interop transitions and drop interop references; runs on every exit path.
struct Frame {
  Fsr31Bridge* b;
  Surface s[kSlots];
  ~Frame() {
    for (auto& x : s) {
      if (x.transitioned) b->interop->TransitionSurfaceLayout(x.surf, &kLevel0, VK_IMAGE_LAYOUT_GENERAL, x.layout);
      if (x.surf) x.surf->Release();
    }
  }
};

}  // namespace

extern "C" Fsr31Bridge* fsr31b_create(const Fsr31bCreateInfo* ci, const char** why) {
  const char* dummy;
  if (!why) why = &dummy;
  *why = "OK";
  if (!ci || !ci->device || !ci->get_instance_proc_addr) { *why = "Invalid create info"; return nullptr; }
  if (gLive) { *why = "A bridge already exists"; return nullptr; }
  auto* b = new (std::nothrow) Fsr31Bridge{};
  if (!b) { *why = "Out of memory"; return nullptr; }
  b->error = "OK";
  b->frameTimeoutNs = uint64_t(ci->gpu_timeout_ms ? ci->gpu_timeout_ms : 50) * 1000000ull;
  ID3D11Device* dev = ci->device;
  gLive = true;
  auto bail = [&](const char* reason) { *why = reason; fsr31b_destroy(b); return nullptr; };
  if (FAILED(dev->QueryInterface(kInteropDevice, reinterpret_cast<void**>(&b->interop))) || !b->interop)
    return bail("DXVK interop unavailable");
  b->interop->GetVulkanHandles(&b->instance, &b->phys, &b->device);
  b->interop->GetSubmissionQueue(&b->queue, &b->family);
  if (!b->instance || !b->phys || !b->device || !b->queue) return bail("Vulkan handles unavailable");
  if (!amdBindDriver(b->instance, b->device, ci->get_instance_proc_addr)) return bail("AMD missing driver entry");
  gDeviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(ci->get_instance_proc_addr(b->instance, "vkGetDeviceProcAddr"));
  if (!gDeviceProc) return bail("vkGetDeviceProcAddr unavailable");
#define LOAD(name) \
  if (!(b->vk.name = reinterpret_cast<PFN_vk##name>(resolveDevice(b->device, "vk" #name)))) return bail("Missing vk" #name);
  LOAD(CreateCommandPool) LOAD(DestroyCommandPool) LOAD(AllocateCommandBuffers) LOAD(ResetCommandBuffer)
  LOAD(BeginCommandBuffer) LOAD(EndCommandBuffer) LOAD(CmdPipelineBarrier) LOAD(CreateFence)
  LOAD(DestroyFence) LOAD(WaitForFences) LOAD(ResetFences) LOAD(QueueSubmit)
#undef LOAD
  if (!resolveDevice(b->device, "vkGetBufferMemoryRequirements2KHR")) return bail("Missing buffer requirements entry");
  b->pc.init(b->instance,b->phys,b->device,ci->get_instance_proc_addr);
  auto families=(PFN_vkGetPhysicalDeviceQueueFamilyProperties)ci->get_instance_proc_addr(b->instance,"vkGetPhysicalDeviceQueueFamilyProperties");
  if(families){
    VkQueueFamilyProperties props[32]{};uint32_t count=32;
    families(b->phys,&count,props);
    if(b->family<count&&b->family<32)b->pc.validBits=props[b->family].timestampValidBits;
  }
  // AC8 uses the original graphics queue and serial submission order.
  if(b->split.queue&&families){
    VkQueueFamilyProperties props[32]{};uint32_t n=32;families(b->phys,&n,props);
    if(b->split.family<n)b->pc.validBits=props[b->split.family].timestampValidBits;
  }
  fprintf(stderr,"[split-init] graphics=%u compute=%u enabled=%d\n",b->family,b->split.family,!!b->split.queue);
  fprintf(stderr,"[cal-bits] bits=%u\n",b->pc.validBits);
  b->vkctx = VkDeviceContext{b->device, b->phys, resolveDevice};

  VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pc.queueFamilyIndex = b->split.queue?b->split.family:b->family;
  if (b->vk.CreateCommandPool(b->device, &pc, nullptr, &b->pool) != VK_SUCCESS) return bail("Command pool");
  VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ca.commandPool = b->pool;
  ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ca.commandBufferCount = 1;
  if (b->vk.AllocateCommandBuffers(b->device, &ca, &b->cmd) != VK_SUCCESS) return bail("Command buffer");
  VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if (b->vk.CreateFence(b->device, &fc, nullptr, &b->fence) != VK_SUCCESS) return bail("Fence");
  if (!buildAmd(b)) return bail(b->error);
  const GUID dev5={0x8ffde202,0xa0e7,0x45df,{0x9e,0x01,0xe8,0x37,0x80,0x1b,0x5e,0xa0}};
  const GUID ctx4={0x917600da,0xf58c,0x4c33,{0x98,0xd8,0x3e,0x15,0xb3,0x90,0xfa,0x24}};
  const GUID fenceId={0xaffde9d1,0x1df7,0x4bb7,{0x8a,0x34,0x0f,0x46,0x25,0x1d,0xab,0x80}};
  ID3D11Device5 *d5=nullptr;
  if(SUCCEEDED(dev->QueryInterface(dev5,(void**)&d5))&&d5){
    ID3D11DeviceContext *ctx=nullptr;
    dev->GetImmediateContext(&ctx);
    if(ctx){
      ctx->QueryInterface(ctx4,(void**)&b->outputContext);
      ctx->Release();
    }
    if(b->outputContext)d5->CreateFence(0,D3D11_FENCE_FLAG_NONE,fenceId,(void**)&b->outputFence);
    d5->Release();
  }
  return b;
}

extern "C" unsigned d_budget(Fsr31Bridge* b,unsigned seq,unsigned mode,int reset){
 if(!b||mode>=4||b->inFlight)return 5000000;
 auto& pc=b->pc;
 pc.mode=mode;
 if(reset){
   for(auto& band:pc.bands)band=DBand{};
   pc.usable=false;
 }
 if(!pc.pool||!pc.validBits||pc.validBits>64)return 5000000;
 // Caller has retired the owning fence. Consume each completed sample at most once.
 if(pc.used[2]){
   uint64_t t[2]{};
   unsigned id=pc.serial[2];
   if(pc.read(b->device,pc.pool,4,2,sizeof t,t,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS){
     uint64_t mask=UINT64_MAX>>(64-pc.validBits);
     double ns=double((t[1]-t[0])&mask)*pc.period;
     if(pc.usable&&seq>id&&seq-id<=8&&ns>=100000.&&ns<=20000000.)
       pc.bands[pc.savedMode].observe((unsigned)ns,id);
     fprintf(stderr,"[gt] slot=2 seq=%u start=%llu end=%llu us=%.2f mode=%u valid=%u\n",
         id,(unsigned long long)t[0],(unsigned long long)t[1],ns/1000.,pc.savedMode,(unsigned)pc.usable);
   }
   pc.used[2]=false;pc.usable=false;
 }
 auto& band=pc.bands[mode];
 if(band.n&&(seq<=band.last||seq-band.last>240))band=DBand{};
 return band.value;
}
extern "C" Fsr31bStatus fsr31b_dispatch(Fsr31Bridge* b, FgState* control, const Fsr31bFrame* f) {
  if (!b || !control) return FSR31B_ERROR;
  if (b->disabled) { native(b, control, "AMD disabled"); return FSR31B_DISABLED; }
  if (!f || !f->evidence) { native(b, control, "Bridge input error"); fail(b, "Missing frame"); return FSR31B_ERROR; }
  if (!control->requested) { native(b, control, "Off"); return FSR31B_NATIVE; }

  // One submission in flight: FFX recycles its per-frame image views and constants.
  switch (waitGpu(b, b->frameTimeoutNs)) {
    case 1: break;
    case 0: native(b, control, "Native (GPU busy)"); return FSR31B_NATIVE;
    default: b->disabled = true; native(b, control, "AMD disabled"); fail(b, "Device lost"); return FSR31B_DISABLED;
  }
  if (b->rebuild || !b->amdReady) {
    if (!rebuildAmd(b)) {
      if (++b->failures >= kMaxRebuilds || b->leaked) b->disabled = true;
      native(b, control, "AMD unavailable");
      return b->disabled ? FSR31B_DISABLED : FSR31B_ERROR;
    }
  }

  AmdSource src{};
  src.transfer = FfxBackbufferTransferFunction(f->transfer);
  src.minNits = f->min_nits;
  src.maxNits = f->max_nits;
  auto& p = src.prepare;
  p.flags = f->prepare_flags;
  p.commandList = ffxGetCommandListVK(b->cmd);
  p.renderSize = {kRenderW, kRenderH};
  p.jitterOffset = {f->evidence->camera.jitter_x, f->evidence->camera.jitter_y};
  p.motionVectorScale = {f->evidence->camera.mv_scale_x, f->evidence->camera.mv_scale_y};
  p.frameTimeDelta = f->evidence->frame_time_ms;
  p.cameraNear = f->evidence->camera.near_z;
  p.cameraFar = f->evidence->camera.far_z;
  p.viewSpaceToMetersFactor = f->view_to_meters > 0 ? f->view_to_meters : 1.f;
  p.cameraFovAngleVertical = f->evidence->camera.fov_y;
  p.frameID = f->evidence->frame;
  if (f->camera) {
    std::memcpy(p.cameraPosition, f->camera, 3 * sizeof(float));
    std::memcpy(p.cameraUp, f->camera + 3, 3 * sizeof(float));
    std::memcpy(p.cameraRight, f->camera + 6, 3 * sizeof(float));
    std::memcpy(p.cameraForward, f->camera + 9, 3 * sizeof(float));
  }

  Frame fr{b};
  ID3D11Texture2D* const tex[kSlots] = {f->scene, f->color, f->motion, f->depth, f->output};
  auto inputError = [&]() { native(b, control, "Bridge input error"); return FSR31B_ERROR; };
  for (int k = 0; k < kSlots; ++k)
    if (!acquire(b, tex[k], fr.s[k]) || !validate(b, fr.s[k], Slot(k))) return inputError();
  for (int k = 0; k < kSlots; ++k)
    for (int j = 0; j < k; ++j)
      if (fr.s[k].image == fr.s[j].image) {
        if (!(k == kColor && j == kScene)) { fail(b, "Inputs or output alias"); return inputError(); }
        fr.s[k].same = j;
      }

  if(b->split.queue){
    if(!(unsigned)p.frameID)return inputError();
    for(auto& s:fr.s){
      if(!splitShared(s)){
        fail(b,"Unsupported async image layout");return inputError();
      }
    }
  }
  // No commands or transitions on known budget rejections. Still audit all metadata.
  const bool rejected=reject_budget(f->gates);
  uint64_t qflush=0;
  if(!rejected){
  if(b->vk.ResetCommandBuffer(b->cmd,0)!=VK_SUCCESS){
    native(b,control,"AMD unavailable");fail(b,"Early command reset");return FSR31B_ERROR;
  }
  // Declare each image to FFX in its DXVK layout; FFX restores that state when done.
  // Layouts FFX cannot express go through DXVK to GENERAL and back.
  for (auto& s : fr.s) {
    if (s.same >= 0) continue;
    if (!mappedState(s.layout, &s.state)) {
      b->interop->TransitionSurfaceLayout(s.surf, &kLevel0, s.layout, VK_IMAGE_LAYOUT_GENERAL);
      s.transitioned = true;
      s.state = FFX_RESOURCE_STATE_UNORDERED_ACCESS;
    }
  }
  // Puts the producer's D3D11 work (and any transitions) on the queue before ours.
  draw_stage("dxvk_flush");
  auto qstart=qp_clock();
  b->interop->FlushRenderingCommands();
  qflush=qp_clock()-qstart;
  draw_stage("verify_views");
  for (auto& s : fr.s) {
    VkImage before = s.image;
    VkImageLayout layout = s.layout;
    // A relocated image would leave us recording against freed storage.
    if (!query(b, s) || s.image != before || (!s.transitioned && s.layout != layout)) {
      s.image = before;
      s.layout = layout;
      fail(b, "Image changed during flush");
      native(b, control, "Native (resource moved)");
      return FSR31B_NATIVE;
    }
  }
  for (auto& s : fr.s)
    if (s.same >= 0) s.state = fr.s[s.same].state;

  }
  // Evidence must name the supplied textures; recordAmdFrame audits Vulkan handles.
  FcFrame e = *f->evidence;
  struct { int fc; Slot slot; } const map[FC_SLOT_COUNT] = {
      {FC_SLOT_COLOR, kColor}, {FC_SLOT_DEPTH, kDepth}, {FC_SLOT_MOTION, kMotion}, {FC_SLOT_PREHUD, kScene}};
  for (const auto& m : map) {
    auto& a = e.image[m.fc].alloc;
    if (a.handle != uintptr_t(tex[m.slot])) { fail(b, "Evidence does not describe the textures"); return inputError(); }
    a.handle = uintptr_t(reinterpret_cast<void*>(fr.s[m.slot].image));
  }
  if (e.output.handle != uintptr_t(f->output)) { fail(b, "Evidence does not describe the output"); return inputError(); }
  e.output.handle = uintptr_t(reinterpret_cast<void*>(fr.s[kOutput].image));
  if (e.exclusive_count > FC_MAX_EXCLUSIVE - kHistory) { fail(b, "Too many exclusive entries"); return inputError(); }

  src.evidence = e;
  src.scene = ffxImage(fr.s[kScene], FFX_SURFACE_FORMAT_R8G8B8A8_UNORM, FFX_RESOURCE_USAGE_READ_ONLY, L"Bridge scene");
  src.color = ffxImage(fr.s[kColor], FFX_SURFACE_FORMAT_R8G8B8A8_UNORM, FFX_RESOURCE_USAGE_READ_ONLY, L"Bridge color");
  src.output = ffxImage(fr.s[kOutput], FFX_SURFACE_FORMAT_R8G8B8A8_UNORM, FFX_RESOURCE_USAGE_UAV, L"Bridge output");
  p.depth = ffxImage(fr.s[kDepth], FFX_SURFACE_FORMAT_R32_FLOAT, FFX_RESOURCE_USAGE_READ_ONLY, L"Bridge depth");
  p.motionVectors = ffxImage(fr.s[kMotion], FFX_SURFACE_FORMAT_R16G16_FLOAT, FFX_RESOURCE_USAGE_READ_ONLY, L"Bridge motion");
  FgInputs gates = f->gates;
  gates.amd_ready = gates.amd_ready && b->amdReady;
  if(rejected){
    draw_stage("budget_reject");
    p.commandList=nullptr;
    auto result=recordAmdFrame(*control,gates,b->history,nullptr,nullptr,src);
    return result==AmdFrame::Native?FSR31B_NATIVE:FSR31B_ERROR;
  }
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (b->vk.BeginCommandBuffer(b->cmd, &begin) != VK_SUCCESS) {
    native(b, control, "AMD unavailable");
    fail(b, "Command buffer begin");
    return FSR31B_ERROR;
  }
  draw_stage("gpu_queries");
  const bool sampleClock=p.frameID%31==0;
  if(sampleClock){b->pc.start(b->device,b->cmd,2);b->pc.serial[2]=(unsigned)p.frameID;}
  d_barrier(b,true);  // DXVK's earlier writes become visible to FFX

  draw_stage("fsr_record");
  const AmdFrame outcome = recordAmdFrame(*control, gates, b->history, &b->of, &b->fi, src);
  if (outcome == AmdFrame::Native) {
    b->vk.EndCommandBuffer(b->cmd);
    return FSR31B_NATIVE;
  }
  // Any failure after FFX recorded leaves its tracked states wrong: rebuild next frame.
  auto recordFailure = [&](const char* why, bool lost) {
    b->rebuild = true;
    if (lost || ++b->failures >= kMaxRebuilds) b->disabled = true;
    native(b, control, "AMD dispatch failed");
    fail(b, why);
    return b->disabled ? FSR31B_DISABLED : FSR31B_ERROR;
  };
  if (outcome == AmdFrame::DiscardCommandBuffer) {
    b->vk.EndCommandBuffer(b->cmd);
    return recordFailure("AMD dispatch failed", false);
  }
  d_barrier(b,false);  // FFX's writes and restored layouts precede later D3D11 work
  if(sampleClock)b->pc.end(b->cmd,2);
  if (b->vk.EndCommandBuffer(b->cmd) != VK_SUCCESS) return recordFailure("Command buffer end", false);
  draw_stage("vk_submit");
  VkResult rc = submit(b,(unsigned)p.frameID,qflush);
  if (rc != VK_SUCCESS) return recordFailure("Queue submit failed", rc == VK_ERROR_DEVICE_LOST);
  if(sampleClock){b->pc.savedMode=b->pc.mode;b->pc.usable=outcome==AmdFrame::Recorded;}

  // Keep the textures alive past FFX's deferred image-view destruction.
  draw_stage("release_refs");
  releaseHeld(b, b->holdNext);
  for (int k = 0; k < kSlots; ++k)
    if (fr.s[k].same < 0) {
      tex[k]->AddRef();
      b->held[b->holdNext][k] = tex[k];
    }
  b->holdNext = (b->holdNext + 1) % kHold;
  b->failures = 0;
  b->error = "OK";
  return outcome == AmdFrame::Priming ? FSR31B_PRIMING : FSR31B_RECORDED;
}

extern "C" void fsr31b_reset_history(Fsr31Bridge* b) {
  if (b) native(b, nullptr, nullptr);
}

extern "C" int fsr31b_wait(Fsr31Bridge* b, uint64_t timeout_ns) {
  return b ? waitGpu(b, timeout_ns) : -1;
}

extern "C" void fsr31b_submits(Fsr31Bridge* b, unsigned long long out[7]) {
  out[0]=submits.jobs;out[1]=submits.sum;out[2]=submits.max;out[3]=submits.over1;out[4]=submits.over4;
  out[5]=out[6]=0;
  if(b)for(auto& band:b->pc.bands)if(band.n&&band.last>=out[6]){out[5]=band.mean;out[6]=band.last;}
  submits=Submits{};
}

#ifdef SWAP_IMAGES
// The driver's swap chain, with four images (of the five that the output has anyway) where three are asked for, on a 120 Hz
// output: at 60 Hz no pictures are generated, and one more in the queue could only add delay.
// SSBU_PRESENT_IMAGES: 3 leaves it at three, 4 or 5 makes that many at any rate; three if that fails.
// With three, one is on the screen and one waits for its refresh, so each present holds up the queue's thread, and all the
// drawing behind it, until a refresh has freed the third.
extern "C" unsigned fsr_display_rate();   // (presentation-probe.cpp: the output's, in thousandths of a hertz)
extern "C" VKAPI_ATTR VkResult VKAPI_CALL __real_wsi_CreateSwapchainKHR(VkDevice,const VkSwapchainCreateInfoKHR*,const VkAllocationCallbacks*,VkSwapchainKHR*);
extern "C" VKAPI_ATTR VkResult VKAPI_CALL __wrap_wsi_CreateSwapchainKHR(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* alloc,VkSwapchainKHR* chain) {
  const char* set=std::getenv("SSBU_PRESENT_IMAGES");
  const unsigned rate=fsr_display_rate();   // (known: the surface is made before)
  const unsigned want=set&&*set>='3'&&*set<='5'&&!set[1]?unsigned(*set-'0'):rate>=119000&&rate<=121000?4:0;
  if(want>info->minImageCount){
    auto more=*info;
    more.minImageCount=want;
    auto rc=__real_wsi_CreateSwapchainKHR(device,&more,alloc,chain);
    fprintf(stderr,"[present-images] asked=%u made=%u rc=%d\n",info->minImageCount,want,(int)rc);
    if(rc==VK_SUCCESS)return rc;
  }else fprintf(stderr,"[present-images] asked=%u, as it is\n",info->minImageCount);
  return __real_wsi_CreateSwapchainKHR(device,info,alloc,chain);
}
#endif

extern "C" const char* fsr31b_last_error(const Fsr31Bridge* b) {
  return b && b->error ? b->error : "No bridge";
}

/* The display thread never touches the renderer's command-buffer fence.
   A ticket names a serial, never a resource pointer. A short per-slot
   guard excludes reset and status queries. The subsequent render lock
   validates the serial again before looking at any texture. */
struct OutputSignal { uint64_t value{}; VkFence fence{}; Fsr31Bridge *owner{}; unsigned id{},busy{}; };
static OutputSignal signals_fg[3];
struct TicketGuard {
 OutputSignal &s;
 bool acquired;
 TicketGuard(OutputSignal& slot):s(slot),acquired(!__atomic_exchange_n(&s.busy,1,__ATOMIC_ACQUIRE)){}
 ~TicketGuard(){if(acquired)__atomic_store_n(&s.busy,0,__ATOMIC_RELEASE);}
};
extern "C" int fg_output_ready(unsigned id){
 if(!id)return 0;
 auto& s=signals_fg[id%3];
 TicketGuard guard(s);
 if(!guard.acquired||s.id!=id||!s.owner)return 0;
 auto* b=s.owner;
 if(s.value){
    auto done=b->outputFence->GetCompletedValue();
    return done==UINT64_MAX?-1:done>=s.value;
 }
 auto result=b->vk.WaitForFences(b->device,1,&s.fence,VK_TRUE,0);
 return result==VK_SUCCESS?1:result==VK_TIMEOUT?0:-1;
}
extern "C" int fg_output_enqueue(Fsr31Bridge* b,unsigned id){
 auto& s=signals_fg[id%3];
 TicketGuard guard(s);
 if(!guard.acquired)return 0;
 if(s.owner&&s.owner!=b)return -1;
 if(b->outputFence){
    if(s.value){
       auto done=b->outputFence->GetCompletedValue();
       if(done==UINT64_MAX)return -1;
       if(done<s.value)return 0;
    }
    uint64_t value=++b->outputValue;
    auto start=qp_clock();
    auto result=b->outputContext->Signal(b->outputFence,value);
    auto finish=qp_clock();
    if(FAILED(result))return -1;
    s.owner=b;s.value=value;s.id=id;
    qp_record(id,2,0,0,finish-start,0);
    return 1;
 }
 if(!s.fence){
    VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if(b->vk.CreateFence(b->device,&fc,nullptr,&s.fence)!=VK_SUCCESS)return -1;
    s.owner=b;
 }
 if(s.id){
    VkResult r=b->vk.WaitForFences(b->device,1,&s.fence,VK_TRUE,0);
    if(r==VK_TIMEOUT)return 0;
    if(r!=VK_SUCCESS||b->vk.ResetFences(b->device,1,&s.fence)!=VK_SUCCESS)return -1;
    s.id=0;
 }
 auto qm=qp_clock();
 b->interop->FlushRenderingCommands();
 auto markerFlush=qp_clock()-qm;
 VkSubmitInfo marker{VK_STRUCTURE_TYPE_SUBMIT_INFO};
 auto q0=qp_clock();
 b->interop->LockSubmissionQueue();
 auto q1=qp_clock();
 VkResult rc=b->vk.QueueSubmit(b->queue,1,&marker,s.fence);
 auto q2=qp_clock();
 b->interop->ReleaseSubmissionQueue();
 auto q3=qp_clock();
 if(sample37(1))event37(sample37(1),12,id,qm,q0,q1,q2,q3);
 qp_record(id,1,markerFlush,q1-q0,q2-q1,q3-q2);
 if(rc!=VK_SUCCESS)return -1;
 s.id=id;
 return 1;
}
static bool retire_outputs(Fsr31Bridge *b){
 for(auto& s:signals_fg){
    TicketGuard guard(s);
    if(!guard.acquired)return false;
    if(s.owner!=b)continue;
    if(s.value){
       auto start=qp_clock();
       for(;;){
          auto done=b->outputFence->GetCompletedValue();
          if(done==UINT64_MAX)return false;
          if(done>=s.value)break;
          if(qp_clock()-start>=kTeardownNs)return false;
          qp_yield();
       }
       s.value=0;s.owner=nullptr;s.id=0;
       continue;
    }
    if(s.id&&b->vk.WaitForFences(b->device,1,&s.fence,VK_TRUE,kTeardownNs)!=VK_SUCCESS)return false;
    b->vk.DestroyFence(b->device,s.fence,nullptr);
    s.fence=VK_NULL_HANDLE;s.owner=nullptr;s.id=0;
 }
 return true;
}

extern "C" void fsr31b_destroy(Fsr31Bridge* b) {
  if(b&&b->split.open&&!split_join(b)){gLive=false;return;}
  if(b&&!retire_outputs(b)){gLive=false;return;}
  if(b&&b->outputFence)b->outputFence->Release();
  if(b&&b->outputContext)b->outputContext->Release();
  if (!b) return;
  if (b->fence && waitGpu(b, kTeardownNs) != 1) {
    // GPU still owns our objects: leak them, but let a new bridge be created.
    gLive = false;
    return;
  }
  if (b->scratch || b->sharedLive || b->ofLive || b->fiLive || b->idCount) destroyAmd(b);
  if(b->pc.pool){auto drop=(PFN_vkDestroyQueryPool)resolveDevice(b->device,"vkDestroyQueryPool");if(drop)drop(b->device,b->pc.pool,nullptr);}
  splitDispose(b);
  if (b->fence) b->vk.DestroyFence(b->device, b->fence, nullptr);
  if (b->pool) b->vk.DestroyCommandPool(b->device, b->pool, nullptr);
  for (unsigned k = 0; k < kHold; ++k) releaseHeld(b, k);
  if (b->interop) b->interop->Release();
  gLive = false;
  delete b;
}

extern "C" void fg57_report(unsigned frame){
  fprintf(stderr,"[fg57] frame=%u ring=0 gap_primed=%u\n",frame,gapPrimed57);
}
