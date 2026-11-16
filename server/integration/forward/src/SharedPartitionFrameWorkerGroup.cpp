#include "powercommscada/integration/forward/SharedPartitionFrameWorkerGroup.h"
#include <QDebug>
#include <chrono>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace powercommscada::integration::forward_ {
using namespace PowerComm::ForwardWire;
using namespace realtime;
namespace {
qint64 nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count(); }
constexpr qsizetype DecodeAndControlHeadroom = 16 * 1024 * 1024;
}
bool SharedPartitionFrameBudget::valid() const {
    if(decoderWorkers!=4 || maximumNodes<1 || maximumNodes>32 || !raw.valid() || !staging.valid() || !writers.valid()
        ||globalRawItems<raw.nodeItems || globalRawItems>16384 || globalRawBytes<raw.nodeBytes
        ||globalRawBytes>qsizetype(1024)*1024*1024) return false;
    const auto node=raw.nodeBytes+staging.nodeBytes+writers.perNode.nodeBytes+DecodeAndControlHeadroom;
    const auto global=globalRawBytes+maximumNodes*staging.nodeBytes+writers.globalBytes
        +maximumNodes*DecodeAndControlHeadroom;
    return nodeTotalBytes>=node && nodeTotalBytes<=qsizetype(1024)*1024*1024
        && globalTotalBytes>=global && globalTotalBytes<=qsizetype(6144)*1024*1024;
}
SharedPartitionFrameBudget SharedPartitionFrameBudget::extendedSnapshots(qsizetype maximumNodes) {
    SharedPartitionFrameBudget result;
    result.maximumNodes=maximumNodes;
    // Legacy snapshots send their frames before an end-of-snapshot receipt;
    // the tested 2136-point partitions exceed eight frames. The larger
    // item allowance remains subject to the node and byte limits below.
    result.raw.partitionItems=32;
    result.staging.partitionBytes=256*1024*1024;result.staging.nodeBytes=256*1024*1024;
    result.writers.perNode.partitionBytes=128*1024*1024;result.writers.perNode.nodeBytes=256*1024*1024;
    result.writers.globalBytes=512*1024*1024;result.nodeTotalBytes=640*1024*1024;
    if(maximumNodes<1||maximumNodes>16){result.globalTotalBytes=0;return result;}
    result.globalTotalBytes=result.globalRawBytes+result.maximumNodes*result.staging.nodeBytes
        +result.writers.globalBytes+result.maximumNodes*DecodeAndControlHeadroom;
    return result;
}
struct SharedPartitionFrameWorkerGroup::Impl {
    struct Usage {qsizetype items=0,bytes=0;};
    struct Route;
    struct Job {quint64 ticket;QString partition;QByteArray bytes;PartitionFrameSessionSnapshot session;qsizetype charge;std::shared_ptr<Route> route;};
    struct Completion {Job job;GlobalPartitionWriteResult result;qint64 retryAt=0;};
    struct Done {SharedPartitionFrameResult result;qsizetype charge=0;bool control=false;std::shared_ptr<Route> route;};
    struct Route {
        RuntimePartitionPlan plan;PartitionWriterRoute identity;std::shared_ptr<PartitionedPointStore> store;
        std::unique_ptr<PartitionFrameReceiver> receiver;int owner=0;bool active=true,retired=false,expiryWorking=false;
        QHash<QString,std::deque<Job>> queue;QHash<QString,Usage> usage;Usage node;
        QHash<QString,PartitionFrameSessionSnapshot> controls;QSet<QString> controlOutstanding;
        std::optional<PartitionFrameSessionSnapshot> latest;QStringList order;qsizetype round=0,recoveryRound=0;bool preferRecovery=true;
    };
    SharedPartitionFrameBudget budget;GlobalPartitionWriterPool writers;
    mutable std::mutex mutex;std::mutex writerHandoff;std::condition_variable changed;std::vector<std::thread> threads;
    std::vector<std::deque<Completion>> completions;std::vector<qsizetype> routeRounds;
    QHash<QString,std::shared_ptr<Route>> routes;QStringList routeOrder;
    QHash<quint64,Job> pending;std::deque<Done> done;
    qsizetype items=0,bytes=0;quint64 nextTicket=1,rejected=0;bool running=false;
    explicit Impl(SharedPartitionFrameBudget b):budget(b),writers(b.writers) {}
    void release(const Done &d) {
        if(d.control) {d.route->controlOutstanding.remove(d.result.value.partitionId);return;}
        auto &r=*d.route;auto it=r.usage.find(d.result.value.partitionId);
        if(it!=r.usage.end()) {--it->items;it->bytes-=d.charge;if(!it->items)r.usage.erase(it);}
        --r.node.items;r.node.bytes-=d.charge;--items;bytes-=d.charge;
    }
    void pollWrites() {
        // Keep a writer completion from being taken before its accepted ticket
        // has been registered with the decoder that submitted it.
        std::lock_guard<std::mutex> handoff(writerHandoff);
        for(auto &result:writers.takeResults()) {
            std::lock_guard<std::mutex> lock(mutex);
            auto it=pending.find(result.write.ticket);if(it==pending.end())continue;
            auto job=std::move(it.value());pending.erase(it);
            completions[size_t(job.route->owner)].push_back({std::move(job),std::move(result)});
            changed.notify_all();
        }
    }
    void run(int owner) {
        qint64 nextExpiryScan=0;
        for(;;) {
            pollWrites();
            QVector<std::shared_ptr<Route>> expiring;
            const auto currentTime=nowMs();
            if(currentTime>=nextExpiryScan) {
                nextExpiryScan=currentTime+100;
                std::lock_guard<std::mutex> lock(mutex);
                for(const auto &r:routes)
                    if(r->owner==owner && r->active && r->controls.isEmpty()) {
                        r->expiryWorking=true;expiring.append(r);
                    }
            }
            for(const auto &r:expiring) {
                for(auto &frame:r->receiver->expire(nowMs())) {
                    std::lock_guard<std::mutex> lock(mutex);
                    const auto id=frame.identity.partitionId;
                    const bool queued=r->controls.remove(id)!=0;
                    if(r->controlOutstanding.contains(id)&&!queued)continue;
                    r->controlOutstanding.insert(id);
                    PartitionFrameResult result{PartitionFrameResult::Outcome::ResyncRequired,frame};
                    done.push_back({{r->identity.nodeId,{0,id,std::move(result),false}},0,true,r});
                }
                std::lock_guard<std::mutex> lock(mutex);r->expiryWorking=false;
            }
            std::optional<Job> job;std::optional<Completion> completion;
            std::optional<PartitionFrameSessionSnapshot> control;
            std::shared_ptr<Route> selected;QString controlId;
            {
                std::unique_lock<std::mutex> lock(mutex);if(!running)break;
                auto &ready=completions[size_t(owner)];
                auto readyItem=std::find_if(ready.begin(),ready.end(),[](const auto &v){return v.retryAt<=nowMs();});
                if(readyItem!=ready.end()) {completion=std::move(*readyItem);ready.erase(readyItem);}
                else for(qsizetype i=0;i<routeOrder.size();++i) {
                    const auto index=(routeRounds[size_t(owner)]+i)%routeOrder.size();
                    const auto r=routes.value(routeOrder[index]);if(!r || r->owner!=owner)continue;
                    // Mirror sender fairness at the decoder: a queued snapshot
                    // must not wait behind an entire live-node lap per chunk.
                    // Completion/consumer credits and all admission limits stay.
                    for(int pass=0;pass<2 && !job && !control;++pass) {
                        const bool recovery=pass==0?r->preferRecovery:!r->preferRecovery;
                        auto &round=recovery?r->recoveryRound:r->round;
                        for(qsizetype j=0;j<r->order.size();++j) {
                            const auto pi=(round+j)%r->order.size();const auto &id=r->order[pi];
                            auto c=r->controls.find(id);
                            const bool recovering=c!=r->controls.end() || r->receiver->awaitingSynchronization(id);
                            if(recovery!=recovering)continue;
                            if(c!=r->controls.end()) {control=c.value();r->controls.erase(c);controlId=id;selected=r;round=(pi+1)%r->order.size();r->preferRecovery=!recovery;break;}
                            auto q=r->queue.find(id);
                            if(q!=r->queue.end()&&!q->empty()) {job=std::move(q->front());q->pop_front();selected=r;round=(pi+1)%r->order.size();r->preferRecovery=!recovery;break;}
                        }
                    }
                    if(job||control){routeRounds[size_t(owner)]=(index+1)%routeOrder.size();break;}
                }
                if(!completion&&!job&&!control){changed.wait_for(lock,std::chrono::milliseconds(10));continue;}
            }
            if(completion) {
                auto &item=*completion;std::optional<PartitionFrameSessionSnapshot> latest;
                {std::lock_guard<std::mutex> lock(mutex);latest=item.job.route->latest;}
                auto result=item.job.route->receiver->completed(item.result,latest?*latest:item.job.session);
                std::lock_guard<std::mutex> lock(mutex);
                if(result.outcome==PartitionFrameResult::Outcome::ConsumerRetry) {
                    item.retryAt=nowMs()+250;
                    completions[size_t(owner)].push_back(std::move(item));
                    continue;
                }
                PartitionFrameWorkerResult output{item.job.ticket,item.job.partition,std::move(result),false};
                if(output.result.outcome==PartitionFrameResult::Outcome::ConsumerFailed) {
                    const auto *welcome=item.job.session.welcome();
                    output.nodeProtocolError=true;
                    output.failureSessionEpoch=welcome->sessionEpoch;
                    output.failureInstanceId=welcome->instanceId;
                    output.failureRouteVersion=item.job.route->identity.version;
                    item.job.route->active=false;
                }
                done.push_back({{item.job.route->identity.nodeId,std::move(output)},item.job.charge,false,item.job.route});
                continue;
            }
            if(control) {
                auto result=selected->receiver->requestResync(controlId,*control,nowMs());
                std::lock_guard<std::mutex> lock(mutex);
                done.push_back({{selected->identity.nodeId,{0,controlId,std::move(result),false}},0,true,selected});continue;
            }
            const auto frame=decodePartitionDataFrame(job->bytes);
            if(!frame||frame->identity.partitionId!=job->partition) {
                const auto *welcome=job->session.welcome();
                std::lock_guard<std::mutex> lock(mutex);
                const bool current=welcome && job->route->active
                    && job->route->store->closeSessionIf(welcome->instanceId,welcome->sessionEpoch);
                if(current)job->route->active=false;
                PartitionFrameWorkerResult failure{job->ticket,job->partition,{},current};
                if(current) {
                    failure.failureSessionEpoch=welcome->sessionEpoch;
                    failure.failureInstanceId=welcome->instanceId;
                    failure.failureRouteVersion=job->route->identity.version;
                }
                done.push_back({{job->route->identity.nodeId,std::move(failure)},job->charge,false,job->route});continue;
            }
            // Decoder admission and registration are one handoff operation.
            // This does not block the TLS submit path, but serializes receiver
            // calls across owners until the writer exposes a reservation API.
            std::lock_guard<std::mutex> handoff(writerHandoff);
            auto result=job->route->receiver->receive(*frame,job->session,nowMs());
            std::lock_guard<std::mutex> lock(mutex);
            if(result.writerTicket)pending.insert(*result.writerTicket,std::move(*job));
            else done.push_back({{job->route->identity.nodeId,{job->ticket,job->partition,std::move(result),false}},job->charge,false,job->route});
        }
    }
};

