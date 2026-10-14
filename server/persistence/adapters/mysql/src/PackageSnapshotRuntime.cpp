#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include <QJsonArray>

namespace powercommscada::persistence::mysql::package_snapshot {
using namespace project;
void captureRuntime(Context &c) {
    c.scan(QStringLiteral("SELECT project_id,config_revision,rule_id,row_version,state_json,commit_digest FROM alarm_runtime_states ORDER BY project_id,config_revision,rule_id"),[&](QSqlQuery &q){
        alarm::AlarmRuntimeRecord r;require(alarm::decodeAlarmRuntimeRecord(q.value(4).toByteArray(),&r));
        require(r.rule.projectId==q.value(0).toString()&&r.rule.configRevision==q.value(1).toString()&&r.rule.ruleId==q.value(2).toString()&&r.state.rowVersion==number(q.value(3)));binaryDigest(q.value(5));
        c.write(AlarmRuntimePackageCodec::stateDescriptor().participantId,AlarmRuntimePackageCodec::encodeState(r));
    });
    c.scan(QStringLiteral("SELECT ordinal,transition_id,project_id,config_revision,rule_id,transition_json FROM alarm_transitions ORDER BY ordinal"),[&](QSqlQuery &q){
        alarm::AlarmTransitionRecord r;require(alarm::decodeAlarmTransitionRecord(q.value(5).toByteArray(),&r));
        require(!r.ordinal&&r.transition.transitionId==q.value(1).toString()&&r.rule.projectId==q.value(2).toString()&&r.rule.configRevision==q.value(3).toString()&&r.rule.ruleId==q.value(4).toString());r.ordinal=number(q.value(0));
        c.write(AlarmRuntimePackageCodec::transitionDescriptor().participantId,AlarmRuntimePackageCodec::encodeTransition(r));
    });
    c.scan(QStringLiteral("SELECT a.ordinal,a.record_id,a.project_id,a.node_id,a.stream_id,a.sequence,a.config_revision,a.point_id,a.record_kind,a.rule_id,a.rule_fingerprint,a.record_json,e.event_bytes FROM alarm_recovery_records a JOIN event_inputs e ON e.project_id=a.project_id AND e.node_id=a.node_id AND e.stream_id=a.stream_id AND e.sequence=a.sequence ORDER BY a.ordinal"),[&](QSqlQuery &q){
        alarm::AlarmRecoveryStoredRecord stored;stored.ordinal=number(q.value(0));auto &r=stored.record;require(alarm::decodeAlarmRecoveryRecord(q.value(11).toByteArray(),&r));
        require(r.recordId==q.value(1).toString()&&r.stream.projectId==q.value(2).toString()&&r.stream.nodeId==q.value(3).toString()&&r.stream.streamId==q.value(4).toString()&&r.sequence==number(q.value(5))&&r.configRevision==q.value(6).toString()&&r.pointId==q.value(7).toString()&&(r.kind==alarm::AlarmRecoveryRecordKind::Transition?QStringLiteral("transition"):QStringLiteral("gap"))==q.value(8).toString());
        if(r.rule)require(!q.value(9).isNull()&&!q.value(10).isNull()&&r.ruleId==q.value(9).toString()&&alarm::alarmRuleFingerprint(*r.rule)==q.value(10).toByteArray());
        else require(q.value(9).isNull()&&q.value(10).isNull());
        require(r.event==object(q.value(12).toByteArray()),QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_INPUT_MISMATCH"));
        c.write(AlarmRecoveryPackageCodec::descriptor().participantId,AlarmRecoveryPackageCodec::encode(stored));
    });
    quint64 after=0;
    for(;;){
        std::optional<alarm::AlarmRecoveryAnchorRecord> anchor;
        c.scanPrepared(QStringLiteral("SELECT ordinal,project_id,node_id,anchor_id,config_revision,event_stream_id,anchor_json,anchor_sha256,record_bytes,record_sha256 FROM alarm_recovery_anchors WHERE ordinal>? ORDER BY ordinal LIMIT 1"),{QVariant::fromValue(after)},[&](QSqlQuery &q){
            alarm::AlarmRecoveryAnchorRecord r;const auto header=q.value(6).toByteArray(),bytes=q.value(8).toByteArray();
            require(QCryptographicHash::hash(header,QCryptographicHash::Sha256)==q.value(7).toByteArray()&&QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)==q.value(9).toByteArray());
            require(alarm::decodeAlarmRecoveryAnchorRecord(bytes,&r)&&!r.ordinal&&alarm::encodeAlarmRecoveryAnchorRecord(r)==bytes);
            const auto &a=r.anchor;require(a.identity.projectId==q.value(1).toString()&&a.identity.nodeId==q.value(2).toString()&&a.anchorId==q.value(3).toString()&&a.identity.configRevision==q.value(4).toString()&&a.eventStreamId==q.value(5).toString()&&QJsonDocument(integration::forward_::AlarmRecoveryAnchorCodec::json(a)).toJson(QJsonDocument::Compact)==header);
            r.ordinal=number(q.value(0));require(r.ordinal>after);anchor=std::move(r);
        });
        if(!anchor)break;after=anchor->ordinal;
        qsizetype children=0;
        // The point index is derived but retained. Validate every row against
        // the exact typed parent; the codec carries all these points and rules.
        c.scanPrepared(QStringLiteral("SELECT project_id,point_id,point_bytes,rules_json,evidence_sha256 FROM alarm_recovery_anchor_points WHERE anchor_ordinal=? ORDER BY point_id"),{QVariant::fromValue(after)},[&](QSqlQuery &q){
            const auto pointId=q.value(1).toString();require(q.value(0).toString()==anchor->anchor.identity.projectId&&anchor->snapshot.points.contains(pointId));
            const auto pointBytes=alarm::encodeAlarmAnchorPoint(anchor->anchor,anchor->snapshot.points.value(pointId));QJsonArray rules;
            for(const auto &rule:anchor->rules)if(rule.pointId==pointId)rules.append(QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object());
            const auto ruleBytes=QJsonDocument(rules).toJson(QJsonDocument::Compact);
            require(q.value(2).toByteArray()==pointBytes&&q.value(3).toByteArray()==ruleBytes&&q.value(4).toByteArray()==QCryptographicHash::hash(pointBytes+ruleBytes,QCryptographicHash::Sha256));++children;++c.observedTableRows[QStringLiteral("alarm_recovery_anchor_points")];
        });
        require(children==anchor->snapshot.points.size(),QStringLiteral("PACKAGE_SNAPSHOT_ANCHOR_INDEX_INCOMPLETE"));
        c.write(AlarmRecoveryAnchorPackageCodec::descriptor().participantId,AlarmRecoveryAnchorPackageCodec::encode(*anchor));
    }
    c.scan(QStringLiteral("SELECT c.checkpoint_id,c.anchor_ordinal,c.project_id,c.node_id,c.config_revision,c.point_id,c.rule_id,c.rule_fingerprint,c.runtime_row_version,c.record_json,c.record_sha256,a.anchor_json FROM alarm_recovery_checkpoints c JOIN alarm_recovery_anchors a ON a.ordinal=c.anchor_ordinal ORDER BY c.anchor_ordinal,c.rule_id"),[&](QSqlQuery &q){
        alarm::AlarmRecoveryCheckpointRecord r;const auto bytes=q.value(9).toByteArray();require(q.value(10).toByteArray()==QCryptographicHash::hash(bytes,QCryptographicHash::Sha256));
        require(alarm::decodeAlarmRecoveryCheckpointRecord(bytes,&r)&&alarm::encodeAlarmRecoveryCheckpointRecord(r)==bytes&&r.checkpointId==q.value(0).toString()&&r.anchorOrdinal==number(q.value(1))&&r.anchor.identity.projectId==q.value(2).toString()&&r.anchor.identity.nodeId==q.value(3).toString()&&r.anchor.identity.configRevision==q.value(4).toString()&&r.runtime.rule.pointId==q.value(5).toString()&&r.runtime.rule.ruleId==q.value(6).toString()&&alarm::alarmRuleFingerprint(r.runtime.rule)==q.value(7).toByteArray()&&r.runtime.state.rowVersion==number(q.value(8))&&QJsonDocument(integration::forward_::AlarmRecoveryAnchorCodec::json(r.anchor)).toJson(QJsonDocument::Compact)==q.value(11).toByteArray());
        c.write(AlarmRecoveryCheckpointPackageCodec::descriptor().participantId,AlarmRecoveryCheckpointPackageCodec::encode(r));
    });
}
}
