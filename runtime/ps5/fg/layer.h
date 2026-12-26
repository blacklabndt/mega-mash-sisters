/* PS5 frame generation and Native AA: the renderer's half. Included by gpu_d3d11.c only, with PS5_FRAME_GEN, before
 * d3d11_draw. Taken from this port's earlier version as it was; its history is in its log prefixes.
 *
 * A match's frame: lm_view finds the scene's camera, lm_before resolves AA (or copies the scene) at the first HUD draw,
 * lm_after sees the final draw, shrinks the picture and dispatches the interpolation, lm_present / lm_real / lm_return
 * are the real picture's present, and lm_midpoint (vsync thread, renderer's lock) presents the generated one.
 * The game draws its 1920x1080 at lm_w x lm_h: 3840x2160, 2560x1440 or 1920x1080 (ps5/resolution.h). The interpolation works
 * at 1920x1080 in each case, and its picture is made at lm_w x lm_h and scaled to the output as the game's own (scale.h).
 * Native AA works at 3840x2160 only: its textures and its resolve (bridge/classic-bridge.cpp, fsr/aa.cpp) have that size.
 *
 * PS5_FRAME_GEN=0 leaves out the menu's frame generation, PS5_NATIVE_AA adds its AA (see layer_menu.h). */
#ifndef SSBU_TEST_COST
#error "PS5_FRAME_GEN needs SSBU_TEST_COST (the lock's owner and stages)"
#endif
#include "ps5/frame_gen.h"
#include "settings.h"
#define LM_KEY_FG "frame_generation"   /* display.ini: on | off (gpu_display.c knows the names) */
#define LM_KEY_AA "native_aa"
unsigned lm_probe_lead(void){return 500;}
#include "shaders/reduce-shader.h"
#include "shaders/reduce_any.h"
#include "fsr31_reproject.h"
#include "fsr31_bridge.h"
extern PFN_vkGetInstanceProcAddr dxvk_ps4_vk_get_instance_proc_addr(void);
extern unsigned fsr_display_rate(void);
static u64 lm_taken;   /* when frame generation was last turned on or off in the menu */
FgState fg_state;
int aa_requested,aa_active;
typedef struct {
    ID3D11Texture2D *tex;

    u64 guest;
    unsigned serial,valid,stamp;
} LmSlot;
static LmSlot slots_fg[3];
extern int fg_output_enqueue(Fsr31Bridge*,unsigned);
extern int fg_output_ready(unsigned);
static unsigned expected_fg,fg_published,fg_skipped,fg_reject,fg_early,fg_error;

static ID3D11Texture2D *lag_image;
static ID3D11ShaderResourceView *lag_view;
static u64 lag_guest,lag_epoch;
static unsigned lag_serial,lag_request,lag_frames,lag_streak,lag_bad,lag_start;
static int lag_active;
static u64 dbuf_claim_epoch;
static unsigned dbuf_seen,dbuf_rescheduled,dbuf_issued,dbuf_delivered;
static unsigned dbuf_ticket[3];
static unsigned dbuf_clean, dbuf_exit, dbuf_mode, dbuf_stops, dbuf_samples;
static u64 dbuf_saved,dbuf_total,dbuf_max;
/* Measure raw slack before adding the buffered interval. Only release
   after sustained spare capacity, at an unpaired boundary. */
static void dbuf_observe(int valid,long long slack){
    if(!valid || slack<8500000LL)dbuf_clean=0;
    else if(dbuf_clean<120)dbuf_clean++;
    dbuf_exit=(dbuf_clean==120);
}
static unsigned lag_retry,lag_published,lag_mismatch;
#ifndef PS5_NO_LAGIDLE
/* LAGIDLE: the delay buffer costs a frame of delay for the generated pictures. If none was shown for 120 presents
 * (a screen too heavy for 60 fps) it is let go, and may start again after 30 frames in a row that came at 60 fps. */
static unsigned lag_idle,lag_idle_shown,lag_idle_releases,lag_off,lag_off_quick;
static int lag_idle_due(unsigned now_shown){   /* (each present) */
    if(!lag_active||now_shown!=lag_idle_shown){lag_idle_shown=now_shown;lag_idle=0;return 0;}
    return ++lag_idle>=120;
}
static int lag_held_off(u64 now){   /* (each finished frame) */
    static u64 last;
    lag_off_quick=last&&now-last<20000000?lag_off_quick+1:0;
    last=now;
    if(lag_off&&lag_off_quick>=30)lag_off=0;
    return lag_off!=0;
}
#endif
#ifndef PS5_NO_LAGWAIT
static unsigned wait_tried,wait_ok,wait_gave,wait_ok2;   /* wait_ok2: ended in the second millisecond */
#ifndef PS5_LAGWAIT_NS
#define PS5_LAGWAIT_NS 2000000
#endif
//   /* LAGWAIT (lm_finish); wait_gave: ended for the waiting midpoint */
static u64 wait_sum,wait_max;
#endif
static u64 finish_guest[3],finish_valid_until,finish_time[3];
int lm_before_claim(u64 g,u64 now){
 if(!g||!__atomic_load_n(&lag_published,__ATOMIC_ACQUIRE))return 0;
 for(int i=0;i<3;i++)if(__atomic_load_n(&finish_guest[i],__ATOMIC_ACQUIRE)==g&&now-__atomic_load_n(&finish_time[i],__ATOMIC_ACQUIRE)<28000000)return 0;
 return
        now<__atomic_load_n(&finish_valid_until,__ATOMIC_ACQUIRE);
}
static int menu56_fast;   /* MENU56: Responsiveness is Fastest: the lag buffer never starts */
static int lag_prepare(void){
 if(lag_view)return 1;
 if(lag_bad||!final_tex)return 0;
 D3D11_TEXTURE2D_DESC desc;
 ID3D11Texture2D_GetDesc(final_tex,&desc);
 if(desc.Width!=lm_w||desc.Height!=lm_h||desc.SampleDesc.Count!=1)return 0;
 desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=0;
 D3D11_SHADER_RESOURCE_VIEW_DESC sd;
 ID3D11ShaderResourceView_GetDesc(final_srv,&sd);
 if(FAILED(ID3D11Device_CreateTexture2D(dev,&desc,NULL,&lag_image))){lag_bad=1;return 0;}
 if(FAILED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)lag_image,&sd,&lag_view))){
    ID3D11Texture2D_Release(lag_image);lag_image=NULL;lag_bad=1;return 0;}
 return 1;
}
static unsigned prev_extra,inflight_serial;
static unsigned needs_retry;
static unsigned shallow, hold_req, last_hold;
static u64 target_ns,target_epoch,slot_epoch[3];
static unsigned pos0,pos1,pos2,poslate,posfail,realigned,expired,clock_rev_gpu;
static unsigned early_count,late_count,adjust_us,seen_budget;
static long long budget_sum;
void lm_set_target(long long delta_ns){
    u64 base=rt_now_ns();
    __atomic_add_fetch(&clock_rev_gpu,1,__ATOMIC_SEQ_CST);
    __atomic_store_n(&target_ns,(u64)((long long)base+delta_ns),__ATOMIC_RELEASE);
    __atomic_store_n(&target_epoch,lm_epoch(),__ATOMIC_RELEASE);
    __atomic_add_fetch(&clock_rev_gpu,1,__ATOMIC_SEQ_CST);
}
unsigned lm_wake_offset(void){return __atomic_load_n(&adjust_us,__ATOMIC_ACQUIRE);}
static unsigned sequence,cam_tick,completed,abandoned,carried,ahead_count;
static unsigned prev_real,shown,late,wrong,failed,misses,resets,eligible,paired;
static u64 last_return,submit_gen,started,window_return;
static unsigned win_empty,win_early,win_expired,win_lock,win_retry;
static int window_kind(u64 now,u64 prior,u64 target){
    if(!prior||!target)return 0;
    if(prior+4500000>target+2750000)return 1;
    if(now<prior+4500000)return 2;
    if(now>target+2750000)return 3;
    return 0;
}
#define FG_COUNTERS_ONLY 1
#include "pairs.h"
static struct {
    ID3D11Texture2D *motion,*depth,*scene,*color,*out,*read;
    ID3D11UnorderedAccessView *uav[2];
    ID3D11ComputeShader *shader;
    ID3D11Buffer *cb;
    Fsr31rFrame pair;
    unsigned frame,last,found,dispatched,pending,fail,attempt,draws,blends,recorded,primed,skips,checks;
    u64 z,va,target;

