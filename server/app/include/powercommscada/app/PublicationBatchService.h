#pragma once
#include "powercommscada/project/PublicationBatch.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include <QFuture>
#include <QHash>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <powercomm/forwardwire/RuntimeBundleBudget.h>

namespace powercommscada::app {
class PublicationDispatchService;
class ForwardIngress;
class ScopeRuntime;
using PublicationBatchRepositoryFactory=std::function<std::unique_ptr<project::IPublicationBatchRepository>()>;
PublicationBatchRepositoryFactory createMySqlPublicationBatchRepositoryFactory(AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> = {});
/// Socket work remains on the ingress thread; every bounded SQL job owns its connection.
class PublicationBatchService final:public QObject {
    Q_OBJECT
public:
    using BatchResult=persistence::DbResult<project::PublicationBatch>;
    PublicationBatchService(identity::BoundedAuthenticationWorker &,PublicationDispatchService &,ForwardIngress &,std::shared_ptr<ScopeRuntime>,PublicationBatchRepositoryFactory,QObject *parent=nullptr);
    ~PublicationBatchService() override;
    QFuture<persistence::DbResult<quint64>> initialize();
    QFuture<persistence::DbResult<QJsonObject>> sources(QString,QString,QString);
    QFuture<BatchResult> create(project::PublicationBatchCreate,QString);
    QFuture<BatchResult> read(QString,QString,QString);
    QFuture<BatchResult> operation(QString,QString,QString);
    QFuture<BatchResult> start(project::PublicationBatchCommand,QString,bool dispatch);
    QFuture<BatchResult> retryKnownOld(project::PublicationBatchCommand,QString);
    bool runtimeReady(const project::PublicationBatch &) const;
    QJsonObject dataSummary(const project::PublicationBatch &) const;
    void stop();
private:
    struct Drive {project::PublicationBatch batch;QString token;bool dispatch=false,busy=false,adopted=false;QString waitingNode;quint64 generation=0;};
    template<typename T,typename Work> QFuture<persistence::DbResult<T>> run(QString,Work);
    QFuture<BatchResult> command(project::PublicationBatchCommand,QString);
    void drive(QString);
    void persist(QString,QString,QString={},QJsonObject={});
    void query(QString,QString,bool ready);
    bool currentNode(const project::PublicationBatch &,const project::PublicationBatchNode &,bool requireProof) const;
    void blocked(QString,QString);
    void verifyWatched(const project::PublicationBatch &);
    identity::BoundedAuthenticationWorker &m_auth;
    PublicationDispatchService &m_dispatch;
    ForwardIngress &m_ingress;
    std::shared_ptr<ScopeRuntime> m_scope;
    PublicationBatchRepositoryFactory m_factory;
    QThreadPool m_pool;
    QTimer m_timer;
    QHash<QString,Drive> m_drives;
    QHash<QString,project::PublicationBatch> m_watched;
    QSet<QString> m_unready;
    std::atomic<int> m_pending{0};
    std::atomic<bool> m_stopping{false};
};
}
