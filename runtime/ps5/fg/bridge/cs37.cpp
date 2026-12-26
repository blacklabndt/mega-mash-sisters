/* src/dxvk/dxvk_cs.cpp of DXVK 3.1.1 (github.com/doitsujin/dxvk), CHANGED for the PS5: timing hooks and the scan-out watcher.
 * Copyright (c) 2017 Philip Rebohle
 * Copyright (c) 2019 Joshua Ashton
 * Copyright (c) 2019 Robin Kertels
 * Copyright (c) 2023 Jeffrey Ellison
 * zlib/libpng license: the text is in THIRD-PARTY-NOTICES.md. */
extern "C" unsigned pick37(unsigned),sample37(unsigned);
extern "C" unsigned long long qp_clock(void);
extern "C" void event37(unsigned,unsigned,unsigned,unsigned long long,unsigned long long,unsigned long long,unsigned long long,unsigned long long);


#include "dxvk_cs.h"

namespace dxvk {
  
  DxvkCsChunk::DxvkCsChunk() {
    
  }
  
  
  DxvkCsChunk::~DxvkCsChunk() {
    this->reset();
  }
  
  
  void DxvkCsChunk::init(DxvkCsChunkFlags flags) {
    m_flags = flags;
  }


  void DxvkCsChunk::executeAll(DxvkContext* ctx) {
    auto cmd = m_head;
    
    if (m_flags.test(DxvkCsChunkFlag::SingleUse)) {
      m_commandOffset = 0;
      
      while (cmd != nullptr) {
        auto next = cmd->next();
        cmd->exec(ctx);
        cmd->~DxvkCsCmd();
        cmd = next;
      }

      m_head = nullptr;
      m_next = &m_head;
    } else {
      while (cmd != nullptr) {
        cmd->exec(ctx);
        cmd = cmd->next();
      }
    }
  }
  
  
  void DxvkCsChunk::reset() {
    auto cmd = m_head;

    while (cmd != nullptr) {
      auto next = cmd->next();
      cmd->~DxvkCsCmd();
      cmd = next;
    }
    
    m_head = nullptr;
    m_next = &m_head;

    m_commandOffset = 0;
  }
  
  
  DxvkCsChunkPool::DxvkCsChunkPool() {
    
  }
  
  
  DxvkCsChunkPool::~DxvkCsChunkPool() {
    for (DxvkCsChunk* chunk : m_chunks)
      delete chunk;
  }
  
  
  DxvkCsChunk* DxvkCsChunkPool::allocChunk(DxvkCsChunkFlags flags) {
    DxvkCsChunk* chunk = nullptr;

    { std::lock_guard<dxvk::mutex> lock(m_mutex);
      
      if (m_chunks.size() != 0) {
        chunk = m_chunks.back();
        m_chunks.pop_back();
      }
    }
    
    if (!chunk)
      chunk = new DxvkCsChunk();
    
    chunk->init(flags);
    return chunk;
  }
  
  
  void DxvkCsChunkPool::freeChunk(DxvkCsChunk* chunk) {
    chunk->reset();
    
    std::lock_guard<dxvk::mutex> lock(m_mutex);
    m_chunks.push_back(chunk);
  }
  
  
  DxvkCsThread::DxvkCsThread(
    const Rc<DxvkDevice>&   device,
    const Rc<DxvkContext>&  context)
  : m_device(device), m_context(context),
    m_thread([this] { threadFunc(); }) {
    
  }
  
  
  DxvkCsThread::~DxvkCsThread() {
    { std::unique_lock<dxvk::mutex> lock(m_mutex);
      m_stopped.store(true);
    }
    
    m_condOnAdd.notify_one();
    m_thread.join();
  }
  
  
  uint64_t DxvkCsThread::dispatchChunk(DxvkCsChunkRef&& chunk) {
    unsigned f37=sample37(2);auto a37=f37?qp_clock():0;
    uint64_t seq;

    { std::unique_lock<dxvk::mutex> lock(m_mutex);
      seq = ++m_queueOrdered.seqDispatch;

      auto& entry = m_queueOrdered.queue.emplace_back();
      entry.chunk = std::move(chunk);
      entry.seq = seq;

      m_condOnAdd.notify_one();
    }
    
    if(f37)event37(f37,23,(unsigned)seq,a37,qp_clock(),0,0,0);
    return seq;
  }