    FcFrame evidence;
    Fsr31Bridge *bridge;
} lm;
#include "scale.h"
static int lm_init(void){
    if(lm.fail)return 0;
    if(lm.bridge)return 1;
    if(fsr_display_rate()<119000||fsr_display_rate()>121000)return 0;
    lm.fail=1;
    D3D11_TEXTURE2D_DESC d={1920,1080,1,1,DXGI_FORMAT_R16G16_FLOAT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,0,0};
    D3D11_BUFFER_DESC bd={128,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&lm.motion)))return 0;
    d.Format=DXGI_FORMAT_R32_FLOAT;
    if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&lm.depth)))return 0;
    if(FAILED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)lm.motion,NULL,&lm.uav[0])))return 0;
    if(FAILED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)lm.depth,NULL,&lm.uav[1])))return 0;
    d.Width=lm_w;d.Height=lm_h;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&lm.scene))||FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&lm.color)))return 0;
    d.Width=3840;d.Height=2160;   /* (what is shown) */
    for(int i=0;i<3;i++){
        if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&slots_fg[i].tex)))return 0;
    }
    d.Width=lm_w;d.Height=48;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.Usage=D3D11_USAGE_STAGING;
    if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&lm.read)))return 0;
    if(FAILED(ID3D11Device_CreateBuffer(dev,&bd,NULL,&lm.cb)))return 0;
    /* (motion and depth are 1920x1080 whatever the depth it is made from: the interpolation runs at that size) */
    if(FAILED(lm_small()?ID3D11Device_CreateComputeShader(dev,reduced_any_shader,sizeof reduced_any_shader,NULL,&lm.shader)
                        :ID3D11Device_CreateComputeShader(dev,reduced_shader,sizeof reduced_shader,NULL,&lm.shader)))return 0;
    const char* why=NULL;
    Fsr31bCreateInfo info={dev,dxvk_ps4_vk_get_instance_proc_addr(),50};
    lm.bridge=fsr31b_create(&info,&why);
    if(!lm.bridge){fprintf(stderr,"[amd-live] init failed %s\n",why?why:"unknown");return 0;}
    if(!scale_init())return 0;
    fprintf(stderr,"[classic] tuned queue_clock lead=1250..2750 retry=5 reserve=4500\n");
    lm.fail=0;return 1;
}
#include "native_aa.h"
extern void fg57_report(unsigned);   /* FG57 */
extern unsigned d_budget(Fsr31Bridge*,unsigned,unsigned,int);
static void lm_view(int minus_one,float zmin,float zmax,Surface *c,Surface *z,u64 va,unsigned bytes){
    if((!fg_state.requested&&!aa_requested)||menu_is_open()||lm.found||!c||!z||!z->srv||c->format!=0xd1||z->hw!=lm_w||z->hh!=lm_h||bytes<320||!va)return;
    if(fabsf(zmin)>0.0001f||fabsf(zmax-1)>0.0001f)return;
    if(lm.va==va||lm.attempt>=12)return;
    lm.va=va;lm.attempt++;
    for(unsigned i=0;i<nresidents;i++)if(residents[i].va<va+320&&va<residents[i].va+residents[i].size)return;
    float b[80];read_gpu(va,320,b);
    float *v=b,*p=b+48;
    if(!(fabsf(p[11]+1)<0.0001f&&p[0]>0&&p[5]>0&&fabsf(p[5]/p[0]-1.777778f)<.01f&&fabsf(v[15]-1)<.0001f))return;
    for(int t=0;t<2;t++)for(int i=0;i<4;i++)for(int j=0;j<4;j++){
        float q=0;int a=t?48:0,h=t?64:32;
        for(int k=0;k<4;k++)q+=b[a+4*k+i]*b[h+j*4+k];
        if(!(fabsf(q-(float)(i==j))<.002f))return;
    }
    FcCamera *cam=&lm.evidence.camera;
    memcpy(cam->view,v,64);memcpy(cam->proj,p,64);cam->row_vector=1;
    cam->near_z=p[14]/(p[10]-minus_one);cam->far_z=p[14]/(p[10]+1);
    cam->fov_y=2*atanf(1/p[5]);cam->mv_scale_x=cam->mv_scale_y=1;
    cam->render_w=cam->viewport.w=1920;cam->render_h=cam->viewport.h=1080;
    cam->jitter_x=-960*p[8];cam->jitter_y=540*p[9];
    cam->scene=z->guest;cam->frame=++sequence;cam_tick=lm.frame;
    Fsr31rFrame *f=&lm.pair;
    memcpy(f->prev_view_proj,f->cur_view_proj,sizeof f->prev_view_proj);
    memcpy(f->prev_jitter_px,f->cur_jitter_px,sizeof f->prev_jitter_px);
    f->cur_jitter_px[0]=-960*p[8];f->cur_jitter_px[1]=540*p[9];
    for(int i=0;i<4;i++)for(int j=0;j<4;j++){
        float q=0;for(int k=0;k<4;k++)q+=p[k*4+i]*v[j*4+k];f->cur_view_proj[4*i+j]=q;
    }
    f->layout=FSR31R_ROWS;f->width=1920;f->height=1080;f->y_origin=FSR31R_Y_TOP;int clip=minus_one?FSR31R_Z_MINUS_ONE_ONE:FSR31R_Z_ZERO_ONE;
    if(sequence==1||f->ndc_z!=clip){
        fprintf(stderr,"[fg-depth] clip=%d near=%f far=%f n=%u\n",minus_one,cam->near_z,cam->far_z,sequence);
        lm.last=0;
    }
    f->ndc_z=clip;
    f->have_history=lm.last&&lm.last+1==sequence&&lm.frame-completed<=2;lm.last=sequence;lm.z=z->guest;lm.found=1;aa_start();
}
/* Independent timestamp pairs. Never flush or wait for a measurement. */
typedef struct { ID3D11Query *q[3]; unsigned id,state; u64 cpu; } PipeSample;
static PipeSample psamp[5];
static u64 motion_cpu[3],output_cpu[3];
static unsigned motion_serial[3];
static u64 pipe_fixed_us;static unsigned pipe_fixed_n;   /* (k=1 since the last [pace-check], miss.h) */
static void pipe_begin(unsigned k,unsigned id){
    if(id%31)return;
    PipeSample *p=&psamp[k];
    if(!p->state){
        p->state=3;
        for(int i=0;i<3;i++){
            D3D11_QUERY_DESC desc={i==2?D3D11_QUERY_TIMESTAMP_DISJOINT:D3D11_QUERY_TIMESTAMP,0};
            if(FAILED(ID3D11Device_CreateQuery(dev,&desc,&p->q[i]))){
                while(i){--i;ID3D11Query_Release(p->q[i]);}
                fprintf(stderr,"[pipe-off] k=%u\n",k);return;
            }
        }
        p->state=1;
    }
    if(p->state==2&&k==3&&id)return;
    if(p->state==2){
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj={0};
        UINT64 t[2]={0};
        if(ID3D11DeviceContext_GetData(ctx,(ID3D11Asynchronous*)p->q[2],&dj,sizeof dj,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
        for(int i=0;i<2;i++)if(ID3D11DeviceContext_GetData(ctx,(ID3D11Asynchronous*)p->q[i],&t[i],8,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
        if((k==1||k==2)&&!dj.Disjoint&&dj.Frequency&&t[1]>=t[0])
            fprintf(stderr,"[cal-edge] id=%u side=%u tick=%llu hz=%llu\n",p->id,k,(unsigned long long)t[k==1],(unsigned long long)dj.Frequency);
        if(k==4&&!dj.Disjoint&&dj.Frequency&&t[1]>=t[0])fprintf(stderr,"[split-clock] id=%u a=%llu b=%llu hz=%llu\n",p->id,(unsigned long long)t[0],(unsigned long long)t[1],(unsigned long long)dj.Frequency);
        if(!dj.Disjoint&&dj.Frequency&&t[1]>=t[0])fprintf(stderr,"[pipe] id=%u k=%u us=%llu cpu=%llu\n",p->id,k,(unsigned long long)((t[1]-t[0])*1000000/dj.Frequency),(unsigned long long)p->cpu);
        if(k==1&&!dj.Disjoint&&dj.Frequency&&t[1]>=t[0]){pipe_fixed_us+=(t[1]-t[0])*1000000/dj.Frequency;pipe_fixed_n++;}
        p->state=1;
    }
    if(!id||p->state!=1)return;
    p->id=id;p->state=4;
    ID3D11DeviceContext_Begin(ctx,(ID3D11Asynchronous*)p->q[2]);
    ID3D11DeviceContext_End(ctx,(ID3D11Asynchronous*)p->q[0]);
    p->cpu=rt_now_ns();
}
static void pipe_end(unsigned k){
    PipeSample *p=&psamp[k];if(p->state!=4)return;
    p->cpu=(rt_now_ns()-p->cpu)/1000;
    ID3D11DeviceContext_End(ctx,(ID3D11Asynchronous*)p->q[1]);
    ID3D11DeviceContext_End(ctx,(ID3D11Asynchronous*)p->q[2]);p->state=2;
}

extern int split_active(Fsr31Bridge*);
extern int split_join(Fsr31Bridge*);
static unsigned splitPending,splitDraws,splitTotal,splitProductive,splitMax;
static u64 splitSince,splitDepthDraws,splitUntil;
static unsigned pubSerial[3],missingTicket,missingPost,pendingFence;
static unsigned sameTicket[3],delivered;
static unsigned pairOpen[3],pairLost[5],pairProbe[5],pairHits;
static void pairRetire(unsigned serial,unsigned reason){
    if(serial&&pairOpen[serial%3]==serial){
        pairOpen[serial%3]=0;
        pairLost[reason]++;
    }
}
static unsigned splitScenes,splitDepth,splitDepthJobs;
static unsigned direct23,copy23;
static ID3D11ShaderResourceView *linear23(Surface *hud,Surface **outputs){
    if(split_active(lm.bridge)||!hud->srv||hud->tex==lm.scene||hud->tex==lm.color)return NULL;
    for(int n=0;n<8;n++)if(outputs[n]&&outputs[n]->tex==hud->tex)return NULL;
    D3D11_TEXTURE2D_DESC t;
    ID3D11Texture2D_GetDesc(hud->tex,&t);
    if(t.Width!=lm_w||t.Height!=lm_h||t.ArraySize!=1||t.MipLevels!=1||
       t.SampleDesc.Count!=1||t.SampleDesc.Quality||
       (t.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS&&t.Format!=DXGI_FORMAT_R8G8B8A8_UNORM))return NULL;
    ID3D11ShaderResourceView *view=surface_srv(hud,0);
    if(!view)return NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    ID3D11ShaderResourceView_GetDesc(view,&v);
    if(v.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
       v.Texture2D.MostDetailedMip||v.Texture2D.MipLevels!=1)return NULL;
    ID3D11ShaderResourceView_AddRef(view);
    return view;
}
/* SSBU_FG_SAMPLE=1: every 1200th generated picture, 16 lines of it, of the scene and of the game's picture are copied and
 * compared here ([amd-live] sample): for checking the pictures. Off by default: it reads back 0.7 MB and goes through
 * 61440 pixels inside a present, with the renderer's lock held. */
static int lm_samples(void){
    static int on=-1;
    if(on<0){const char *v=getenv("SSBU_FG_SAMPLE");on=v&&*v=='1';}
    return on;
}
static void splitOutput(unsigned job,ID3D11ShaderResourceView *view23,ID3D11Texture2D *source23){
    LmSlot* r=&slots_fg[job%3];
    if(!split_join(lm.bridge)||r->serial!=job){r->valid=0;lm.fail=1;return;}
    cost_step("upscale");
    pipe_begin(2,job);if(!scale_pass(0,job%3,1,view23)||!scale_out(job%3)){pipe_end(2);r->valid=0;lm.fail=1;return;}pipe_end(2);
    cost_step("output_signal");
    u64 enqueue_start=rt_now_ns();
    int submitted=fg_output_enqueue(lm.bridge,job);
    if(submitted!=1){r->valid=0;fg_skipped++;if(submitted<0){lm.fail=1;fprintf(stderr,"[handoff-error] submit %u\n",job);}return;}
    pairRetire(pairOpen[job%3],0);pairOpen[job%3]=job;__atomic_store_n(&pubSerial[job%3],job,__ATOMIC_RELEASE);output_cpu[job%3]=rt_now_ns();fg_published++;
    traces[job%3].pub=rt_now_ns();
    if(job%31==0)fprintf(stderr,"[enqueue] id=%u us=%llu\n",job,(unsigned long long)((traces[job%3].pub-enqueue_start)/1000));
    cost_step("readback");
    if(lm_samples()&&!lm.pending&&lm.recorded%1200==1){
        u64 begun=rt_clock_ns();
        ID3D11Texture2D *t[3]={lm.scene,source23,lm_small()?made_tex:r->tex};   /* (three of one size) */
        unsigned step=lm_h/16;
        for(unsigned band=0;band<16;band++){
            unsigned y=(band*step+lm.checks*37%step);
            D3D11_BOX box={0,y,0,lm_w,y+1,1};
            for(unsigned i=0;i<3;i++)ID3D11DeviceContext_CopySubresourceRegion(ctx,(ID3D11Resource*)lm.read,0,0,3*band+i,0,(ID3D11Resource*)t[i],0,&box);
        }
        lm.pending=lm.frame;
        diag_note("amd-live-copy",rt_clock_ns()-begun);
    }
}
static void splitDrain(int force){
    unsigned job=splitPending;
    if(!job)return;
    if(!force&&splitDepth<8&&splitDraws<192&&rt_now_ns()<splitUntil)return;
    splitScenes+=sequence!=job;
    splitPending=0;
    pipe_end(4);
    if(splitTotal%300==0)fprintf(stderr,"[split-next] jobs=%u scenes=%u depth_jobs=%u depth_draws=%llu id=%u\n",splitTotal+1,splitScenes,splitDepthJobs,(unsigned long long)splitDepthDraws,job);
    splitDepth=0;
    splitTotal++;splitProductive+=splitDraws!=0;
    if(splitDraws>splitMax)splitMax=splitDraws;
    if(splitTotal%300==1)fprintf(stderr,"[split-drain] jobs=%u with_draws=%u max_draws=%u draws=%u us=%llu\n",splitTotal,splitProductive,splitMax,splitDraws,(unsigned long long)((rt_now_ns()-splitSince)/1000));
    splitOutput(job,NULL,lm.color);
}
static void lm_before(const Surface *c,int blend,int depth){
    if(splitPending&&sequence!=splitPending&&depth&&c){
        if(!splitDepth++){splitDepthJobs++;pipe_begin(4,splitPending);}
        splitDepthDraws++;
    }
    if(!lm.found||lm.dispatched||!blend||depth||!c||c->format!=214||c->hw!=lm_w||c->hh!=lm_h)return;
    splitDrain(1);
    if(lm.fail)return;
    lm.dispatched=1;
    Fsr31rConstants params;
    if(fsr31r_setup(&lm.pair,&params)!=FSR31R_FRAME_OK || !lm_init()){completed=lm.frame;return;}
    Surface *z=NULL;
    for(unsigned i=0;i<nsurfaces;i++)if(surfaces[i].guest==lm.z&&surfaces[i].depth&&surfaces[i].tex)z=&surfaces[i];
    if(!z||!z->srv||z->hw!=lm_w||z->hh!=lm_h)return;
    d_cancel();
    motion_cpu[sequence%3]=rt_now_ns();motion_serial[sequence%3]=sequence;
    if(aa_live&&aa_requested&&aa_begin_shift!=aa_shift){
        /* AA owns the history capture, with copy fallback. */
        aa_apply(z,c,params);
        if(sample37(32))event37(sample37(32),32,sequence,motion_cpu[sequence%3],rt_now_ns(),0,0,0);
        lm.draws++;
    }else{
        if(aa_base)lm.scene=aa_base;
    if(psamp[3].state==2&&sequence%31==5)pipe_begin(3,0);

    pipe_begin(0,sequence);
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource*)lm.cb,0,NULL,&params,0,0);
    ID3D11DeviceContext_CSSetShader(ctx,lm.shader,NULL,0);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx,0,1,&lm.cb);
    ID3D11DeviceContext_CSSetShaderResources(ctx,0,1,&z->srv);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,2,lm.uav,NULL);
    ID3D11DeviceContext_Dispatch(ctx,240,135,1);
    ID3D11ShaderResourceView *ns=NULL; ID3D11UnorderedAccessView *nu[2]={0};
    ID3D11Buffer *nb=NULL;
    ID3D11DeviceContext_CSSetShaderResources(ctx,0,1,&ns);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,2,nu,NULL);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx,0,1,&nb);
    ID3D11DeviceContext_CSSetShader(ctx,NULL,NULL,0);
    lm.draws++;
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)lm.scene,(ID3D11Resource*)c->tex);
    pipe_end(0);
    }
    lm.target=c->guest;
}
static struct {u64 epoch,mark,sub,ret,reached,wait,guest;unsigned depth;} scan24;
void ac24_scan(u64 e,u64 m,u64 s,u64 r,u64 d,u64 t,unsigned n,u64 g){
    __atomic_store_n(&scan24.mark,m,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.sub,s,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.ret,r,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.reached,d,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.wait,t,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.depth,n,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.guest,g,__ATOMIC_RELAXED);
    __atomic_store_n(&scan24.epoch,e,__ATOMIC_RELEASE);
}
static unsigned seen24,chosen24;
static u64 scanEpoch24,copyEpoch24,scanGuest24,copyTime24;
#include "miss.h"
static void lm_finish(Surface* s,int blend,int depth,unsigned count,Surface **outputs,ID3D11ShaderResourceView **held23){
    if(!s||(!fg_state.requested&&!aa_requested)||lm.fail)return;
    if(s->format==214)for(int i=0;i<3;i++)if(slots_fg[i].guest==s->guest){{pairRetire(slots_fg[i].serial,1);done_pair(&slots_fg[i],"redraw");}slots_fg[i].guest=0;}
    if(!lm.target||depth)return;
    if(s->guest==lm.target){if(blend)lm.blends++;else lm.target=0;return;}
    if(blend||count!=3||s->format!=214||lm.blends<50||s->hw!=lm_w||s->hh!=lm_h)return;
    Surface *hud=NULL;
    for(unsigned i=0;i<nsurfaces;i++)if(surfaces[i].guest==lm.target&&!surfaces[i].depth&&surfaces[i].tex)hud=&surfaces[i];
    lm.target=0;if(!hud||hud->hw!=lm_w||hud->hh!=lm_h||hud->format!=214)return;
    if(!fg_state.requested){completed=lm.frame;return;}
    u64 finish41=rt_now_ns();
    splitDrain(1);if(lm.fail)return;
    cost_step("downscale");
    pipe_begin(1,sequence);
    *held23=linear23(hud,outputs);
    if(*held23)direct23++;
    else{
        copy23++;
        ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)lm.color,(ID3D11Resource*)hud->tex);
    }
    if((direct23+copy23)%300==1)fprintf(stderr,"[hud23] seq=%u direct=%u copied=%u\n",sequence,direct23,copy23);
    /* Output slots stay allocated for the bridge lifetime and have identical UAV bindings. */
    lm.out=slots_fg[sequence%3].tex;
    if(!classic_views()||!scale_pass(0,sequence%3,0,*held23)){pipe_end(1);lm.fail=1;return;}pipe_end(1);
    FcFrame *e=&lm.evidence;
    e->frame=e->consume_seq=sequence;e->frame_time_ms=16.667f;e->output.handle=(uintptr_t)small_out[sequence%3];
    ID3D11Texture2D *tex[4]={small_in[1],lm.depth,lm.motion,small_in[0]};
    for(int i=0;i<4;i++){
        FcImage *im=&e->image[i];int small=i==1||i==2;
        im->alloc.handle=(uintptr_t)tex[i];im->frame=im->last_write_seq=e->frame;im->scene=lm.z;im->generation=1;
        im->width=im->content_w=im->viewport.w=small?1920:FG_W;
        im->height=im->content_h=im->viewport.h=small?1080:FG_H;
    }
    Fsr31bFrame req={0};req.scene=small_in[0];req.color=small_in[1];req.motion=lm.motion;req.depth=lm.depth;req.output=small_out[sequence%3];
    req.evidence=e;req.max_nits=100;req.view_to_meters=1;
    completed=lm.frame;
    __atomic_store_n(&finish_guest[sequence%3],0,__ATOMIC_RELEASE);
    __atomic_store_n(&finish_time[sequence%3],rt_now_ns(),__ATOMIC_RELEASE);
    __atomic_store_n(&finish_guest[sequence%3],s->guest,__ATOMIC_RELEASE);
    __atomic_store_n(&finish_valid_until,rt_now_ns()+23000000,__ATOMIC_RELEASE);
    int ahead=0;
    for(unsigned j=0;j<3;j++)if(slots_fg[j].guest&&slots_fg[j].serial+1==sequence&&lm.frame-slots_fg[j].stamp<=1)ahead=1;
    ahead_count+=ahead;
    LmSlot *r=&slots_fg[sequence%3];
    {pairRetire(r->serial,2);done_pair(r,"overwrite");}r->guest=s->guest;r->serial=sequence;r->stamp=lm.frame;r->valid=0;
    u64 job24=ac24_running();
    u64 now=rt_now_ns();
    u64 alias41=(s->guest^(s->guest>>32))*2654435761u&0xffffffffull;
    unsigned trace41=pick37(1);
    int busy=fsr31b_wait(lm.bridge,0);
