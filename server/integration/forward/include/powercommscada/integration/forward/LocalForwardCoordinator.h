#pragma once

#include "powercommscada/integration/forward/LocalRuntimeClient.h"
#include "infrastructure/repositories/LocalForwardConfigStore.h"

namespace powercommscada::integration::forward_ {

// Called serially on one dedicated platform worker. Owns neither the store
// nor its thread. Unknown outcomes must be reconciled, never blindly retried.
class LocalForwardCoordinator final {
public:
    using Snapshot = PowerCommForwarder::LocalForwardConfigStore::Snapshot;
    enum class Status { Ok, Invalid, Conflict, StorageError, RuntimeError, Unknown };
    struct Result {
        Status status = Status::Unknown;
        Snapshot saved;
        QString runtimeState, code;
        bool configurationSaved = false;
        QString detail;
        quint64 soeRetained=0,soeDropped=0,pointDropped=0;
        QString soeEpoch;
        quint64 soeFirst=0,soeNext=0;
        quint64 soeRejected=0;
        qint64 actualGeneration=-1;
        QString actualSha256;
        QJsonObject soeContinuity;
    };
    struct PointReadResult { Result status; QJsonArray points; QString streamEpoch; quint64 nextSequence=0, droppedEvents=0; };
    LocalForwardCoordinator(PowerCommForwarder::LocalForwardConfigStore &store, QString socketPath);
    Result saveAndApply(const QJsonObject &configuration, qint64 expectedGeneration);
    Result publishDraft(const QString &draftId);
    Result rebuild(const QString &operationId, qint64 expectedGeneration);
    Result inspect();
    // For the exclusive configuration writer's in-memory snapshot. Callers
    // must update it after every configuration operation.
    Result inspectSnapshot(const Snapshot &saved);
    Result reconcile();
    LocalRuntimeClient::Result reloadControl(const Snapshot &saved,qint64 routeGeneration);
    PointReadResult readPoints(const Snapshot &saved, const QStringList &pointIds);
    PointReadResult readChanges(const Snapshot &saved,const QString &epoch,quint64 afterSequence);
    PointReadResult readSoe(const Snapshot &saved,const QString &epoch,quint64 afterSequence);
    PointReadResult readChannels(const Snapshot &saved,const QStringList &channelIds);
private:
    Result applyDraft(const Snapshot &, qint64, const QString &draftId, bool rebuild = false);
    LocalRuntimeClient::Result runtimeStatus();
    LocalRuntimeClient::Result stopUntilStopped(LocalRuntimeClient::Result current);
    Result activateSaved(const Snapshot &, const LocalRuntimeClient::Result &current);
    PowerCommForwarder::LocalForwardConfigStore &m_store;
    LocalRuntimeClient m_client;
};
}
