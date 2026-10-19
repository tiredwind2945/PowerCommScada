#include "managedconfigservice.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <limits>

namespace PowerCommForwarder::Scada {

using PowerComm::App::ProjectRuntimeState;

ManagedConfigService::ManagedConfigService(int activationTimeoutMs,
                                           QString snapshotPath, QObject *parent)
    : QObject(parent), m_snapshotStore(std::move(snapshotPath))
{
    connect(&m_pointSource, &ManagedPointSource::rawObserved,
            &m_eventCollector, &SoeEventCollector::observe, Qt::DirectConnection);
    connect(&m_pointSource, &ManagedPointSource::invalidated,
            this, &ManagedConfigService::invalidateCapture);
    connect(&m_eventCollector, &SoeEventCollector::captureFailed,
            this, [this] { invalidateCapture(); });
    connect(&m_host.runtime(), &PowerComm::App::ProjectRuntime::runtimeError,
            this, [this](const PowerComm::App::AppError &error) {
        if (!isPendingOutputSnapshot(error)) invalidateCapture();
    });
    m_activationDeadline.setSingleShot(true);
    m_activationDeadline.setInterval(qMax(1, activationTimeoutMs));
    connect(&m_activationDeadline, &QTimer::timeout, this, [this] {
        if (m_restoring) {
            m_restoring = false;
            m_actualUnknown = true;
            (void)m_host.stop();
            m_pointSource.detach();
            emit restored(false);
            return;
        }
        if (m_activating) activationFailed();
    });
    connect(&m_host.runtime(), &PowerComm::App::ProjectRuntime::stateChanged,
            this, [this](ProjectRuntimeState state, const PowerComm::App::AppError &) {
        if (state == ProjectRuntimeState::Stopped || state == ProjectRuntimeState::Error)
            invalidateCapture();
        if (m_restoring) {
            if (state == ProjectRuntimeState::Running) {
                m_restoring = false;
                m_activationDeadline.stop();
                m_actualRevision = std::move(m_restoreRevision);
                m_activeProjectId = std::move(m_restoreProjectId);
                emit restored(true);
            } else if (state == ProjectRuntimeState::Error) {
                m_restoring = false;
                m_actualUnknown = true;
                m_activationDeadline.stop();
                (void)m_host.stop();
                m_pointSource.detach();
                emit restored(false);
            }
            return;
        }
        if (!m_activating) {
            if (!m_actualRevision.isEmpty()
                && (state == ProjectRuntimeState::Error
                    || state == ProjectRuntimeState::Stopped)) {
                m_actualRevision.clear();
                m_activeProjectId.clear();
                m_actualUnknown = true;
                m_pointSource.detach();
            }
            return;
        }
        if (state == ProjectRuntimeState::Stopped) {
            QTimer::singleShot(0, this, &ManagedConfigService::advanceActivation);
        } else if (state == ProjectRuntimeState::Running) {
            QTimer::singleShot(0, this, [this] {
                if (!m_activating) return;
                if (m_host.runtime().state() != ProjectRuntimeState::Running) return;
                if (m_transition == Transition::StartRollback) {
                    m_actualRevision = m_committed->context.configRevision;
                    m_activeProjectId = m_committed->context.projectId;
                    m_activating = false;
                    m_transition = Transition::None;
                    m_activationDeadline.stop();
                    finish(ConfigPhase::Failed, QStringLiteral("ACTIVATION_FAILED"));
                    return;
                }
                if (m_snapshotStore.enabled() && !m_snapshotStore.save(*m_prepared)) {
                    activationFailed();
                    return;
                }
                m_committed = m_prepared;
                m_committedFactory = m_preparedFactory;
                m_actualRevision = m_prepared->context.configRevision;
                m_activeProjectId = m_prepared->context.projectId;
                m_activating = false;
                m_transition = Transition::None;
                m_activationDeadline.stop();
                finish(ConfigPhase::Applied);
            });
        } else if (state == ProjectRuntimeState::Error) {
            QTimer::singleShot(0, this, &ManagedConfigService::activationFailed);
        }
    });
}

void ManagedConfigService::setEventQueue(DurableEventQueue *queue)
{
    QObject::disconnect(m_queueFailureConnection);
    invalidateCapture();
    m_eventQueue = queue;
    if (queue)
        m_queueFailureConnection = connect(queue, &DurableEventQueue::operationFailed,
            this, [this] { invalidateCapture(); });
}

void ManagedConfigService::invalidateCapture()
{
    m_captureValid = false;
    if (m_captureFailureGeneration != std::numeric_limits<quint64>::max())
        ++m_captureFailureGeneration;
    emit recoveryCaptureInvalidated();
}

bool ManagedConfigService::isPendingOutputSnapshot(const PowerComm::App::AppError &error)
{
    using namespace PowerComm::App;
    // Framework reports an output's missing first value as a runtime diagnostic.
    // It has not dropped an input observation. Recognize only the declared,
    // output-only binding and this exact context shape; all other errors still
    // invalidate capture, and this exception never restores an invalid capture.
    if (error.code != AppErrorCode::ReferenceNotFound || error.cause
        || error.context.size() != 3) return false;
    const auto channelValue = error.context.value(QStringLiteral("channelId"));
    const auto bindingValue = error.context.value(QStringLiteral("bindingId"));
    const auto pointValue = error.context.value(QStringLiteral("pointId"));
    if (channelValue.metaType().id() != QMetaType::QString
        || bindingValue.metaType().id() != QMetaType::QString
        || pointValue.metaType().id() != QMetaType::QString) return false;
    const auto channelId = channelValue.toString();
    const auto bindingId = bindingValue.toString();
    const auto pointId = pointValue.toString();
    if (channelId.isEmpty() || bindingId.isEmpty() || pointId.isEmpty()
        || m_pointSource.bindings().contains(pointId)) return false;
    auto &runtime = m_host.runtime();
    const auto &model = runtime.project();
    if (runtime.pointStore()->value(PointId{pointId})
        || std::any_of(model.bindings.cbegin(), model.bindings.cend(),
            [&](const PointBinding &binding) {
                return binding.pointId.value == pointId && binding.mode == BindingMode::DataInput;
            })) return false;
    const auto binding = std::find_if(model.bindings.cbegin(), model.bindings.cend(),
        [&](const PointBinding &candidate) {
            return candidate.enabled && candidate.mode == BindingMode::DataOutput
                && candidate.id.value == bindingId && candidate.channelId.value == channelId
                && candidate.pointId.value == pointId;
        });
    if (binding == model.bindings.cend()) return false;
    return std::any_of(model.channels.cbegin(), model.channels.cend(),
        [&](const ChannelDefinition &channel) {
            return channel.enabled && channel.id.value == channelId
                && (channel.role == ChannelRole::Server || channel.role == ChannelRole::Sender);
        });
}

bool ManagedConfigService::canRecoveryAnchor() const
{
    // The first SCADA anchor repository rechecks IEC104 published ownership.
    // Keep other supported point streams available without negotiating anchors.
    for (const auto &binding : m_pointSource.bindings())
        if (!std::holds_alternative<PowerComm::App::Iec104Address>(binding.address)) return false;
    return m_captureValid && !m_captureId.isEmpty() && m_eventQueue
        && m_pointSource.canStream()
        && m_eventQueue->status().value(QStringLiteral("ready")).toBool()
        && m_eventQueue->status().value(QStringLiteral("failedOperations")).toInteger()
            == m_captureQueueFailureGeneration;
}

bool ManagedConfigService::attachCapture(const QString &projectId,
    const QString &nodeId, const QString &revision)
{
    invalidateCapture();
    m_captureId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!m_eventQueue) return true;
    const bool shared = m_pointSource.canStream();
    if (!m_eventCollector.attach(&m_host.runtime(), m_eventQueue,
        projectId, nodeId, revision, shared)) return false;
    m_captureQueueFailureGeneration = m_eventQueue->status()
        .value(QStringLiteral("failedOperations")).toInteger();
    m_captureValid = shared;
    return true;
}