#ifndef PS5_NO_LAGWAIT
    /* LAGWAIT: with the delay buffer there is a refresh more, so the previous job gets up to 2 ms to end before this
     * frame is given up. Polled, so that it stops at once when the vsync thread wants the lock. */
    if(!busy&&lag_active){
        u64 begun=rt_now_ns(),took=0;int gave=0;
        wait_tried++;
        while(!busy&&took<PS5_LAGWAIT_NS&&!(gave=__atomic_load_n(&mid_waiter,__ATOMIC_ACQUIRE)!=0)){
            SwitchToThread();
            busy=fsr31b_wait(lm.bridge,0);
            took=rt_now_ns()-begun;
        }
        wait_ok+=busy==1;wait_ok2+=busy==1&&took>1000000;wait_gave+=busy!=1&&gave;
        wait_sum+=took;if(took>wait_max)wait_max=took;
        now=rt_now_ns();   /* (the time left is counted from here) */
    }
#endif
    if(!busy&&(busy=busy_wait(s->guest))==1)now=rt_now_ns();
    if(busy==1)miss_ended(rt_now_ns());
    u64 probe41=rt_now_ns();
    event37(trace41,152,sequence,draw41,finish41,now,alias41,job24);
    event37(trace41,158,sequence,following42,job24,0,0,0);
    event37(trace41,153,sequence,probe41,busy==1,lag_active,lag_serial,lm_epoch());
    if(busy!=1){misses++;miss_gave_up(probe41);if(busy<0)lm.fail=1;return;}
    /* If the previous completed image is still queued, this image is
       eligible only for the following midpoint. Recheck the actual guest,
       fence and clock at presentation regardless of this prediction. */
    u64 epoch=0,phase=0,anchor=0;int pos=-1;unsigned snap39=0;
    for(int tries=0;tries<4;tries++){
      unsigned ver=__atomic_load_n(&clock_rev_gpu,__ATOMIC_ACQUIRE);
      if(ver&1)continue;
      phase=__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE);
      anchor=__atomic_load_n(&target_epoch,__ATOMIC_ACQUIRE);
      snap39=0;pos=lm_position(s->guest,&epoch,&snap39);
      if(ver==__atomic_load_n(&clock_rev_gpu,__ATOMIC_SEQ_CST))break;
      pos=-1;
    }
    if(epoch<anchor||epoch-anchor>1||!phase)pos=-1;
    event37(pick37(1),144,(pos+2)+(snap39<<4)+4096*lag_active+8192*lag_request,now,epoch,anchor,sequence,phase);
    if(pos==0)pos0++;else if(pos==1)pos1++;else if(pos==2)pos2++;else if(pos==-2)poslate++;else posfail++;
    if(pos>=0&&pos<=1&&epoch-anchor+pos!=(u64)ahead)realigned++;
    /* Queue already dequeued this exact surface but prior real is still
       buffered. The next midpoint is one tick from the old anchor. */
    int just_acquired=(aa_requested && lag_active && pos==-2 && phase &&
       epoch>anchor && epoch-anchor==1 && lag_epoch==anchor &&
       lag_serial && sequence==lag_serial+1 && lag_guest && lag_guest!=s->guest &&
       lm.pair.have_history && dbuf_claim_epoch!=epoch);
    static unsigned sameEpoch,priorEpoch,lagAhead,lagBehind,sameGuest,consecutive,accepted;
    sameTicket[sequence%3]=0;
    if(lag_active&&pos==-2){
        sameEpoch+=epoch==anchor;priorEpoch+=epoch==anchor+1;
        lagAhead+=lag_epoch>anchor;lagBehind+=lag_epoch<anchor;
        sameGuest+=s->guest==lag_guest;consecutive+=sequence==lag_serial+1;
        if(aa_requested&&phase&&epoch==anchor&&lag_epoch==epoch&&lag_serial&&
           lag_guest&&sequence==lag_serial+1&&s->guest!=lag_guest&&
           lm.pair.have_history&&now>=last_return&&now-last_return<16683333&&
           epoch==lm_epoch()&&__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE)==phase){
            sameTicket[sequence%3]=sequence;accepted++;
            pos=0;
        }
    }
    if(eligible%300==0)fprintf(stderr,"[epoch-check] n=%u same=%u prior=%u ahead=%u behind=%u sameGuest=%u consecutive=%u accepted=%u delivered=%u\n",eligible,sameEpoch,priorEpoch,lagAhead,lagBehind,sameGuest,consecutive,accepted,delivered);
    dbuf_seen+=lag_active&&pos==-2;
    dbuf_ticket[sequence%3]=0;
    if(just_acquired){
       dbuf_claim_epoch=epoch;dbuf_rescheduled++;
       dbuf_ticket[sequence%3]=sequence;
    }
    slot_epoch[sequence%3]=epoch+(pos>0?pos:0);
    long long slack=(pos>=0&&pos<=2)?(long long)phase-(long long)now+(long long)(epoch-anchor+pos)*16683333LL:0;
    if(slack>(pos==2?48000000:30000000)||slack< -17000000)slack=0;
    /* The final nonblocking check is 1.5ms after the midpoint. Admit a
       near miss only inside that window. Never defer native presentation. */
