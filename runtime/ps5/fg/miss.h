// SPDX-License-Identifier: GPL-3.0-or-later
/* PS5 frame generation: by how much the generated pictures miss. Included by layer.h only. Everything here runs with the
 * renderer's lock held. Counters only; every 300 presented frames, for the frames since the last line:
 *
 * [miss-hist] jobs, age: the interpolation's jobs by the time from their dispatch until they were seen ended, in ms
 *                        (<8 <10 <12 <13 <14 <15 <16 <17 <18 <20 more)
 *             left:      the same jobs by what was left then until the generated picture's time
 *                        (late by more than 4, by 2 to 4, by 0 to 2; left 0 to 2, 2 to 4, 4 to 8, more)
 *             busy, over: the frames given up because the job before still ran, and how much longer it ran
 *                        (<0.25 <0.5 <1 <2 <4 more)
 *             late, by:  the generated pictures that came too late to be shown, by the time after theirs (<3 <4 <5 <6 <8 more)
 *             real:      the game's pictures by when their Present returned after the refresh (<1 <2 <3 <4 <6 <8 more)
 *             polls, poll_us: the looks at a running job, and what they took in all; coarse: ends seen more than 0.5 ms
 *                        after the look before (the draw thread had nothing to draw meanwhile), so known only as "at most"
 * [fg-start]  once per start (no job for 2 s before), at the 60th job: where in the refresh the first frame was finished,
 *             and the means over the 60: that, the time left at the dispatch, the job's age when seen ended
 *
 * SSBU_FG_BUSY_WAIT=<microseconds, up to 4000; 2000 without it, 0 turns it off>: without the delay buffer, wait that long for
 * the job before instead of giving the frame up at once ([busy-wait]). */
#ifndef PS5_FG_MISS_H
#define PS5_FG_MISS_H
#define MISS_REFRESH 16683333ull
#define MISS_TO_REAL 7416667ull   /* from the generated picture's time to the next refresh (gpu_display.c: half a refresh less 0.925 ms) */
enum { MISS_AGE=11,MISS_LEFT=7,MISS_OVER=6,MISS_BY=6,MISS_REAL=7 };
static struct {
    unsigned jobs,age[MISS_AGE],left[MISS_LEFT],busy,over[MISS_OVER],late,by[MISS_BY],real[MISS_REAL],polls,coarse;
    u64 poll_ns;
} miss_now;
static struct { u64 at,aim,given_up,looked; int running; } miss_job;
static struct { unsigned n,serial,seen; u64 last,first,phase,slack,age; } miss_start;
static void pace_loop(void);   /* ([pace-check], below) */

static unsigned miss_bin(const short *edges,unsigned n,long long ns){   /* (edges in 1/100 ms) */
    unsigned i=0;
    while(i<n&&ns>=(long long)edges[i]*10000)i++;
    return i;
}
static u64 miss_phase(u64 at){   /* how long after a refresh; 0: not known */
    u64 target=__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE);
    return target?(at+64*MISS_REFRESH-(target+MISS_TO_REAL))%MISS_REFRESH:0;
}
static void miss_ended(u64 now){
    static const short ages[]={800,1000,1200,1300,1400,1500,1600,1700,1800,2000},lefts[]={-400,-200,0,200,400,800},overs[]={25,50,100,200,400};
    if(!miss_job.running)return;
    miss_job.running=0;
    u64 age=now-miss_job.at;
    miss_now.jobs++;
    miss_now.age[miss_bin(ages,MISS_AGE-1,(long long)age)]++;
    if(miss_job.aim)miss_now.left[miss_bin(lefts,MISS_LEFT-1,(long long)miss_job.aim-(long long)now)]++;
    if(miss_job.given_up)miss_now.over[miss_bin(overs,MISS_OVER-1,(long long)(now-miss_job.given_up))]++;
    miss_now.coarse+=now-miss_job.looked>500000;
    if(miss_start.n&&miss_start.n<=60){miss_start.age+=age;miss_start.seen++;}
}
/* (each draw) looks at most every 0.1 ms, and not in a job's first 6 ms. The wait with no time given only takes the end of a
 * job earlier than lm_finish would: nothing else is sent until then. */
