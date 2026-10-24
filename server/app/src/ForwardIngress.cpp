#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/PointCheckpointService.h"

#include <QFile>
#include <QHostAddress>
#include <QLoggingCategory>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QThread>
#include <QSemaphore>
#include <QSet>

namespace powercommscada::app {
Q_LOGGING_CATEGORY(lcForwardIngress, "scada.forward.ingress")
namespace {

QByteArray credential(const QString &path)
{
    QFile file(path);
    constexpr qint64 maximum = 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() < 1
        || file.size() > maximum) return {};
    const QByteArray bytes = file.read(maximum + 1);
    return bytes.size() == file.size() ? bytes : QByteArray{};
}

} // namespace

ForwardIngress::ForwardIngress(QObject *parent) : QObject(parent)
{
    m_bindingPool.setMaxThreadCount(1);
    m_bindingPool.setExpiryTimeout(-1);
    connect(&m_server, &transport::QtTlsFrameServer::peerConnected,
            this, &ForwardIngress::onPeer);
}

bool ForwardIngress::setAlarmAnchorPersister(AlarmAnchorPersister persist)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0) return false;
    m_alarmAnchorPersister = std::move(persist);
    return true;
}

bool ForwardIngress::setSupportedOptionalCapabilities(QSet<QString> capabilities)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0
        || !(capabilities - integration::forward_::knownOptionalForwardCapabilities()).isEmpty())
        return false;
    m_supportedOptionalCapabilities = std::move(capabilities);
    return true;
}

