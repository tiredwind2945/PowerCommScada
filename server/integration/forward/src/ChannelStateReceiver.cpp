#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include <powercomm/forwardwire/ChannelState.h>

namespace powercommscada::integration::forward_ {
void ForwardTlsSession::probeChannelStates(){
    using namespace PowerComm::ForwardWire;
    const auto w=welcome();if(!w||!w->negotiatedCapabilities.contains("channelStateV1")||m_stateQuery
        ||(m_stage!=Stage::Ready&&m_stage!=Stage::Preparing&&m_stage!=Stage::Prepared))return;
    for(auto it=m_channelBindings.cbegin();it!=m_channelBindings.cend();++it){
        const auto revision=w->expectedConfigRevisions.value(it.key());if(revision.isEmpty()||revision!=m_hello.appliedConfigRevision)continue;
        const auto old=m_channelProbes.constFind(it.key());
        if(old!=m_channelProbes.cend()){
            if(old->elapsed.isValid()&&old->elapsed.elapsed()<ChannelStateRequestMillis)continue;
            m_channelProbes.remove(it.key());emit channelStateProbeExpired();
            if(m_stage==Stage::Closed||welcome()!=w)return;
        }
        ChannelProbe probe;probe.requestId=QUuid::createUuid().toString(QUuid::WithoutBraces);probe.elapsed.start();
        const QJsonObject query{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateRequest"},
            {"projectId",it.key()},{"nodeId",w->nodeId},{"instanceId",w->instanceId},
            {"sessionEpoch",QString::number(w->sessionEpoch)},{"configRevision",revision},{"requestId",probe.requestId}};
        if(sendTrusted(QJsonDocument(query).toJson(QJsonDocument::Compact)))m_channelProbes.insert(it.key(),std::move(probe));
    }
}
void ForwardTlsSession::receiveChannelStates(const QJsonObject &o)
{
    using namespace PowerComm::ForwardWire;
    const auto w=welcome();const auto project=o["projectId"].toString();
    if(!w||!w->negotiatedCapabilities.contains("channelStateV1")||!validChannelStateBatch(o)
        ||(o.contains("runtimeStatistics")&&!w->negotiatedCapabilities.contains("forwardingStateV1"))
        ||(hasNetworkDiagnostics(o["runtimeStatistics"])&&!w->negotiatedCapabilities.contains("networkDiagnosticsV1"))
        ||o["nodeId"]!=QJsonValue(w->nodeId)||o["instanceId"]!=QJsonValue(w->instanceId)
        ||o["sessionEpoch"]!=QJsonValue(QString::number(w->sessionEpoch))
        ||o["configRevision"]!=QJsonValue(w->expectedConfigRevisions.value(project))
        ||o["configRevision"]!=QJsonValue(m_hello.appliedConfigRevision)||!m_channelBindings.contains(project)) {
        closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;
    }
    QSet<QString> seen;
    for(const auto &v:o["channels"].toArray())seen.insert(v.toObject()["channelId"].toString());
    if(seen!=m_channelBindings.value(project)){closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;}
    const auto probe=m_channelProbes.constFind(project);
    if(probe==m_channelProbes.cend()||o["requestId"]!=QJsonValue(probe->requestId))return;
    const auto elapsed=probe->elapsed.isValid()?probe->elapsed.elapsed():ChannelStateRequestMillis;
    m_channelProbes.remove(project);
    if(elapsed<0||elapsed>=ChannelStateRequestMillis){emit channelStateProbeExpired();return;}
    const auto sequence=o["sequence"].toString().toULongLong();
    auto generations=m_channelGenerations.value(project);
    for(const auto &v:o["channels"].toArray()){
        const auto row=v.toObject();const auto id=row["channelId"].toString();const auto gen=row["generation"].toString().toULongLong();
        if(gen&&gen<generations.value(id)){closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;}
        if(gen)generations[id]=gen;seen.insert(id);
    }
    if(sequence<=m_channelSequences.value(project)){
        closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;
    }
    m_channelSequences[project]=sequence;m_channelGenerations[project]=std::move(generations);
    // An old in-flight snapshot may race an activation/state-query command.
    // Validate it, then discard it as display evidence until a fresh handshake.
    if(m_stage==Stage::Activating||m_stage==Stage::ActualUnknown||m_stateQuery)return;
    emit channelStatesReceived(o,quint32(elapsed));
}
}
