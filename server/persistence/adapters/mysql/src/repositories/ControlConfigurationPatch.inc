DbResult<std::optional<ControlConfigurationReceipt>> MySqlControlRepository::findPatchOperation(
    QStringView projectId,QStringView operationId,QStringView actorId)
{
    using Result=DbResult<std::optional<ControlConfigurationReceipt>>;
    const auto thread=m_impl->check();if(!thread)return Result::failure(thread.error());
    if(!isControlIdentifier(projectId)||!isControlIdentifier(operationId)||!isControlIdentifier(actorId))
        return Result::failure(failure(DbErrorCode::InvalidData,"CONTROL_OPERATION_QUERY_INVALID"));
    QSqlQuery q(m_impl->database);q.prepare("SELECT result_json FROM project_control_operations WHERE project_id=? AND operation_id=? AND actor_id=?");
    q.addBindValue(projectId.toString());q.addBindValue(operationId.toString());q.addBindValue(actorId.toString());
    if(!q.exec())return Result::failure(sqlFailure(q.lastError(),"CONTROL_OPERATION_READ_FAILED"));
    if(!q.next())return Result::success(std::nullopt);
    const auto bytes=q.value(0).toByteArray();ControlConfigurationReceipt receipt;
    if(bytes.size()>MaximumControlCommandBytes||!decodeControlConfigurationReceipt(QJsonDocument::fromJson(bytes).object(),&receipt)
        ||receipt.projectId!=projectId||receipt.operationId!=operationId)return Result::failure(failure(DbErrorCode::InvalidData,"CONTROL_PATCH_OPERATION_INVALID"));
    return Result::success(std::move(receipt));
}

