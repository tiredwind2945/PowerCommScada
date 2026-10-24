#pragma once
#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/history/HistorySample.h"
namespace powercommscada::alarm {
bool calculatedAlarmEvidence(const AlarmRule &,const QJsonObject &,history::HistorySample *sample=nullptr);
QJsonObject calculatedAlarmStateJson(const AlarmState &);
bool readCalculatedAlarmState(const AlarmRule &,const QJsonObject &,AlarmState *);
QJsonObject calculatedAlarmTransitionJson(const AlarmTransition &);
bool readCalculatedAlarmTransition(const AlarmRule &,const QJsonObject &,AlarmTransition *);
}
