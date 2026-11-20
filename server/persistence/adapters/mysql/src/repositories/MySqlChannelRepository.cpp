#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/ForwardingPersistencePrivate.h"
#include "../infrastructure/CalculationPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <limits>

namespace powercommscada::persistence::mysql {
namespace {

DbError error(DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}

DbError sqlError(QString message, const QSqlError &source, QString fallback)
{
    bool numeric = false;
    const int code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062)
        return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return error(DbErrorCode::PermissionDenied, std::move(message),
                     QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return {DbErrorCode::Timeout, std::move(message),
                QStringLiteral("QMYSQL:%1").arg(code), true};
    if (source.type() == QSqlError::ConnectionError)
        return {DbErrorCode::Unavailable, std::move(message),
                source.nativeErrorCode().isEmpty()
                    ? std::move(fallback)
                    : QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()), true};
    return error(DbErrorCode::Internal, std::move(message),
                 source.nativeErrorCode().isEmpty()
                     ? std::move(fallback)
                     : QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()));
}

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

DbResult<std::optional<project::Channel>> readChannelRow(QSqlQuery &query)
{
    project::Channel channel;
    channel.projectId = query.value(0).toString();
    channel.revisionId = query.value(1).toString();
    channel.channelId = query.value(2).toString();
    channel.nodeId = query.value(3).toString();
    if (!project::parseChannelRole(query.value(4).toString(), &channel.role))
        return DbResult<std::optional<project::Channel>>::failure(error(
            DbErrorCode::InvalidData, QStringLiteral("数据库通道角色未知"),
            QStringLiteral("MYSQL_CHANNEL_ROLE_UNKNOWN")));
    channel.protocolId = query.value(5).toString();
    channel.enabled = query.value(6).toInt() != 0;
    channel.rowVersion = query.value(7).toULongLong();
    channel.createdAtUtc = utcDateTime(query.value(8));
    channel.updatedAtUtc = utcDateTime(query.value(9));
    if (!query.value(10).isNull()) {
        project::Iec104ClientSettings settings;
        QString configError;
        if (!project::decodeIec104ClientSettings(
                query.value(10).toString().toUtf8(), &settings, &configError))
            return DbResult<std::optional<project::Channel>>::failure(error(
                DbErrorCode::InvalidData, QStringLiteral("数据库通道协议参数无效"),
                QStringLiteral("MYSQL_CHANNEL_CONFIG_INVALID")));
        channel.iec104Client = std::move(settings);
    }
    QString validation;
    if (!project::validateChannel(channel, &validation))
        return DbResult<std::optional<project::Channel>>::failure(error(
            DbErrorCode::InvalidData, QStringLiteral("数据库通道记录无效：%1").arg(validation),
            QStringLiteral("MYSQL_CHANNEL_RECORD_INVALID")));
    return DbResult<std::optional<project::Channel>>::success(channel);
}

}  // namespace

class MySqlChannelRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        removeMySqlDatabase(connectionName);
    }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlChannelRepository::MySqlChannelRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
MySqlChannelRepository::~MySqlChannelRepository() = default;

