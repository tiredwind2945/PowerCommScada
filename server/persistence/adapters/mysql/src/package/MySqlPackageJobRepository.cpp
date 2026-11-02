#include "powercommscada/persistence/mysql/MySqlPackageJobRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "PackageJobPersistencePrivate.h"
#include "PackageIsolationPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include <QSqlError>
#include <QSet>
#include <QUuid>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError error(const char *code, DbErrorCode category = DbErrorCode::InvalidData) {
    return {category, QStringLiteral("工程包任务操作未完成，请重新读取任务状态"), QString::fromLatin1(code), false};
}
DbError sqlError(const QSqlError &source) {
    const auto native = source.nativeErrorCode().toInt();
    if (native == 1062) return error("PACKAGE_JOB_UNIQUE_CONFLICT", DbErrorCode::Conflict);
    if (native == 1205 || native == 1213) return {DbErrorCode::Timeout, QStringLiteral("工程包任务事务暂时冲突"), QStringLiteral("PACKAGE_JOB_TRANSACTION_RETRY"), true};
    if (native == 1044 || native == 1045 || native == 1142) return error("PACKAGE_JOB_DATABASE_PERMISSION_DENIED", DbErrorCode::PermissionDenied);
    if (source.type() == QSqlError::ConnectionError) return error("PACKAGE_JOB_CONNECTION_UNAVAILABLE", DbErrorCode::Unavailable);
    return error("PACKAGE_JOB_SQL_FAILED", DbErrorCode::Internal);
}
QVariantList values(const project::PackageJob &r) {
    return {r.jobId, r.operationId, r.actorId, r.artifactId, r.artifactSha256,
        r.sourceIdentityDomainId.isNull() ? QStringLiteral("") : r.sourceIdentityDomainId,
        r.manifestSha256.isNull() ? QByteArray("") : r.manifestSha256,
        r.validationReportSha256.isNull() ? QByteArray("") : r.validationReportSha256,
        r.stagingReportSha256.isNull() ? QByteArray("") : r.stagingReportSha256,
        r.rejectionCode.isNull() ? QStringLiteral("") : r.rejectionCode,
        project::packageJobStateName(r.state), QVariant::fromValue(r.rowVersion),
        r.createdAtUtc.toUTC(), r.updatedAtUtc.toUTC()};
}
bool sameCreation(const project::PackageJob &r, const project::PackageJobCreate &input) {
    return r.actorId == input.actorId && r.artifactId == input.artifact.artifactId
        && r.artifactSha256 == input.artifact.encryptedSha256
        && (input.sourceIdentityDomainId.isEmpty() || r.sourceIdentityDomainId == input.sourceIdentityDomainId);
}
DbResult<void> appendAudit(QSqlDatabase &db, const project::PackageJob &job, QString action,
                           identity::audit::AuditContext context = {}, QString fromState = {}, bool system = false) {
    identity::audit::AuditEvent event;
    event.actorId = system ? QStringLiteral("system.package_jobs") : job.actorId;
    event.moduleId = QStringLiteral("project"); event.action = std::move(action);
    event.subjectType = QStringLiteral("package_job"); event.subjectId = job.jobId;
    event.outcome = QStringLiteral("success"); event.occurredAtUtc = QDateTime::currentDateTimeUtc();
    event.context = std::move(context); event.context.taskId = job.jobId;
    if (event.context.sourceId.isEmpty()) event.context.sourceId = QStringLiteral("package.job.repository");
    if (event.context.reasonCode.isEmpty()) event.context.reasonCode = system ? QStringLiteral("WORKER_RESTARTED") : QStringLiteral("PACKAGE_JOB_LIFECYCLE");
    event.details = {{"operationId", job.operationId}, {"taskState", project::packageJobStateName(job.state)}, {"rowVersion", QString::number(job.rowVersion)}};
    if (!fromState.isEmpty()) event.details.insert("fromState", fromState);
    if (!job.validationReportSha256.isEmpty()) event.details.insert("beforeDigest", QString::fromLatin1(job.validationReportSha256));
    event.details.insert("afterDigest", QString::fromLatin1(job.stagingReportSha256.isEmpty() ? job.artifactSha256 : job.stagingReportSha256));
    if (!job.manifestSha256.isEmpty()) event.details.insert("changesDigest", QString::fromLatin1(job.manifestSha256));
    const auto saved = appendAuditWithinTransaction(db, event);
    return saved ? DbResult<void>::success() : DbResult<void>::failure(saved.error());
}
}
class MySqlPackageJobRepository::Impl {
public:
    ThreadBoundResource owner;
    QString name;
    QSqlDatabase db;
    ~Impl() { db.close(); db = {}; removeMySqlDatabase(name); }
    DbResult<std::optional<project::PackageJob>> select(QString sql, QVariantList bindings) {
        using R = DbResult<std::optional<project::PackageJob>>;
        QSqlQuery q(db); q.prepare(std::move(sql)); for (const auto &v : bindings) q.addBindValue(v);
        if (!q.exec()) return R::failure(sqlError(q.lastError()));
        if (!q.next()) return q.lastError().isValid() ? R::failure(sqlError(q.lastError())) : R::success({});
        project::PackageJob job;
        if (!package_job::row(q, &job) || q.next()) return R::failure(error("PACKAGE_JOB_STORED_RECORD_INVALID"));
        if (q.lastError().isValid()) return R::failure(sqlError(q.lastError()));
        return R::success(std::move(job));
    }
    DbResult<project::PackageJob> finish(project::PackageJob job) {
        if (!db.commit()) { db.rollback(); return DbResult<project::PackageJob>::failure(error("PACKAGE_JOB_COMMIT_RESULT_UNKNOWN", DbErrorCode::CommitResultUnknown)); }
        return DbResult<project::PackageJob>::success(std::move(job));
    }
};
MySqlPackageJobRepository::MySqlPackageJobRepository(std::unique_ptr<Impl> p) : m_impl(std::move(p)) {}
MySqlPackageJobRepository::~MySqlPackageJobRepository() = default;
DbResult<std::unique_ptr<MySqlPackageJobRepository>> MySqlPackageJobRepository::connect(
    const MySqlProbeConfig &config, QStringView password) {
    using R = DbResult<std::unique_ptr<MySqlPackageJobRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable()) return R::failure(error("QMYSQL_DRIVER_MISSING", DbErrorCode::Unavailable));
    if (config.host.trimmed().isEmpty() || !config.port || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return R::failure(error("PACKAGE_JOB_CONNECTION_CONFIG_INVALID"));
    auto p = std::make_unique<Impl>(); p->name = QStringLiteral("powercommscada-package-job-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    p->db = registerMySqlDatabase(p->name); p->db.setHostName(config.host); p->db.setPort(config.port);
    p->db.setDatabaseName(config.databaseName); p->db.setConnectOptions(config.connectOptions);
    if (!p->db.open(config.username, password.toString())) return R::failure(sqlError(p->db.lastError()));
    QSqlQuery q(p->db); if (!q.exec(QStringLiteral("SET time_zone='+00:00'"))) return R::failure(sqlError(q.lastError()));
    return R::success(std::unique_ptr<MySqlPackageJobRepository>(new MySqlPackageJobRepository(std::move(p))));
}
DbResult<project::PackageJob> MySqlPackageJobRepository::createUploaded(const project::PackageJobCreate &r) {
    using R = DbResult<project::PackageJob>;
    const auto access = m_impl->owner.verifyAccess(u"mysql-package-job"); if (!access) return R::failure(access.error());
    if (!project::validatePackageJobCreate(r)) return R::failure(error("PACKAGE_JOB_CREATE_INVALID"));
    if (!m_impl->db.transaction()) return R::failure(sqlError(m_impl->db.lastError()));
    const auto reject = [&](DbError e) { m_impl->db.rollback(); return R::failure(std::move(e)); };
    const auto existing = m_impl->select(QStringLiteral("SELECT ") + package_job::columns()
        + QStringLiteral(" FROM package_jobs WHERE operation_id=? FOR UPDATE"), {r.operationId});
    if (!existing) return reject(existing.error());
    if (existing.value()) {
        if (!sameCreation(*existing.value(), r)) return reject(error("PACKAGE_JOB_OPERATION_CONFLICT", DbErrorCode::Conflict));
        return m_impl->finish(*existing.value());
    }
    const auto artifactOwner = m_impl->select(QStringLiteral("SELECT ") + package_job::columns()
        + QStringLiteral(" FROM package_jobs WHERE artifact_id=? FOR UPDATE"), {r.artifact.artifactId});
    if (!artifactOwner) return reject(artifactOwner.error());
    if (artifactOwner.value()) return reject(error("PACKAGE_ARTIFACT_ALREADY_ASSOCIATED", DbErrorCode::Conflict));
    project::PackageJob job;
    job.jobId = r.jobId; job.operationId = r.operationId; job.actorId = r.actorId; job.artifactId = r.artifact.artifactId;
    job.artifactSha256 = r.artifact.encryptedSha256; job.sourceIdentityDomainId = r.sourceIdentityDomainId;
    job.rowVersion = 1; job.createdAtUtc = job.updatedAtUtc = QDateTime::currentDateTimeUtc();
    QSqlQuery q(m_impl->db); q.prepare(QStringLiteral("INSERT INTO package_jobs (") + package_job::columns()
        + QStringLiteral(") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    for (const auto &v : values(job)) q.addBindValue(v);
    if (!q.exec()) return reject(sqlError(q.lastError()));
    const auto audit = appendAudit(m_impl->db, job, QStringLiteral("package.job.created"), r.auditContext);
    if (!audit) return reject(audit.error());
    return m_impl->finish(std::move(job));
}
DbResult<std::optional<project::PackageJob>> MySqlPackageJobRepository::find(QStringView jobId, QStringView actorId) {
    using R = DbResult<std::optional<project::PackageJob>>;
    const auto access = m_impl->owner.verifyAccess(u"mysql-package-job"); if (!access) return R::failure(access.error());
    if (jobId.isEmpty() || actorId.isEmpty() || jobId.size() > 64 || actorId.size() > 64) return R::failure(error("PACKAGE_JOB_QUERY_INVALID"));
    return m_impl->select(QStringLiteral("SELECT ") + package_job::columns()
        + QStringLiteral(" FROM package_jobs WHERE job_id=? AND actor_id=?"), {jobId.toString(), actorId.toString()});
}
DbResult<project::PackageJob> MySqlPackageJobRepository::transition(const project::PackageJobTransition &r) {
    using R = DbResult<project::PackageJob>;
    const auto access = m_impl->owner.verifyAccess(u"mysql-package-job"); if (!access) return R::failure(access.error());
    if (!r.expectedRowVersion || r.jobId.isEmpty() || r.actorId.isEmpty() || r.jobId.size() > 64 || r.actorId.size() > 64)
        return R::failure(error("PACKAGE_JOB_TRANSITION_REQUEST_INVALID"));
    if (!m_impl->db.transaction()) return R::failure(sqlError(m_impl->db.lastError()));
    const auto reject = [&](DbError e) { m_impl->db.rollback(); return R::failure(std::move(e)); };
    const auto existing = m_impl->select(QStringLiteral("SELECT ") + package_job::columns()
        + QStringLiteral(" FROM package_jobs WHERE job_id=? AND actor_id=? FOR UPDATE"), {r.jobId, r.actorId});
    if (!existing) return reject(existing.error());
    if (!existing.value()) return reject(error("PACKAGE_JOB_NOT_FOUND", DbErrorCode::NotFound));
    project::PackageJob job; QString reason;
    if (!project::applyPackageJobTransition(*existing.value(), r, &job, &reason))
        return reject({DbErrorCode::Conflict, QStringLiteral("工程包任务状态或证据已变化"), reason, false});
    if (r.expectedState == project::PackageJobState::Isolating || r.expectedState == project::PackageJobState::Isolated
        || r.nextState == project::PackageJobState::Isolating || r.nextState == project::PackageJobState::Isolated)
        return reject(error("PACKAGE_JOB_ISOLATION_REPOSITORY_REQUIRED", DbErrorCode::Conflict));
    QSqlQuery q(m_impl->db);
    q.prepare(QStringLiteral("UPDATE package_jobs SET source_identity_domain_id=?,manifest_sha256=?,validation_report_sha256=?,staging_report_sha256=?,rejection_code=?,job_state=?,row_version=?,updated_at_utc=? WHERE job_id=? AND actor_id=? AND row_version=? AND job_state=?"));
    const auto stored = values(job);
    for (const auto &v : QVariantList{stored[5],stored[6],stored[7],stored[8],stored[9],
            project::packageJobStateName(job.state),QVariant::fromValue(job.rowVersion),job.updatedAtUtc,
            r.jobId,r.actorId,QVariant::fromValue(r.expectedRowVersion),project::packageJobStateName(r.expectedState)}) q.addBindValue(v);
    if (!q.exec()) return reject(sqlError(q.lastError()));
    if (q.numRowsAffected() != 1) return reject(error("PACKAGE_JOB_CAS_CONFLICT", DbErrorCode::Conflict));
    const auto audit = appendAudit(m_impl->db, job, QStringLiteral("package.job.transition"), r.auditContext,
        project::packageJobStateName(r.expectedState));
    if (!audit) return reject(audit.error());
    return m_impl->finish(std::move(job));
}
DbResult<quint64> MySqlPackageJobRepository::reconcileInterrupted() {
    using R = DbResult<quint64>;
    const auto access = m_impl->owner.verifyAccess(u"mysql-package-job"); if (!access) return R::failure(access.error());
    if (!m_impl->db.transaction()) return R::failure(sqlError(m_impl->db.lastError()));
    const auto reject = [&](DbError e) { m_impl->db.rollback(); return R::failure(std::move(e)); };
    QSqlQuery rows(m_impl->db);
    if (!rows.exec(QStringLiteral("SELECT ") + package_job::columns()
        + QStringLiteral(" FROM package_jobs WHERE job_state IN ('validating','staged','committing','isolating') ORDER BY job_id LIMIT 10001 FOR UPDATE"))) return reject(sqlError(rows.lastError()));
    QVector<project::PackageJob> interrupted;
    while (rows.next()) {
        project::PackageJob job;
        if (interrupted.size() >= 10000) return reject(error("PACKAGE_JOB_RECOVERY_LIMIT", DbErrorCode::CapacityExceeded));
        if (!package_job::row(rows, &job) || job.rowVersion == std::numeric_limits<quint64>::max()) return reject(error("PACKAGE_JOB_RECOVERY_RECORD_INVALID"));
        interrupted.append(std::move(job));
    }
    if (rows.lastError().isValid()) return reject(sqlError(rows.lastError()));
    rows.finish();
    for (const auto &job : interrupted) {
        const auto isolated = package_isolation::interruptForJobWithinTransaction(m_impl->db, job);
        if (!isolated) return reject(isolated.error());
        QSqlQuery q(m_impl->db);
        q.prepare(QStringLiteral("UPDATE package_jobs SET job_state='interrupted',row_version=row_version+1,rejection_code='WORKER_RESTARTED',updated_at_utc=GREATEST(updated_at_utc,?) WHERE job_id=? AND row_version=?"));
        q.addBindValue(QDateTime::currentDateTimeUtc()); q.addBindValue(job.jobId); q.addBindValue(QVariant::fromValue(job.rowVersion));
        if (!q.exec()) return reject(sqlError(q.lastError()));
        if (q.numRowsAffected() != 1) return reject(error("PACKAGE_JOB_RECOVERY_CAS_CONFLICT", DbErrorCode::Conflict));
        auto recovered = job; recovered.state = project::PackageJobState::Interrupted; ++recovered.rowVersion;
        const auto audit = appendAudit(m_impl->db, recovered, QStringLiteral("package.job.interrupted"), {},
            project::packageJobStateName(job.state), true);
        if (!audit) return reject(audit.error());
    }
    if (!m_impl->db.commit()) return reject(error("PACKAGE_JOB_RECOVERY_COMMIT_UNKNOWN", DbErrorCode::CommitResultUnknown));
    return R::success(quint64(interrupted.size()));
}
DbResult<QVector<project::PackageJobArtifactReference>> MySqlPackageJobRepository::retainedArtifacts(quint32 maximum) {
    using R = DbResult<QVector<project::PackageJobArtifactReference>>;
    const auto access = m_impl->owner.verifyAccess(u"mysql-package-job"); if (!access) return R::failure(access.error());
    if (!maximum || maximum > 10000) return R::failure(error("PACKAGE_JOB_RETAINED_LIMIT_INVALID"));
    QSqlQuery q(m_impl->db); q.setForwardOnly(true);
    if (!q.exec(QStringLiteral("SELECT ") + package_job::columns()
        + QStringLiteral(" FROM package_jobs WHERE job_state IN ('uploaded','validating','staged','committing','pending_activation') ORDER BY job_id LIMIT %1").arg(quint64(maximum) + 1)))
        return R::failure(sqlError(q.lastError()));
    QVector<project::PackageJobArtifactReference> retained;
    QSet<QString> seen;
    while (q.next()) {
        if (quint32(retained.size()) >= maximum) return R::failure(error("PACKAGE_JOB_RETAINED_CAPACITY_EXCEEDED", DbErrorCode::CapacityExceeded));
        project::PackageJob job;
        if (!package_job::row(q, &job) || seen.contains(job.artifactId)) return R::failure(error("PACKAGE_JOB_RETAINED_RECORD_INVALID"));
        seen.insert(job.artifactId);
        retained.append({{job.artifactId, job.actorId, job.artifactSha256}, job.state});
    }
    if (q.lastError().isValid()) return R::failure(sqlError(q.lastError()));
    return R::success(std::move(retained));
}
} // namespace powercommscada::persistence::mysql
