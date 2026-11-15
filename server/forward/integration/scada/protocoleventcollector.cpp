#include "protocoleventcollector.h"
#include <powercomm/forwardwire/ProtocolEvents.h>
#include <limits>
#include <algorithm>
namespace PowerCommForwarder::Scada {
using namespace PowerComm::App;
namespace P=PowerComm::ForwardWire::ProtocolEvents;
namespace {
QString reason(const AppError &e){
    if(!e)return "none";
    switch(e.code){
    case AppErrorCode::InvalidArgument:return "invalid_argument";case AppErrorCode::InvalidProject:return "invalid_project";
    case AppErrorCode::DuplicateId:return "duplicate_id";case AppErrorCode::ReferenceNotFound:return "reference_not_found";
    case AppErrorCode::AddressConflict:return "address_conflict";case AppErrorCode::TypeMismatch:return "type_mismatch";
    case AppErrorCode::MappingCycle:return "mapping_cycle";case AppErrorCode::InvalidState:return "invalid_state";
    case AppErrorCode::QueueFull:return "queue_full";case AppErrorCode::Timeout:return "timeout";
    case AppErrorCode::Cancelled:return "cancelled";case AppErrorCode::Unsupported:return "unsupported";
    case AppErrorCode::ProtocolFailure:return "protocol_failure";case AppErrorCode::ResourceFailure:return "resource_failure";
    case AppErrorCode::InternalError:return "internal_error";
    }return "other";
}
QString state(ChannelState s){switch(s){case ChannelState::Stopped:return "stopped";case ChannelState::Starting:return "starting";case ChannelState::Connecting:return "connecting";case ChannelState::Initializing:return "initializing";case ChannelState::Running:return "running";case ChannelState::Disconnected:return "disconnected";case ChannelState::Stopping:return "stopping";case ChannelState::Error:return "error";}return "error";}
QString evidence(CompletionEvidence e){switch(e){case CompletionEvidence::None:return "none";case CompletionEvidence::ReadValueReturned:return "read_value_returned";case CompletionEvidence::LocalModelUpdated:return "local_model_updated";case CompletionEvidence::ProtocolSubmitted:return "protocol_submitted";case CompletionEvidence::ProtocolConfirmed:return "protocol_confirmed";case CompletionEvidence::ReportControlApplied:return "report_control_applied";}return "none";}
}
ProtocolEventCollector::ProtocolEventCollector(ProjectRuntime *runtime,QObject *parent):QObject(parent),m_runtime(runtime),m_source(P::uuid()){
    auto manager=runtime->channelManager();
    connect(manager,&ChannelManager::channelStateChanged,this,[this](const ChannelStateSnapshot &s){
        const auto previous=m_generations.value(s.channelId.value)==s.generation?m_states.value(s.channelId.value,ChannelState::Stopped):ChannelState::Stopped;m_states[s.channelId.value]=s.state;m_generations[s.channelId.value]=s.generation;
        capture(s.channelId.value,s.generation,"channel",state(s.state),reason(s.error));
        const auto channel=std::find_if(m_runtime->project().channels.cbegin(),m_runtime->project().channels.cend(),[&](const auto &c){return c.id==s.channelId;});
        const auto config=channel==m_runtime->project().channels.cend()?nullptr:std::get_if<Iec104ClientConfig>(&channel->config);
        if(config&&config->automaticGeneralInterrogation&&(s.state==ChannelState::Initializing||previous==ChannelState::Initializing))
            capture(s.channelId.value,s.generation,"initialization",s.state==ChannelState::Initializing?"submitted":s.state==ChannelState::Running?"completed":s.state==ChannelState::Error?"failed":"cancelled",reason(s.error),{},"none","state_observed");
    });
    connect(manager,&ChannelManager::operationalEventOccurred,this,[this](const EndpointOperationalEvent &e){
        if(const auto s=std::get_if<Iec104SessionEvent>(&e.payload)){
            const auto phase=s->state==Iec104SessionState::Opened?"opened":s->state==Iec104SessionState::Closed?"closed":s->state==Iec104SessionState::Active?"active":"inactive";
            capture(e.channelId.value,e.generation,"session",phase,"none",P::association(m_source,m_revision+QChar::Null+e.channelId.value+":"+QString::number(e.generation)+":session",QString::number(s->sessionId)));
        }else if(const auto a=std::get_if<Iec61850AssociationEvent>(&e.payload)){
            capture(e.channelId.value,e.generation,"session",a->state==Iec61850AssociationState::Connected?"opened":"closed","none",P::association(m_source,m_revision+QChar::Null+e.channelId.value+":"+QString::number(e.generation)+":association",QString::number(a->association.associationId)));
        }else if(const auto r=std::get_if<Iec61850ReportControlEvent>(&e.payload)){
            capture(e.channelId.value,e.generation,"subscription",r->reportEnabled?"enabled":"disabled");
        }
        // ReportSubmitted can be per-point traffic and provides no receipt.
    });
    connect(manager,&ChannelManager::subscriptionStateChanged,this,[this](ChannelId c,quint64 g,SubscriptionId subscription,SubscriptionState s,const AppError &e){
        capture(c.value,g,"subscription",s==SubscriptionState::Disabled?"disabled":s==SubscriptionState::Enabling?"enabling":s==SubscriptionState::Enabled?"enabled":s==SubscriptionState::GiInProgress?"gi_in_progress":"error",reason(e),P::association(m_source,m_revision+QChar::Null+c.value+":"+QString::number(g)+":subscription",subscription.value));
    });
    connect(manager,&ChannelManager::diagnosticOccurred,this,[this](ChannelId c,quint64 g,const AppError &e){capture(c.value,g,"diagnostic","error",reason(e));});
    connect(manager,&ChannelManager::requestProgressed,this,[this](const RequestProgress &p){
        if(!p.bindingId.value.isEmpty()||p.control||!p.id.value)return;
        const auto phase=p.stage==RequestStage::Accepted?"accepted":p.stage==RequestStage::ProtocolSubmitted?"submitted":p.stage==RequestStage::Delayed?"delayed":"completed";
        if(p.stage!=RequestStage::Accepted&&p.stage!=RequestStage::ProtocolSubmitted&&p.stage!=RequestStage::Delayed)return;
        capture(p.channelId.value,p.generation,"request",phase,"none",P::association(m_source,m_revision+QChar::Null+p.channelId.value+":"+QString::number(p.generation)+":request",QString::number(p.id.value)),"none",p.stage==RequestStage::ProtocolSubmitted?"protocol_submitted":"none");
    });
    connect(manager,&ChannelManager::requestCompleted,this,[this](const RequestOutcome &r){
        // Keep failing point requests, but do not write every successful update.
        if(r.disposition==RequestDisposition::Succeeded&&(!r.bindingId.value.isEmpty()||r.control))return;
        const auto phase=r.disposition==RequestDisposition::Succeeded?"completed":r.disposition==RequestDisposition::TimedOut?"timed_out":r.disposition==RequestDisposition::Cancelled?"cancelled":"failed";
        capture(r.channelId.value,r.generation,"request",phase,reason(r.error),P::association(m_source,m_revision+QChar::Null+r.channelId.value+":"+QString::number(r.generation)+":request",QString::number(r.id.value)),r.effect==EffectCertainty::NotApplied?"not_applied":r.effect==EffectCertainty::MayHaveApplied?"may_have_applied":"effect_observed",evidence(r.evidence),r.control?r.control->commandId:QString{});
    });
    m_retry.setInterval(1000);connect(&m_retry,&QTimer::timeout,this,[this]{if(m_lost)capture("protocol-journal",0,"gap","admission_gap","resource_failure");});m_retry.start();
}
void ProtocolEventCollector::setQueue(DurableProtocolQueue *queue){
    QObject::disconnect(m_failure);m_queue=queue;
    if(queue)m_failure=connect(queue,&DurableProtocolQueue::writeRejected,this,[this](quint64 represented){const auto max=std::numeric_limits<quint64>::max();m_lost=represented>=max-m_lost?max:m_lost+represented+1;});
}
void ProtocolEventCollector::setContext(QString project,QString node,QString revision){
    if(project==m_project&&node==m_node&&revision==m_revision)return;
    // Any pre-context loss is explicitly unknown, never attributed to another project.
    m_project=std::move(project);m_node=std::move(node);m_revision=std::move(revision);m_states.clear();m_generations.clear();
    capture("protocol-journal",0,"capture","capture_started");
}
QString ProtocolEventCollector::protocol(const QString &id)const{
    if(id=="management-tls")return "tls";
    for(const auto &c:m_runtime->project().channels)if(c.id.value==id){
        if(std::holds_alternative<Iec104ClientConfig>(c.config)||std::holds_alternative<Iec104ServerConfig>(c.config))return "iec104";
        if(std::holds_alternative<Iec61850ClientConfig>(c.config)||std::holds_alternative<Iec61850ServerConfig>(c.config))return "iec61850";
        if(std::holds_alternative<ModbusTcpClientConfig>(c.config)||std::holds_alternative<ModbusTcpServerConfig>(c.config))return "modbus";
        if(std::holds_alternative<UdpSenderConfig>(c.config)||std::holds_alternative<UdpReceiverConfig>(c.config))return "udp";
    }return "other";
}
void ProtocolEventCollector::capture(QString channel,quint64 generation,QString kind,QString phase,QString code,QString request,QString effect,QString proof,QString command){
    if(!m_queue||m_project.isEmpty()||m_node.isEmpty()||m_revision.isEmpty()||m_sequence==std::numeric_limits<quint64>::max())return;
    const auto lost=kind=="gap"?m_lost:0;if(kind=="gap"&&!lost)return;
    const auto sequence=++m_sequence;const auto queue=m_queue->status();
    if(kind!="gap"&&(queue["pending"].toInt()>=DurableProtocolQueue::MaximumPending||queue["count"].toString().toInt()>=DurableProtocolQueue::MaximumRows)){
        if(m_lost<std::numeric_limits<quint64>::max())++m_lost;return;
    }
    QJsonObject event{{"schemaVersion",1},{"eventId",P::uuid()},{"sourceId",m_source},{"sourceSequence",QString::number(sequence)},
        {"projectId",m_project},{"nodeId",m_node},{"configRevision",m_revision},{"channelId",channel},{"channelGeneration",QString::number(generation)},
        {"incidentId",P::association(m_source,channel,QString::number(generation))},{"occurredTime",PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc())},
        {"protocol",protocol(channel)},{"kind",kind},{"phase",phase},{"reasonCode",code},{"requestId",request},{"commandId",command},{"effect",effect},{"evidence",proof},{"lostRecords",QString::number(lost)}};
    event["incidentId"]=P::incident(event);
    if(m_queue->enqueue(event)){if(kind=="gap")m_lost=0;}
    else if(m_lost<std::numeric_limits<quint64>::max())++m_lost;
}
void ProtocolEventCollector::transport(QString phase,QString reason){capture("management-tls",0,"transport",std::move(phase),std::move(reason));}
QJsonObject ProtocolEventCollector::status()const{return {{"sourceId",m_source},{"attempted",QString::number(m_sequence)},{"unreportedAdmissions",QString::number(m_lost)},{"queue",m_queue?m_queue->status():QJsonObject{}}};}
}
