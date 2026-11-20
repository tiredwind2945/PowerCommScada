#pragma once
#include "powercommscada/realtime/PointEvidencePlan.h"
#include <array>

namespace powercommscada::app {
// Fixed consumer set: alarm, calculation, control feedback, automatic scenes,
// and selected history. Each reserves its existing bounded FIFO before release.
using PointEvidenceSink=std::function<bool(std::shared_ptr<const realtime::PointEvidencePlan>,std::shared_ptr<realtime::EvidenceCommit>)>;
inline realtime::EvidenceAdmissionResult dispatchPointEvidence(
    const realtime::PointEvidenceBatch &batch,const realtime::PointPartitionView &before,
    const std::array<PointEvidenceSink,5> &sinks){
    auto commit=std::make_shared<realtime::EvidenceCommit>();
    try {
        const auto plan=realtime::planPointEvidence(batch,before);
        if(plan){
            bool accepted=true;
            for(const auto &sink:sinks)if(!sink||!sink(plan,commit)){accepted=false;break;}
            if(accepted)return {true,commit};
        }
    }catch(...){ }
    commit->settle(false);return {false,commit};
}
}
