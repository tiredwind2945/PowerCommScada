#pragma once
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/history/HistorySample.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "EventPersistencePrivate.h"
#include "HistoryRetentionPrivate.h"
#include "ProjectHistoryRetentionPrivate.h"
#include "powercommscada/history/RetentionTask.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <tuple>
namespace powercommscada::persistence::mysql::history_retention_storage {
using namespace history_retention;
using Key=history::HistoryRetentionKey;
using Record=history::HistoryRetentionRecord;
inline QJsonObject at(realtime::UtcInstant v){return {{"seconds",QString::number(v.seconds)},{"nanos",int(v.nanos)}};}
inline realtime::UtcInstant time(const QJsonValue &v){auto o=v.toObject();return {o["seconds"].toString().toLongLong(),quint32(o["nanos"].toInt())};}
inline bool before(realtime::UtcInstant a,realtime::UtcInstant b){return a.seconds<b.seconds||(a.seconds==b.seconds&&a.nanos<b.nanos);}
inline void bindKey(QSqlQuery &q,const Key &key){q.addBindValue(key.projectId);q.addBindValue(key.pointId);q.addBindValue(key.kind);}
inline QJsonObject recordJson(const Record &record){return QJsonDocument::fromJson(history::encodeHistoryRetentionRecord(record)).object();}
inline DbResult<history::HistoryRetentionHead> head(QSqlDatabase &db,const Key &key,std::optional<quint32> publishedDays = {}) {
    using R=DbResult<history::HistoryRetentionHead>;history::HistoryRetentionHead result;result.key=key;
    QSqlQuery q(db);q.prepare(QStringLiteral("SELECT row_version,record_bytes FROM history_retention_heads WHERE project_id=? AND point_id=? AND kind=? FOR UPDATE"));bindKey(q,key);
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_READ_FAILED"));
    if(q.next()) {
        Record r;if(!history::decodeHistoryRetentionRecord(q.value(1).toByteArray(),&r)||r.tableKind!=u"head"||r.projectId!=key.projectId||r.pointId!=key.pointId||r.kind!=key.kind
            ||r.payload["rowVersion"].toString().toULongLong()!=q.value(0).toULongLong())return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_HEAD_INVALID"));
        result.enabled=r.payload["enabled"].toBool();result.retentionDays=quint32(r.payload["retentionDays"].toInt());result.rowVersion=q.value(0).toULongLong();
        if(r.payload["retainedFrom"].isObject())result.retainedFrom=time(r.payload["retainedFrom"]);
    }
    if(publishedDays) result.retentionDays=*publishedDays;
    else if(key.kind==u"history") {
        const auto days=projectRetentionDays(db,key.projectId);if(!days)return R::failure(days.error());
        if(days.value())result.retentionDays=*days.value();
    }
    return R::success(result);
}
inline DbResult<void> writeHead(QSqlDatabase &db,const history::HistoryRetentionHead &head) {
    const auto &key=head.key;Record record{"head",key.projectId,key.pointId,key.kind,{},history::historyRetentionHeadJson(head)};
    const auto bytes=history::encodeHistoryRetentionRecord(record);if(bytes.isEmpty())return DbResult<void>::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_HEAD_INVALID"));
    QSqlQuery q(db);q.prepare(QStringLiteral("INSERT INTO history_retention_heads(project_id,point_id,kind,row_version,record_bytes) VALUES (?,?,?,?,?) ON DUPLICATE KEY UPDATE row_version=VALUES(row_version),record_bytes=VALUES(record_bytes)"));
    bindKey(q,key);q.addBindValue(QString::number(head.rowVersion));q.addBindValue(bytes);
    return q.exec()?DbResult<void>::success():DbResult<void>::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_WRITE_FAILED"));
}
inline DbResult<QStringList> blockers(QSqlDatabase &db,const Key &key,bool legacyProducer=true) {
    using R=DbResult<QStringList>;QStringList result;
    auto capture=backupCaptureActive(db);if(!capture)return R::failure(capture.error());if(capture.value())result.append("persistentPin");
    QSqlQuery pins(db);pins.prepare(QStringLiteral("SELECT pin_id FROM history_retention_pins WHERE (project_id='instance-retention-guard' OR project_id=?) AND pin_state='active' LIMIT 1 FOR UPDATE"));pins.addBindValue(key.projectId);
    if(!pins.exec())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PIN_CHECK_FAILED"));
    if(pins.next())result.append("persistentPin");
    if(legacyProducer&&key.kind==u"history"){
        QSqlQuery producer(db);if(!producer.exec("SELECT row_version,record_bytes FROM history_retention_producers WHERE producer_id='calculated-history' FOR UPDATE"))return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PRODUCER_UNAVAILABLE"));
        if(!producer.next())result.append("calculatedProducerUnknown");else{history::RetentionTaskRecord record;if(!history::decodeRetentionTaskRecord(producer.value(1).toByteArray(),&record)||record.recordType!=u"producer"||record.recordId!=u"calculated-history"||record.rowVersion!=producer.value(0).toULongLong())return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_PRODUCER_INVALID"));if(record.payload["state"]!=QJsonValue("sealed")||record.payload["unclean"].toBool()||record.payload["pendingCount"]!=QJsonValue("0"))result.append("calculatedProducerUnsealed");}
    }
    // Both registered event consumers must have committed through the real
    // immutable source high water before any derived history is discarded.
    QSqlQuery consumers(db);consumers.prepare(QStringLiteral("SELECT s.stream_id FROM event_input_streams s LEFT JOIN event_consumer_checkpoints h ON h.project_id=s.project_id AND h.node_id=s.node_id AND h.stream_id=s.stream_id AND h.consumer_id='history-events-v1' LEFT JOIN event_consumer_checkpoints a ON a.project_id=s.project_id AND a.node_id=s.node_id AND a.stream_id=s.stream_id AND a.consumer_id='alarm-events-v1' WHERE s.project_id=? AND (COALESCE(h.next_sequence,1)<>s.next_sequence OR COALESCE(a.next_sequence,1)<>s.next_sequence) LIMIT 1 FOR UPDATE"));consumers.addBindValue(key.projectId);
    if(!consumers.exec())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_CONSUMER_CHECK_FAILED"));
    if(consumers.next())result.append("unfinishedEventConsumer");
    QSqlQuery tasks(db);
    if(!tasks.exec(QStringLiteral("SELECT job_id FROM package_jobs WHERE job_state NOT IN ('rejected','cancelled','interrupted') LIMIT 1 FOR UPDATE")))
        return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_TASK_CHECK_FAILED"));
    if(tasks.next())result.append("unfinishedPackageOrRecovery");
    return R::success(result);
}
struct Row { QByteArray bytes; realtime::UtcInstant received; std::optional<history::HistorySample> sample; };
inline DbResult<QVector<Row>> candidates(QSqlDatabase &db,const Key &key,realtime::UtcInstant cutoff,
    std::optional<qsizetype> prefixByteBudget = {}, qsizetype rowBudget = 1000) {
    using R=DbResult<QVector<Row>>;QSqlQuery q(db);
    q.setForwardOnly(prefixByteBudget.has_value());
    const bool events=key.kind==u"soe";
    q.prepare(events?QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ node_id,stream_id,sequence,event_id,received_seconds,received_nanos,sample_bytes FROM history_event_samples WHERE project_id=? AND point_id=? AND (received_seconds<? OR (received_seconds=? AND received_nanos<?)) ORDER BY received_seconds,received_nanos,node_id,stream_id,sequence LIMIT ? FOR UPDATE")
        :QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ node_id,instance_id,stream_id,session_epoch,sequence,received_seconds,received_nanos,sample_bytes FROM history_samples WHERE project_id=? AND point_id=? AND (received_seconds<? OR (received_seconds=? AND received_nanos<?)) ORDER BY received_seconds,received_nanos,node_id,instance_id,stream_id,session_epoch,sequence LIMIT ? FOR UPDATE"));
    q.addBindValue(key.projectId);q.addBindValue(key.pointId);q.addBindValue(cutoff.seconds);q.addBindValue(cutoff.seconds);q.addBindValue(cutoff.nanos);q.addBindValue(rowBudget+1);
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_SCAN_FAILED"));
    QVector<Row> rows;qsizetype total=0;
    while(q.next()) {
        Row row;row.bytes=q.value(events?6:7).toByteArray();row.received={q.value(events?4:5).toLongLong(),q.value(events?5:6).toUInt()};
        if(events) {
            history::EventHistorySample sample;integration::forward_::ForwardEvent event;
            if(!integration::forward_::EventHistorySampleCodec::decode(row.bytes,&sample)||!integration::forward_::EventBatchCodec::decodeEvent(sample.event,&event)
                ||sample.stream.projectId!=key.projectId||event.pointId!=std::optional<QString>(key.pointId)||sample.stream.nodeId!=q.value(0).toString()
                ||sample.stream.streamId!=q.value(1).toString()||event.sequence!=q.value(2).toULongLong()||event.eventId!=q.value(3).toString()
                ||event.receivedTime.seconds!=row.received.seconds||event.receivedTime.nanos!=row.received.nanos)
                return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_SAMPLE_INVALID"));
        } else {
            history::HistorySample sample;
            if(!history::HistorySampleCodec::decode(row.bytes,&sample)||sample.calculated||sample.identity.projectId!=key.projectId||sample.point.pointId!=key.pointId
                ||sample.identity.nodeId!=q.value(0).toString()||sample.identity.instanceId!=q.value(1).toString()||sample.identity.streamId!=q.value(2).toString()
                ||sample.sessionEpoch!=q.value(3).toULongLong()||sample.sequence!=q.value(4).toULongLong()
                ||sample.point.receivedTime.seconds!=row.received.seconds||sample.point.receivedTime.nanos!=row.received.nanos)
                return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_SAMPLE_INVALID"));
            row.sample=sample;
        }
        total+=row.bytes.size();
        if(!prefixByteBudget && total>8*1024*1024)return R::failure(error(DbErrorCode::CapacityExceeded,"HISTORY_RETENTION_SCAN_BUDGET"));
        rows.append(std::move(row));
        if(prefixByteBudget && total>*prefixByteBudget)break;
    }
    if(q.lastError().isValid())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_SCAN_FAILED"));
    q.finish();
    if(!events) {
        if(prefixByteBudget)total=0;
        QSqlQuery calculated(db);
        calculated.setForwardOnly(prefixByteBudget.has_value());
        calculated.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ execution_id,sequence,config_revision,definition_sha256,calculated_seconds,calculated_nanos,sample_bytes FROM calculated_history_samples WHERE project_id=? AND point_id=? AND (calculated_seconds<? OR (calculated_seconds=? AND calculated_nanos<?)) ORDER BY calculated_seconds,calculated_nanos,execution_id,sequence LIMIT ? FOR UPDATE"));
        calculated.addBindValue(key.projectId);calculated.addBindValue(key.pointId);calculated.addBindValue(cutoff.seconds);calculated.addBindValue(cutoff.seconds);calculated.addBindValue(cutoff.nanos);calculated.addBindValue(rowBudget+1);
        if(!calculated.exec())return R::failure(error(DbErrorCode::Unavailable,"CALCULATED_HISTORY_RETENTION_SCAN_FAILED"));
        while(calculated.next()) {Row row;history::HistorySample sample;row.bytes=calculated.value(6).toByteArray();row.received={calculated.value(4).toLongLong(),calculated.value(5).toUInt()};
            if(!history::HistorySampleCodec::decode(row.bytes,&sample)||!sample.calculated||sample.identity.projectId!=key.projectId||sample.point.pointId!=key.pointId
                ||(*sample.calculated)["executionId"]!=calculated.value(0).toString()||sample.sequence!=calculated.value(1).toULongLong()||sample.identity.configRevision!=calculated.value(2).toString()||(*sample.calculated)["definitionSha256"]!=calculated.value(3).toString()
                ||sample.point.receivedTime.seconds!=row.received.seconds||sample.point.receivedTime.nanos!=row.received.nanos)return R::failure(error(DbErrorCode::InvalidData,"CALCULATED_HISTORY_RETENTION_SAMPLE_INVALID"));
            row.sample=sample;total+=row.bytes.size();
            if(!prefixByteBudget && total>8*1024*1024)return R::failure(error(DbErrorCode::CapacityExceeded,"HISTORY_RETENTION_SCAN_BUDGET"));
            rows.append(std::move(row));
            if(prefixByteBudget && total>*prefixByteBudget)break;
        }
        if(calculated.lastError().isValid())return R::failure(error(DbErrorCode::Unavailable,"CALCULATED_HISTORY_RETENTION_SCAN_FAILED"));
        std::sort(rows.begin(),rows.end(),[](const Row &a,const Row &b){
            const auto &x=*a.sample,&y=*b.sample;const auto l=std::tuple(a.received.seconds,a.received.nanos,bool(x.calculated)),r=std::tuple(b.received.seconds,b.received.nanos,bool(y.calculated));if(l!=r)return l<r;
            if(x.calculated)return std::tuple((*x.calculated)["executionId"].toString(),x.sequence)<std::tuple((*y.calculated)["executionId"].toString(),y.sequence);
            return std::tie(x.identity.nodeId,x.identity.instanceId,x.identity.streamId,x.sessionEpoch,x.sequence)<std::tie(y.identity.nodeId,y.identity.instanceId,y.identity.streamId,y.sessionEpoch,y.sequence);
        });if(rows.size()>rowBudget+1)rows.resize(rowBudget+1);
    }
    return R::success(rows);
}
inline QString digest(const QVector<Row> &rows) { QCryptographicHash hash(QCryptographicHash::Sha256);for(const auto &row:rows){hash.addData(QByteArray::number(row.bytes.size()));hash.addData(":");hash.addData(row.bytes);}return QString::fromLatin1(hash.result().toHex()); }
inline DbResult<void> audit(QSqlDatabase &db,const Key &key,const history::HistoryRetentionAuthorization &auth,QString action,QString operationId,quint64 count) {
    identity::audit::AuditEvent event;event.projectId=key.projectId;event.actorId=auth.actorId;event.action=action;
    event.subjectType="point";event.subjectId=key.pointId;event.moduleId="history";event.outcome="success";event.occurredAtUtc=QDateTime::currentDateTimeUtc();
    event.context.sessionId=auth.sessionId;event.context.authzVersion=auth.authzVersion;event.details={{"count",int(count)}};
    if(!operationId.isEmpty())event.details["operationId"]=operationId;
    const auto result=appendAuditWithinTransaction(db,event);return result?DbResult<void>::success():DbResult<void>::failure(result.error());
}
inline DbResult<Record> loadOperation(QSqlDatabase &db,QStringView project,QStringView operation) {
    using R=DbResult<Record>;QSqlQuery q(db);q.prepare(QStringLiteral("SELECT actor_id,operation_state,record_bytes FROM history_retention_operations WHERE project_id=? AND operation_id=? FOR UPDATE"));q.addBindValue(project.toString());q.addBindValue(operation.toString());
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_OPERATION_UNAVAILABLE"));
    if(!q.next())return R::failure(error(DbErrorCode::NotFound,"HISTORY_RETENTION_OPERATION_NOT_FOUND"));
    Record r;if(!history::decodeHistoryRetentionRecord(q.value(2).toByteArray(),&r)||r.tableKind!=u"operation"||r.projectId!=project||r.recordId!=operation||r.payload["actorId"]!=q.value(0).toString()||r.payload["state"]!=q.value(1).toString())return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_OPERATION_INVALID"));
    return R::success(r);
}
}
