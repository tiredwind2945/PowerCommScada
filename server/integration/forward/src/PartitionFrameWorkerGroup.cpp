#include "powercommscada/integration/forward/PartitionFrameWorkerGroup.h"
#include <condition_variable>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>

namespace powercommscada::integration::forward_ {
using namespace PowerComm::ForwardWire;
using namespace realtime;
namespace {
qint64 nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count(); }
}
bool PartitionFrameWorkerBudget::valid() const {
    return partitionItems>0 && partitionItems<=64 && nodeItems>=partitionItems && nodeItems<=4096
        && partitionBytes>=1024*1024 && partitionBytes<=32*1024*1024
        && nodeBytes>=partitionBytes && nodeBytes<=256*1024*1024;
}
struct PartitionFrameWorkerGroup::Impl {
    struct Job { quint64 ticket; QString partition; QByteArray bytes; PartitionFrameSessionSnapshot session; qsizetype charge; };
    struct Done { PartitionFrameWorkerResult result; qsizetype charge=0; bool control=false; };
    struct Usage { qsizetype items=0,bytes=0; };
    RuntimePartitionPlan plan; PartitionWriterRoute route; std::shared_ptr<PartitionedPointStore> store;
    PartitionFrameWorkerBudget budget; GlobalPartitionWriterPool writers;
    std::unique_ptr<PartitionFrameReceiver> receiver;
    mutable std::mutex mutex; std::condition_variable changed; std::thread thread;
    QHash<QString,std::deque<Job>> queue; QHash<QString,Usage> usage;
    QHash<quint64,Job> pending; std::deque<Done> done;
    QHash<QString,PartitionFrameSessionSnapshot> controls; QSet<QString> controlOutstanding;
    std::optional<PartitionFrameSessionSnapshot> latest;
    QStringList order; qsizetype round=0,items=0,bytes=0; quint64 nextTicket=1,rejected=0;
    bool accepting=false,running=false;
    explicit Impl(GlobalPartitionWriterBudget b):writers(b) {}
    void release(const QString &partition,qsizetype charge) {
        auto it=usage.find(partition); if(it!=usage.end()) {--it->items;it->bytes-=charge;if(!it->items)usage.erase(it);}
        --items;bytes-=charge;
    }
    void run() {
        for (;;) {
            // This group is the sole completion consumer for its owned pool.
            for (const auto &completed : writers.takeResults()) {
                std::optional<Job> job;
                std::optional<PartitionFrameSessionSnapshot> session;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    const auto it=pending.find(completed.write.ticket);
                    if(it!=pending.end()) {job=std::move(it.value());pending.erase(it);session=latest;}
                }
                if(!job) continue;
                auto result=receiver->completed(completed,session ? *session : job->session);
                std::lock_guard<std::mutex> lock(mutex);
                done.push_back({{job->ticket,job->partition,std::move(result),false},job->charge,false});
            }
            bool controlsQueued = false;
            { std::lock_guard<std::mutex> lock(mutex); controlsQueued = !controls.isEmpty(); }
            if (!controlsQueued) {
                for (auto &frame : receiver->expire(nowMs())) {
                    std::lock_guard<std::mutex> lock(mutex);
                    const bool queued = controls.remove(frame.identity.partitionId) != 0;
                    if (controlOutstanding.contains(frame.identity.partitionId) && !queued) continue;
                    controlOutstanding.insert(frame.identity.partitionId);
                    PartitionFrameResult result{PartitionFrameResult::Outcome::ResyncRequired,frame};
                    done.push_back({{0,frame.identity.partitionId,std::move(result),false},0,true});
                }
            }
            std::optional<Job> job;
            std::optional<PartitionFrameSessionSnapshot> control;
            QString controlId;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if(!running) break;
                for(qsizetype i=0;i<order.size();++i) {
                    const auto idx=(round+i)%order.size(); const auto &id=order[idx];
                    auto c=controls.find(id);
                    if(c!=controls.end()) {control=c.value();controls.erase(c);controlId=id;round=(idx+1)%order.size();break;}
                    auto q=queue.find(id);
                    if(q!=queue.end()&&!q->empty()) {job=std::move(q->front());q->pop_front();round=(idx+1)%order.size();break;}
                }
                if(!job&&!control) {changed.wait_for(lock,std::chrono::milliseconds(10));continue;}
            }
            if(control) {
                auto result=receiver->requestResync(controlId,*control,nowMs());
                std::lock_guard<std::mutex> lock(mutex);
                done.push_back({{0,controlId,std::move(result),false},0,true});
                continue;
            }
            const auto frame=decodePartitionDataFrame(job->bytes);
            if(!frame || frame->identity.partitionId!=job->partition) {
                const auto *welcome=job->session.welcome();
                std::lock_guard<std::mutex> lock(mutex);
                const bool current=accepting && welcome
                    && store->closeSessionIf(welcome->instanceId,welcome->sessionEpoch);
                if(current)accepting=false;
                PartitionFrameWorkerResult failure{job->ticket,job->partition,{},current};
                if(current) {
                    failure.failureSessionEpoch=welcome->sessionEpoch;
                    failure.failureInstanceId=welcome->instanceId;
                    failure.failureRouteVersion=route.version;
                }
                done.push_back({std::move(failure),job->charge,false});
                continue;
            }
            auto result=receiver->receive(*frame,job->session,nowMs());
            std::lock_guard<std::mutex> lock(mutex);
            if(result.writerTicket) pending.insert(*result.writerTicket,std::move(*job));
            else done.push_back({{job->ticket,job->partition,std::move(result),false},job->charge,false});
        }
    }
};