DbResult<std::unique_ptr<MySqlChannelRepository>>
MySqlChannelRepository::connect(const MySqlProbeConfig &config,
                                QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable())
        return DbResult<std::unique_ptr<MySqlChannelRepository>>::failure(error(
            DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return DbResult<std::unique_ptr<MySqlChannelRepository>>::failure(error(
            DbErrorCode::InvalidData, QStringLiteral("MySQL 通道仓储连接参数不完整"),
            QStringLiteral("MYSQL_CHANNEL_CONFIG_INCOMPLETE")));
    const QString name = QStringLiteral("powercommscada-channel-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return DbResult<std::unique_ptr<MySqlChannelRepository>>::failure(sqlError(
            QStringLiteral("无法连接 MySQL 通道仓储"), impl->database.lastError(),
            QStringLiteral("MYSQL_CHANNEL_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return DbResult<std::unique_ptr<MySqlChannelRepository>>::failure(sqlError(
            QStringLiteral("无法设置 MySQL 通道仓储 UTC 时区"), timezone.lastError(),
            QStringLiteral("MYSQL_CHANNEL_TIMEZONE_FAILED")));
    return DbResult<std::unique_ptr<MySqlChannelRepository>>::success(
        std::unique_ptr<MySqlChannelRepository>(
            new MySqlChannelRepository(std::move(impl))));
}

DbResult<void> MySqlChannelRepository::lockDraft(
    const project::Channel &channel, quint64 expectedRevisionRowVersion)
{
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT project_id, revision_status, row_version FROM project_revisions "
        "WHERE revision_id=? FOR UPDATE"));
    query.addBindValue(channel.revisionId);
    if (!query.exec())
        return DbResult<void>::failure(sqlError(QStringLiteral("无法锁定草稿修订"),
            query.lastError(), QStringLiteral("MYSQL_CHANNEL_REVISION_LOCK_FAILED")));
    if (!query.next())
        return DbResult<void>::failure(error(DbErrorCode::NotFound,
            QStringLiteral("工程修订不存在"), QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    if (query.value(0).toString() != channel.projectId)
        return DbResult<void>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("通道工程与修订不一致"), QStringLiteral("CHANNEL_PROJECT_MISMATCH")));
    if (query.value(1).toString() != QStringLiteral("draft"))
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("已发布修订不可编辑"), QStringLiteral("REVISION_NOT_DRAFT")));
    if (query.value(2).toULongLong() != expectedRevisionRowVersion)
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("草稿修订版本已变化"), QStringLiteral("REVISION_ROW_VERSION_CONFLICT")));
    return DbResult<void>::success();
}

DbResult<void> MySqlChannelRepository::bumpRevision(
    QStringView revisionId, quint64 expectedRevisionRowVersion)
{
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "UPDATE project_revisions SET row_version=row_version+1, "
        "updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND row_version=? "
        "AND revision_status='draft'"));
    query.addBindValue(revisionId.toString());
    query.addBindValue(QVariant::fromValue(expectedRevisionRowVersion));
    if (!query.exec())
        return DbResult<void>::failure(sqlError(QStringLiteral("无法更新草稿修订版本"),
            query.lastError(), QStringLiteral("MYSQL_CHANNEL_REVISION_BUMP_FAILED")));
    if (query.numRowsAffected() != 1)
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("草稿修订版本已变化"), QStringLiteral("REVISION_ROW_VERSION_CONFLICT")));
    return DbResult<void>::success();
}

DbResult<project::Channel> MySqlChannelRepository::finishWrite(
    QStringView revisionId, QStringView channelId)
{
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        const bool unknown = source.type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return DbResult<project::Channel>::failure(error(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("通道提交结果未知，请按修订和通道 ID 查证")
                    : QStringLiteral("无法提交通道事务"),
            QStringLiteral("MYSQL_CHANNEL_COMMIT_FAILED")));
    }
    const auto stored = find(revisionId, channelId);
    if (!stored) return DbResult<project::Channel>::failure(stored.error());
    if (!stored.value()) return DbResult<project::Channel>::failure(error(
        DbErrorCode::CommitResultUnknown, QStringLiteral("提交后无法确认通道结果"),
        QStringLiteral("MYSQL_CHANNEL_RESULT_UNKNOWN")));
    return DbResult<project::Channel>::success(*stored.value());
}

