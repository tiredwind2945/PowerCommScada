#include "../infrastructure/AlarmHistoryPrivate.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include "powercommscada/alarm/ObservationMonoEvidence.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QSet>
#include <QThread>
#include <QDebug>

#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
bool delayReached(realtime::UtcInstant start,realtime::UtcInstant now,quint64 delay)
{
    if(now.seconds<start.seconds || (now.seconds==start.seconds && now.nanos<start.nanos))return false;
    quint64 seconds=quint64(now.seconds)-quint64(start.seconds),nanos=now.nanos;
    if(nanos<start.nanos){--seconds;nanos+=1000000000;}
    nanos-=start.nanos;
    return seconds>delay/1000 || (seconds==delay/1000 && nanos>=(delay%1000)*1000000);
}

DbError error(DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}
DbError sqlError(QString message, const QSqlError &source, QString diagnostic)
{
    bool numeric = false; const auto code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062) return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return error(DbErrorCode::PermissionDenied, std::move(message), QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213 || code == 3024))
        return {DbErrorCode::Timeout, std::move(message), QStringLiteral("QMYSQL:%1").arg(code), true};
    if (source.type() == QSqlError::ConnectionError)
        return {DbErrorCode::Unavailable, std::move(message), std::move(diagnostic), true};
    return error(DbErrorCode::Internal, std::move(message), std::move(diagnostic));
}
// Retry only transactions whose statement failed with a definite lock error
// and whose rollback left the connection usable. COMMIT-unknown and connection
// failures never enter this path. Six 2s lock waits fit the 30s consumer budget.
template<typename Work> DbResult<void> retryLockContention(QSqlDatabase &db, Work work)
{
    QDeadlineTimer deadline(15000);
    for(int attempt=0;;++attempt){
        auto result=work();
        if(result || attempt>=5 || deadline.hasExpired() || !db.isOpen()
            || result.error().code!=DbErrorCode::Timeout || !result.error().retryable
            || (result.error().diagnosticCode!=u"QMYSQL:1205" && result.error().diagnosticCode!=u"QMYSQL:1213"))return result;
        qWarning().noquote()<<"ALARM_TRANSACTION_LOCK_RETRY"<<result.error().diagnosticCode<<"attempt"<<attempt+1;
        QThread::msleep(25);
    }
}
bool id(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
DbResult<alarm::AlarmRuntimeRecord> readState(QSqlQuery &query)
{
    alarm::AlarmRuntimeRecord record;
    bool numeric = false; const auto version = query.value(3).toString().toULongLong(&numeric);
    if (!numeric || !alarm::decodeAlarmRuntimeRecord(query.value(4).toByteArray(), &record)
        || record.rule.projectId != query.value(0).toString() || record.rule.configRevision != query.value(1).toString()
        || record.rule.ruleId != query.value(2).toString() || record.state.rowVersion != version)
        return DbResult<alarm::AlarmRuntimeRecord>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库告警状态无效"), QStringLiteral("MYSQL_ALARM_STATE_INVALID")));
    return DbResult<alarm::AlarmRuntimeRecord>::success(std::move(record));
}
const QString selectStates = QStringLiteral("SELECT project_id, config_revision, rule_id, row_version, state_json FROM alarm_runtime_states ");
QByteArray pointEvidence(const realtime::PointPartitionIdentity &identity,
    const realtime::PointState &point, quint64 sequence)
{
    realtime::PointPartitionSnapshot snapshot;
    snapshot.identity = identity; snapshot.snapshotId = QStringLiteral("alarm-evidence");
    snapshot.sessionEpoch = 1; snapshot.nextSequence = sequence + 1;
    snapshot.availability = realtime::PartitionAvailability::Stale;
    snapshot.points.insert(point.pointId, point); snapshot.sourceGenerations.insert(point.bindingId, point.sourceGeneration);
    QByteArray bytes; realtime::PointPartitionCheckpointCodec::encode(snapshot, &bytes); return bytes;
}

}
class MySqlAlarmRuntimeRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl() { database.close(); database = QSqlDatabase(); removeMySqlDatabase(connectionName); }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};
MySqlAlarmRuntimeRepository::MySqlAlarmRuntimeRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlAlarmRuntimeRepository::~MySqlAlarmRuntimeRepository() = default;
DbResult<std::unique_ptr<MySqlAlarmRuntimeRepository>> MySqlAlarmRuntimeRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlAlarmRuntimeRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || !config.port || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("MySQL 告警运行仓储连接参数不完整"), QStringLiteral("MYSQL_ALARM_RUNTIME_CONFIG_INVALID")));
    const auto name = QStringLiteral("powercommscada-alarm-runtime-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host); impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName); impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 告警运行仓储"), impl->database.lastError(), QStringLiteral("MYSQL_ALARM_RUNTIME_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置告警仓储 UTC 时区"), timezone.lastError(), QStringLiteral("MYSQL_ALARM_RUNTIME_TIMEZONE_FAILED")));
    // A row-lock wait must resolve before the normal 5s socket read timeout;
    // otherwise the client loses the explicit rollback/error classification.
    if(!timezone.exec(QStringLiteral("SET SESSION innodb_lock_wait_timeout=2")))
        return Result::failure(sqlError(QStringLiteral("无法设置告警事务锁等待期限"),timezone.lastError(),QStringLiteral("MYSQL_ALARM_LOCK_TIMEOUT_FAILED")));
    return Result::success(std::unique_ptr<MySqlAlarmRuntimeRepository>(new MySqlAlarmRuntimeRepository(std::move(impl))));
}
DbResult<std::optional<alarm::AlarmRuntimeRecord>> MySqlAlarmRuntimeRepository::findState(const alarm::AlarmRule &rule)
{
    using Result = DbResult<std::optional<alarm::AlarmRuntimeRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!alarm::validateAlarmRule(rule)) return Result::failure(error(DbErrorCode::InvalidData,
        QStringLiteral("告警状态查询规则无效"), QStringLiteral("ALARM_STATE_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectStates + QStringLiteral("WHERE project_id=? AND config_revision=? AND rule_id=?"));
    query.addBindValue(rule.projectId); query.addBindValue(rule.configRevision); query.addBindValue(rule.ruleId);
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取告警状态"), query.lastError(), QStringLiteral("MYSQL_ALARM_STATE_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readState(query);
    if (!record) return Result::failure(record.error());
    if (alarm::alarmRuleFingerprint(record.value().rule) != alarm::alarmRuleFingerprint(rule))
        return Result::failure(error(DbErrorCode::Conflict, QStringLiteral("告警检查点规则版本不匹配"), QStringLiteral("ALARM_STATE_RULE_MISMATCH")));
    return Result::success(record.takeValue());
}
DbResult<QVector<alarm::AlarmRuntimeRecord>> MySqlAlarmRuntimeRepository::listStates(
    QStringView projectId, QStringView revision, qsizetype limit, QStringView afterRuleId)
{
    using Result = DbResult<QVector<alarm::AlarmRuntimeRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId) || !id(revision) || limit < 1 || limit > alarm::MaximumAlarmRuntimeRules
        || (!afterRuleId.isEmpty() && !id(afterRuleId))) return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("告警状态分页参数无效"), QStringLiteral("ALARM_STATE_LIST_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectStates + QStringLiteral("WHERE project_id=? AND config_revision=? ")
        + (afterRuleId.isEmpty() ? QString{} : QStringLiteral("AND rule_id>? "))
        + QStringLiteral("ORDER BY rule_id LIMIT ?"));
    query.addBindValue(projectId.toString()); query.addBindValue(revision.toString());
    if (!afterRuleId.isEmpty()) query.addBindValue(afterRuleId.toString());
    query.addBindValue(int(limit));
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取告警状态列表"), query.lastError(), QStringLiteral("MYSQL_ALARM_STATE_LIST_FAILED")));
    QVector<alarm::AlarmRuntimeRecord> records;
    while (query.next()) { auto record = readState(query); if (!record) return Result::failure(record.error()); records.append(record.takeValue()); }
    return Result::success(std::move(records));
}
DbResult<QVector<alarm::AlarmTransitionRecord>> MySqlAlarmRuntimeRepository::listTransitions(
    QStringView projectId, QStringView revision, QStringView ruleId, qsizetype limit, quint64 afterOrdinal)
{
    using Result = DbResult<QVector<alarm::AlarmTransitionRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId) || !id(revision) || !id(ruleId) || limit < 1 || limit > 100
        || afterOrdinal == std::numeric_limits<quint64>::max()) return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("告警转换分页参数无效"), QStringLiteral("ALARM_TRANSITION_LIST_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral("SELECT ordinal, transition_id, transition_json FROM alarm_transitions "
        "WHERE project_id=? AND config_revision=? AND rule_id=? AND ordinal>? ORDER BY ordinal LIMIT ?"));
    query.addBindValue(projectId.toString()); query.addBindValue(revision.toString()); query.addBindValue(ruleId.toString());
    query.addBindValue(QString::number(afterOrdinal)); query.addBindValue(int(limit));
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取告警转换列表"), query.lastError(), QStringLiteral("MYSQL_ALARM_TRANSITION_LIST_FAILED")));
    QVector<alarm::AlarmTransitionRecord> records;
    while (query.next()) {
        alarm::AlarmTransitionRecord record; bool numeric = false;
        const auto ordinal = query.value(0).toString().toULongLong(&numeric);
        if (!numeric || !ordinal || !alarm::decodeAlarmTransitionRecord(query.value(2).toByteArray(), &record) || record.ordinal != 0
            || record.transition.transitionId != query.value(1).toString() || record.rule.projectId != projectId
            || record.rule.configRevision != revision || record.rule.ruleId != ruleId)
            return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库告警转换无效"), QStringLiteral("MYSQL_ALARM_TRANSITION_INVALID")));
        record.ordinal = ordinal; records.append(std::move(record));
    }
    return Result::success(std::move(records));
}
DbResult<alarm::AlarmTransitionPage> MySqlAlarmRuntimeRepository::queryTransitions(
    const alarm::AlarmTransitionQuery &request)
{
    using Result = DbResult<alarm::AlarmTransitionPage>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!alarm::validateAlarmTransitionQuery(request)) return Result::failure(error(DbErrorCode::InvalidData,
        QStringLiteral("告警历史查询条件无效"), QStringLiteral("ALARM_HISTORY_QUERY_INVALID")));
    const auto timedOut = [] {
        return Result::failure(error(DbErrorCode::Timeout,
            QStringLiteral("告警历史查询超过读取期限"), QStringLiteral("MYSQL_ALARM_HISTORY_TIMEOUT")));
    };
    QDeadlineTimer deadline(5000);
    QSqlQuery query(m_impl->database);
    query.setForwardOnly(true);
    // Start at the authorized project's ordinal cursor. Original rule joins
    // restrict the public scan count to the requested stable point; time/kind
    // remain domain filters because the point evidence is a binary checkpoint.
    query.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ "
        "t.ordinal,t.transition_id,t.project_id,t.config_revision,t.rule_id,t.transition_json,"
        "r.project_id,r.revision_status,a.node_id,a.rule_version,a.point_id,a.binding_id,a.channel_id,a.conditions_json "
        "FROM alarm_transitions t FORCE INDEX (idx_alarm_transition_project_ordinal) "
        "STRAIGHT_JOIN project_alarm_rules a ON a.revision_id=t.config_revision AND a.rule_id=t.rule_id "
        "STRAIGHT_JOIN project_revisions r ON r.revision_id=t.config_revision AND r.project_id=t.project_id "
        "WHERE t.project_id=? AND t.ordinal>? AND a.point_id=? AND r.revision_status='published' ")
        + (request.configRevision.isEmpty() ? QString{} : QStringLiteral("AND t.config_revision=? "))
        + (request.ruleId.isEmpty() ? QString{} : QStringLiteral("AND t.rule_id=? "))
        + QStringLiteral("ORDER BY t.ordinal LIMIT ?"));
    query.addBindValue(request.projectId); query.addBindValue(QString::number(request.afterOrdinal));
    query.addBindValue(request.pointId);
    if (!request.configRevision.isEmpty()) query.addBindValue(request.configRevision);
    if (!request.ruleId.isEmpty()) query.addBindValue(request.ruleId);
    query.addBindValue(int(alarm::MaximumAlarmHistoryScanRows + 1));
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取保留告警历史"),
        query.lastError(), QStringLiteral("MYSQL_ALARM_HISTORY_READ_FAILED")));
    if (deadline.hasExpired()) return timedOut();
    alarm::AlarmTransitionPage page;
    page.scannedThroughOrdinal = request.afterOrdinal;
    qsizetype inputBytes = 0, outputBytes = 0;
    bool remaining = false;
    // Leave room for the fixed response envelope and normalized query fields.
    constexpr qsizetype responseEnvelopeBytes = 8192;
    while (query.next()) {
        if (deadline.hasExpired()) return timedOut();
        const auto bytes = query.value(5).toByteArray();
        if (page.scannedCount == alarm::MaximumAlarmHistoryScanRows || page.records.size() == request.limit
            || bytes.size() > alarm::MaximumAlarmHistoryInputBytes - inputBytes) {
            remaining = true;
            break;
        }
        auto decoded = readHistoricalTransition(query, request);
        if (!decoded) return Result::failure(decoded.error());
        auto record = decoded.takeValue();
        if (record.ordinal <= page.scannedThroughOrdinal) return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("告警历史扫描顺序无效"), QStringLiteral("MYSQL_ALARM_HISTORY_ORDER_INVALID")));
        const bool matches = alarm::matchesAlarmTransitionQuery(request, record);
        qsizetype publicBytes = 0;
        if (matches) {
            auto publicRow = alarm::encodeAlarmTransitionJson(record);
            publicRow.insert(QStringLiteral("rule"), QJsonDocument::fromJson(alarm::encodeAlarmRule(record.rule)).object());
            publicBytes = QJsonDocument(publicRow).toJson(QJsonDocument::Compact).size();
        }
        if (matches && publicBytes > alarm::MaximumAlarmHistoryReportBytes - responseEnvelopeBytes - outputBytes) {
            remaining = true;
            break;
        }
        // The row is consumed only after both byte budgets admit it. A later
        // page revisits any probed or decoded row left outside this boundary.
        inputBytes += bytes.size(); ++page.scannedCount; page.scannedThroughOrdinal = record.ordinal;
        if (matches) { outputBytes += publicBytes; page.records.append(std::move(record)); }
    }
    if (query.lastError().isValid()) return Result::failure(sqlError(QStringLiteral("告警历史读取中断"),
        query.lastError(), QStringLiteral("MYSQL_ALARM_HISTORY_FETCH_FAILED")));
    query.finish();
    if (deadline.hasExpired()) return timedOut();
    if (remaining) page.nextAfterOrdinal = page.scannedThroughOrdinal;
    if (!alarm::validateAlarmTransitionPage(request, page)
        || alarm::encodeAlarmTransitionHistoryJson(request, page).isEmpty()) return Result::failure(error(DbErrorCode::InvalidData,
        QStringLiteral("告警历史扫描页无效"), QStringLiteral("MYSQL_ALARM_HISTORY_PAGE_INVALID")));
    return Result::success(std::move(page));
}
DbResult<alarm::AlarmTransitionSnapshot> MySqlAlarmRuntimeRepository::exportTransitions(
    const alarm::AlarmTransitionQuery &request, const std::function<bool()> &authorize)
{
    using Result = DbResult<alarm::AlarmTransitionSnapshot>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!alarm::validateAlarmTransitionQuery(request) || request.afterOrdinal != 0
        || request.limit != alarm::MaximumAlarmHistoryPageRows)
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("快照导出须从起点读取"), QStringLiteral("ALARM_EXPORT_QUERY_INVALID")));
    const auto denied = [] { return Result::failure(error(DbErrorCode::PermissionDenied,
        QStringLiteral("告警导出授权已失效"), QStringLiteral("ALARM_EXPORT_DENIED"))); };
    if (!authorize || !authorize()) return denied();
    QSqlQuery transaction(m_impl->database);
    if (!transaction.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        || !transaction.exec(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY")))
        return Result::failure(sqlError(QStringLiteral("无法开始告警导出快照"), transaction.lastError(), QStringLiteral("ALARM_EXPORT_BEGIN_FAILED")));
    struct Rollback { QSqlDatabase &database; ~Rollback() { database.rollback(); } } rollback{m_impl->database};
    QDeadlineTimer deadline(10000);
    auto cursor = request;
    alarm::AlarmTransitionSnapshot snapshot;
    qsizetype bytes = 1024;
    while (snapshot.pages.size() < alarm::MaximumAlarmExportPages) {
        if (!authorize()) return denied();
        if (deadline.hasExpired()) return Result::failure(error(DbErrorCode::Timeout,
            QStringLiteral("告警导出超过读取期限，请缩小范围"), QStringLiteral("ALARM_EXPORT_TIMEOUT")));
        auto page = queryTransitions(cursor);
        if (!page) return Result::failure(page.error());
        bytes += QJsonDocument(alarm::encodeAlarmTransitionHistoryJson(cursor, page.value())).toJson(QJsonDocument::Compact).size() + 1;
        if (bytes > alarm::MaximumAlarmExportBytes) break;
        const auto next = page.value().nextAfterOrdinal;
        snapshot.pages.append(page.takeValue());
        if (deadline.hasExpired()) return Result::failure(error(DbErrorCode::Timeout,
            QStringLiteral("告警导出超过读取期限，请缩小范围"), QStringLiteral("ALARM_EXPORT_TIMEOUT")));
        if (!next) {
            if (!authorize()) return denied();
            return Result::success(std::move(snapshot));
        }
        cursor.afterOrdinal = *next;
    }
    return Result::failure(error(DbErrorCode::CapacityExceeded,
        QStringLiteral("告警导出超过预算，请缩小范围；未生成部分文件"), QStringLiteral("ALARM_EXPORT_LIMIT")));
}

DbResult<void> MySqlAlarmRuntimeRepository::replaceState(const alarm::AlarmRuntimeRecord &candidate,
    quint64 expectedRowVersion, const std::optional<alarm::AlarmTransition> &transition)
{
    return replaceStatesGuarded({{candidate, expectedRowVersion, transition}}, {});
}
DbResult<void> MySqlAlarmRuntimeRepository::replaceStateGuarded(const alarm::AlarmRuntimeRecord &candidate,quint64 expectedRowVersion,
    const std::optional<alarm::AlarmTransition> &transition,const std::function<bool()> &guard)
{ return replaceStatesGuarded({{candidate, expectedRowVersion, transition}}, guard); }
DbResult<void> MySqlAlarmRuntimeRepository::replaceStatesGuarded(
    const QVector<alarm::AlarmRuntimeWrite> &writes, const std::function<bool()> &guard)
{ return retryLockContention(m_impl->database,[&]{return replaceStatesOnce(writes,guard);}); }
DbResult<void> MySqlAlarmRuntimeRepository::replaceStatesOnce(
    const QVector<alarm::AlarmRuntimeWrite> &writes, const std::function<bool()> &guard)
{
    using Result = DbResult<void>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    if (writes.isEmpty() || writes.size() > maximumAtomicWrites()) return Result::failure(error(
        DbErrorCode::CapacityExceeded, QStringLiteral("告警原子组超过容量"), QStringLiteral("ALARM_ATOMIC_GROUP_LIMIT")));
    const auto &scope = writes.first().candidate.rule;
    QSet<QString> rules;
    QSet<QString> transitionIds;
    bool needsRetentionGuard = false;
    for (qsizetype index = 0; index < writes.size(); ++index) {
        const auto &write = writes[index];
        const auto &rule = write.candidate.rule;
        if (rule.projectId != scope.projectId || rule.configRevision != scope.configRevision || rule.nodeId != scope.nodeId
            || alarm::encodeAlarmRuntimeRecord(write.candidate).isEmpty()
            || write.expectedRowVersion == std::numeric_limits<quint64>::max()
            || write.candidate.state.rowVersion != write.expectedRowVersion + 1
            || (write.transition && (alarm::encodeAlarmTransitionRecord({0, rule, *write.transition}).isEmpty()
                || transitionIds.contains(write.transition->transitionId))))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("告警原子组内容或归属无效"), QStringLiteral("ALARM_ATOMIC_GROUP_INVALID")));
        // One rule has one head/digest receipt. Repeating it in a group would
        // erase the proof needed to reject an altered intermediate retry.
        if (rules.contains(rule.ruleId)) return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("告警原子组不能重复规则"), QStringLiteral("ALARM_ATOMIC_GROUP_DUPLICATE_RULE")));
        if (write.transition) transitionIds.insert(write.transition->transitionId);
        rules.insert(rule.ruleId);
        needsRetentionGuard = needsRetentionGuard || alarm::observationMono(rule);
    }
    const auto begin = [&]() -> Result {
        if (guard && !guard()) return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("告警输入证据已失效"), QStringLiteral("ALARM_EVIDENCE_EXPIRED")));
        if (!m_impl->database.transaction()) return Result::failure(sqlError(QStringLiteral("无法开始告警事务"),
            m_impl->database.lastError(), QStringLiteral("MYSQL_ALARM_BEGIN_FAILED")));
        return Result::success();
    };
    const auto fail = [&](DbError reason) { if(!m_impl->database.rollback())m_impl->database.close(); return Result::failure(std::move(reason)); };
    const auto started = begin(); if (!started) return started;
    // Preserve retention -> project lock order even if a caller supplies a
    // mixed group whose first write is an ordinary rule.
    if (needsRetentionGuard && writes.size() > 1) {
        const auto locked = history_retention::lockGuard(m_impl->database);
        if (!locked) return fail(locked.error());
    }
    RevisionLock revisionLock;
    std::optional<bool> replayedGroup;
    for (const auto &write : writes) {
        bool replayed = false;
        const auto saved = writeState(write.candidate, write.expectedRowVersion, write.transition, guard, revisionLock, &replayed);
        if (!saved) return fail(saved.error());
        if (replayedGroup && *replayedGroup != replayed) return fail(error(DbErrorCode::Conflict,
            QStringLiteral("告警原子组不能仅有部分已提交"), QStringLiteral("ALARM_ATOMIC_GROUP_PARTIALLY_APPLIED")));
        replayedGroup = replayed;
    }
    if (guard && !guard()) return fail(error(DbErrorCode::Conflict,
        QStringLiteral("告警输入证据在提交前失效"), QStringLiteral("ALARM_EVIDENCE_EXPIRED")));
    if (!m_impl->database.commit()) {
        m_impl->database.rollback();
        m_impl->database.close();
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("告警事务提交结果未知，需要重新同步并核查"), QStringLiteral("MYSQL_ALARM_COMMIT_UNKNOWN")));
    }
    return Result::success();
}
DbResult<void> MySqlAlarmRuntimeRepository::replaceSequenceGuarded(
    const QVector<alarm::AlarmRuntimeWrite> &writes, const std::function<bool()> &guard)
{ return retryLockContention(m_impl->database,[&]{return replaceSequenceOnce(writes,guard);}); }
DbResult<void> MySqlAlarmRuntimeRepository::replaceSequenceOnce(
    const QVector<alarm::AlarmRuntimeWrite> &writes, const std::function<bool()> &guard)
{
    using Result=DbResult<void>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-sequence"));
    if(!access)return Result::failure(access.error());
    if(writes.size()==1)return replaceStatesOnce(writes,guard);
    const auto invalid=[](){return error(DbErrorCode::InvalidData,QStringLiteral("告警连续原子组内容无效"),QStringLiteral("ALARM_SEQUENCE_INVALID"));};
    if(writes.size()<2||writes.size()>maximumSequentialWrites())return Result::failure(invalid());
    const auto &rule=writes.first().candidate.rule;
    const auto fingerprint=alarm::alarmRuleFingerprint(rule);
    quint64 expected=writes.first().expectedRowVersion;
    QCryptographicHash hash(QCryptographicHash::Sha256);hash.addData(QByteArrayLiteral("alarm-sequence-v1\0"));
    QVector<QByteArray> states,events;QSet<QString> ids;
    for(const auto &write:writes){
        const auto state=alarm::encodeAlarmRuntimeRecord(write.candidate);
        const auto event=write.transition?alarm::encodeAlarmTransitionRecord({0,write.candidate.rule,*write.transition}):QByteArray{};
        if(state.isEmpty()||alarm::alarmRuleFingerprint(write.candidate.rule)!=fingerprint
            ||expected==std::numeric_limits<quint64>::max()||write.expectedRowVersion!=expected
            ||write.candidate.state.rowVersion!=expected+1
            ||(write.transition&&(event.isEmpty()||ids.contains(write.transition->transitionId))))return Result::failure(invalid());
        if(write.transition)ids.insert(write.transition->transitionId);
        // JSON encoders escape embedded NULs; separators bind every complete
        // intermediate state and transition, not just the last visible head.
        hash.addData(state);hash.addData(QByteArray(1,'\0'));hash.addData(event);hash.addData(QByteArray(1,'\0'));
        states.append(state);events.append(event);++expected;
    }
    const auto digest=QString::fromLatin1(hash.result().toHex());
    const auto expired=[](){return error(DbErrorCode::Conflict,{},QStringLiteral("ALARM_EVIDENCE_EXPIRED"));};
    if(guard&&!guard())return Result::failure(expired());
    auto &db=m_impl->database;
    if(!db.transaction())return Result::failure(sqlError({},db.lastError(),QStringLiteral("MYSQL_ALARM_BEGIN_FAILED")));
    const auto fail=[&](DbError reason){if(!db.rollback())db.close();return Result::failure(std::move(reason));};
    if(alarm::observationMono(rule)){const auto locked=history_retention::lockGuard(db);if(!locked)return fail(locked.error());}
    RevisionLock revisionLock;
    const auto proof=lockPublishedRule(rule,revisionLock);if(!proof)return fail(proof.error());
    QSqlQuery head(db);head.prepare("SELECT row_version,commit_digest,state_json FROM alarm_runtime_states WHERE project_id=? AND config_revision=? AND rule_id=? FOR UPDATE");
    head.addBindValue(rule.projectId);head.addBindValue(rule.configRevision);head.addBindValue(rule.ruleId);
    if(!head.exec())return fail(sqlError({},head.lastError(),QStringLiteral("MYSQL_ALARM_STATE_LOCK_FAILED")));
    const bool exists=head.next();bool numeric=false;const auto version=exists?head.value(0).toString().toULongLong(&numeric):0;
    if(exists&&(!numeric||!version))return fail(invalid());
    const bool retry=exists&&version==expected&&head.value(1).toString()==digest&&head.value(2).toByteArray()==states.last();
    head.finish();
    if(retry){
        for(qsizetype i=0;i<writes.size();++i)if(writes[i].transition){
            QSqlQuery row(db);row.prepare("SELECT transition_json FROM alarm_transitions WHERE transition_id=? FOR SHARE");
            row.addBindValue(writes[i].transition->transitionId);
            if(!row.exec())return fail(sqlError({},row.lastError(),QStringLiteral("MYSQL_ALARM_RETRY_VERIFY_FAILED")));
            if(!row.next()||row.value(0).toByteArray()!=events[i])return fail(invalid());
        }
    }else{
        if(version!=writes.first().expectedRowVersion)return fail(error(DbErrorCode::Conflict,{},QStringLiteral("ALARM_STATE_VERSION_CONFLICT")));
        for(const auto &write:writes){
            bool replayed=false;const auto saved=writeState(write.candidate,write.expectedRowVersion,write.transition,guard,revisionLock,&replayed);
            if(!saved)return fail(saved.error());
            if(replayed)return fail(invalid());
        }
        QSqlQuery receipt(db);receipt.prepare("UPDATE alarm_runtime_states SET commit_digest=? WHERE project_id=? AND config_revision=? AND rule_id=? AND row_version=?");
        receipt.addBindValue(digest);receipt.addBindValue(rule.projectId);receipt.addBindValue(rule.configRevision);receipt.addBindValue(rule.ruleId);receipt.addBindValue(QString::number(expected));
        if(!receipt.exec())return fail(sqlError({},receipt.lastError(),QStringLiteral("MYSQL_ALARM_SEQUENCE_RECEIPT_FAILED")));
        if(receipt.numRowsAffected()!=1)return fail(invalid());
    }
    if(guard&&!guard())return fail(expired());
    if(!db.commit()){db.rollback();db.close();return Result::failure(error(DbErrorCode::CommitResultUnknown,{},QStringLiteral("MYSQL_ALARM_COMMIT_UNKNOWN")));}
    return Result::success();
}
DbResult<void> MySqlAlarmRuntimeRepository::lockPublishedRevision(const alarm::AlarmRule &rule, RevisionLock &locked)
{
    using Result=DbResult<void>;
    const auto fail=[](DbError reason){return Result::failure(std::move(reason));};
    // Both FOR SHARE locks fence publication through commit. Keep their
    // identities on the transaction's stack so each lock retry starts fresh.
    if (!locked.projectId.isEmpty() && locked.projectId == rule.projectId && locked.revisionId == rule.configRevision)
        return Result::success();
    QSqlQuery project(m_impl->database);
    project.prepare(QStringLiteral("SELECT project_status, active_revision_id FROM projects WHERE project_id=? FOR SHARE"));
    project.addBindValue(rule.projectId);
    if (!project.exec()) return fail(sqlError(QStringLiteral("无法锁定告警工程"), project.lastError(), QStringLiteral("MYSQL_ALARM_PROJECT_LOCK_FAILED")));
    if (!project.next() || project.value(0).toString() != "active" || project.value(1).toString() != rule.configRevision)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("告警工程当前生效修订已经变化"), QStringLiteral("ALARM_ACTIVE_REVISION_CHANGED")));
    project.finish();
    QSqlQuery revision(m_impl->database);
    // These rows are authority proofs, not mutable alarm state. Shared locks
    // still fence edits/deletion through commit without serializing unrelated
    // event-history transactions on the entire published revision.
    revision.prepare(QStringLiteral("SELECT project_id, revision_status FROM project_revisions WHERE revision_id=? FOR SHARE"));
    revision.addBindValue(rule.configRevision);
    if (!revision.exec()) return fail(sqlError(QStringLiteral("无法锁定告警修订"), revision.lastError(), QStringLiteral("MYSQL_ALARM_REVISION_LOCK_FAILED")));
    if (!revision.next() || revision.value(0).toString() != rule.projectId || revision.value(1).toString() != "published")
        return fail(error(DbErrorCode::Conflict, QStringLiteral("告警规则修订尚未发布"), QStringLiteral("ALARM_REVISION_NOT_PUBLISHED")));
    revision.finish();
    locked = {rule.projectId, rule.configRevision};
    return Result::success();
}
DbResult<void> MySqlAlarmRuntimeRepository::lockPublishedRule(const alarm::AlarmRule &rule, RevisionLock &locked)
{
    using Result=DbResult<void>;
    const auto fail=[](DbError reason){return Result::failure(std::move(reason));};
    const auto revision = lockPublishedRevision(rule, locked);
    if (!revision) return revision;
    // Revision locks do not prove an individual rule's content or enabled state.
    QSqlQuery storedRule(m_impl->database);
    storedRule.prepare(QStringLiteral("SELECT enabled, conditions_json, node_id, rule_version, point_id, binding_id, channel_id "
        "FROM project_alarm_rules WHERE revision_id=? AND rule_id=? FOR SHARE"));
    storedRule.addBindValue(rule.configRevision); storedRule.addBindValue(rule.ruleId);
    if (!storedRule.exec()) return fail(sqlError(QStringLiteral("无法读取当前告警规则"), storedRule.lastError(), QStringLiteral("MYSQL_ALARM_RULE_READ_FAILED")));
    alarm::AlarmRule trusted;
    if (!storedRule.next() || storedRule.value(0).toInt() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("告警规则未启用"), QStringLiteral("ALARM_PUBLISHED_RULE_CHANGED")));
    QJsonParseError parse;
    const auto conditionDocument = QJsonDocument::fromJson(storedRule.value(1).toByteArray(), &parse);
    auto condition = conditionDocument.object();
    for (const auto &field : {"projectId", "configRevision", "ruleId", "nodeId", "ruleVersion", "pointId", "bindingId", "channelId"})
        if (condition.contains(field)) return fail(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库告警条件包含重复归属字段"), QStringLiteral("MYSQL_ALARM_RULE_CONDITION_INVALID")));
    if (parse.error != QJsonParseError::NoError || !conditionDocument.isObject())
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("数据库告警条件无效"), QStringLiteral("MYSQL_ALARM_RULE_CONDITION_INVALID")));
    condition["projectId"] = rule.projectId; condition["configRevision"] = rule.configRevision;
    condition["ruleId"] = rule.ruleId;
    condition["ruleVersion"] = storedRule.value(3).toString(); condition["pointId"] = storedRule.value(4).toString();
    if(rule.calculation){if(!storedRule.value(2).isNull()||!storedRule.value(5).isNull()||!storedRule.value(6).isNull())return fail(error(DbErrorCode::InvalidData,QStringLiteral("计算告警不能包含采集归属"),QStringLiteral("CALCULATED_ALARM_SOURCE_INVALID")));}
    else {condition["nodeId"] = storedRule.value(2).toString();condition["bindingId"] = storedRule.value(5).toString(); condition["channelId"] = storedRule.value(6).toString();}
    if (!alarm::decodeAlarmRule(QJsonDocument(condition).toJson(QJsonDocument::Compact), &trusted)
        || alarm::alarmRuleFingerprint(trusted) != alarm::alarmRuleFingerprint(rule)
        || storedRule.value(2).toString() != rule.nodeId || storedRule.value(3).toString() != rule.ruleVersion
        || storedRule.value(4).toString() != rule.pointId || storedRule.value(5).toString() != rule.bindingId
        || storedRule.value(6).toString() != rule.channelId)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("告警规则未启用或内容已变化"), QStringLiteral("ALARM_PUBLISHED_RULE_CHANGED")));
    storedRule.finish();
    return Result::success();
}
DbResult<void> MySqlAlarmRuntimeRepository::writeState(const alarm::AlarmRuntimeRecord &candidate,quint64 expectedRowVersion,
    const std::optional<alarm::AlarmTransition> &transition,const std::function<bool()> &guard,RevisionLock &revisionLock,bool *replayed)
{
    using Result = DbResult<void>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-runtime-repository"));
    if (!thread) return Result::failure(thread.error());
    const auto stateBytes = alarm::encodeAlarmRuntimeRecord(candidate);
    if(alarm::observationMono(candidate.rule)&&!expectedRowVersion)return Result::failure(error(DbErrorCode::Conflict,{},QStringLiteral("MONO_BASELINE_REQUIRES_DURABLE_CONSUMER")));
    const auto transitionBytes = transition ? alarm::encodeAlarmTransitionRecord({0, candidate.rule, *transition}) : QByteArray{};
    if (stateBytes.isEmpty() || expectedRowVersion == std::numeric_limits<quint64>::max()
        || candidate.state.rowVersion != expectedRowVersion + 1 || (transition && transitionBytes.isEmpty())
        || (transition && (transition->occurrenceId != candidate.state.occurrenceId
            || transition->sequence != candidate.state.lastSequence)))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("告警状态事务内容或版本无效"), QStringLiteral("ALARM_STATE_WRITE_INVALID")));
    if (transition) {
        const auto state = alarm::encodeAlarmStateJson(candidate)["state"].toObject();
        const auto event = alarm::encodeAlarmTransitionJson({0, candidate.rule, *transition})["transition"].toObject();
        const bool connection=alarm::connectionAlarm(candidate.rule);
        const bool composite=candidate.rule.kind==alarm::AlarmConditionKind::CrossPoint;
        const bool evidenceMatches=alarm::observationMono(candidate.rule)?candidate.state.observationEvidence&&transition->observationEvidence&&state["observationEvidence"]==event["observationEvidence"]:candidate.rule.calculation?candidate.state.calculationEvidence&&transition->calculationEvidence&&state["calculationEvidence"]==event["calculationEvidence"]:composite ? candidate.state.composite && transition->composite
            && state["composite"]==event["composite"] && candidate.state.lastPoint
            && pointEvidence(candidate.state.identity,*candidate.state.lastPoint,candidate.state.lastSequence)==pointEvidence(transition->identity,transition->point,transition->sequence)
            : connection ? candidate.state.connection && transition->connection
            && state["connection"]==event["connection"] && !candidate.state.lastPoint
            : candidate.state.lastPoint && pointEvidence(candidate.state.identity,*candidate.state.lastPoint,candidate.state.lastSequence)
                ==pointEvidence(transition->identity,transition->point,transition->sequence);
        if (!evidenceMatches
            || state["identity"] != event["identity"]
            || (transition->kind == alarm::AlarmTransitionKind::Activated && (!candidate.state.active || candidate.state.acknowledged))
            || (transition->kind == alarm::AlarmTransitionKind::Recovered && candidate.state.active)
            || (transition->kind == alarm::AlarmTransitionKind::Acknowledged
                && (!candidate.state.acknowledged || candidate.state.acknowledgedBy != transition->operatorId
                    || candidate.state.acknowledgementId != transition->inputId || state["acknowledgedTime"] != event["processedTime"])))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("告警转换与候选状态证据不一致"), QStringLiteral("ALARM_TRANSITION_STATE_MISMATCH")));
    }
    const QString digest = QString::fromLatin1(QCryptographicHash::hash(
        stateBytes + '\0' + transitionBytes, QCryptographicHash::Sha256).toHex());
    const auto fail = [](DbError reason) { return Result::failure(std::move(reason)); };
    const auto &rule = candidate.rule;
    if(alarm::observationMono(rule)){const auto locked=history_retention::lockGuard(m_impl->database);if(!locked)return fail(locked.error());}
    const auto proof=lockPublishedRule(rule,revisionLock);if(!proof)return fail(proof.error());
    QSqlQuery current(m_impl->database);
    current.prepare(QStringLiteral("SELECT row_version, commit_digest, state_json FROM alarm_runtime_states "
        "WHERE project_id=? AND config_revision=? AND rule_id=? FOR UPDATE"));
    current.addBindValue(rule.projectId); current.addBindValue(rule.configRevision); current.addBindValue(rule.ruleId);
    if (!current.exec()) return fail(sqlError(QStringLiteral("无法锁定告警状态"), current.lastError(), QStringLiteral("MYSQL_ALARM_STATE_LOCK_FAILED")));
    const bool exists = current.next(); bool numeric = false;
    const auto version = exists ? current.value(0).toString().toULongLong(&numeric) : 0;
    if (exists && (!numeric || !version)) return fail(error(DbErrorCode::InvalidData,
        QStringLiteral("告警状态存储版本无效"), QStringLiteral("MYSQL_ALARM_STORED_VERSION_INVALID")));
    if (exists && version == candidate.state.rowVersion && current.value(1).toString() == digest) {
        if (current.value(2).toByteArray() != stateBytes) return fail(error(DbErrorCode::InvalidData,
            QStringLiteral("告警幂等状态内容损坏"), QStringLiteral("ALARM_IDEMPOTENT_STATE_INVALID")));
        current.finish();
        if (transition) {
            QSqlQuery event(m_impl->database);
            event.prepare(QStringLiteral("SELECT transition_json FROM alarm_transitions WHERE transition_id=? FOR SHARE"));
            event.addBindValue(transition->transitionId);
            if (!event.exec()) return fail(sqlError(QStringLiteral("无法核查已提交告警转换"), event.lastError(), QStringLiteral("MYSQL_ALARM_RETRY_VERIFY_FAILED")));
            if (!event.next() || event.value(0).toByteArray() != transitionBytes) return fail(error(DbErrorCode::InvalidData,
                QStringLiteral("告警幂等转换缺失或损坏"), QStringLiteral("ALARM_IDEMPOTENT_TRANSITION_INVALID")));
        }
        if (guard && !guard()) return fail(error(DbErrorCode::Conflict,
            QStringLiteral("告警输入证据在核查后失效"), QStringLiteral("ALARM_EVIDENCE_EXPIRED")));
        *replayed = true;
        return Result::success();
    }
    if (version != expectedRowVersion || (!exists && expectedRowVersion != 0))
        return fail(error(DbErrorCode::Conflict, QStringLiteral("告警状态并发版本冲突"), QStringLiteral("ALARM_STATE_VERSION_CONFLICT")));
    bool shelvingChanged=false;
    if(exists){
        alarm::AlarmRuntimeRecord previous;
        if(!alarm::decodeAlarmRuntimeRecord(current.value(2).toByteArray(),&previous))
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("告警前态无效"),QStringLiteral("ALARM_PRIOR_STATE_INVALID")));
        auto before=alarm::encodeAlarmStateJson(previous)["state"].toObject();
        auto after=alarm::encodeAlarmStateJson(candidate)["state"].toObject();
        shelvingChanged=before["shelving"]!=after["shelving"];
        if(alarm::observationMono(rule)&&!transition){auto expected=previous.state;if(!candidate.state.synchronized&&candidate.state.indeterminate){expected.synchronized=false;expected.indeterminate=true;alarm::staleObservationMonoEvidence(expected);}alarm::AlarmStateMachine machine(rule);auto normalizedBefore=before;if(!candidate.state.synchronized&&candidate.state.indeterminate){normalizedBefore["synchronized"]=false;normalizedBefore["indeterminate"]=true;normalizedBefore["pendingActive"]=QJsonValue::Null;normalizedBefore["pendingSince"]=QJsonValue::Null;normalizedBefore["observationEvidence"]=*expected.observationEvidence;}auto normalizedAfter=after;for(const auto key:{"rowVersion","shelving"}){normalizedBefore.remove(key);normalizedAfter.remove(key);}if(normalizedBefore!=normalizedAfter)return fail(error(DbErrorCode::InvalidData,{},QStringLiteral("MONO_INPUT_REQUIRES_DURABLE_CONSUMER")));before["observationEvidence"]=normalizedBefore["observationEvidence"];}

        if(shelvingChanged){
            if(!candidate.state.synchronized && candidate.state.indeterminate){before["synchronized"]=false;before["indeterminate"]=true;before["pendingActive"]=QJsonValue::Null;before["pendingSince"]=QJsonValue::Null;}
            before.remove("shelving");after.remove("shelving");before.remove("rowVersion");after.remove("rowVersion");
            if(transition||!candidate.state.shelving||before!=after
                ||candidate.state.shelving->occurrenceId!=(candidate.state.shelving->ruleScope?rule.ruleId:previous.state.occurrenceId)
                ||(candidate.state.shelving->until.seconds>candidate.state.shelving->time.seconds
                   &&((!candidate.state.shelving->ruleScope&&!previous.state.active)||!previous.state.synchronized||previous.state.indeterminate)))
                return fail(error(DbErrorCode::InvalidData,QStringLiteral("搁置不得改变告警判定或确认"),QStringLiteral("ALARM_SHELVING_STATE_MISMATCH")));
        }
    }else if(candidate.state.shelving)return fail(error(DbErrorCode::InvalidData,QStringLiteral("搁置缺少告警前态"),QStringLiteral("ALARM_SHELVING_PRIOR_MISSING")));
    if (transition) {
        alarm::AlarmRuntimeRecord previous;
        if (!exists || !alarm::decodeAlarmRuntimeRecord(current.value(2).toByteArray(), &previous)
            || previous.state.rowVersion != expectedRowVersion
            || alarm::alarmRuleFingerprint(previous.rule) != alarm::alarmRuleFingerprint(rule))
            return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警转换缺少匹配的持久前态"), QStringLiteral("ALARM_TRANSITION_PRIOR_STATE_INVALID")));
        const auto before = alarm::encodeAlarmStateJson(previous)["state"].toObject();
        const auto after = alarm::encodeAlarmStateJson(candidate)["state"].toObject();
        const bool sameOccurrence = previous.state.occurrenceId == candidate.state.occurrenceId;
        bool valid = before["identity"] == after["identity"];
        if(alarm::observationMono(rule)){auto old=before,next=after;for(const auto key:{"rowVersion","acknowledged","acknowledgedBy","acknowledgementId","acknowledgedTime"}){old.remove(key);next.remove(key);}valid=transition->kind==alarm::AlarmTransitionKind::Acknowledged&&!previous.state.acknowledged&&sameOccurrence&&old==next;}
        else if(rule.calculation){
            const auto &old=previous.state,&next=candidate.state;valid=old.calculationEvidence&&next.calculationEvidence&&!old.connection&&!old.composite&&!next.connection&&!next.composite;
            if(transition->kind==alarm::AlarmTransitionKind::Acknowledged)valid=valid&&!old.acknowledged&&sameOccurrence&&old.active==next.active&&old.lastSequence==next.lastSequence&&before["calculationEvidence"]==after["calculationEvidence"];
            else {valid=valid&&old.synchronized&&!old.indeterminate&&next.synchronized&&!next.indeterminate&&next.lastSequence==old.lastSequence+1
                &&(*old.calculationEvidence)["executionId"]==(*next.calculationEvidence)["executionId"]&&(*old.calculationEvidence)["definitionSha256"]==(*next.calculationEvidence)["definitionSha256"];
                if(transition->kind==alarm::AlarmTransitionKind::Activated)valid=valid&&!old.active&&next.active&&!sameOccurrence;
                else valid=valid&&old.active&&!next.active&&sameOccurrence&&before["acknowledged"]==after["acknowledged"]&&before["acknowledgedBy"]==after["acknowledgedBy"]&&before["acknowledgementId"]==after["acknowledgementId"]&&before["acknowledgedTime"]==after["acknowledgedTime"];}
        }
        else if(alarm::connectionAlarm(rule)){
            const auto &old=previous.state;const auto &next=candidate.state;
            valid=old.connection&&next.connection;
            if(transition->kind==alarm::AlarmTransitionKind::Acknowledged)
                valid=valid&&before["identity"]==after["identity"]&&before["connection"]==after["connection"]
                    &&!old.acknowledged&&sameOccurrence&&old.active==next.active&&old.lastSequence==next.lastSequence;
            else if(transition->kind==alarm::AlarmTransitionKind::Activated)
                valid=valid&&old.synchronized&&!old.indeterminate&&!old.active&&next.active&&!sameOccurrence
                    &&before["identity"]==after["identity"]&&before["connection"]==after["connection"]
                    &&old.pendingActive&&*old.pendingActive&&old.pendingSince&&!next.pendingActive
                    &&old.lastSequence==next.lastSequence&&delayReached(*old.pendingSince,transition->processedTime,rule.activationDelayMillis);
            else
                valid=valid&&old.active&&!next.active&&sameOccurrence&&next.synchronized&&!next.indeterminate&&next.connection->connected
                    &&(old.connection->runtimeId!=next.connection->runtimeId||next.connection->sessionEpoch>old.connection->sessionEpoch
                        ||(next.connection->channel && (next.connection->sessionEpoch==old.connection->sessionEpoch && next.lastSequence>old.lastSequence)))
                    &&before["acknowledged"]==after["acknowledged"]&&before["acknowledgedBy"]==after["acknowledgedBy"]
                    &&before["acknowledgementId"]==after["acknowledgementId"]&&before["acknowledgedTime"]==after["acknowledgedTime"];
        } else if(rule.kind==alarm::AlarmConditionKind::CrossPoint){
            const auto &old=previous.state;const auto &next=candidate.state;
            valid=valid&&old.composite&&next.composite;
            if(transition->kind==alarm::AlarmTransitionKind::Acknowledged)
                valid=valid&&!old.acknowledged&&sameOccurrence&&old.active==next.active&&old.lastSequence==next.lastSequence&&before["composite"]==after["composite"];
            else {
                valid=valid&&old.synchronized&&next.synchronized&&!next.indeterminate
                    &&(next.lastSequence>old.lastSequence||(transition->inputId==u"cross-point-elapsed"&&next.lastSequence==old.lastSequence&&before["composite"]!=after["composite"]));
                if(transition->kind==alarm::AlarmTransitionKind::Activated)valid=valid&&!old.active&&next.active&&!sameOccurrence;
                else valid=valid&&old.active&&!next.active&&sameOccurrence&&before["acknowledged"]==after["acknowledged"]
                    &&before["acknowledgedBy"]==after["acknowledgedBy"]&&before["acknowledgementId"]==after["acknowledgementId"]&&before["acknowledgedTime"]==after["acknowledgedTime"];
            }
        } else if (transition->kind == alarm::AlarmTransitionKind::Acknowledged) {
            valid = valid && !previous.state.acknowledged && sameOccurrence
                && previous.state.active == candidate.state.active && previous.state.lastPoint && candidate.state.lastPoint
                && pointEvidence(previous.state.identity, *previous.state.lastPoint, previous.state.lastSequence)
                    == pointEvidence(candidate.state.identity, *candidate.state.lastPoint, candidate.state.lastSequence)
                && previous.state.lastSequence == candidate.state.lastSequence;
        } else {
            const bool timed=transition->inputId==u"alarm-delay" || (rule.kind==alarm::AlarmConditionKind::HeartbeatTimeout && transition->inputId==u"alarm-heartbeat-timeout");
            const bool desired=transition->kind==alarm::AlarmTransitionKind::Activated;
            const bool timerEvidence=timed && previous.state.pendingActive && previous.state.pendingSince
                && *previous.state.pendingActive==desired && !candidate.state.pendingActive
                && previous.state.lastPoint && candidate.state.lastPoint
                && candidate.state.lastSequence==previous.state.lastSequence
                && pointEvidence(previous.state.identity,*previous.state.lastPoint,previous.state.lastSequence)
                    == pointEvidence(candidate.state.identity,*candidate.state.lastPoint,candidate.state.lastSequence)
                && delayReached(*previous.state.pendingSince,transition->processedTime,
                    desired?rule.activationDelayMillis:rule.recoveryDelayMillis);
            valid = valid && previous.state.synchronized && candidate.state.synchronized && !candidate.state.indeterminate
                && (timed?timerEvidence:candidate.state.lastSequence > previous.state.lastSequence)
                && previous.state.lastPoint && candidate.state.lastPoint
                && previous.state.lastPoint->sourceGeneration == candidate.state.lastPoint->sourceGeneration;
            if (transition->kind == alarm::AlarmTransitionKind::Activated)
                valid = valid && !previous.state.active && !sameOccurrence;
            else valid = valid && previous.state.active && sameOccurrence
                && before["acknowledged"] == after["acknowledged"] && before["acknowledgedBy"] == after["acknowledgedBy"]
                && before["acknowledgementId"] == after["acknowledgementId"] && before["acknowledgedTime"] == after["acknowledgedTime"];
        }
        if (!valid) return fail(error(DbErrorCode::InvalidData,
            QStringLiteral("告警转换与持久前态不一致"), QStringLiteral("ALARM_TRANSITION_PRIOR_STATE_MISMATCH")));
    }
    if(rule.kind==alarm::AlarmConditionKind::CrossPoint&&candidate.state.synchronized&&!shelvingChanged
        &&(!transition||transition->kind!=alarm::AlarmTransitionKind::Acknowledged)){
        if(!candidate.state.composite)return fail(error(DbErrorCode::InvalidData,QStringLiteral("跨点证据缺失"),QStringLiteral("ALARM_COMPOSITE_EVIDENCE_INVALID")));
        for(const auto &operand:candidate.state.composite->operands){
            QSqlQuery source(m_impl->database);source.prepare(QStringLiteral("SELECT state_json FROM alarm_runtime_states WHERE project_id=? AND config_revision=? AND rule_id=? FOR UPDATE"));
            source.addBindValue(rule.projectId);source.addBindValue(rule.configRevision);source.addBindValue(operand.rule.ruleId);
            if(!source.exec())return fail(sqlError(QStringLiteral("无法核对跨点来源"),source.lastError(),QStringLiteral("MYSQL_ALARM_COMPOSITE_SOURCE_READ_FAILED")));
            alarm::AlarmRuntimeRecord saved;
            if(!source.next()||!alarm::decodeAlarmRuntimeRecord(source.value(0).toByteArray(),&saved)
                ||alarm::alarmRuleFingerprint(saved.rule)!=alarm::alarmRuleFingerprint(operand.rule)||saved.checkpointBytes!=operand.checkpoint)
                return fail(error(DbErrorCode::Conflict,QStringLiteral("跨点来源状态已变化"),QStringLiteral("ALARM_COMPOSITE_SOURCE_CHANGED")));
        }
    }
    current.finish();
    QSqlQuery write(m_impl->database);
    write.prepare(exists ? QStringLiteral("UPDATE alarm_runtime_states SET row_version=?, state_json=?, commit_digest=? "
        "WHERE project_id=? AND config_revision=? AND rule_id=? AND row_version=?")
        : QStringLiteral("INSERT INTO alarm_runtime_states (row_version,state_json,commit_digest,project_id,config_revision,rule_id) VALUES (?,?,?,?,?,?)"));
    write.addBindValue(QString::number(candidate.state.rowVersion)); write.addBindValue(stateBytes); write.addBindValue(digest);
    write.addBindValue(rule.projectId); write.addBindValue(rule.configRevision); write.addBindValue(rule.ruleId);
    if (exists) write.addBindValue(QString::number(expectedRowVersion));
    if (!write.exec()) return fail(sqlError(QStringLiteral("无法提交告警状态"), write.lastError(), QStringLiteral("MYSQL_ALARM_STATE_WRITE_FAILED")));
    if (write.numRowsAffected() != 1) return fail(error(DbErrorCode::Conflict,
        QStringLiteral("告警状态并发版本冲突"), QStringLiteral("ALARM_STATE_VERSION_CONFLICT")));
    if (transition) {
        QSqlQuery append(m_impl->database);
        append.prepare(QStringLiteral("INSERT INTO alarm_transitions (transition_id,project_id,config_revision,rule_id,transition_json) VALUES (?,?,?,?,?)"));
        append.addBindValue(transition->transitionId); append.addBindValue(rule.projectId); append.addBindValue(rule.configRevision);
        append.addBindValue(rule.ruleId); append.addBindValue(transitionBytes);
        if (!append.exec()) return fail(sqlError(QStringLiteral("无法提交告警转换及确认审计"), append.lastError(), QStringLiteral("MYSQL_ALARM_TRANSITION_WRITE_FAILED")));
        identity::audit::AuditEvent sharedAudit;
        sharedAudit.projectId=rule.projectId; sharedAudit.moduleId=QStringLiteral("alarm");
        sharedAudit.actorId=transition->operatorId.isEmpty()?QStringLiteral("system"):transition->operatorId;
        const auto action=transition->kind==alarm::AlarmTransitionKind::Acknowledged?QStringLiteral("alarm.ack"):
            transition->kind==alarm::AlarmTransitionKind::Activated?QStringLiteral("alarm.activated"):QStringLiteral("alarm.recovered");
        sharedAudit.action=action;sharedAudit.subjectType=QStringLiteral("alarm");sharedAudit.subjectId=rule.ruleId;
        sharedAudit.outcome=QStringLiteral("success");sharedAudit.occurredAtUtc=QDateTime::currentDateTimeUtc();
        sharedAudit.context=transition->auditContext;
        if(sharedAudit.context.sourceId.isEmpty())sharedAudit.context.sourceId=QStringLiteral("alarm.pipeline");
        sharedAudit.context.taskId=transition->transitionId;
        sharedAudit.context.configRevision=rule.configRevision;sharedAudit.context.reasonCode=QStringLiteral("ALARM_TRANSITION_COMMITTED");
        sharedAudit.details={{"ruleId",rule.ruleId},{"transitionId",transition->transitionId},
            {"pointId",transition->pointId},{"rowVersion",QString::number(candidate.state.rowVersion)}};
        const auto savedAudit=appendAuditWithinTransaction(m_impl->database,sharedAudit);
        if(!savedAudit)return fail(savedAudit.error());
    }
    if(shelvingChanged){
        const auto &operation=*candidate.state.shelving;
        identity::audit::AuditEvent audit;audit.projectId=rule.projectId;audit.moduleId="alarm";
        audit.actorId=operation.operatorId;audit.action="alarm.shelve";audit.subjectType="alarm";audit.subjectId=rule.ruleId;
        audit.outcome="success";audit.occurredAtUtc=QDateTime::currentDateTimeUtc();audit.context=operation.auditContext;
        if(audit.context.sourceId.isEmpty())audit.context.sourceId="alarm.pipeline";
        audit.context.taskId=operation.operationId;audit.context.configRevision=rule.configRevision;
        audit.context.reasonCode="ALARM_SHELVING_COMMITTED";
        audit.details={{"ruleId",rule.ruleId},{"pointId",rule.pointId},{"rowVersion",QString::number(candidate.state.rowVersion)},
            {"operationId",operation.operationId},{"shelvingScope",operation.ruleScope?"rule":"occurrence"},{"shelvingReason",operation.reason},
            {"validFrom",QDateTime::fromSecsSinceEpoch(operation.time.seconds,Qt::UTC).toString(Qt::ISODateWithMs)},
            {"validUntil",QDateTime::fromSecsSinceEpoch(operation.until.seconds,Qt::UTC).toString(Qt::ISODateWithMs)},
            {"afterDigest",QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(alarm::encodeAlarmShelving(operation)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex())}};
        const auto saved=appendAuditWithinTransaction(m_impl->database,audit);if(!saved)return fail(saved.error());
    }
    if(guard && !guard())return fail(error(DbErrorCode::Conflict,QStringLiteral("告警输入证据在提交前失效"),QStringLiteral("ALARM_EVIDENCE_EXPIRED")));
    return Result::success();
}
} // namespace powercommscada::persistence::mysql
