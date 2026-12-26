/* PS5 (PS5_PARAMS_RING): the per-draw constants written one after another into a ring, bound at their offset, instead of a
 * whole new constant buffer for every draw that changes them (the old port's AC36). Included by gpu_d3d11.c only, after
 * params_known. Falls back to the one buffer when the device has no constant buffer offsets. [ring36] every 600 pictures. */
enum { stride36=(sizeof(DrawParams)+255)&~255, slots36=65536/stride36 };
_Static_assert(slots36>=2 && sizeof(DrawParams)%16==0,"unexpected draw parameters");
static ID3D11DeviceContext1 *context36;
static ID3D11Buffer *buffer36;
static unsigned next36,offset36,uploads36,wraps36,fallback36,checks36,mismatch36;
static int enabled36=-1;
static int setup36(void){
    static const GUID iid={0xbb2c6faa,0xb5fb,0x4082,{0x8e,0x6b,0x38,0x8b,0x8c,0xfa,0x90,0xe1}};
    D3D11_FEATURE_DATA_D3D11_OPTIONS o={0};
    if(FAILED(ID3D11Device_CheckFeatureSupport(dev,D3D11_FEATURE_D3D11_OPTIONS,&o,sizeof o))||
       !o.ConstantBufferOffsetting||!o.MapNoOverwriteOnDynamicConstantBuffer)return 0;
    if(FAILED(ID3D11DeviceContext_QueryInterface(ctx,&iid,(void**)&context36)))return 0;
    D3D11_BUFFER_DESC desc={stride36*slots36,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
    if(FAILED(ID3D11Device_CreateBuffer(dev,&desc,NULL,&buffer36))){
        ID3D11DeviceContext1_Release(context36);context36=NULL;return 0;
    }
    return 1;
}
static int write36(const DrawParams *params){
    D3D11_MAPPED_SUBRESOURCE m;
    unsigned i=next36;
    D3D11_MAP how=i?D3D11_MAP_WRITE_NO_OVERWRITE:D3D11_MAP_WRITE_DISCARD;
    if(FAILED(UPLOAD_MAP(buffer36,how,&m,"params",stride36*slots36)))return 0;
    unsigned char *dst=(unsigned char*)m.pData+i*stride36;
    memcpy(dst,params,sizeof *params);
    memset(dst+sizeof *params,0,stride36-sizeof *params);
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource*)buffer36,0);
    offset36=i*stride36/16;
    next36=i+1==slots36?0:i+1;
    uploads36++;wraps36+=!i;
    return 1;
}
static void bind36(void){
    UINT first=offset36,num=stride36/16;
    ID3D11DeviceContext1_VSSetConstantBuffers1(context36,0,1,&buffer36,&first,&num);
    ID3D11DeviceContext1_PSSetConstantBuffers1(context36,0,1,&buffer36,&first,&num);
    if((uploads36%4093)==1){
        ID3D11Buffer *v=NULL,*p=NULL;UINT a=0,b=0,c=0,d=0;
        ID3D11DeviceContext1_VSGetConstantBuffers1(context36,0,1,&v,&a,&b);
        ID3D11DeviceContext1_PSGetConstantBuffers1(context36,0,1,&p,&c,&d);
        checks36++;
        mismatch36+=v!=buffer36||p!=buffer36||a!=first||c!=first||b!=num||d!=num;
        if(v)ID3D11Buffer_Release(v);
        if(p)ID3D11Buffer_Release(p);
    }
}
static void report36(unsigned frame){
    fprintf(stderr,"[ring36] frame=%u enabled=%d stride=%u slots=%u uploads=%u wraps=%u fallback=%u checks=%u mismatch=%u\n",frame,enabled36,stride36,slots36,uploads36,wraps36,fallback36,checks36,mismatch36);
}
/* 1: the draw's constants are written and bound */
static int params_ring(const DrawParams *params){
    if(enabled36<0)enabled36=setup36();
    if(!enabled36)return 0;
    int changed=!params_known||memcmp(&params_written,params,sizeof *params);
    if(changed){
        if(!write36(params)){enabled36=0;++fallback36;cur.fixed_set=0;params_known=0;return 0;}
        params_written=*params;params_known=1;
    }else gfx_stat_reused++;
    if(changed||!cur.fixed_set)bind36();
    if(!cur.fixed_set){ID3D11DeviceContext_IASetInputLayout(ctx,NULL);cur.fixed_set=1;}
    return 1;
}
