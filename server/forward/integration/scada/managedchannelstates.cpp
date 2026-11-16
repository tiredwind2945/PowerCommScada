#include "managedscadatlsclient.h"
#include <powercomm/forwardwire/ChannelState.h>
#include <QJsonArray>
#include <QThread>
#include <QJsonDocument>
#include <algorithm>
#include <limits>

namespace PowerCommForwarder::Scada {
void ManagedScadaTlsClient::pumpChannelStates(const QJsonObject &request)
{
    using namespace PowerComm::ForwardWire;
    using State=PowerComm::App::ChannelState;
    if(!m_active||!m_welcome||!m_configService||dataSuspendedByActivation()
        ||!m_welcome->negotiatedCapabilities.contains("channelStateV1"))return;
    if(QThread::currentThread()!=thread()||m_configService->thread()!=thread()||m_configService->runtime().thread()!=thread())return;
    const auto project=m_configService->activeProjectId(),revision=m_configService->actualRevision();
    if(request["projectId"]!=QJsonValue(project)||request["configRevision"]!=QJsonValue(revision)
        ||project.isEmpty()||revision.isEmpty()||revision!=m_hello.appliedConfigRevision
        ||m_welcome->expectedConfigRevisions.value(project)!=revision)return;
    const auto source=m_configService->pointSource();if(!source||!source->canStream())return;
    QSet<QString> channels;
    for(const auto &binding:source->bindings())channels.insert(binding.channelId.value);
    if(channels.isEmpty()||channels.size()>MaximumChannelStates)return;
    const bool includeRuntime=m_welcome->negotiatedCapabilities.contains("forwardingStateV1");
    const auto telemetry=includeRuntime?m_configService->runtimeStatistics(m_welcome->negotiatedCapabilities.contains("networkDiagnosticsV1")):QJsonArray{};
    QHash<QString,QJsonObject> sampled;for(const auto &value:telemetry){const auto row=value.toObject();sampled.insert(row["channelId"].toString(),row);}
    auto ids=channels.values();std::sort(ids.begin(),ids.end());QJsonArray rows;
    for(const auto &id:ids){
        const auto shared=sampled.constFind(id);if(shared!=sampled.cend()){
            rows.append(QJsonObject{{"channelId",id},{"generation",(*shared)["generation"]},{"state",(*shared)["state"]}});continue;
        }
        const auto stats=m_configService->runtime().channelManager()->statistics({id});
        QString state="unavailable";quint64 generation=0;
        if(stats&&stats.value().generation){
            generation=stats.value().generation;
            switch(stats.value().state){
            case State::Stopped:state="stopped";break;case State::Starting:state="starting";break;
            case State::Connecting:state="connecting";break;case State::Initializing:state="initializing";break;
            case State::Running:state="running";break;case State::Disconnected:state="disconnected";break;
            case State::Stopping:state="stopping";break;case State::Error:state="error";break;
            }
        }
        rows.append(QJsonObject{{"channelId",id},{"generation",QString::number(generation)},{"state",state}});
    }
    // These replaceable display snapshots have no journal. Congestion drops the
    // current sample; the next challenge samples anew. Point/event queues retain priority.
    if(m_socket.bytesToWrite()>(64 * 1024 * 1024)/2)return;
    if(m_channelStateSequence==std::numeric_limits<quint64>::max()){close();return;}
    QJsonObject batch{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},{"projectId",project},
        {"configRevision",revision},{"nodeId",m_welcome->nodeId},{"instanceId",m_welcome->instanceId},
        {"sessionEpoch",QString::number(m_welcome->sessionEpoch)},{"sequence",QString::number(m_channelStateSequence+1)},
        {"sampledTime",instant(QDateTime::currentDateTimeUtc())},{"requestId",request["requestId"]},{"channels",rows}};
    if(includeRuntime)batch["runtimeStatistics"]=telemetry;
    if(!validChannelStateBatch(batch)&&batch.contains("runtimeStatistics")){
        auto statistics=batch["runtimeStatistics"].toArray();
        for(qsizetype i=0;i<statistics.size();++i){auto row=statistics[i].toObject();row.remove("network");statistics[i]=row;}
        batch["runtimeStatistics"]=statistics;
    }
    if(!validChannelStateBatch(batch) && batch.contains("runtimeStatistics")) batch.remove("runtimeStatistics");
    if(!validChannelStateBatch(batch)){close();return;}
    if(!send(QJsonDocument(batch).toJson(QJsonDocument::Compact))){close();return;}
    ++m_channelStateSequence;
}
}
