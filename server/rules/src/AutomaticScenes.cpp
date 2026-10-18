#include "powercommscada/rules/AutomaticScenes.h"
#include <cmath>
namespace powercommscada::rules {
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
    if(!scene.enabled||!scene.trigger||scene.trigger->kind=="alarmActivated"||!batch.sessionEpoch||!update.sequence
       ||set.projectId!=batch.identity.projectId||set.revisionId!=batch.identity.configRevision
       ||scene.trigger->nodeId!=batch.identity.nodeId||scene.trigger->pointId!=update.point.pointId)return false;
    const auto key=set.projectId+QChar(0x1f)+scene.sceneId;
    if(!m_baselines.contains(key)&&m_baselines.size()>=MaximumBaselines){m_baselines.clear();}
    auto &previous=m_baselines[key];
    const bool same=previous.revision==set.revisionId&&previous.stream==batch.identity.streamId
        &&previous.epoch==batch.sessionEpoch&&previous.generation==update.point.sourceGeneration;
    if(same&&update.sequence<=previous.sequence)return false;
    auto current=condition(*scene.trigger,update.point);
    const bool fire=same&&previous.value&&!*previous.value&&current&&*current;
    previous={set.revisionId,batch.identity.streamId,batch.sessionEpoch,update.point.sourceGeneration,update.sequence,current};
    return fire;
}
}
