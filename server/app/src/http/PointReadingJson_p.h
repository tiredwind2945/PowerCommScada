#pragma once
#include "powercommscada/realtime/PointStateJson.h"

namespace powercommscada::app {
inline QJsonObject pointReadingJson(const realtime::PointPartitionView &view,QStringView id) {
    if(!view)return {};
    const auto evidence=view.evidence(id);
    const bool covered=!view.catalogDigest().isEmpty();
    const auto point=covered?(evidence?evidence->observation:std::nullopt):view.point(id);
    if(!point&&(!covered||!evidence))return {};
    const bool current=covered?evidence->available():view.availability()==realtime::PartitionAvailability::Current;
    QJsonObject result{{"schemaVersion",covered?2:1},{"projectId",view.identity().projectId},{"nodeId",view.identity().nodeId},
        {"instanceId",view.identity().instanceId},{"configRevision",view.identity().configRevision},{"streamId",view.identity().streamId},
        {"sessionEpoch",QString::number(view.sessionEpoch())},{"nextSequence",QString::number(view.nextSequence())},
        {"availability",point?(current?"current":"stale"):"unavailable"},
        {"point",point?QJsonValue(realtime::pointStateJson(*point)):QJsonValue::Null}};
    if(covered){
        const char *names[]={"current","missingFirstValue","sourceUnavailable","channelDisconnected","awaitingBaseline"};
        // Binding identity belongs to the immutable published directory. A
        // missing sample has no source generation, value or timestamps.
        if(!evidence->binding)return {};
        result["coverage"]=QJsonObject{{"schemaVersion",1},{"catalogSha256",QString::fromLatin1(view.catalogDigest().toHex())},
            {"pointAvailability",names[int(evidence->availability)]},{"streamTrusted",evidence->streamTrusted},
            {"baselineSequence",QString::number(evidence->baselineSequence)},
            {"bindingId",evidence->binding->bindingId},{"channelId",evidence->binding->channelId}};
    }
    return result;
}
}