static void miss_poll(void){
    if(!miss_job.running)return;
    u64 now=rt_now_ns();
    if(now-miss_job.at<6000000||now-miss_job.looked<100000)return;
    int idle=fsr31b_wait(lm.bridge,0);
    u64 after=rt_now_ns();
    miss_now.polls++;miss_now.poll_ns+=after-now;
    diag_note("fg-miss",after-now);
    if(idle==1)miss_ended(now);
    miss_job.looked=now;
}
static void miss_gave_up(u64 now){miss_now.busy++;miss_job.given_up=now;miss_job.looked=now;}
static void miss_sent(unsigned serial,u64 finished,u64 now,long long slack,u64 aim){   /* (a job is on its way) */
    if(!miss_start.last||now-miss_start.last>2000000000ull){
        memset(&miss_start,0,sizeof miss_start);
        miss_start.serial=serial;miss_start.first=miss_phase(finished);
    }
    miss_start.last=now;
    if(miss_start.n<60){miss_start.phase+=miss_phase(finished);miss_start.slack+=slack>0?(u64)slack:0;}
    if(miss_start.n<=60&&++miss_start.n==61){
        unsigned seen=miss_start.seen?miss_start.seen:1;
        fprintf(stderr,"[fg-start] frame=%u serial=%u first_phase_us=%llu phase_us=%llu left_us=%llu age_us=%llu ended=%u lead_us=%u buffered=%d\n",lm.frame,miss_start.serial,
            (unsigned long long)(miss_start.first/1000),(unsigned long long)(miss_start.phase/60000),(unsigned long long)(miss_start.slack/60000),
            (unsigned long long)(miss_start.age/seen/1000),miss_start.seen,lm_wake_offset(),lag_active);
    }
    miss_job.at=miss_job.looked=now;miss_job.aim=aim;miss_job.given_up=0;miss_job.running=1;
    pace_loop();
}
static void miss_late(u64 after){   /* (vsync thread) */
    static const short edges[]={300,400,500,600,800};
    miss_now.late++;miss_now.by[miss_bin(edges,MISS_BY-1,(long long)after)]++;
}
static void miss_real(u64 now){   /* (vsync thread) */
    static const short edges[]={100,200,300,400,600,800};
    if(__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE))miss_now.real[miss_bin(edges,MISS_REAL-1,(long long)miss_phase(now))]++;
}

static unsigned busy_tried,busy_ok,busy_gave,busy_no_room;
static u64 busy_sum,busy_max;
static u64 busy_wait_ns(void){
    static long long ns=-1;
    if(ns<0){
        const char *v=getenv("SSBU_FG_BUSY_WAIT");
        long long us=v&&*v?atoi(v):2000;
        ns=(us<0?0:us>4000?4000:us)*1000;
        fprintf(stderr,"[busy-wait] up to %lld us%s\n",ns/1000,ns?"":" (off)");
    }
    return (u64)ns;
}
/* Waits for the job before; fsr31b_wait's answer. The game's picture is never held past its refresh by it:
 *  - it ends while the new job still has its usual time (5.75 ms, d_budget's most, and 0.5 ms) before the generated
 *    picture's time, and this frame's own refresh is 7.4 ms after that one: at least 13.6 ms are left for it;
 *  - it ends 1 ms before any refresh, whichever picture is shown there;
 *  - it ends at the next look when the vsync thread waits for the lock, for either picture.
 * Without a known place in the queue it does not wait. What is drawn so far is sent first, so that the GPU has it meanwhile. */
static int busy_wait(u64 guest){
    u64 most=busy_wait_ns();
    if(!most||lag_active)return 0;
    unsigned rev=__atomic_load_n(&clock_rev_gpu,__ATOMIC_ACQUIRE),snap=0;
    u64 phase=__atomic_load_n(&target_ns,__ATOMIC_ACQUIRE),anchor=__atomic_load_n(&target_epoch,__ATOMIC_ACQUIRE),epoch=0;
    int pos=lm_position(guest,&epoch,&snap);
    u64 begun=rt_now_ns();
    if((rev&1)||rev!=__atomic_load_n(&clock_rev_gpu,__ATOMIC_SEQ_CST)||!phase||pos<0||pos>1||epoch<anchor||epoch-anchor>1){busy_no_room++;return 0;}
    u64 until=phase+(epoch-anchor+(u64)pos)*MISS_REFRESH-6250000;
    u64 refresh=begun+MISS_REFRESH-miss_phase(begun)-1000000;
    if(until>refresh)until=refresh;
    if(until>begun+most)until=begun+most;
    if(until<=begun+50000){busy_no_room++;return 0;}
    busy_tried++;
    ID3D11DeviceContext_Flush(ctx);
    int busy=0,gave=0;
    u64 now=begun;
    while(!busy&&now<until&&!(gave=__atomic_load_n(&mid_waiter,__ATOMIC_ACQUIRE)||__atomic_load_n(&real_waiter,__ATOMIC_ACQUIRE))){
        SwitchToThread();
        busy=fsr31b_wait(lm.bridge,0);
        now=rt_now_ns();
    }
    busy_ok+=busy==1;busy_gave+=busy!=1&&gave;
    busy_sum+=now-begun;if(now-begun>busy_max)busy_max=now-begun;
    return busy;
}

/* What a slow stretch looks like from outside, each part against work that never changes:
 *
 * [pace-check] cpu_ns: the same small loop on the draw thread, every 16th job (the least, the mean): the processor's clock
 *              gpu_us: the mean GPU time of the depth and motion reduction ([pipe] k=1), and of the interpolation: the GPU's clock
 *              real, gen: the Present calls of the game's and of the generated pictures by how long they held the renderer's
 *                         lock (<0.5 <1 <2 <4 <8 more, in ms), their sum and the longest
 *              start_off: the game's Present calls begun more than 1 ms off a refresh's distance (or two's...) from the one
 *                         before, and the worst: the refresh wait's own unrest
 *              sent: the interpolation's and the AA's jobs handed to the queue's thread, how long until it sent them (mean,
 *                    longest, over 1 and over 4 ms). That thread also sends the pictures, and waits there for a free image */
