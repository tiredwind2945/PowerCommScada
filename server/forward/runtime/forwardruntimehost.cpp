#include <QMutexLocker>
#include "forwardruntimehost.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <powercomm/iec104/iec104server.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
static_assert(PowerComm::App::ProjectModelJsonCodec::MaximumDecodedBytes >= 256 * 1024 * 1024,
              "Rebuild Framework with the 256 MiB model decoder capacity contract");
#ifndef POWERCOMM_APP_AUTOMATIC_GI_ADMISSION_V1
#error "Rebuild Framework with automatic IEC104 GI admission support"
#endif
static_assert(PowerComm::Iec104::Iec104Server::MaximumPointCount >= 200000,
              "Rebuild Framework with the 200000-point IEC104 server capacity contract");
#include "ev8000pointendpoint.h"
#include "../application/iec61850resources.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <algorithm>
#include <limits>
#include <QTimeZone>
#include <cmath>
#include <powercomm/forwardwire/DerivedPoint.h>

namespace PowerCommForwarder {

using namespace PowerComm::App;

ForwardRuntimeHost::ForwardRuntimeHost(bool serializeAutomaticGi)
{
    // Keep standalone sources independent of a single stalled peer, but
    // do not admit 40 simultaneous initial snapshots into the input queue.
    m_runtime.channelManager()->setAutomaticGiAdmission([this] {
        return m_runtime.inputDeliveryStatistics().pendingEvents == 0
            && m_runtime.pointStore()->pendingDeliveryCount() == 0;
    }, serializeAutomaticGi ? 1 : 4);
}

namespace {
using EndpointConfigs = QHash<QString, Ev8000PointEndpointConfig>;
class PatrolEndpointFactory final : public EndpointFactory {
public:
    PatrolEndpointFactory(EndpointConfigs configs, std::shared_ptr<EndpointFactory> fallback)
        : configs_(std::move(configs)), fallback_(std::move(fallback)) {}
    AppResult<std::unique_ptr<IProtocolEndpoint>> create(const ChannelDefinition &channel,
        const QVector<PointBinding> &bindings, const ResolvedProjectResources &resources) override {
        const auto it = configs_.constFind(channel.id.value);
        if (it == configs_.cend()) return fallback_->create(channel, bindings, resources);
        return AppResult<std::unique_ptr<IProtocolEndpoint>>::success(
            std::make_unique<Ev8000PointEndpoint>(*it));
    }
private:
    EndpointConfigs configs_;
    std::shared_ptr<EndpointFactory> fallback_;
};

bool integer16(const QJsonValue &v) {
    return v.isDouble() && v.toDouble() >= 0 && v.toDouble() <= 65535
        && std::floor(v.toDouble()) == v.toDouble();
}
bool keysAre(const QJsonObject &obj, const QSet<QString> &keys) {
    const auto actual = obj.keys();
    return QSet<QString>(actual.begin(), actual.end()) == keys;
}
bool patrolConfigs(const QJsonValue &extension, const ProjectModel &model, EndpointConfigs *out) {
    if (!extension.isObject()) return false;
    const auto envelope = extension.toObject();
    if (!keysAre(envelope, {"schemaVersion", "channels"}) || envelope.value("schemaVersion") != QJsonValue(1)
        || !envelope.value("channels").isArray() || envelope.value("channels").toArray().isEmpty()
        || envelope.value("channels").toArray().size() > 256) return false;
    for (const auto &v : envelope.value("channels").toArray()) {
        if (!v.isObject()) return false;
        const auto c = v.toObject();
        if (!keysAre(c, {"channelId", "profile", "stationId", "timestampZone", "missingSourceTime", "mappings"})
            || !c.value("channelId").isString() || c.value("channelId").toString().isEmpty()
            || c.value("profile") != QJsonValue("ev8000.point.v1") || !integer16(c.value("stationId"))
            || !c.value("timestampZone").isString() || !c.value("missingSourceTime").isString()
            || (c.value("missingSourceTime") != QJsonValue("sendTime") && c.value("missingSourceTime") != QJsonValue("reject"))
            || !c.value("mappings").isArray() || c.value("mappings").toArray().isEmpty()) return false;
        const auto channelId = c.value("channelId").toString();
        if (out->contains(channelId)) return false;
        auto channel = std::find_if(model.channels.cbegin(), model.channels.cend(), [&](const auto &x){ return x.id.value == channelId; });
        if (channel == model.channels.cend() || !channel->enabled || channel->protocol != ProtocolKind::Udp
            || channel->role != ChannelRole::Sender
            || channel->qualityLossPolicy != QualityLossPolicy::AllowWithDiagnostic) return false;
        const auto *udp = std::get_if<UdpSenderConfig>(&channel->config);
        if (!udp || udp->payloadProfileId != "powercomm.point.v1" || udp->ackMode != UdpAckMode::None) return false;
        Ev8000PointEndpointConfig config;
        config.channelId = channel->id; config.localAddress = udp->localAddress; config.localPort = udp->localPort;
        config.remoteAddress = udp->remoteAddress; config.remotePort = udp->remotePort;
        config.timestampZone = QTimeZone(c.value("timestampZone").toString().toUtf8());
        if (!config.timestampZone.isValid()) return false;
        config.missingSourceTime = c.value("missingSourceTime") == QJsonValue("sendTime")
            ? Ev8000MissingSourceTimePolicy::EncodeSendTime : Ev8000MissingSourceTimePolicy::Reject;
        QSet<QString> bindingIds; QSet<int> indexes;
        for (const auto &mv : c.value("mappings").toArray()) {
            if (!mv.isObject()) return false;
            const auto m = mv.toObject();
            if (!keysAre(m, {"bindingId", "monitorIndex"}) || !m.value("bindingId").isString()
                || !integer16(m.value("monitorIndex"))) return false;
            const QString id = m.value("bindingId").toString(); const int index = m.value("monitorIndex").toInt();
            if (bindingIds.contains(id) || indexes.contains(index)) return false;
            const auto binding = std::find_if(model.bindings.cbegin(), model.bindings.cend(), [&](const auto &x){ return x.id.value == id; });
            if (binding == model.bindings.cend() || !binding->enabled || binding->channelId != channel->id
                || binding->mode != BindingMode::DataOutput || !std::holds_alternative<UdpPointAddress>(binding->address)) return false;
            const auto point = std::find_if(model.points.cbegin(), model.points.cend(), [&](const auto &x){ return x.id == binding->pointId; });
            if (point == model.points.cend() || !((point->kind == PointKind::Status && point->valueType == ValueType::Boolean)
                || (point->kind == PointKind::Measurement && (point->valueType == ValueType::Real || point->valueType == ValueType::Integer)))) return false;
            config.mappings.append({*binding, quint16(c.value("stationId").toInt()), quint16(index),
                point->kind == PointKind::Status ? Ev8000PointKind::Status : Ev8000PointKind::Analog});
            bindingIds.insert(id); indexes.insert(index);
        }
        for (const auto &binding : model.bindings)
            if (binding.enabled && binding.channelId == channel->id && binding.mode == BindingMode::DataOutput
                && !bindingIds.contains(binding.id.value)) return false;
        out->insert(channelId, std::move(config));
    }
    return true;
}
}

QJsonArray ForwardRuntimeHost::runtimeStatistics(bool networkDiagnostics)
{
    QJsonArray rows;
    for (const auto &channel : m_runtime.project().channels) {
        if (rows.size() >= 1280) return {};
        const auto result=m_runtime.channelManager()->statistics(channel.id);
        if (!result || !result.value().generation) continue;
        const auto &v=result.value();
        static const QHash<ChannelState,QString> states{{ChannelState::Stopped,"stopped"},{ChannelState::Starting,"starting"},{ChannelState::Connecting,"connecting"},{ChannelState::Initializing,"initializing"},{ChannelState::Running,"running"},{ChannelState::Disconnected,"disconnected"},{ChannelState::Stopping,"stopping"},{ChannelState::Error,"error"}};
        const auto time=[](const auto &t)->QJsonValue {return t && t->absoluteUtc.isValid()?QJsonValue(t->absoluteUtc.toUTC().toString(Qt::ISODateWithMs)):QJsonValue(QJsonValue::Null);};
        QJsonValue udp(QJsonValue::Null);
        if (const auto stats=m_sendStatistics.value(channel.id.value)) {
            QMutexLocker lock(&stats->mutex);
            udp=QJsonObject{{"sentDatagrams",QString::number(stats->sentDatagrams)},{"rejectedRequests",QString::number(stats->rejectedRequests)},
                {"lastSendTime",stats->lastSendTime.isValid()?QJsonValue(stats->lastSendTime.toString(Qt::ISODateWithMs)):QJsonValue(QJsonValue::Null)}};
        }
        QJsonObject row{{"channelId",channel.id.value},{"generation",QString::number(v.generation)},{"state",states.value(v.state,"unavailable")},
            {"receivedPoints",QString::number(v.receivedPointCount)},{"submittedRequests",QString::number(v.submittedRequestCount)},
            {"completedRequests",QString::number(v.completedRequestCount)},{"failedRequests",QString::number(v.failedRequestCount)},
            {"queuedRequests",qMax(0,v.queuedRequestCount)},{"lastReceiveTime",time(v.lastReceiveTime)},{"lastSubmitTime",time(v.lastSubmitTime)},{"udp",udp}};
        if(networkDiagnostics&&v.inFlightRequestCount>=0&&v.inFlightRequestCount<=1000000){
            const auto &c=channel.config;QString protocol="other",role="other";
            if(std::holds_alternative<Iec104ClientConfig>(c)||std::holds_alternative<Iec104ServerConfig>(c))protocol="iec104";
            if(std::holds_alternative<Iec61850ClientConfig>(c)||std::holds_alternative<Iec61850ServerConfig>(c))protocol="iec61850";
            if(std::holds_alternative<ModbusTcpClientConfig>(c)||std::holds_alternative<ModbusTcpServerConfig>(c))protocol="modbus";
            if(std::holds_alternative<UdpSenderConfig>(c)||std::holds_alternative<UdpReceiverConfig>(c))protocol="udp";
            if(std::holds_alternative<Iec104ClientConfig>(c)||std::holds_alternative<Iec61850ClientConfig>(c)||std::holds_alternative<ModbusTcpClientConfig>(c))role="client";
            if(std::holds_alternative<Iec104ServerConfig>(c)||std::holds_alternative<Iec61850ServerConfig>(c)||std::holds_alternative<ModbusTcpServerConfig>(c))role="server";
            if(std::holds_alternative<UdpSenderConfig>(c))role="sender";if(std::holds_alternative<UdpReceiverConfig>(c))role="receiver";
            static const QHash<AppErrorCode,QString> errors{{AppErrorCode::None,"none"},{AppErrorCode::InvalidArgument,"invalid_argument"},
                {AppErrorCode::InvalidProject,"invalid_project"},{AppErrorCode::DuplicateId,"duplicate_id"},{AppErrorCode::ReferenceNotFound,"reference_not_found"},
                {AppErrorCode::AddressConflict,"address_conflict"},{AppErrorCode::TypeMismatch,"type_mismatch"},{AppErrorCode::MappingCycle,"mapping_cycle"},
                {AppErrorCode::InvalidState,"invalid_state"},{AppErrorCode::QueueFull,"queue_full"},{AppErrorCode::Timeout,"timeout"},
                {AppErrorCode::Cancelled,"cancelled"},{AppErrorCode::Unsupported,"unsupported"},{AppErrorCode::ProtocolFailure,"protocol_failure"},
                {AppErrorCode::ResourceFailure,"resource_failure"},{AppErrorCode::InternalError,"internal_error"}};
            row["network"]=QJsonObject{{"protocol",protocol},{"role",role},{"receivedBytes",QString::number(v.receivedByteCount)},
                {"sentBytes",QString::number(v.transmittedByteCount)},{"reconnectCount",QString::number(v.reconnectCount)},
                {"errorCount",QString::number(v.errorCount)},{"timedOutRequests",QString::number(v.timedOutRequestCount)},
                {"cancelledRequests",QString::number(v.cancelledRequestCount)},{"droppedRequests",QString::number(v.droppedRequestCount)},
                {"inFlightRequests",v.inFlightRequestCount},{"lastErrorCode",errors.value(v.lastError.code,"other")}};
        }
        rows.append(row);
    }
    return rows;
}

AppStatus ForwardRuntimeHost::load(const QByteArray &projectJson,
                                   std::shared_ptr<EndpointFactory> factory, bool validationOnly)
{
    const bool productionEndpoints = !factory;
    auto native=QJsonDocument::fromJson(projectJson).object();
    const bool hasEngineeringMarker=native.contains("scadaMmsAcquisitionV1");
    native.remove("scadaMmsAcquisitionV1");
    QJsonObject resourceEnvelope;
    if(native.contains("iec61850Resources"))resourceEnvelope["iec61850Resources"]=native["iec61850Resources"];
    const auto extension=native.take("scadaDerivedInputs");
    const auto patrolExtension=native.take("ev8000Outputs");
    QSet<QString> patrolChannelIds;
    auto channels = native.value("channels").toArray();
    for (qsizetype i = 0; i < channels.size(); ++i) {
        auto channel = channels.at(i).toObject(); auto config = channel.value("config").toObject();
        if (config.value("payloadProfileId") != QJsonValue("ev8000.point.v1")) continue;
        const auto id = channel.value("id").toString();
        if (id.isEmpty() || patrolChannelIds.contains(id) || config.value("type") != QJsonValue("udp-sender"))
            return AppStatus::failure({AppErrorCode::InvalidProject, QStringLiteral("巡视 UDP 通道标记无效"), {}, {}});
        patrolChannelIds.insert(id);
        config.insert("payloadProfileId", "powercomm.point.v1"); channel.insert("config", config); channels[i] = channel;
    }
    if(!patrolChannelIds.isEmpty())native.insert("channels",channels);
    channels={};
    if(!extension.isUndefined()&&!PowerComm::ForwardWire::derivedModelEnvelope(extension))
        return AppStatus::failure({AppErrorCode::InvalidProject,"派生输入扩展无效",{}, {}});
    const bool untouched=!hasEngineeringMarker&&extension.isUndefined()&&patrolExtension.isUndefined()&&patrolChannelIds.isEmpty();
    const auto nativeBytes=untouched?projectJson:QJsonDocument(native).toJson(QJsonDocument::Compact);
    if(extension.isUndefined())native={};
    const auto decoded = ProjectModelJsonCodec::decode(nativeBytes);
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
    QVector<ExternalInputRoute> externalRoutes;
#endif
    QHash<QString,DerivedLease> derivedLeases;
    if(!extension.isUndefined()){
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
        for(const auto &entry:extension.toObject()["routes"].toArray()){
            const auto r=entry.toObject();auto withRules=native;withRules["forwardRules"]=r["outputs"];
            const auto parsed=ProjectModelJsonCodec::decode(QJsonDocument(withRules).toJson(QJsonDocument::Compact));
            if(!parsed)return AppStatus::failure(parsed.error());
            const auto canonical=ProjectModelJsonCodec::encode(parsed.value());
            if(!canonical||QJsonDocument::fromJson(canonical.value()).object()["forwardRules"]!=r["outputs"])
                return AppStatus::failure({AppErrorCode::InvalidProject,"派生输出规则非规范类型",{}, {}});
            externalRoutes.append({r["routeId"].toString(),{r["pointId"].toString()},parsed.value().forwardRules});
            DerivedLease lease;lease.pointId=r["pointId"].toString();lease.definitionSha256=r["definitionSha256"].toString();derivedLeases.insert(r["routeId"].toString(),lease);
        }
#else
        return AppStatus::failure({AppErrorCode::Unsupported,"外部输入API v1未装配",{}, {}});
#endif
    }
    if (!decoded) return AppStatus::failure(decoded.error());
    if (decoded.value().schemaVersion != 6 && decoded.value().schemaVersion != 7)
        return AppStatus::failure({AppErrorCode::InvalidProject,
                                   QStringLiteral("运行工程须为 schemaVersion=6/7"), {}, {}});
    EndpointConfigs configs;
    QHash<QString,std::shared_ptr<Ev8000SendStatistics>> sendStatistics;
    if (!patrolExtension.isUndefined()) {
        if (!patrolConfigs(patrolExtension, decoded.value(), &configs))
            return AppStatus::failure({AppErrorCode::InvalidProject, QStringLiteral("巡视 UDP 配置或点位映射无效"), {}, {}});
        const auto keys = configs.keys();
        if (QSet<QString>(keys.begin(), keys.end()) != patrolChannelIds)
            return AppStatus::failure({AppErrorCode::InvalidProject, QStringLiteral("巡视 UDP profile 与配置不一致"), {}, {}});
        if (!factory) factory = std::make_shared<DefaultEndpointFactory>(decoded.value().points);
        for (auto it=configs.cbegin();it!=configs.cend();++it) sendStatistics.insert(it.key(),it->statistics);
        factory = std::make_shared<PatrolEndpointFactory>(std::move(configs), std::move(factory));
    } else if (!patrolChannelIds.isEmpty())
        return AppStatus::failure({AppErrorCode::InvalidProject, QStringLiteral("巡视 UDP 通道缺少专用配置"), {}, {}});
    QSet<QString> durableTargets;
    for (const auto &rule : decoded.value().forwardRules)
        if (rule.enabled && rule.sendPolicy.durable) durableTargets.insert(rule.targetChannelId.value);
    if (durableTargets.size()>256)
        return AppStatus::failure({AppErrorCode::InvalidProject,"持久转发最多256个目标通道",{}, {}});
    for (const auto &binding : decoded.value().bindings) {
        if (!binding.enabled) continue;
        const auto channel=std::find_if(decoded.value().channels.begin(),decoded.value().channels.end(),
            [&](const ChannelDefinition &c){return c.id==binding.channelId && c.enabled;});
        const auto *address=std::get_if<Iec61850Address>(&binding.address);
        if (channel==decoded.value().channels.end() || !address) continue;
        for (const auto &reference : {address->valueReference,address->qualityReference,address->timestampReference}) {
            if (reference.isEmpty()) continue;
            const auto fc=reference.section('$',1,1);
            if (fc!="ST" && fc!="MX")
                return AppStatus::failure({AppErrorCode::InvalidProject,
                    "IEC61850 数据接入仅支持 ST/MX 引用，不支持控制绑定",{{"bindingId",binding.id.value}}, {}});
        }
    }
    const auto resources = Iec61850Resources::resolve(resourceEnvelope);
    if (!resources) return AppStatus::failure(resources.error());
    const auto dispatcher=m_runtime.setOutputDispatcher((m_queue || validationOnly)
        ? ProjectRuntime::OutputDispatcher([this](const ChannelId &channel,const PublishRequest &request) {
            return m_replay && !m_validationOnly ? m_replay->append(channel,request)
                : AppStatus::failure({AppErrorCode::InvalidState,"预检不执行持久转发",{}, {}});
        }) : ProjectRuntime::OutputDispatcher{});
    if (!dispatcher) return dispatcher;
    m_sendStatistics.clear();
    const auto loaded=m_runtime.load(decoded.value(), resources.value().resources, std::move(factory));
    if (!loaded) return loaded;
    // The optional batch path already has its own model readiness fence.
    // Test or host supplied factories retain their explicit endpoint contract.
    if (productionEndpoints && qEnvironmentVariableIntValue("POWERCOMM_IEC104_BATCH_OUTPUT") != 1) {
        const auto guarded=m_runtime.enableObservedOutputInterrogationBarrier();
        if (!guarded) return guarded;
    }
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
    if(!externalRoutes.isEmpty()){
        const auto configured=m_runtime.configureExternalInputRoutes(externalRoutes);
        if(!configured)return configured;
    }
#endif
    m_sendStatistics=std::move(sendStatistics);
    m_derivedLeases=std::move(derivedLeases);m_derivedClock.start();
    m_resourceDirectory = resources.value().directory;
    m_replay.reset();m_validationOnly=validationOnly;
    if (m_queue && !validationOnly) {
        const auto canonical=QJsonDocument::fromJson(projectJson).toJson(QJsonDocument::Compact);
        m_replay=std::make_unique<ForwardReplay>(&m_runtime,m_queue,
            QString::fromLatin1(QCryptographicHash::hash(canonical,QCryptographicHash::Sha256).toHex()));
        QObject::connect(m_replay.get(),&ForwardReplay::failed,&m_runtime,[this](const QString &channel,const QString &message) {
            emit m_runtime.runtimeError({AppErrorCode::ResourceFailure,message,{{"channelId",channel}}, {}});
        });
    }
    return loaded;
}

bool ForwardRuntimeHost::externalInputsAvailable() {
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
    return true;
#else
    return false;
#endif
}
void ForwardRuntimeHost::invalidateDerivedInputs(bool resetSession) {
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
    for(auto i=m_derivedLeases.begin();i!=m_derivedLeases.end();++i){
        if(i->generation)(void)m_runtime.invalidateExternalInput(i.key(),i->generation);
        i->open=false;if(resetSession){i->usedExecutions.clear();i->executionId.clear();i->sequence=0;}
    }
#endif
}
QJsonObject ForwardRuntimeHost::acceptDerivedInput(const QJsonObject &input) {
    using namespace PowerComm::ForwardWire;
    const auto rejected=[&](const char *code){return derivedPointInputResult(input,"rejected",QString::fromLatin1(code));};
    if(!validDerivedPointInput(input)||m_validationOnly)return rejected("DERIVED_INPUT_INVALID");
    auto lease=m_derivedLeases.find(input["routeId"].toString());
    if(lease==m_derivedLeases.end()||lease->pointId!=input["pointId"].toString()||lease->definitionSha256!=input["definitionSha256"].toString())return rejected("DERIVED_ROUTE_MISMATCH");
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
    const auto execution=input["executionId"].toString();const auto sequence=input["sequence"].toString().toULongLong();const auto ttl=input["leaseMillis"].toInt();
    const auto now=m_derivedClock.elapsed();
    if(lease->open&&now>=lease->expiresAt){(void)m_runtime.invalidateExternalInput(input["routeId"].toString(),lease->generation);lease->open=false;}
    if(execution!=lease->executionId){
        if(sequence!=1||lease->usedExecutions.contains(execution)||lease->usedExecutions.size()>=256||lease->generation==std::numeric_limits<quint64>::max())return rejected("DERIVED_EXECUTION_REJECTED");
        if(lease->generation)(void)m_runtime.invalidateExternalInput(input["routeId"].toString(),lease->generation);
        lease->open=false;lease->executionId=execution;lease->usedExecutions.insert(execution);lease->sequence=0;++lease->generation;
        const auto opened=m_runtime.openExternalInput(input["routeId"].toString(),lease->generation,ttl);
        if(!opened)return rejected("DERIVED_RUNTIME_UNAVAILABLE");
        lease->open=true;lease->expiresAt=now+ttl;
    }
    if(!lease->open||sequence<=lease->sequence)return rejected("DERIVED_LEASE_OR_SEQUENCE_REJECTED");
    lease->sequence=sequence;
    if(input["value"].isNull()){
        const auto invalidated=m_runtime.invalidateExternalInput(input["routeId"].toString(),lease->generation);lease->open=false;
        return derivedPointInputResult(input,"invalidated",invalidated?"DERIVED_INVALIDATED":"DERIVED_INVALIDATION_PENDING");
    }
    const auto renewed=m_runtime.renewExternalInput(input["routeId"].toString(),lease->generation,ttl);
    if(!renewed){lease->open=false;return rejected("DERIVED_LEASE_EXPIRED");}
    PointValue point;point.pointId={lease->pointId};const auto value=input["value"].toObject();
    if(value["kind"]==QJsonValue("singlePoint"))point.value=value["value"].toBool();else if(value["kind"]==QJsonValue("int64"))point.value=value["value"].toString().toLongLong();else point.value=value["value"].toDouble();
    const auto quality=input["quality"].toObject();point.quality.validity=quality["validity"]==QJsonValue("good")?Validity::Good:quality["validity"]==QJsonValue("suspect")?Validity::Suspect:Validity::Bad;
    point.quality.oldData=quality["freshness"]!=QJsonValue("fresh");point.quality.test=quality["test"].toBool();point.quality.substituted=quality["substituted"].toBool();
    const auto time=input["receivedTime"].toObject();const auto seconds=time["seconds"].toString().toLongLong();
    if(seconds>std::numeric_limits<qint64>::max()/1000-1||seconds<std::numeric_limits<qint64>::min()/1000+1){(void)m_runtime.invalidateExternalInput(input["routeId"].toString(),lease->generation);lease->open=false;return rejected("DERIVED_TIME_INVALID");}
    point.receiveTimestamp.kind=TimestampKind::AbsoluteUtc;point.receiveTimestamp.absoluteUtc=QDateTime::fromMSecsSinceEpoch(seconds*1000+time["nanos"].toInt()/1000000,QTimeZone::UTC);point.receiveTimestamp.precisionBits=0;
    const auto accepted=m_runtime.acceptExternalInput(input["routeId"].toString(),lease->generation,sequence,point);
    if(!accepted){(void)m_runtime.invalidateExternalInput(input["routeId"].toString(),lease->generation);lease->open=false;return rejected("DERIVED_RUNTIME_REJECTED");}
    lease->expiresAt=m_derivedClock.elapsed()+ttl;
    return derivedPointInputResult(input,"accepted","DERIVED_SOURCE_ACCEPTED");
#else
    return rejected("DERIVED_INPUT_UNAVAILABLE");
#endif
}

AppStatus ForwardRuntimeHost::loadRealtimeBundle(
    const PowerComm::ForwardWire::RuntimeBundle &bundle, std::shared_ptr<EndpointFactory> factory)
{
    QString error;
    const auto decoded = PowerComm::ForwardModel::decodeRuntimeBundleModel(bundle, &error);
    if (!decoded) return AppStatus::failure({AppErrorCode::InvalidProject, error, {}, {}});
    return loadRealtimeModel(*decoded, std::move(factory));
}

AppStatus ForwardRuntimeHost::loadRealtimeModel(
    const PowerComm::ForwardModel::DecodedRuntimeBundle &decoded, std::shared_ptr<EndpointFactory> factory)
{
    const bool productionEndpoints = !factory;
    QJsonObject envelope;
    if(!decoded.mmsResources.isEmpty())envelope["iec61850Resources"]=decoded.mmsResources;
    const auto resources=Iec61850Resources::resolve(envelope,true);
    if(!resources)return AppStatus::failure(resources.error());
    const auto loaded = m_runtime.load(decoded.model, resources.value().resources, std::move(factory));
    if (!loaded) return loaded;
    if (productionEndpoints && qEnvironmentVariableIntValue("POWERCOMM_IEC104_BATCH_OUTPUT") != 1) {
        const auto guarded = m_runtime.enableObservedOutputInterrogationBarrier();
        if (!guarded) return guarded;
    }
    const auto dispatcher = m_runtime.setOutputDispatcher({});
    if (!dispatcher) return dispatcher;
    m_replay.reset(); m_resourceDirectory=resources.value().directory; m_sendStatistics.clear();
    m_derivedLeases.clear(); m_validationOnly = false;
    return AppStatus::success();
}

AppStatus ForwardRuntimeHost::start()
{
    if(m_validationOnly)return AppStatus::failure({AppErrorCode::InvalidState,"仅预检工程不可运行",{}, {}});
    return m_runtime.start();
}

QJsonObject ForwardRuntimeHost::forwardQueueStatus() const {
    if(m_replay)return m_replay->status();
    auto result=m_queue?m_queue->status():QJsonObject{};
    result.insert("inFlight",0);result.insert("targets",QJsonArray{});
    result.insert("semantics","每目标FIFO；失败/崩溃重试可能重复；完成依据现有端点证据，非目标业务持久确认");return result;
}

AppStatus ForwardRuntimeHost::stop()
{
    invalidateDerivedInputs();
    return m_runtime.stop();
}

DurableForwardQueue::Protection ForwardRuntimeHost::forwardQueueProtection() const {
    return m_replay ? m_replay->protection() : DurableForwardQueue::Protection{};
}

} // namespace PowerCommForwarder
