#pragma once
#include "RetentionTaskPrivate.h"
#include "RecoveryObservationStoragePrivate.h"
#include "powercommscada/integration/forward/EventHistoryCheckpoint.h"
#include "HistoryRetentionStoragePrivate.h"
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/history/HistoryRecordSelector.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDateTime>
#include <QSet>
namespace powercommscada::persistence::mysql::retention_task {
using Target=history::RetentionTarget;
using Authorizer=history::HistoryRetentionAuthorizer;
inline QString digest(const QByteArray &b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());}
inline QString stamp(){return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);}
inline QJsonObject json(const Record &r){return QJsonDocument::fromJson(history::encodeRetentionTaskRecord(r)).object();}
inline QJsonObject at(realtime::UtcInstant t){return {{"seconds",QString::number(t.seconds)},{"nanos",int(t.nanos)}};}
inline realtime::UtcInstant instant(const QJsonValue &v){const auto o=v.toObject();return {o["seconds"].toString().toLongLong(),quint32(o["nanos"].toInt())};}
inline bool before(realtime::UtcInstant a,realtime::UtcInstant b){return std::tie(a.seconds,a.nanos)<std::tie(b.seconds,b.nanos);}
inline Target producerTarget(){return {"producer",{},{},{},{}};}
inline QString table(const QString &kind){return kind==u"policy"?"history_retention_policies":kind==u"rawHead"?"history_retention_raw_heads":(kind==u"rawBaseline"||kind==u"rawBaselineArchive")?"history_retention_raw_baselines":kind==u"task"?"history_retention_tasks":kind==u"chunk"?"history_retention_chunks":kind==u"producer"?"history_retention_producers":kind==u"producerInput"?"history_retention_producer_inputs":kind==u"evidence"?"history_retention_evidence":kind==u"fixedPin"?"history_retention_fixed_pins":kind==u"command"?"history_retention_commands":QString{};}
inline QString primary(const QString &kind){return kind==u"policy"||kind==u"rawHead"||kind==u"rawBaseline"||kind==u"rawBaselineArchive"?"target_key":kind==u"task"?"task_id":kind==u"chunk"?"chunk_id":kind==u"producer"?"producer_id":kind==u"producerInput"?"input_id":kind==u"evidence"?"evidence_id":kind==u"command"?"operation_id":"pin_id";}
inline DbResult<std::optional<Record>> find(QSqlDatabase &db,const QString &kind,QStringView id,bool lock=true){
    using R=DbResult<std::optional<Record>>;if(table(kind).isEmpty()||!event_storage::id(id))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RECORD_KEY_INVALID"));QSqlQuery q(db);q.prepare("SELECT row_version,record_bytes FROM "+table(kind)+" WHERE "+primary(kind)+"=?"+(lock?" FOR UPDATE":""));q.addBindValue(id.toString());
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RECORD_UNAVAILABLE"));if(!q.next())return R::success(std::nullopt);Record r;
    if(!history::decodeRetentionTaskRecord(q.value(1).toByteArray(),&r)||r.recordType!=kind||r.recordId!=id||r.rowVersion!=q.value(0).toULongLong())return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RECORD_INVALID"));return R::success(std::move(r));
}
inline DbResult<void> store(QSqlDatabase &db,const Record &r){
    using R=DbResult<void>;const auto bytes=history::encodeRetentionTaskRecord(r);if(bytes.isEmpty()||table(r.recordType).isEmpty())return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RECORD_INVALID"));
    QStringList columns{primary(r.recordType),"row_version","record_bytes"};QVariantList values{r.recordId,QString::number(r.rowVersion),bytes};const auto field=[&](QString name,QVariant value){columns.append(name);values.append(value);};
    if(r.recordType==u"command"){field("project_id",r.target.projectId);field("action",r.payload["action"].toString());}
    if(r.recordType==u"task"){field("project_id",r.target.projectId);field("task_state",r.payload["state"].toString());field("next_eligible_at",QDateTime::fromString(r.payload["nextEligibleAt"].toString(),Qt::ISODateWithMs));}
    if(r.recordType==u"chunk"){field("task_id",r.payload["taskId"].toString());field("ordinal",r.payload["ordinal"].toString());field("chunk_state",r.payload["state"].toString());}
    if(r.recordType==u"producer")field("producer_state",r.payload["state"].toString());
    if(r.recordType==u"producerInput"){field("producer_id",r.payload["producerId"].toString());field("producer_sequence",r.payload["sequence"].toString());field("project_id",r.target.projectId);field("point_id",r.target.pointId);field("input_state",r.payload["state"].toString());}
    if(r.recordType==u"fixedPin"){field("project_id",r.target.projectId);field("target_key",history::retentionTargetKey(r.target));field("pin_state",r.payload["state"].toString());}
    if(r.recordType==u"evidence"){field("target_key",history::retentionTargetKey(r.target));field("sequence",r.payload["sequence"].toString());field("chunk_id",r.payload["chunkId"].toString());}
    QStringList marks,updates;for(const auto &name:columns){marks.append("?");if(name!=primary(r.recordType))updates.append(name+"=VALUES("+name+")");}QSqlQuery q(db);q.prepare("INSERT INTO "+table(r.recordType)+"("+columns.join(',')+") VALUES("+marks.join(',')+") ON DUPLICATE KEY UPDATE "+updates.join(','));for(const auto &v:values)q.addBindValue(v);
    return q.exec()?R::success():R::failure(error(DbErrorCode::Unavailable,"RETENTION_RECORD_WRITE_FAILED"));
}
inline DbResult<void> audit(QSqlDatabase &db,const Target &target,const history::HistoryRetentionAuthorization &a,QString action,QString taskId,QString chunkId={},quint64 rows=0,QString operationId={}){
    identity::audit::AuditEvent e;e.projectId=target.projectId;e.actorId=a.actorId;e.action=std::move(action);e.subjectType="project";e.subjectId=target.projectId;e.moduleId="history";e.outcome="success";e.occurredAtUtc=QDateTime::currentDateTimeUtc();e.context.sessionId=a.sessionId;e.context.authzVersion=a.authzVersion;e.context.taskId=taskId;e.context.commandId=operationId.isEmpty()?chunkId:operationId;e.context.sourceId=target.streamId;e.details={{"count",int(rows)},{"changesDigest",digest(QJsonDocument(history::retentionTargetJson(target)).toJson(QJsonDocument::Compact))}};if(!target.pointId.isEmpty())e.details["pointId"]=target.pointId;if(!target.nodeId.isEmpty())e.details["nodeId"]=target.nodeId;if(!operationId.isEmpty())e.details["operationId"]=operationId;const auto result=appendAuditWithinTransaction(db,e);return result?DbResult<void>::success():DbResult<void>::failure(result.error());
}
inline bool authorized(const history::HistoryRetentionAuthorization &expected,const Authorizer &check){const auto a=check?check():history::HistoryRetentionAuthorization{};return a.allowed&&a.actorId==expected.actorId&&a.authzVersion>0;}
inline DbResult<void> commit(QSqlDatabase &db){if(db.commit())return DbResult<void>::success();db.close();return DbResult<void>::failure(error(DbErrorCode::CommitResultUnknown,"RETENTION_COMMIT_UNKNOWN"));}
inline DbResult<quint64> sourceNext(QSqlDatabase &db,const Target &t){using R=DbResult<quint64>;QSqlQuery q(db);
    if(t.kind==u"eventInputs"){q.prepare("SELECT next_sequence FROM event_input_streams WHERE project_id=? AND node_id=? AND stream_id=? FOR UPDATE");q.addBindValue(t.projectId);q.addBindValue(t.nodeId);q.addBindValue(t.streamId);}
    else {q.prepare("SELECT next_sequence,project_id,node_id FROM recovery_observation_streams WHERE stream_id=? FOR UPDATE");q.addBindValue(t.streamId);}
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_SOURCE_UNAVAILABLE"));if(!q.next())return R::failure(error(DbErrorCode::NotFound,"RETENTION_SOURCE_MISSING"));const auto n=q.value(0).toULongLong();if(!n||(t.kind==u"recoveryObservations"&&(q.value(1).toString()!=t.projectId||q.value(2).toString()!=t.nodeId)))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_SOURCE_INVALID"));return R::success(n);
}
inline bool historyConsumerState(quint64 next,const QByteArray &bytes){return integration::forward_::validEventHistoryCheckpoint(next,bytes);}

