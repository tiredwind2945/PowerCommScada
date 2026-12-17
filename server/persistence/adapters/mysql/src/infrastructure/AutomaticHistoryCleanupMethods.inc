// Included in the repository translation unit so manual and automatic cleanup
// use the same derived-history deletion and retention-head update.
namespace {
namespace hs = history_retention_storage;
constexpr int AutomaticPointBudget = 16;
// A partial prefix used to wait for the next full point sweep. Revisit it
// immediately, but yield at each persisted row quantum so one hot point
// cannot hold the cursor indefinitely. No safety or per-batch limit changes.
constexpr quint64 AutomaticHotPointQuantumRows = 16000;

bool automaticQuery(QSqlQuery &query, const QString &sql, const QVariantList &values = {})
{
    query.prepare(sql);
    for (const auto &value : values) query.addBindValue(value);
    return query.exec();
}

DbResult<QString> nextAutomaticPoint(QSqlDatabase &db, const QString &project, const QString &after)
{
    using R = DbResult<QString>;
    // Both point/time indexes can seek to the next distinct point without
    // scanning all samples of the last one. Historical-only points participate.
    static const QStringList queries{
        QStringLiteral("SELECT point_id FROM history_samples FORCE INDEX (ix_history_samples_point_time) "
            "WHERE project_id=? AND point_id>? ORDER BY point_id LIMIT 1"),
        QStringLiteral("SELECT point_id FROM calculated_history_samples FORCE INDEX (ix_calculated_history_point_time) "
            "WHERE project_id=? AND point_id>? ORDER BY point_id LIMIT 1")
    };
    QString next;
    for (const auto &sql : queries) {
        QSqlQuery query(db);
        if (!automaticQuery(query, sql, {project,after}))
            return R::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_CURSOR_UNAVAILABLE"));
        if (query.next()) {
            const auto candidate = query.value(0).toString();
            if (!event_storage::id(candidate))
                return R::failure(error(DbErrorCode::InvalidData,"HISTORY_AUTO_POINT_INVALID"));
            if (next.isEmpty() || candidate < next) next = candidate;
        }
    }
    return R::success(next);
}
}

