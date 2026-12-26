/* PS5 frame generation: the event trace (the old port's TRACE37 / TRACE42), and what the bridge's objects ask of it.
 * Included by gpu_d3d11.c only, before cost_step. Without PS5_TRACE every function is there and does nothing.
 *
 * With it: 64-byte records in a ring, written from the 1500th frame on, saved to ac42-trace.bin beside the data folder in
 * chunks by a thread of its own, at a load (a gap of over 0.4 s) once 12000 frames were shown. Kinds as before; the pool's (3, 4) are 0. */
#ifndef PS5_FG_TRACE_H
#define PS5_FG_TRACE_H
unsigned pick37(unsigned mask);     /* the frame number, 0: this kind of event is not traced */
unsigned sample37(unsigned mask);   /* the same, one frame in 97 */
void event37(unsigned f,unsigned k,unsigned id,u64 a,u64 b,u64 c,u64 d,u64 e);
u64 clock42(void);
void start42(unsigned id,u64 submit,u64 pick);   /* (gpu_queue.c, around each submission) */
void end42(void);
extern unsigned latest42(void);                  /* (ipc_vi.c) the last picture queued */
#ifndef PS5_TRACE
unsigned pick37(unsigned mask){(void)mask;return 0;}
unsigned sample37(unsigned mask){(void)mask;return 0;}
void event37(unsigned f,unsigned k,unsigned id,u64 a,u64 b,u64 c,u64 d,u64 e){(void)f;(void)k;(void)id;(void)a;(void)b;(void)c;(void)d;(void)e;}
u64 clock42(void){return 0;}
void start42(unsigned id,u64 submit,u64 pick){(void)id;(void)submit;(void)pick;}
void end42(void){}
#define TRACE_STAGE(name,ns) ((void)0)
#define TRACE_JOB(field) ((void)0)
#define TRACE_FRAME(f,now,delta) ((void)0)
#else
// Single writer for frame counters under the existing renderer lock.
// Multi-writer event slots are immutable after release publication.
#define M37 63u /* callback=1 wait=2 stages=4 pool=8 phase=16 spans=32 */
static unsigned mask37,frame37,idx37,drain37,lost37,sampled37;
static u64 stage37[6];
typedef struct {unsigned done,f,k,id,tid;u64 a,b,c,d,e;} Rec37;
_Static_assert(sizeof(Rec37)==64,"trace ABI");
enum { CAP42=524288 };
static Rec37 records37[CAP42];
static unsigned released42,failed42;
unsigned pick37(unsigned mask){
 return (__atomic_load_n(&mask37,__ATOMIC_RELAXED)&mask)?__atomic_load_n(&frame37,__ATOMIC_RELAXED):0;
}
unsigned sample37(unsigned mask){
 unsigned f=pick37(mask);return f&&f%97==0?f:0;
}
void event37(unsigned f,unsigned k,unsigned id,u64 a,u64 b,u64 c,u64 d,u64 e){
 if(!f)return;
 unsigned i=__atomic_fetch_add(&idx37,1,__ATOMIC_RELAXED);
 if(i-__atomic_load_n(&released42,__ATOMIC_ACQUIRE)>=CAP42){__atomic_fetch_add(&lost37,1,__ATOMIC_RELAXED);return;}
 Rec37 *r=records37+(i%CAP42);
 r->tid=GetCurrentThreadId();r->f=f;r->k=k;r->id=id;r->a=a;r->b=b;r->c=c;r->d=d;r->e=e;
 __atomic_store_n(&r->done,1,__ATOMIC_RELEASE);
}
static void stage_add37(const char *name,u64 ns){
 if(!name)return;
 unsigned i=!strcmp(name,"streams")?0:!strcmp(name,"params")?1:!strcmp(name,"shaders")?2:!strcmp(name,"binding37")?3:!strcmp(name,"state")?4:5;
 stage37[i]+=ns;
}
extern void scan_start37(void);   /* (bridge/cs37.cpp: the thread that watches the output's flips) */
static unsigned busy54,stop54,frame54;
static DWORD WINAPI write54(void *unused){
 (void)unused;
 static char path[1100];
 snprintf(path,sizeof path,"%s/../ac42-trace.bin",rt_data_dir);
 unsigned stop=stop54,from=drain37;u64 begin=rt_clock_ns(),worst=0;
 FILE *file=fopen(path,drain37?"ab":"wb");
 int err=!file;
 while(!err&&drain37<stop){
  unsigned at=drain37%CAP42,n=stop-drain37;
  if(n>CAP42-at)n=CAP42-at;
  if(n>4096)n=4096;
  u64 t0=rt_clock_ns();
  if(fwrite(records37+at,sizeof(Rec37),n,file)!=n||fflush(file)){err=1;break;}
  u64 took=rt_clock_ns()-t0;if(took>worst)worst=took;
  for(unsigned i=0;i<n;i++)__atomic_store_n(&records37[at+i].done,0,__ATOMIC_RELAXED);
  drain37+=n;
  __atomic_store_n(&released42,drain37,__ATOMIC_RELEASE);
  Sleep(1);
 }
 if(file&&fclose(file))err=1;
 if(err)failed42=1;
 fprintf(stderr,"[write37] frame=%u bytes=%u error=%d us=%llu\n",frame54,(unsigned)sizeof(Rec37),err,(unsigned long long)((rt_clock_ns()-begin)/1000));
 fprintf(stderr,"[write54] frame=%u records=%u max_chunk_us=%llu (off the presenting thread)\n",frame54,drain37-from,(unsigned long long)(worst/1000));
 fprintf(stderr,"[batch37] frame=%u mask=%u count=%u drained=%u lost=%u\n",frame54,mask37,__atomic_load_n(&idx37,__ATOMIC_RELAXED),drain37,__atomic_load_n(&lost37,__ATOMIC_RELAXED));
 __atomic_store_n(&busy54,0,__ATOMIC_RELEASE);
 return 0;
}
static void batch37(unsigned f,u64 now,u64 delta){   /* (once a real frame, after its Present) */
 static u64 prior;static unsigned last,started;
 unsigned prev=pick37(~0u);
 if(prev&&prev%97==0){
  event37(prev,1,0,prior,now,delta,stage37[5],0);
  if(M37&4)event37(prev,2,0,stage37[0],stage37[1],stage37[2],stage37[3],stage37[4]);
  memset(stage37,0,sizeof stage37);
 }
 prior=now;
 if(f>=1500&&!started){started=1;__atomic_store_n(&mask37,M37,__ATOMIC_RELEASE);if(M37&16)scan_start37();}
 __atomic_store_n(&frame37,f+1,__ATOMIC_RELEASE);
 sampled37=sample37(12);
 if(f>12000&&delta>400000000&&f-last>10500&&!failed42&&!__atomic_load_n(&busy54,__ATOMIC_ACQUIRE)){
  last=f;
  unsigned n=__atomic_load_n(&idx37,__ATOMIC_ACQUIRE);
  unsigned stop=drain37;
  while(stop<n&&stop-drain37<CAP42&&__atomic_load_n(&records37[stop%CAP42].done,__ATOMIC_ACQUIRE))stop++;
  stop54=stop;frame54=f;
  __atomic_store_n(&busy54,1,__ATOMIC_RELEASE);
  HANDLE thread54=CreateThread(NULL,0,write54,NULL,0,NULL);
  if(thread54)CloseHandle(thread54);
  else {__atomic_store_n(&busy54,0,__ATOMIC_RELEASE);fprintf(stderr,"[write54] no thread: trace not written\n");}
 }
}
static __thread struct JobTrace42 {
 unsigned id;
 u64 submit,pick,request,locked,gfx,gfxlocked,first;
} jt42;
u64 clock42(void){return rt_now_ns();}
void start42(unsigned id,u64 submit,u64 pick){
 jt42=(struct JobTrace42){id,submit,pick,0,0,0,0,0};
}
void end42(void){
 u64 end=rt_now_ns();
 unsigned f=pick37(1);
 if(f){
   event37(f,156,jt42.id,jt42.submit,jt42.pick,jt42.request,jt42.locked,jt42.first);
   event37(f,157,jt42.id,jt42.gfx,jt42.gfxlocked,end,0,0);
 }
 jt42.id=0;
}
#define TRACE_STAGE(name,ns) do{if(sampled37&&(M37&4))stage_add37(name,ns);}while(0)
#define TRACE_JOB(field) do{if(jt42.id&&!jt42.field)jt42.field=rt_now_ns();}while(0)
#define TRACE_FRAME(f,now,delta) batch37(f,now,delta)
#endif
#endif
