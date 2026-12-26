#include "shaders/classic_shader.h"
#include "shaders/c_fused.h"
static ID3D11ComputeShader *c_fused_shader;
static ID3D11UnorderedAccessView *c_history[2];
static unsigned c_direct,c_fallback;
static void pipe_begin(unsigned,unsigned);
static void pipe_end(unsigned);
extern int aa_prepare(Fsr31Bridge*,int,float*,float*);
extern int aa_resolve(ID3D11Texture2D**,float,float,float,float,float,int);
static int aa_live,aa_error;
static unsigned aa_prev,aa_count,aa_shift,aa_busy,aa_timing,aa_begin_shift;
static float aa_x,aa_y,aa_px,aa_py;
static ID3D11Texture2D *atx[10],*aa_base;
static ID3D11UnorderedAccessView *other_z;
static ID3D11ShaderResourceView *other_srv;
static ID3D11ShaderResourceView *asrv[3];
static ID3D11UnorderedAccessView *auav[3];
static ID3D11ComputeShader *ashader;
static unsigned d_pending,d_retry_seq,d_retry_frame,d_retried,d_recovered;
static void d_cancel(void){
    if(!d_pending)return;
    d_pending=0;aa_busy++;aa_prev=aa_active=aa_live=0;
    aa_prepare(lm.bridge,0,&aa_x,&aa_y);
}
static void d_try(void){
    if(!d_pending)return;
    if(!aa_requested||menu_is_open()||!lm.found||lm.dispatched||lm.fail||aa_error||
       sequence!=d_retry_seq||lm.frame!=d_retry_frame){d_cancel();return;}
    d_retried++;
    // Last pre-draw opportunity. Keep the zero-wait path across clock changes.
    unsigned rev=__atomic_load_n(&clock_rev_gpu,__ATOMIC_ACQUIRE);
    u64 deadline=__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE);
    u64 epoch=__atomic_load_n(&target_epoch,__ATOMIC_ACQUIRE);
    u64 now=rt_now_ns();
    int retry=!(rev&1)&&epoch==lm_epoch()&&deadline>now+2000000&&deadline<=now+16683333
        &&rev==__atomic_load_n(&clock_rev_gpu,__ATOMIC_ACQUIRE);
    int ready=aa_prepare(lm.bridge,retry?3:2,&aa_x,&aa_y);
    if(retry&&(epoch!=lm_epoch()||rev!=__atomic_load_n(&clock_rev_gpu,__ATOMIC_ACQUIRE))){
        if(ready<0)aa_error=-11;
        d_cancel();return;
    }
    if(ready!=1){if(ready<0)aa_error=-11;d_cancel();return;}
    d_pending=0;d_recovered++;aa_begin_shift=aa_shift;aa_live=1;
}
static void aa_begin(int warm){
    d_cancel();
    aa_live=0;
    if(!aa_requested||aa_error||(!warm&&menu_is_open())){aa_prev=0;aa_active=0;return;}
    if(!lm_init())return;
    if(!ashader){
        aa_error=-10;aa_base=lm.scene;
        int fmt[]={DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32_UINT,DXGI_FORMAT_R8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT};
        int sr[]={0,8,9},ua[]={1,2,7};
        D3D11_TEXTURE2D_DESC d={3840,2160,1,1,DXGI_FORMAT_R32_FLOAT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,0,0};
        for(int k=0;k<10;k++){
            d.Format=fmt[k];
            if(FAILED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&atx[k])))return;
        }
        for(int k=0;k<3;k++){
            if(FAILED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)atx[sr[k]],NULL,&asrv[k])))return;
            if(FAILED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)atx[ua[k]],NULL,&auav[k])))return;
        }
        if(FAILED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)atx[9],NULL,&other_z)))return;
        if(FAILED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource*)atx[1],NULL,&other_srv)))return;
        if(FAILED(ID3D11Device_CreateComputeShader(dev,aa_shader,sizeof aa_shader,NULL,&ashader)))return;
        if(SUCCEEDED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)atx[0],NULL,&c_history[0]))&&
           SUCCEEDED(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource*)atx[8],NULL,&c_history[1])))
            ID3D11Device_CreateComputeShader(dev,c_fused,sizeof c_fused,NULL,&c_fused_shader);
        aa_error=0;
    }
    int ok=aa_prepare(lm.bridge,1,&aa_x,&aa_y);
    if(ok<0){aa_error=-11;return;}
    if(!ok){
        if(!warm){d_pending=1;d_retry_seq=sequence;d_retry_frame=lm.frame;}
        else aa_prepare(lm.bridge,0,&aa_x,&aa_y);
        return;
    }
    if(warm){aa_prepare(lm.bridge,0,&aa_x,&aa_y);return;}
    aa_begin_shift=aa_shift;aa_live=1;
}
static void aa_start(void){aa_begin(0);}
static void aa_start_warm(void){aa_begin(1);}
static void aa_apply(Surface *z,const Surface *c,Fsr31rConstants p){
    if(!aa_live||!aa_requested||aa_begin_shift==aa_shift)return;
    aa_live=0;
    int reset=(!aa_prev||aa_prev+1!=sequence||!lm.pair.have_history);
    p.viewport[0]=3840;p.viewport[1]=2160;p.viewport[2]=1.f/3840;p.viewport[3]=1.f/2160;
    p.misc[0]=aa_x;p.misc[1]=aa_y;p.misc[2]=aa_px;p.misc[3]=aa_py;p.flags[0]=reset;
    lm.scene=atx[0];
    p.flags[1]=!!fg_state.requested;
    pipe_begin(0,sequence);
    ID3D11RenderTargetView *saved[8]={0};
    ID3D11DepthStencilView *saved_z=NULL;
    ID3D11ShaderResourceView *direct=NULL;
    int detached=0;
    if(c_fused_shader&&c->tex!=atx[0]&&c->tex!=atx[8]){
        ID3D11ShaderResourceView *raw=surface_srv((Surface*)c,0);
        if(raw){
            D3D11_SHADER_RESOURCE_VIEW_DESC view;
            ID3D11ShaderResourceView_GetDesc(raw,&view);
            if(view.Format==DXGI_FORMAT_R8G8B8A8_UNORM&&view.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D&&view.Texture2D.MostDetailedMip==0){
                detached=1;
                ID3D11DeviceContext_OMGetRenderTargets(ctx,8,saved,&saved_z);
                ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);
                ID3D11DeviceContext_CSSetShaderResources(ctx,1,1,&raw);
                ID3D11ShaderResourceView *bound=NULL;
                ID3D11DeviceContext_CSGetShaderResources(ctx,1,1,&bound);
                if(bound==raw)direct=raw;
                if(bound)ID3D11ShaderResourceView_Release(bound);
            }
        }
    }
    if(!direct){
        c_fallback++;
        ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)atx[0],(ID3D11Resource*)c->tex);
    }else c_direct++;
    ID3D11ShaderResourceView *in[]={z->srv,direct?direct:asrv[0],asrv[1],asrv[2]},*ni[4]={0};
    ID3D11UnorderedAccessView *nu[6]={0},*outs[]={auav[0],auav[1],auav[2],lm.uav[0],lm.uav[1],c_history[0]};ID3D11Buffer *nb=NULL;
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource*)lm.cb,0,NULL,&p,0,0);
    ID3D11DeviceContext_CSSetShader(ctx,direct?c_fused_shader:ashader,NULL,0);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx,0,1,&lm.cb);
    ID3D11DeviceContext_CSSetShaderResources(ctx,0,4,in);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,direct?6:5,outs,NULL);
    ID3D11DeviceContext_Dispatch(ctx,480,270,1);
    ID3D11DeviceContext_CSSetShaderResources(ctx,0,4,ni);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,direct?6:5,nu,NULL);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx,0,1,&nb);
    ID3D11DeviceContext_CSSetShader(ctx,NULL,NULL,0);
    if(detached){
        ID3D11DeviceContext_OMSetRenderTargets(ctx,8,saved,saved_z);
        for(int i=0;i<8;i++)if(saved[i])ID3D11RenderTargetView_Release(saved[i]);
        if(saved_z)ID3D11DepthStencilView_Release(saved_z);
    }
    pipe_end(0);
    FcCamera *cam=&lm.evidence.camera;
    int rc=aa_resolve(atx,aa_x,aa_y,cam->near_z,cam->far_z,cam->fov_y,reset);
    if(rc!=1){aa_error=rc;aa_active=0;fprintf(stderr,"[aa] resolve failed %d\n",rc);return;}
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)c->tex,(ID3D11Resource*)atx[3]);
    lm.scene=atx[3];
    ID3D11Texture2D *temp=atx[0];atx[0]=atx[8];atx[8]=temp;
    temp=atx[1];atx[1]=atx[9];atx[9]=temp;
    ID3D11ShaderResourceView *ts=asrv[0];asrv[0]=asrv[1];asrv[1]=ts;
    ts=asrv[2];asrv[2]=other_srv;other_srv=ts;
    ID3D11UnorderedAccessView *tu=auav[0];auav[0]=other_z;other_z=tu;
    tu=c_history[0];c_history[0]=c_history[1];c_history[1]=tu;
    aa_prev=sequence;aa_px=aa_x;aa_py=aa_y;aa_count++;aa_active=1;
}
static void aa_report(void){
    d_cancel();
    if(aa_requested&&lm.frame%300==0)fprintf(stderr,"[d-retry] attempts=%u recovered=%u busy=%u\n",d_retried,d_recovered,aa_busy);
    if(!aa_requested&&aa_prev){aa_prepare(lm.bridge,0,&aa_x,&aa_y);aa_prev=aa_active=0;}
    if(aa_requested&&!(lm.frame%300))fprintf(stderr,"[aa-c] direct=%u fallback=%u\n",c_direct,c_fallback);
    if(!(lm.frame%300))fprintf(stderr,"[aa] frame=%u request=%d active=%d count=%u shift=%u busy=%u error=%d timing=%u\n",lm.frame,aa_requested,aa_active,aa_count,aa_shift,aa_busy,aa_error,aa_timing);
}