PartitionFrameWorkerGroup::PartitionFrameWorkerGroup(RuntimePartitionPlan plan,
    QHash<QString,TrustedSnapshotBinding> bindings,PartitionWriterRoute route,
    std::shared_ptr<PartitionedPointStore> store,PartitionFrameWorkerBudget budget,
    GlobalPartitionWriterBudget writerBudget):m_impl(std::make_unique<Impl>(writerBudget)) {
    auto &s=*m_impl;s.plan=std::move(plan);s.route=std::move(route);s.store=std::move(store);s.budget=budget;
    if(!budget.valid()||!validateRuntimePartitionPlan(s.plan)||!s.store||!s.writers.valid()
        ||!s.writers.installRoute(s.route,s.store))return;
    s.receiver=std::make_unique<PartitionFrameReceiver>(s.plan,std::move(bindings),s.route,s.store,s.writers);
    if(!s.receiver->valid())return;
    for(const auto &p:s.plan.partitions)if(!p.points.isEmpty())s.order.append(p.partitionId);
    s.running=s.accepting=true;s.thread=std::thread([&s]{s.run();});
}
PartitionFrameWorkerGroup::~PartitionFrameWorkerGroup(){stop();}
bool PartitionFrameWorkerGroup::valid() const {std::lock_guard<std::mutex> lock(m_impl->mutex);return m_impl->running&&m_impl->accepting;}
PartitionFrameSubmission PartitionFrameWorkerGroup::submit(const PartitionFrameSessionSnapshot &session,QByteArray frame) {
    auto &s=*m_impl;
    const auto *welcome=session.welcome();
    if(!welcome || welcome->nodeId!=s.route.nodeId || welcome->expectedConfigRevisions.value(s.route.projectId)!=s.route.revisionId
        || !welcome->negotiatedCapabilities.contains("partitionedPointStreamV1")
        || !session.allows({s.route.projectId,s.route.nodeId,welcome->instanceId,s.route.revisionId,"partition-context"})) return {};
    const auto representative = s.store && !s.order.isEmpty() ? s.store->cursor(s.order.first()) : std::nullopt;
    if(!representative || representative->sessionEpoch!=welcome->sessionEpoch) return {};
    const auto partition=peekPartitionDataFramePartition(frame);
    if(!partition || frame.size()+4>welcome->maxBatchBytes) {fence();return {PartitionFrameSubmitStatus::NodeProtocolError,0};}
    if(!s.order.contains(*partition)) {fence();return {PartitionFrameSubmitStatus::NodeProtocolError,0};}
    const auto active=s.store ? s.store->cursor(*partition) : std::nullopt;
    if(!active || active->sessionEpoch!=welcome->sessionEpoch) return {};
    std::lock_guard<std::mutex> lock(s.mutex);
    if(!s.running||!s.accepting)return {};
    s.latest=session;
    if(s.controlOutstanding.contains(*partition))return {PartitionFrameSubmitStatus::PartitionResyncScheduled,0};
    const qsizetype charge=frame.size()+1024;
    const auto use=s.usage.value(*partition);
    if(!s.nextTicket||use.items>=s.budget.partitionItems||s.items>=s.budget.nodeItems
        ||charge>s.budget.partitionBytes-use.bytes||charge>s.budget.nodeBytes-s.bytes) {
        ++s.rejected;s.controlOutstanding.insert(*partition);s.controls.insert(*partition,session);s.changed.notify_one();
        return {PartitionFrameSubmitStatus::PartitionResyncScheduled,0};
    }
    const auto ticket=s.nextTicket++;s.queue[*partition].push_back({ticket,*partition,std::move(frame),session,charge});
    auto &u=s.usage[*partition];++u.items;u.bytes+=charge;++s.items;s.bytes+=charge;s.changed.notify_one();
    return {PartitionFrameSubmitStatus::Accepted,ticket};
}
QVector<PartitionFrameWorkerResult> PartitionFrameWorkerGroup::takeResults(qsizetype maximum) {
    QVector<PartitionFrameWorkerResult> output;if(maximum<1||maximum>512)return output;
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);
    while(!s.done.empty()&&output.size()<maximum) {
        auto result=std::move(s.done.front());s.done.pop_front();
        if(result.control)s.controlOutstanding.remove(result.result.partitionId);
        else s.release(result.result.partitionId,result.charge);
        output.append(std::move(result.result));
    }
    return output;
}
PartitionFrameWorkerStatus PartitionFrameWorkerGroup::status() const {
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);return {s.items,s.bytes,qsizetype(s.done.size()),s.rejected};
}
void PartitionFrameWorkerGroup::fence() {
    auto &s=*m_impl;{std::lock_guard<std::mutex> lock(s.mutex);s.accepting=false;}
    if(s.store)s.store->closeSession();s.changed.notify_all();
}
void PartitionFrameWorkerGroup::stop() {
    auto &s=*m_impl;fence();{std::lock_guard<std::mutex> lock(s.mutex);s.running=false;}
    s.changed.notify_all();if(s.thread.joinable())s.thread.join();s.writers.stop();
}
}