bool ManagedConfigService::writeResult(const ConfigContext &context,
                                       ConfigPhase phase, QString errorCode,
                                       QByteArray *payload, QString *error) const
{
    return ConfigPublicationCodec::encodeResult(
        {context, phase, m_actualRevision, std::move(errorCode)}, payload, error);
}

bool ManagedConfigService::prepare(
    QByteArrayView payload, const ForwardWelcome &trustedWelcome,
    QByteArray *resultPayload,
    std::shared_ptr<PowerComm::App::EndpointFactory> factory,
    const QSet<QString> &trustedCapabilities, QString *error)
{
    if (!resultPayload) return false;
    PrepareConfig request;
    if (!ConfigPublicationCodec::decodePrepare(payload, &request, error)) return false;
    const ConfigContext &context = request.context;
    if (!ConfigPublicationCodec::matchesWelcome(context, trustedWelcome))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("STALE_SESSION"), resultPayload, error);
    const auto modelObject = QJsonDocument::fromJson(request.projectModelJson).object();
    if (modelObject.contains("iec61850Resources")
        && (!trustedWelcome.negotiatedCapabilities.contains("iec61850ResourcesV1")
            || !request.requiredCapabilities.contains("iec61850ResourcesV1")
            || !trustedWelcome.negotiatedCapabilities.contains("iec61850DataV1")
            || !request.requiredCapabilities.contains("iec61850DataV1")))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("UNSUPPORTED_OPERATION"), resultPayload, error);
    if (trustedWelcome.expectedConfigRevisions.value(context.projectId)
        != request.expectedActualRevision)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    for (const QString &capability : request.requiredCapabilities) {
        const bool optional = capability == QStringLiteral("iec61850ResourcesV1")
            || capability == QStringLiteral("iec61850DataV1")
            || capability == QStringLiteral("alarmRecoveryAnchorV1")
            || capability == QStringLiteral("controlProtocolV1") || capability == QStringLiteral("controlContextV1") || capability == QStringLiteral("controlSimulationV1") || capability == QStringLiteral("controlAutomaticSimulationV1");
        if (!trustedCapabilities.contains(capability)
            || (optional && !trustedWelcome.negotiatedCapabilities.contains(capability)))
            return writeResult(context, ConfigPhase::Rejected,
                               QStringLiteral("UNSUPPORTED_OPERATION"), resultPayload, error);
    }
    if (m_actualUnknown)
        return writeResult(context, ConfigPhase::ActualUnknown,
                           QStringLiteral("ACTUAL_UNKNOWN"), resultPayload, error);
    if (m_activating || m_restoring
        || request.expectedActualRevision != m_actualRevision)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    if (!m_activeProjectId.isEmpty() && m_activeProjectId != context.projectId)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    if (m_prepared && m_prepared->context.configRevision == m_actualRevision)
        m_prepared.reset();
    if (m_prepared) {
        if (ConfigPublicationCodec::samePublication(m_prepared->context, context))
            return writeResult(context, ConfigPhase::Prepared, {}, resultPayload, error);
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    }
    // Preflight never touches the live host or binds an endpoint socket.
    ForwardRuntimeHost staging;
    auto &candidate = m_actualRevision.isEmpty() ? m_host : staging;
    const auto loaded = candidate.load(request.projectModelJson, factory, true);
    ManagedPointSource source;
    if (!loaded || !source.attach(&candidate.runtime()))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("INVALID_CONFIG"), resultPayload, error);
    bool enabledChannel = false;
    for (const auto &channel : candidate.runtime().project().channels)
        enabledChannel = enabledChannel || channel.enabled;
    if (!enabledChannel)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("INVALID_CONFIG"), resultPayload, error);
    if (m_actualRevision.isEmpty()) m_pointSource.attach(&m_host.runtime());
    m_preparedFactory = std::move(factory);
    m_prepared = std::move(request);
    return writeResult(m_prepared->context, ConfigPhase::Prepared, {}, resultPayload, error);
}