Result MySqlRetentionTaskRepository::automaticCleanup(QStringView batchId, bool reconcile)
{
    if (!m_impl->owner.verifyAccess(u"automatic-history-cleanup") || !event_storage::id(batchId))
        return Result::failure(error(DbErrorCode::InvalidData,"HISTORY_AUTO_BATCH_INVALID"));
    auto &db = m_impl->db;
    const auto status = [](QString state, QString reason = {}) {
        return QJsonObject{{"state",state},{"reason",reason}};
    };
    if (reconcile) {
        // The original connection may still be processing COMMIT. Take its
        // advisory mutex before treating an absent receipt as a rollback.
        history_retention::CaptureLease reconciliation(db);
        const auto acquired = reconciliation.acquire(false);
        if (!acquired) return Result::failure(acquired.error());
        QSqlQuery receipt(db);
        if (!automaticQuery(receipt, QStringLiteral(
            "SELECT 1 FROM history_automatic_cleanup WHERE last_batch_id=? "
            "UNION ALL SELECT 1 FROM iam_administration_audit WHERE audit_id IN (?,?) LIMIT 1"),
            {batchId.toString(),batchId.toString(),identity::audit::AuditRetention::receiptId(batchId.toString())}))
            return Result::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_RECEIPT_UNAVAILABLE"));
        const bool found = receipt.next();
        if (receipt.lastError().isValid())
            return Result::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_RECEIPT_UNAVAILABLE"));
        return Result::success(status(found ? "committed" : "absent"));
    }

    QSqlQuery active(db);
    if (!active.exec(QStringLiteral("SELECT project_id FROM history_automatic_cleanup WHERE enabled=1 LIMIT 2")))
        return Result::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_SETTINGS_UNAVAILABLE"));
    if (!active.next()) return Result::success(status("disabled"));
    const auto project = active.value(0).toString();
    if (active.next()) return Result::success(status("blocked","HISTORY_AUTO_MULTIPLE_ACTIVE_PROJECTS"));
    active.finish();

    history_retention::CaptureLease lease(db);
    const auto acquired = lease.acquire(false);
    if (!acquired) {
        if (acquired.error().code == DbErrorCode::Conflict)
            return Result::success(status("blocked",acquired.error().diagnosticCode));
        return Result::failure(acquired.error());
    }
    if (!db.transaction())
        return Result::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_BEGIN_FAILED"));
    const auto fail = [&](DbError failure) {
        if (!db.rollback()) db.close();
        return Result::failure(std::move(failure));
    };
    const auto stop = [&](QJsonObject result) {
        if (!db.rollback()) {
            db.close();
            return Result::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_ROLLBACK_FAILED"));
        }
        return Result::success(std::move(result));
    };
    QDeadlineTimer budget(history::RetentionTaskBudget::SqlMilliseconds);
    const auto guard = history_retention::lockGuard(db);
    if (!guard) return fail(guard.error());
    // Match the project-before-revision/grant order used by publishers.
    QSqlQuery current(db);
    if (!automaticQuery(current,QStringLiteral(
        "SELECT active_revision_id FROM projects WHERE project_id=? AND project_status='active' FOR SHARE"),
        {project}))
        return fail(error(DbErrorCode::Unavailable,"HISTORY_AUTO_SETTINGS_UNAVAILABLE"));
    if (!current.next()) return stop(status("blocked","HISTORY_AUTO_REVISION_CHANGED"));
    const auto activeRevision = current.value(0).toString();
    current.finish();
    QSqlQuery settings(db);
    if (!automaticQuery(settings, QStringLiteral(
        "SELECT a.revision_id,a.authorized_by,a.retention_days,a.cursor_point_id,a.last_success_at, "
        "a.last_batch_id,(a.next_eligible_at>UTC_TIMESTAMP(6)),UTC_TIMESTAMP(6),a.deleted_rows "
        "FROM history_automatic_cleanup a JOIN project_revisions r "
        "ON r.revision_id=a.revision_id AND r.project_id=a.project_id "
        "WHERE a.project_id=? AND a.enabled=1 AND r.revision_status='published' AND r.revision_id=? FOR UPDATE"),
        {project,activeRevision}))
        return fail(error(DbErrorCode::Unavailable,"HISTORY_AUTO_SETTINGS_UNAVAILABLE"));
    if (!settings.next()) return stop(status("blocked","HISTORY_AUTO_REVISION_CHANGED"));
    const auto revision = settings.value(0).toString(), actor = settings.value(1).toString();
    const auto days = settings.value(2).toUInt();
    auto cursor = settings.value(3).toString();
    auto lastSuccess = settings.value(4).toDateTime();
    lastSuccess.setTimeZone(QTimeZone::UTC);
    const bool replay = settings.value(5).toString() == batchId;
    const bool tooEarly = settings.value(6).toBool();
    auto now = settings.value(7).toDateTime();
    now.setTimeZone(QTimeZone::UTC);
    const auto deletedBeforeBatch = settings.value(8).toULongLong();
    settings.finish();
    auto report = status("idle");
    report["lastSuccessAt"] = lastSuccess.isValid() ? lastSuccess.toString(Qt::ISODateWithMs) : QString{};
    if (replay || tooEarly) return stop(report);
    if (!now.isValid() || days < 1 || days > 36500)
        return fail(error(DbErrorCode::InvalidData,"HISTORY_AUTO_SETTINGS_INVALID"));
    const auto authorized = automatic_history::qualifiedActor(db,project,actor);
    if (!authorized) {
        if (authorized.error().code == DbErrorCode::PermissionDenied) {
            report["state"]="blocked";
            report["reason"]=authorized.error().diagnosticCode;
            return stop(report);
        }
        return fail(authorized.error());
    }

    const auto deadline = now.addDays(-qint64(days));
    const realtime::UtcInstant cutoff{deadline.toSecsSinceEpoch(),quint32(deadline.time().msec()*1000000)};
    qsizetype deleted = 0, totalBytes = 0;
    qint64 oldestAge = 0;
    QString blocker;
    int visited = 0;
    bool completedSweep = false;
    bool sharedDependenciesChecked = false;
    QCryptographicHash proof(QCryptographicHash::Sha256);
    while (visited < AutomaticPointBudget && deleted < history::RetentionTaskBudget::ChunkRows) {
        if (budget.hasExpired()) return fail(error(DbErrorCode::Timeout,"HISTORY_AUTO_SQL_BUDGET"));
        const auto next = nextAutomaticPoint(db,project,cursor);
        if (!next) return fail(next.error());
        if (next.value().isEmpty()) {
            cursor = QStringLiteral("");
            completedSweep = true;
            break;
        }
        const auto previousCursor = cursor;
        cursor = next.value();
        ++visited;
        const history::HistoryRetentionKey key{project,cursor,"history"};
        const auto head = hs::head(db,key,days);
        if (!head) return fail(head.error());
        const auto from = head.value().retainedFrom.value_or(realtime::UtcInstant{std::numeric_limits<qint64>::min(),0});
        if (!hs::before(from,cutoff)) continue;
        auto candidates = hs::candidates(db,key,cutoff,
            history::RetentionTaskBudget::ChunkBytes-totalBytes,history::RetentionTaskBudget::ChunkRows-deleted);
        if (!candidates) return fail(candidates.error());
        auto rows = candidates.takeValue();
        if (rows.isEmpty()) continue;
        const auto recordOverdue = [&](realtime::UtcInstant oldest) {
            oldestAge = qMax(oldestAge,qint64(qMin(quint64(std::numeric_limits<qint64>::max()),
                quint64(cutoff.seconds) - quint64(oldest.seconds))));
        };
        if (!sharedDependenciesChecked) {
            const auto dependencies = hs::blockers(db,key,false);
            if (!dependencies) return fail(dependencies.error());
            if (!dependencies.value().isEmpty()) {
                report["state"]="blocked";
                report["reason"]=dependencies.value().first();
                recordOverdue(rows.first().received);
                report["overdueSeconds"]=QString::number(oldestAge);
                return stop(report);
            }
            sharedDependenciesChecked = true;
        }
        qsizetype count = 0, bytes = 0;
        for (const auto &row : rows) {
            if (deleted + count >= history::RetentionTaskBudget::ChunkRows
                || totalBytes + bytes + row.bytes.size() > history::RetentionTaskBudget::ChunkBytes)
                break;
            bytes += row.bytes.size();
            ++count;
        }
        // Keep the function's one-row lookahead. A partial timestamp group
        // cannot be deleted or moved behind the retainedFrom boundary.
        while (count > 0 && count < rows.size() && !hs::before(rows[count-1].received, rows[count].received)) {
            --count;
            bytes -= rows[count].bytes.size();
        }
        if (!count) {
            recordOverdue(rows.first().received);
            if (deleted) {
                cursor = previousCursor;
                break;
            }
            blocker = QStringLiteral("HISTORY_AUTO_TIMESTAMP_BUDGET");
            continue;
        }
        const auto through = count < rows.size() ? rows[count].received : cutoff;
        const Target target{"history",project,cursor,{},{}};
        const auto pins = rt::pinsAndTasks(db,target,rt::at(from),rt::at(through));
        if (!pins) return fail(pins.error());
        const auto producer = rt::producerProtection(db,target,through);
        if (!producer) return fail(producer.error());
        if (!pins.value().isEmpty() || !producer.value().isEmpty()) {
            recordOverdue(rows.first().received);
            blocker = pins.value().isEmpty() ? producer.value().first() : pins.value().first();
            continue;
        }
        const bool remaining = count < rows.size();
        if (remaining) recordOverdue(rows[count].received);
        rows.resize(count);
        const auto committed = finishDerived(db,key,head.value().rowVersion,through,rows,days);
        if (!committed) return fail(committed.error());
        proof.addData(cursor.toUtf8());
        proof.addData(QByteArrayView("\n",1));
        proof.addData(hs::digest(rows).toLatin1());
        const auto beforePoint = deletedBeforeBatch + quint64(deleted);
        deleted += count;
        totalBytes += bytes;
        if (remaining) {
            const auto afterPoint = deletedBeforeBatch + quint64(deleted);
            if (beforePoint / AutomaticHotPointQuantumRows == afterPoint / AutomaticHotPointQuantumRows)
                cursor = previousCursor;
            break;
        }
    }

    if (deleted) {
        const auto latest = automatic_history::qualifiedActor(db,project,actor);
        if (!latest) return fail(latest.error());
        if (latest.value() != authorized.value()) return fail(automatic_history::denied());
        // Use the database UTC clock used to compute the initial cutoff.
        QSqlQuery clock(db);
        if (!clock.exec(QStringLiteral("SELECT UTC_TIMESTAMP(6)")) || !clock.next())
            return fail(error(DbErrorCode::Unavailable,"HISTORY_AUTO_CLOCK_UNAVAILABLE"));
        auto latestNow = clock.value(0).toDateTime();
        latestNow.setTimeZone(QTimeZone::UTC);
        if (!latestNow.isValid() || latestNow < now)
            return fail(error(DbErrorCode::Conflict,"HISTORY_AUTO_CLOCK_REVERSED"));
        identity::audit::AuditEvent event;
        event.projectId=project;
        event.actorId=QStringLiteral("system:history-retention");
        event.action=QStringLiteral("history.retention.automatic.commit");
        event.subjectType=QStringLiteral("project");
        event.subjectId=project;
        event.outcome=QStringLiteral("success");
        event.moduleId=QStringLiteral("history");
        event.occurredAtUtc=latestNow;
        event.details={{"count",int(deleted)},{"afterDigest",QString::fromLatin1(proof.result().toHex())}};
        event.context.configRevision=revision;
        event.context.sourceId=QStringLiteral("history.automatic");
        event.context.authzVersion=latest.value();
        identity::audit::PreparedAuditEvent prepared;
        if (!identity::audit::AuditWriter::prepare(event,&prepared,nullptr,batchId.toString()))
            return fail(error(DbErrorCode::InvalidData,"HISTORY_AUTO_AUDIT_INVALID"));
        const auto audit = appendPreparedAuditWithinTransaction(db,prepared);
        if (!audit) return fail(audit.error());
        report["lastSuccessAt"]=latestNow.toString(Qt::ISODateWithMs);
    }
    QSqlQuery update(db);
    if (!automaticQuery(update,QStringLiteral(
        "UPDATE history_automatic_cleanup SET cursor_point_id=?,last_batch_id=?, "
        "next_eligible_at=UTC_TIMESTAMP(6)+INTERVAL 1 SECOND,deleted_rows=deleted_rows+?, "
        "last_success_at=IF(?=0,last_success_at,UTC_TIMESTAMP(6)) "
        "WHERE project_id=? AND revision_id=? AND enabled=1"),
        {cursor,batchId.toString(),deleted,deleted,project,revision}) || update.numRowsAffected()!=1)
        return fail(error(DbErrorCode::Unavailable,"HISTORY_AUTO_RECEIPT_WRITE_FAILED"));
    if (budget.hasExpired()) return fail(error(DbErrorCode::Timeout,"HISTORY_AUTO_SQL_BUDGET"));
    const auto protectedCommit = lease.verify();
    if (!protectedCommit) return fail(protectedCommit.error());
    const auto committed = rt::commit(db);
    if (!committed) return Result::failure(committed.error());
    report["state"]=!blocker.isEmpty()?"blocked":deleted||visited?"running":"idle";
    report["reason"]=blocker;
    report["overdueSeconds"]=QString::number(oldestAge);
    report["sweepComplete"]=completedSweep;
    report["deleted"]=int(deleted);
    return Result::success(std::move(report));
}


DbResult<QString> MySqlRetentionTaskRepository::automaticCleanupDataDirectory()
{
    QSqlQuery query(m_impl->db);
    if (!m_impl->owner.verifyAccess(u"automatic-history-cleanup")
        || !query.exec(QStringLiteral("SELECT @@datadir")) || !query.next())
        return DbResult<QString>::failure(error(DbErrorCode::Unavailable,"HISTORY_AUTO_DATADIR_UNAVAILABLE"));
    return DbResult<QString>::success(query.value(0).toString());
}
