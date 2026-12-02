#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/ScopeReadAccess.h"
#include "powercommscada/equipment/IEquipmentScopeRepository.h"
#include <QObject>
#include <QHash>
#include <QRecursiveMutex>
#include <QThreadPool>
#include <memory>
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"
#include <QTimer>
namespace powercommscada::transport { class IHttpTransport; }

namespace powercommscada::app {
class ISecretProvider;
/// Current SQL heads are authoritative. This cache is usable only while its
/// short outbound gate is open; it never interprets browser supplied paths.
class ScopeRuntime final : public QObject, public identity::IResourceScopeResolver,
                           public std::enable_shared_from_this<ScopeRuntime> {
    Q_OBJECT
public:
    ScopeRuntime(AppConfig::IdentitySettings, std::shared_ptr<const ISecretProvider>, QObject *parent=nullptr);
    ~ScopeRuntime() override;
    bool start(QString *error);
    void setAuthorizationLeaseProof(std::shared_ptr<const identity::AuthorizationLeaseProof>);
    void invalidateLease();
    void stop();
    void allowStartup();
    void closeProject(QStringView projectId);
    void reload(QString projectId = {}, bool bindingsReady = true, QString expectedRevision = {});
    void observeBoundary(QStringView projectId,QStringView revisionId);
    std::shared_ptr<void> authorizationMutation();
    quint64 generation() const;
    bool isOpen(QStringView projectId) const;
    QJsonObject installation(QStringView projectId) const;
    std::optional<identity::ResourceContext> resolve(QStringView,identity::ScopeType,QStringView) const override;
    std::optional<identity::ScopeGraphStamp> currentStamp(QStringView) const override;
    std::optional<identity::ScopeGraphStamp> currentEquipmentStamp(QStringView, quint64 &directoryRowVersion) const;
    bool stillCurrent(const identity::ScopeGraphStamp &) const override;
    ScopeReadAccess readAccess();
    transport::OutboundGuard guard(quint64 generation,QString projectId={},bool requireOpen=false) const;
    // Captures the current trusted scope graph, IAM version and lease under one
    // lock. Enqueue remains inside the same lock as the final version check.
    // Ingestion may build a committed revision while user reads stay closed.
    // This guard grants no user permission and survives only the same graph/IAM.
    transport::OutboundGuard guardCommittedRevision(QStringView projectId,QStringView revisionId) const;
    // Notify consumers of transient freshness changes without revoking committed
    // configuration authority. The readiness predicate remains the read gate.
    void notifyPartitionReadiness(QStringView projectId);
    void setPartitionReadiness(QString projectId,QString revisionId,std::function<bool()> current);
    transport::OutboundGuard guardRevision(QStringView projectId, QStringView revisionId) const;
    // Isolated-test building block only: validates the closed scope cache, not
    // the publication task, candidate revision, node identity or authorization.
    // Callbacks must only perform short nonblocking enqueues under this lock.
    transport::OutboundGuard guardPendingPublicationScopeForTests(
        const identity::ScopeGraphStamp &baseline, QStringView publicationId) const;
signals:
    void invalidated(const QString &projectId);
    void refreshed(const QString &projectId, bool ready);
    void leaseLost();
private:
    struct View { identity::ScopeGraph graph; std::shared_ptr<const identity::CompiledScopeGraph> index; QByteArray sha256; QString pendingPublicationId; bool open=false; QStringList activeEquipmentIds; };
    struct Loaded { bool ok=false; QHash<QString,View> views; };
    Loaded load() const;
    void endMutation();
    AppConfig::IdentitySettings m_settings;
    std::shared_ptr<const ISecretProvider> m_secrets;
    std::shared_ptr<const identity::AuthorizationLeaseProof> m_leaseProof;
    QTimer m_leaseTimer;
    mutable QRecursiveMutex m_mutex;
    QHash<QString,View> m_views;
    QSet<QString> m_publicationClosed;
    struct Readiness {QString revision;std::function<bool()> current;};
    QHash<QString,Readiness> m_partitionReadiness;
    QHash<QString,QString> m_bindingReady;
    QThreadPool m_pool;
    quint64 m_generation=1, m_loadGeneration=0;
    int m_mutations=0;
    bool m_stopping=true, m_startup=true;
    bool m_loading=false, m_reloadRequested=false;
    bool m_lastLoadOk=false;
    bool m_leaseFailed=false;
};
std::unique_ptr<transport::IHttpTransport> guardScopeTransport(
    std::unique_ptr<transport::IHttpTransport>, std::shared_ptr<ScopeRuntime>,identity::BoundedAuthenticationWorker &);
}
