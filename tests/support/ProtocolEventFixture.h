#pragma once
#include <powercomm/forwardwire/ProtocolEvents.h>
inline QJsonObject protocolEventFixture(QString project="project-a",QString node="node-1",quint64 sequence=1){
    namespace P=PowerComm::ForwardWire::ProtocolEvents;
    const QString source="11111111-2222-3333-4444-555555555555";
    QJsonObject result{{"schemaVersion",1},{"eventId",P::uuid()},{"sourceId",source},{"sourceSequence",QString::number(sequence)},
        {"projectId",project},{"nodeId",node},{"configRevision","revision-3"},{"channelId","channel-1"},{"channelGeneration","1"},
        {"incidentId",P::association(source,u"channel-1",u"1")},{"occurredTime",QJsonObject{{"seconds","1794700000"},{"nanos",999999999}}},
        {"protocol","iec104"},{"kind","channel"},{"phase","disconnected"},{"reasonCode","protocol_failure"},{"requestId",""},{"commandId",""},{"effect","none"},{"evidence","state_observed"},{"lostRecords","0"}};result["incidentId"]=P::incident(result);return result;
}
inline QJsonObject protocolBatchFixture(QJsonArray events,QString instance="instance-1",QString epoch="7"){
    const auto first=events.first().toObject();return {{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ProtocolEventBatch"},
        {"projectId",first["projectId"]},{"nodeId",first["nodeId"]},{"instanceId",instance},{"sessionEpoch",epoch},{"events",events}};
}