std::optional<QHash<QString, integration::forward_::TrustedSnapshotBinding>>
ForwardIngress::loadPublishedBindings(QStringView projectId, QStringView nodeId,
                                      QStringView revisionId, QString *error)
{
    struct Result {
        QSemaphore done;
        std::optional<QHash<QString,
            integration::forward_::TrustedSnapshotBinding>> bindings;
        QString error;
    };
    if (!m_bindingsLoader) {
        if (error) *error = QStringLiteral("已生效工程缺少可信点位加载器");
        return std::nullopt;
    }
    auto result = std::make_shared<Result>();
    const auto loader = m_bindingsLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    const QString revision = revisionId.toString();
    m_bindingPool.start([result, loader, project, node, revision] {
        result->bindings = loader(project, node, revision, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("已发布点位读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->bindings);
}

std::optional<QHash<QString, history::HistoryRecordPolicy>>
ForwardIngress::loadPublishedHistoryPolicies(
    QStringView projectId, QStringView nodeId, QStringView revisionId,
    QString *error)
{
    if (!m_historyPoliciesLoader) return QHash<QString, history::HistoryRecordPolicy>{};
    struct Result {
        QSemaphore done;
        std::optional<QHash<QString, history::HistoryRecordPolicy>> policies;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const auto loader = m_historyPoliciesLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    const QString revision = revisionId.toString();
    m_bindingPool.start([result, loader, project, node, revision] {
        result->policies = loader(project, node, revision, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("已发布历史策略读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->policies);
}

std::optional<realtime::PointCheckpoint> ForwardIngress::loadStoredCheckpoint(
    QStringView projectId, QStringView nodeId, QString *error)
{
    if (!m_checkpointLoader) return std::nullopt;
    struct Result {
        QSemaphore done;
        std::optional<realtime::PointCheckpoint> checkpoint;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const auto loader = m_checkpointLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    m_bindingPool.start([result, loader, project, node] {
        result->checkpoint = loader(project, node, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("实时检查点读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->checkpoint);
}

bool ForwardIngress::start(const AppConfig::ForwardIngressSettings &settings,
                           const QHash<QString, QString> &activeRevisions,
                           QString *error, PublishedBindingsLoader bindingsLoader,
                           CheckpointLoader checkpointLoader,
                           PointCheckpointService *checkpointService,
                           HistoryPoliciesLoader historyPoliciesLoader)
{
    if (m_server.serverPort() != 0 || !settings.enabled
        || settings.registrations.isEmpty()) {
        if (error) *error = QStringLiteral("Forward 监听配置或生命周期无效");
        return false;
    }
    const QByteArray certificate = credential(settings.serverCertificatePath);
    const QByteArray keyBytes = credential(settings.serverPrivateKeyPath);
    const QByteArray ca = credential(settings.caCertificatePath);
    QSslKey key(keyBytes, QSsl::Rsa, QSsl::Pem);
    if (key.isNull()) key = QSslKey(keyBytes, QSsl::Ec, QSsl::Pem);
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_3OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setLocalCertificate(QSslCertificate(certificate, QSsl::Pem));
    tls.setPrivateKey(key);
    tls.setCaCertificates(QSslCertificate::fromData(ca, QSsl::Pem));
    QHostAddress address;
    if (!QSslSocket::supportsSsl() || !address.setAddress(settings.listenAddress)
        || tls.localCertificate().isNull() || key.isNull()
        || tls.caCertificates().isEmpty()) {
        if (error) *error = QStringLiteral("Forward TLS 凭据或监听地址无效");
        return false;
    }
    QHash<QByteArray, integration::forward_::TrustedForwardPeer> peers;
    QSet<QString> nodes;
    m_bindingsLoader = std::move(bindingsLoader);
    m_checkpointLoader = std::move(checkpointLoader);
    m_historyPoliciesLoader = std::move(historyPoliciesLoader);
    m_checkpointService = checkpointService;
    for (const auto &registration : settings.registrations) {
        if (registration.certificateSha256.size() != 64
            || registration.nodeId.isEmpty()
            || registration.machineIdentityId.isEmpty()
            || registration.projectIds.isEmpty()
            || peers.contains(registration.certificateSha256)
            || nodes.contains(registration.nodeId)) {
            if (error) *error = QStringLiteral("Forward 节点登记无效或重复");
            return false;
        }
        integration::forward_::TrustedForwardPeer peer;
        peer.supportedOptionalCapabilities = m_supportedOptionalCapabilities;
        if (m_alarmAnchorPersister)
            peer.supportedOptionalCapabilities.insert(QStringLiteral("alarmRecoveryAnchorV1"));
        else peer.supportedOptionalCapabilities.remove(QStringLiteral("alarmRecoveryAnchorV1"));
        peer.registration = {registration.nodeId, registration.machineIdentityId,
                             true, true,
                             QSet<QString>(registration.projectIds.begin(),
                                           registration.projectIds.end())};
        qsizetype publishedPoints = 0;
        for (const QString &projectId : peer.registration.projectIds) {
            const auto revision = activeRevisions.constFind(projectId);
            if (revision != activeRevisions.cend()) {
                peer.trustedConfigRevisions.insert(projectId, revision.value());
                const auto bindings = loadPublishedBindings(
                    projectId, registration.nodeId, revision.value(), error);
                if (!bindings) return false;
                const auto policies = loadPublishedHistoryPolicies(
                    projectId, registration.nodeId, revision.value(), error);
                if (!policies) return false;
                for (auto policy = policies->cbegin(); policy != policies->cend(); ++policy)
                    if (!bindings->contains(policy.key())
                        || !history::validateHistoryRecordPolicy(policy.value())) {
                        if (error) *error = QStringLiteral("历史策略引用了非可信节点点位");
                        return false;
                    }
                publishedPoints += bindings->size();
                if (publishedPoints > MaximumPublishedPointsPerNode) {
                    if (error) *error = QStringLiteral("节点已发布点位超过接收容量");
                    return false;
                }
                peer.publishedPointBindings.insert(projectId, *bindings);
                peer.publishedHistoryPolicies.insert(projectId, *policies);
                auto partition = std::make_shared<realtime::PointPartitionStore>();
                QString checkpointError;
                const auto checkpoint = loadStoredCheckpoint(
                    projectId, registration.nodeId, &checkpointError);
                if (!checkpointError.isEmpty()) {
                    if (error) *error = checkpointError;
                    return false;
                }
                if (checkpoint && checkpoint->configRevision == revision.value()) {
                    realtime::PointPartitionSnapshot restored;
                    if (!realtime::validatePointCheckpoint(*checkpoint, &restored,
                                                           &checkpointError)) {
                        if (error) *error = checkpointError;
                        return false;
                    }
                    QSet<QString> trustedBindingIds;
                    for (auto it = bindings->cbegin(); it != bindings->cend(); ++it)
                        trustedBindingIds.insert(it->bindingId);
                    bool trusted = restored.identity.projectId == projectId
                        && restored.identity.nodeId == registration.nodeId
                        && restored.identity.configRevision == revision.value();
                    for (auto it = restored.points.cbegin();
                         trusted && it != restored.points.cend(); ++it) {
                        const auto binding = bindings->constFind(it.key());
                        trusted = binding != bindings->cend()
                            && binding->bindingId == it->bindingId
                            && binding->channelId == it->channelId;
                    }
                    for (auto it = restored.sourceGenerations.cbegin();
                         trusted && it != restored.sourceGenerations.cend(); ++it)
                        trusted = trustedBindingIds.contains(it.key());
                    if (!trusted || !partition->restoreStale(std::move(restored),
                                                              &checkpointError)) {
                        if (error) *error = checkpointError.isEmpty()
                            ? QStringLiteral("实时检查点与当前已发布点位绑定不一致")
                            : checkpointError;
                        return false;
                    }
                }
                peer.pointPartitions.insert(projectId, std::move(partition));
            }
        }
        peers.insert(registration.certificateSha256, peer);
        nodes.insert(registration.nodeId);
    }
    if (!m_server.listen(address, settings.port, tls)) {
        if (error) *error = QStringLiteral("Forward TLS 监听失败");
        return false;
    }
    m_trustedPeers = std::move(peers);
    return true;
}

void ForwardIngress::stop()
{
    ++m_bindingGeneration;
    m_server.close();
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session) session->revoke();
    m_activeNodes.clear();
    m_trustedPeers.clear();
    m_bindingsLoader = {};
    m_checkpointLoader = {};
    m_historyPoliciesLoader = {};
    m_checkpointService = nullptr;
    m_bindingPool.waitForDone();
    m_pendingBindingLoads = 0;
    m_pendingEvents = 0;
    m_pendingAnchors = 0;
}

QPointer<integration::forward_::ForwardTlsSession>
ForwardIngress::activeSession(QStringView nodeId) const
{
    if (QThread::currentThread() != thread()) return {};
    const auto session = m_activeNodes.value(nodeId.toString());
    return session && session->welcome() ? session
                                         : QPointer<integration::forward_::ForwardTlsSession>{};
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
ForwardIngress::pointSnapshot(QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return nullptr;
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId != nodeId) continue;
        const auto partition = it->pointPartitions.value(projectId.toString());
        return partition ? partition->readSnapshot() : nullptr;
    }
    return nullptr;
}

bool ForwardIngress::adoptCommittedSingleNode(
    const project::PublicationTask &task)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() == 0
        || task.status != project::PublicationTaskStatus::Completed
        || !project::validatePublicationTask(task)) return false;
    bool registeredNode = false;
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId == task.nodeId
            && it->registration.projectIds.contains(task.projectId)) {
            registeredNode = true;
            break;
        }
    }
    if (!registeredNode) return false;
    bool queued = true;
    for (auto it = m_trustedPeers.begin(); it != m_trustedPeers.end(); ++it)
        if (it->registration.projectIds.contains(task.projectId)) {
            it->trustedConfigRevisions.insert(task.projectId, task.revisionId);
            it->publishedPointBindings.remove(task.projectId);
            it->publishedHistoryPolicies.remove(task.projectId);
            if (const auto partition = it->pointPartitions.value(task.projectId))
                partition->markStale();
            else
                it->pointPartitions.insert(task.projectId,
                    std::make_shared<realtime::PointPartitionStore>());
            emit pointStateChanged(it->registration.nodeId, task.projectId);
            emit pointPartitionChanged(it->registration.nodeId, task.projectId);
            if (!m_bindingsLoader
                || m_pendingBindingLoads >= MaximumPendingBindingLoads) {
                queued = false;
                continue;
            }
            ++m_pendingBindingLoads;
            const quint64 generation = m_bindingGeneration;
            const QByteArray fingerprint = it.key();
            const QString projectId = task.projectId;
            const QString nodeId = it->registration.nodeId;
            const QString revisionId = task.revisionId;
            const QString publicationNode=task.nodeId;
            const auto loader = m_bindingsLoader;
            const auto policiesLoader = m_historyPoliciesLoader;
            m_bindingPool.start([this, generation, fingerprint, projectId,
                                 nodeId, revisionId, publicationNode, loader, policiesLoader] {
                QString error;
                const auto bindings = loader(projectId, nodeId, revisionId, &error);
                const auto policies = bindings && policiesLoader
                    ? policiesLoader(projectId, nodeId, revisionId, &error)
                    : std::optional<QHash<QString, history::HistoryRecordPolicy>>{
                        QHash<QString, history::HistoryRecordPolicy>{}};
                QMetaObject::invokeMethod(this,
                    [this, generation, fingerprint, projectId, nodeId,
                     revisionId, publicationNode, bindings, policies] {
                    if (generation != m_bindingGeneration) return;
                    --m_pendingBindingLoads;
                    auto peer = m_trustedPeers.find(fingerprint);
                    if (peer == m_trustedPeers.end()
                        || peer->trustedConfigRevisions.value(projectId)
                               != revisionId) return;
                    qsizetype total = bindings ? bindings->size()
                        : MaximumPublishedPointsPerNode + 1;
                    for (auto current = peer->publishedPointBindings.cbegin();
                         current != peer->publishedPointBindings.cend(); ++current)
                        if (current.key() != projectId)
                            total += current.value().size();
                    bool trustedPolicies = bindings && policies;
                    if (trustedPolicies)
                        for (auto it = policies->cbegin(); it != policies->cend(); ++it)
                            if (!bindings->contains(it.key())
                                || !history::validateHistoryRecordPolicy(it.value())) {
                                trustedPolicies = false;
                                break;
                            }
                    if (trustedPolicies && total <= MaximumPublishedPointsPerNode) {
                        peer->publishedPointBindings.insert(projectId, *bindings);
                        peer->publishedHistoryPolicies.insert(projectId, *policies);
                    } else
                        qCWarning(lcForwardIngress).noquote()
                            << QStringLiteral("已发布点位归属刷新失败或容量超限：工程 %1，节点 %2")
                                   .arg(projectId, nodeId);
                    if(nodeId==publicationNode)emit committedBindingsInstalled(projectId,revisionId,trustedPolicies&&total<=MaximumPublishedPointsPerNode);
                    if (auto session = m_activeNodes.value(nodeId))
                        session->revoke();
                    }, Qt::QueuedConnection);
            });
        }
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session && session->welcome()
            && session->welcome()->expectedConfigRevisions.contains(task.projectId))
            session->revoke();
    return queued;
}

void ForwardIngress::onPeer(transport::QtTlsFrameConnection *connection)
{
    if (m_nextEpoch == 0) {
        connection->close();
        return;
    }
    auto *session = new integration::forward_::ForwardTlsSession(
        connection,
        [this](QByteArrayView fingerprint)
            -> std::optional<integration::forward_::TrustedForwardPeer> {
            const auto it = m_trustedPeers.constFind(fingerprint.toByteArray());
            return it == m_trustedPeers.cend() ? std::nullopt
                                               : std::optional{it.value()};
        }, m_nextEpoch++, this);
    connect(session, &integration::forward_::ForwardTlsSession::admitted,
            this, [this, session] {
        const auto *welcome = session->welcome();
        if (!welcome) return;
        const QString nodeId = welcome->nodeId;
        if (auto previous = m_activeNodes.value(nodeId)) previous->revoke();
        m_activeNodes.insert(nodeId, session);
        connect(session, &integration::forward_::ForwardTlsSession::pointSnapshotInstalled,
            this, [this, session, nodeId](const QString &projectId) {
                if (m_activeNodes.value(nodeId) == session) {
                    emit alarmBoundaryAccepted(session->pointSnapshot(projectId));
                    emit pointPartitionChanged(nodeId, projectId);
                }
            });
        connect(session, &integration::forward_::ForwardTlsSession::eventBatchReceived,
            this, [this, session, nodeId](const QByteArray &payload) {
                if (m_activeNodes.value(nodeId) != session || !m_eventPersister
                    || m_pendingEvents >= 16) { session->revoke(); return; }
                ++m_pendingEvents;
                const auto persist = m_eventPersister;
                const auto generation = m_bindingGeneration;
                const QPointer<integration::forward_::ForwardTlsSession> target(session);
                m_bindingPool.start([this, persist, payload, generation, target, nodeId] {
                    const auto receipt = persist(payload);
                    QMetaObject::invokeMethod(this, [this, receipt, generation, target, nodeId] {
                        if (generation != m_bindingGeneration) return;
                        --m_pendingEvents;
                        if (!target || m_activeNodes.value(nodeId) != target) return;
                        if (!receipt || !target->completeEventInput(receipt->checkpointId, receipt->nextSequence))
                            target->revoke();
                    }, Qt::QueuedConnection);
                });
            });
        connect(session, &integration::forward_::ForwardTlsSession::alarmAnchorReceived,
            this, [this, session, nodeId](const integration::forward_::AlarmRecoveryAnchor &anchor,
                std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot) {
                if (m_activeNodes.value(nodeId) != session || !m_alarmAnchorPersister || !snapshot
                    || m_pendingAnchors >= 16) { ++m_rejectedAnchors; session->revoke(); return; }
                ++m_pendingAnchors;
                const auto persist = m_alarmAnchorPersister;
                const auto generation = m_bindingGeneration;
                const QPointer<integration::forward_::ForwardTlsSession> target(session);
                m_bindingPool.start([this,persist,anchor,snapshot,generation,target,nodeId] {
                    bool committed = false;
                    try { committed = persist(anchor,*snapshot); } catch (...) { committed = false; }
                    QMetaObject::invokeMethod(this,[this,committed,anchor,generation,target,nodeId] {
                        if (generation != m_bindingGeneration) return;
                        --m_pendingAnchors;
                        if (!target || m_activeNodes.value(nodeId) != target) return;
                        if (!committed || !target->completeAlarmAnchor(anchor.identity.projectId,anchor.anchorId)) {
                            ++m_failedAnchors; target->revoke();
                        }
                    },Qt::QueuedConnection);
                });
            });
        connect(session,
                &integration::forward_::ForwardTlsSession::pointStateChanged,
                this, [this, session, nodeId](const QString &projectId) {
            if (m_activeNodes.value(nodeId) == session) {
                const auto snapshot = session->pointSnapshot(projectId);
                if (snapshot && snapshot->availability
                        == realtime::PartitionAvailability::Current
                    && m_checkpointService
                    && !m_checkpointService->submit(snapshot)) {
                    qCWarning(lcForwardIngress).noquote()
                        << QStringLiteral("实时检查点待写队列已满：节点 %1，工程 %2")
                               .arg(nodeId, projectId);
                    session->revoke();
                    return;
                }
                emit pointStateChanged(nodeId, projectId);
            }
        });
        connect(session,
                &integration::forward_::ForwardTlsSession::pointBatchApplied,
                this, [this, session, nodeId](
                    const realtime::PointPartitionBatch &batch) {
            if (m_activeNodes.value(nodeId) != session) return;
            emit pointValuesChanged(batch);
            emit alarmBatchAccepted(batch);
            for (auto peer = m_trustedPeers.cbegin(); peer != m_trustedPeers.cend(); ++peer) {
                if (peer->registration.nodeId != nodeId) continue;
                const auto policies = peer->publishedHistoryPolicies.value(
                    batch.identity.projectId);
                if (!policies.isEmpty()) emit pointBatchAccepted(batch, policies);
                return;
            }
        });
    });
    connect(session, &integration::forward_::ForwardTlsSession::closed,
            this, [this, session] {
        for (auto it = m_activeNodes.begin(); it != m_activeNodes.end();) {
            if (it.value() != session) { ++it; continue; }
            const QString nodeId = it.key();
            it = m_activeNodes.erase(it);
            for (auto peer = m_trustedPeers.cbegin();
                 peer != m_trustedPeers.cend(); ++peer) {
                if (peer->registration.nodeId != nodeId) continue;
                for (auto partition = peer->pointPartitions.cbegin();
                     partition != peer->pointPartitions.cend(); ++partition)
                    if (partition.value() && partition.value()->readSnapshot()) {
                        emit pointStateChanged(nodeId, partition.key());
                        emit pointPartitionChanged(nodeId, partition.key());
                    }
            }
        }
    });
}

} // namespace powercommscada::app
