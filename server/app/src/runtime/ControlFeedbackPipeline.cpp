#include "powercommscada/app/ControlFeedbackPipeline.h"
#include <QMutexLocker>
#include <algorithm>
namespace powercommscada::app {
ControlFeedbackPipeline::ControlFeedbackPipeline(ControlHttpBackendFactory backend,ControlHttpApi::RuntimeProvider runtime,bool enabled)
    :m_backend(std::move(backend)),m_runtime(std::move(runtime)),m_enabled(enabled){
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);m_timer.setInterval(250);
    QObject::connect(&m_timer,&QTimer::timeout,&m_timer,[this]{submit({});});
}
ControlFeedbackPipeline::~ControlFeedbackPipeline(){stop();}
void ControlFeedbackPipeline::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;if(m_enabled)m_timer.start();}
void ControlFeedbackPipeline::stop(){m_timer.stop();{QMutexLocker lock(&m_mutex);m_stopping=true;m_pending.clear();m_updates=m_bytes=0;}m_pool.waitForDone();}
void ControlFeedbackPipeline::boundary(QString projectId,QString nodeId){realtime::PointPartitionBatch batch;batch.identity.projectId=std::move(projectId);batch.identity.nodeId=std::move(nodeId);submit(std::move(batch));}
bool ControlFeedbackPipeline::live(realtime::PointPartitionBatch batch){
    if(batch.updates.isEmpty())return true;return submit(std::move(batch));
}
bool ControlFeedbackPipeline::scopeUnavailable(realtime::PointPartitionIdentity identity,quint64 epoch,QSet<QString> points){
    if(!epoch||points.isEmpty())return false;
    realtime::PointPartitionBatch batch;batch.identity=std::move(identity);batch.sessionEpoch=epoch;
    return submit(std::move(batch),std::move(points));
}
bool ControlFeedbackPipeline::evidence(std::shared_ptr<const realtime::PointEvidencePlan> plan,std::shared_ptr<realtime::EvidenceCommit> commit){
    if(!m_enabled)return true;
    if(!plan||!commit||plan->evidence.changes.isEmpty()||plan->evidence.changes.size()>1024)return false;
    QMutexLocker lock(&m_mutex);if(m_stopping)return false;
    if(m_pending.size()>=64||m_updates+plan->records>8192||m_bytes+plan->bytes>8*1024*1024){m_lost=true;++m_rejected;return false;}
    m_updates+=plan->records;m_bytes+=plan->bytes;
    Work work;work.bytes=plan->bytes;work.evidence=std::move(plan);work.commit=std::move(commit);
    m_pending.push_back(std::move(work));if(!m_running){m_running=true;m_pool.start([this]{drain();});}return true;
}
bool ControlFeedbackPipeline::submit(std::optional<realtime::PointPartitionBatch> batch,QSet<QString> unavailablePoints){
    if(!m_enabled)return true;QMutexLocker lock(&m_mutex);if(m_stopping)return false;
    const auto count=(batch?batch->updates.size():0)+unavailablePoints.size();
    qsizetype bytes=1024;if(batch)for(const auto &u:batch->updates){bytes+=1024+(u.point.pointId.size()+u.point.bindingId.size()+u.point.channelId.size())*2;
        if(const auto *v=std::get_if<QString>(&u.point.value))bytes+=v->size()*2;
        if(const auto *v=std::get_if<realtime::EnumerationValue>(&u.point.value))bytes+=v->code.size()*2;
        if(u.point.quality.raw)bytes+=u.point.quality.raw->protocol.size()*2;
    }
    for(const auto &point:unavailablePoints)bytes+=128+point.size()*2;
    // Timer sweeps need only one outstanding slot; live events are never merged.
    if(!batch&&m_running&&!m_pending.empty()&&!m_pending.back().batch&&!m_pending.back().evidence)return true;
    if(count>1024||m_pending.size()>=64||m_updates+count>8192||m_bytes+bytes>8*1024*1024){m_lost=true;++m_rejected;return false;}
    m_updates+=count;m_bytes+=bytes;m_pending.push_back({std::move(batch),bytes,std::move(unavailablePoints)});
    if(!m_running){m_running=true;m_pool.start([this]{drain();});}return true;
}
void ControlFeedbackPipeline::drain(){
    for(;;){Work work;
        {QMutexLocker lock(&m_mutex);if(m_stopping||m_pending.empty()){m_running=false;return;}work=std::move(m_pending.front());m_pending.pop_front();m_bytes-=work.bytes;m_updates-=work.evidence?work.evidence->records:(work.batch?work.batch->updates.size():0)+work.unavailablePoints.size();}
        if(work.commit&&!work.commit->wait())continue;
        const auto process=[&](const std::optional<realtime::PointPartitionBatch> &batch,const QSet<QString> &unavailablePoints){
        try{
            auto backend=m_backend?m_backend():nullptr;if(!backend){m_lost=true;++m_rejected;return;}
            auto &repo=backend->repository();auto rows=repo.pendingFeedback(batch?QStringView(batch->identity.projectId):QStringView{});
            if(!rows){m_lost=true;++m_rejected;return;}
            control::ControlService service(repo,{},m_runtime,{},false);
            for(const auto &command:rows.value()){
                if(batch&&!unavailablePoints.isEmpty()){
                    const auto lost=service.observeDependencyLoss(command.projectId,command.commandId,batch->identity,batch->sessionEpoch,unavailablePoints,QDateTime::currentDateTimeUtc());
                    if(!lost.succeeded()&&lost.outcome!=control::ControlOutcome::Conflict){m_lost=true;++m_rejected;}
                    // A status record is never an independent feedback sample.
                    continue;
                }
                auto result=service.observeFeedback(command.projectId,command.commandId,batch?&*batch:nullptr,QDateTime::currentDateTimeUtc(),m_lost.load());
                if(!result.succeeded()&&result.outcome!=control::ControlOutcome::Conflict){m_lost=true;++m_rejected;}
            }
        }catch(...){m_lost=true;++m_rejected;}
        };
        if(work.evidence){for(const auto &step:work.evidence->steps){
            if(!step.unavailable.isEmpty())process(realtime::PointPartitionBatch{step.samples.identity,step.samples.sessionEpoch,{}},step.unavailable);
            if(!step.baseline&&!step.samples.updates.isEmpty())process(step.samples,{});
        }}else process(work.batch,work.unavailablePoints);
    }
}
}
