#pragma once
#include "CalculationRuntime.h"
#include "ForwardIngress.h"
#include "ScopeRuntime.h"
#include "powercommscada/identity/AuthorizationModels.h"
#include <QThreadPool>
#include <QTimer>
#include <QElapsedTimer>
namespace powercommscada::app {
struct DerivedOutputRoute {
    QString projectId,revisionId,nodeId,routeId,pointId,definitionSha256,publicationId,actorUserId;
    identity::AuthorizationSnapshot authorization;
};
class DerivedOutputCoordinator final : public QObject {
    Q_OBJECT
public:
    using Loader=WorkerPollLoader<persistence::DbResult<QVector<DerivedOutputRoute>>>;
    DerivedOutputCoordinator(CalculationRuntime &,ForwardIngress *,std::shared_ptr<ScopeRuntime>,Loader,QObject *parent=nullptr);
    ~DerivedOutputCoordinator() override;
    void start();void stop();
    void invalidate(QStringView project={});
    bool healthy()const{return m_running&&m_loaded&&m_rejected==0;}
    quint64 rejectedCount()const{return m_rejected;}
private:
    void reload();void tick();
    struct Stream {QPointer<integration::forward_::ForwardTlsSession> session;QString executionId,revisionId;quint64 sequence=0,authorizationRound=0;bool pending=false,blocked=false;QJsonObject last;};
    CalculationRuntime &m_runtime;ForwardIngress *m_ingress;std::shared_ptr<ScopeRuntime>m_scopes;Loader m_loader;
    QVector<DerivedOutputRoute>m_routes;QHash<QString,Stream>m_streams;
    QThreadPool m_pool;QTimer m_reload,m_tick;QElapsedTimer m_loadedAt;
    quint64 m_generation=0,m_scopeGeneration=0,m_rejected=0,m_authorizationRound=0;bool m_running=false,m_loading=false,m_loaded=false;
    bool m_workerStateUsed=false;
};
DerivedOutputCoordinator::Loader createMySqlDerivedOutputLoader(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>);
}