bool ManagedConfigService::activate(QByteArrayView payload,
                                    const ForwardWelcome &trustedWelcome,
                                    QString *error)
{
    ActivateConfig request;
    if (!ConfigPublicationCodec::decodeActivate(payload, &request, error)) return false;
    const ConfigContext &context = request.context;
    QByteArray result;
    if (!ConfigPublicationCodec::matchesWelcome(context, trustedWelcome)) {
        if (!writeResult(context, ConfigPhase::Rejected,
                         QStringLiteral("STALE_SESSION"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (m_actualUnknown) {
        if (!writeResult(context, ConfigPhase::ActualUnknown,
                         QStringLiteral("ACTUAL_UNKNOWN"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (!m_prepared
        || trustedWelcome.expectedConfigRevisions.value(context.projectId)
               != m_prepared->expectedActualRevision
        || !ConfigPublicationCodec::samePublication(m_prepared->context, context)) {
        if (!writeResult(context, ConfigPhase::Rejected,
                         QStringLiteral("NOT_PREPARED"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (m_actualRevision == context.configRevision) {
        const ConfigPhase phase = m_actualRevision == context.configRevision
            ? ConfigPhase::Applied : ConfigPhase::Rejected;
        const QString code = phase == ConfigPhase::Applied
            ? QString{} : QStringLiteral("REVISION_CONFLICT");
        if (!writeResult(context, phase, code, &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (m_activating || m_restoring) {
        if (!writeResult(context, ConfigPhase::Rejected,
                         QStringLiteral("REVISION_CONFLICT"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    m_activating = true;
    m_transition = Transition::StopCandidate;
    emit activationStarting();
    invalidateCapture();
    m_activationDeadline.start();
    m_pointSource.detach();
    m_eventCollector.detach();
    if (m_host.runtime().state() == ProjectRuntimeState::Ready
        || m_host.runtime().state() == ProjectRuntimeState::Stopped) {
        advanceActivation();
    } else if (!m_host.stop()) {
        activationFailed();
    }
    return true;
}

bool ManagedConfigService::restore(
    QStringView expectedNodeId,
    std::shared_ptr<PowerComm::App::EndpointFactory> factory, QString *error)
{
    if (m_restoring || m_activating || !m_actualRevision.isEmpty()
        || m_actualUnknown || m_prepared)
        return false;
    ManagedConfigSnapshot snapshot;
    if (!m_snapshotStore.load(&snapshot, error)) {
        m_actualUnknown = true;
        return false;
    }
    if (expectedNodeId.isEmpty() || snapshot.nodeId != expectedNodeId) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("已应用配置快照节点不匹配");
        return false;
    }
    m_committedFactory = factory;
    PrepareConfig committed;
    committed.context.projectId = snapshot.projectId;
    committed.context.nodeId = snapshot.nodeId;
    committed.context.publicationId = snapshot.publicationId;
    committed.context.configRevision = snapshot.configRevision;
    committed.projectModelJson = snapshot.projectModelJson;
    m_committed = committed;
    const auto loaded = m_host.load(snapshot.projectModelJson, std::move(factory));
    if (!loaded) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("已应用配置快照运行模型无效");
        return false;
    }
    if (!m_pointSource.attach(&m_host.runtime())) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("无法订阅已应用工程的点值来源");
        return false;
    }
    bool enabledChannel = false;
    for (const auto &channel : m_host.runtime().project().channels)
        enabledChannel = enabledChannel || channel.enabled;
    if (!enabledChannel) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("已应用配置快照无启用通道");
        return false;
    }
    if (!attachCapture(snapshot.projectId, snapshot.nodeId, snapshot.configRevision)) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("无法订阅SOE持久事件采集");
        return false;
    }
    m_restoreRevision = snapshot.configRevision;
    m_restoreProjectId = snapshot.projectId;
    m_restoring = true;
    m_activationDeadline.start();
    const auto started = m_host.start();
    if (!started && m_restoring) {
        m_restoring = false;
        m_actualUnknown = true;
        m_activationDeadline.stop();
        (void)m_host.stop();
        emit restored(false);
    }
    return bool(started);
}

void ManagedConfigService::revokeSession()
{
    // An accepted activation completes locally even when its reply is lost.
    // Re-handshake reports only the revision whose snapshot was committed.
    if (!m_activating) m_prepared.reset();
}

void ManagedConfigService::advanceActivation()
{
    if (!m_activating) return;
    const bool rollback = m_transition == Transition::StopRollback;
    if (!rollback && m_transition != Transition::StopCandidate) return;
    const auto &request = rollback ? m_committed : m_prepared;
    m_transition = rollback ? Transition::StartRollback : Transition::StartCandidate;
    m_pointSource.detach();
    m_eventCollector.detach();
    if (!request || !m_host.load(request->projectModelJson,
                                rollback ? m_committedFactory : m_preparedFactory)
        || !m_pointSource.attach(&m_host.runtime())
        || !attachCapture(request->context.projectId, request->context.nodeId,
                          request->context.configRevision)
        || !m_host.start())
        activationFailed();
}

void ManagedConfigService::activationFailed()
{
    if (!m_activating) return;
    invalidateCapture();
    m_pointSource.detach();
    m_eventCollector.detach();
    if (m_committed && m_transition != Transition::StopRollback
        && m_transition != Transition::StartRollback) {
        m_transition = Transition::StopRollback;
        m_activationDeadline.start();
        if (m_host.runtime().state() == ProjectRuntimeState::Stopped
            || m_host.runtime().state() == ProjectRuntimeState::Ready) {
            QTimer::singleShot(0, this, &ManagedConfigService::advanceActivation);
        } else if (!m_host.stop()) {
            activationFailed();
        }
        return;
    }
    m_activating = false;
    m_actualUnknown = true;
    m_actualRevision.clear();
    m_activeProjectId.clear();
    m_transition = Transition::None;
    m_activationDeadline.stop();
    (void)m_host.stop();
    finish(ConfigPhase::ActualUnknown, QStringLiteral("ACTUAL_UNKNOWN"));
}

void ManagedConfigService::finish(ConfigPhase phase, QString errorCode)
{
    if (!m_prepared) return;
    QByteArray result;
    if (writeResult(m_prepared->context, phase, std::move(errorCode), &result))
        emit resultReady(result);
}

bool ManagedConfigService::configStateResponse(
    QByteArrayView query, const ForwardWelcome &welcome, QByteArray *response) const
{
    if (!response || query.empty() || query.size() > 4096) return false;
    const auto document = QJsonDocument::fromJson(query.toByteArray());
    if (!document.isObject()) return false;
    const auto object = document.object();
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    const auto requestId = object.value("requestId").toString();
    const auto projectId = object.value("projectId").toString();
    if (object.size() != 8 || object.value("protocolVersion") != "1"
        || object.value("schemaVersion") != 1 || object.value("messageType") != "QueryConfigState"
        || !id.match(requestId).hasMatch() || !id.match(projectId).hasMatch()
        || object.value("nodeId") != welcome.nodeId || object.value("instanceId") != welcome.instanceId
        || object.value("sessionEpoch") != QString::number(welcome.sessionEpoch)
        || !welcome.expectedConfigRevisions.contains(projectId)) return false;
    // m_committed is installed only after snapshot commit, or validated snapshot
    // restore. Never derive a proof from a candidate or an in-progress runtime.
    const bool committed = m_snapshotStore.enabled() && !isApplying() && !m_actualUnknown
        && m_committed && m_activeProjectId == projectId
        && m_committed->context.nodeId == welcome.nodeId
        && id.match(m_committed->context.publicationId).hasMatch()
        && m_actualRevision == m_committed->context.configRevision
        && m_host.runtime().state() == PowerComm::App::ProjectRuntimeState::Running;
    QJsonObject result = object;
    result["messageType"] = "ConfigState";
    result["state"] = committed ? "committed" : "unknown";
    result["publicationId"] = committed ? QJsonValue(m_committed->context.publicationId) : QJsonValue(QJsonValue::Null);
    result["actualRevision"] = committed ? QJsonValue(m_actualRevision) : QJsonValue(QJsonValue::Null);
    result["modelSha256"] = committed
        ? QJsonValue(QString::fromLatin1(QCryptographicHash::hash(m_committed->projectModelJson, QCryptographicHash::Sha256).toHex()))
        : QJsonValue(QJsonValue::Null);
    *response = QJsonDocument(result).toJson(QJsonDocument::Compact);
    return true;
}

} // namespace PowerCommForwarder::Scada
