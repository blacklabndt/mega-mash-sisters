cbuffer Params : register(b0) {
 float4 R0,R1,R2,R3,Viewport,Ndc,J;
 uint4 Flags;
};
Texture2D<float> Z:register(t0);
Texture2D<float4> Col:register(t1);
Texture2D<float4> Prev:register(t2);
Texture2D<float> PZ:register(t3);
RWTexture2D<float> OutZ:register(u0);
RWTexture2D<float2> Velocity:register(u1);
RWTexture2D<unorm float> Reactive:register(u2);
RWTexture2D<float2> FgMotion:register(u3);
RWTexture2D<float> FgDepth:register(u4);
float2 cam(int2 p,float z){
 float2 uv=(float2(p)+.5+J.xy)*Viewport.zw;
 float4 v=float4(uv.x*2-1,(1-2*uv.y)*Ndc.z,z*Ndc.x+Ndc.y,1);
 float w=dot(R3,v);
 float2 q=float2(dot(R0,v),-Ndc.z*dot(R1,v))*(.5/max(w,1.e-6))+.5;
 return w>0?clamp((q-uv)*Viewport.xy,-256.,256.):0;
}
float delta(float3 a,float3 b){return dot(abs(a-b),float3(.25,.5,.25));}
groupshared float score[64];
groupshared int2 best;
groupshared uint rowWinner[8];
#ifdef C_FUSED
RWTexture2D<unorm float4> ColorHistory:register(u5);
#endif
[numthreads(8,8,1)]
void CSMain(uint3 tid:SV_DispatchThreadID,uint n:SV_GroupIndex,uint3 g:SV_GroupID){
 int2 p=tid.xy;
 float z=Z[p];OutZ[p]=z;
#ifdef C_FUSED
 ColorHistory[p]=Col[p];
#endif
 if(Flags.x){Velocity[p]=0;Reactive[p]=1;if(Flags.y&&all((p&1)==0)){FgMotion[p/2]=0;FgDepth[p/2]=z;}return;}
 float2 motion=cam(p,z);
 float2 j=J.xy-J.zw;
 int2 q=p+int2(round(motion+j));
 float3 rgb=Col[p].rgb;
 float diff=delta(rgb,Prev[q].rgb);
 int2 center=int2(g.xy)*8+4;
 int2 base=int2(round(cam(center,Z[center])+j));
 score[n]=diff;
 GroupMemoryBarrierWithGroupSync();
 if(n==0){
  float sum=0;[unroll]for(int i=0;i<64;i+=4)sum+=score[i];
  best=sum>.7?int2(1,1):0;
 }
 GroupMemoryBarrierWithGroupSync();
 float depthError=abs(z-PZ[q]);
 if(best.x){
  GroupMemoryBarrierWithGroupSync();
  int2 shift=base;
  [unroll]for(int stageIndex=0;stageIndex<2;stageIndex++){
   int2 candidate=shift+(int2(n&7,n>>3)-4)*(stageIndex==0?6:1);
   float cost=0;
   [unroll]for(int i=0;i<5;i++){
    int2 a=center+(i==4?int2(0,0):int2((i&1)*5-3,(i>>1)*5-3));
    int2 b=a+candidate;
    cost+=delta(Col[a].rgb,Prev[b].rgb)+min(.4,abs(Z[a]-PZ[b])*250);
   }
   score[n]=cost+.002*length(float2(candidate-base));
   GroupMemoryBarrierWithGroupSync();
   if(n<8){
    uint w=36;
    [unroll]for(uint i=0;i<8;i++){
     uint idx=n*8+i;
     if(score[idx]<score[w])w=idx;
    }
    rowWinner[n]=w;
   }
   GroupMemoryBarrierWithGroupSync();
   if(n==0){
    uint k=36;
    [unroll]for(uint i=0;i<8;i++){
     uint idx=rowWinner[i];
     if(score[idx]<score[k])k=idx;
    }
    best=shift+(int2(k&7,k>>3)-4)*(stageIndex==0?6:1);
   }
   GroupMemoryBarrierWithGroupSync();
   shift=best;
   GroupMemoryBarrierWithGroupSync();
  }
  int2 b=p+shift;
  float d=delta(rgb,Prev[b].rgb);
  float testDepth=abs(z-PZ[b]);
  if(d+.04<diff&&d<.12&&testDepth<.002){depthError=testDepth;motion=float2(shift)-j;diff=d;q=b;}
 }
 bool invalid=any(q<0)||any(q>=int2(3840,2160));
 Velocity[p]=invalid?0:motion;
 if(Flags.y&&all((p&1)==0)){FgMotion[p/2]=invalid?0:motion*.5;FgDepth[p/2]=z;}
 Reactive[p]=invalid?1:max(saturate((depthError-.0002)*800),saturate((diff-.17)*3));
}