DbResult<project::Channel> MySqlChannelRepository::createInDraft(
    const project::Channel &candidate, quint64 expectedRevisionRowVersion)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-channel-repository"));
    if (!thread) return DbResult<project::Channel>::failure(thread.error());
    project::Channel channel = candidate;
    channel.rowVersion = 1;
    channel.createdAtUtc = {};
    channel.updatedAtUtc = {};
    QString validation;
    if (!expectedRevisionRowVersion || !project::validateChannel(channel, &validation))
        return DbResult<project::Channel>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("通道参数无效：%1").arg(validation),
            QStringLiteral("CHANNEL_CREATE_INVALID")));
    if (!m_impl->database.transaction())
        return DbResult<project::Channel>::failure(sqlError(
            QStringLiteral("无法开始通道事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_CHANNEL_BEGIN_FAILED")));
    const auto locked = lockDraft(channel, expectedRevisionRowVersion);
    if (!locked) { m_impl->database.rollback(); return DbResult<project::Channel>::failure(locked.error()); }
    const auto calculationReferences=validateCalculationReferences(m_impl->database,channel.projectId,channel.revisionId,nullptr,&channel);
    if(!calculationReferences){m_impl->database.rollback();return DbResult<project::Channel>::failure(calculationReferences.error());}
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        channel.projectId, channel.revisionId, nullptr, &channel);
    if (!forwardingReferences) {
        m_impl->database.rollback();
        return DbResult<project::Channel>::failure(forwardingReferences.error());
    }
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "INSERT INTO project_channels (revision_id, channel_id, node_id, "
        "channel_role, protocol_id, enabled, row_version, created_at, updated_at, "
        "protocol_config) "
        "VALUES (?, ?, ?, ?, ?, ?, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), ?)"));
    query.addBindValue(channel.revisionId);
    query.addBindValue(channel.channelId);
    query.addBindValue(channel.nodeId);
    query.addBindValue(project::channelRoleName(channel.role));
    query.addBindValue(channel.protocolId);
    query.addBindValue(channel.enabled ? 1 : 0);
    query.addBindValue(channel.iec104Client
        ? QVariant(QString::fromUtf8(project::encodeIec104ClientSettings(
              *channel.iec104Client)))
        : QVariant());
    if (!query.exec()) {
        const DbError failure = sqlError(QStringLiteral("无法创建通道"), query.lastError(),
                                         QStringLiteral("MYSQL_CHANNEL_INSERT_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::Channel>::failure(failure);
    }
    query.finish();
    const auto bumped = bumpRevision(channel.revisionId, expectedRevisionRowVersion);
    if (!bumped) { m_impl->database.rollback(); return DbResult<project::Channel>::failure(bumped.error()); }
    return finishWrite(channel.revisionId, channel.channelId);
}

DbResult<std::optional<project::Channel>> MySqlChannelRepository::find(
    QStringView revisionId, QStringView channelId)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-channel-repository"));
    if (!thread) return DbResult<std::optional<project::Channel>>::failure(thread.error());
    if (revisionId.isEmpty() || revisionId.size() > 64
        || channelId.isEmpty() || channelId.size() > 64)
        return DbResult<std::optional<project::Channel>>::failure(error(
            DbErrorCode::InvalidData, QStringLiteral("通道查询参数无效"),
            QStringLiteral("CHANNEL_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT r.project_id, c.revision_id, c.channel_id, c.node_id, "
        "c.channel_role, c.protocol_id, c.enabled, c.row_version, "
        "c.created_at, c.updated_at, c.protocol_config FROM project_channels c "
        "JOIN project_revisions r ON r.revision_id=c.revision_id "
        "WHERE c.revision_id=? AND c.channel_id=?"));
    query.addBindValue(revisionId.toString());
    query.addBindValue(channelId.toString());
    if (!query.exec()) return DbResult<std::optional<project::Channel>>::failure(sqlError(
        QStringLiteral("无法读取通道"), query.lastError(), QStringLiteral("MYSQL_CHANNEL_READ_FAILED")));
    if (!query.next()) return DbResult<std::optional<project::Channel>>::success(std::nullopt);
    return readChannelRow(query);
}

DbResult<QList<project::Channel>> MySqlChannelRepository::list(
    QStringView revisionId, QStringView afterChannelId, int limit)
{
    using Result = DbResult<QList<project::Channel>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-channel-repository"));
    if (!thread) return Result::failure(thread.error());
    if (revisionId.isEmpty() || revisionId.size() > 64 || afterChannelId.size() > 64
        || limit < 1 || limit > 101)
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("通道分页参数无效"), QStringLiteral("CHANNEL_LIST_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT r.project_id, c.revision_id, c.channel_id, c.node_id, "
        "c.channel_role, c.protocol_id, c.enabled, c.row_version, "
        "c.created_at, c.updated_at, c.protocol_config FROM project_channels c "
        "JOIN project_revisions r ON r.revision_id=c.revision_id "
        "WHERE c.revision_id=? AND c.channel_id>? ORDER BY c.channel_id LIMIT ?"));
    query.addBindValue(revisionId.toString());
    query.addBindValue(afterChannelId.isEmpty() ? QStringLiteral("") : afterChannelId.toString());
    query.addBindValue(limit);
    if (!query.exec()) return Result::failure(sqlError(
        QStringLiteral("无法读取通道列表"), query.lastError(), QStringLiteral("MYSQL_CHANNEL_LIST_FAILED")));
    QList<project::Channel> channels;
    while (query.next()) {
        const auto channel = readChannelRow(query);
        if (!channel) return Result::failure(channel.error());
        channels.append(*channel.value());
    }
    return Result::success(std::move(channels));
}

