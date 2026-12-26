/* PS5 frame generation: the renderer's lock, as the vsync thread needs it. Included by gpu_d3d11.c only, before leave().
 *
 * The generated picture is presented by the vsync thread with the renderer's lock, which the GPU thread takes and leaves
 * for every draw and could take again before the vsync thread wakes: while that one waits (mid_waiter), the GPU thread
 * gives way once for each picture, up to 0.2 ms. The functions without `static` are the bridge's (its queue worker's times). */
#ifndef PS5_FG_LOCK_H
#define PS5_FG_LOCK_H
static const char *blocked_section,*blocked_stage;   /* what held the lock longest while the vsync thread waited */
static u64 blocked_duration,blocked_stage_ns;
static unsigned blocked_count;
unsigned long long qp_clock(void){return rt_clock_ns();}
void qp_yield(void){SwitchToThread();}
typedef struct {unsigned id,path;u64 flush,lock,submit,release;} QTiming;
static QTiming qp_pending[2];
static unsigned qp_have;
void qp_record(unsigned id,unsigned path,u64 flush,u64 lock_ns,u64 submit,u64 release){
 if(id%31)return;
 qp_pending[path!=0]=(QTiming){id,path,flush,lock_ns,submit,release};
 qp_have|=1u<<(path!=0);
}
static unsigned qp_count,qp_timeout,qp_ticket,qp_served;
static unsigned mid_waiter;
static unsigned real_waiter;   /* the vsync thread waits for the lock with one of the game's pictures (d3d11_present) */
static void fg_lock_held(u64 elapsed){   /* (the outermost leave, lock held) */
    if(!__atomic_load_n(&mid_waiter,__ATOMIC_ACQUIRE))return;
    ++blocked_count;
    if(elapsed>blocked_duration){blocked_duration=elapsed;blocked_section=cost_held_by;cost_step("unlock");blocked_stage=section_worst;blocked_stage_ns=section_max;}
}
static unsigned fg_lock_times(QTiming out[2]){   /* (the outermost leave, lock held) the times to report */
    unsigned mask=qp_have;
    if(mask){memcpy(out,qp_pending,sizeof qp_pending);qp_have=0;}
    return mask;
}
static void fg_lock_left(unsigned mask,const QTiming times[2]){   /* (the lock just released) */
    if(__atomic_load_n(&mid_waiter,__ATOMIC_ACQUIRE)){
        unsigned token=__atomic_load_n(&qp_ticket,__ATOMIC_ACQUIRE);
        if(token&&__atomic_exchange_n(&qp_served,token,__ATOMIC_ACQ_REL)!=token){
            __atomic_add_fetch(&qp_count,1,__ATOMIC_RELAXED);
            u64 start=rt_clock_ns();
            for(unsigned k=0;k<64&&__atomic_load_n(&mid_waiter,__ATOMIC_ACQUIRE)
                &&token==__atomic_load_n(&qp_ticket,__ATOMIC_ACQUIRE);k++){
                if(rt_clock_ns()-start>=200000)break;
                SwitchToThread();
            }
            if(__atomic_load_n(&mid_waiter,__ATOMIC_ACQUIRE)&&token==__atomic_load_n(&qp_ticket,__ATOMIC_ACQUIRE))
                __atomic_add_fetch(&qp_timeout,1,__ATOMIC_RELAXED);
        }
    }
    for(unsigned i=0;mask&&i<2;i++)if(mask&(1u<<i)){
        QTiming t=times[i];
        static __thread unsigned series_n[2];
        static __thread unsigned series_samples[2][128];
        unsigned path=t.path!=0;
        unsigned *ring=series_samples[path], *n=&series_n[path];
        ring[(*n)++]=(unsigned)(t.lock/1000);
        if(*n==128){
            for(unsigned x=1;x<128;x++){
                unsigned key=ring[x],k=x;
                while(k&&ring[k-1]>key){ring[k]=ring[k-1];k--;}
                ring[k]=key;
            }
            *n=0;
            fprintf(stderr,"[queue-block] id=%u path=%u samples=128 p50_us=%u p90_us=%u p99_us=%u\n",t.id,t.path,ring[63],ring[115],ring[126]);
        }
    }
}
#endif
