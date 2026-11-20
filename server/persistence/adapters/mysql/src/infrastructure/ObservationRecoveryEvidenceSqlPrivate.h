#pragma once
#include "ObservationMonoPrivate.h"
#include "powercommscada/alarm/ObservationRecovery.h"
#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"
namespace powercommscada::persistence::mysql::observation_evidence {
namespace R=PowerComm::ForwardWire::Recovery;
inline bool readObservationEvidence(QSqlDatabase &db,const QString &id,alarm::ObservationRecoveryEvidence *out){
    QSqlQuery q(db);q.prepare("SELECT boundary_json,boundary_sha256,anchor_ordinal FROM recovery_observation_boundaries WHERE boundary_id=?");q.addBindValue(id);
    if(!q.exec()||!q.next())return false;const auto raw=q.value(0).toByteArray();alarm::ObservationRecoveryEvidence e;e.mapping={QJsonDocument::fromJson(raw).object(),q.value(2).toULongLong()};
    if(R::encode(e.mapping.boundary)!=raw||R::digest(e.mapping.boundary)!=q.value(1).toByteArray())return false;q.finish();
    q.prepare("SELECT record_bytes,record_sha256 FROM alarm_recovery_anchors WHERE ordinal=?");q.addBindValue(QString::number(e.mapping.anchorOrdinal));
    if(!q.exec()||!q.next())return false;const auto anchor=q.value(0).toByteArray();
    if(QCryptographicHash::hash(anchor,QCryptographicHash::Sha256)!=q.value(1).toByteArray()||!alarm::decodeAlarmRecoveryAnchorRecord(anchor,&e.anchor))return false;e.anchor.ordinal=e.mapping.anchorOrdinal;q.finish();
    q.prepare(QStringLiteral("SELECT record_json,record_sha256,rule_id FROM alarm_recovery_checkpoints WHERE anchor_ordinal=? ORDER BY rule_id LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));q.addBindValue(QString::number(e.mapping.anchorOrdinal));
    if(!q.exec())return false;while(q.next()){const auto b=q.value(0).toByteArray();alarm::AlarmRecoveryCheckpointRecord c;
        if(e.checkpoints.size()>=alarm::MaximumConfiguredAlarmRules||QCryptographicHash::hash(b,QCryptographicHash::Sha256)!=q.value(1).toByteArray()||!alarm::decodeAlarmRecoveryCheckpointRecord(b,&c)||c.runtime.rule.ruleId!=q.value(2).toString())return false;e.checkpoints.append(std::move(c));}
    q.prepare(observation_mono::selectBoundary+"WHERE boundary_id=?");q.addBindValue(id);if(!q.exec())return false;if(q.next()){alarm::ObservationMonoBoundary b;if(!observation_mono::boundaryRow(q,&b)||!b.boundToAnchor)return false;e.monoBoundary=std::move(b);}q.finish();
    if(!alarm::validateObservationRecoveryEvidence(e))return false;*out=std::move(e);return true;
}
}