  void DxvkCsThread::injectChunk(DxvkCsQueue queue, DxvkCsChunkRef&& chunk, bool synchronize) {
    uint64_t timeline = 0u;

    { std::unique_lock<dxvk::mutex> lock(m_mutex);
      auto& q = getQueue(queue);

      if (synchronize)
        timeline = ++q.seqDispatch;

      auto& entry = q.queue.emplace_back();
      entry.chunk = std::move(chunk);
      entry.seq = timeline;

      m_condOnAdd.notify_one();

      if (queue == DxvkCsQueue::HighPriority) {
        // Worker will check this flag after executing any
        // chunk without causing additional lock contention
        m_hasHighPrio.store(true);
      }
    }

    if (synchronize) {
      unsigned f37=sample37(2);auto a37=f37?qp_clock():0;
      std::unique_lock<dxvk::mutex> lock(m_counterMutex);

      m_condOnSync.wait(lock, [this, queue, timeline] {
        return getCounter(queue).load() >= timeline;
      });
      if(f37)event37(f37,22,0,a37,qp_clock(),0,0,0);
    }
  }


  void DxvkCsThread::synchronize(uint64_t seq) {
    // Avoid locking if we know the sync is a no-op, may
    // reduce overhead if this is being called frequently
    if (seq > m_seqOrdered.load()) {
      // We don't need to lock the queue here, if synchronization
      // happens while another thread is submitting then there is
      // an inherent race anyway
      if (seq == SynchronizeAll)
        seq = m_queueOrdered.seqDispatch;

      unsigned f37=sample37(2);auto a37=f37?qp_clock():0;
      auto t0 = dxvk::high_resolution_clock::now();

      { std::unique_lock<dxvk::mutex> lock(m_counterMutex);
        m_condOnSync.wait(lock, [this, seq] {
          return m_seqOrdered.load() >= seq;
        });
      }

      auto t1 = dxvk::high_resolution_clock::now();
      auto ticks = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0);

      if(f37)event37(f37,21,(unsigned)seq,a37,qp_clock(),0,0,0);
      m_device->addStatCtr(DxvkStatCounter::CsSyncCount, 1);
      m_device->addStatCtr(DxvkStatCounter::CsSyncTicks, ticks.count());
    }
  }
  
  
  void DxvkCsThread::threadFunc() {
    env::setThreadName("dxvk-cs");

    // Local chunk queues, we use two queues and swap between
    // them in order to potentially reduce lock contention.
    std::vector<DxvkCsQueuedChunk> ordered;
    std::vector<DxvkCsQueuedChunk> highPrio;

    try {
      while (!m_stopped.load()) {
        { std::unique_lock<dxvk::mutex> lock(m_mutex);

          auto pred = [this] { return
              !m_queueOrdered.queue.empty()
              || !m_queueHighPrio.queue.empty()
              || m_stopped.load();
          };

          if (unlikely(!pred())) {
            auto t0 = dxvk::high_resolution_clock::now();

            m_condOnAdd.wait(lock, [&] {
              return pred();
            });

            auto t1 = dxvk::high_resolution_clock::now();
            m_device->addStatCtr(DxvkStatCounter::CsIdleTicks, std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
          }

          std::swap(ordered, m_queueOrdered.queue);
          std::swap(highPrio, m_queueHighPrio.queue);

          m_hasHighPrio.store(false);
        }

        size_t orderedIndex = 0u;
        size_t highPrioIndex = 0u;

        while (highPrioIndex < highPrio.size() || orderedIndex < ordered.size()) {
          // Re-fill local high-priority queue if the app has queued anything up
          // in the meantime, we want to reduce possible synchronization delays.
          if (highPrioIndex >= highPrio.size() && m_hasHighPrio.load()) {
            highPrio.clear();
            highPrioIndex = 0u;

            std::unique_lock<dxvk::mutex> lock(m_mutex);
            std::swap(highPrio, m_queueHighPrio.queue);

            m_hasHighPrio.store(false);
          }

          // Drain high-priority queue first
          bool isHighPrio = highPrioIndex < highPrio.size();
          auto& entry = isHighPrio ? highPrio[highPrioIndex++] : ordered[orderedIndex++];

          m_context->addStatCtr(DxvkStatCounter::CsChunkCount, 1);

          entry.chunk->executeAll(m_context.ptr());

          if (entry.seq) {
            // Use a separate mutex for the chunk counter, this will only
            // ever be contested if synchronization is actually necessary.
            std::lock_guard lock(m_counterMutex);

            auto& counter = isHighPrio ? m_seqHighPrio : m_seqOrdered;
            counter.store(entry.seq);

            m_condOnSync.notify_one();
          }

          // Immediately free the chunk to release
          // references to any resources held by it
          entry.chunk = DxvkCsChunkRef();
        }

        ordered.clear();
        highPrio.clear();
      }
    } catch (const DxvkError& e) {
      Logger::err("Exception on CS thread!");
      Logger::err(e.message());
    }
  }
  
}

