#pragma once
#include "IRecoveryObservationRepository.h"
#include "AlarmRecoveryCheckpointRecord.h"
#include "ObservationMonoCheckpoint.h"
#include <QJsonArray>
#include <functional>
namespace powercommscada::alarm {
struct ObservationRecoveryOperation;
// A durable SQL receipt already exists. Subsequent handoff failure must keep
// the original installation ID; callers may only query/retry that same ID.
inline persistence::DbError observationInstallationHandoffFailure(persistence::DbError error){error.code=persistence::DbErrorCode::CommitResultUnknown;error.retryable=true;return error;}
inline persistence::DbError observationCommittedReceiptFailure(persistence::DbError error){return error.code==persistence::DbErrorCode::PermissionDenied?error:observationInstallationHandoffFailure(std::move(error));}
struct ObservationRecoveryEvidence {
    RecoveryObservationBoundaryRecord mapping;
    AlarmRecoveryAnchorRecord anchor;
    QVector<AlarmRecoveryCheckpointRecord> checkpoints;
    std::optional<ObservationMonoBoundary> monoBoundary;
};
struct ObservationRecoveryReport {
    QString startBoundaryId,endBoundaryId,streamId;
    quint64 fromSequence=0,throughSequence=0;
    QByteArray inputSha256,ruleSha256;
    QVector<AlarmRuntimeRecord> states;
    QVector<AlarmTransitionRecord> transitions;
    QStringList blockers;
    bool rawInputComplete=false,rulesComplete=false;
    std::optional<ObservationMonoCheckpoint> monoCheckpoint;
};
// No live processor, repository, notifications or control outputs. Exact
// checkpoint seeding is confined to this isolated reducer, not a restore API.
class ObservationRecovery final {
public:
    static persistence::DbResult<ObservationRecoveryReport> prepare(const ObservationRecoveryEvidence &start,
        const ObservationRecoveryEvidence &end,const QJsonArray &raw,realtime::UtcInstant processedTime);
    static persistence::DbResult<QVector<AlarmRuntimeRecord>> installationStates(const ObservationRecoveryOperation &,
        const ObservationRecoveryEvidence &end,const QVector<AlarmRuntimeRecord> &current);
};
bool validateObservationRecoveryEvidence(const ObservationRecoveryEvidence &);
QByteArray encodeObservationRecoveryEvidence(const ObservationRecoveryEvidence &);
bool decodeObservationRecoveryEvidence(QByteArrayView,ObservationRecoveryEvidence *);
QByteArray encodeObservationRecoveryReport(const ObservationRecoveryReport &);
bool decodeObservationRecoveryReport(QByteArrayView,ObservationRecoveryReport *);
struct ObservationRecoveryOperation {
    QString operationId,projectId,nodeId;
    realtime::UtcInstant processedTime;
    QByteArray startEvidenceSha256,endEvidenceSha256;
    ObservationRecoveryReport report;
};
QByteArray encodeObservationRecoveryOperation(const ObservationRecoveryOperation &);
bool decodeObservationRecoveryOperation(QByteArrayView,ObservationRecoveryOperation *);
struct ObservationRecoveryInstallation {
    QString installationId,operationId,projectId,nodeId;
    QByteArray operationSha256;
    QVector<AlarmRuntimeRecord> states;
    QString streamId;
    quint64 consumerRetainedFrom=0,consumerNextSequence=0,consumerRowVersion=0;
    std::optional<ObservationMonoCheckpoint> monoCheckpoint;
    quint64 catchUpFromSequence=0;
    QByteArray catchUpInputSha256;
};
QByteArray encodeObservationRecoveryInstallation(const ObservationRecoveryInstallation &);
bool decodeObservationRecoveryInstallation(QByteArrayView,ObservationRecoveryInstallation *);
class IObservationRecoveryRepository {
public:
    virtual ~IObservationRecoveryRepository()=default;
    // Resolves both exact frozen boundaries and all intervening original input
    // in one database snapshot. Only the immutable isolation operation is written.
    virtual persistence::DbResult<ObservationRecoveryOperation> isolate(const QString &operationId,
        const QString &startBoundaryId,const QString &endBoundaryId,realtime::UtcInstant processedTime,
        const std::function<bool()> &stillAuthorized={},QString actorId=QStringLiteral("system"),identity::audit::AuditContext audit={})=0;
    // A fresh connection resolves an unknown COMMIT using this stable ID.
    virtual persistence::DbResult<std::optional<ObservationRecoveryOperation>> operation(QStringView)=0;
    virtual persistence::DbResult<ObservationRecoveryInstallation> install(const QString &operationId,
        const QString &installationId,const std::function<bool()> &stillAuthorized,QString actorId=QStringLiteral("system"),identity::audit::AuditContext audit={})=0;
    virtual persistence::DbResult<std::optional<ObservationRecoveryInstallation>> installation(QStringView)=0;
};
}
