#include "powercommscada/rules/AutomaticScenes.h"
#include <cmath>
namespace powercommscada::rules {
std::optional<realtime::PointDependencyIndex> AutomaticScenes::dependencyIndex(const control::ControlTargetSet &set) {
    if(!control::validateControlTargetSet(set))return {};
    QVector<realtime::PointDependencyConsumer> consumers;
    for(const auto &scene:set.scenes){
        if(!scene.enabled||!scene.trigger)continue;
        realtime::PointDependencyConsumer consumer;consumer.id=scene.sceneId;
        QSet<realtime::PointDependencySource> sources{{scene.trigger->nodeId,scene.trigger->pointId}};
        for(const auto &step:scene.steps)for(const auto &target:set.targets)if(target.targetId==step.targetId){
            sources.insert({target.nodeId,target.pointId});
            for(const auto &permit:target.permissives)sources.insert({target.nodeId,permit.pointId});
            if(target.feedback)sources.insert({target.nodeId,target.feedback->pointId});
        }
        for(const auto &source:sources)consumer.sources.append(source);
        consumers.append(std::move(consumer));
    }
    return realtime::PointDependencyIndex::build(set.projectId,set.revisionId,consumers,{16,784,49,784,1});
}
void AutomaticScenes::reset(QStringView project,const QSet<QString> &scenes) {
    for(const auto &scene:scenes)m_baselines.remove(project.toString()+QChar(0x1f)+scene);
}
void AutomaticScenes::baseline(const control::ControlTargetSet &set,const control::ControlScene &scene,
    const realtime::PointPartitionBatch &batch,const realtime::PointPartitionUpdate &update) {
    reset(set.projectId,{scene.sceneId});
    (void)edge(set,scene,batch,update);
}
std::optional<bool> AutomaticScenes::condition(const control::ControlSceneTrigger &t,const realtime::PointState &p) {
    using namespace realtime;
    if(p.pointId!=t.pointId||p.bindingId!=t.bindingId||!p.sourceGeneration
        ||p.quality.validity!=Validity::Good||p.quality.freshness!=Freshness::Fresh||p.quality.test||p.quality.substituted)return {};
    if(t.kind=="pointBoolean") { const auto *v=std::get_if<bool>(&p.value); return v?std::optional<bool>(*v==(t.value=="true")):std::nullopt; }
    if(t.kind!="pointHigh"&&t.kind!="pointLow")return {};
    QString value;
    if(const auto *v=std::get_if<qint64>(&p.value))value=QString::number(*v);
    else if(const auto *v=std::get_if<quint64>(&p.value))value=QString::number(*v);
    else if(const auto *v=std::get_if<double>(&p.value)){if(!std::isfinite(*v))return {};value=QString::number(*v,'g',17);}
    else if(const auto *v=std::get_if<DecimalValue>(&p.value))value=QString::number(v->coefficient)+"e"+QString::number(-qint64(v->scale));
    else return {};
    int comparison=0;if(!control::compareControlDecimals(value,t.value,&comparison))return {};
    return t.kind=="pointHigh"?comparison>0:comparison<0;
}
bool AutomaticScenes::edge(const control::ControlTargetSet &set,const control::ControlScene &scene,
    const realtime::PointPartitionBatch &batch,const realtime::PointPartitionUpdate &update) {
    return takeEdge(set,scene,batch,update,0,false,{}).has_value();
}
std::optional<AutomaticScenes::Edge> AutomaticScenes::takeEdge(const control::ControlTargetSet &set,
    const control::ControlScene &scene,const realtime::PointPartitionBatch &batch,
    const realtime::PointPartitionUpdate &update,quint64 admission,bool newerQueued,const QDateTime &recoveryDeadline) {
    if(!scene.enabled||!scene.trigger||scene.trigger->kind=="alarmActivated"||!batch.sessionEpoch||!update.sequence
       ||set.projectId!=batch.identity.projectId||set.revisionId!=batch.identity.configRevision
       ||scene.trigger->nodeId!=batch.identity.nodeId||scene.trigger->pointId!=update.point.pointId)return {};
    const auto key=set.projectId+QChar(0x1f)+scene.sceneId;
    if(!m_baselines.contains(key)&&m_baselines.size()>=MaximumBaselines){m_baselines.clear();}
    auto &previous=m_baselines[key];
    const bool same=previous.revision==set.revisionId&&previous.instance==batch.identity.instanceId
        &&previous.stream==batch.identity.streamId&&previous.binding==update.point.bindingId
        &&previous.epoch==batch.sessionEpoch&&previous.generation==update.point.sourceGeneration;
    if(same&&update.sequence<=previous.sequence)return {};
    auto current=condition(*scene.trigger,update.point);
    std::optional<Edge> candidate;
    if(same&&current.value_or(false)&&previous.value.has_value()){
        if(!*previous.value)candidate=Edge{update.sequence,admission,{}};
        else candidate=previous.pending;
    }
    previous={set.revisionId,batch.identity.instanceId,batch.identity.streamId,update.point.bindingId,
        batch.sessionEpoch,update.point.sourceGeneration,update.sequence,current,{}};
    if(candidate&&newerQueued){
        if(candidate->sequence==update.sequence)candidate->deadline=recoveryDeadline;
        if(candidate->deadline.isValid()){
            if(QDateTime::currentDateTimeUtc()<candidate->deadline)previous.pending=candidate;
            return {};
        }
    }
    return candidate;
}
}
