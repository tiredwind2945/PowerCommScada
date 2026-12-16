#pragma once
#include "infrastructure/repositories/protocolcontrolrepository.h"
#include <powercomm/app/runtime/projectruntime.h>
#include <QFuture>
#include <QFutureWatcher>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <atomic>
namespace PowerCommForwarder::Scada {
struct ProtocolExecutionRequest {
    Infrastructure::ProtocolControlIntent intent;
    QString nodeId, configRevision, bindingId, sourceGeneration, channelId;
    quint64 sessionEpoch=0, channelGeneration=0;
    quint32 ioa=0;
    bool close=false;
    int schemaVersion=1;
    quint8 typeId=45;
    QByteArray encodedValue;
    bool directExecute=false;
    bool managedDirect=false; // Only the eligible, authenticated managed adapter sets this.
};
struct ProtocolExecutionGrant {
    QByteArray digest;
    PowerComm::App::Iec104ControlPhase phase=PowerComm::App::Iec104ControlPhase::Select;
    quint64 sessionEpoch=0;
    QDateTime until;
};
class ProtocolControlExecutor final:public QObject {
    Q_OBJECT
public:
    using Phase=PowerComm::App::Iec104ControlPhase;
    using Authorizer=std::function<QFuture<ProtocolExecutionGrant>(const ProtocolExecutionRequest &,Phase,const QByteArray &)>;
    using FinalGuard=std::function<bool(const ProtocolExecutionRequest &,const ProtocolExecutionGrant &)>;
    ProtocolControlExecutor(PowerComm::App::ProjectRuntime *runtime,QString journal,
        Authorizer authorize,FinalGuard finalGuard,bool enabled=false,QObject *parent=nullptr);
    ~ProtocolControlExecutor() override;
    bool start();
    bool setJournalContext(QString projectId,QString revisionId);
    void stop();
    bool submit(ProtocolExecutionRequest request,std::function<bool()> transportFence={});
    QFuture<Infrastructure::ProtocolJournalResult> queryJournal(QString project,QString command);
    QFuture<Infrastructure::ProtocolJournalResult> releaseJournal(QJsonObject request,QDateTime grantUntil,
        std::shared_ptr<std::atomic_bool> current);
    bool healthy() const {return m_healthy;}
    bool busy() const {return m_active;}
    quint64 rejectedCount() const {return m_rejected;}
signals:
    void ready(bool healthy);
    void finished(QString commandId,QString state,QString reason,bool persisted);
private:
    using Result=Infrastructure::ProtocolJournalResult;
    struct Worker;
    void storage(std::function<Result(Infrastructure::ProtocolControlRepository &)> work,std::function<void(Result)> done);
    void requestAuthorization(Phase phase);
    void send(Phase phase,ProtocolExecutionGrant grant);
    void outcome(const PowerComm::App::RequestOutcome &outcome);
    void fail(QString reason);
    void complete(QString state,QString reason,bool persisted);
    bool current() const;
    void check();
    QPointer<PowerComm::App::ProjectRuntime> m_runtime;
    QString m_journal;
    QString m_journalProject,m_journalRevision;
    Authorizer m_authorize;
    FinalGuard m_guard;
    std::function<bool()> m_transportFence;
    bool m_enabled=false,m_started=false,m_healthy=false,m_active=false,m_storageBusy=false,m_finishing=false;
    quint64 m_serial=0,m_rejected=0;
    QThread m_thread;
    Worker *m_worker=nullptr;
    QTimer m_timer;
    QPointer<QFutureWatcher<ProtocolExecutionGrant>> m_watcher;
    QDateTime m_authorizationDeadline;
    ProtocolExecutionRequest m_request;
    QByteArray m_digest;
    std::optional<Infrastructure::ProtocolControlRecord> m_record;
    PowerComm::App::RequestId m_requestId;
    Phase m_phase=Phase::Select;
    QString m_abort;
};
}
