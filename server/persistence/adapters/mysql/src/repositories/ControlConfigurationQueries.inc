// Included after MySqlControlRepository::Impl: keeps the connection private and
// thread-bound while sharing the existing project lock and error translation.
DbResult<std::optional<ControlTarget>> MySqlControlRepository::findPublishedTarget(
    QStringView projectId, QStringView targetId)
{
    using Result = DbResult<std::optional<ControlTarget>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId) || !isControlIdentifier(targetId))
        return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGET_QUERY_INVALID"));
    QSqlQuery query(m_impl->database);
    query.prepare("SELECT t.targets_json,r.revision_id,i.record_json,i.record_sha256,i.equipment_id "
        "FROM projects p JOIN project_revisions r ON r.revision_id=p.active_revision_id AND r.project_id=p.project_id "
        "JOIN project_control_targets t ON t.revision_id=r.revision_id "
        "LEFT JOIN project_control_items i ON i.revision_id=r.revision_id AND i.item_kind='target' AND i.item_id=? "
        "WHERE p.project_id=? AND p.project_status='active' AND r.revision_status='published'");
    query.addBindValue(targetId.toString()); query.addBindValue(projectId.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), "CONTROL_TARGET_READ_FAILED"));
    if (!query.next()) return Result::success(std::nullopt);
    const auto header = QJsonDocument::fromJson(query.value(0).toByteArray()).object();
    if (!header.contains("itemStorageVersion")) {
        control::ControlTargetSet set;
        if (!decodeControlTargetSet(query.value(0).toByteArray(), &set)
            || set.projectId != projectId || set.revisionId != query.value(1).toString())
            return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGETS_CORRUPT"));
        for (const auto &target : set.targets) if (target.targetId == targetId) return Result::success(target);
        return Result::success(std::nullopt);
    }
    if (header["schemaVersion"] != 2 || (header["itemStorageVersion"] != 1 && header["itemStorageVersion"] != 2)
        || header["projectId"].toString() != projectId || header["revisionId"] != query.value(1).toString())
        return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGETS_CORRUPT"));
    if (query.value(2).isNull()) return Result::success(std::nullopt);
    const auto bytes = query.value(2).toByteArray();
    const auto value = QJsonDocument::fromJson(bytes).object();
    ControlTarget target;
    if (bytes.size() > MaximumControlCommandBytes || !decodeControlTarget(value, &target)
        || target.targetId != targetId || target.configRevision != query.value(1).toString()
        || target.equipmentId != query.value(4).toString()
        || controlConfigurationDigest(value) != query.value(3).toByteArray())
        return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGET_ITEM_CORRUPT"));
    return Result::success(std::move(target));
}