#ifndef PS5_NO_LAGIDLE
    int held_off=lag_held_off(finish41);
#else
    const int held_off=0;
#endif
    if(!held_off&&!lag_active&&pos==0&&slack<3500000&&fg_state.requested&&!menu_is_open()&&!lm.fail){
        if(++lag_streak>=8&&!__atomic_load_n(&menu56_fast,__ATOMIC_RELAXED))lag_request=1;   /* MENU56 */
    }else lag_streak=0;
    if(just_acquired){
       long long left=(long long)phase-(long long)now+16683333LL;
       slack=left>0 && left<=16683333LL?left:0;
    }
    dbuf_observe(lag_active&&aa_requested&&pos>=0&&pos<=2,slack);
    if(lag_active&&pos>=0&&pos<=2){
        ++slot_epoch[sequence%3];
        slack+=16683333;
    }
    if(slack>0)slack+=2000000;
    /* Require sustained starvation, not a single expensive scene. */
    if(!lag_active&&!lag_request&&pos==0&&slack<4500000&&fg_state.requested&&!menu_is_open()&&!lm.fail){
        __atomic_store_n(&needs_retry,1,__ATOMIC_RELEASE);
        if(++shallow>=10 && (!last_hold || sequence-last_hold>100)){
            __atomic_store_n(&hold_req,1,__ATOMIC_RELEASE);
            last_hold=sequence;shallow=0;
        }
    }else {
        shallow=0;
        __atomic_store_n(&needs_retry,0,__ATOMIC_RELEASE);
        if(pos==1||!fg_state.requested)__atomic_store_n(&hold_req,0,__ATOMIC_RELEASE);
    }
    /* Queue arrival and CPU-side presentation misses are observable.
       Fence poll time is not a GPU timestamp. Keep admission independent. */
    static unsigned last_acquired,last_late,clean_windows,last_buffered;
    static u64 last_observation;
    if(!last_observation || now-last_observation>100000000 || last_buffered!=(unsigned)lag_active){
        last_buffered=lag_active;last_acquired=poslate;last_late=late;
        seen_budget=early_count=late_count=clean_windows=0;budget_sum=0;
        __atomic_store_n(&adjust_us,lag_active?2250:1250,__ATOMIC_RELEASE);
    }
    unsigned d_mode=(aa_requested&&aa_prev==sequence?1u:0u)|(lag_active?2u:0u);
    unsigned estimate=d_budget(lm.bridge,sequence,d_mode,!lm.pair.have_history||!last_observation||now-last_observation>100000000);
    if(sequence%300==0)fprintf(stderr,"[d-budget] seq=%u mode=%u estimate_us=%u\n",sequence,d_mode,estimate/1000);
    last_observation=now;
    budget_sum+=slack/1000;
    if(slack<=(long long)estimate+500000)late_count++;else early_count++;
    if(++seen_budget==60){
        unsigned acquired=poslate-last_acquired,miss=late-last_late;
        last_acquired=poslate;last_late=late;
        unsigned offset=lm_wake_offset();
        if(acquired||late_count>=2){
            clean_windows=0;
            offset+=(acquired>=3||late_count>=5)?500:250;
        }else if(!late_count&&!miss&&++clean_windows>=3){
            clean_windows=0;
            if(offset>=1500)offset-=250;
        }else if(late_count||miss)clean_windows=0;
        if(offset<1250)offset=1250;
        if(offset>5250)offset=5250;
        __atomic_store_n(&adjust_us,offset,__ATOMIC_RELEASE);
        fprintf(stderr,"[adaptive] n=%u acquired=%u missed=%u tight=%u mean_us=%lld lead=%u buffered=%u\n",sequence,acquired,miss,late_count,budget_sum/60,offset,lag_active);
        seen_budget=early_count=late_count=0;budget_sum=0;
    }
    req.gates=(FgInputs){!!lm.bridge,fg_state.requested&&!menu_is_open(),lm.pair.have_history,
        lm.found&&lm.dispatched,!!lm.z,lm.blends>=50,0,(int)fsr_display_rate(),0,
        slack>0?(u64)slack:0,estimate};
    static unsigned zeroSlack,shortSlack,marginal,admitted;
    static unsigned noClock,noBuf,badEpoch,badSerial,dupClaim,tooLate,otherSlot,positionLoss;
    if(slack<=0){
       if(!phase)noClock++;
       else if(pos==-1)positionLoss++;
       else if(pos!=-2)otherSlot++;
       else if(!lag_active)noBuf++;
       else if(epoch!=anchor+1||lag_epoch!=anchor)badEpoch++;
       else if(!lag_serial||sequence!=lag_serial+1||!lag_guest||lag_guest==s->guest)badSerial++;
       else if(just_acquired)tooLate++;
       else dupClaim++;
    }
    if(eligible%300==0)fprintf(stderr,"[miss-clock] n=%u clock=%u position=%u other=%u buffer=%u epoch=%u serial=%u claim=%u late=%u\n",eligible,noClock,positionLoss,otherSlot,noBuf,badEpoch,badSerial,dupClaim,tooLate);
    if(slack<=0)zeroSlack++;
    else if(slack<=4500000)shortSlack++;
    else if(slack<=5250000){marginal++;if(slack>estimate+500000)admitted++;}
    if(eligible%300==0)fprintf(stderr,"[slack] n=%u zero=%u short=%u marginal=%u admitted=%u\n",eligible,zeroSlack,shortSlack,marginal,admitted);
    eligible++;
    cost_step("fg_dispatch");
    u64 pipe_d=rt_now_ns();
    Fsr31bStatus rc=fsr31b_dispatch(lm.bridge,&fg_state,&req);
    if(lag_active&&pos==-2&&epoch==anchor&&lag_guest&&s->guest==lag_guest){
#define MARK24(field) __atomic_load_n(&scan24.field,__ATOMIC_ACQUIRE)
       u64 e24=MARK24(epoch),m24=MARK24(mark),s24=MARK24(sub),r24=MARK24(ret),d24=MARK24(reached),t24=MARK24(wait),g24=MARK24(guest);
       unsigned depth24=MARK24(depth);
       int ok24=e24==epoch&&epoch==lm_epoch()&&epoch==scanEpoch24&&epoch==copyEpoch24&&g24==s->guest&&scanGuest24==g24&&now>=copyTime24;
       fprintf(stderr,"[mark24] f=%u id=%u ok=%d depth=%u mark=%llu sub=%llu done=%llu reached=%llu wait_ns=%llu producer=%llu scan=%u chosen=%u serial=%u want=%u gap_ns=%lld left=%lld enough=%d rc=%d\n",
        lm.frame,sequence,ok24,depth24,(unsigned long long)m24,(unsigned long long)s24,(unsigned long long)r24,(unsigned long long)d24,(unsigned long long)t24,
        (unsigned long long)job24,seen24,chosen24,lag_serial,__atomic_load_n(&expected_fg,__ATOMIC_ACQUIRE),
        (long long)now-(long long)copyTime24,(long long)phase-(long long)now,
        (long long)phase-(long long)now>(long long)estimate+500000,(int)rc);
#undef MARK24
    }
    if(sequence%31==0)fprintf(stderr,"[dispatch-us] id=%u cpu=%llu rc=%d\n",sequence,(unsigned long long)((rt_now_ns()-pipe_d)/1000),rc);
    if(rc<0){lm.fail=1;fprintf(stderr,"[amd-live] bridge failure %s\n",fsr31b_last_error(lm.bridge));return;}
    if(rc==FSR31B_NATIVE){if(fg_state.stable>=4)aa_timing++;lm.skips++;
        if(!fg_state.stable&&resets++<40)fprintf(stderr,"[fg-reset] n=%u reason=%s camera=%u gap=%u\n",lm.frame,fg_state.reason?fg_state.reason:"?",lm.last,sequence-prev_real);
        return;}
    inflight_serial=sequence;
    miss_sent(sequence,finish41,rt_now_ns(),slack,slack>0?now+(u64)slack-2000000:0);   /* (the 2 ms: added to slack above) */
    if(rc==FSR31B_PRIMING){if(!split_join(lm.bridge))lm.fail=1;lm.primed++;return;}
    if(dbuf_ticket[sequence%3]==sequence)dbuf_issued++;
    lm.recorded++;r->valid=1;
    traces[sequence%3]=(TracePair){.id=sequence,.frame=lm.frame,.prior=prev_real,.seen=probes,.made=rt_now_ns(),.budget=slack/1000};
    if(split_active(lm.bridge)){
        splitPending=sequence;splitDraws=0;splitSince=rt_now_ns();
        // Reserve the measured pipeline cost and 0.5 ms for jitter. Never spin.
        long long room=slack-(long long)(splitSince-now)-(long long)estimate-500000;
        if(room<750000)splitDrain(1);
        else splitUntil=splitSince+(u64)(room>4500000?4500000:room);
    }else splitOutput(sequence,*held23,*held23?hud->tex:lm.color);

}
static void lm_after(Surface **outputs,int blend,int depth,unsigned count){
    Surface *s=outputs[0];
    u64 target=lm.target;
    if(splitPending){splitDraws++;splitDrain(0);}
    miss_poll();
    ID3D11ShaderResourceView *held23=NULL;
    lm_finish(s,blend,depth,count,outputs,&held23);
    if(held23)ID3D11ShaderResourceView_Release(held23);
    if(target&&!lm.target){
        if(!s||s->guest==target){lm.last=0;abandoned++;}
        lm.va=0;lm.found=lm.attempt=lm.dispatched=lm.blends=0;
    }
}
/* The menu's two choices are kept in display.ini (layer_menu.h writes them) and taken up again here, once, inside a present
 * as when they are changed in the menu: after 300 presents, when the display's rate is known (at 900 without 120 Hz: the
 * rows then say what is missing). 1: in this present, so that what they need is made now, as with the menu open.
 * SSBU_FRAME_GENERATION and SSBU_NATIVE_AA (0 or 1; the hands-free test sets them) win over the file for this run; nothing is saved. */
