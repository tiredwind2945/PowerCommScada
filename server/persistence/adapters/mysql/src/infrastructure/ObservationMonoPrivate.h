#pragma once
#include "powercommscada/alarm/IObservationMonoRepository.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "HistoryRetentionPrivate.h"
#include "RecoveryObservationStoragePrivate.h"
#include "RetentionTaskPrivate.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QSqlQuery>
#include <QSqlError>
#include <QDeadlineTimer>
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
namespace powercommscada::persistence::mysql::observation_mono {
namespace R=PowerComm::ForwardWire::Recovery;
inline QByteArray sha(QByteArrayView bytes){return QCryptographicHash::hash(bytes.toByteArray(),QCryptographicHash::Sha256).toHex();}
inline DbError error(DbErrorCode code=DbErrorCode::Unavailable,const char *reason="OBSERVATION_MONO_UNAVAILABLE"){return {code,QStringLiteral("告警原始计时证据未完成，请查证原位置"),QString::fromLatin1(reason),code==DbErrorCode::Unavailable||code==DbErrorCode::Timeout||code==DbErrorCode::CommitResultUnknown};}
inline bool headRow(QSqlQuery &q,alarm::ObservationMonoCheckpoint *out){const auto bytes=q.value(0).toByteArray();alarm::ObservationMonoCheckpoint c;if(sha(bytes)!=q.value(1).toByteArray()||!alarm::decodeObservationMonoCheckpoint(bytes,&c)||c.streamId!=q.value(2).toString()||c.nextSequence!=q.value(3).toULongLong()||c.rowVersion!=q.value(4).toULongLong()||c.context["projectId"]!=QJsonValue(q.value(5).toString())||c.context["nodeId"]!=QJsonValue(q.value(6).toString())||c.context["configRevision"]!=QJsonValue(q.value(7).toString()))return false;*out=std::move(c);return true;}
inline const QString selectHead=QStringLiteral("SELECT checkpoint_bytes,checkpoint_sha256,stream_id,next_sequence,row_version,project_id,node_id,config_revision FROM observation_mono_heads ");
inline bool boundaryRow(QSqlQuery &q,alarm::ObservationMonoBoundary *out){alarm::ObservationMonoBoundary b;b.boundaryId=q.value(0).toString();const auto bytes=q.value(4).toByteArray();if(!alarm::decodeObservationMonoCheckpoint(bytes,&b.checkpoint)||sha(bytes)!=q.value(5).toByteArray()||b.checkpoint.streamId!=q.value(1).toString()||b.checkpoint.nextSequence!=q.value(2).toULongLong()||b.checkpoint.rowVersion!=q.value(3).toULongLong())return false;b.anchor=QJsonDocument::fromJson(q.value(6).toByteArray()).object();b.boundToAnchor=q.value(7).toInt()==1;if(!realtime::PointPartitionCheckpointCodec::decode(q.value(8).toByteArray(),&b.snapshot))return false;if(R::encode(b.anchor)!=q.value(6).toByteArray()||alarm::encodeObservationMonoBoundary(b).isEmpty())return false;*out=std::move(b);return true;}
inline const QString selectBoundary=QStringLiteral("SELECT boundary_id,stream_id,next_sequence,head_row_version,checkpoint_bytes,checkpoint_sha256,anchor_bytes,bound_to_anchor,snapshot_bytes FROM observation_mono_boundaries ");
enum class ProjectLock { Exclusive, Shared };
inline DbResult<QVector<alarm::AlarmRule>> rules(QSqlDatabase &db,const QJsonObject &ctx,
                                                ProjectLock projectLock=ProjectLock::Exclusive){
 using Out=DbResult<QVector<alarm::AlarmRule>>;
 QSqlQuery q(db);
 // Revalidate under the same lock as the caller. A boundary must not
 // upgrade its project lock while taking the revision and rule locks.
 q.prepare(projectLock==ProjectLock::Shared
           ?QStringLiteral("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR SHARE")
           :QStringLiteral("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR UPDATE"));
 q.addBindValue(ctx["projectId"].toString());
 if(!q.exec()||!q.next()||q.value(0).toString()!=ctx["configRevision"].toString()||q.value(1).toString()!=u"active")
     return Out::failure(error(DbErrorCode::Conflict,"MONO_ACTIVE_REVISION_CHANGED"));
 q.finish();
 q.prepare("SELECT p.project_id,p.revision_status FROM project_revisions p WHERE revision_id=? FOR UPDATE");q.addBindValue(ctx["configRevision"].toString());if(!q.exec()||!q.next()||q.value(0).toString()!=ctx["projectId"].toString()||q.value(1).toString()!=u"published")return Out::failure(error(DbErrorCode::Conflict,"MONO_REVISION_UNPUBLISHED"));q.finish();
 q.prepare(QStringLiteral("SELECT rule_id,rule_version,point_id,binding_id,channel_id,conditions_json FROM project_alarm_rules WHERE revision_id=? AND node_id=? AND enabled=1 ORDER BY rule_id LIMIT %1 FOR UPDATE").arg(alarm::MaximumConfiguredAlarmRules + 1));q.addBindValue(ctx["configRevision"].toString());q.addBindValue(ctx["nodeId"].toString());if(!q.exec())return Out::failure(error());QVector<alarm::AlarmRule> out;QList<alarm::AlarmRuleRecord> closure;
 while(q.next()){if(out.size()>=alarm::MaximumConfiguredAlarmRules)return Out::failure(error(DbErrorCode::CapacityExceeded));auto o=QJsonDocument::fromJson(q.value(5).toByteArray()).object();if(o.isEmpty())return Out::failure(error(DbErrorCode::InvalidData));for(const auto key:{"projectId","nodeId","configRevision","ruleId","ruleVersion","pointId","bindingId","channelId"})if(o.contains(key))return Out::failure(error(DbErrorCode::InvalidData));o["projectId"]=ctx["projectId"];o["nodeId"]=ctx["nodeId"];o["configRevision"]=ctx["configRevision"];o["ruleId"]=q.value(0).toString();o["ruleVersion"]=q.value(1).toString();o["pointId"]=q.value(2).toString();o["bindingId"]=q.value(3).toString();o["channelId"]=q.value(4).toString();alarm::AlarmRule r;if(!alarm::decodeAlarmRule(R::encode(o),&r))return Out::failure(error(DbErrorCode::InvalidData));if(alarm::observationMono(r)){closure.append({r});out.append(std::move(r));}}
 if(q.lastError().isValid()||!alarm::validateAlarmRuleDependencies(closure))return Out::failure(error(DbErrorCode::InvalidData,"MONO_RULE_CLOSURE_INVALID"));return Out::success(std::move(out));
}
inline DbResult<QVector<alarm::AlarmRuntimeRecord>> states(QSqlDatabase &db,const QVector<alarm::AlarmRule> &rules,bool allowMissing=false){using Out=DbResult<QVector<alarm::AlarmRuntimeRecord>>;QVector<alarm::AlarmRuntimeRecord> out;for(const auto &rule:rules){QSqlQuery q(db);q.prepare("SELECT row_version,state_json FROM alarm_runtime_states WHERE project_id=? AND config_revision=? AND rule_id=? FOR UPDATE");q.addBindValue(rule.projectId);q.addBindValue(rule.configRevision);q.addBindValue(rule.ruleId);if(!q.exec())return Out::failure(error());if(!q.next()){if(allowMissing)continue;return Out::failure(error(DbErrorCode::Conflict,"MONO_STATE_MISSING"));}alarm::AlarmRuntimeRecord r;if(!alarm::decodeAlarmRuntimeRecord(q.value(1).toByteArray(),&r)||r.state.rowVersion!=q.value(0).toULongLong()||alarm::alarmRuleFingerprint(rule)!=alarm::alarmRuleFingerprint(r.rule))return Out::failure(error(DbErrorCode::InvalidData));out.append(std::move(r));}return Out::success(std::move(out));}
inline DbResult<QJsonArray> input(QSqlDatabase &db,QStringView stream,quint64 from,quint64 through,QDeadlineTimer &deadline)
{
    using Out=DbResult<QJsonArray>;
    if(through<from||through-from>10000)return Out::failure(error(DbErrorCode::CapacityExceeded));
    QSqlQuery q(db);
    q.setForwardOnly(true);
    // A range may start at any sequence and mix storage versions. Fetch
    // the immutable context on its first row, even if that row is legacy.
    if(!q.prepare("SELECT sequence,record_bytes,record_sha256,payload_bytes,"
                  "IF(sequence=CAST(? AS UNSIGNED),(SELECT s.context_bytes "
                  "FROM recovery_observation_streams s WHERE s.stream_id=i.stream_id),NULL) "
                  "FROM recovery_observation_inputs i "
                  "WHERE stream_id=? AND sequence>=CAST(? AS UNSIGNED) AND sequence<CAST(? AS UNSIGNED) "
                  "ORDER BY sequence LIMIT 10001"))return Out::failure(error());
    q.addBindValue(QString::number(from));
    q.addBindValue(stream.toString());
    q.addBindValue(QString::number(from));
    q.addBindValue(QString::number(through));
    if(!q.exec())return Out::failure(error());
    QJsonArray out;
    QByteArray dictionary;
    quint64 next=from;
    qsizetype remaining=8*1024*1024;
    while(q.next()){
        if(deadline.hasExpired())return Out::failure(error(DbErrorCode::Timeout));
        const auto stored=q.value(1).toByteArray();
        if(next>=through||q.value(0).toULongLong()!=next||q.value(3).toULongLong()!=quint64(stored.size()))
            return Out::failure(error(DbErrorCode::InvalidData));
        // Only payload_bytes describes the physical row. The replay budget,
        // evidence digest and sequence all describe the original wire record.
        if(next==from)dictionary=observation_storage::streamDictionary(stream,q.value(4).toByteArray());
        const auto bytes=observation_storage::decode(stored,dictionary);
        if(bytes.isEmpty()||bytes.size()>remaining||sha(bytes)!=q.value(2).toByteArray())
            return Out::failure(error(DbErrorCode::InvalidData));
        const auto record=QJsonDocument::fromJson(bytes).object();
        if(!R::record(record)||R::encode(record)!=bytes||record["streamId"].toString()!=stream
            ||record["sequence"]!=QJsonValue(QString::number(next)))
            return Out::failure(error(DbErrorCode::InvalidData));
        ++next;
        remaining-=bytes.size();
        out.append(record);
    }
    if(q.lastError().isValid()||next!=through)return Out::failure(error(DbErrorCode::Conflict,"MONO_RAW_INPUT_GAP"));
    return Out::success(std::move(out));
}
// Reconstruct only from a complete authenticated consumer checkpoint. A compact
// retention leaf authenticates the original bytes; it is never a reducer input.
inline DbResult<QJsonObject> seedOriginal(QSqlDatabase &db,QStringView stream,const QJsonObject &context,quint64 sequence,const std::optional<alarm::ObservationMonoCheckpoint> &previous,QDeadlineTimer &deadline){
 using Out=DbResult<QJsonObject>;history::RetentionTarget target{"recoveryObservations",context["projectId"].toString(),{},context["nodeId"].toString(),stream.toString()};
 auto baseline=retention_task::verifiedRawBaseline(db,target);if(!baseline)return Out::failure(baseline.error());
 const auto lower=baseline.value()?baseline.value()->payload["retainedFrom"].toString().toULongLong():1;
 if(sequence>=lower){auto row=input(db,stream,sequence,sequence+1,deadline);return row?Out::success(row.value().first().toObject()):Out::failure(row.error());}
 std::optional<alarm::ObservationMonoCheckpoint> archived;
 if(baseline.value()){const auto b=QByteArray::fromBase64(baseline.value()->payload["baselineEvidence"].toObject()["monoCheckpointBase64"].toString().toLatin1());alarm::ObservationMonoCheckpoint cp;if(!alarm::decodeObservationMonoCheckpoint(b,&cp)||cp.streamId!=stream||cp.context!=context)return Out::failure(error(DbErrorCode::InvalidData,"MONO_RETAINED_CHECKPOINT_INVALID"));archived=std::move(cp);}
 QJsonObject original;for(const auto *cp:{previous?&*previous:nullptr,archived?static_cast<const alarm::ObservationMonoCheckpoint *>(&*archived):nullptr}){if(!cp||cp->streamId!=stream||cp->context!=context)continue;for(auto it=cp->origins.cbegin();it!=cp->origins.cend();++it)if(it.value().sequence==sequence){const auto &o=it.value();original={{"schemaVersion",2},{"streamId",stream.toString()},{"sequence",QString::number(sequence)},{"context",context},{"kind","observation"},{"storeSequence",QString::number(o.storeSequence)},{"monotonicNanos",QString::number(o.monotonicNanos)},{"point",cp->points[it.key()]},{"reason",""},{"fence",QJsonValue::Null}};break;}if(!original.isEmpty())break;}
 if(!R::record(original))return Out::failure(error(DbErrorCode::Conflict,"MONO_RETAINED_ORIGINAL_UNAVAILABLE"));
 QSqlQuery q(db);q.prepare("SELECT e.record_bytes,c.record_bytes FROM history_retention_evidence e JOIN history_retention_chunks c ON c.chunk_id=e.chunk_id WHERE e.target_key=? AND e.sequence=?");q.addBindValue(history::retentionTargetKey(target));q.addBindValue(QString::number(sequence));if(!q.exec()||!q.next())return Out::failure(error(DbErrorCode::InvalidData,"MONO_RETAINED_LEAF_MISSING"));history::RetentionTaskRecord leaf,chunk;const auto bytes=R::encode(original);
 if(!history::decodeRetentionTaskRecord(q.value(0).toByteArray(),&leaf)||!history::decodeRetentionTaskRecord(q.value(1).toByteArray(),&chunk)||leaf.recordType!=u"evidence"||chunk.recordType!=u"chunk"||history::retentionTargetKey(leaf.target)!=history::retentionTargetKey(target)||history::retentionTargetKey(chunk.target)!=history::retentionTargetKey(target)||(chunk.payload["state"]!=QJsonValue("committed")&&chunk.payload["state"]!=QJsonValue("archived"))||leaf.payload["chunkId"]!=QJsonValue(chunk.recordId)||leaf.payload["sequence"]!=QJsonValue(QString::number(sequence))||sequence<chunk.payload["from"].toString().toULongLong()||sequence>=chunk.payload["through"].toString().toULongLong()||leaf.payload["recordSha256"].toString().toLatin1()!=sha(bytes)||leaf.payload["recordBytes"]!=QJsonValue(QString::number(bytes.size())))return Out::failure(error(DbErrorCode::InvalidData,"MONO_RETAINED_ORIGINAL_SHA_MISMATCH"));
 return Out::success(std::move(original));
}
inline DbResult<void> storeHead(QSqlDatabase &db,const alarm::ObservationMonoCheckpoint &next,quint64 expected){const auto bytes=alarm::encodeObservationMonoCheckpoint(next);if(bytes.isEmpty()||next.rowVersion<=expected)return DbResult<void>::failure(error(DbErrorCode::InvalidData));QSqlQuery q(db);if(expected){q.prepare("UPDATE observation_mono_heads SET next_sequence=?,row_version=?,checkpoint_bytes=?,checkpoint_sha256=? WHERE stream_id=? AND row_version=?");q.addBindValue(QString::number(next.nextSequence));q.addBindValue(QString::number(next.rowVersion));q.addBindValue(bytes);q.addBindValue(sha(bytes));q.addBindValue(next.streamId);q.addBindValue(QString::number(expected));}else{q.prepare("INSERT INTO observation_mono_heads(stream_id,project_id,node_id,config_revision,next_sequence,row_version,checkpoint_bytes,checkpoint_sha256) VALUES(?,?,?,?,?,?,?,?)");q.addBindValue(next.streamId);for(const auto key:{"projectId","nodeId","configRevision"})q.addBindValue(next.context[key].toString());q.addBindValue(QString::number(next.nextSequence));q.addBindValue(QString::number(next.rowVersion));q.addBindValue(bytes);q.addBindValue(sha(bytes));}if(!q.exec()||q.numRowsAffected()!=1)return DbResult<void>::failure(error(DbErrorCode::Conflict,"MONO_HEAD_CAS_CONFLICT"));return DbResult<void>::success();}
inline DbResult<void> storeStates(QSqlDatabase &db,const QVector<alarm::AlarmRuntimeRecord> &next,const QVector<alarm::AlarmRuntimeRecord> &before,const QVector<alarm::AlarmTransitionRecord> &events){QMap<QString,quint64> versions;for(const auto &r:before)versions.insert(r.rule.ruleId,r.state.rowVersion);for(const auto &r:next){const auto bytes=alarm::encodeAlarmRuntimeRecord(r);if(bytes.isEmpty())return DbResult<void>::failure(error(DbErrorCode::InvalidData));const auto expected=versions.value(r.rule.ruleId);if(r.state.rowVersion<=expected)return DbResult<void>::failure(error(DbErrorCode::Conflict));QSqlQuery q(db);if(expected){q.prepare("UPDATE alarm_runtime_states SET row_version=?,state_json=?,commit_digest=? WHERE project_id=? AND config_revision=? AND rule_id=? AND row_version=?");q.addBindValue(QString::number(r.state.rowVersion));q.addBindValue(bytes);q.addBindValue(sha(bytes+'\0'));q.addBindValue(r.rule.projectId);q.addBindValue(r.rule.configRevision);q.addBindValue(r.rule.ruleId);q.addBindValue(QString::number(expected));}else{q.prepare("INSERT INTO alarm_runtime_states(project_id,config_revision,rule_id,row_version,state_json,commit_digest) VALUES(?,?,?,?,?,?)");q.addBindValue(r.rule.projectId);q.addBindValue(r.rule.configRevision);q.addBindValue(r.rule.ruleId);q.addBindValue(QString::number(r.state.rowVersion));q.addBindValue(bytes);q.addBindValue(sha(bytes+'\0'));}if(!q.exec()||q.numRowsAffected()!=1)return DbResult<void>::failure(error(DbErrorCode::Conflict,"MONO_RUNTIME_CAS_CONFLICT"));}
 for(const auto &t:events){const auto bytes=alarm::encodeAlarmTransitionRecord(t);if(bytes.isEmpty())return DbResult<void>::failure(error(DbErrorCode::InvalidData));QSqlQuery q(db);q.prepare("INSERT INTO alarm_transitions(transition_id,project_id,config_revision,rule_id,transition_json) VALUES(?,?,?,?,?)");q.addBindValue(t.transition.transitionId);q.addBindValue(t.rule.projectId);q.addBindValue(t.rule.configRevision);q.addBindValue(t.rule.ruleId);q.addBindValue(bytes);if(!q.exec())return DbResult<void>::failure(error(DbErrorCode::Conflict,"MONO_TRANSITION_CONFLICT"));}return DbResult<void>::success();}
inline DbResult<void> bindBoundary(QSqlDatabase &db,const QJsonObject &b){QSqlQuery q(db);q.prepare(selectBoundary+"WHERE boundary_id=? FOR UPDATE");q.addBindValue(b["boundaryId"].toString());if(!q.exec()||!q.next())return DbResult<void>::failure(error(DbErrorCode::Conflict,"MONO_CAPTURE_MISSING"));alarm::ObservationMonoBoundary captured;if(!boundaryRow(q,&captured))return DbResult<void>::failure(error(DbErrorCode::InvalidData));q.finish();integration::forward_::AlarmRecoveryAnchor anchor;if(!integration::forward_::AlarmRecoveryAnchorCodec::decode(R::encode(captured.anchor),&anchor)||!anchor.observationCursor||*anchor.observationCursor!=b["cursor"].toObject()||anchor.anchorId!=b["anchorId"].toString()||anchor.identity.instanceId!=b["instanceId"].toString()||anchor.identity.streamId!=b["pointStreamId"].toString()||anchor.snapshotId!=b["snapshotId"].toString()||anchor.sessionEpoch!=b["sessionEpoch"].toString().toULongLong()||anchor.chunksSha256.toHex()!=b["snapshotChunksSha256"].toString().toLatin1())return DbResult<void>::failure(error(DbErrorCode::Conflict,"MONO_CAPTURE_BOUNDARY_MISMATCH"));q.prepare("UPDATE observation_mono_boundaries SET bound_to_anchor=1 WHERE boundary_id=? AND bound_to_anchor=0");q.addBindValue(captured.boundaryId);if(!q.exec())return DbResult<void>::failure(error());return DbResult<void>::success();}
}
