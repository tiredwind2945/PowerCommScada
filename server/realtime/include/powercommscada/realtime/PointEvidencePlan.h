#pragma once
#include "PointPartitionStore.h"
#include <QSet>

namespace powercommscada::realtime {
struct PointEvidenceStep {
    PointPartitionBatch samples;
    QSet<QString> unavailable;
    bool baseline=false;
};
struct PointEvidencePlan {
    PointEvidenceBatch evidence;
    QVector<PointEvidenceStep> steps;
    PointPartitionBatch observations;
    QSet<QString> affected;
    qsizetype records=0, bytes=0;
};
// The store has already validated the entire candidate. Keep status/baseline
// records in order; only actual observations enter history and live feedback.
inline std::shared_ptr<const PointEvidencePlan> planPointEvidence(
    const PointEvidenceBatch &batch,const PointPartitionView &before) {
    auto plan=std::make_shared<PointEvidencePlan>();plan->evidence=batch;
    plan->observations={batch.identity,batch.sessionEpoch,{}};
    QHash<QString,quint64> generations;
    for(const auto &change:batch.changes){
        auto affected=before.affectedPoints(change);
        if(change.kind==PointEvidenceKind::Baseline&&change.observation){
            const auto &p=*change.observation;
            if(p.sourceGeneration<=generations.value(p.bindingId,before.sourceGenerations().value(p.bindingId)))affected={p.pointId};
            generations.insert(p.bindingId,p.sourceGeneration);
        }
        if(affected.isEmpty())return {};
        PointEvidenceStep step;step.samples={batch.identity,batch.sessionEpoch,{}};
        step.baseline=change.kind==PointEvidenceKind::Baseline;
        for(const auto &id:affected){plan->affected.insert(id);if(change.kind!=PointEvidenceKind::Observation)step.unavailable.insert(id);}
        if(change.observation){
            step.samples.updates.append({change.sequence,*change.observation});
            if(change.kind==PointEvidenceKind::Observation)plan->observations.updates.append(step.samples.updates.first());
        }
        // Adjacent real observations can share a worker item without changing
        // their original sequence or crossing a status/baseline boundary.
        if(change.kind==PointEvidenceKind::Observation&&!plan->steps.isEmpty()
            &&!plan->steps.last().baseline&&plan->steps.last().unavailable.isEmpty())
            plan->steps.last().samples.updates+=step.samples.updates;
        else plan->steps.append(std::move(step));
    }
    plan->bytes=512;
    for(const auto &step:plan->steps){
        plan->records+=step.samples.updates.size()+step.unavailable.size();
        for(const auto &id:step.unavailable)plan->bytes+=128+id.size()*2;
        for(const auto &u:step.samples.updates){
            plan->bytes+=1024+2*(u.point.pointId.size()+u.point.bindingId.size()+u.point.channelId.size());
            if(const auto *v=std::get_if<QString>(&u.point.value))plan->bytes+=v->size()*2;
            if(const auto *v=std::get_if<EnumerationValue>(&u.point.value))plan->bytes+=v->code.size()*2;
            if(u.point.quality.raw)plan->bytes+=u.point.quality.raw->protocol.size()*2;
        }
    }
    return plan;
}
}