#include <pthread.h>
#include <stdint.h>
static int vh37=-1;
extern "C" int __real_sceVideoOutWaitVblank(int);
extern "C" int sceVideoOutGetFlipStatus(int,uint64_t*);
extern "C" int __wrap_sceVideoOutWaitVblank(int h){
 __atomic_store_n(&vh37,h,__ATOMIC_RELEASE);
 return __real_sceVideoOutWaitVblank(h);
}
extern "C" int __real_sceVideoOutConfigureOutput(int,unsigned,const void*,const void*,const void*);
extern "C" int __wrap_sceVideoOutConfigureOutput(int h,unsigned m,const void*a,const void*b,const void*c){
 int rc=__real_sceVideoOutConfigureOutput(h,m,a,b,c);
 if(!rc)__atomic_store_n(&vh37,h,__ATOMIC_RELEASE);
 return rc;
}
static void *observe37(void*){
 int h=__atomic_load_n(&vh37,__ATOMIC_ACQUIRE);
 uint64_t prev=0,arg=0,peak=0,begin=0;
 unsigned n=0,gaps=0,repeats=0,err=0;
 for(;;){
  unsigned f=pick37(16);
  if(!f||f>55000)break;
  if(h<0||__atomic_load_n(&vh37,__ATOMIC_ACQUIRE)!=h||__real_sceVideoOutWaitVblank(h)){
    event37(f,41,1,0,0,0,0,0);break;
  }
  uint64_t now=qp_clock(),status[16]={};
  if(sceVideoOutGetFlipStatus(h,status)){if(++err>8){event37(f,41,2,err,0,0,0,0);break;}prev=0;continue;}
  f=pick37(16);
  if(!begin)begin=now;
  if(prev){
   auto dt=now-prev;
   if(dt>peak)peak=dt;
   if(dt<4170000||dt>12512500)gaps++;
   else if(status[3]==arg)repeats++;
  }
  if(f%97<=1||f%97==96)event37(f,42,0,now,status[3],prev,arg,0);
  prev=now;arg=status[3];
  if(++n==240){event37(f,40,err,begin,now,peak,gaps,repeats);n=err=gaps=repeats=0;peak=begin=0;}
 }
 return nullptr;
}
extern "C" void scan_start37(){
 pthread_t tid;
 int rc=pthread_create(&tid,nullptr,observe37,nullptr);
 if(!rc)pthread_detach(tid);
 else event37(13800,41,3,rc,0,0,0,0);
}