DbResult<ControlTargetPage> MySqlControlRepository::targetPage(QStringView projectId,
    QStringView revisionId, QStringView equipmentId, QStringView afterTargetId,
    quint64 expectedSetVersion, int limit, std::function<bool(const ControlTarget &)> visible)
{
    using Result = DbResult<ControlTargetPage>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!visible || !isControlIdentifier(projectId) || (!revisionId.isEmpty() && !isControlIdentifier(revisionId))
        || (!equipmentId.isEmpty() && !isControlIdentifier(equipmentId))
        || (!afterTargetId.isEmpty() && (!isControlIdentifier(afterTargetId) || !expectedSetVersion))
        || limit < 1 || limit > 100)
        return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGET_PAGE_INVALID"));
    // One consistent snapshot for the header and all filtered chunks. A changing
    // revision is never combined with items from a later save.
    if (!m_impl->database.transaction())
        return Result::failure(sqlFailure(m_impl->database.lastError(), "CONTROL_BEGIN_FAILED"));
    struct ReadTransaction { QSqlDatabase &db; ~ReadTransaction() { db.rollback(); } } transaction{m_impl->database};
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral("SELECT t.targets_json,COALESCE(t.row_version,0),r.row_version,r.revision_id "
        "FROM project_revisions r JOIN projects p ON p.project_id=r.project_id "
        "LEFT JOIN project_control_targets t ON t.revision_id=r.revision_id WHERE r.project_id=?")
        + (revisionId.isEmpty() ? QStringLiteral(" AND p.active_revision_id=r.revision_id AND p.project_status='active' AND r.revision_status='published'") : QStringLiteral(" AND r.revision_id=?")));
    query.addBindValue(projectId.toString()); if (!revisionId.isEmpty()) query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), "CONTROL_TARGET_READ_FAILED"));
    if (!query.next()) return Result::failure(failure(DbErrorCode::NotFound, "CONTROL_TARGETS_NOT_FOUND"));
    ControlTargetPage page{projectId.toString(),query.value(3).toString(),query.value(1).toULongLong(),query.value(2).toULongLong(),{}, {}};
    if (expectedSetVersion && page.rowVersion != expectedSetVersion)
        return Result::failure(failure(DbErrorCode::Conflict, "CONTROL_TARGET_PAGE_CHANGED"));
    if (!page.rowVersion) return Result::success(std::move(page));
    const auto bytes = query.value(0).toByteArray();
    const auto header = QJsonDocument::fromJson(bytes).object();
    const auto append = [&](const ControlTarget &target) {
        if ((!equipmentId.isEmpty() && target.equipmentId != equipmentId) || target.targetId <= afterTargetId || !visible(target)) return true;
        if (page.targets.size() == limit) { page.nextAfter = page.targets.last().targetId; return false; }
        page.targets.append(target); return true;
    };
    if (!header.contains("itemStorageVersion")) {
        ControlTargetSet set;
        if (!decodeControlTargetSet(bytes, &set) || set.projectId != projectId || set.revisionId != page.revisionId || set.rowVersion != page.rowVersion)
            return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGETS_CORRUPT"));
        std::sort(set.targets.begin(),set.targets.end(),[](const auto &a,const auto &b){ return a.targetId < b.targetId; });
        for (const auto &target : set.targets) if (!append(target)) break;
        return Result::success(std::move(page));
    }
    if (header["schemaVersion"] != 2 || (header["itemStorageVersion"] != 1 && header["itemStorageVersion"] != 2)
        || header["projectId"].toString() != projectId || header["revisionId"].toString() != page.revisionId
        || header["rowVersion"].toString() != QString::number(page.rowVersion))
        return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGETS_CORRUPT"));
    QString after = afterTargetId.toString();
    int scanned = 0;
    while (scanned <= MaximumDeviceOperationTargets) {
        query.finish();
        query.prepare(QStringLiteral("SELECT item_id,equipment_id,record_json,record_sha256 FROM project_control_items "
            "WHERE revision_id=? AND item_kind='target' AND item_id>?")
            + (equipmentId.isEmpty() ? QString{} : QStringLiteral(" AND equipment_id=?")) + " ORDER BY item_id LIMIT 100");
        query.addBindValue(page.revisionId); query.addBindValue(after.isEmpty() ? QStringLiteral("") : after);
        if (!equipmentId.isEmpty()) query.addBindValue(equipmentId.toString());
        if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), "CONTROL_TARGET_PAGE_FAILED"));
        int count = 0;
        while (query.next()) {
            ++count;
            if (++scanned > MaximumDeviceOperationTargets) return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGET_CAPACITY_EXCEEDED"));
            const auto record = query.value(2).toByteArray();
            const auto value = QJsonDocument::fromJson(record).object();
            ControlTarget target;
            if (record.size() > MaximumControlCommandBytes || !decodeControlTarget(value, &target)
                || target.targetId != query.value(0).toString() || target.equipmentId != query.value(1).toString()
                || target.configRevision != page.revisionId || controlConfigurationDigest(value) != query.value(3).toByteArray())
                return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGET_ITEM_CORRUPT"));
            after = target.targetId;
            if (!append(target)) return Result::success(std::move(page));
        }
        if (query.lastError().isValid()) return Result::failure(sqlFailure(query.lastError(), "CONTROL_TARGET_PAGE_FAILED"));
        if (count < 100) return Result::success(std::move(page));
    }
    return Result::failure(failure(DbErrorCode::InvalidData, "CONTROL_TARGET_CAPACITY_EXCEEDED"));
}
