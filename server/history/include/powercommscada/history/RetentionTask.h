#pragma once
#include "HistoryRetention.h"
#include <QJsonArray>
#include <QVector>
namespace powercommscada::history {
struct RetentionTarget {
    QString kind,projectId,pointId,nodeId,streamId; // history | soe | eventInputs | recoveryObservations
};
struct RetentionConsumerProof {
    QString consumerId;
    quint64 nextSequence=0,rowVersion=0;
    QByteArray checkpointBytes;
    QString checkpointSha256;
};
struct RetentionFixedInterval {
    QString ownerKind,ownerId,state;
    quint64 fromSequence=0,throughSequence=0;
};
struct RetentionDependencySnapshot {
    quint64 sourceRetainedFrom=1,sourceNextSequence=0;
    QVector<RetentionConsumerProof> consumers;
    QVector<RetentionFixedInterval> intervals;
    QJsonObject baselineEvidence;
    QString proofSha256;
    QStringList blockers;
    bool complete=false;
};
struct RetentionTaskBudget {
    static constexpr quint32 MaximumBaselineBytes=32*1024*1024;
    static constexpr quint32 ChunkRows=1000,ChunkBytes=8*1024*1024,MaximumChunks=4096;
    static constexpr quint64 MaximumRows=1000000,MaximumBytes=1024ULL*1024*1024;
    static constexpr int SqlMilliseconds=5000,MaximumTaskHours=24,MaximumRunningTasks=2;
    static constexpr int MinimumChunkIntervalMilliseconds=1000;
    static constexpr quint64 ProducerPendingRecords=4096,ProducerPendingBytes=64ULL*1024*1024;
    static constexpr quint64 ProducerReceiptRecords=4096,ProducerReceiptBytes=32ULL*1024*1024;
};
struct RetentionTaskRecord {
    QString recordType; // policy | rawHead | rawBaseline | task | chunk | producer | producerInput | fixedPin
    QString recordId;
    RetentionTarget target;
    quint64 rowVersion=0;
    QJsonObject payload;
};
bool validateRetentionTarget(const RetentionTarget &);
bool rawRetentionTarget(const RetentionTarget &);
QJsonObject retentionTargetJson(const RetentionTarget &);
bool readRetentionTarget(const QJsonObject &,RetentionTarget *);
QString retentionTargetKey(const RetentionTarget &);
bool validateRetentionTaskRecord(const RetentionTaskRecord &);
QByteArray encodeRetentionTaskRecord(const RetentionTaskRecord &);
bool decodeRetentionTaskRecord(QByteArrayView,RetentionTaskRecord *);
QJsonObject retentionDependencyJson(const RetentionDependencySnapshot &,bool includeCheckpoints=false);
struct RetentionCommandResult {
    QJsonObject response;
    bool replayed=false; // repository evidence; never inferred from browser input
};
class IRetentionTaskRepository {
public:
    virtual ~IRetentionTaskRepository()=default;
    virtual persistence::DbResult<QJsonObject> inspect(const RetentionTarget &)=0;
    virtual persistence::DbResult<QJsonObject> configure(const RetentionTarget &,quint64,bool,quint32,quint32,const HistoryRetentionAuthorizer &,QString operationId={})=0;
    virtual persistence::DbResult<QJsonObject> create(QString taskId,const RetentionTarget &,quint64,const HistoryRetentionAuthorizer &)=0;
    virtual persistence::DbResult<QJsonObject> task(QStringView projectId,QStringView taskId)=0;
    virtual persistence::DbResult<QJsonObject> prepareChunk(QStringView projectId,QStringView taskId,quint64,const HistoryRetentionAuthorizer &)=0;
    virtual persistence::DbResult<QJsonObject> commitChunk(QStringView projectId,QStringView taskId,QStringView chunkId,const HistoryRetentionAuthorizer &)=0;
    virtual persistence::DbResult<QJsonObject> transition(QStringView projectId,QStringView taskId,QStringView action,quint64,const HistoryRetentionAuthorizer &,QString operationId={})=0;
    virtual persistence::DbResult<RetentionCommandResult> transitionCommand(QStringView,QStringView,QStringView,quint64,const HistoryRetentionAuthorizer &,QString={}){
        return persistence::DbResult<RetentionCommandResult>::failure({persistence::DbErrorCode::Unavailable,{},"RETENTION_COMMAND_CLASSIFICATION_UNAVAILABLE",false});
    }
    virtual persistence::DbResult<QJsonObject> command(QStringView projectId,QStringView operationId)=0;
};
}
