#pragma once

#include "powercommscada/integration/forward/LocalForwardCoordinator.h"
#include "powercommscada/app/LocalForwardControlConfig.h"
#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include <QFuture>
#include <QObject>
#include <QMutex>
#include <QThread>
#include <atomic>
#include <functional>

namespace powercommscada::app {

// All SQLite, model construction, ZIP work and blocking socket calls stay on a
// single worker thread. Submissions are bounded and never block HTTP callbacks.
class LocalForwardWorker final {
public:
    using Coordinator = integration::forward_::LocalForwardCoordinator;
    struct Reply {
        Coordinator::Status status = Coordinator::Status::Unknown;
        Coordinator::Snapshot snapshot;
        QString runtimeState, code, detail;
        bool configurationSaved = false;
        QByteArray archive;
        QJsonArray points;
        QString streamEpoch;
        quint64 nextSequence=0, droppedEvents=0;
        quint64 soeRetained=0,soeDropped=0,pointDropped=0;
        QString soeEpoch;
        quint64 soeFirst=0,soeNext=0;
        quint64 soeRejected=0;
        QJsonObject soeContinuity;
        QJsonObject catalog;
        QJsonObject draft;
        QJsonObject pointFileCheck;
        QJsonObject reimportReport;
        QJsonArray drafts;
        int controlHttpStatus=503;
    };
    LocalForwardWorker(QString dataDirectory, QString runtimeSocket);
    ~LocalForwardWorker();
    bool start(QString *error);
    void stop();
    QFuture<Reply> read();
    using ControlCommitLease=std::function<std::shared_ptr<void>()>;
    QFuture<Reply> controlRoutes(LocalForwardControlConfig::Action,QJsonObject,QString,ControlCommitLease);
    QFuture<Reply> mcpGrant(std::optional<bool> enabled = std::nullopt, QString actor = {});
    QFuture<Reply> mcpSnapshot(QString baseDraftId);
    QFuture<Reply> mcpReceipt(QString jobId);
    QFuture<Reply> mcpSave(QString jobId, QJsonObject configuration, qint64 baseGeneration,
                          PowerCommForwarder::LocalForwardConfigStore::McpSave save);
    QFuture<Reply> mcpDraftStatus(QString draftId);
    QFuture<Reply> saveDraft(QString id, QJsonObject configuration, qint64 baseGeneration);
    QFuture<Reply> readDraft(QString id, bool includeConfiguration = false);
    QFuture<Reply> listDrafts();
    QFuture<Reply> discardDraft(QString id, qint64 baseGeneration, QByteArray sha256);
    QFuture<Reply> publishDraft(QString id);
    QFuture<Reply> rebuild(QString id, qint64 generation);
    QFuture<Reply> readDirectory(bool includeSourceFiles = false);
    QFuture<Reply> readSelection(QJsonObject query);
    QFuture<Reply> readCatalog(QJsonObject query);
    QFuture<Reply> inspect();
    QFuture<Reply> saveAndApply(QJsonObject configuration, qint64 expectedGeneration);
    QFuture<Reply> reconcile();
    QFuture<Reply> exportBackup();
    QFuture<Reply> previewBackup(QByteArray archive);
    QFuture<Reply> restore(QByteArray archive, qint64 expectedGeneration);
    QFuture<Reply> previewMmsModel(QJsonObject request);
    QFuture<Reply> parsePointTable(integration::forward_::LocalForwardPointImportRequest request);
    QFuture<Reply> readPoints(QStringList pointIds);
    QFuture<Reply> readChanges(QString streamEpoch,quint64 afterSequence);
    QFuture<Reply> readSoe(QString streamEpoch,quint64 afterSequence);
    QFuture<Reply> readChannels(QStringList channelIds);
private:
    class Worker;
    QFuture<Reply> submit(std::function<Reply(Worker &)> action);
    QString m_directory, m_socket;
    QThread m_thread;
    QMutex m_mutex;
    Worker *m_worker = nullptr;
    std::atomic_int m_pending{0};
};
}
