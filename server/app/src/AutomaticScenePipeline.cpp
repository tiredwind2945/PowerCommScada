#include "powercommscada/app/AutomaticScenePipeline.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <algorithm>
#include <QThread>
#include <limits>
namespace powercommscada::app {
using namespace control;
namespace {
QString sourceKey(const realtime::PointPartitionIdentity &id,QStringView point){return id.projectId+QChar(0x1f)+id.nodeId+QChar(0x1f)+point;}
bool sameSource(const realtime::PointPartitionIdentity &a,const realtime::PointPartitionIdentity &b){
    return a.projectId==b.projectId&&a.nodeId==b.nodeId&&a.instanceId==b.instanceId&&a.configRevision==b.configRevision&&a.streamId==b.streamId;
}
}
AutomaticScenePipeline::AutomaticScenePipeline(ControlHttpBackendFactory backend,ControlHttpApi::RuntimeProvider runtime,
    ControlHttpApi::Dispatch dispatch,bool enabled,AlarmPermit permit,bool protocolEnabled):m_backend(std::move(backend)),m_runtime(std::move(runtime)),m_dispatch(std::move(dispatch)),m_enabled(enabled),m_protocolEnabled(protocolEnabled),m_alarmPermit(std::move(permit)) {
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);
}
AutomaticScenePipeline::~AutomaticScenePipeline(){stop();}
void AutomaticScenePipeline::resume(){QMutexLocker lock(&m_mutex);if(!m_running){m_stopping=false;++m_generation;m_latestSources.clear();m_activeRun.reset();}}
void AutomaticScenePipeline::invalidate(){QMutexLocker lock(&m_mutex);++m_generation;m_latestSources.clear();if(m_activeRun)m_activeRun->valid=false;}
void AutomaticScenePipeline::stop(){ {QMutexLocker lock(&m_mutex);m_stopping=true;++m_generation;m_pending.clear();m_latestSources.clear();if(m_activeRun)m_activeRun->valid=false;m_updates=m_bytes=0;} m_pool.waitForDone(); }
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
    if(!work.transition)observeLocked(work.batch);
    if(m_stopping||work.batch.updates.isEmpty()||work.batch.updates.size()>1024||m_pending.size()>=MaximumJobs
       ||m_updates+work.batch.updates.size()>MaximumUpdates||m_bytes+work.bytes>MaximumBytes){++m_rejected;++m_generation;m_latestSources.clear();if(m_activeRun)m_activeRun->valid=false;return false;}
    work.generation=m_generation.load();m_updates+=work.batch.updates.size();m_bytes+=work.bytes;m_pending.push_back(std::move(work));
    if(!m_running){m_running=true;m_pool.start([this]{drain();});}return true;
}
void AutomaticScenePipeline::observeLocked(const realtime::PointPartitionBatch &batch){
    // Called synchronously at accepted input admission, including while the sole
    // drain worker waits for a prior action's independent feedback.
    if(m_activeRun&&m_activeRun->valid&&batch.identity.projectId==m_activeRun->source.identity.projectId
        &&batch.identity.nodeId==m_activeRun->source.identity.nodeId
        &&(!sameSource(batch.identity,m_activeRun->source.identity)||batch.sessionEpoch!=m_activeRun->source.epoch))m_activeRun->valid=false;
    for(const auto &update:batch.updates){
        if(m_activeRun&&m_activeRun->valid&&batch.identity.projectId==m_activeRun->source.identity.projectId
            &&batch.identity.nodeId==m_activeRun->source.identity.nodeId&&update.point.pointId==m_activeRun->trigger.pointId){
            if(update.point.sourceGeneration!=m_activeRun->source.sourceGeneration
                ||rules::AutomaticScenes::condition(m_activeRun->trigger,update.point)!=std::optional<bool>(true))m_activeRun->valid=false;
            else m_activeRun->source.sequence=std::max(m_activeRun->source.sequence,update.sequence);
        }
        const auto key=sourceKey(batch.identity,update.point.pointId);
        if(!m_latestSources.contains(key)&&m_latestSources.size()>=MaximumTrackedSources){
            ++m_rejected;++m_generation;m_latestSources.clear();if(m_activeRun)m_activeRun->valid=false;
        }
        const SourceStamp next{batch.identity,batch.sessionEpoch,update.point.sourceGeneration,update.sequence,update.point.bindingId};
        const auto old=m_latestSources.constFind(key);
        if(old==m_latestSources.cend()||!sameSource(old->identity,batch.identity)||old->epoch!=batch.sessionEpoch||update.sequence>old->sequence)m_latestSources.insert(key,next);
    }
}
quint64 AutomaticScenePipeline::beginPointRun(const ControlSceneTrigger &trigger,const Work &work,const realtime::PointPartitionUpdate &update){
    QMutexLocker lock(&m_mutex);
    const auto latest=m_latestSources.constFind(sourceKey(work.batch.identity,update.point.pointId));
    if(m_stopping||work.generation!=m_generation.load()||latest==m_latestSources.cend()
        ||!sameSource(latest->identity,work.batch.identity)||latest->epoch!=work.batch.sessionEpoch
        ||latest->sourceGeneration!=update.point.sourceGeneration||latest->bindingId!=update.point.bindingId
        ||latest->sequence!=update.sequence||rules::AutomaticScenes::condition(trigger,update.point)!=std::optional<bool>(true)
        ||m_runSerial==std::numeric_limits<quint64>::max())return 0;
    m_activeRun=ActiveRun{trigger,*latest,++m_runSerial,true};return m_runSerial;
}
bool AutomaticScenePipeline::pointRunValid(quint64 serial){QMutexLocker lock(&m_mutex);return m_activeRun&&m_activeRun->serial==serial&&m_activeRun->valid;}
void AutomaticScenePipeline::endPointRun(quint64 serial){QMutexLocker lock(&m_mutex);if(m_activeRun&&m_activeRun->serial==serial)m_activeRun.reset();}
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
    const auto continuity=work.transition?quint64(0):beginPointRun(trigger,work,update);
    struct EndRun{std::function<void()> end;~EndRun(){if(end)end();}} guard{[&]{if(continuity)endPointRun(continuity);}};
    const auto actor=backend.systemActor(trigger.systemId,set.projectId);
    const auto reject=[&](QString reason){++m_rejected;backend.recordRejected(actor.value_or(ControlActor{trigger.systemId,{},0,true}),set.projectId,{}, {},u"control.request",reason,scene.sceneId);};
    if(!actor){reject("CONTROL_AUTOMATIC_SUBJECT_DENIED");return;}
    if(!work.transition&&!continuity){reject("CONTROL_AUTOMATIC_SOURCE_SUPERSEDED");return;}
    ControlTarget source;source.nodeId=trigger.nodeId;source.pointId=trigger.pointId;source.targetBindingId=trigger.bindingId;
    source.configRevision=set.revisionId;source.sourceGeneration=QString::number(update.point.sourceGeneration);
    const auto valid=[&](){
        if(work.generation!=m_generation.load())return false;
        if(!work.transition&&!pointRunValid(continuity))return false;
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
        },m_enabled,{},m_protocolEnabled?ProtocolExecutionPolicy::AutomaticScenes:ProtocolExecutionPolicy::Disabled);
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
