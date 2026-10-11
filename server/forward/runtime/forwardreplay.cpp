#include "forwardreplay.h"
#include <QDataStream>
#include <QJsonDocument>
#include <QThread>
#include <algorithm>
#include <cmath>

namespace PowerCommForwarder {
using namespace PowerComm::App;
namespace {
void writeQuality(QDataStream &s, const Quality &q) {
    s << qint32(q.validity) << q.overflow << q.outOfRange << q.badReference << q.oscillatory
      << q.failure << q.oldData << q.inconsistent << q.inaccurate << q.blocked << q.substituted << q.test << q.protocolRawCode;
}
bool readQuality(QDataStream &s, Quality &q) {
    qint32 validity;s >> validity >> q.overflow >> q.outOfRange >> q.badReference >> q.oscillatory
        >> q.failure >> q.oldData >> q.inconsistent >> q.inaccurate >> q.blocked >> q.substituted >> q.test >> q.protocolRawCode;
    if(validity<0 || validity>2)return false;q.validity=Validity(validity);return true;
}
void writeTime(QDataStream &s,const std::optional<Timestamp> &t) {
    s << bool(t);if (!t)return;
    s << qint32(t->kind) << t->date << t->time << t->absoluteUtc << qint32(t->precisionBits)
      << t->quality.invalid << t->quality.summerTime << t->quality.clockFailure << t->quality.clockNotSynchronized
      << t->quality.leapSecondKnown << qint32(t->quality.accuracy) << t->quality.protocolRawCode;
}
bool readTime(QDataStream &s,std::optional<Timestamp> &t) {
    bool present=false;s >> present;if (!present){t.reset();return true;}
    Timestamp value;qint32 kind,precision,accuracy;
    s >> kind >> value.date >> value.time >> value.absoluteUtc >> precision
      >> value.quality.invalid >> value.quality.summerTime >> value.quality.clockFailure >> value.quality.clockNotSynchronized
      >> value.quality.leapSecondKnown >> accuracy >> value.quality.protocolRawCode;
    if(kind<0 || kind>1 || precision<0 || precision>64 || accuracy< -1 || accuracy>31)return false;
    value.kind=TimestampKind(kind);value.precisionBits=precision;value.quality.accuracy=accuracy;t=value;return true;
}
QString evidenceName(CompletionEvidence e) {
    if(e==CompletionEvidence::LocalModelUpdated)return "localModelUpdated";
    if(e==CompletionEvidence::ProtocolSubmitted)return "protocolSubmitted";
    if(e==CompletionEvidence::ProtocolConfirmed)return "protocolConfirmed";
    return {};
}
bool iec104Server(const ChannelDefinition &channel) {
    return std::holds_alternative<Iec104ServerConfig>(channel.config);
}
}

ForwardReplay::ForwardReplay(ProjectRuntime *runtime,std::shared_ptr<DurableForwardQueue> queue,QString scope)
    :m_runtime(runtime),m_queue(std::move(queue)),m_scope(std::move(scope)) {
    m_clock.start();m_timer.setInterval(100);
    connect(&m_timer,&QTimer::timeout,this,&ForwardReplay::pump);
    connect(runtime->channelManager(),&ChannelManager::requestCompleted,this,&ForwardReplay::finished,Qt::QueuedConnection);
    connect(runtime->channelManager(),&ChannelManager::channelStateChanged,this,[this](const ChannelStateSnapshot &state) {
        if(m_generations.value(state.channelId.value)!=state.generation) {
            m_generations.insert(state.channelId.value,state.generation);m_sessions.remove(state.channelId.value);
        }
        if(state.state!=ChannelState::Running)m_sessions.remove(state.channelId.value);
    });
    connect(runtime->channelManager(),&ChannelManager::operationalEventOccurred,this,[this](const EndpointOperationalEvent &event) {
        if(event.generation!=m_generations.value(event.channelId.value))return;
        const auto session=std::get_if<Iec104SessionEvent>(&event.payload);if(!session)return;
        if(session->state==Iec104SessionState::Active)m_sessions[event.channelId.value].insert(session->sessionId);
        else m_sessions[event.channelId.value].remove(session->sessionId);
    });
    if(std::any_of(runtime->project().forwardRules.cbegin(),runtime->project().forwardRules.cend(),
        [](const ForwardRule &r){return r.enabled && r.sendPolicy.durable;}))m_timer.start();
}

QJsonObject ForwardReplay::encode(const PublishRequest &request) {
    QByteArray bytes;QDataStream s(&bytes,QIODevice::WriteOnly);s.setVersion(QDataStream::Qt_6_0);
    s << quint32(1) << qint32(request.value.index());
    std::visit([&](const auto &value){s << value;},request.value);
    writeQuality(s,request.quality);writeTime(s,request.sourceTimestamp);
    s << request.propagation.propagationId.value << request.propagation.hopCount
      << request.propagation.originChannelId.value << request.propagation.originBindingId.value
      << request.propagation.originGeneration;
    return {{"schemaVersion",1},{"bindingId",request.bindingId.value},
        {"forwardRuleId",request.forwardRuleId?request.forwardRuleId->value:QString{}},
        {"mappingId",request.mappingId?QJsonValue(request.mappingId->value):QJsonValue(QJsonValue::Null)},
        {"data",QString::fromLatin1(bytes.toBase64())}};
}

bool ForwardReplay::decode(const QJsonObject &payload,const ProjectModel &project,const QString &channel,PublishRequest *request) {
    if(!request || payload.value("schemaVersion")!=1 || !payload.value("bindingId").isString()
        || !payload.value("forwardRuleId").isString() || !payload.value("data").isString()
        || !(payload.value("mappingId").isString() || payload.value("mappingId").isNull()))return false;
    const auto binding=std::find_if(project.bindings.cbegin(),project.bindings.cend(),[&](const PointBinding &b) {
        return b.id.value==payload.value("bindingId").toString() && b.enabled && b.mode==BindingMode::DataOutput && b.channelId.value==channel;
    });
    const auto rule=std::find_if(project.forwardRules.cbegin(),project.forwardRules.cend(),[&](const ForwardRule &r) {
        return r.id.value==payload.value("forwardRuleId").toString() && r.enabled && r.sendPolicy.durable && r.targetChannelId.value==channel;
    });
    if(binding==project.bindings.cend() || rule==project.forwardRules.cend())return false;
    if(payload.value("mappingId").isString() && std::none_of(project.mappings.cbegin(),project.mappings.cend(),[&](const MappingRule &m) {
        return m.id.value==payload.value("mappingId").toString() && m.enabled && m.targetPointId==binding->pointId && m.groupId==rule->mappingGroupId;
    }))return false;
    const auto base64=payload.value("data").toString().toLatin1();
    auto bytes=QByteArray::fromBase64(base64,QByteArray::AbortOnBase64DecodingErrors);
    if(bytes.isEmpty() || bytes.size()>24576 || bytes.toBase64()!=base64)return false;
    QDataStream s(bytes);s.setVersion(QDataStream::Qt_6_0);quint32 version;qint32 type;
    s >> version >> type;if(version!=1 || type<0 || type>2)return false;
    PublishRequest result;result.bindingId=binding->id;result.address=binding->address;result.forwardRuleId=rule->id;
    if(payload.value("mappingId").isString())result.mappingId=MappingId{payload.value("mappingId").toString()};
    if(type==0){bool v;s >> v;result.value=v;}
    else if(type==1){qint64 v;s >> v;result.value=v;}
    else{double v;s >> v;if(!std::isfinite(v))return false;result.value=v;}
    if(!readQuality(s,result.quality) || !readTime(s,result.sourceTimestamp))return false;
    s >> result.propagation.propagationId.value >> result.propagation.hopCount
      >> result.propagation.originChannelId.value >> result.propagation.originBindingId.value >> result.propagation.originGeneration;
    if(s.status()!=QDataStream::Ok || !s.atEnd() || result.propagation.hopCount>64)return false;
    const auto point=std::find_if(project.points.cbegin(),project.points.cend(),[&](const PointDefinition &p){return p.id==binding->pointId;});
    if(point==project.points.cend() || point->valueType!=valueTypeOf(result.value))return false;
    *request=std::move(result);return true;
}

AppStatus ForwardReplay::append(const ChannelId &channel,const PublishRequest &request) {
    if(QThread::currentThread()!=m_runtime->thread())return AppStatus::failure({AppErrorCode::InvalidState,"持久转发必须从运行应用线程调度",{}, {}});
    QString error;
    if(!m_queue->append(m_scope,channel.value,encode(request),&error)) {
        emit failed(channel.value,error);return AppStatus::failure({AppErrorCode::ResourceFailure,error,{}, {}});
    }
    return AppStatus::success();
}

void ForwardReplay::pump() {
    const auto state=m_runtime->state();
    if(state!=ProjectRuntimeState::Running && state!=ProjectRuntimeState::Degraded)return;
    const auto now=m_clock.elapsed();
    for(const auto &item:m_queue->heads(m_scope)) {
        const auto row=item.toObject();const auto channel=row.value("channelId").toString();
        if(m_pending.contains(channel) || m_retryAfter.value(channel)>now || m_corrupt.contains(row.value("id").toString()))continue;
        if(m_pending.size()>=64)break;
        const auto definition=std::find_if(m_runtime->project().channels.cbegin(),m_runtime->project().channels.cend(),[&](const auto &c){return c.id.value==channel;});
        if(definition==m_runtime->project().channels.cend() || m_runtime->channelManager()->state({channel})!=ChannelState::Running)continue;
        if(iec104Server(*definition) && m_sessions.value(channel).isEmpty())continue;
        PublishRequest request;
        if(!row.value("valid").toBool() || !decode(row.value("payload").toObject(),m_runtime->project(),channel,&request)) {
            m_corrupt.insert(row.value("id").toString());emit failed(channel,"持久转发队首损坏或与当前工程不符，保留并暂停该目标");continue;
        }
        const auto submitted=m_runtime->channelManager()->submit({channel},RequestKind::Publish,std::move(request));
        if(submitted)m_pending.insert(channel,{row.value("id").toString(),submitted.value()});
        else{m_queue->failed(row.value("id").toString(),submitted.error().message);m_retryAfter[channel]=now+1000;emit failed(channel,submitted.error().message);}
    }
}

void ForwardReplay::finished(const RequestOutcome &outcome) {
    const auto it=m_pending.find(outcome.channelId.value);
    if(it==m_pending.end() || it->requestId!=outcome.id)return;
    const auto id=it->queueId;m_pending.erase(it);QString error;
    const auto evidence=evidenceName(outcome.evidence);
    if(outcome.disposition==RequestDisposition::Succeeded && outcome.effect==EffectCertainty::EffectObserved && !evidence.isEmpty()
        && m_queue->complete(m_scope,outcome.channelId.value,id,evidence,&error)) {
        m_retryAfter.remove(outcome.channelId.value);return;
    }
    if(error.isEmpty())error=outcome.error?outcome.error.message:QStringLiteral("端点尚无可用成功完成证据，保留记录重试");
    m_queue->failed(id,error);
    int attempts=1;for(const auto &head:m_queue->heads(m_scope))if(head.toObject().value("id")==id)attempts=head.toObject().value("attempts").toInt();
    m_retryAfter[outcome.channelId.value]=m_clock.elapsed()+qMin(30000,1000*(1<<qBound(0,attempts-1,5)));
    emit failed(outcome.channelId.value,error);
}

QJsonObject ForwardReplay::status() {
    auto result=m_queue->status(m_scope);result.insert("inFlight",m_pending.size());QJsonArray targets;
    for(const auto &head:m_queue->heads(m_scope)) {
        auto item=head.toObject();item.remove("payload");item.insert("inFlight",m_pending.contains(item.value("channelId").toString()));
        item.insert("retryInMs",qMax<qint64>(0,m_retryAfter.value(item.value("channelId").toString())-m_clock.elapsed()));
        targets.append(item);
    }
    result.insert("targets",targets);
    result.insert("semantics","每目标FIFO；失败/崩溃重试可能重复；完成依据现有端点证据，非目标业务持久确认");return result;
}
DurableForwardQueue::Protection ForwardReplay::protection() const {
    DurableForwardQueue::Protection result;
    result.activeScope = m_scope;
    for (const auto &pending : m_pending) result.inFlightIds.append(pending.queueId);
    return result;
}
} // namespace PowerCommForwarder