extern void fsr31b_submits(struct Fsr31Bridge *b,unsigned long long out[7]);
enum { PACE_BINS=6 };
static struct { unsigned bins[PACE_BINS]; u64 sum,max; } pace_present[2];
static struct { unsigned n,off; u64 least,sum,worst,before; } pace_now;
static void pace_loop(void){   /* (draw thread; some 5 us) */
    static unsigned turn;
    if(turn++%16)return;
    u64 x=turn|1,t0=rt_now_ns();
    for(int i=0;i<4096;i++){x=x*0x5851f42d4c957f2dull+1;__asm__ volatile("":"+r"(x));}
    u64 t=rt_now_ns()-t0;
    if(!pace_now.n||t<pace_now.least)pace_now.least=t;
    pace_now.sum+=t;pace_now.n++;
}
static void pace_presented(int gen,u64 begun,u64 ended){   /* (vsync thread) */
    static const short edges[]={50,100,200,400,800};
    u64 t=ended-begun;
    pace_present[gen].bins[miss_bin(edges,PACE_BINS-1,(long long)t)]++;
    pace_present[gen].sum+=t;if(t>pace_present[gen].max)pace_present[gen].max=t;
    if(gen)return;
    if(pace_now.before&&begun>pace_now.before&&begun-pace_now.before<200000000){
        u64 over=(begun-pace_now.before)%MISS_REFRESH;
        if(over>MISS_REFRESH/2)over=MISS_REFRESH-over;
        pace_now.off+=over>1000000;if(over>pace_now.worst)pace_now.worst=over;
    }
    pace_now.before=begun;
}
static void pace_report(void){
    unsigned long long s[7];
    const unsigned *r=pace_present[0].bins,*g=pace_present[1].bins;
    fsr31b_submits(lm.bridge,s);
    fprintf(stderr,"[pace-check] frame=%u cpu_ns=%llu,%llu gpu_us=%llu,%llu real=%u,%u,%u,%u,%u,%u real_us=%llu,%llu gen=%u,%u,%u,%u,%u,%u gen_us=%llu,%llu start_off=%u,%llu sent=%llu sent_us=%llu,%llu over=%llu,%llu\n",
        lm.frame,(unsigned long long)pace_now.least,(unsigned long long)(pace_now.n?pace_now.sum/pace_now.n:0),
        (unsigned long long)(pipe_fixed_n?pipe_fixed_us/pipe_fixed_n:0),s[5]/1000,
        r[0],r[1],r[2],r[3],r[4],r[5],(unsigned long long)(pace_present[0].sum/1000),(unsigned long long)(pace_present[0].max/1000),
        g[0],g[1],g[2],g[3],g[4],g[5],(unsigned long long)(pace_present[1].sum/1000),(unsigned long long)(pace_present[1].max/1000),
        pace_now.off,(unsigned long long)(pace_now.worst/1000),s[0],s[0]?s[1]/s[0]/1000:0,s[2]/1000,s[3],s[4]);
    memset(pace_present,0,sizeof pace_present);
    pace_now.n=pace_now.off=0;pace_now.least=pace_now.sum=pace_now.worst=0;
    pipe_fixed_us=0;pipe_fixed_n=0;
}

static void miss_report(void){   /* (each present) */
    if(lm.frame%300||!fg_state.requested)return;
    pace_report();
    const unsigned *a=miss_now.age,*l=miss_now.left,*o=miss_now.over,*b=miss_now.by,*r=miss_now.real;
    fprintf(stderr,"[miss-hist] frame=%u jobs=%u age=%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u left=%u,%u,%u,%u,%u,%u,%u busy=%u over=%u,%u,%u,%u,%u,%u late=%u by=%u,%u,%u,%u,%u,%u real=%u,%u,%u,%u,%u,%u,%u polls=%u poll_us=%llu coarse=%u\n",
        lm.frame,miss_now.jobs,a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8],a[9],a[10],l[0],l[1],l[2],l[3],l[4],l[5],l[6],
        miss_now.busy,o[0],o[1],o[2],o[3],o[4],o[5],miss_now.late,b[0],b[1],b[2],b[3],b[4],b[5],r[0],r[1],r[2],r[3],r[4],r[5],r[6],
        miss_now.polls,(unsigned long long)(miss_now.poll_ns/1000),miss_now.coarse);
    memset(&miss_now,0,sizeof miss_now);
    if(busy_wait_ns())fprintf(stderr,"[busy-wait] frame=%u tried=%u ok=%u gave_way=%u no_room=%u sum_us=%llu max_us=%llu\n",lm.frame,busy_tried,busy_ok,busy_gave,busy_no_room,
        (unsigned long long)(busy_sum/1000),(unsigned long long)(busy_max/1000));
}
#endif
