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
std::optional<bool> observedBoolean(const realtime::PointState &point){
    const auto &quality=point.quality;
    const auto value=std::get_if<bool>(&point.value);
    if(!value||quality.validity!=realtime::Validity::Good||quality.freshness!=realtime::Freshness::Fresh
       ||quality.test||quality.substituted)return {};
    return *value;
}
bool continuousReception(realtime::UtcInstant previous,realtime::UtcInstant next){
    if(next.seconds<previous.seconds||(next.seconds==previous.seconds&&next.nanos<previous.nanos))return false;
    const auto seconds=quint64(next.seconds)-quint64(previous.seconds);
    // Legacy boolean permissives expire after 30 seconds.
    return seconds<30||(seconds==30&&next.nanos<=previous.nanos);
}
QString recoveryStopScene(const ControlTargetSet &set,const ControlScene &startScene,const ControlTarget &start){
    const auto &high=*startScene.trigger;
    if(startScene.steps.size()!=1||high.kind!="pointBoolean"||high.value!="true"||start.action!=ControlAction::Start
        ||start.equipmentId.isEmpty()||!start.feedback)return {};
    QString matched;
    for(const auto &scene:set.scenes){
        if(!scene.enabled||scene.steps.size()!=1||!scene.trigger)continue;
        const auto &low=*scene.trigger;
        if(low.kind!="pointBoolean"||low.value!="false"||low.nodeId!=high.nodeId||low.pointId!=high.pointId
            ||low.bindingId!=high.bindingId||low.systemId!=high.systemId)continue;
        const auto stop=std::find_if(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==scene.steps.first().targetId;});
        if(stop==set.targets.cend()||!stop->enabled||stop->action!=ControlAction::Stop||stop->equipmentId!=start.equipmentId
            ||stop->nodeId!=start.nodeId||stop->pointId!=start.pointId||stop->targetBindingId!=start.targetBindingId
            ||stop->sourceGeneration!=start.sourceGeneration||stop->executionMode!=start.executionMode||!stop->feedback)continue;
        const auto &off=*stop->feedback;
        const auto &on=*start.feedback;
        if(off.pointId!=on.pointId||off.bindingId!=on.bindingId||off.sourceGeneration!=on.sourceGeneration||off.expectedValue==on.expectedValue)continue;
        if(!matched.isEmpty())return {};
        matched=scene.sceneId;
    }
    return matched;
}
}
AutomaticScenePipeline::AutomaticScenePipeline(ControlHttpBackendFactory backend,ControlHttpApi::RuntimeProvider runtime,
    ControlHttpApi::Dispatch dispatch,bool enabled,AlarmPermit permit,bool protocolEnabled,AlarmDependencies dependencies):m_backend(std::move(backend)),m_runtime(std::move(runtime)),m_dispatch(std::move(dispatch)),m_enabled(enabled),m_protocolEnabled(protocolEnabled),m_alarmPermit(std::move(permit)),m_alarmDependencies(std::move(dependencies)) {
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);
}
AutomaticScenePipeline::~AutomaticScenePipeline(){stop();}
void AutomaticScenePipeline::resume(){QMutexLocker lock(&m_mutex);if(!m_running){m_stopping=false;++m_generation;m_latestSources.clear();m_scopeChanges.clear();m_activeRun.reset();}}
void AutomaticScenePipeline::invalidate(){QMutexLocker lock(&m_mutex);++m_generation;m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;}
void AutomaticScenePipeline::stop(){ {QMutexLocker lock(&m_mutex);m_stopping=true;++m_generation;m_pending.clear();m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;m_updates=m_bytes=0;} m_pool.waitForDone(); }
bool AutomaticScenePipeline::live(realtime::PointPartitionBatch batch){return submit({std::move(batch),{},0,0});}
bool AutomaticScenePipeline::coverageBoundary(realtime::PointPartitionBatch baselines,QSet<QString> points){
    if(!baselines.sessionEpoch||points.isEmpty())return false;
    for(const auto &update:baselines.updates)if(!points.contains(update.point.pointId))return false;
    Work work{std::move(baselines),{},0,0};work.boundaryPoints=std::move(points);
    return submit(std::move(work));
}
bool AutomaticScenePipeline::evidence(std::shared_ptr<const realtime::PointEvidencePlan> plan,std::shared_ptr<realtime::EvidenceCommit> commit){
    if(!m_enabled)return true;
    if(!plan||!commit||plan->evidence.changes.isEmpty()||plan->evidence.changes.size()>1024)return false;
    QMutexLocker lock(&m_mutex);
    const auto reject=[&]{++m_rejected;++m_generation;m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;return false;};
    if(m_stopping||m_pending.size()>=MaximumJobs||m_updates+plan->records>MaximumUpdates
        ||m_bytes+plan->bytes>MaximumBytes||quint64(plan->steps.size())>std::numeric_limits<quint64>::max()-m_admission)return reject();
    Work work;work.bytes=plan->bytes;work.records=plan->records;work.commit=std::move(commit);work.generation=m_generation.load();
    for(const auto &step:plan->steps){
        Work item;item.batch=step.samples;item.boundaryPoints=step.unavailable;item.generation=work.generation;item.admission=++m_admission;
        for(const auto &point:item.boundaryPoints){
            const auto key=sourceKey(item.batch.identity,point);
            if(!m_scopeChanges.contains(key)&&m_scopeChanges.size()>=MaximumTrackedSources)return reject();
            m_scopeChanges[key]=item.admission;m_latestSources.remove(key);
            if(m_activeRun&&m_activeRun->source.identity.projectId==item.batch.identity.projectId
                &&m_activeRun->dependencies.contains({item.batch.identity.nodeId,point}))m_activeRun->valid=false;
        }
        observeLocked(item.batch);work.steps.append(std::move(item));
    }
    m_updates+=work.records;m_bytes+=work.bytes;m_pending.push_back(std::move(work));
    if(!m_running){m_running=true;m_pool.start([this]{drain();});}return true;
}
bool AutomaticScenePipeline::alarm(const alarm::AlarmTransition &transition,quint64 epoch){
    if(transition.kind!=alarm::AlarmTransitionKind::Activated)return true;
    // Only the live processor's post-commit observer calls this method.
    realtime::PointPartitionBatch batch;batch.identity=transition.identity;batch.sessionEpoch=epoch;batch.updates={{transition.sequence,transition.point}};
    Work work{std::move(batch),transition,0,0};
    if(m_alarmPermit){work.alarmPermit=m_alarmPermit(transition);if(work.alarmPermit.isEmpty())return true;}
    if(m_alarmDependencies){
        work.alarmDependencies=m_alarmDependencies(transition,work.alarmPermit);
        if(work.alarmDependencies.isEmpty() || work.alarmDependencies.size()>128)return true;
    }
    return submit(std::move(work));
}
bool AutomaticScenePipeline::submit(Work work){
    if(!m_enabled)return true;
    work.bytes=1024;for(const auto &u:work.batch.updates){work.bytes+=1024;
        if(const auto *s=std::get_if<QString>(&u.point.value))work.bytes+=s->size()*2;
        if(const auto *s=std::get_if<realtime::EnumerationValue>(&u.point.value))work.bytes+=s->code.size()*2;}
    QMutexLocker lock(&m_mutex);
    const auto count=work.batch.updates.size()+work.boundaryPoints.size();
    for(const auto &point:work.boundaryPoints)work.bytes+=128+point.size()*2;
    for(const auto &source:work.alarmDependencies)work.bytes+=128+(source.nodeId.size()+source.pointId.size())*2;
    if(m_admission==std::numeric_limits<quint64>::max()){
        ++m_rejected;++m_generation;m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;return false;
    }
    work.admission=++m_admission;
    if(!work.boundaryPoints.isEmpty()){
        for(const auto &point:work.boundaryPoints){
            const auto key=sourceKey(work.batch.identity,point);
            if(!m_scopeChanges.contains(key)&&m_scopeChanges.size()>=MaximumTrackedSources){
                ++m_rejected;++m_generation;m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;return false;
            }
            m_scopeChanges[key]=work.admission;m_latestSources.remove(key);
            if(m_activeRun&&m_activeRun->source.identity.projectId==work.batch.identity.projectId
                &&m_activeRun->dependencies.contains({work.batch.identity.nodeId,point}))m_activeRun->valid=false;
        }
    }
    observeLocked(work.batch);
    if(m_stopping||count==0||count>1024||m_pending.size()>=MaximumJobs
       ||m_updates+count>MaximumUpdates||m_bytes+work.bytes>MaximumBytes){++m_rejected;++m_generation;m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;return false;}
    work.generation=m_generation.load();m_updates+=count;m_bytes+=work.bytes;m_pending.push_back(std::move(work));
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
            ++m_rejected;++m_generation;m_latestSources.clear();m_scopeChanges.clear();if(m_activeRun)m_activeRun->valid=false;
        }
        const auto old=m_latestSources.constFind(key);
        const bool sameStream=old!=m_latestSources.cend()&&sameSource(old->identity,batch.identity)&&old->epoch==batch.sessionEpoch;
        if(sameStream&&update.sequence<=old->sequence)continue;
        SourceStamp next{batch.identity,batch.sessionEpoch,update.point.sourceGeneration,update.sequence,update.point.bindingId,
            observedBoolean(update.point),update.point.receivedTime,m_admission,update.sequence};
        if(sameStream&&old->bindingId==next.bindingId&&old->sourceGeneration==next.sourceGeneration
           &&next.booleanValue&&old->booleanValue==next.booleanValue&&continuousReception(old->received,next.received)){
            next.unchangedSinceAdmission=old->unchangedSinceAdmission;
            next.unchangedSinceSequence=old->unchangedSinceSequence;
        }
        m_latestSources.insert(key,std::move(next));
    }
}
bool AutomaticScenePipeline::modeContinuous(const ControlTarget &target,const ControlRuntimeState &runtime,const Work &work,
    const realtime::PointPartitionUpdate &update,const rules::AutomaticScenes::Edge &edge){
    if(!runtime.observation)return false;
    const auto &sample=*runtime.observation;
    const auto value=observedBoolean(sample);
    if(!value||sample.pointId!=target.pointId||sample.bindingId!=target.targetBindingId
       ||QString::number(sample.sourceGeneration)!=target.sourceGeneration)return false;
    auto id=work.batch.identity;
    id.nodeId=target.nodeId;
    QMutexLocker lock(&m_mutex);
    const auto stamp=m_latestSources.constFind(sourceKey(id,target.pointId));
    if(stamp==m_latestSources.cend()){
        // A full snapshot resets this index. The permit may still be established
        // by that baseline if its actual observation predates the live edge.
        const auto triggerTime=update.point.receivedTime;
        return edge.sequence==update.sequence&&continuousReception(sample.receivedTime,triggerTime)
            &&(sample.receivedTime.seconds<triggerTime.seconds||sample.receivedTime.nanos<triggerTime.nanos);
    }
    if(stamp->identity.configRevision!=target.configRevision||stamp->identity.streamId!=runtime.streamId
       ||stamp->epoch!=runtime.sessionEpoch||stamp->bindingId!=sample.bindingId||stamp->sourceGeneration!=sample.sourceGeneration
       ||stamp->booleanValue!=value||stamp->received.seconds!=sample.receivedTime.seconds||stamp->received.nanos!=sample.receivedTime.nanos)
        return false;
    if(stamp->unchangedSinceAdmission>edge.admission)return false;
    // Within one batch the partition sequence orders the individual contacts.
    return target.nodeId!=work.batch.identity.nodeId||(sameSource(stamp->identity,work.batch.identity)
        &&stamp->epoch==work.batch.sessionEpoch&&stamp->unchangedSinceSequence<=edge.sequence);
}
void AutomaticScenePipeline::markRecoveryWindow(const Work &origin,quint64 afterAdmission,const RecoveryWindow &window){
    const auto marker=std::make_shared<const RecoveryWindow>(window);
    QMutexLocker lock(&m_mutex);
    const auto mark=[&](Work &item){
        if(item.generation!=origin.generation||item.admission<=afterAdmission||item.transition||!item.boundaryPoints.isEmpty()
            ||!sameSource(item.batch.identity,origin.batch.identity)||item.batch.sessionEpoch!=origin.batch.sessionEpoch)return;
        item.recovery=marker;
    };
    for(auto &item:m_pending){
        if(item.steps.isEmpty())mark(item);
        else for(auto &step:item.steps)mark(step);
    }
}
quint64 AutomaticScenePipeline::beginPointRunLocked(const ControlSceneTrigger &trigger,const Work &work,
    const realtime::PointPartitionUpdate &update,const QSet<realtime::PointDependencySource> &dependencies,const rules::AutomaticScenes::Edge &edge){
    const auto latest=m_latestSources.constFind(sourceKey(work.batch.identity,update.point.pointId));
    if(m_stopping||work.generation!=m_generation.load()||latest==m_latestSources.cend()
        ||!sameSource(latest->identity,work.batch.identity)||latest->epoch!=work.batch.sessionEpoch
        ||latest->sourceGeneration!=update.point.sourceGeneration||latest->bindingId!=update.point.bindingId
        ||latest->sequence!=update.sequence||(!work.transition&&rules::AutomaticScenes::condition(trigger,update.point)!=std::optional<bool>(true))
        ||(edge.deadline.isValid()&&QDateTime::currentDateTimeUtc()>=edge.deadline)||m_runSerial==std::numeric_limits<quint64>::max())return 0;
    for(const auto &dependency:dependencies){
        auto identity=work.batch.identity;identity.nodeId=dependency.nodeId;
        if(m_scopeChanges.value(sourceKey(identity,dependency.pointId))>edge.admission)return 0;
    }
    m_activeRun=ActiveRun{trigger,*latest,++m_runSerial,true,dependencies};return m_runSerial;
}
bool AutomaticScenePipeline::pointRunValid(quint64 serial){QMutexLocker lock(&m_mutex);return m_activeRun&&m_activeRun->serial==serial&&m_activeRun->valid;}
void AutomaticScenePipeline::endPointRun(quint64 serial){QMutexLocker lock(&m_mutex);if(m_activeRun&&m_activeRun->serial==serial)m_activeRun.reset();}
void AutomaticScenePipeline::drain(){
    for(;;){Work work;{QMutexLocker lock(&m_mutex);if(m_pending.empty()||m_stopping){m_running=false;return;}
        work=std::move(m_pending.front());m_pending.pop_front();m_updates-=work.steps.isEmpty()?work.batch.updates.size()+work.boundaryPoints.size():work.records;m_bytes-=work.bytes;}
        if(work.commit&&!work.commit->wait()){
            // Aborted observations cannot bridge an edge to a later live refresh.
            for(const auto &step:work.steps){
                const auto plan=m_dependencyPlans.constFind(step.batch.identity.projectId);
                if(plan==m_dependencyPlans.cend())continue;
                QSet<realtime::PointDependencySource> affected;
                for(const auto &p:step.boundaryPoints)affected.insert({step.batch.identity.nodeId,p});
                for(const auto &u:step.batch.updates)affected.insert({step.batch.identity.nodeId,u.point.pointId});
                m_edges.reset(step.batch.identity.projectId,plan->index->affected(affected));
            }
            continue;
        }
        if(work.steps.isEmpty())process(work);else for(const auto &step:work.steps)process(step);
    }
}
void AutomaticScenePipeline::process(const Work &work){
        if(work.generation!=m_generation.load())return;
        if(m_baselineGeneration!=work.generation){m_edges.reset();m_baselineGeneration=work.generation;}
        try {
            auto backend=m_backend?m_backend():nullptr;if(!backend){++m_rejected;invalidate();return;}
            auto loaded=backend->repository().findPublishedTargets(work.batch.identity.projectId);
            if(!loaded){++m_rejected;invalidate();return;}
            if(!loaded.value())return;const auto &set=*loaded.value();
            if(set.revisionId!=work.batch.identity.configRevision||!validateControlTargetSet(set))return;
            const auto fingerprint=QCryptographicHash::hash(encodeControlTargetSet(set),QCryptographicHash::Sha256);
            auto plan=m_dependencyPlans.constFind(set.projectId);
            if(plan==m_dependencyPlans.cend()||plan->fingerprint!=fingerprint){
                auto index=rules::AutomaticScenes::dependencyIndex(set);
                if(!index){++m_rejected;invalidate();return;}
                if(plan==m_dependencyPlans.cend()&&m_dependencyPlans.size()>=MaximumTrackedSources){++m_rejected;invalidate();return;}
                if(plan!=m_dependencyPlans.cend()){
                    QSet<QString> changedScenes;
                    for(const auto &scene:set.scenes)changedScenes.insert(scene.sceneId);
                    m_edges.reset(set.projectId,changedScenes);
                }
                m_dependencyPlans.insert(set.projectId,{fingerprint,std::make_shared<const realtime::PointDependencyIndex>(std::move(*index))});
                plan=m_dependencyPlans.constFind(set.projectId);
            }
            if(!work.boundaryPoints.isEmpty()){
                QSet<realtime::PointDependencySource> sources;
                for(const auto &point:work.boundaryPoints)sources.insert({work.batch.identity.nodeId,point});
                m_edges.reset(set.projectId,plan->index->affected(sources));
                for(const auto &update:work.batch.updates)for(const auto &scene:set.scenes)
                    if(scene.trigger&&scene.trigger->nodeId==work.batch.identity.nodeId&&scene.trigger->pointId==update.point.pointId)
                        m_edges.baseline(set,scene,work.batch,update);
                return;
            }
            for(const auto &update:work.batch.updates)for(const auto &scene:set.scenes){
                if(!scene.enabled||!scene.trigger)continue;const auto &t=*scene.trigger;
                if(t.nodeId!=work.batch.identity.nodeId||t.pointId!=update.point.pointId)continue;
                const bool alarm=work.transition.has_value();
                if(alarm&&(t.kind!="alarmActivated"||t.ruleId!=work.transition->ruleId||t.bindingId!=update.point.bindingId))continue;
                std::optional<rules::AutomaticScenes::Edge> edge;
                quint64 continuity=0;
                {
                    QMutexLocker lock(&m_mutex);
                    if(alarm)edge=rules::AutomaticScenes::Edge{update.sequence,work.admission,{}};
                    else {
                        const auto latest=m_latestSources.constFind(sourceKey(work.batch.identity,t.pointId));
                        const bool newer=latest!=m_latestSources.cend()&&sameSource(latest->identity,work.batch.identity)
                            &&latest->epoch==work.batch.sessionEpoch&&latest->bindingId==update.point.bindingId
                            &&latest->sourceGeneration==update.point.sourceGeneration&&latest->sequence>update.sequence;
                        const auto deadline=work.recovery&&work.recovery->stopSceneId==scene.sceneId&&work.recovery->fingerprint==fingerprint
                            &&work.recovery->sourceGeneration==update.point.sourceGeneration
                            ?work.recovery->deadline:QDateTime{};
                        edge=m_edges.takeEdge(set,scene,work.batch,update,work.admission,newer,deadline);
                    }
                    if(edge){
                        auto dependencies=plan->index->sources(scene.sceneId);
                        dependencies.unite(work.alarmDependencies);
                        continuity=beginPointRunLocked(t,work,update,dependencies,*edge);
                    }
                }
                if(edge)execute(*backend,set,scene,work,update,*edge,continuity);
            }
        } catch(...) {++m_rejected;invalidate();}
}
void AutomaticScenePipeline::execute(IControlHttpBackend &backend,const ControlTargetSet &set,const ControlScene &scene,
    const Work &work,const realtime::PointPartitionUpdate &update,const rules::AutomaticScenes::Edge &edge,quint64 continuity){
    const auto &trigger=*scene.trigger;
    struct EndRun{std::function<void()> end;~EndRun(){if(end)end();}} guard{[&]{if(continuity)endPointRun(continuity);}};
    const auto actor=backend.systemActor(trigger.systemId,set.projectId);
    const auto reject=[&](QString reason){++m_rejected;backend.recordRejected(actor.value_or(ControlActor{trigger.systemId,{},0,true}),set.projectId,{}, {},u"control.request",reason,scene.sceneId);};
    if(!actor){reject("CONTROL_AUTOMATIC_SUBJECT_DENIED");return;}
    if(!continuity){reject("CONTROL_AUTOMATIC_SOURCE_SUPERSEDED");return;}
    ControlTarget source;source.nodeId=trigger.nodeId;source.pointId=trigger.pointId;source.targetBindingId=trigger.bindingId;
    source.configRevision=set.revisionId;source.sourceGeneration=QString::number(update.point.sourceGeneration);
    const auto valid=[&](){
        if(work.generation!=m_generation.load())return false;
        if(!pointRunValid(continuity))return false;
        if(work.transition&&m_alarmPermit&&(work.alarmPermit.isEmpty()||m_alarmPermit(*work.transition)!=work.alarmPermit))return false;
        if(work.transition&&m_alarmDependencies&&m_alarmDependencies(*work.transition,work.alarmPermit)!=work.alarmDependencies)return false;
        auto state=m_runtime?m_runtime(set.projectId,source):std::nullopt;
        if(!state||!state->nodeOnline||!state->current||!state->goodQuality||state->configRevision!=set.revisionId
           ||state->streamId!=work.batch.identity.streamId||state->sourceGeneration!=source.sourceGeneration||state->sessionEpoch!=work.batch.sessionEpoch)return false;
        if(work.transition&&(!state->observation||state->observation->receivedTime.seconds!=update.point.receivedTime.seconds||state->observation->receivedTime.nanos!=update.point.receivedTime.nanos))return false;
        if(!work.transition&&(!state->observation||rules::AutomaticScenes::condition(trigger,*state->observation)!=std::optional<bool>(true)))return false;
        const auto now=QDateTime::currentDateTimeUtc();
        if(!backend.authorize(*actor,u"point.read",source,set.projectId,now))return false;
        const auto available=[&](const ControlTarget &target,bool automaticOnly=false){
            const auto evidence=m_runtime?m_runtime(set.projectId,target):std::nullopt;
            return evidence&&evidence->nodeOnline&&evidence->current&&evidence->goodQuality
                &&evidence->configRevision==set.revisionId&&evidence->sourceGeneration==target.sourceGeneration
                &&(!automaticOnly||modeContinuous(target,*evidence,work,update,edge));
        };
        for(const auto &step:scene.steps){auto target=std::find_if(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==step.targetId;});
            if(target==set.targets.cend()||!backend.authorize(*actor,u"control.request",*target,set.projectId,now)||!available(*target))return false;
            for(const auto &permit:target->permissives){auto required=*target;required.pointId=permit.pointId;required.targetBindingId=permit.bindingId;required.sourceGeneration=permit.sourceGeneration;required.feedback.reset();required.permissives.clear();
                if(!backend.authorize(*actor,u"point.read",required,set.projectId,now)||!available(required,permit.automaticOnly))return false;}
            if(target->feedback){auto required=*target;required.pointId=target->feedback->pointId;required.targetBindingId=target->feedback->bindingId;required.sourceGeneration=target->feedback->sourceGeneration;required.feedback.reset();required.permissives.clear();
                if(!backend.authorize(*actor,u"point.read",required,set.projectId,now)||!available(required))return false;}
        }
        return true;
    };
    if(!valid()){reject("CONTROL_AUTOMATIC_SOURCE_INVALID");return;}
    const auto input=QJsonDocument(QJsonArray{set.projectId,set.revisionId,scene.sceneId,work.batch.identity.nodeId,
        work.batch.identity.instanceId,work.batch.identity.streamId,QString::number(edge.sequence),
        work.transition?work.transition->transitionId:QString{}}).toJson(QJsonDocument::Compact);
    const auto run=QString::fromLatin1(QCryptographicHash::hash(input,QCryptographicHash::Sha256).toHex().first(32));
    // Any previously submitted step forbids replay of this event, even after a crash.
    auto existing=backend.repository().findCommand(set.projectId,controlSceneCommandId(scene.sceneId,run,0));
    if(!existing){reject("CONTROL_AUTOMATIC_STORAGE_UNAVAILABLE");return;}
    if(existing.value())return;
    auto deadline=QDateTime::currentDateTimeUtc().addSecs(120);
    if(edge.deadline.isValid())deadline=std::min(deadline,edge.deadline);
    for(qsizetype i=0;i<scene.steps.size();++i){
        if(!valid()){reject("CONTROL_AUTOMATIC_REVOKED");return;}
        QJsonObject receipt;
        QString stopScene;
        quint64 beforeSend=0;
        auto authorize=[&](const auto &a,QStringView p,const auto &t,QStringView project,const auto &now){return valid()&&backend.authorize(a,p,t,project,now);};
        ControlService service(backend.repository(),authorize,m_runtime,[&](const ControlCommand &command){
            const auto finalAuthorize=[&](){
                return valid()&&service.dispatchAuthorizationBlockReason(command,QDateTime::currentDateTimeUtc()).isEmpty();
            };
            if(!finalAuthorize())return ControlDispatchOutcome::NotSent;
            stopScene=recoveryStopScene(set,scene,command.target);
            if(!stopScene.isEmpty()){QMutexLocker lock(&m_mutex);beforeSend=m_admission;}
            receipt=m_dispatch?m_dispatch(command,finalAuthorize):QJsonObject{};
            if(receipt.value("notSent").toBool())return ControlDispatchOutcome::NotSent;
            return receipt.isEmpty()||receipt.value("state")==QJsonValue("result_unknown")?ControlDispatchOutcome::ResultUnknown:ControlDispatchOutcome::Sent;
        },m_enabled,{},m_protocolEnabled?ProtocolExecutionPolicy::AutomaticScenes:ProtocolExecutionPolicy::Disabled);
        auto result=service.requestSceneStep(set.projectId,set.revisionId,scene.sceneId,run,i,deadline,*actor,QDateTime::currentDateTimeUtc());
        if(result.succeeded()&&result.command->status==ControlStatus::Ready){result=service.dispatch(set.projectId,result.command->commandId,result.command->rowVersion,QDateTime::currentDateTimeUtc());
            if(result.succeeded()&&result.command->status==ControlStatus::Sent){ControlStatus status;
                if(!parseControlStatus(receipt.value("state").toString(),&status))status=ControlStatus::ResultUnknown;
                result=service.receipt(set.projectId,result.command->commandId,result.command->executionGeneration,status,receipt.value("reasonCode").toString(),QDateTime::currentDateTimeUtc());}}
        bool runRevoked=false;
        while(result.succeeded()&&result.command->status==ControlStatus::Sent&&result.command->feedbackEvidence
            &&result.command->feedbackEvidence->protocolCompletedAtUtc.isValid()){
            if(work.generation!=m_generation.load()){reject("CONTROL_AUTOMATIC_REVOKED");return;}
            // A reversed trigger revokes further steps. Keep the FIFO behind the
            // dispatched command until its independent feedback or deadline settles it.
            if(!runRevoked)runRevoked=!valid();
            if(QDateTime::currentDateTimeUtc()>=result.command->feedbackEvidence->deadlineUtc){result=service.observeFeedback(set.projectId,result.command->commandId,nullptr,QDateTime::currentDateTimeUtc());break;}
            QThread::msleep(25);auto pending=backend.repository().findCommand(set.projectId,result.command->commandId);
            if(!pending||!pending.value()){reject("CONTROL_AUTOMATIC_STORAGE_UNAVAILABLE");return;}result.command=*pending.value();
        }
        if(!stopScene.isEmpty()&&result.succeeded()&&result.command->status==ControlStatus::ProtocolCompleted
            &&result.command->feedbackEvidence&&!result.command->feedbackEvidence->sample.isEmpty()){
            markRecoveryWindow(work,beforeSend,{stopScene,m_dependencyPlans.value(set.projectId).fingerprint,update.point.sourceGeneration,deadline});
        }
        if(runRevoked||!result.succeeded()||result.command->status!=ControlStatus::ProtocolCompleted){
            QString reason=result.reasonCode;
            if(reason.isEmpty()&&result.command)reason=result.command->reasonCode;
            if(runRevoked)reason=QStringLiteral("CONTROL_AUTOMATIC_REVOKED");
            if(reason.isEmpty())reason=QStringLiteral("CONTROL_AUTOMATIC_STOPPED");
            const auto target=std::find_if(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==scene.steps[i].targetId;});
            if(target==set.targets.cend()){reject(reason);return;}
            ++m_rejected;
            backend.recordSceneStepRejected(*actor,set.projectId,*target,
                result.command?result.command->commandId:QString{},reason,scene.sceneId);
            return;
        }
    }
    ++m_completed;
}
}
