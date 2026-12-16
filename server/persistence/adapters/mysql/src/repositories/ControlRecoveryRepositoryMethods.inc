DbResult<QVector<ControlRecoveryRecord>> MySqlControlRepository::recoveryRecords(QStringView project,QStringView command){
    using R=DbResult<QVector<ControlRecoveryRecord>>;auto thread=m_impl->check();if(!thread)return R::failure(thread.error());
    QSqlQuery q(m_impl->database);q.prepare(recoverySelect+"WHERE project_id=? AND command_id=? ORDER BY record_kind,record_id LIMIT 129");q.addBindValue(project.toString());q.addBindValue(command.toString());
    if(!q.exec())return R::failure(sqlFailure(q.lastError(),"CONTROL_RECOVERY_READ_FAILED"));QVector<ControlRecoveryRecord> rows;
    while(q.next()){auto r=readRecovery(q);if(!r)return R::failure(r.error());rows.append(r.takeValue());}
    if(rows.size()>128)return R::failure(failure(DbErrorCode::CapacityExceeded,"CONTROL_RECOVERY_CAPACITY"));return R::success(std::move(rows));
}
DbResult<std::optional<ControlRecoveryRecord>> MySqlControlRepository::findRelease(QStringView project,QStringView operation){
    using R=DbResult<std::optional<ControlRecoveryRecord>>;auto thread=m_impl->check();if(!thread)return R::failure(thread.error());
    QSqlQuery q(m_impl->database);q.prepare(recoverySelect+"WHERE project_id=? AND record_kind='release' AND record_id=?");q.addBindValue(project.toString());q.addBindValue(operation.toString());
    if(!q.exec())return R::failure(sqlFailure(q.lastError(),"CONTROL_RELEASE_READ_FAILED"));if(!q.next())return R::success({});auto r=readRecovery(q);if(!r)return R::failure(r.error());return R::success(r.takeValue());
}
DbResult<bool> MySqlControlRepository::commandInterlockReleased(QStringView project,QStringView command){
    auto records=recoveryRecords(project,command);if(!records)return DbResult<bool>::failure(records.error());
    for(const auto&r:records.value())if(r.kind=="release"&&!r.archived)return DbResult<bool>::success(true);return DbResult<bool>::success(false);
}
DbResult<ControlRecoveryRecord> MySqlControlRepository::saveRecoveryRecord(const ControlRecoveryRecord &record,quint64 expected,std::function<bool()> authorize){
    using R=DbResult<ControlRecoveryRecord>;auto thread=m_impl->check();if(!thread)return R::failure(thread.error());
    if(!validateControlRecoveryRecord(record)||record.archived||record.kind=="occupancy"||record.rowVersion!=expected+1||!authorize)
        return R::failure(failure(DbErrorCode::InvalidData,"CONTROL_RECOVERY_INVALID"));
    auto command=findCommand(record.projectId,record.commandId);if(!command)return R::failure(command.error());
    if(!command.value()||command.value()->archived)return R::failure(failure(DbErrorCode::NotFound,"CONTROL_COMMAND_NOT_FOUND"));
    auto resources=commandResources(m_impl->database,*command.value(),true);if(!resources)return R::failure(resources.error());
    if(!m_impl->database.transaction())return R::failure(sqlFailure(m_impl->database.lastError(),"CONTROL_BEGIN_FAILED"));
    auto fail=[&](DbError e){m_impl->database.rollback();return R::failure(std::move(e));};
    auto locked=lockResources(m_impl->database,resources.value(),command.value()->target.executionMode=="protocol");if(!locked)return fail(locked.error());
    locked=m_impl->lockProject(record.projectId);if(!locked)return fail(locked.error());
    command=findCommand(record.projectId,record.commandId);if(!command||!command.value()||command.value()->archived)return fail(failure(DbErrorCode::Conflict,"CONTROL_COMMAND_CHANGED"));
    auto records=recoveryRecords(record.projectId,record.commandId);if(!records)return fail(records.error());
    const ControlRecoveryRecord *old=nullptr;for(const auto &r:records.value())if(r.kind==record.kind&&r.recordId==record.recordId)old=&r;
    if((expected&&(!old||old->archived||old->rowVersion!=expected))||(!expected&&old))return fail(failure(DbErrorCode::Conflict,"CONTROL_RECOVERY_CAS_CONFLICT"));
    if(record.kind=="execution"){
        const bool legacy=record.payload["legacyCorrelated"].toBool()&&command.value()->status==ControlStatus::ResultUnknown&&record.payload["journal"].isObject();
        if(expected||(!legacy&&(command.value()->status!=ControlStatus::Dispatching||record.payload["request"].toObject()["command"]!=controlCommandToJson(*command.value()))))
            return fail(failure(DbErrorCode::Conflict,"CONTROL_EXECUTION_EVIDENCE_CONFLICT"));
    }else{
        const auto &c=*command.value();const auto &p=record.payload;
        if(c.status!=ControlStatus::ResultUnknown||c.deadlineUtc>QDateTime::currentDateTimeUtc()||p["requestedActor"].toObject()["actorId"].toString().isEmpty())
            return fail(failure(DbErrorCode::Conflict,"CONTROL_RELEASE_PRECONDITION_FAILED"));
        for(const auto &r:records.value())if(r.kind=="release"&&r.recordId!=record.recordId&&!r.archived)
            return fail(failure(DbErrorCode::Conflict,"CONTROL_RELEASE_OPERATION_EXISTS"));
        if(old){const auto previous=old->payload;const auto from=previous["status"].toString(),to=p["status"].toString();
            if(previous["releaseIdentity"]!=p["releaseIdentity"]||from=="completed")return fail(failure(DbErrorCode::Conflict,"CONTROL_RELEASE_IDENTITY_CONFLICT"));
            const auto before=previous["reviewVersion"].toString().toULongLong(),after=p["reviewVersion"].toString().toULongLong();
            const bool review=after==before+1&&to=="awaiting_approval";
            const bool advance=after==before&&((from=="awaiting_approval"&&to=="applying")||(from=="applying"&&(to=="node_released"||to=="reconciliation_required"))||(from=="node_released"&&(to=="completed"||to=="reconciliation_required")));
            if(!review&&!advance)return fail(failure(DbErrorCode::Conflict,"CONTROL_RELEASE_TRANSITION_INVALID"));
            if(!review){
                for(const auto key:{"reviewSha256","requestedActor","evidence","deadline","requestedBy","verificationMethod","observedState","evidenceReference","reason","reviews","releaseIdentity"})
                    if(previous[key]!=p[key])return fail(failure(DbErrorCode::Conflict,"CONTROL_RELEASE_REVIEW_CHANGED"));
                if(from!="awaiting_approval"&&(previous["approvedActor"]!=p["approvedActor"]||previous["approvedBy"]!=p["approvedBy"]))return fail(failure(DbErrorCode::Conflict,"CONTROL_RELEASE_APPROVER_CHANGED"));
                if(p["approvedBy"].toString().isEmpty()||p["approvedBy"]==p["requestedBy"]||p["approvedActor"].toObject()["actorId"]!=p["approvedBy"])
                    return fail(failure(DbErrorCode::PermissionDenied,"CONTROL_RELEASE_INDEPENDENT_APPROVER_REQUIRED"));
            }
        }else if(p["status"]!=QJsonValue("awaiting_approval")||p["reviewVersion"]!=QJsonValue("1"))return fail(failure(DbErrorCode::InvalidData,"CONTROL_RELEASE_INITIAL_INVALID"));
        if(p["status"]==QJsonValue("completed")){
            const auto receipt=p["nodeReceipt"].toObject()["record"].toObject();
            const auto execution=PowerComm::ControlWire::journalRecordExecution(receipt);ControlCommand original;
            bool exactExecution=false,exactEndpoint=false;
            if(execution)for(const auto &r:records.value())if(!r.archived){
                if(r.kind=="execution"){
                    const auto saved=r.payload["legacyCorrelated"].toBool()?PowerComm::ControlWire::journalRecordExecution(r.payload["journal"].toObject()):PowerComm::ControlWire::requestExecution(r.payload["request"].toObject(),false,execution&&execution->managedDirect());
                    exactExecution=saved&&saved->routedCommand()==execution->routedCommand()
                        &&r.payload["executionSha256"]==QString::fromLatin1(execution->digest().toHex());
                }
                if(r.kind=="occupancy"&&QString::fromUtf8(QJsonDocument(r.payload["resource"].toArray()).toJson(QJsonDocument::Compact))==receipt["endpointKey"].toString())exactEndpoint=true;
            }
            if(!controlReleaseReceiptMatchesReview(p["nodeReceipt"].toObject(),p)||!execution||!exactExecution||!exactEndpoint
                ||receipt["releaseId"]!=record.recordId||receipt["projectId"]!=record.projectId||receipt["commandId"]!=record.commandId
                ||!decodeControlCommand(recoveryCanonical(execution->command),&original)||!sameControlCommandIdentity(original,c)
                ||execution->sessionEpoch!=c.executionGeneration
                ||p["approvedBy"].toString().isEmpty()||p["approvedBy"]==p["requestedBy"])
                return fail(failure(DbErrorCode::InvalidData,"CONTROL_RELEASE_RECEIPT_REQUIRED"));
            auto released=releaseResources(m_impl->database,records.value());if(!released)return fail(released.error());
        }
    }
    if(!authorize())return fail(failure(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED"));
    auto written=writeRecovery(m_impl->database,record,expected);if(!written)return fail(written.error());
    auto event=commandAudit(*command.value(),record.kind=="execution"?"control.dispatch.evidence":"control.release",command.value()->status,
        record.kind=="release"?record.payload["auditActorId"].toString():command.value()->actor.actorId);
    if(record.kind=="release"){
        const auto actor=record.payload["auditActorId"]==record.payload["approvedBy"]?record.payload["approvedActor"].toObject():record.payload["requestedActor"].toObject();
        event.context.authzVersion=actor["authzVersion"].toString().toULongLong();event.context.sessionId=actor["sessionId"].toString();event.context.requestId=record.payload["auditRequestId"].toString();
    }
    event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context.reasonCode=record.kind=="execution"?"CONTROL_EXECUTION_EVIDENCE_PERSISTED":"CONTROL_RELEASE_EVIDENCE_PERSISTED";
    event.details.insert("operationId",record.recordId);event.details.insert("rowVersion",QString::number(record.rowVersion));
    const auto audit=appendAuditWithinTransaction(m_impl->database,event);if(!audit)return fail(audit.error());
    if(!authorize())return fail(failure(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED"));
    const auto committed=m_impl->commit();if(!committed)return R::failure(committed.error());return R::success(record);
}
DbResult<void> MySqlControlRepository::saveExecutionEvidence(const ControlCommand &c,const QJsonObject &request,std::function<bool()> authorize){
    ControlRecoveryRecord r;r.projectId=c.projectId;r.commandId=c.commandId;r.kind="execution";r.recordId=recoveryRecordId(u"execution",c.commandId);
    r.payload={{"request",request},{"executionSha256",request["executionSha256"]}};
    auto saved=saveRecoveryRecord(r,0,std::move(authorize));return saved?DbResult<void>::success():DbResult<void>::failure(saved.error());
}
