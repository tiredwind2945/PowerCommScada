#pragma once
namespace {
using Resources = QMap<QString,QJsonArray>;
const QString recoverySelect=QStringLiteral("SELECT record_json,row_version,archived,occupied,resource_key FROM control_recovery_records ");
QString resourceHash(const QJsonArray &v){return control::recoveryDigest({{"resource",v}});}
QString unmappedResource(){return resourceHash({"unmapped-protocol"});}
DbResult<ControlRecoveryRecord> readRecovery(const QSqlQuery &q){
    ControlRecoveryRecord r;
    if(!decodeControlRecoveryRecord(QJsonDocument::fromJson(q.value(0).toByteArray()).object(),&r)
        ||r.rowVersion!=q.value(1).toULongLong()||r.archived!=q.value(2).toBool()||r.occupied!=q.value(3).toBool()||r.resourceKey!=q.value(4).toString())
        return DbResult<ControlRecoveryRecord>::failure(failure(DbErrorCode::InvalidData,"CONTROL_RECOVERY_CORRUPT"));
    return DbResult<ControlRecoveryRecord>::success(std::move(r));
}
DbResult<Resources> commandResources(QSqlDatabase &db,const ControlCommand &c,bool allowMissing=false){
    Resources r;auto add=[&](QJsonArray v){r.insert(resourceHash(v),v);};
    add({"binding",c.projectId,c.target.nodeId,c.target.targetBindingId});
    if(!c.target.equipmentId.isEmpty())add({"equipment",c.projectId,c.target.equipmentId});
    if(c.target.executionMode=="protocol"&&c.target.protocolControl){
        const auto &p=*c.target.protocolControl;QSqlQuery q(db);
        q.prepare("SELECT protocol_config FROM project_channels c JOIN project_revisions r ON r.revision_id=c.revision_id WHERE r.project_id=? AND c.revision_id=? AND c.channel_id=? AND c.node_id=? AND protocol_id='iec104'");
        q.addBindValue(c.projectId);q.addBindValue(c.target.configRevision);q.addBindValue(p.channelId);q.addBindValue(c.target.nodeId);
        project::Iec104ClientSettings s;
        if(!q.exec())return DbResult<Resources>::failure(sqlFailure(q.lastError(),"CONTROL_RESOURCE_CHANNEL_READ_FAILED"));
        if(!q.next()||!project::decodeIec104ClientSettings(q.value(0).toByteArray(),&s)){
            if(!allowMissing)return DbResult<Resources>::failure(failure(DbErrorCode::Conflict,"CONTROL_RESOURCE_CHANNEL_MISSING"));
            add({"unmapped-protocol"});
        }else{
            QHostAddress ip(s.remoteAddress);bool ipv4=false;auto v4=ip.toIPv4Address(&ipv4);
            const auto normalized=ipv4?QHostAddress(v4).toString():ip.toString();
            add({"iec104",normalized,int(s.port),p.commonAddress,p.ioa});
        }
    }
    return DbResult<Resources>::success(std::move(r));
}
DbResult<void> lockResources(QSqlDatabase &db,const Resources &resources,bool protocol){
    auto keys=resources.keys();if(protocol&&!keys.contains(unmappedResource()))keys.append(unmappedResource());std::sort(keys.begin(),keys.end());
    for(const auto &key:keys){QSqlQuery create(db);create.prepare("INSERT IGNORE INTO control_resource_guards(resource_key) VALUES(?)");create.addBindValue(key);
        if(!create.exec())return DbResult<void>::failure(sqlFailure(create.lastError(),"CONTROL_RESOURCE_GUARD_WRITE_FAILED"));create.finish();
        QSqlQuery lock(db);lock.prepare("SELECT resource_key FROM control_resource_guards WHERE resource_key=? FOR UPDATE");lock.addBindValue(key);
        if(!lock.exec()||!lock.next())return DbResult<void>::failure(sqlFailure(lock.lastError(),"CONTROL_RESOURCE_LOCK_FAILED"));
    }return DbResult<void>::success();
}
DbResult<void> writeRecovery(QSqlDatabase &db,const ControlRecoveryRecord &r,quint64 expected){
    if(!validateControlRecoveryRecord(r))return DbResult<void>::failure(failure(DbErrorCode::InvalidData,"CONTROL_RECOVERY_INVALID"));
    QSqlQuery q(db);
    if(!expected){q.prepare("INSERT INTO control_recovery_records(project_id,record_kind,record_id,command_id,row_version,archived,occupied,resource_key,record_json) VALUES(?,?,?,?,?,?,?,?,?)");
        for(const auto &v:QVariantList{r.projectId,r.kind,r.recordId,r.commandId,QVariant::fromValue(r.rowVersion),r.archived,r.occupied,r.resourceKey.isNull()?QStringLiteral(""):r.resourceKey,recoveryCanonical(controlRecoveryRecordToJson(r))})q.addBindValue(v);
    }else{q.prepare("UPDATE control_recovery_records SET row_version=?,occupied=?,record_json=? WHERE project_id=? AND record_kind=? AND record_id=? AND row_version=? AND archived=FALSE");
        for(const auto &v:QVariantList{QVariant::fromValue(r.rowVersion),r.occupied,recoveryCanonical(controlRecoveryRecordToJson(r)),r.projectId,r.kind,r.recordId,QVariant::fromValue(expected)})q.addBindValue(v);
    }
    if(!q.exec())return DbResult<void>::failure(sqlFailure(q.lastError(),"CONTROL_RECOVERY_WRITE_FAILED"));
    if(q.numRowsAffected()!=1)return DbResult<void>::failure(failure(DbErrorCode::Conflict,"CONTROL_RECOVERY_CAS_CONFLICT"));
    return DbResult<void>::success();
}
DbResult<void> claimResources(QSqlDatabase &db,const ControlCommand &c,const Resources &resources){
    auto keys=resources.keys();if(c.target.executionMode=="protocol")keys.append(unmappedResource());keys.removeDuplicates();
    for(const auto &key:keys){QSqlQuery q(db);q.prepare("SELECT command_id FROM control_recovery_records WHERE record_kind='occupancy' AND resource_key=? AND occupied=TRUE AND archived=FALSE AND NOT(project_id=? AND command_id=?) LIMIT 1");
        q.addBindValue(key);q.addBindValue(c.projectId);q.addBindValue(c.commandId);
        if(!q.exec())return DbResult<void>::failure(sqlFailure(q.lastError(),"CONTROL_RESOURCE_BUSY_READ_FAILED"));
        if(q.next())return DbResult<void>::failure(failure(DbErrorCode::Conflict,"CONTROL_TARGET_BUSY"));
    }
    for(auto it=resources.cbegin();it!=resources.cend();++it){ControlRecoveryRecord r;r.projectId=c.projectId;r.commandId=c.commandId;r.kind="occupancy";
        r.recordId=recoveryRecordId(u"occupancy",c.commandId,it.key());r.resourceKey=it.key();r.occupied=true;r.payload={{"resource",it.value()}};
        const auto w=writeRecovery(db,r,0);if(!w)return w;
    }return DbResult<void>::success();
}
DbResult<void> releaseResources(QSqlDatabase &db,const QVector<ControlRecoveryRecord> &records){
    for(auto r:records)if(r.kind=="occupancy"&&!r.archived&&r.occupied){const auto expected=r.rowVersion;++r.rowVersion;r.occupied=false;auto w=writeRecovery(db,r,expected);if(!w)return w;}
    return DbResult<void>::success();
}
}
