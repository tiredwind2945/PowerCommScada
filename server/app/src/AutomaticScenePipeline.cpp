#include "powercommscada/app/AutomaticScenePipeline.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <algorithm>
#include <QThread>
namespace powercommscada::app {
using namespace control;
AutomaticScenePipeline::AutomaticScenePipeline(ControlHttpBackendFactory backend,ControlHttpApi::RuntimeProvider runtime,
    ControlHttpApi::Dispatch dispatch,bool enabled,AlarmPermit permit):m_backend(std::move(backend)),m_runtime(std::move(runtime)),m_dispatch(std::move(dispatch)),m_enabled(enabled),m_alarmPermit(std::move(permit)) {
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);
}
AutomaticScenePipeline::~AutomaticScenePipeline(){stop();}
void AutomaticScenePipeline::resume(){QMutexLocker lock(&m_mutex);if(!m_running){m_stopping=false;++m_generation;}}
void AutomaticScenePipeline::invalidate(){++m_generation;}
void AutomaticScenePipeline::stop(){ {QMutexLocker lock(&m_mutex);m_stopping=true;++m_generation;m_pending.clear();m_updates=m_bytes=0;} m_pool.waitForDone(); }
bool AutomaticScenePipeline::live(realtime::PointPartitionBatch batch){return submit({std::move(batch),{},0,0});}
bool AutomaticScenePipeline::alarm(const alarm::AlarmTransition &transition,quint64 epoch){
    if(transition.kind!=alarm::AlarmTransitionKind::Activated)return true;
    // Only the live processor's post-commit observer calls this method.
    realtime::PointPartitionBatch batch;batch.identity=transition.identity;batch.sessionEpoch=epoch;batch.updates={{transition.sequence,transition.point}};
    Work work{std::move(batch),transition,0,0};
    if(m_alarmPermit){work.alarmPermit=m_alarmPermit(transition);if(work.alarmPermit.isEmpty())return true;}
    return submit(std::move(work));
}
bool AutomaticScenePipeline::submit(Work work){
    if(!m_enabled)return true;
    work.bytes=1024;for(const auto &u:work.batch.updates){work.bytes+=1024;
        if(const auto *s=std::get_if<QString>(&u.point.value))work.bytes+=s->size()*2;
        if(const auto *s=std::get_if<realtime::EnumerationValue>(&u.point.value))work.bytes+=s->code.size()*2;}
    QMutexLocker lock(&m_mutex);
    if(m_stopping||work.batch.updates.isEmpty()||work.batch.updates.size()>1024||m_pending.size()>=MaximumJobs
       ||m_updates+work.batch.updates.size()>MaximumUpdates||m_bytes+work.bytes>MaximumBytes){++m_rejected;++m_generation;return false;}
    work.generation=m_generation.load();m_updates+=work.batch.updates.size();m_bytes+=work.bytes;m_pending.push_back(std::move(work));
    if(!m_running){m_running=true;m_pool.start([this]{drain();});}return true;
}
void AutomaticScenePipeline::drain(){
    for(;;){Work work;{QMutexLocker lock(&m_mutex);if(m_pending.empty()||m_stopping){m_running=false;return;}
        work=std::move(m_pending.front());m_pending.pop_front();m_updates-=work.batch.updates.size();m_bytes-=work.bytes;}
        if(work.generation!=m_generation.load())continue;
        if(m_baselineGeneration!=work.generation){m_edges.reset();m_baselineGeneration=work.generation;}
        try {
            auto backend=m_backend?m_backend():nullptr;if(!backend){++m_rejected;invalidate();continue;}
            auto loaded=backend->repository().findPublishedTargets(work.batch.identity.projectId);
            if(!loaded){++m_rejected;invalidate();continue;}
            if(!loaded.value())continue;const auto &set=*loaded.value();
            if(set.revisionId!=work.batch.identity.configRevision||!validateControlTargetSet(set))continue;
            for(const auto &update:work.batch.updates)for(const auto &scene:set.scenes){
                if(!scene.enabled||!scene.trigger)continue;const auto &t=*scene.trigger;
                bool fire=false;
                if(work.transition)fire=t.kind=="alarmActivated"&&t.ruleId==work.transition->ruleId
                    &&t.nodeId==work.batch.identity.nodeId&&t.pointId==update.point.pointId&&t.bindingId==update.point.bindingId;
                else fire=m_edges.edge(set,scene,work.batch,update);
                if(fire)execute(*backend,set,scene,work,update);
            }
        } catch(...) {++m_rejected;invalidate();}
    }
}
void AutomaticScenePipeline::execute(IControlHttpBackend &backend,const ControlTargetSet &set,const ControlScene &scene,
    const Work &work,const realtime::PointPartitionUpdate &update){
    const auto &trigger=*scene.trigger;
    const auto actor=backend.systemActor(trigger.systemId,set.projectId);
    const auto reject=[&](QString reason){++m_rejected;backend.recordRejected(actor.value_or(ControlActor{trigger.systemId,{},0,true}),set.projectId,{}, {},u"control.request",reason,scene.sceneId);};
    if(!actor){reject("CONTROL_AUTOMATIC_SUBJECT_DENIED");return;}
    ControlTarget source;source.nodeId=trigger.nodeId;source.pointId=trigger.pointId;source.targetBindingId=trigger.bindingId;
    source.configRevision=set.revisionId;source.sourceGeneration=QString::number(update.point.sourceGeneration);
    const auto valid=[&](){
        if(work.generation!=m_generation.load())return false;
        if(work.transition&&m_alarmPermit&&(work.alarmPermit.isEmpty()||m_alarmPermit(*work.transition)!=work.alarmPermit))return false;
        auto state=m_runtime?m_runtime(set.projectId,source):std::nullopt;
        if(!state||!state->nodeOnline||!state->current||!state->goodQuality||state->configRevision!=set.revisionId
           ||state->streamId!=work.batch.identity.streamId||state->sourceGeneration!=source.sourceGeneration||state->sessionEpoch!=work.batch.sessionEpoch)return false;
        if(work.transition&&(!state->observation||state->observation->receivedTime.seconds!=update.point.receivedTime.seconds||state->observation->receivedTime.nanos!=update.point.receivedTime.nanos))return false;
        if(!work.transition&&(!state->observation||rules::AutomaticScenes::condition(trigger,*state->observation)!=std::optional<bool>(true)))return false;
        const auto now=QDateTime::currentDateTimeUtc();
        if(!backend.authorize(*actor,u"point.read",source,set.projectId,now))return false;
        for(const auto &step:scene.steps){auto target=std::find_if(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==step.targetId;});
            if(target==set.targets.cend()||!backend.authorize(*actor,u"control.request",*target,set.projectId,now))return false;}
        return true;
    };
    if(!valid()){reject("CONTROL_AUTOMATIC_SOURCE_INVALID");return;}
    const auto input=QJsonDocument(QJsonArray{set.projectId,set.revisionId,scene.sceneId,work.batch.identity.nodeId,
        work.batch.identity.instanceId,work.batch.identity.streamId,QString::number(update.sequence),
        work.transition?work.transition->transitionId:QString{}}).toJson(QJsonDocument::Compact);
    const auto run=QString::fromLatin1(QCryptographicHash::hash(input,QCryptographicHash::Sha256).toHex().first(32));
    // Any previously submitted step forbids replay of this event, even after a crash.
    auto existing=backend.repository().findCommand(set.projectId,controlSceneCommandId(scene.sceneId,run,0));
    if(!existing){reject("CONTROL_AUTOMATIC_STORAGE_UNAVAILABLE");return;}
    if(existing.value())return;
    const auto deadline=QDateTime::currentDateTimeUtc().addSecs(120);
    for(qsizetype i=0;i<scene.steps.size();++i){
        if(!valid()){reject("CONTROL_AUTOMATIC_REVOKED");return;}
        QJsonObject receipt;
        auto authorize=[&](const auto &a,QStringView p,const auto &t,QStringView project,const auto &now){return valid()&&backend.authorize(a,p,t,project,now);};
        ControlService service(backend.repository(),authorize,m_runtime,[&](const ControlCommand &command){
            const auto finalAuthorize=[&](){
                return valid()&&service.dispatchAuthorizationBlockReason(command,QDateTime::currentDateTimeUtc()).isEmpty();
            };
            if(!finalAuthorize())return ControlDispatchOutcome::NotSent;
            receipt=m_dispatch?m_dispatch(command,finalAuthorize):QJsonObject{};
            if(receipt.value("notSent").toBool())return ControlDispatchOutcome::NotSent;
            return receipt.isEmpty()||receipt.value("state")==QJsonValue("result_unknown")?ControlDispatchOutcome::ResultUnknown:ControlDispatchOutcome::Sent;
        },m_enabled);
        auto result=service.requestSceneStep(set.projectId,set.revisionId,scene.sceneId,run,i,deadline,*actor,QDateTime::currentDateTimeUtc());
        if(result.succeeded()&&result.command->status==ControlStatus::Ready){result=service.dispatch(set.projectId,result.command->commandId,result.command->rowVersion,QDateTime::currentDateTimeUtc());
            if(result.succeeded()&&result.command->status==ControlStatus::Sent){ControlStatus status;
                if(!parseControlStatus(receipt.value("state").toString(),&status))status=ControlStatus::ResultUnknown;
                result=service.receipt(set.projectId,result.command->commandId,result.command->executionGeneration,status,receipt.value("reasonCode").toString(),QDateTime::currentDateTimeUtc());}}
        while(result.succeeded()&&result.command->status==ControlStatus::Sent&&result.command->feedbackEvidence
            &&result.command->feedbackEvidence->protocolCompletedAtUtc.isValid()){
            if(!valid()){reject("CONTROL_AUTOMATIC_REVOKED");return;}
            if(QDateTime::currentDateTimeUtc()>=result.command->feedbackEvidence->deadlineUtc){result=service.observeFeedback(set.projectId,result.command->commandId,nullptr,QDateTime::currentDateTimeUtc());break;}
            QThread::msleep(25);auto pending=backend.repository().findCommand(set.projectId,result.command->commandId);
            if(!pending||!pending.value()){reject("CONTROL_AUTOMATIC_STORAGE_UNAVAILABLE");return;}result.command=*pending.value();
        }
        if(!result.succeeded()||result.command->status!=ControlStatus::ProtocolCompleted){reject(result.reasonCode.isEmpty()?QStringLiteral("CONTROL_AUTOMATIC_STOPPED"):result.reasonCode);return;}
    }
    ++m_completed;
}
}
