// One terminal event per generated serial. All slot access under the render lock.
typedef struct {
 unsigned id,frame,prior,tries,seen;
 u64 made,pub,aim,probe,locked,queued,ret,call;
 long long budget;
 const char *why;
} TracePair;
static TracePair traces[3];
static u64 empty_probe;
static u64 last_probe,last_locked,last_queue,last_head,last_aim;
static unsigned probes,finished_pairs;
static long long del_us(u64 a,u64 b){return a&&b?((long long)a-(long long)b)/1000:-999999;}
static void done_pair(LmSlot *r,const char *reason){
 TracePair *q=&traces[r-slots_fg];
 if(!q->id)return;
#if defined(FG_COUNTERS_ONLY)
 ++finished_pairs;
 (void)reason;
#else
 const char *why=q->why?q->why:reason;
 if(!q->why&&q->pub&&reason[0]=='R'){
    u64 ep=__atomic_load_n(&empty_probe,__ATOMIC_ACQUIRE);
    if(ep>=q->pub&&ep>last_probe)why="empty";
    else if(q->seen==probes)why="no_probe";
    else if(!last_head)why="empty";
    else if(last_head!=r->guest)why="other_head";
    else if(last_locked<q->pub)why="published_after_check";
    else why="unchecked";
 }
 u64 now=rt_now_ns(),mid=q->probe?q->probe:last_probe,aim=q->probe?q->aim:last_aim;
 fprintf(stderr,"[pair] %u %u %u %s %u %u %u %lld %lld %lld %lld %lld %lld %lld %lld %lld %lld\n",
 ++finished_pairs,q->id,q->frame,why,q->prior,prev_real,q->tries,q->budget,
 del_us(q->pub,q->made),del_us(q->pub,aim),del_us(mid,aim),
 del_us(q->probe?q->locked:last_locked,mid),del_us(q->probe?q->queued:last_queue,aim),
 del_us(now,aim),del_us(now,q->made),del_us(q->call,q->ret),del_us(now,q->call));
#endif
 *q=(TracePair){0};
}
