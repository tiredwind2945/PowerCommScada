#include "localruntimeservice.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include <cmath>
#include <type_traits>
#include <limits>

namespace PowerCommForwarder {
using namespace PowerComm::ForwardWire;
using namespace PowerComm::App;
namespace {
bool fields(const QJsonObject &message, const QSet<QString> &extra) {
    QSet<QString> expected{"schemaVersion","type","requestId","instanceId"}; expected.unite(extra);
    const auto keys = message.keys(); return QSet<QString>(keys.begin(),keys.end()) == expected;
}
qint64 generation(const QJsonValue &value) {
    if (!value.isString()) return 0;
    bool ok = false; const auto n = value.toString().toLongLong(&ok);
    return ok && n > 0 && QString::number(n) == value.toString() ? n : 0;
}
QJsonValue currentJson(const std::optional<PointValue> &current) {
    if (!current) return QJsonValue::Null;
    QJsonValue scalar; bool valid=true;
    std::visit([&](const auto &v) {
        using T=std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T,qint64>) scalar=QString::number(v);
        else if constexpr (std::is_same_v<T,double>) { if (!std::isfinite(v)) valid=false; else scalar=v; }
        else scalar=QJsonValue(v);
    },current->value);
    if (!valid) return QJsonValue::Null;
    const auto &q=current->quality;
    return QJsonObject{{"value",scalar},{"receiveTime",current->receiveTimestamp.absoluteUtc.toString(Qt::ISODateWithMs)},
        {"sourceTime",current->sourceTimestamp ? QJsonValue(current->sourceTimestamp->absoluteUtc.toString(Qt::ISODateWithMs)) : QJsonValue(QJsonValue::Null)},
        {"quality",QJsonObject{{"validity",q.validity==Validity::Good ? "good" : q.validity==Validity::Bad ? "bad" : "suspect"},
            {"oldData",q.oldData},{"failure",q.failure},{"blocked",q.blocked},{"substituted",q.substituted},
            {"overflow",q.overflow},{"test",q.test}}}};
}
bool unsignedInteger(const QJsonValue &value,quint64 *result) {
    if (!value.isString()) return false;
    bool ok=false; const auto text=value.toString(); const auto number=text.toULongLong(&ok);
    if (!ok || QString::number(number)!=text) return false;
    *result=number; return true;
}
}
LocalRuntimeService::LocalRuntimeService(QObject *parent)
    : QObject(parent), m_instanceId(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    m_transferDeadline.setSingleShot(true); m_transferDeadline.setInterval(30000);
    connect(&m_transferDeadline,&QTimer::timeout,this,[this] { m_transfer.reset(); });
    connect(&m_listener,&LocalRuntimeListener::connected,this,[this](LocalRuntimeConnection *connection) {
        connect(connection,&LocalRuntimeConnection::message,this,[this,connection](const QJsonObject &message) { handle(connection,message); });
        connect(connection,&LocalRuntimeConnection::closed,this,[this] { m_transfer.reset(); m_transferDeadline.stop(); });
    });
    resetPointStream();
    connect(&m_pointSource,&Scada::ManagedPointSource::projectedObserved,this,[this](const Scada::ProjectedPointObservation &observation) {
        if (!observation.hasUpdate()) return;
        m_journal.append(observation.event().current.pointId.value,currentJson(observation.event().current));
    });
    connect(&m_pointSource,&Scada::ManagedPointSource::rawObserved,this,[this](const PointStoreEvent &event) {
        if (event.current.eventKind!=PointEventKind::SequenceOfEvents) return;
        const auto binding=m_pointSource.bindings().constFind(event.current.pointId.value);
        QJsonObject projected; QString error;
        const auto eventId=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (binding==m_pointSource.bindings().cend() || !Scada::PointObservationProjector::projectSoe(
                event,*binding,eventId,m_activeHash,m_soeJournal.nextSequence(),&projected,&error)) {
            if (m_soeRejected<std::numeric_limits<quint64>::max()) ++m_soeRejected;
            return;
        }
        m_soeJournal.append(event.current.pointId.value,projected);
    });
    connect(&m_pointSource,&Scada::ManagedPointSource::invalidated,this,[this] { resetPointStream(); });
}
void LocalRuntimeService::resetPointStream() {
    m_journal.reset();
}
bool LocalRuntimeService::listen(const QString &path, QString *error) { return m_listener.listen(path,error); }
void LocalRuntimeService::shutdown() { m_listener.close(); m_transfer.reset(); m_candidate.reset(); m_activationOwner.reset(); if (m_runtime) m_runtime->stop(); }
QString LocalRuntimeService::state() const {
    if (!m_runtime) return "stopped";
    if (m_outputFailure) return "error";
    switch (m_runtime->runtime().state()) {
    case ProjectRuntimeState::Empty: case ProjectRuntimeState::Stopped: case ProjectRuntimeState::Ready: return "stopped";
    case ProjectRuntimeState::Starting: return "starting";
    case ProjectRuntimeState::Running: return "running";
    case ProjectRuntimeState::Degraded: return "degraded";
    case ProjectRuntimeState::Stopping: return "stopping";
    case ProjectRuntimeState::Error: return "error";
    }
    return "error";
}
void LocalRuntimeService::handle(LocalRuntimeConnection *connection,const QJsonObject &message) {
    const auto type = message.value("type").toString(); bool ok = false; QString code = "INVALID_REQUEST";
    QJsonArray points, channels; QJsonObject controlContext;
    if (type == "status" && fields(message,{})) { ok = true; code = "OK"; }
    else if(type=="controlPreflight"&&fields(message,{"generation","configSha256","channelId","pointId","bindingId","commonAddress"})){
        const auto gen=generation(message["generation"]);
        const auto channelId=message["channelId"].toString(),pointId=message["pointId"].toString(),
            bindingId=message["bindingId"].toString();
        const auto ca=message["commonAddress"].toInt(-1);
        if(!gen||channelId.isEmpty()||channelId.size()>128||pointId.isEmpty()||pointId.size()>128
            ||bindingId.isEmpty()||bindingId.size()>128||ca<1||ca>65535||message["commonAddress"]!=ca)
            code="CONTROL_CONTEXT_INVALID";
        else if(gen!=m_activeGeneration||message["configSha256"]!=m_activeHash)
            code="CONTROL_REVISION_CHANGED";
        else if(!m_runtime||state()!="running"||m_pointSource.needsResubscribe())
            code="CONTROL_RUNTIME_NOT_CURRENT";
        else{
            auto &runtime=m_runtime->runtime();
            const auto binding=m_pointSource.bindings().constFind(pointId);
            const ChannelDefinition *channel=nullptr;
            for(const auto &c:runtime.project().channels)if(c.id.value==channelId){channel=&c;break;}
            if(!channel||channel->protocol!=ProtocolKind::Iec104||channel->role!=ChannelRole::Client
                ||std::get<Iec104ClientConfig>(channel->config).commonAddress!=ca
                ||binding==m_pointSource.bindings().cend()||!binding->enabled||binding->id.value!=bindingId
                ||binding->channelId.value!=channelId||binding->mode!=BindingMode::DataInput)
                code="CONTROL_BINDING_CHANGED";
            else{
                const auto stat=runtime.channelManager()->statistics({channelId});
                const auto seen=m_pointSource.latest().constFind(pointId);
                if(!stat||!stat.value().generation||stat.value().state!=ChannelState::Running
                    ||seen==m_pointSource.latest().cend()||seen->propagation.originBindingId!=binding->id
                    ||seen->propagation.originChannelId!=binding->channelId
                    ||seen->propagation.originGeneration!=stat.value().generation)code="CONTROL_EVIDENCE_UNAVAILABLE";
                else{
                    const auto &sample=seen->current;
                    const auto received=sample.receiveTimestamp.absoluteUtc;
                    const auto age=received.msecsTo(QDateTime::currentDateTimeUtc());
                    const auto &q=sample.quality;
                    if(!received.isValid()||age<0||age>30000||q.validity!=Validity::Good
                        ||q.oldData||q.failure||q.blocked||q.substituted||q.overflow||q.test)
                        code="CONTROL_EVIDENCE_NOT_FRESH";
                    else{
                        ok=true;code="CONTROL_CONTEXT_VERIFIED";
                        controlContext={{"channelId",channelId},{"pointId",pointId},{"bindingId",bindingId},
                            {"channelGeneration",QString::number(stat.value().generation)},
                            {"observationGeneration",QString::number(seen->propagation.originGeneration)},
                            {"streamEpoch",m_journal.epoch()},{"observedAtUtc",received.toUTC().toString(Qt::ISODateWithMs)},
                            {"executionSupported",false}}; // A read-only snapshot is never a grant.
                    }
                }
            }
        }
    }
    else if (type=="readChannels" && fields(message,{"channelIds"}) && message.value("channelIds").isArray()) {
        const auto ids=message.value("channelIds").toArray(); QSet<QString> seen;
        ok=!ids.isEmpty() && ids.size()<=256;
        for (const auto &id : ids) {
            if (!id.isString() || id.toString().isEmpty() || id.toString().size()>128 || seen.contains(id.toString())) { ok=false; break; }
            seen.insert(id.toString());
        }
        if (ok) {
            static const QHash<ChannelState,QString> states{{ChannelState::Stopped,"stopped"},{ChannelState::Starting,"starting"},
                {ChannelState::Connecting,"connecting"},{ChannelState::Initializing,"initializing"},{ChannelState::Running,"running"},
                {ChannelState::Disconnected,"disconnected"},{ChannelState::Stopping,"stopping"},{ChannelState::Error,"error"}};
            for (const auto &id : ids) {
                bool exists=false;
                if (m_runtime) for (const auto &channel : m_runtime->runtime().project().channels)
                    if (channel.id.value==id.toString()) { exists=true; break; }
                const auto state=exists ? states.value(m_runtime->runtime().channelManager()->state({id.toString()}),"unavailable") : QStringLiteral("unavailable");
                channels.append(QJsonObject{{"id",id},{"state",state}});
            }
            code="OK";
        }
    }
    else if (type == "readPoints" && fields(message,{"pointIds"}) && message.value("pointIds").isArray()) {
        const auto ids=message.value("pointIds").toArray(); QSet<QString> seen;
        ok=!ids.isEmpty() && ids.size()<=256;
        for (const auto &id : ids) {
            if (!id.isString() || id.toString().isEmpty() || id.toString().size()>128 || seen.contains(id.toString())) { ok=false; break; }
            seen.insert(id.toString());
        }
        if (ok && m_pointSource.needsResubscribe()) { ok=false; code="POINT_STREAM_UNAVAILABLE"; }
        if (ok) {
            for (const auto &id : ids) {
                const auto it=m_pointSource.latest().constFind(id.toString());
                const auto current=it==m_pointSource.latest().cend() ? std::optional<PointValue>{} : std::optional<PointValue>{it->current};
                points.append(QJsonObject{{"id",id},{"current",currentJson(current)}});
            }
            code="OK";
        }
    }
    else if ((type=="readChanges" || type=="readSoe") && fields(message,{"streamEpoch","afterSequence"})) {
        quint64 after=0;
        if (m_pointSource.needsResubscribe()) code="POINT_STREAM_UNAVAILABLE";
        else if (message.value("streamEpoch").isString() && unsignedInteger(message.value("afterSequence"),&after)) {
            const auto &journal=type=="readSoe"?m_soeJournal:m_journal;
            const auto result=journal.read(message.value("streamEpoch").toString(),after);
            if (!result.ok) code="RESYNC_REQUIRED";
            else { ok=true; code="OK"; points=result.events; }
        }
    }
    else if (type == "prepareBegin" && fields(message,{"transferId","generation","configSha256","modelSha256","totalBytes"})) {
        const auto total = message.value("totalBytes"); const auto gen = generation(message.value("generation"));
        if (total.isDouble() && total.toDouble() == total.toInt(-1) && message.value("transferId").isString()
            && message.value("configSha256").isString() && message.value("modelSha256").isString()) {
            ok = m_transfer.begin(message.value("transferId").toString(),gen,message.value("configSha256").toString().toLatin1(),
                message.value("modelSha256").toString().toLatin1(),total.toInt());
            if (ok) { m_candidate.reset(); m_transferElapsed.start(); m_transferDeadline.start(); code = "OK"; }
        }
    } else if (type == "prepareChunk" && fields(message,{"transferId","offset","data"})) {
        const auto offset = message.value("offset"), text = message.value("data");
        if (m_transferElapsed.isValid() && m_transferElapsed.elapsed() <= 180000
            && message.value("transferId").isString() && offset.isDouble() && offset.toDouble() == offset.toInt(-1) && text.isString()) {
            const auto encoded = text.toString().toLatin1();
            const auto decoded = QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
            if (decoded && decoded.decoded.toBase64() == encoded)
                ok = m_transfer.append(message.value("transferId").toString(),offset.toInt(),decoded.decoded);
            if (ok) { m_transferDeadline.start(); code = "OK"; }
        }
        if (!ok) { m_transfer.reset(); m_transferDeadline.stop(); }
    } else if (type == "prepareEnd" && fields(message,{"transferId"}) && message.value("transferId").isString()) {
        auto candidate = m_transferElapsed.isValid() && m_transferElapsed.elapsed() <= 180000
            ? m_transfer.finish(message.value("transferId").toString()) : std::nullopt;
        m_transfer.reset(); m_transferDeadline.stop();
        if (candidate) {
            ForwardRuntimeHost validator; const auto validated = validator.load(candidate->model,{},true);
            if (validated) { m_candidate = std::move(*candidate); ok = true; code = "OK"; }
            else code = "MODEL_INVALID";
        }
    } else if (type=="reloadControl"&&fields(message,{"generation","configSha256","routeGeneration"})){
        const auto routeGeneration=generation(message.value("routeGeneration"));
        if(!m_controlReloadHook)code="CONTROL_RELOAD_UNSUPPORTED";
        else if(!routeGeneration||!m_runtime||state()!="running"||
            generation(message.value("generation"))!=m_activeGeneration||
            message.value("configSha256").toString()!=m_activeHash)code="CONTROL_RELOAD_CONFLICT";
        else if(routeGeneration==m_appliedControlGeneration){
            code=m_controlApplyCode;
            ok=true;
        }else{
            m_appliedControlGeneration=0;
            try{
                code=m_controlReloadHook(m_runtime->runtime(),m_activeGeneration,m_activeHash.toLatin1(),
                    routeGeneration,m_activationOwner);
                ok=code=="OK"||code=="CONTROL_DISABLED";
                if(ok){m_appliedControlGeneration=routeGeneration;m_controlApplyCode=code;}
            }catch(...){code="CONTROL_RELOAD_REJECTED";}
        }
    } else if (type == "stop" && fields(message,{})) {
        m_appliedControlGeneration=0;
        m_activationOwner.reset();
        if (!m_runtime) ok = true;
        else ok = bool(m_runtime->stop());
        if (ok) m_outputFailure = false;
        code = ok ? "OK" : "STOP_FAILED";
    } else if (type == "activate" && fields(message,{"generation","configSha256"})) {
        const auto gen = generation(message.value("generation"));
        if (m_candidate && gen == m_candidate->generation && message.value("configSha256").toString().toLatin1() == m_candidate->configurationSha256
            && state() == "stopped") {
            m_activationOwner.reset();
            m_appliedControlGeneration=0;
            // Local channels share a bounded window, not a single GI slot.
            auto next = std::make_unique<ForwardRuntimeHost>(false);
            auto loaded = next->load(m_candidate->model);
            if (loaded && qEnvironmentVariableIntValue("POWERCOMM_IEC104_BATCH_OUTPUT") != 1)
                loaded = next->runtime().enableStandaloneTelemetryBackpressure();
            if (loaded) {
                auto *current = next.get();
                m_pointSource.detach(); resetPointStream(); m_soeJournal.reset();
                bool hasInputs=false;
                for (const auto &binding : current->runtime().project().bindings)
                    if (binding.enabled && binding.mode==BindingMode::DataInput) { hasInputs=true; break; }
                if (!m_pointSource.attach(&current->runtime()) || (hasInputs && !m_pointSource.canStream())) {
                    m_pointSource.detach(); code="POINT_STREAM_INVALID";
                }
                else {
                connect(&current->runtime(),&ProjectRuntime::stateChanged,this,[this,current](ProjectRuntimeState state,const AppError &error) {
                    if (m_runtime.get() != current) return;
                    if (state == ProjectRuntimeState::Error) m_lastError = error.message.left(512);
                    else if (state == ProjectRuntimeState::Running && !m_outputFailure
                        && current->runtime().inputDeliveryStatistics().overflows==0) m_lastError.clear();
                });
                connect(&current->runtime(),&ProjectRuntime::runtimeError,this,[this,current](const AppError &error) {
                    if (m_runtime.get()==current && !m_outputFailure && error.context.value("telemetryGap").toBool())
                        m_lastError=error.message.left(512);
                });
                connect(current->runtime().channelManager(), &ChannelManager::channelStateChanged, this,
                    [this,current,gen](const ChannelStateSnapshot &snapshot) {
                    if (m_runtime.get()!=current || snapshot.state!=ChannelState::Error) return;
                    const auto &project=current->runtime().project();
                    const ChannelDefinition *definition=nullptr;
                    for (const auto &channel : project.channels)
                        if (channel.id==snapshot.channelId) { definition=&channel; break; }
                    if (!definition) return;
                    if (definition->protocol!=ProtocolKind::Iec104 || definition->role!=ChannelRole::Client) {
                        // Keep the existing saved-but-not-running contract for a
                        // forwarding endpoint that cannot be started (e.g. bind failure).
                        m_outputFailure=true;
                        m_lastError=snapshot.error.message.left(512);
                        QTimer::singleShot(0,this,[this,current,gen] {
                            if (m_runtime.get()==current && m_activeGeneration==gen && m_outputFailure) {
                                m_activationOwner.reset();
                                m_appliedControlGeneration=0;
                                (void)current->stop();
                            }
                        });
                        return;
                    }
                    // A GI or startup-ready timeout can leave this endpoint in
                    // Error or Stopped. Retry only that IEC104 client after a delay.
                    if (snapshot.error.code!=AppErrorCode::Timeout
                            && !(snapshot.error.cause && snapshot.error.cause->domain==PowerComm::ErrorDomain::Iec104
                                 && snapshot.error.cause->code==PowerComm::ErrorCode::Timeout)) return;
                    const auto *config=std::get_if<Iec104ClientConfig>(&definition->config);
                    if (!config || !config->autoReconnect) return;
                    QTimer::singleShot(qMax(100,config->reconnectIntervalMs),this,[this,current,gen,id=snapshot.channelId,channelGen=snapshot.generation] {
                        if (m_runtime.get()!=current || m_activeGeneration!=gen || m_outputFailure) return;
                        const auto runtimeState=current->runtime().state();
                        if (runtimeState!=ProjectRuntimeState::Starting && runtimeState!=ProjectRuntimeState::Running
                            && runtimeState!=ProjectRuntimeState::Degraded) return;
                        auto *manager=current->runtime().channelManager();
                        const auto stat=manager->statistics(id);
                        if (stat && stat.value().generation==channelGen
                            && (stat.value().state==ChannelState::Error || stat.value().state==ChannelState::Stopped))
                            (void)manager->restart(id);
                    });
                });
                m_runtime = std::move(next); m_activeGeneration = gen; m_activeHash = QString::fromLatin1(m_candidate->configurationSha256);
                m_lastError.clear(); m_outputFailure=false;
                m_candidate.reset();
                if(m_activationHook){
                    try { m_activationOwner=m_activationHook(m_runtime->runtime(),gen,m_activeHash.toLatin1()); }
                    catch (...) { qWarning("local runtime activation extension unavailable"); }
                }
                if (m_runtime->runtime().project().channels.isEmpty()) ok = true;
                else { const auto started = m_runtime->start(); ok = bool(started); if (!started) m_lastError = started.error().message.left(512); }
                if(!ok)m_activationOwner.reset();
                code = ok ? "OK" : "START_FAILED";
                }
            } else code = "MODEL_INVALID";
        } else code = "ACTIVATION_CONFLICT";
    }
    QJsonObject response{{"schemaVersion",1},{"type","result"},{"requestId",message.value("requestId")},
        {"instanceId",m_instanceId},{"command",type},{"ok",ok},{"code",code},{"state",state()},
        {"generation",QString::number(m_activeGeneration)},{"configSha256",m_activeHash},{"error",m_lastError}};
    if (type=="readPoints") response.insert("points",points);
    if (type=="status") {
        response.insert("soeRetained",QString::number(m_soeJournal.size()));
        response.insert("soeDropped",QString::number(m_soeJournal.dropped()));
        response.insert("soeRejected",QString::number(m_soeRejected));
        response.insert("pointDropped",QString::number(m_journal.dropped()));
        response.insert("soeEpoch",m_soeJournal.epoch());
        response.insert("soeFirst",QString::number(m_soeJournal.firstSequence()));
        response.insert("soeNext",QString::number(m_soeJournal.nextSequence()));
    }
    if (type=="readChannels") response.insert("channels",channels);
    if (type=="controlPreflight") response.insert("controlContext",controlContext);
    if (type=="readPoints" || type=="readChanges" || type=="readSoe") {
        if (type!="readPoints") response.insert("points",points);
        const auto &journal=type=="readSoe"?m_soeJournal:m_journal;
        response.insert("streamEpoch",journal.epoch()); response.insert("nextSequence",QString::number(journal.nextSequence()));
        response.insert("droppedEvents",QString::number(journal.dropped()));
    }
    connection->send(response);
}
}
