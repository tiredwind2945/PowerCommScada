#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/AlarmMmsSourcePrivate.h"
#include "../infrastructure/CalculatedAlarmSourcePrivate.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include <QJsonArray>
#include <QSet>

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

#include <array>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError error(DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}
DbError sqlError(QString message, const QSqlError &source, QString diagnostic)
{
    bool numeric = false;
    const auto code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062) return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return error(DbErrorCode::PermissionDenied, std::move(message), QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return {DbErrorCode::Timeout, std::move(message), QStringLiteral("QMYSQL:%1").arg(code), true};
    if (source.type() == QSqlError::ConnectionError)
        return {DbErrorCode::Unavailable, std::move(message), std::move(diagnostic), true};
    return error(DbErrorCode::Internal, std::move(message), std::move(diagnostic));
}
bool id(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
const QString selectRule = QStringLiteral(
    "SELECT r.project_id, a.revision_id, a.rule_id, a.node_id, a.rule_version, "
    "a.point_id, a.binding_id, a.channel_id, a.enabled, a.row_version, a.conditions_json "
    "FROM project_alarm_rules a JOIN project_revisions r ON r.revision_id=a.revision_id ");
using RuleRow = std::array<QVariant, 11>;
RuleRow readRow(const QSqlQuery &query)
{
    RuleRow row;
    for (qsizetype index = 0; index < qsizetype(row.size()); ++index) row[index] = query.value(int(index));
    return row;
}
bool sameRows(const QList<RuleRow> &left, const QList<RuleRow> &right)
{
    if (left.size() != right.size()) return false;
    for (qsizetype row = 0; row < left.size(); ++row)
        for (size_t column = 0; column < left[row].size(); ++column) {
            const auto &a = left[row][column], &b = right[row][column];
            // QVariant equality can convert types or equate NULL and an empty
            // value. Both distinctions are part of the stored rule evidence.
            if (a.metaType() != b.metaType() || a.isNull() != b.isNull() || a != b) return false;
        }
    return true;
}
DbResult<alarm::AlarmRuleRecord> readRule(const RuleRow &row)
{
    using Result = DbResult<alarm::AlarmRuleRecord>;
    const auto payload = row[10].toByteArray();
    if (payload.isEmpty() || payload.size() > alarm::MaximumAlarmRuleBytes)
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库告警规则过大"), QStringLiteral("MYSQL_ALARM_RULE_INVALID")));
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(payload, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库告警规则 JSON 无效"), QStringLiteral("MYSQL_ALARM_RULE_INVALID")));
    auto object = document.object();
    const QStringList metadata{"projectId", "configRevision", "ruleId", "nodeId", "ruleVersion", "pointId", "bindingId", "channelId"};
    for (const auto &key : metadata) {
        if (object.contains(key))
            return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("告警规则条件包含重复归属字段"), QStringLiteral("MYSQL_ALARM_RULE_INVALID")));
    }
    const bool calculated=object["schemaVersion"]==QJsonValue(10);
    for (int index = 0; index < metadata.size(); ++index){if(calculated&&(index==3||index==6||index==7)){if(!row[index].isNull())return Result::failure(error(DbErrorCode::InvalidData,QStringLiteral("计算规则不能有采集归属"),QStringLiteral("CALCULATED_ALARM_SOURCE_INVALID")));continue;}object[metadata[index]] = row[index].toString();}
    alarm::AlarmRuleRecord record;
    record.enabled = row[8].toInt() == 1;
    record.rowVersion = row[9].toULongLong();
    if ((row[8].toInt() != 0 && row[8].toInt() != 1)
        || !alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact), &record.rule)
        || !alarm::validateAlarmRuleRecord(record))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库告警规则校验失败"), QStringLiteral("MYSQL_ALARM_RULE_INVALID")));
    return Result::success(std::move(record));
}
bool matchesType(alarm::AlarmConditionKind kind, QStringView type)
{
    using Kind = alarm::AlarmConditionKind;
    return kind == Kind::CrossPoint || kind == Kind::ChannelConnectionLost || kind == Kind::NodeConnectionLost || kind == Kind::QualityAbnormal
        || ((kind == Kind::BooleanEquals || kind == Kind::HeartbeatTimeout) && type == u"single_point")
        || (kind == Kind::DoublePointEquals && type == u"double_point")
        || ((kind == Kind::AnalogHigh || kind == Kind::AnalogLow || kind == Kind::IntegerHigh || kind == Kind::IntegerLow) && type == u"analog");
}
}

class MySqlAlarmRuleRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl() { database.close(); database = QSqlDatabase(); removeMySqlDatabase(connectionName); }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
    struct DecodedList {
        QString projectId, revisionId;
        QList<RuleRow> rows;
        QList<alarm::AlarmRuleRecord> records;
    };
    // One bounded entry per repository; SQL is always read before reuse.
    std::optional<DecodedList> decodedList;
};
MySqlAlarmRuleRepository::MySqlAlarmRuleRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlAlarmRuleRepository::~MySqlAlarmRuleRepository() = default;

DbResult<std::unique_ptr<MySqlAlarmRuleRepository>> MySqlAlarmRuleRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlAlarmRuleRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || !config.port || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("MySQL 告警规则仓储连接参数不完整"), QStringLiteral("MYSQL_ALARM_RULE_CONFIG_INCOMPLETE")));
    auto impl = std::make_unique<Impl>(QStringLiteral("powercommscada-alarm-rule-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    impl->database = registerMySqlDatabase(impl->connectionName);
    impl->database.setHostName(config.host); impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName); impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 告警规则仓储"), impl->database.lastError(), QStringLiteral("MYSQL_ALARM_RULE_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置告警规则仓储 UTC 时区"), timezone.lastError(), QStringLiteral("MYSQL_ALARM_RULE_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlAlarmRuleRepository>(new MySqlAlarmRuleRepository(std::move(impl))));
}