DbResult<project::Channel> MySqlChannelRepository::updateInDraft(
    const project::Channel &candidate, quint64 expectedRevisionRowVersion,
    quint64 expectedChannelRowVersion)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-channel-repository"));
    if (!thread) return DbResult<project::Channel>::failure(thread.error());
    QString validation;
    if (!expectedRevisionRowVersion || !expectedChannelRowVersion
        || !project::validateChannel(candidate, &validation))
        return DbResult<project::Channel>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("通道修改参数无效：%1").arg(validation),
            QStringLiteral("CHANNEL_UPDATE_INVALID")));
    if (!m_impl->database.transaction())
        return DbResult<project::Channel>::failure(sqlError(
            QStringLiteral("无法开始通道修改事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_CHANNEL_UPDATE_BEGIN_FAILED")));
    const auto locked = lockDraft(candidate, expectedRevisionRowVersion);
    if (!locked) { m_impl->database.rollback(); return DbResult<project::Channel>::failure(locked.error()); }
    const auto calculationReferences=validateCalculationReferences(m_impl->database,candidate.projectId,candidate.revisionId,nullptr,&candidate);
    if(!calculationReferences){m_impl->database.rollback();return DbResult<project::Channel>::failure(calculationReferences.error());}
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        candidate.projectId, candidate.revisionId, nullptr, &candidate);
    if (!forwardingReferences) {
        m_impl->database.rollback();
        return DbResult<project::Channel>::failure(forwardingReferences.error());
    }
    // A node move must not orphan a point reference in a draft scene. Another
    // input on the original node may still satisfy the scene binding.
    QSqlQuery screenReferences(m_impl->database);
    screenReferences.prepare(QStringLiteral(
        "SELECT 1 FROM project_channels c JOIN logical_points p ON p.revision_id=c.revision_id "
        "JOIN project_screen_scenes s ON s.revision_id=p.revision_id "
        "WHERE c.revision_id=? AND c.channel_id=? AND c.node_id<>? "
        "AND JSON_CONTAINS(p.iec104_inputs, JSON_OBJECT('channelId', c.channel_id))=1 "
        "AND (JSON_CONTAINS(JSON_EXTRACT(CONVERT(s.scene_json USING utf8mb4), '$.elements[*].binding'), "
        "JSON_OBJECT('pointId', p.point_id, 'nodeId', c.node_id))=1 "
        "OR JSON_CONTAINS(JSON_EXTRACT(CONVERT(s.scene_json USING utf8mb4), '$.elements[*].statusBindings.*'), "
        "JSON_OBJECT('pointId', p.point_id, 'nodeId', c.node_id))=1) "
        "AND NOT EXISTS (SELECT 1 FROM project_channels other WHERE other.revision_id=p.revision_id "
        "AND other.channel_id<>c.channel_id AND other.node_id=c.node_id "
        "AND JSON_CONTAINS(p.iec104_inputs, JSON_OBJECT('channelId', other.channel_id))=1) LIMIT 1"));
    screenReferences.addBindValue(candidate.revisionId);
    screenReferences.addBindValue(candidate.channelId);
    screenReferences.addBindValue(candidate.nodeId);
    if (!screenReferences.exec()) {
        const auto failure = sqlError(QStringLiteral("无法核对通道的画面引用"), screenReferences.lastError(), QStringLiteral("MYSQL_CHANNEL_SCREEN_REFERENCES_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::Channel>::failure(failure);
    }
    if (screenReferences.next()) {
        m_impl->database.rollback();
        return DbResult<project::Channel>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("原节点逻辑点仍被画面引用，请先调整画面绑定再改变通道节点"), QStringLiteral("DRAFT_CHANNEL_REFERENCED")));
    }
    screenReferences.finish();
    QSqlQuery alarmReferences(m_impl->database);
    alarmReferences.prepare(QStringLiteral("SELECT a.node_id,a.enabled,c.protocol_id FROM project_alarm_rules a JOIN project_channels c ON c.revision_id=a.revision_id AND c.channel_id=a.channel_id WHERE a.revision_id=? AND a.channel_id=? LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));
    alarmReferences.addBindValue(candidate.revisionId); alarmReferences.addBindValue(candidate.channelId);
    if (!alarmReferences.exec()) {
        const auto failure = sqlError(QStringLiteral("无法核对通道告警引用"), alarmReferences.lastError(), QStringLiteral("MYSQL_CHANNEL_ALARM_REFERENCES_FAILED"));
        m_impl->database.rollback(); return DbResult<project::Channel>::failure(failure);
    }
    qsizetype alarmCount = 0;
    while (alarmReferences.next()) {
        if (++alarmCount > alarm::MaximumRevisionAlarmRules) {
            m_impl->database.rollback();
            return DbResult<project::Channel>::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("草稿告警引用记录超限"), QStringLiteral("DRAFT_ALARM_REFERENCE_INVALID")));
        }
        const bool enabled = alarmReferences.value(1).toInt() == 1;
        if ((alarmReferences.value(0).toString() != candidate.nodeId
                && (enabled || alarmReferences.value(0).toString() != u"unassigned"))
            || candidate.protocolId != alarmReferences.value(2).toString() || candidate.role == project::ChannelRole::Forward
            || (enabled && (!candidate.enabled || (candidate.protocolId == u"iec104" && !candidate.iec104Client)))) {
            m_impl->database.rollback();
            return DbResult<project::Channel>::failure(error(DbErrorCode::Conflict,
                QStringLiteral("通道仍被告警规则引用，请先调整告警规则再修改节点、协议或启用状态"), QStringLiteral("DRAFT_CHANNEL_ALARM_REFERENCED")));
        }
    }
    alarmReferences.finish();
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "UPDATE project_channels SET node_id=?, channel_role=?, protocol_id=?, "
        "enabled=?, protocol_config=?, row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND channel_id=? AND row_version=?"));
    query.addBindValue(candidate.nodeId);
    query.addBindValue(project::channelRoleName(candidate.role));
    query.addBindValue(candidate.protocolId);
    query.addBindValue(candidate.enabled ? 1 : 0);
    query.addBindValue(candidate.iec104Client
        ? QVariant(QString::fromUtf8(project::encodeIec104ClientSettings(
              *candidate.iec104Client)))
        : QVariant());
    query.addBindValue(candidate.revisionId);
    query.addBindValue(candidate.channelId);
    query.addBindValue(QVariant::fromValue(expectedChannelRowVersion));
    if (!query.exec()) {
        const DbError failure = sqlError(QStringLiteral("无法修改通道"), query.lastError(),
                                         QStringLiteral("MYSQL_CHANNEL_UPDATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::Channel>::failure(failure);
    }
    if (query.numRowsAffected() != 1) {
        query.finish();
        m_impl->database.rollback();
        const auto existing = find(candidate.revisionId, candidate.channelId);
        if (!existing) return DbResult<project::Channel>::failure(existing.error());
        return DbResult<project::Channel>::failure(error(
            existing.value() ? DbErrorCode::Conflict : DbErrorCode::NotFound,
            existing.value() ? QStringLiteral("通道版本已变化") : QStringLiteral("通道不存在"),
            existing.value() ? QStringLiteral("CHANNEL_ROW_VERSION_CONFLICT")
                             : QStringLiteral("CHANNEL_NOT_FOUND")));
    }
    query.finish();
    const auto bumped = bumpRevision(candidate.revisionId, expectedRevisionRowVersion);
    if (!bumped) { m_impl->database.rollback(); return DbResult<project::Channel>::failure(bumped.error()); }
    return finishWrite(candidate.revisionId, candidate.channelId);
}

DbResult<quint64> MySqlChannelRepository::deleteInDraft(
    QStringView projectId, QStringView revisionId, QStringView channelId,
    quint64 expectedRevisionRowVersion, quint64 expectedChannelRowVersion)
{
    using Result = DbResult<quint64>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-channel-repository"));
    if (!thread) return Result::failure(thread.error());
    if (projectId.isEmpty() || projectId.size() > 64
        || revisionId.isEmpty() || revisionId.size() > 64
        || channelId.isEmpty() || channelId.size() > 64
        || !expectedRevisionRowVersion || !expectedChannelRowVersion
        || expectedRevisionRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("通道删除参数无效"), QStringLiteral("CHANNEL_DELETE_INVALID")));
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始通道删除事务"),
            m_impl->database.lastError(), QStringLiteral("MYSQL_CHANNEL_DELETE_BEGIN_FAILED")));
    const auto failed = [this](DbError failure) {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    project::Channel identity;
    identity.projectId = projectId.toString();
    identity.revisionId = revisionId.toString();
    // Point writes take this same revision lock before validating their channel references.
    const auto locked = lockDraft(identity, expectedRevisionRowVersion);
    if (!locked) return failed(locked.error());
    const auto calculationReferences=validateCalculationReferences(m_impl->database,projectId,revisionId,nullptr,nullptr,channelId);
    if(!calculationReferences)return failed(calculationReferences.error());
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        projectId, revisionId, nullptr, nullptr, {}, channelId);
    if (!forwardingReferences) return failed(forwardingReferences.error());
    QSqlQuery channel(m_impl->database);
    channel.prepare(QStringLiteral(
        "SELECT row_version FROM project_channels WHERE revision_id=? AND channel_id=? FOR UPDATE"));
    channel.addBindValue(revisionId.toString());
    channel.addBindValue(channelId.toString());
    if (!channel.exec()) return failed(sqlError(QStringLiteral("无法核对通道版本"),
        channel.lastError(), QStringLiteral("MYSQL_CHANNEL_DELETE_READ_FAILED")));
    if (!channel.next()) return failed(error(DbErrorCode::NotFound,
        QStringLiteral("草稿通道不存在"), QStringLiteral("CHANNEL_NOT_FOUND")));
    if (channel.value(0).toULongLong() != expectedChannelRowVersion)
        return failed(error(DbErrorCode::Conflict, QStringLiteral("通道版本已变化"),
            QStringLiteral("CHANNEL_ROW_VERSION_CONFLICT")));
    channel.finish();
    QSqlQuery references(m_impl->database);
    references.prepare(QStringLiteral(
        "SELECT point_id FROM logical_points WHERE revision_id=? "
        "AND JSON_CONTAINS(iec104_inputs, JSON_OBJECT('channelId', ?))=1 LIMIT 1"));
    references.addBindValue(revisionId.toString());
    references.addBindValue(channelId.toString());
    if (!references.exec()) return failed(sqlError(QStringLiteral("无法核对通道引用"),
        references.lastError(), QStringLiteral("MYSQL_CHANNEL_REFERENCES_READ_FAILED")));
    if (references.next()) return failed(error(DbErrorCode::Conflict,
        QStringLiteral("通道仍被逻辑点引用，请先移除输入绑定（含禁用绑定）"),
        QStringLiteral("CHANNEL_REFERENCED")));
    references.finish();
    QSqlQuery removed(m_impl->database);
    removed.prepare(QStringLiteral(
        "DELETE FROM project_channels WHERE revision_id=? AND channel_id=? AND row_version=?"));
    removed.addBindValue(revisionId.toString());
    removed.addBindValue(channelId.toString());
    removed.addBindValue(QVariant::fromValue(expectedChannelRowVersion));
    if (!removed.exec()) return failed(sqlError(QStringLiteral("无法删除草稿通道"),
        removed.lastError(), QStringLiteral("MYSQL_CHANNEL_DELETE_FAILED")));
    if (removed.numRowsAffected() != 1)
        return failed(error(DbErrorCode::Conflict, QStringLiteral("通道版本已变化"),
            QStringLiteral("CHANNEL_ROW_VERSION_CONFLICT")));
    removed.finish();
    const auto bumped = bumpRevision(revisionId, expectedRevisionRowVersion);
    if (!bumped) return failed(bumped.error());
    if (!m_impl->database.commit()) {
        const bool unknown = m_impl->database.lastError().type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return Result::failure(error(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("删除提交结果未知，请重新读取草稿核验")
                    : QStringLiteral("无法提交通道删除事务"),
            QStringLiteral("MYSQL_CHANNEL_DELETE_COMMIT_FAILED")));
    }
    return Result::success(expectedRevisionRowVersion + 1);
}

}  // namespace powercommscada::persistence::mysql
