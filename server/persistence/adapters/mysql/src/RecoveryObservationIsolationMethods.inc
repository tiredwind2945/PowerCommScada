namespace {
using observation_evidence::readObservationEvidence;
bool readObservationOperation(QSqlQuery &q,alarm::ObservationRecoveryOperation *out){
    const auto raw=q.value(0).toByteArray();alarm::ObservationRecoveryOperation r;
    if(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=q.value(1).toByteArray()||!alarm::decodeObservationRecoveryOperation(raw,&r)
        ||r.operationId!=q.value(2).toString()||r.projectId!=q.value(3).toString()||r.nodeId!=q.value(4).toString()
        ||r.report.streamId!=q.value(5).toString()||r.report.startBoundaryId!=q.value(6).toString()||r.report.endBoundaryId!=q.value(7).toString())return false;*out=std::move(r);return true;
}
const QString selectObservationOperation=QStringLiteral("SELECT operation_json,operation_sha256,operation_id,project_id,node_id,stream_id,start_boundary_id,end_boundary_id FROM recovery_observation_operations ");
}
DbResult<alarm::ObservationRecoveryOperation> MySqlRecoveryObservationRepository::isolate(const QString &id,const QString &startId,const QString &endId,realtime::UtcInstant processed,const std::function<bool()> &authorized,QString actorId,identity::audit::AuditContext auditContext){
    using Out=DbResult<alarm::ObservationRecoveryOperation>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());
    if(!W::identifier(actorId)||!identity::audit::validateAuditContext(auditContext)||!W::identifier(id)||!W::identifier(startId)||!W::identifier(endId)||processed.nanos>=1000000000)return Out::failure(error(DbErrorCode::InvalidData));
    if(authorized&&!authorized())return Out::failure(error(DbErrorCode::PermissionDenied));auto &db=m_impl->db;QSqlQuery q(db);if(!q.exec("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ")||!db.transaction())return Out::failure(error());QDeadlineTimer budget(10000);
    const auto fail=[&](DbErrorCode c=DbErrorCode::Unavailable){if(!db.rollback())db.close();return Out::failure(error(c));};
    if(!history_retention::lockGuard(db))return fail();
    q.prepare(selectObservationOperation+"WHERE operation_id=? FOR UPDATE");q.addBindValue(id);if(!q.exec())return fail();
    if(q.next()){alarm::ObservationRecoveryOperation old;if(!readObservationOperation(q,&old))return fail(DbErrorCode::InvalidData);q.finish();
        if(old.report.startBoundaryId!=startId||old.report.endBoundaryId!=endId||old.processedTime.seconds!=processed.seconds||old.processedTime.nanos!=processed.nanos)return fail(DbErrorCode::Conflict);
        if(authorized&&!authorized())return fail(DbErrorCode::PermissionDenied);if(!db.rollback()){db.close();return Out::failure(error());}return Out::success(std::move(old));}q.finish();
    alarm::ObservationRecoveryEvidence start,end;if(!readObservationEvidence(db,startId,&start)||!readObservationEvidence(db,endId,&end))return fail(DbErrorCode::InvalidData);
    const auto sc=start.mapping.boundary["cursor"].toObject(),ec=end.mapping.boundary["cursor"].toObject();const auto from=sc["nextSequence"].toString().toULongLong(),through=ec["nextSequence"].toString().toULongLong();
    if(sc["streamId"]!=ec["streamId"]||sc["context"]!=ec["context"]||through<from||through-from>10000)return fail(DbErrorCode::Conflict);
    q.prepare("SELECT record_bytes,record_sha256 FROM recovery_observation_inputs WHERE stream_id=? AND sequence>=? AND sequence<? ORDER BY sequence LIMIT 10001");q.addBindValue(sc["streamId"].toString());q.addBindValue(QString::number(from));q.addBindValue(QString::number(through));
    if(!q.exec())return fail();QJsonArray raw;qsizetype bytes=0;while(q.next()){if(budget.hasExpired())return fail(DbErrorCode::Timeout);const auto b=q.value(0).toByteArray();const auto v=QJsonDocument::fromJson(b).object();
        if(raw.size()>=10000||b.size()>8*1024*1024-bytes||!R::record(v)||R::encode(v)!=b||R::digest(v)!=q.value(1).toByteArray())return fail(DbErrorCode::InvalidData);raw.append(v);bytes+=b.size();}q.finish();
    auto report=alarm::ObservationRecovery::prepare(start,end,raw,processed);if(!report)return fail(report.error().code);
    alarm::ObservationRecoveryOperation op{id,start.anchor.anchor.identity.projectId,start.anchor.anchor.identity.nodeId,processed,
        QCryptographicHash::hash(alarm::encodeObservationRecoveryEvidence(start),QCryptographicHash::Sha256).toHex(),QCryptographicHash::hash(alarm::encodeObservationRecoveryEvidence(end),QCryptographicHash::Sha256).toHex(),report.takeValue()};
    const auto encoded=alarm::encodeObservationRecoveryOperation(op);if(encoded.isEmpty())return fail(DbErrorCode::InvalidData);
    q.prepare("INSERT INTO recovery_observation_operations(operation_id,project_id,node_id,stream_id,start_boundary_id,end_boundary_id,operation_json,operation_sha256) VALUES(?,?,?,?,?,?,?,?)");
    for(const auto &s:{id,op.projectId,op.nodeId,op.report.streamId,startId,endId})q.addBindValue(s);q.addBindValue(encoded);q.addBindValue(QCryptographicHash::hash(encoded,QCryptographicHash::Sha256).toHex());if(!q.exec())return fail();q.finish();
    identity::audit::AuditEvent event;event.projectId=op.projectId;event.moduleId="alarm";event.actorId=actorId;event.action="alarm.recovery.prepare";event.subjectType="alarm";event.subjectId=id;event.outcome="success";event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context=auditContext;event.context.taskId=id;event.context.configRevision=start.anchor.anchor.identity.configRevision;event.context.reasonCode="OBSERVATION_RECOVERY_ISOLATED";event.details={{"operationId",id},{"nodeId",op.nodeId},{"count",int(op.report.throughSequence-op.report.fromSequence)},{"afterDigest",QString::fromLatin1(QCryptographicHash::hash(encoded,QCryptographicHash::Sha256).toHex())}};const auto logged=appendAuditWithinTransaction(db,event);if(!logged)return fail(logged.error().code);
    if(authorized&&!authorized())return fail(DbErrorCode::PermissionDenied);
    if(budget.hasExpired())return fail(DbErrorCode::Timeout);if(!db.commit()){db.close();return Out::failure(error(DbErrorCode::CommitResultUnknown));}return Out::success(std::move(op));
}
DbResult<std::optional<alarm::ObservationRecoveryOperation>> MySqlRecoveryObservationRepository::operation(QStringView id){
    using Out=DbResult<std::optional<alarm::ObservationRecoveryOperation>>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());
    if(!W::identifier(id.toString()))return Out::failure(error(DbErrorCode::InvalidData));QSqlQuery q(m_impl->db);q.prepare(selectObservationOperation+"WHERE operation_id=?");q.addBindValue(id.toString());if(!q.exec())return Out::failure(error());if(!q.next())return Out::success(std::nullopt);
    alarm::ObservationRecoveryOperation op;if(!readObservationOperation(q,&op))return Out::failure(error(DbErrorCode::InvalidData));return Out::success(std::move(op));
}
