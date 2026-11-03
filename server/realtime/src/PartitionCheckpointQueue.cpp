#include "powercommscada/realtime/PartitionCheckpointQueue.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

namespace powercommscada::realtime {
bool PartitionCheckpointBudget::valid() const {
    return partitions > 0 && partitions <= 128 && bytes >= MaximumPartitionCheckpointRecordBytes
        && bytes <= 512 * 1024 * 1024 && interval >= std::chrono::seconds(5)
        && interval <= std::chrono::minutes(5) && retry >= std::chrono::seconds(1)
        && retry <= std::chrono::minutes(5);
}
struct PartitionCheckpointQueue::Impl {
    using Clock = std::chrono::steady_clock;
    struct Pending { PartitionCheckpoint value; qsizetype bytes; Clock::time_point since; };
    struct Entry { std::optional<Pending> pending; Clock::time_point due{}; bool running=false; };
    Persist persist;
    PartitionCheckpointBudget budget;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::map<QString,Entry> entries;
    std::deque<QString> order;
    PartitionCheckpointQueueStatus counters;
    std::thread worker;
    bool stopping=false, enabled=false;
    std::optional<Clock::time_point> inFlightSince;
    Impl(Persist p,PartitionCheckpointBudget b):persist(std::move(p)),budget(b) {
        enabled=bool(persist)&&budget.valid();
        if(enabled)worker=std::thread([this]{run();});
    }
    void run() {
        std::unique_lock lock(mutex);
        while(!stopping) {
            auto due=Clock::time_point::max();
            QString key;
            for(qsizetype n=order.size();n>0;--n) {
                auto candidate=order.front();order.pop_front();order.push_back(candidate);
                auto &e=entries.at(candidate);
                if(!e.pending)continue;
                if(e.due<=Clock::now()){key=candidate;break;}
                due=std::min(due,e.due);
            }
            if(key.isEmpty()) {
                if(due==Clock::time_point::max())changed.wait(lock);else changed.wait_until(lock,due);
                continue;
            }
            auto &entry=entries.at(key);
            auto pending=std::move(*entry.pending);entry.pending.reset();entry.running=true;
            inFlightSince=pending.since;
            lock.unlock();
            bool ok=false;
            try { ok=bool(persist(pending.value)); } catch (...) { ok=false; }
            lock.lock();
            auto &current=entries.at(key);current.running=false;inFlightSince.reset();
            if(ok) {
                ++counters.saved;counters.bytes-=pending.bytes;
                current.due=Clock::now()+budget.interval;
            } else {
                ++counters.failed;current.due=Clock::now()+budget.retry;
                if(current.pending)counters.bytes-=pending.bytes;else current.pending=std::move(pending);
            }
        }
        for(const auto &[key,e]:entries)if(e.pending)++counters.dropped;
        entries.clear();order.clear();counters.bytes=0;
    }
};
PartitionCheckpointQueue::PartitionCheckpointQueue(Persist p,PartitionCheckpointBudget b)
    :m_impl(std::make_unique<Impl>(std::move(p),b)){}
PartitionCheckpointQueue::~PartitionCheckpointQueue(){stop();}
bool PartitionCheckpointQueue::valid() const{return m_impl->enabled;}
bool PartitionCheckpointQueue::submit(PartitionCheckpoint checkpoint) {
    auto &i=*m_impl;
    const auto bytes=encodePartitionCheckpointRecord({checkpoint,1});
    std::lock_guard lock(i.mutex);
    if(!i.enabled||i.stopping||bytes.isEmpty()){++i.counters.rejected;return false;}
    const auto &c=checkpoint.checkpoint;
    const QString key=c.projectId+QChar(31)+c.configRevision+QChar(31)+c.nodeId+QChar(31)+checkpoint.partitionId;
    auto it=i.entries.find(key);
    // Retain the last-success pacing state; only expired idle entries can go.
    if(it==i.entries.end()&&i.entries.size()>=size_t(i.budget.partitions)) {
        for(auto old=i.entries.begin();old!=i.entries.end();) {
            if(!old->second.pending&&!old->second.running&&old->second.due<=Impl::Clock::now()) {
                const auto dead=old->first;old=i.entries.erase(old);
                i.order.erase(std::remove(i.order.begin(),i.order.end(),dead),i.order.end());
            } else ++old;
        }
    }
    const auto oldBytes=it!=i.entries.end()&&it->second.pending?it->second.pending->bytes:0;
    const qsizetype charge=bytes.size()+checkpoint.checkpoint.encodedSnapshot.size()+1024;
    if((it==i.entries.end()&&i.entries.size()>=size_t(i.budget.partitions))
        || charge>i.budget.bytes-i.counters.bytes+oldBytes){++i.counters.rejected;return false;}
    if(it==i.entries.end()){it=i.entries.emplace(key,Impl::Entry{}).first;i.order.push_back(key);}
    auto &e=it->second;
    if(e.pending && e.pending->value.planSha256!=checkpoint.planSha256){++i.counters.rejected;return false;}
    const auto since=e.pending?e.pending->since:Impl::Clock::now();
    if(e.pending)++i.counters.coalesced;
    i.counters.bytes+=charge-oldBytes;
    e.pending=Impl::Pending{std::move(checkpoint),charge,since};i.changed.notify_one();return true;
}
PartitionCheckpointQueueStatus PartitionCheckpointQueue::status() const {
    auto &i=*m_impl;std::lock_guard lock(i.mutex);auto r=i.counters;
    auto oldest=i.inFlightSince.value_or(Impl::Clock::now());
    for(const auto &[key,e]:i.entries) {
        if(e.pending||e.running)++r.partitions;
        if(e.pending)oldest=std::min(oldest,e.pending->since);
    }
    r.oldestMilliseconds=std::chrono::duration_cast<std::chrono::milliseconds>(Impl::Clock::now()-oldest).count();
    return r;
}
void PartitionCheckpointQueue::stop() {
    auto &i=*m_impl;
    {std::lock_guard lock(i.mutex);i.stopping=true;i.changed.notify_all();}
    if(i.worker.joinable())i.worker.join();
}
}
