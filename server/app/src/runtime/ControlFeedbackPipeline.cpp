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
bool ControlFeedbackPipeline::submit(std::optional<realtime::PointPartitionBatch> batch){
    if(!m_enabled)return true;QMutexLocker lock(&m_mutex);if(m_stopping)return false;
    const auto count=batch?batch->updates.size():0;
    qsizetype bytes=1024;if(batch)for(const auto &u:batch->updates){bytes+=1024+(u.point.pointId.size()+u.point.bindingId.size()+u.point.channelId.size())*2;
        if(const auto *v=std::get_if<QString>(&u.point.value))bytes+=v->size()*2;
        if(const auto *v=std::get_if<realtime::EnumerationValue>(&u.point.value))bytes+=v->code.size()*2;
        if(u.point.quality.raw)bytes+=u.point.quality.raw->protocol.size()*2;
    }
    // Timer sweeps need only one outstanding slot; live events are never merged.
    if(!batch&&m_running&&!m_pending.empty()&&!m_pending.back().batch)return true;
    if(count>1024||m_pending.size()>=64||m_updates+count>8192||m_bytes+bytes>8*1024*1024){m_lost=true;++m_rejected;return false;}
    m_updates+=count;m_bytes+=bytes;m_pending.push_back({std::move(batch),bytes});
    if(!m_running){m_running=true;m_pool.start([this]{drain();});}return true;
}
void ControlFeedbackPipeline::drain(){
    for(;;){std::optional<realtime::PointPartitionBatch> batch;
        {QMutexLocker lock(&m_mutex);if(m_stopping||m_pending.empty()){m_running=false;return;}m_bytes-=m_pending.front().bytes;batch=std::move(m_pending.front().batch);m_pending.pop_front();m_updates-=batch?batch->updates.size():0;}
        try{
            auto backend=m_backend?m_backend():nullptr;if(!backend){m_lost=true;++m_rejected;continue;}
            auto &repo=backend->repository();auto rows=repo.pendingFeedback(batch?QStringView(batch->identity.projectId):QStringView{});
            if(!rows){m_lost=true;++m_rejected;continue;}
            control::ControlService service(repo,{},m_runtime,{},false);
            for(const auto &command:rows.value()){
                auto result=service.observeFeedback(command.projectId,command.commandId,batch?&*batch:nullptr,QDateTime::currentDateTimeUtc(),m_lost.load());
                if(!result.succeeded()&&result.outcome!=control::ControlOutcome::Conflict){m_lost=true;++m_rejected;}
            }
        }catch(...){m_lost=true;++m_rejected;}
    }
}
}