DbResult<std::optional<alarm::AlarmRuleRecord>> MySqlAlarmRuleRepository::find(
    QStringView projectId, QStringView revisionId, QStringView ruleId)
{
    using Result = DbResult<std::optional<alarm::AlarmRuleRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-rule-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId) || !id(revisionId) || !id(ruleId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("告警规则查询标识无效"), QStringLiteral("ALARM_RULE_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectRule + QStringLiteral("WHERE r.project_id=? AND a.revision_id=? AND a.rule_id=? LIMIT 1"));
    query.addBindValue(projectId.toString()); query.addBindValue(revisionId.toString()); query.addBindValue(ruleId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取告警规则"), query.lastError(), QStringLiteral("MYSQL_ALARM_RULE_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readRule(readRow(query)); if (!record) return Result::failure(record.error());
    return Result::success(record.takeValue());
}
DbResult<QList<alarm::AlarmRuleRecord>> MySqlAlarmRuleRepository::list(QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<QList<alarm::AlarmRuleRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-rule-repository"));
    if (!thread) return Result::failure(thread.error());
    const auto fail = [this](DbError reason) {
        m_impl->decodedList.reset(); return Result::failure(std::move(reason));
    };
    if (!id(projectId) || !id(revisionId))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警规则列表标识无效"), QStringLiteral("ALARM_RULE_LIST_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectRule + QStringLiteral("WHERE r.project_id=? AND a.revision_id=? ORDER BY a.rule_id LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));
    query.addBindValue(projectId.toString()); query.addBindValue(revisionId.toString());
    if (!query.exec()) return fail(sqlError(QStringLiteral("无法读取告警规则列表"), query.lastError(), QStringLiteral("MYSQL_ALARM_RULE_LIST_FAILED")));
    QList<RuleRow> rows;
    while (query.next()) {
        if (rows.size() >= alarm::MaximumRevisionAlarmRules)
            return fail(error(DbErrorCode::CapacityExceeded, QStringLiteral("工程修订超过 10000 条告警规则上限"), QStringLiteral("ALARM_RULE_LIST_LIMIT")));
        auto row = readRow(query);
        const auto payload = row[10].toByteArray();
        if (payload.isEmpty() || payload.size() > alarm::MaximumAlarmRuleBytes)
            return fail(error(DbErrorCode::InvalidData, QStringLiteral("数据库告警规则过大"), QStringLiteral("MYSQL_ALARM_RULE_INVALID")));
        rows.append(std::move(row));
    }
    if (query.lastError().isValid())
        return fail(sqlError(QStringLiteral("无法读取告警规则列表"), query.lastError(), QStringLiteral("MYSQL_ALARM_RULE_LIST_FAILED")));
    query.finish();
    const auto &cached = m_impl->decodedList;
    if (cached && cached->projectId == projectId && cached->revisionId == revisionId && sameRows(cached->rows, rows))
        return Result::success(cached->records);
    QList<alarm::AlarmRuleRecord> records;
    for (const auto &row : rows) {
        auto record = readRule(row); if (!record) return fail(record.error());
        records.append(record.takeValue());
    }
    if (!alarm::validateAlarmRuleDependencies(records))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警规则依赖无效"), QStringLiteral("ALARM_INHIBITION_INVALID")));
    m_impl->decodedList = Impl::DecodedList{projectId.toString(), revisionId.toString(), std::move(rows), records};
    return Result::success(std::move(records));
}
DbResult<alarm::AlarmRuleSaveResult> MySqlAlarmRuleRepository::saveDraft(
    const alarm::AlarmRuleRecord &candidate, quint64 expectedRuleRowVersion, quint64 expectedRevisionRowVersion)
{
    using Result = DbResult<alarm::AlarmRuleSaveResult>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-alarm-rule-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!alarm::validateAlarmRuleRecord(candidate) || !expectedRevisionRowVersion
        || expectedRevisionRowVersion == std::numeric_limits<quint64>::max()
        || expectedRuleRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("告警规则或并发版本参数无效"), QStringLiteral("ALARM_RULE_SAVE_INVALID")));
    if (!m_impl->database.transaction()) return Result::failure(sqlError(QStringLiteral("无法开始告警规则事务"), m_impl->database.lastError(), QStringLiteral("MYSQL_ALARM_RULE_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) { m_impl->database.rollback(); return Result::failure(std::move(failure)); };
    const auto &rule = candidate.rule;
    QSqlQuery project(m_impl->database);
    project.prepare(QStringLiteral("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR UPDATE")); project.addBindValue(rule.projectId);
    if (!project.exec()) return fail(sqlError(QStringLiteral("无法锁定告警规则工程"), project.lastError(), QStringLiteral("MYSQL_ALARM_RULE_PROJECT_LOCK_FAILED")));
    if (!project.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程不存在"), QStringLiteral("PROJECT_NOT_FOUND")));
    const auto active = project.value(0).toString(); const auto status = project.value(1).toString();
    if (status != u"active" && status != u"pending_activation")
        return fail(error(DbErrorCode::Conflict, QStringLiteral("工程已停用，不能保存告警规则草稿"), QStringLiteral("ALARM_RULE_PROJECT_UNAVAILABLE")));
    project.finish();
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral("SELECT project_id,based_on_revision_id,revision_status,row_version FROM project_revisions WHERE revision_id=? FOR UPDATE")); revision.addBindValue(rule.configRevision);
    if (!revision.exec()) return fail(sqlError(QStringLiteral("无法锁定告警规则草稿"), revision.lastError(), QStringLiteral("MYSQL_ALARM_RULE_REVISION_LOCK_FAILED")));
    if (!revision.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程修订不存在"), QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != rule.projectId)
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警规则修订不属于该工程"), QStringLiteral("ALARM_RULE_PROJECT_MISMATCH")));
    if (revision.value(1).toString() != active || revision.value(2).toString() != u"draft" || revision.value(3).toULongLong() != expectedRevisionRowVersion)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("修订已变化、不是当前基线草稿或已经发布"), QStringLiteral("ALARM_RULE_REVISION_CONFLICT")));
    revision.finish();
    if(rule.calculation){auto valid=calculated_alarm_source::validate(m_impl->database,rule);if(!valid)return fail(valid.error());
    }else {
    QSqlQuery source(m_impl->database);
    source.prepare(QStringLiteral("SELECT p.point_type,p.iec104_inputs,c.node_id,c.enabled,c.channel_role,c.protocol_id,c.protocol_config FROM logical_points p JOIN project_channels c ON c.revision_id=p.revision_id AND c.channel_id=? WHERE p.revision_id=? AND p.point_id=? LIMIT 1"));
    source.addBindValue(rule.channelId); source.addBindValue(rule.configRevision); source.addBindValue(rule.pointId);
    if (!source.exec()) return fail(sqlError(QStringLiteral("无法核对告警规则点位来源"), source.lastError(), QStringLiteral("MYSQL_ALARM_RULE_SOURCE_READ_FAILED")));
    if (!source.next()) return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警规则点位或通道不存在"), QStringLiteral("ALARM_RULE_SOURCE_INVALID")));
    QVector<project::Iec104InputBinding> inputs;
    if (!project::decodeIec104InputBindings(source.value(1).toString().toUtf8(), &inputs)
        || (source.value(2).toString() != rule.nodeId && (candidate.enabled || rule.nodeId != u"unassigned"))
        || (source.value(4).toString() != u"acquisition" && source.value(4).toString() != u"bidirectional")
        || (source.value(5).toString() != u"iec104" && source.value(5).toString() != u"iec61850") || !matchesType(alarm::alarmRuleSourceKind(rule), source.value(0).toString())
        || (candidate.enabled && source.value(3).toInt() != 1))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警规则类型、节点或通道来源无效"), QStringLiteral("ALARM_RULE_SOURCE_INVALID")));
    project::Iec104ClientSettings settings;
    if (source.value(5).toString() == u"iec104" && candidate.enabled && !project::decodeIec104ClientSettings(source.value(6).toString().toUtf8(), &settings))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("启用的告警规则缺少有效通道配置"), QStringLiteral("ALARM_RULE_SOURCE_INVALID")));
    bool bound = source.value(5).toString() == u"iec61850"
        && inputs.isEmpty() && alarm_mms_private::currentSource(m_impl->database,rule,expectedRevisionRowVersion);
    if (source.value(5).toString() == u"iec104") for (const auto &binding : inputs) if (binding.bindingId == rule.bindingId && binding.channelId == rule.channelId && (!candidate.enabled || binding.enabled)
        && ((alarm::alarmRuleSourceKind(rule) != alarm::AlarmConditionKind::IntegerHigh && alarm::alarmRuleSourceKind(rule) != alarm::AlarmConditionKind::IntegerLow)
            || binding.typeId == 11 || binding.typeId == 12 || binding.typeId == 35)
        && (rule.kind != alarm::AlarmConditionKind::Compound
            || (alarm::alarmRuleSourceKind(rule) != alarm::AlarmConditionKind::AnalogHigh && alarm::alarmRuleSourceKind(rule) != alarm::AlarmConditionKind::AnalogLow)
            || (binding.typeId != 11 && binding.typeId != 12 && binding.typeId != 35))) bound = true;
    if (!bound) return fail(error(DbErrorCode::InvalidData, QStringLiteral("告警规则输入绑定不存在或未启用"), QStringLiteral("ALARM_RULE_SOURCE_INVALID")));
    source.finish();
    }
    if (!expectedRuleRowVersion) {
        QSqlQuery count(m_impl->database); count.prepare(QStringLiteral("SELECT COUNT(*) FROM project_alarm_rules WHERE revision_id=?")); count.addBindValue(rule.configRevision);
        if (!count.exec() || !count.next()) return fail(sqlError(QStringLiteral("无法检查告警规则容量"), count.lastError(), QStringLiteral("MYSQL_ALARM_RULE_COUNT_FAILED")));
        if (count.value(0).toULongLong() >= quint64(alarm::MaximumRevisionAlarmRules))
            return fail(error(DbErrorCode::CapacityExceeded, QStringLiteral("工程修订最多 10000 条告警规则"), QStringLiteral("ALARM_RULE_COUNT_LIMIT")));
    }
    auto directory = list(rule.projectId, rule.configRevision);
    if (!directory) return fail(directory.error());
    auto records = directory.takeValue();
    records.removeIf([&](const auto &entry) { return entry.rule.ruleId == rule.ruleId; });
    records.append(candidate);
    if (!alarm::validateAlarmRuleDependencies(records))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("条件规则必须同节点且绑定有效，不能形成组合/抑制链或停用正在被引用的来源"), QStringLiteral("ALARM_INHIBITION_INVALID")));
    auto conditions = QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object();
    for (const auto &key : {"projectId", "configRevision", "ruleId", "nodeId", "ruleVersion", "pointId", "bindingId", "channelId"}) conditions.remove(key);
    QSqlQuery write(m_impl->database);
    if (!expectedRuleRowVersion) write.prepare(QStringLiteral("INSERT INTO project_alarm_rules (node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,revision_id,rule_id,row_version) VALUES (?,?,?,?,?,?,?,?,?,1)"));
    else write.prepare(QStringLiteral("UPDATE project_alarm_rules SET node_id=?,rule_version=?,point_id=?,binding_id=?,channel_id=?,enabled=?,conditions_json=?,row_version=row_version+1 WHERE revision_id=? AND rule_id=? AND row_version=?"));
    write.addBindValue(rule.calculation?QVariant(QMetaType::fromType<QString>()):QVariant(rule.nodeId)); write.addBindValue(rule.ruleVersion); write.addBindValue(rule.pointId); write.addBindValue(rule.calculation?QVariant(QMetaType::fromType<QString>()):QVariant(rule.bindingId)); write.addBindValue(rule.calculation?QVariant(QMetaType::fromType<QString>()):QVariant(rule.channelId)); write.addBindValue(candidate.enabled ? 1 : 0);
    write.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact)); write.addBindValue(rule.configRevision); write.addBindValue(rule.ruleId);
    if (expectedRuleRowVersion) write.addBindValue(QVariant::fromValue(expectedRuleRowVersion));
    if (!write.exec()) return fail(sqlError(QStringLiteral("无法保存告警规则"), write.lastError(), QStringLiteral("MYSQL_ALARM_RULE_WRITE_FAILED")));
    if (write.numRowsAffected() != 1) return fail(error(DbErrorCode::Conflict, QStringLiteral("告警规则已被修改或不存在"), QStringLiteral("ALARM_RULE_ROW_VERSION_CONFLICT")));
    write.finish();
    QSqlQuery bump(m_impl->database); bump.prepare(QStringLiteral("UPDATE project_revisions SET row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND row_version=? AND revision_status='draft'"));
    bump.addBindValue(rule.configRevision); bump.addBindValue(QVariant::fromValue(expectedRevisionRowVersion));
    if (!bump.exec()) return fail(sqlError(QStringLiteral("无法更新告警规则草稿版本"), bump.lastError(), QStringLiteral("MYSQL_ALARM_RULE_REVISION_BUMP_FAILED")));
    if (bump.numRowsAffected() != 1) return fail(error(DbErrorCode::Conflict, QStringLiteral("草稿版本已变化"), QStringLiteral("ALARM_RULE_REVISION_CONFLICT")));
    bump.finish();
    if (!m_impl->database.commit()) {
        const bool unknown = m_impl->database.lastError().type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return Result::failure(error(unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("告警规则提交结果未知，请按工程、修订和规则 ID 查证") : QStringLiteral("无法提交告警规则事务"), QStringLiteral("MYSQL_ALARM_RULE_COMMIT_FAILED")));
    }
    auto saved = candidate; saved.rowVersion = expectedRuleRowVersion + 1;
    return Result::success({std::move(saved), expectedRevisionRowVersion + 1});
}
} // namespace powercommscada::persistence::mysql