DbResult<ControlConfigurationReceipt> MySqlControlRepository::patchDraft(const ControlConfigurationPatch &patch,
    QStringView actorId,std::function<bool()> authorize,std::function<bool(const ControlTarget &)> authorizeTarget)
{
    using Result=DbResult<ControlConfigurationReceipt>;
    const auto thread=m_impl->check();if(!thread)return Result::failure(thread.error());
    if(!validateControlConfigurationPatch(patch)||!isControlIdentifier(actorId)||!authorize||!authorizeTarget)
        return Result::failure(failure(DbErrorCode::InvalidData,"CONTROL_PATCH_INVALID"));
    const auto requestSha=controlConfigurationDigest({{"patch",controlConfigurationPatchToJson(patch)},{"actorId",actorId.toString()}});
    if(!m_impl->database.transaction())return Result::failure(sqlFailure(m_impl->database.lastError(),"CONTROL_BEGIN_FAILED"));
    const auto fail=[&](DbError error){m_impl->database.rollback();return Result::failure(std::move(error));};
    const auto reject=[&](DbErrorCode code,const char *reason){return fail(failure(code,QString::fromLatin1(reason)));};
    const auto locked=m_impl->lockProject(patch.projectId);if(!locked)return fail(locked.error());
    QSqlQuery q(m_impl->database);
    q.prepare("SELECT actor_id,request_sha256,result_json FROM project_control_operations WHERE project_id=? AND operation_id=?");
    q.addBindValue(patch.projectId);q.addBindValue(patch.operationId);
    if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_OPERATION_READ_FAILED"));
    if(q.next()){
        if(q.value(0).toString()!=actorId||q.value(1).toByteArray()!=requestSha)return reject(DbErrorCode::Conflict,"CONTROL_OPERATION_CONTENT_CONFLICT");
        ControlConfigurationReceipt receipt;
        if(!decodeControlConfigurationReceipt(QJsonDocument::fromJson(q.value(2).toByteArray()).object(),&receipt))return reject(DbErrorCode::InvalidData,"CONTROL_PATCH_OPERATION_INVALID");
        if(!authorize())return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");
        m_impl->database.rollback();return Result::success(std::move(receipt));
    }
    q.finish();q.prepare("SELECT r.revision_status,r.row_version,r.based_on_revision_id,p.active_revision_id,p.project_status FROM project_revisions r JOIN projects p ON p.project_id=r.project_id WHERE r.project_id=? AND r.revision_id=? FOR UPDATE");
    q.addBindValue(patch.projectId);q.addBindValue(patch.revisionId);
    if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_REVISION_LOCK_FAILED"));
    if(!q.next())return reject(DbErrorCode::NotFound,"CONTROL_REVISION_NOT_FOUND");
    if(q.value(0).toString()!="draft"||q.value(1).toULongLong()!=patch.expectedRevisionRowVersion
        ||q.value(2).toString()!=q.value(3).toString()||(q.value(4).toString()!="active"&&q.value(4).toString()!="pending_activation"))return reject(DbErrorCode::Conflict,"CONTROL_REVISION_CONFLICT");
    q.finish();q.prepare("SELECT row_version,targets_json FROM project_control_targets WHERE revision_id=? FOR UPDATE");q.addBindValue(patch.revisionId);
    if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_TARGET_READ_FAILED"));
    const bool exists=q.next();const quint64 oldVersion=exists?q.value(0).toULongLong():0;
    if(oldVersion!=patch.expectedRowVersion)return reject(DbErrorCode::Conflict,"CONTROL_TARGET_CAS_CONFLICT");
    const auto oldBytes=exists?q.value(1).toByteArray():QByteArray{};
    q.finish();
    ControlTargetSet metadata;metadata.schemaVersion=2;metadata.projectId=patch.projectId;metadata.revisionId=patch.revisionId;
    metadata.rowVersion=oldVersion+1;metadata.revisionRowVersion=patch.expectedRevisionRowVersion+1;
    // Convert legacy JSON within this same locked transaction. No live revision
    // changes, and a failed patch leaves both the legacy row and receipts intact.
    if(exists&&!QJsonDocument::fromJson(oldBytes).object().contains("itemStorageVersion")){
        ControlTargetSet legacy;if(!decodeControlTargetSet(oldBytes,&legacy)||legacy.projectId!=patch.projectId||legacy.revisionId!=patch.revisionId||legacy.rowVersion!=oldVersion)return reject(DbErrorCode::InvalidData,"CONTROL_TARGETS_CORRUPT");
        legacy.schemaVersion=2;if(!writeControlConfigurationItems(m_impl->database,legacy))return reject(DbErrorCode::Unavailable,"CONTROL_ITEMS_MIGRATION_FAILED");
    }else if(!exists){
        q.prepare("INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,?,?)");q.addBindValue(patch.revisionId);q.addBindValue(QVariant::fromValue(metadata.rowVersion));q.addBindValue(controlConfigurationHeader(metadata));
        if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_TARGET_WRITE_FAILED"));
    }
    auto beforeIndex=readControlConfigurationIndex(m_impl->database,patch.revisionId);
    if(!beforeIndex)return reject(DbErrorCode::InvalidData,"CONTROL_TARGET_INDEX_INVALID");
    if(exists&&QJsonDocument::fromJson(oldBytes).object().contains("itemStorageVersion")){
        auto header=QJsonDocument::fromJson(oldBytes).object();const auto original=header;
        const auto digest=header.take("contentSha256").toString().toLatin1();
        const auto storageVersion=header.take("itemStorageVersion");
        const auto targetCount=header.take("targetCount"),sceneCount=header.take("sceneCount");
        ControlTargetSet prior;
        if((storageVersion!=1&&storageVersion!=2)||targetCount!=beforeIndex->targetCount||sceneCount!=beforeIndex->sceneCount
            ||header.contains("scenes")||!header["targets"].isArray()||!header["targets"].toArray().isEmpty()
            ||!decodeControlTargetSet(QJsonDocument(header).toJson(QJsonDocument::Compact),&prior)
            ||prior.schemaVersion!=2||prior.projectId!=patch.projectId||prior.revisionId!=patch.revisionId||prior.rowVersion!=oldVersion)
            return reject(DbErrorCode::InvalidData,"CONTROL_TARGETS_CORRUPT");
        if(storageVersion==1){if(!decodeStoredControlTargets(m_impl->database,oldBytes,&prior))return reject(DbErrorCode::InvalidData,"CONTROL_TARGETS_CORRUPT");}
        else{auto manifestHeader=original;manifestHeader.remove("contentSha256");
            if(digest!=controlConfigurationDigest({{"header",manifestHeader},{"items",beforeIndex->manifest}}))return reject(DbErrorCode::InvalidData,"CONTROL_TARGETS_CORRUPT");}
    }
    QMap<QString,QJsonObject> scenes;QHash<QString,qint64> sceneOrdinals,targetOrdinals;
    for(const auto &entry:beforeIndex->manifest){const auto row=entry.toArray();(row[0]=="scene"?sceneOrdinals:targetOrdinals).insert(row[1].toString(),qint64(row[3].toDouble()));}
    QSet<QString> requiredTargets;
    q.prepare("SELECT item_id,record_json,record_sha256 FROM project_control_items WHERE revision_id=? AND item_kind='scene' ORDER BY item_ordinal LIMIT 101");q.addBindValue(patch.revisionId);
    if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_SCENE_READ_FAILED"));
    while(q.next()){
        const auto bytes=q.value(1).toByteArray();const auto scene=QJsonDocument::fromJson(bytes).object();
        if(bytes.size()>MaximumControlCommandBytes||scene["sceneId"].toString()!=q.value(0).toString()||controlConfigurationDigest(scene)!=q.value(2).toByteArray())return reject(DbErrorCode::InvalidData,"CONTROL_SCENE_ITEM_CORRUPT");
        scenes.insert(q.value(0).toString(),scene);
        for(const auto &step:scene["steps"].toArray())requiredTargets.insert(step.toObject()["targetId"].toString());
    }
    if(q.lastError().isValid())return fail(sqlFailure(q.lastError(),"CONTROL_SCENE_READ_FAILED"));
    const auto previousScenes=scenes;
    for(const auto &id:patch.removeSceneIds)if(!scenes.remove(id))return reject(DbErrorCode::NotFound,"CONTROL_SCENE_NOT_FOUND");
    for(const auto &entry:patch.upsertScenes){const auto scene=entry.toObject();scenes.insert(scene["sceneId"].toString(),scene);for(const auto &step:scene["steps"].toArray())requiredTargets.insert(step.toObject()["targetId"].toString());}
    for(const auto &target:patch.upsertTargets)requiredTargets.insert(target.targetId);
    for(const auto &id:patch.removeTargetIds)requiredTargets.insert(id);
    // Only referenced or changed targets are read (at most 3,300 for old and new
    // scene manifests plus this patch); untouched target JSON is not fetched.
    QMap<QString,ControlTarget> targets;const auto ids=requiredTargets.values();
    for(qsizetype begin=0;begin<ids.size();begin+=100){
        QStringList placeholders;const auto end=std::min(begin+100,ids.size());for(auto i=begin;i<end;++i)placeholders.append("?");
        q.prepare("SELECT item_id,record_json,record_sha256 FROM project_control_items WHERE revision_id=? AND item_kind='target' AND item_id IN ("+placeholders.join(',')+")");q.addBindValue(patch.revisionId);for(auto i=begin;i<end;++i)q.addBindValue(ids[i]);
        if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_TARGET_READ_FAILED"));
        while(q.next()){const auto bytes=q.value(1).toByteArray();const auto row=QJsonDocument::fromJson(bytes).object();ControlTarget target;
            if(bytes.size()>MaximumControlCommandBytes||!decodeControlTarget(row,&target)||target.targetId!=q.value(0).toString()||target.configRevision!=patch.revisionId||controlConfigurationDigest(row)!=q.value(2).toByteArray())return reject(DbErrorCode::InvalidData,"CONTROL_TARGET_ITEM_CORRUPT");
            if(!authorizeTarget(target))return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");targets.insert(target.targetId,target);}
        if(q.lastError().isValid())return fail(sqlFailure(q.lastError(),"CONTROL_TARGET_READ_FAILED"));
    }
    const auto previousTargets=targets;
    ControlTargetSet priorValidation=metadata;for(const auto &target:previousTargets)priorValidation.targets.append(target);
    QJsonArray priorScenes;for(const auto &scene:previousScenes)priorScenes.append(scene);
    auto priorCandidate=controlTargetSetToJson(priorValidation);priorCandidate["scenes"]=priorScenes;
    if(!decodeControlTargetSet(QJsonDocument(priorCandidate).toJson(QJsonDocument::Compact),&priorValidation))return reject(DbErrorCode::InvalidData,"CONTROL_SCENE_ITEM_CORRUPT");
    for(const auto &id:patch.removeTargetIds)if(!targets.remove(id))return reject(DbErrorCode::NotFound,"CONTROL_TARGET_NOT_FOUND");
    for(const auto &target:patch.upsertTargets){if(!authorizeTarget(target))return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");targets.insert(target.targetId,target);}
    QJsonArray sceneValues;for(const auto &scene:scenes)sceneValues.append(scene);
    ControlTargetSet validation=metadata;for(const auto &target:targets)validation.targets.append(target);
    auto candidate=controlTargetSetToJson(validation);candidate["scenes"]=sceneValues;
    if(!decodeControlTargetSet(QJsonDocument(candidate).toJson(QJsonDocument::Compact),&validation))return reject(DbErrorCode::InvalidData,"CONTROL_PATCH_REFERENCES_INVALID");
    const auto references=validateControlReferences(m_impl->database,validation);if(!references)return fail(references.error());
    if(!authorize())return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");
    const auto erase=[&](const QString &kind,const QStringList &removed){for(const auto &id:removed){q.prepare("DELETE FROM project_control_items WHERE revision_id=? AND item_kind=? AND item_id=?");q.addBindValue(patch.revisionId);q.addBindValue(kind);q.addBindValue(id);if(!q.exec()||q.numRowsAffected()!=1)return false;}return true;};
    if(!erase("scene",patch.removeSceneIds)||!erase("target",patch.removeTargetIds))return reject(DbErrorCode::Unavailable,"CONTROL_ITEMS_DELETE_FAILED");
    const auto write=[&](const QString &kind,const QJsonObject &row)->bool{
        const auto id=row[kind=="target"?"targetId":"sceneId"].toString();auto &ordinals=kind=="target"?targetOrdinals:sceneOrdinals;
        auto &last=kind=="target"?beforeIndex->targetOrdinal:beforeIndex->sceneOrdinal;
        const auto ordinal=ordinals.contains(id)?ordinals.value(id):++last;
        if(ordinal>=2147483647)return false;
        q.prepare("INSERT INTO project_control_items(revision_id,item_kind,item_id,equipment_id,item_ordinal,record_json,record_sha256) VALUES(?,?,?,?,?,?,?) ON DUPLICATE KEY UPDATE equipment_id=VALUES(equipment_id),record_json=VALUES(record_json),record_sha256=VALUES(record_sha256)");
        q.addBindValue(patch.revisionId);q.addBindValue(kind);q.addBindValue(id);q.addBindValue(kind=="target"?row["equipmentId"].toString():QStringLiteral(""));q.addBindValue(ordinal);
        q.addBindValue(QJsonDocument(row).toJson(QJsonDocument::Compact));q.addBindValue(controlConfigurationDigest(row));return q.exec();
    };
    for(const auto &target:patch.upsertTargets)if(!write("target",controlTargetToJson(target)))return reject(DbErrorCode::Unavailable,"CONTROL_TARGET_ITEM_WRITE_FAILED");
    for(const auto &scene:patch.upsertScenes)if(!write("scene",scene.toObject()))return reject(DbErrorCode::Unavailable,"CONTROL_SCENE_ITEM_WRITE_FAILED");
    const auto index=readControlConfigurationIndex(m_impl->database,patch.revisionId);if(!index)return reject(DbErrorCode::CapacityExceeded,"CONTROL_CONFIGURATION_CAPACITY_EXCEEDED");
    const auto header=controlConfigurationHeader(metadata,*index);
    q.prepare("UPDATE project_control_targets SET row_version=?,targets_json=? WHERE revision_id=? AND row_version=?");q.addBindValue(QVariant::fromValue(metadata.rowVersion));q.addBindValue(header);q.addBindValue(patch.revisionId);q.addBindValue(QVariant::fromValue(exists?oldVersion:metadata.rowVersion));
    if(!q.exec()||q.numRowsAffected()!=1)return reject(DbErrorCode::Conflict,"CONTROL_TARGET_CAS_CONFLICT");
    q.prepare("UPDATE project_revisions SET row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND row_version=?");q.addBindValue(patch.revisionId);q.addBindValue(QVariant::fromValue(patch.expectedRevisionRowVersion));
    if(!q.exec()||q.numRowsAffected()!=1)return reject(DbErrorCode::Conflict,"CONTROL_REVISION_CONFLICT");
    ControlConfigurationReceipt receipt;receipt.projectId=patch.projectId;receipt.revisionId=patch.revisionId;receipt.operationId=patch.operationId;
    receipt.rowVersion=metadata.rowVersion;receipt.revisionRowVersion=metadata.revisionRowVersion;receipt.targetCount=index->targetCount;receipt.sceneCount=index->sceneCount;receipt.equipmentCount=index->equipmentCount;
    receipt.changedTargetIds=patch.removeTargetIds;for(const auto &target:patch.upsertTargets)receipt.changedTargetIds.append(target.targetId);
    receipt.changedSceneIds=patch.removeSceneIds;for(const auto &scene:patch.upsertScenes)receipt.changedSceneIds.append(scene.toObject()["sceneId"].toString());
    receipt.configurationSha256=QJsonDocument::fromJson(header).object()["contentSha256"].toString().toLatin1();
    if(!validateControlConfigurationReceipt(receipt))return reject(DbErrorCode::InvalidData,"CONTROL_PATCH_RECEIPT_INVALID");
    q.prepare("INSERT INTO project_control_operations(project_id,operation_id,revision_id,actor_id,request_sha256,result_json) VALUES(?,?,?,?,?,?)");
    q.addBindValue(patch.projectId);q.addBindValue(patch.operationId);q.addBindValue(patch.revisionId);q.addBindValue(actorId.toString());q.addBindValue(requestSha);q.addBindValue(QJsonDocument(controlConfigurationReceiptToJson(receipt)).toJson(QJsonDocument::Compact));
    if(!q.exec())return fail(sqlFailure(q.lastError(),"CONTROL_OPERATION_WRITE_FAILED"));
    identity::audit::AuditEvent audit;audit.projectId=patch.projectId;audit.actorId=actorId.toString();audit.action="control.target.save";audit.subjectType="project";audit.subjectId=patch.projectId;audit.moduleId="control";audit.outcome="success";audit.occurredAtUtc=QDateTime::currentDateTimeUtc();audit.context=patch.auditContext;audit.context.configRevision=patch.revisionId;audit.context.taskId=patch.operationId;audit.context.sourceId="control.repository";audit.context.reasonCode="CONTROL_PATCH_SAVED";
    audit.details={{"operationId",patch.operationId},{"rowVersion",QString::number(receipt.rowVersion)},{"afterDigest",QString::fromLatin1(receipt.configurationSha256)},{"changesDigest",QString::fromLatin1(requestSha)}};
    const auto audited=appendAuditWithinTransaction(m_impl->database,audit);if(!audited)return fail(audited.error());
    if(!authorize())return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");
    for(const auto &target:targets)if(!authorizeTarget(target))return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");
    for(const auto &target:previousTargets)if(!authorizeTarget(target))return reject(DbErrorCode::PermissionDenied,"CONTROL_AUTHORIZATION_REVOKED");
    const auto committed=m_impl->commit();if(!committed)return Result::failure(committed.error());return Result::success(std::move(receipt));
}
