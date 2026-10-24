#pragma once
#include "powercommscada/alarm/AlarmRule.h"
#include "powercommscada/integration/forward/ForwardSessionCloseReason.h"
#include <QJsonObject>

namespace powercommscada::alarm {
struct AlarmConnectionEvidence {
    QString runtimeId;
    quint64 sessionEpoch = 0;
    bool connected = false;
    realtime::UtcInstant observedTime;
    integration::forward_::ForwardSessionCloseReason reason = integration::forward_::ForwardSessionCloseReason::None;
    std::optional<QJsonObject> channel; // Original accepted channelStateV1 evidence, never a point.
};
bool currentChannelAlarmEvidence(const AlarmRule &,const QJsonObject &,QStringView runtimeId,AlarmConnectionEvidence *);
quint64 alarmConnectionSequence(const AlarmConnectionEvidence &);
QString alarmConnectionStream(const AlarmConnectionEvidence &);
bool alarmConnectionMatches(const AlarmRule &, const AlarmConnectionEvidence &);
bool validateAlarmConnectionEvidence(const AlarmConnectionEvidence &);
bool abnormalConnection(const AlarmConnectionEvidence &);
QJsonObject encodeAlarmConnectionEvidence(const AlarmConnectionEvidence &);
bool decodeAlarmConnectionEvidence(const QJsonValue &, AlarmConnectionEvidence *);
}