SharedPartitionFrameWorkerGroup::SharedPartitionFrameWorkerGroup(SharedPartitionFrameBudget budget)
    :m_impl(std::make_unique<Impl>(budget)) {
    auto &s=*m_impl;if(!budget.valid()||!s.writers.valid())return;
    s.completions.resize(size_t(budget.decoderWorkers));s.routeRounds.resize(size_t(budget.decoderWorkers));s.running=true;
    for(int i=0;i<budget.decoderWorkers;++i)s.threads.emplace_back([&s,i]{s.run(i);});
}
SharedPartitionFrameWorkerGroup::~SharedPartitionFrameWorkerGroup(){stop();}
bool SharedPartitionFrameWorkerGroup::valid() const {std::lock_guard<std::mutex> lock(m_impl->mutex);return m_impl->running;}
bool SharedPartitionFrameWorkerGroup::registerRoute(RuntimePartitionPlan plan,QHash<QString,TrustedSnapshotBinding> bindings,
    PartitionWriterRoute route,std::shared_ptr<PartitionedPointStore> store, PartitionFrameReceiver::DeltaConsumer consume, PartitionFrameReceiver::BoundaryConsumer boundary) {
    auto &s=*m_impl;if(!validateRuntimePartitionPlan(plan)||!store)return false;
    std::lock_guard<std::mutex> lock(s.mutex);
    // This also fences ambiguous same-node project ownership in realtime mode.
    const auto previous=s.routes.value(route.nodeId);
    if(!s.running||(!previous && s.routes.size()>=s.budget.maximumNodes)
        ||(previous && (!previous->retired || route.version<=previous->identity.version
                         ||previous->store==store)))return false;
    auto r=std::make_shared<Impl::Route>();r->plan=std::move(plan);r->identity=std::move(route);r->store=std::move(store);
    if(!s.writers.installRoute(r->identity,r->store))return false;
    r->receiver=std::make_unique<PartitionFrameReceiver>(r->plan,std::move(bindings),r->identity,r->store,s.writers,s.budget.staging,std::move(consume),std::move(boundary));
    if(!r->receiver->valid()){s.writers.removeRoute(r->identity);return false;}
    // Reserved empty partition IDs preserve stable allocation but have no
    // Store cursor or data stream; never use one for session admission.
    for(const auto &p:r->plan.partitions)if(!p.points.isEmpty())r->order.append(p.partitionId);
    r->owner=int(qHash(r->identity.nodeId,0)%uint(s.budget.decoderWorkers));
    if(!previous)s.routeOrder.append(r->identity.nodeId);
    s.routes.insert(r->identity.nodeId,r);s.changed.notify_all();return true;
}
PartitionFrameSubmission SharedPartitionFrameWorkerGroup::submit(const PartitionFrameSessionSnapshot &session,QByteArray frame) {
    auto &s=*m_impl;const auto *welcome=session.welcome();if(!welcome)return {};
    std::shared_ptr<Impl::Route> route;
    {std::lock_guard<std::mutex> lock(s.mutex);route=s.routes.value(welcome->nodeId);if(!s.running||!route||!route->active)return {};}
    if(welcome->expectedConfigRevisions.value(route->identity.projectId)!=route->identity.revisionId
        ||!welcome->negotiatedCapabilities.contains("partitionedPointStreamV1")
        ||!session.allows({route->identity.projectId,route->identity.nodeId,welcome->instanceId,route->identity.revisionId,"partition-context"}))return {};
    const auto representative=route->store->cursor(route->order.first());
    if(!representative||representative->sessionEpoch!=welcome->sessionEpoch)return {};
    const auto partition=peekPartitionDataFramePartition(frame);
    if(!partition||!route->order.contains(*partition)||frame.size()+4>welcome->maxBatchBytes) {
        std::lock_guard<std::mutex> lock(s.mutex);
        if(!s.running||!route->active||s.routes.value(welcome->nodeId)!=route
            ||!route->store->closeSessionIf(welcome->instanceId,welcome->sessionEpoch)) return {};
        route->active=false;s.changed.notify_all();return {PartitionFrameSubmitStatus::NodeProtocolError,0};
    }
    std::lock_guard<std::mutex> lock(s.mutex);if(!s.running||!route->active)return {};
    route->latest=session;
    if(route->controlOutstanding.contains(*partition))return {PartitionFrameSubmitStatus::PartitionResyncScheduled,0};
    const auto charge=frame.size()+1024;const auto used=route->usage.value(*partition);
    if(!s.nextTicket||used.items>=s.budget.raw.partitionItems||route->node.items>=s.budget.raw.nodeItems
        ||s.items>=s.budget.globalRawItems||charge>s.budget.raw.partitionBytes-used.bytes
        ||charge>s.budget.raw.nodeBytes-route->node.bytes||charge>s.budget.globalRawBytes-s.bytes) {
        if (s.rejected < 16)
            qWarning().noquote() << "PARTITION_RAW_QUEUE_REJECTED" << *partition
                << "partitionItems" << used.items << "partitionLimit" << s.budget.raw.partitionItems
                << "nodeItems" << route->node.items << "nodeLimit" << s.budget.raw.nodeItems
                << "globalItems" << s.items << "globalLimit" << s.budget.globalRawItems
                << "partitionBytes" << used.bytes << "partitionByteLimit" << s.budget.raw.partitionBytes
                << "nodeBytes" << route->node.bytes << "nodeByteLimit" << s.budget.raw.nodeBytes
                << "globalBytes" << s.bytes << "globalByteLimit" << s.budget.globalRawBytes
                << "incomingBytes" << charge;
        ++s.rejected;route->controlOutstanding.insert(*partition);route->controls.insert(*partition,session);s.changed.notify_all();
        return {PartitionFrameSubmitStatus::PartitionResyncScheduled,0};
    }
    const auto ticket=s.nextTicket++;route->queue[*partition].push_back({ticket,*partition,std::move(frame),session,charge,route});
    auto &u=route->usage[*partition];++u.items;u.bytes+=charge;++route->node.items;route->node.bytes+=charge;
    ++s.items;s.bytes+=charge;s.changed.notify_all();return {PartitionFrameSubmitStatus::Accepted,ticket};
}
QVector<SharedPartitionFrameResult> SharedPartitionFrameWorkerGroup::takeResults(qsizetype maximum) {
    QVector<SharedPartitionFrameResult> output;if(maximum<1||maximum>512)return output;
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);
    while(!s.done.empty()&&output.size()<maximum){auto result=std::move(s.done.front());s.done.pop_front();
        if(!result.route->active) {
            result.result.value.result.ack.reset();
            if(result.result.value.result.outcome!=PartitionFrameResult::Outcome::ConsumerFailed)
                result.result.value.result.outcome=PartitionFrameResult::Outcome::Rejected;
        }
        s.release(result);output.append(std::move(result.result));}
    return output;
}
SharedPartitionFrameStatus SharedPartitionFrameWorkerGroup::status() const {
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);return {s.routes.size(),s.items,s.bytes,qsizetype(s.done.size()),s.rejected};
}
bool SharedPartitionFrameWorkerGroup::isCurrentRoute(QStringView node,quint64 version) const {
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);
    const auto route=s.routes.value(node.toString());
    return route && !route->retired && version && route->identity.version==version;
}
void SharedPartitionFrameWorkerGroup::fenceNode(QStringView node) {
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);
    const auto r=s.routes.value(node.toString());
    if(r){r->active=false;r->store->closeSession();}s.changed.notify_all();
}
bool SharedPartitionFrameWorkerGroup::prepareRouteForSession(QStringView node) {
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);
    const auto r=s.routes.value(node.toString());
    if(!s.running||!r||r->retired)return false;
    if(r->active)return true;
    if(r->expiryWorking||r->node.items||!r->controls.isEmpty()||!r->controlOutstanding.isEmpty()
        ||!r->receiver->resetForNewSession())return false;
    r->latest.reset();r->active=true;s.changed.notify_all();return true;
}
bool SharedPartitionFrameWorkerGroup::retireFencedRoute(QStringView node) {
    auto &s=*m_impl;std::lock_guard<std::mutex> lock(s.mutex);
    const auto r=s.routes.value(node.toString());
    if(!s.running||!r||r->active)return false;
    if(r->retired)return true;
    if(r->expiryWorking||r->node.items
        ||!r->controls.isEmpty()||!r->controlOutstanding.isEmpty())return false;
    if(!s.writers.removeRoute(r->identity))return false;
    r->retired=true;return true;
}
void SharedPartitionFrameWorkerGroup::stop() {
    auto &s=*m_impl;QVector<std::shared_ptr<Impl::Route>> routes;
    {std::lock_guard<std::mutex> lock(s.mutex);s.running=false;for(const auto &r:s.routes){r->active=false;routes.append(r);}}
    for(const auto &r:routes)r->store->closeSession();s.changed.notify_all();
    for(auto &thread:s.threads)if(thread.joinable())thread.join();s.writers.stop();
}
}
