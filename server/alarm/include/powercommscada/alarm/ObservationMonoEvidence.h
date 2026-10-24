#pragma once
#include "AlarmStateMachine.h"
namespace powercommscada::alarm {
bool validateObservationMonoEvidence(const AlarmRule &,const AlarmState &);
bool validateObservationMonoTransition(const AlarmRule &,const AlarmTransition &);
inline void staleObservationMonoEvidence(AlarmState &state){
    if(!state.observationEvidence)return;
    auto &e=*state.observationEvidence;e["continuous"]=false;e["validity"]="unknown";e["condition"]="indeterminate";e["pending"]=QJsonValue::Null;
    state.pendingActive.reset();state.pendingSince.reset();
}
}