static int lm_once(const char *name,int *on){
    const char *v=getenv(name);
    if(!v||(v[0]!='0'&&v[0]!='1')||v[1])return 0;
    *on=v[0]=='1';
    return 1;
}
static int lm_restore(void){
    static int done;
    unsigned rate=fsr_display_rate();
    if(done||lm.frame<300||(lm.frame<900&&(rate<119000||rate>121000)))return 0;
    done=1;
    int fg=0,aa=0,saved=0,fg_once=0,aa_once=0;char v[16];
#if PS5_FRAME_GEN+0
    if(settings_ini_get(display_ini_path(),NULL,LM_KEY_FG,v,sizeof v)){saved=1;fg=!_stricmp(v,"on");}
    fg_once=lm_once("SSBU_FRAME_GENERATION",&fg);
    if(fg!=!!fg_state.requested)fg_toggle(&fg_state);
#endif
#ifdef PS5_NATIVE_AA
    if(settings_ini_get(display_ini_path(),NULL,LM_KEY_AA,v,sizeof v)){saved=1;aa=!_stricmp(v,"on");}
    aa_once=lm_once("SSBU_NATIVE_AA",&aa);
    if(aa&&lm_small()){   /* (the saved choice stays, for the next start at 3840x2160) */
        aa=0;
        fprintf(stderr,"[settings] anti-aliasing is saved as on, but needs the resolution 3840x2160 and this is %ux%u: off for this run\n",lm_w,lm_h);
    }
    aa_requested=aa;
#endif
    (void)v;
    fprintf(stderr,"[settings] frame generation = %s%s, anti-aliasing = %s%s (%s)\n",fg?"on":"off",fg_once?" (this run only)":"",aa?"on":"off",aa_once?" (this run only)":"",saved?"restored":"nothing saved");
    return fg||aa;
}
static void lm_present(void){
    splitDrain(1);
    if(lm.frame%300==0)fprintf(stderr,"[final-probe] frame=%u noTicket=%u noPost=%u fence=%u\n",lm.frame,__atomic_load_n(&missingTicket,__ATOMIC_RELAXED),__atomic_load_n(&missingPost,__ATOMIC_RELAXED),__atomic_load_n(&pendingFence,__ATOMIC_RELAXED));
    if(lm.frame%300==0)fprintf(stderr,"[pair-audit] frame=%u reuse=%u redraw=%u overwrite=%u off=%u real=%u prev=%u mismatch=%u epoch=%u finalWait=%u emptyChecks=%u rescued=%u\n",lm.frame,pairLost[0],pairLost[1],pairLost[2],pairLost[3],pairLost[4],pairProbe[0],pairProbe[1],pairProbe[2],__atomic_load_n(&pairProbe[3],__ATOMIC_RELAXED),pairProbe[4],pairHits);
#ifndef PS5_NO_LAGWAIT
    if(lm.frame%300==0&&fg_state.requested)fprintf(stderr,"[lag-wait] frame=%u tried=%u ok=%u ok_after_1ms=%u gave_way=%u sum_us=%llu max_us=%llu\n",lm.frame,wait_tried,wait_ok,wait_ok2,wait_gave,(unsigned long long)(wait_sum/1000),(unsigned long long)(wait_max/1000));
#endif
#ifndef PS5_NO_LAGIDLE
    if(lm.frame%300==0&&fg_state.requested)fprintf(stderr,"[lag-idle] frame=%u releases=%u idle=%u held_off=%u\n",lm.frame,lag_idle_releases,lag_idle,lag_off);
#endif
    miss_report();
    lm.frame++;
    int warm_now=lm_restore()||menu_is_open();
    if((!fg_state.requested&&!aa_requested)||menu_is_open()){lm.last=0;aa_active=0;aa_prev=0;}
    if(warm_now&&fg_state.requested&&!aa_requested&&!lm.bridge&&!lm.fail&&fsr_display_rate()>=119000&&fsr_display_rate()<=121000){
        u64 warm=rt_now_ns();int ok=lm_init();
        fprintf(stderr,"[warm-fg] ok=%d us=%llu frame=%u\n",ok,(unsigned long long)((rt_now_ns()-warm)/1000),lm.frame);
    }
    if(warm_now&&aa_requested&&!ashader&&!aa_error&&!lm.fail){
        aa_start_warm();
    }
    aa_report();
    if(lm.frame%300==0&&fg_state.requested)fg57_report(lm.frame);   /* FG57 */
    if(!(lm.frame%300))fprintf(stderr,"[clock] frame=%u head=%u second=%u third=%u acquired=%u unknown=%u corrected=%u expired=%u lead=%u\n",lm.frame,pos0,pos1,pos2,poslate,posfail,realigned,expired,lm_wake_offset());
    if(lm.frame%300==0)fprintf(stderr,"[scale] frame=%u fg=%ux%u down=%u up=%u game=%ux%u out=%u\n",lm.frame,FG_W,FG_H,scale_down,scale_up,lm_w,lm_h,scale_outs);
    static int was_requested;
    if(was_requested&&!fg_state.requested&&lm.bridge){fsr31b_reset_history(lm.bridge);fg_state.stable=0;}
    was_requested=fg_state.requested;
    if(lm.found&&(!lm.dispatched||lm.target)&&lm.frame-cam_tick==1&&(fg_state.requested||aa_requested)&&!menu_is_open()){
        carried++;
    }else{
        if(lm.found&&(!lm.dispatched||lm.target)){abandoned++;lm.last=0;}
        lm.va=lm.target=0;lm.found=lm.attempt=lm.dispatched=lm.blends=0;
    }
    if(lm.frame%300==0&&fg_state.requested)fprintf(stderr,"[fg-scene] n=%u carried=%u abandoned=%u ahead=%u\n",sequence,carried,abandoned,ahead_count);
    if(lm.frame%300==0)fprintf(stderr,"[amd-live] frame %u rate %u motion %u fail %u native %u primed %u generated %u samples %u reason %s\n",lm.frame,fsr_display_rate(),lm.draws,lm.fail,lm.skips,lm.primed,lm.recorded,lm.checks,fg_state.reason?fg_state.reason:"-");
    if(!lm.pending||lm.frame<lm.pending+5)return;
    D3D11_MAPPED_SUBRESOURCE m={0};
    u64 begun=rt_clock_ns();
    if(FAILED(ID3D11DeviceContext_Map(ctx,(ID3D11Resource*)lm.read,0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m)))return;
    unsigned hud=0,changed=0,lit=0,bad=0;
    for(unsigned band=0;band<16;band++)for(unsigned i=0;i<lm_w;i++){
        const unsigned char *a=(const unsigned char*)m.pData+3*band*m.RowPitch+4*i,*b=a+m.RowPitch,*c=b+m.RowPitch;
        unsigned ab=0,bc=0;
        for(unsigned j=0;j<3;j++){ab+=abs(a[j]-b[j]);bc+=abs(b[j]-c[j]);}
        if(ab>64){hud++;bad+=bc>24;}else changed+=bc>3;
        lit+=c[0]+c[1]+c[2]>12;
    }
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource*)lm.read,0);
    diag_note("amd-live-sample",rt_clock_ns()-begun);
    fprintf(stderr,"[amd-live] sample %u hud %u changed %u lit %u hudDiff %u\n",lm.pending,hud,changed,lit,bad);
    lm.pending=0;lm.checks++;
}
static unsigned noqueue,unready,nomatch,offslot;
static u64 sent_guest;
int lm_armed(void){return fg_state.requested&&!menu_is_open()&&!lm.fail;}
static unsigned rescued,attempted;
int lm_retry_ok(void){return lm_armed()&&!submit_gen&&__atomic_load_n(&needs_retry,__ATOMIC_ACQUIRE); }
int lm_prime_queue(void){
    if(!lm_armed()||submit_gen)return 0;
    if(!__atomic_exchange_n(&hold_req,0,__ATOMIC_ACQ_REL))return 0;
    return lm_armed()&&!submit_gen;
}
int lm_midpoint(u64 guest,int final,u64 queued){
    static u64 last_try;
    u64 target=__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE);
    int again=last_try==target;
    last_try=target;
    unsigned pid=0;u64 present_start=0,present_end=0;int retry=0;
    u64 probe=rt_now_ns();
    static unsigned emptyChecked,emptySent;
    const int empty=!guest;
    if(submit_gen)return 0;
    if(empty&&(!__atomic_load_n(&lag_published,__ATOMIC_ACQUIRE)||queued)){
        if(final)noqueue++;__atomic_store_n(&empty_probe,probe,__ATOMIC_RELEASE);return !final;}
    unsigned ticket=__atomic_load_n(&expected_fg,__ATOMIC_ACQUIRE);
    int signalled=fg_output_ready(ticket);
    if(signalled==0&&final){
        if(!ticket)__atomic_add_fetch(&missingTicket,1,__ATOMIC_RELAXED);
        else if(__atomic_load_n(&pubSerial[ticket%3],__ATOMIC_ACQUIRE)!=ticket)__atomic_add_fetch(&missingPost,1,__ATOMIC_RELAXED);
        else __atomic_add_fetch(&pendingFence,1,__ATOMIC_RELAXED);
    }
    if(signalled!=1){if(final)__atomic_add_fetch(&pairProbe[3],1,__ATOMIC_RELAXED);
        __atomic_add_fetch(&fg_early,1,__ATOMIC_RELAXED);
        if(signalled<0)__atomic_add_fetch(&fg_error,1,__ATOMIC_RELAXED);
        return !final&&signalled==0;
    }
    probe=rt_now_ns();
    int hint=window_kind(probe,__atomic_load_n(&window_return,__ATOMIC_ACQUIRE),target);
    if(hint==2&&!final){
        __atomic_add_fetch(&win_retry,1,__ATOMIC_RELAXED);
        return 1;
    }
    /* A stale hint may suppress priority, never authorize a presentation. */
    __atomic_store_n(&qp_ticket,hint?0:ticket,__ATOMIC_RELEASE);
    __atomic_store_n(&mid_waiter,1,__ATOMIC_RELEASE);
    int acquired_lock=enter();
    __atomic_store_n(&mid_waiter,0,__ATOMIC_RELEASE);
    if(!acquired_lock)return 0;
    const char *owner=blocked_section?blocked_section:"unknown";
    const char *stage=blocked_stage?blocked_stage:"unknown";u64 stage_ns=blocked_stage_ns;blocked_stage=NULL;blocked_stage_ns=0;
    unsigned contenders=blocked_count;
    u64 longest=blocked_duration,begin_us=0,enqueue_us=0;
    blocked_duration=0;blocked_count=0;blocked_section=NULL;
    last_probe=probe;last_aim=target;last_locked=rt_now_ns();last_queue=queued;last_head=guest;probes++;
    if(empty){
        emptyChecked++;pairProbe[4]++;
        if(!lag_active||!lag_guest||!lag_serial||!lag_image||!lag_view||
           lag_serial!=ticket||lag_epoch!=lm_epoch()||!last_return||
           last_locked<last_return||last_locked-last_return>11000000||
           !dbuf_saved||last_locked<dbuf_saved||last_locked-dbuf_saved>16683333||
           sent_guest||submit_gen||lm.frame-completed>2)goto end;
    }
    if(!lm_armed()||!swapchain||fsr_display_rate()<119000||fsr_display_rate()>121000)goto end;
    if(lag_active){
        if(!lag_serial||lag_epoch!=lm_epoch()){pairProbe[2]++;
            if(!final&&lag_epoch<lm_epoch()){lag_retry++;retry=1;}
            goto end;
        }
        guest=lag_guest;
    }
    LmSlot *r=NULL;
    for(int i=0;i<3;i++)if(slots_fg[i].guest==guest)r=&slots_fg[i];
    if(lag_active&&(!r||r->serial!=lag_serial)){pairProbe[1]++;goto end;}
    TracePair *q=r?&traces[r-slots_fg]:NULL;
    if(q&&q->id){
       q->probe=probe;q->locked=last_locked;q->aim=target;q->queued=queued;q->ret=last_return;q->tries++;
       q->why=!prev_real?"no_previous":!r->valid?"invalid":r->serial!=prev_real+1?"gap":lm.frame-r->stamp>2?"stale":NULL;
    }
    if(!prev_real){pairProbe[0]++;goto end;}
    if((!r||!r->valid)&&!final){retry=1;goto end;}
    if(!r||!r->valid||r->serial!=prev_real+1||lm.frame-r->stamp>2){nomatch++;goto end;}
    if(slot_epoch[r-slots_fg]!=lm_epoch()){q->why="wrong_tick";expired++;goto end;}
    attempted++;
    if(r->serial!=ticket||ticket!=__atomic_load_n(&expected_fg,__ATOMIC_ACQUIRE)||target!=__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE)){fg_reject++;goto end;}
    u64 now=rt_now_ns(),age=now-last_return;
    int window=window_kind(now,last_return,target);
    if(window==2&&!final){retry=1;goto end;}
    pairOpen[ticket%3]=0;paired++;
    if(window||age<4500000||now>target+2750000){
        if(window==1){win_empty++;q->why="empty_window";}
        else if(age<4500000){win_early++;q->why="short_gap";}
        else if(probe>target+2750000){win_expired++;q->why="expired_probe";}
        else {win_lock++;q->why="late_lock";}
        q->call=now;late++;miss_late((long long)(now-target)>0?now-target:0);goto end;
    }
    q->why="backbuffer";q->call=now;
    ID3D11Texture2D *back=NULL;
    if(FAILED(IDXGISwapChain1_GetBuffer(swapchain,0,&IID_ID3D11Texture2D,(void**)&back)))goto end;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(back,&d);
    if(d.Width!=3840||d.Height!=2160||d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||d.SampleDesc.Count!=1){
        ID3D11Texture2D_Release(back);offslot++;goto end;
    }
    pipe_begin(3,r->serial);ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)back,(ID3D11Resource*)r->tex);pipe_end(3);
    ID3D11Texture2D_Release(back);
    if(motion_serial[ticket%3]==ticket){begin_us=motion_cpu[ticket%3];enqueue_us=output_cpu[ticket%3];}
    pid=r->serial;present_start=rt_now_ns();HRESULT hr=IDXGISwapChain1_Present(swapchain,0,display_present_flags());present_end=rt_now_ns();pace_presented(1,present_start,present_end);
    if(hr!=S_OK){q->why="present_error";failed++;if(FAILED(hr))lm.fail=1;goto end;}
    if(r->serial!=prev_real+1)lag_mismatch++;
    if(sameTicket[ticket%3]==ticket)delivered++;
    if(dbuf_ticket[ticket%3]==ticket)dbuf_delivered++;
    if(empty){
       ++emptySent;++pairHits;
       if(emptySent%120==1)fprintf(stderr,"[buffer-ready] checked=%u submitted=%u ticket=%u\n",emptyChecked,emptySent,ticket);
    }
    sent_guest=guest;submit_gen=rt_now_ns();shown++;rescued+=again;
    q->why="shown";done_pair(r,"shown");