inline DbResult<history::RetentionDependencySnapshot> eventDependencies(QSqlDatabase &db,const Target &t,quint64 through){
    using R=DbResult<history::RetentionDependencySnapshot>;history::RetentionDependencySnapshot s;auto h=rawHead(db,t);if(!h)return R::failure(h.error());s.sourceRetainedFrom=h.value().payload["retainedFrom"].toString().toULongLong();auto n=sourceNext(db,t);if(!n)return R::failure(n.error());s.sourceNextSequence=n.value();
    auto baseline=verifiedRawBaseline(db,t);if(!baseline)return R::failure(baseline.error());const event::EventStreamId stream{t.projectId,t.nodeId,t.streamId};QSqlQuery q(db);q.prepare("SELECT consumer_id,next_sequence,row_version,state_bytes FROM event_consumer_checkpoints WHERE project_id=? AND node_id=? AND stream_id=? ORDER BY consumer_id FOR UPDATE");q.addBindValue(t.projectId);q.addBindValue(t.nodeId);q.addBindValue(t.streamId);if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_CONSUMERS_UNAVAILABLE"));QSet<QString> seen;
    while(q.next()){history::RetentionConsumerProof c{q.value(0).toString(),q.value(1).toULongLong(),q.value(2).toULongLong(),q.value(3).toByteArray(),{}};c.checkpointSha256=digest(c.checkpointBytes);if(c.consumerId!=u"history-events-v1"&&c.consumerId!=u"alarm-events-v1")s.blockers.append("UNKNOWN_EVENT_CONSUMER");seen.insert(c.consumerId);
        if(!c.rowVersion||c.nextSequence<s.sourceRetainedFrom||c.nextSequence>s.sourceNextSequence||c.checkpointBytes.size()>8*1024*1024||(c.consumerId==u"history-events-v1"?!historyConsumerState(c.nextSequence,c.checkpointBytes):!alarm::AlarmEventRecovery::validateState(stream,c.nextSequence,c.checkpointBytes)))s.blockers.append("EVENT_CONSUMER_CHECKPOINT_INVALID");
        if(c.nextSequence<through)s.blockers.append("EVENT_CONSUMER_BEHIND");s.consumers.append(std::move(c));}
    if(seen!=QSet<QString>{"history-events-v1","alarm-events-v1"})s.blockers.append("EVENT_CONSUMER_MISSING");
    s.complete=s.blockers.isEmpty();auto p=history::retentionDependencyJson(s,true);p.remove("proofSha256");s.proofSha256=digest(QJsonDocument(p).toJson(QJsonDocument::Compact));return R::success(s);
}
}
namespace powercommscada::persistence::mysql::retention_task {
inline DbResult<QStringList> pinsAndTasks(QSqlDatabase &db,const Target &t,const QJsonValue &from,const QJsonValue &through){using R=DbResult<QStringList>;QStringList reasons;QSqlQuery q(db);
    auto capture=history_retention::backupCaptureActive(db);if(!capture)return R::failure(capture.error());if(capture.value())reasons.append("RETENTION_BACKUP_CAPTURE_ACTIVE");
    q.prepare("SELECT pin_id FROM history_retention_pins WHERE pin_state='active' AND (project_id='instance-retention-guard' OR project_id=?) LIMIT 1 FOR UPDATE");q.addBindValue(t.projectId);if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_PIN_UNAVAILABLE"));if(q.next())reasons.append("PERSISTENT_EXPORT_OR_BACKUP_PIN");q.finish();
    q.prepare("SELECT record_bytes FROM history_retention_fixed_pins WHERE target_key=? AND pin_state='active' ORDER BY pin_id LIMIT 257 FOR UPDATE");q.addBindValue(history::retentionTargetKey(t));if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_FIXED_PIN_UNAVAILABLE"));int count=0;
    while(q.next()){if(++count>256)return R::failure(error(DbErrorCode::CapacityExceeded,"RETENTION_FIXED_PIN_BUDGET"));Record p;if(!history::decodeRetentionTaskRecord(q.value(0).toByteArray(),&p)||p.recordType!=u"fixedPin")return R::failure(error(DbErrorCode::InvalidData,"RETENTION_FIXED_PIN_INVALID"));bool intersects=history::rawRetentionTarget(t)?from.toString().toULongLong()<p.payload["through"].toString().toULongLong()&&p.payload["from"].toString().toULongLong()<through.toString().toULongLong():before(instant(from),instant(p.payload["through"]))&&before(instant(p.payload["from"]),instant(through));if(intersects)reasons.append("FIXED_READ_OR_RECOVERY_INTERVAL");}
    q.finish();if(!q.exec("SELECT job_id FROM package_jobs WHERE job_state NOT IN ('rejected','cancelled','interrupted') LIMIT 1 FOR UPDATE"))return R::failure(error(DbErrorCode::Unavailable,"RETENTION_PACKAGE_TASK_UNAVAILABLE"));if(q.next())reasons.append("UNFINISHED_PACKAGE_OR_RECOVERY");return R::success(reasons);
}
inline DbResult<QStringList> producerProtection(QSqlDatabase &db,const Target &t,realtime::UtcInstant cutoff){using R=DbResult<QStringList>;if(t.kind!=u"history")return R::success({});auto p=find(db,"producer",u"calculated-history");if(!p)return R::failure(p.error());if(!p.value())return R::success({"CALCULATED_PRODUCER_UNKNOWN"});const auto &r=*p.value();
    if(before(instant(r.payload["protectedFrom"]),cutoff))return R::success({r.payload["state"]==QJsonValue("interrupted")||r.payload["state"]==QJsonValue("archived")?"CALCULATED_PRODUCER_UNSEALED_RANGE":"CALCULATED_PRODUCER_PENDING_WATERMARK"});return R::success({});}
struct RawRow {quint64 sequence=0;QByteArray bytes;QDateTime acceptedAt;QJsonObject position;};
inline QJsonObject leaf(const RawRow &r){return {{"sequence",QString::number(r.sequence)},{"recordSha256",digest(r.bytes)},{"recordBytes",QString::number(r.bytes.size())},{"position",r.position},{"payloadDeleted",true}};}
inline QString prefixDigest(const QVector<RawRow> &rows){QCryptographicHash h(QCryptographicHash::Sha256);for(const auto &r:rows){const auto b=QJsonDocument(leaf(r)).toJson(QJsonDocument::Compact);h.addData(QByteArray::number(b.size()));h.addData(":");h.addData(b);}return QString::fromLatin1(h.result().toHex());}
inline DbResult<QVector<RawRow>> rawRows(QSqlDatabase &db,const Target &t,quint64 from,quint64 ceiling,const QDateTime &cutoff,int maximum){
    using R=DbResult<QVector<RawRow>>;if(!from||ceiling<from||maximum<1||maximum>1000)return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RAW_RANGE_INVALID"));QSqlQuery q(db);
    QByteArray dictionary;
    if(t.kind==u"eventInputs"){q.prepare("SELECT /*+ MAX_EXECUTION_TIME(5000) */ sequence,event_bytes,retention_received_at,event_id FROM event_inputs WHERE project_id=? AND node_id=? AND stream_id=? AND sequence>=? AND sequence<? ORDER BY sequence LIMIT ? FOR UPDATE");q.addBindValue(t.projectId);q.addBindValue(t.nodeId);q.addBindValue(t.streamId);}
    else {
        q.setForwardOnly(true);
        // Keep FOR UPDATE scoped to the input range. Read the immutable
        // context once, including when a legacy row precedes a v2 row.
        if(!q.prepare("SELECT /*+ MAX_EXECUTION_TIME(5000) */ sequence,record_bytes,retention_received_at,record_sha256,payload_bytes,"
                      "IF(sequence=CAST(? AS UNSIGNED),(SELECT s.context_bytes "
                      "FROM recovery_observation_streams s WHERE s.stream_id=i.stream_id),NULL) "
                      "FROM recovery_observation_inputs i WHERE stream_id=? AND sequence>=CAST(? AS UNSIGNED) "
                      "AND sequence<CAST(? AS UNSIGNED) ORDER BY sequence LIMIT ? FOR UPDATE"))
            return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RAW_SCAN_FAILED"));
        q.addBindValue(QString::number(from));
        q.addBindValue(t.streamId);
    }
    q.addBindValue(QString::number(from));q.addBindValue(QString::number(ceiling));q.addBindValue(maximum+1);if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RAW_SCAN_FAILED"));QVector<RawRow> rows;quint64 next=from;qsizetype bytes=0;QDeadlineTimer budget(5000);
    while(q.next()){if(budget.hasExpired())return R::failure(error(DbErrorCode::Timeout,"RETENTION_RAW_SCAN_TIMEOUT"));RawRow r;r.sequence=q.value(0).toULongLong();r.bytes=q.value(1).toByteArray();r.acceptedAt=q.value(2).toDateTime();if(r.acceptedAt.timeSpec()!=Qt::UTC)r.acceptedAt=r.acceptedAt.toUTC();
        if(r.sequence!=next++||!r.acceptedAt.isValid())return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RAW_PREFIX_GAP"));if(r.acceptedAt>=cutoff)break;
        if(t.kind!=u"eventInputs"){
            // Leaves, prefix proofs, chunk budgets and the retained baseline
            // must be identical for legacy and compressed observation rows.
            if(q.value(4).toULongLong()!=quint64(r.bytes.size()))
                return R::failure(error(DbErrorCode::InvalidData,"RETENTION_OBSERVATION_INPUT_INVALID"));
            if(r.sequence==from)dictionary=observation_storage::streamDictionary(t.streamId,q.value(5).toByteArray());
            r.bytes=observation_storage::decode(r.bytes,dictionary);
            if(r.bytes.isEmpty()||digest(r.bytes)!=q.value(3).toString())
                return R::failure(error(DbErrorCode::InvalidData,"RETENTION_OBSERVATION_INPUT_INVALID"));
        }
        const auto original=QJsonDocument::fromJson(r.bytes).object();if(t.kind==u"eventInputs"){integration::forward_::ForwardEvent e;if(!integration::forward_::EventBatchCodec::decodeEvent(original,&e)||e.sequence!=r.sequence||e.eventId!=q.value(3).toString()||QJsonDocument(original).toJson(QJsonDocument::Compact)!=r.bytes)return R::failure(error(DbErrorCode::InvalidData,"RETENTION_EVENT_INPUT_INVALID"));
            r.position={{"eventId",original["eventId"]},{"eventKind",original["eventKind"]},{"configRevision",original["effectiveConfigRevision"]},{"pointId",original.value("pointId")},{"bindingId",original.value("bindingId")},{"channelId",original.value("channelId")}};
        }else {namespace W=PowerComm::ForwardWire::Recovery;
            const auto context=original["context"].toObject();
            if(!W::record(original)||W::encode(original)!=r.bytes||original["streamId"]!=QJsonValue(t.streamId)
                ||original["sequence"]!=QJsonValue(QString::number(r.sequence))
                ||context["projectId"]!=QJsonValue(t.projectId)||context["nodeId"]!=QJsonValue(t.nodeId))
                return R::failure(error(DbErrorCode::InvalidData,"RETENTION_OBSERVATION_INPUT_INVALID"));
            r.position={{"schemaVersion",original["schemaVersion"]},{"context",original["context"]},{"kind",original["kind"]},{"storeSequence",original["storeSequence"]},{"monotonicNanos",original["monotonicNanos"]},{"terminal",original["kind"]==QJsonValue("gap")&&original["reason"]!=QJsonValue("captureStarted")}};
            const auto point=original["point"].toObject();for(const auto &name:{"pointId","bindingId","channelId","sourceGeneration"})if(point.contains(name))r.position[name]=point[name];
            if(original["fence"].isObject()){const auto fence=original["fence"].toObject();r.position["fenceSha256"]=digest(QJsonDocument(fence).toJson(QJsonDocument::Compact));r.position["previousSequence"]=fence["previousSequence"];r.position["previousMonotonicNanos"]=fence["previousMonotonicNanos"]; }
        }
        if(rows.size()==maximum)break;if(bytes+r.bytes.size()>history::RetentionTaskBudget::ChunkBytes){if(rows.isEmpty())return R::failure(error(DbErrorCode::CapacityExceeded,"RETENTION_RAW_RECORD_BUDGET"));break;}bytes+=r.bytes.size();rows.append(std::move(r));
    }
    if(q.lastError().isValid())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RAW_SCAN_FAILED"));
    if(rows.isEmpty()&&from<ceiling&&next==from)return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RAW_PREFIX_MISSING"));return R::success(std::move(rows));
}
}