end:
    {u64 acquired=last_locked,release=rt_now_ns();
    leave();
    if(acquired-probe>2000000)
        fprintf(stderr,"[owner] id=%u shown=%u wait=%llu longest=%llu n=%u owner=%s stage=%s stage_us=%llu\n",ticket,!!pid,(unsigned long long)((acquired-probe)/1000),(unsigned long long)(longest/1000),contenders,owner,stage,(unsigned long long)(stage_ns/1000));
    if(pid&&sample37(32))event37(sample37(32),33,pid,begin_us,enqueue_us,present_start,present_end,ticket);
    if((pid&&pid%31==0)||acquired-probe>2000000||release-acquired>2000000)
        fprintf(stderr,"[pipe-lock] id=%u wait=%llu held=%llu present=%llu\n",pid,(unsigned long long)((acquired-probe)/1000),(unsigned long long)((release-acquired)/1000),(unsigned long long)((present_end-present_start)/1000));
    }return retry;
}
static void lm_real(u64 guest){
    fg_state.active=sent_guest&&guest==sent_guest;
    if(lag_active&&guest==lag_guest){
        for(int j=0;j<3;j++)if(slots_fg[j].guest==guest&&slots_fg[j].serial!=lag_serial)guest=0;
    }
    if(!prev_real&&lm.bridge&&fg_state.stable&&lm.frame-completed>1){lm.last=0;fsr31b_reset_history(lm.bridge);fg_state.stable=0;}
    if(sent_guest&&!fg_state.active){wrong++;lm.fail=1;}
    for(int i=0;i<3;i++){
        LmSlot *r=&slots_fg[i];
        if(!lm_armed()){pairRetire(r->serial,3);done_pair(r,"off");}
        else if(guest&&guest==r->guest){pairRetire(r->serial,4);done_pair(r,"Real");}
    }
    sent_guest=0;prev_real=0;
    for(int i=0;i<3;i++){
        LmSlot *r=&slots_fg[i];
        if(!lm_armed())r->guest=0;
        if(guest&&guest==r->guest){
            if(lm.frame-r->stamp<=3)prev_real=r->serial;
            r->guest=0;
        }
    }
    if(lm.frame%300==0&&fg_state.requested)fprintf(stderr,"[fg-show] frame=%u eligible=%u reset=%u busy=%u stale=%u paired=%u late=%u shown=%u errors=%u noqueue=%u unready=%u nomatch=%u format=%u recovered=%u tries=%u\n",lm.frame,eligible,resets,misses,wrong,paired,late,shown,failed,noqueue,unready,nomatch,offslot,rescued,attempted);
}
/* FG53LAT: each picture's delay, as pacing.h's [fg53-lat] says */
static int lat53_held;   /* this present shows the frame before the one just taken */
static void lat53(HRESULT hr,u64 now){
    static u64 prevEnq,prevDeq,acq,disp,full,peak;
    static unsigned total,n,acqs,fg,aa,lagged,shown0,start0,stop0;
    u64 e=lat53_enq,d=lat53_deq,ve=lat53_held?prevEnq:e,vd=lat53_held?prevDeq:d;
    prevEnq=e;prevDeq=d;
    if(e&&lat53_acq>=e&&lat53_acq-e<500000000ull){acq+=lat53_acq-e;acqs++;}
    if(hr==S_OK&&ve&&vd&&vd<=ve&&now>=ve&&now-vd<500000000ull){
        u64 t=now-ve;disp+=t;full+=now-vd;if(t>peak)peak=t;n++;
        fg+=lm_armed();aa+=aa_requested&&aa_active;lagged+=!!lat53_held;
    }
    if(++total%300)return;
    fprintf(stderr,"[fg53-lat] mode=log frame=%u n=%u fg=%u aa=%u gen=%u lagged=%u starts=%u exits=%u enq_acq_us=%llu enq_disp_us=%llu max_us=%llu deq_disp_us=%llu\n",
        lm.frame,n,fg,aa,shown-shown0,lagged,lag_start-start0,dbuf_stops-stop0,(unsigned long long)(acqs?acq/acqs/1000:0),
        (unsigned long long)(n?disp/n/1000:0),(unsigned long long)(peak/1000),(unsigned long long)(n?full/n/1000:0));
    acq=disp=full=peak=0;n=acqs=fg=aa=lagged=0;shown0=shown;start0=lag_start;stop0=dbuf_stops;
}
/* MENU56: what the renderer tells the menu */
typedef struct Menu56Stats {
    int latched;                       /* the play before the menu opened has been summed up */
    float fps, typical_ms, worst_ms;   /* now: the last 2 seconds; the last 10 */
    float play_fps, shown_fps, gen_pct, delay_ms;   /* in play, with frame generation on: up to 5 seconds before the menu opened */
    int play_frames, play_fg, play_aa_on, play_aa, play_fast;
    const char *reason;                /* fg_state's, then */
    int lat;                           /* 0 no choice in this build, 1 Balanced / Fastest */
    int failed, aa_failed;
    unsigned stalls, rate_mhz, out_w, out_h, game_w, game_h;
} Menu56Stats;
static int menu56_held;
static unsigned menu56_out_w,menu56_out_h,menu56_game_w,menu56_game_h,menu56_stalls,menu56_at;
enum { M56_MENU=1,M56_GEN=2,M56_HELD=4,M56_FG=8,M56_AA=16,M56_RING=1024 };
static struct { u32 us,flags; } menu56_ring[M56_RING];
static Menu56Stats menu56_play;
/* the last 5 seconds without the menu */
static void menu56_latch(void){
    Menu56Stats p={0};
    u64 us=0;u64 fg_us=0,held=0;
    unsigned n=0,fg=0,gen=0,aa=0;
    for(unsigned i=0;i<M56_RING&&i<menu56_at&&us<5000000;i++){
        u32 f=menu56_ring[(menu56_at-1-i)%M56_RING].flags,t=menu56_ring[(menu56_at-1-i)%M56_RING].us;
        if(f&M56_MENU)break;
        n++;us+=t;
        if(i<60)aa+=!!(f&M56_AA);
        if(f&M56_FG){fg++;fg_us+=t;gen+=!!(f&M56_GEN);if(f&M56_HELD)held+=t;}
    }
    p.play_frames=(int)n;p.play_fg=fg_state.requested?(int)fg:0;p.play_aa_on=aa_requested;p.play_aa=aa_requested&&aa;p.play_fast=menu56_fast;
    if(us)p.play_fps=(float)(n*1e6/(double)us);
    if(fg&&fg_us){p.shown_fps=(float)((fg+gen)*1e6/(double)fg_us);p.gen_pct=100.0f*(float)gen/(float)fg;p.delay_ms=(float)((double)held/fg/1000);}
    p.reason=fg_state.reason;p.latched=1;
    menu56_play=p;
}
/* at each real frame's Present return, before last_return and submit_gen move on */
static void menu56_frame(HRESULT hr,u64 now){
    static int was_open;
    if(hr==S_OK&&last_return&&now>last_return){
        u64 us=(now-last_return)/1000;
        if(us>300000)menu56_stalls++;
        unsigned at=menu56_at%M56_RING;
        menu56_ring[at].us=us>4000000000ull?4000000000u:(u32)us;
        menu56_ring[at].flags=(was_open?M56_MENU:0)|(submit_gen?M56_GEN:0)|(menu56_held?M56_HELD:0)|(fg_state.requested&&!lm.fail?M56_FG:0)|(aa_requested&&aa_active?M56_AA:0);
        menu56_at++;
    }
    int open=menu_is_open();
    if(open&&!was_open)menu56_latch();
    if(!open)menu56_play.latched=0;
    was_open=open;
}
int menu56_stats(Menu56Stats *s){
    static unsigned short bins[1001];   /* tenths of a millisecond; the last: 100 ms and more */
    *s=menu56_play;
    memset(bins,0,sizeof bins);
    u64 us=0,near_us=0;unsigned n=0,near_n=0;u32 worst=0;
    for(unsigned i=0;i<M56_RING&&i<menu56_at&&us<10000000;i++){
        u32 t=menu56_ring[(menu56_at-1-i)%M56_RING].us;
        if(near_us<2000000){near_us+=t;near_n++;}
        us+=t;n++;bins[t/100<1000?t/100:1000]++;if(t>worst)worst=t;
    }
    unsigned k=0,seen=0;
    while(n&&k<1000&&(seen+=bins[k])*2<n)k++;
    s->fps=near_us?(float)(near_n*1e6/(double)near_us):0;
    s->typical_ms=n?(float)k/10:0;s->worst_ms=(float)worst/1000;
    s->lat=1;s->failed=lm.fail!=0;s->aa_failed=aa_error!=0;s->stalls=menu56_stalls;s->rate_mhz=fsr_display_rate();
    s->out_w=menu56_out_w;s->out_h=menu56_out_h;s->game_w=menu56_game_w;s->game_h=menu56_game_h;
    return 1;
}
void menu56_set_fast(int fast){__atomic_store_n(&menu56_fast,fast,__ATOMIC_RELAXED);}
static void lm_return(HRESULT hr){
    u64 now=rt_now_ns();
    if(hr!=S_OK){prev_real=0;fg_state.active=0;}
    else if(lm_armed())miss_real(now);
    menu56_frame(hr,now);
    lat53(hr,now);
    if(lm_taken){
        fprintf(stderr,"[fg-input] toggle_us=%llu request=%d open=%d success=%d extra=%d prior=%u lead_us=%u\n",(unsigned long long)((now-lm_taken)/1000),fg_state.requested,menu_is_open(),hr==S_OK,submit_gen!=0,prev_extra,lm_wake_offset());
        lm_taken=0;
    }
    // CPU Present-return intervals only. Never interpret as panel timestamps.
    static unsigned bins[7],realCount,genCount,invalidTime;
    if(hr==S_OK&&last_return&&now>last_return){
        u64 edge=last_return;
        if(submit_gen){
            if(submit_gen>last_return&&submit_gen<now){
                u64 us=(submit_gen-last_return)/1000;
                bins[us<6000?0:us<7500?1:us<9200?2:us<11000?3:us<14000?4:us<20000?5:6]++;
                edge=submit_gen;genCount++;
            }else invalidTime++;
        }
        u64 us=(now-edge)/1000;
        bins[us<6000?0:us<7500?1:us<9200?2:us<11000?3:us<14000?4:us<20000?5:6]++;
        realCount++;
    }
    if(!(lm.frame%300))fprintf(stderr,"[cadence] frame=%u real=%u gen=%u bad=%u short=%u early=%u center=%u slow=%u long=%u repeat=%u hitch=%u\n",lm.frame,realCount,genCount,invalidTime,bins[0],bins[1],bins[2],bins[3],bins[4],bins[5],bins[6]);
    if(submit_gen&&shown%61==1)fprintf(stderr,"[fg-phase] n=%u first_us=%llu next_us=%llu\n",shown,(unsigned long long)((submit_gen-last_return)/1000),(unsigned long long)((now-submit_gen)/1000));
    __atomic_store_n(&window_return,now,__ATOMIC_RELEASE);
    if(lm.frame%300==0)fprintf(stderr,"[windows] empty=%u early=%u expired=%u lock=%u retries=%u\n",
        win_empty,win_early,win_expired,win_lock,__atomic_load_n(&win_retry,__ATOMIC_RELAXED));
    __atomic_store_n(&expected_fg,prev_real&&lm_armed()?prev_real+1:0,__ATOMIC_RELEASE);
    if(lm.frame%300==0)fprintf(stderr,"[priority] attempts=%u bounded_out=%u\n",__atomic_load_n(&qp_count,__ATOMIC_RELAXED),__atomic_load_n(&qp_timeout,__ATOMIC_RELAXED));
    if(lm.frame%300==0)fprintf(stderr,"[handoff] frame=%u posted=%u skipped=%u rejected=%u polls_pending=%u errors=%u\n",lm.frame,fg_published,fg_skipped,fg_reject,__atomic_load_n(&fg_early,__ATOMIC_RELAXED),__atomic_load_n(&fg_error,__ATOMIC_RELAXED));
    prev_extra=submit_gen!=0;submit_gen=0;last_return=now;
}
