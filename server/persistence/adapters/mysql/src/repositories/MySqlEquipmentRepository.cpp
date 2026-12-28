#include "../infrastructure/EquipmentPersistencePrivate.h"
#include "EquipmentDraftWritePrivate.h"
#include "powercommscada/equipment/EquipmentScope.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/Channel.h"
#include "../infrastructure/AuxiliaryDefaultAlarmsPrivate.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/screens/ScreenScene.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QSet>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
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
    if (numeric && code == 1062)
        return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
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
QByteArray digest(QByteArrayView bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}
const QString selectDirectory = QStringLiteral(
    "SELECT r.project_id,d.revision_id,d.row_version,d.directory_json "
    "FROM project_equipment_directories d JOIN project_revisions r ON r.revision_id=d.revision_id ");
const QString selectOperation = QStringLiteral(
    "SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,"
    "saved_directory_row_version,saved_revision_row_version,created_at "
    "FROM project_equipment_operations ");
DbResult<equipment::EquipmentDirectoryRecord> readDirectory(const QSqlQuery &query)
{
    using Result = DbResult<equipment::EquipmentDirectoryRecord>;
    equipment::EquipmentDirectoryRecord record;
    record.projectId = query.value(0).toString();
    record.revisionId = query.value(1).toString();
    record.rowVersion = query.value(2).toULongLong();
    record.directoryJson = query.value(3).toByteArray();
    record.sha256 = digest(record.directoryJson);
    if (!record.rowVersion || !equipment::validateEquipmentDirectoryRecord(record))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库设备目录无效"), QStringLiteral("MYSQL_EQUIPMENT_DIRECTORY_INVALID")));
    return Result::success(std::move(record));
}
DbResult<equipment::EquipmentOperationRecord> readOperation(const QSqlQuery &query)
{
    using Result = DbResult<equipment::EquipmentOperationRecord>;
    equipment::EquipmentOperationRecord operation;
    operation.projectId = query.value(0).toString();
    operation.revisionId = query.value(1).toString();
    operation.operationId = query.value(2).toString();
    operation.actorUserId = query.value(3).toString();
    operation.requestSha256 = QByteArray::fromHex(query.value(4).toByteArray());
    operation.contentSha256 = QByteArray::fromHex(query.value(5).toByteArray());
    operation.directoryRowVersion = query.value(6).toULongLong();
    operation.revisionRowVersion = query.value(7).toULongLong();
    operation.createdAtUtc = query.value(8).toDateTime();
    operation.createdAtUtc.setTimeZone(QTimeZone::UTC);
    if (!equipment::validateEquipmentOperationRecord(operation))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库设备操作回执无效"), QStringLiteral("MYSQL_EQUIPMENT_OPERATION_INVALID")));
    return Result::success(std::move(operation));
}
bool matchesPointType(const equipment::EquipmentPointReference &reference, QStringView type)
{
    for (const auto allowed : reference.allowedPointTypes)
        if (equipment::pointSemanticName(allowed) == type) return true;
    return false;
}
QByteArray requestDigest(const equipment::EquipmentDirectoryRecord &record, quint64 directoryVersion,
                        quint64 revisionVersion, QStringView operationId, QStringView actorUserId)
{
    QJsonObject request{
        {"projectId", record.projectId}, {"revisionId", record.revisionId},
        {"operationId", operationId.toString()}, {"actorUserId", actorUserId.toString()},
        {"contentSha256", QString::fromLatin1(record.sha256.toHex())},
        {"expectedDirectoryRowVersion", QString::number(directoryVersion)},
        {"expectedRevisionRowVersion", QString::number(revisionVersion)}};
    if(!record.templateApplications.isEmpty())request.insert("templateApplications",record.templateApplications);
    return digest(QJsonDocument(request).toJson(QJsonDocument::Compact));
}
DbResult<bool> applyFixedTemplateSuggestions(QSqlDatabase &db,const equipment::EquipmentDirectoryRecord &candidate,const equipment::EquipmentDirectory &directory)
{
    using Result=DbResult<bool>;
    const auto reject=[](DbErrorCode code,const QString&message){return Result::failure(error(code,message,QStringLiteral("EQUIPMENT_TEMPLATE_APPLICATION_INVALID")));};
    if(candidate.templateApplications.size()>16)return reject(DbErrorCode::CapacityExceeded,QStringLiteral("单设备模板应用最多16条建议"));
    QSet<QString> devices,keys,targets;QHash<QString,QVariantList> pointRows;
    for(const auto&value:candidate.templateApplications) {
        if(!value.isObject())return reject(DbErrorCode::InvalidData,QStringLiteral("模板应用项格式无效"));
        const auto a=value.toObject();const QStringList fields{"equipmentId","slotId","mode","targetId","expectedPointRowVersion","replaceHistory"};
        if(a.size()!=fields.size())return reject(DbErrorCode::InvalidData,QStringLiteral("模板应用项字段无效"));
        for(auto i=a.begin();i!=a.end();++i)if(!fields.contains(i.key()))return reject(DbErrorCode::InvalidData,QStringLiteral("模板应用包含未知字段"));
        const auto equipmentId=a["equipmentId"].toString(),slotId=a["slotId"].toString(),mode=a["mode"].toString(),targetId=a["targetId"].toString();
        bool ok=false;const auto expected=a["expectedPointRowVersion"].toString().toULongLong(&ok);
        if(!ok||!expected||a["expectedPointRowVersion"]!=QString::number(expected)||!id(equipmentId)||!id(slotId)||!id(targetId)||!a["replaceHistory"].isBool()||(mode!=u"alarm"&&mode!=u"history"))return reject(DbErrorCode::InvalidData,QStringLiteral("模板应用身份或并发版本无效"));
        devices.insert(equipmentId);if(devices.size()>1)return reject(DbErrorCode::CapacityExceeded,QStringLiteral("原子策略应用仅允许一台设备，批量请逐台确认"));
        const equipment::Equipment*device=nullptr;for(const auto&d:directory.equipment)if(d.equipmentId==equipmentId)device=&d;
        if(!device||!device->projectTemplate)return reject(DbErrorCode::InvalidData,QStringLiteral("模板应用设备缺少固定版本"));
        const auto pin=*device->projectTemplate;QString definitionSlot;
        for(const auto&m:pin["slots"].toArray())if(m.toObject()["slotId"]==slotId)definitionSlot=m.toObject()["definitionId"].toString();
        QJsonObject definition;
        if(directory.projectTemplates)for(const auto&v:(*directory.projectTemplates)["versions"].toArray()){const auto version=v.toObject();if(version["templateId"]==pin["templateId"]&&version["versionId"]==pin["versionId"])definition=version["definition"].toObject();}
        QJsonObject hint;for(const auto&v:definition["suggestions"].toArray())if(v.toObject()["slotId"]==definitionSlot)hint=v.toObject()[mode].toObject();
        QString pointId;for(const auto&b:device->pointBindings)if(b.slotId==slotId)pointId=b.pointId;
        if(hint.isEmpty()||pointId.isEmpty())return reject(DbErrorCode::InvalidData,QStringLiteral("模板建议不存在或目标槽尚未绑定"));
        const auto key=pointId+u'/'+mode;if(keys.contains(key)||targets.contains(mode+u'/'+targetId))return reject(DbErrorCode::InvalidData,QStringLiteral("同点同类建议或目标重复"));keys.insert(key);targets.insert(mode+u'/'+targetId);
        if(!pointRows.contains(pointId)) {
            QSqlQuery q(db);q.prepare(QStringLiteral("SELECT point_type,row_version,iec104_inputs,history_policy,unit FROM logical_points WHERE revision_id=? AND point_id=? FOR UPDATE"));q.addBindValue(candidate.revisionId);q.addBindValue(pointId);
            if(!q.exec())return Result::failure(sqlError(QStringLiteral("无法核对模板策略点位"),q.lastError(),QStringLiteral("MYSQL_TEMPLATE_POINT_READ_FAILED")));
            if(!q.next())return reject(DbErrorCode::InvalidData,QStringLiteral("模板策略点位不存在"));QVariantList row;for(int i=0;i<5;++i)row.append(q.value(i));pointRows.insert(pointId,row);
        }
        const auto row=pointRows[pointId];if(row[1].toULongLong()!=expected)return reject(DbErrorCode::Conflict,QStringLiteral("模板策略点位已变化，请重做预览"));
        if(mode==u"history") {
            if(targetId!=pointId||(!row[3].isNull()&&!a["replaceHistory"].toBool()))return reject(DbErrorCode::Conflict,QStringLiteral("已有历史默认保持，替换必须明确确认"));
            history::HistoryRecordPolicy policy;
            if(!project::decodeHistoryRecordPolicy(QJsonDocument(hint).toJson(QJsonDocument::Compact),&policy)
                ||(row[0].toString()!=u"analog"&&hint["floatDeadband"]!=0)
                ||(row[0].toString()==u"counter"&&hint["inputSource"]=="events"))return reject(DbErrorCode::InvalidData,QStringLiteral("模板历史策略与点类型不符"));
            QSqlQuery write(db);write.prepare(QStringLiteral("UPDATE logical_points SET history_policy=?,row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND point_id=? AND row_version=?"));write.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(policy)));write.addBindValue(candidate.revisionId);write.addBindValue(pointId);write.addBindValue(QVariant::fromValue(expected));
            if(!write.exec())return Result::failure(sqlError(QStringLiteral("无法保存模板历史策略"),write.lastError(),QStringLiteral("MYSQL_TEMPLATE_HISTORY_WRITE_FAILED")));
            if(write.numRowsAffected()!=1)return reject(DbErrorCode::Conflict,QStringLiteral("模板历史策略并发冲突"));
        } else {
            if(a["replaceHistory"].toBool())return reject(DbErrorCode::InvalidData,QStringLiteral("告警建议不接受历史替换选项"));
            QVector<project::Iec104InputBinding> inputs;
            if(!project::decodeIec104InputBindings(row[2].toByteArray(),&inputs))return reject(DbErrorCode::InvalidData,QStringLiteral("模板告警来源格式无效"));
            QVector<project::Iec104InputBinding> enabled;for(const auto&i:inputs)if(i.enabled)enabled.append(i);
            if(enabled.size()!=1)return reject(DbErrorCode::InvalidData,QStringLiteral("模板告警需唯一启用IEC104来源"));const auto input=enabled[0];
            QSqlQuery channel(db);channel.prepare(QStringLiteral("SELECT node_id,enabled,channel_role,protocol_id,protocol_config FROM project_channels WHERE revision_id=? AND channel_id=?"));channel.addBindValue(candidate.revisionId);channel.addBindValue(input.channelId);
            if(!channel.exec())return Result::failure(sqlError(QStringLiteral("无法核对模板告警通道"),channel.lastError(),QStringLiteral("MYSQL_TEMPLATE_CHANNEL_READ_FAILED")));
            project::Iec104ClientSettings settings;
            if(!channel.next()||channel.value(1).toInt()!=1||(channel.value(2).toString()!=u"acquisition"&&channel.value(2).toString()!=u"bidirectional")||channel.value(3).toString()!=u"iec104"||!project::decodeIec104ClientSettings(channel.value(4).toByteArray(),&settings))return reject(DbErrorCode::InvalidData,QStringLiteral("模板告警需有效已分配IEC104采集通道"));
            const auto node=channel.value(0).toString();if(!id(node)||node==u"unassigned")return reject(DbErrorCode::InvalidData,QStringLiteral("模板告警节点未分配"));
            QJsonObject rule=hint;rule["schemaVersion"]=3;rule["projectId"]=candidate.projectId;rule["configRevision"]=candidate.revisionId;rule["ruleId"]=targetId;rule["ruleVersion"]="v1";rule["pointId"]=pointId;rule["bindingId"]=input.bindingId;rule["channelId"]=input.channelId;rule["nodeId"]=node;
            if(!rule.contains("booleanValue"))rule["booleanValue"]=true;if(!rule.contains("doublePointValue"))rule["doublePointValue"]="on";if(!rule.contains("threshold"))rule["threshold"]=0;if(!rule.contains("hysteresis"))rule["hysteresis"]=0;
            alarm::AlarmRule typed;
            if(!alarm::decodeAlarmRule(QJsonDocument(rule).toJson(QJsonDocument::Compact),&typed)||!alarm::validateAlarmRule(typed))return reject(DbErrorCode::InvalidData,QStringLiteral("模板普通告警参数无效"));
            const auto kind=hint["kind"].toString(),type=row[0].toString();const bool integerSource=input.typeId==11||input.typeId==12||input.typeId==35;
            if((kind==u"booleanEquals"&&type!=u"single_point")||(kind==u"doublePointEquals"&&type!=u"double_point")||(kind.startsWith(u"analog")&&(type!=u"analog"||integerSource))||(kind.startsWith(u"integer")&&(type!=u"analog"||!integerSource)))return reject(DbErrorCode::InvalidData,QStringLiteral("模板告警类型与真实输入不符"));
            if(kind==u"booleanEquals") {bool matched=false;for(const auto&r:definition["roles"].toArray())if(r.toObject()["slotId"]==definitionSlot&&r.toObject()["activeValue"]==hint["booleanValue"])matched=true;if(!matched)return reject(DbErrorCode::InvalidData,QStringLiteral("模板告警有效原值与显式角色极性不符"));}
            const auto payload=alarm_storage::encodeConditions(typed);
            QSqlQuery count(db);count.prepare(QStringLiteral("SELECT COUNT(*) FROM project_alarm_rules WHERE revision_id=?"));count.addBindValue(candidate.revisionId);if(!count.exec()||!count.next())return Result::failure(sqlError(QStringLiteral("无法核对模板告警容量"),count.lastError(),QStringLiteral("MYSQL_TEMPLATE_ALARM_COUNT_FAILED")));if(count.value(0).toULongLong()>=quint64(alarm::MaximumRevisionAlarmRules))return reject(DbErrorCode::CapacityExceeded,QStringLiteral("模板告警超出10000条预算"));
            QSqlQuery duplicate(db);duplicate.prepare(QStringLiteral("SELECT rule_id FROM project_alarm_rules WHERE revision_id=? AND point_id=? AND binding_id=? AND channel_id=? AND conditions_json=? LIMIT 1"));duplicate.addBindValue(candidate.revisionId);duplicate.addBindValue(pointId);duplicate.addBindValue(input.bindingId);duplicate.addBindValue(input.channelId);duplicate.addBindValue(QString::fromUtf8(payload));if(!duplicate.exec())return Result::failure(sqlError(QStringLiteral("无法核对模板重复策略"),duplicate.lastError(),QStringLiteral("MYSQL_TEMPLATE_ALARM_DUPLICATE_FAILED")));if(duplicate.next())return reject(DbErrorCode::Conflict,QStringLiteral("该点已有相同告警建议，请核对原规则"));
            QSqlQuery write(db);write.prepare(QStringLiteral("INSERT INTO project_alarm_rules (node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,revision_id,rule_id,row_version) VALUES (?,?,?,?,?,0,?,?,?,1)"));write.addBindValue(node);write.addBindValue(QStringLiteral("v1"));write.addBindValue(pointId);write.addBindValue(input.bindingId);write.addBindValue(input.channelId);write.addBindValue(QString::fromUtf8(payload));write.addBindValue(candidate.revisionId);write.addBindValue(targetId);
            if(!write.exec())return Result::failure(sqlError(QStringLiteral("无法保存模板告警建议"),write.lastError(),QStringLiteral("MYSQL_TEMPLATE_ALARM_WRITE_FAILED")));
        }
    }
    return Result::success(true);
}

} // namespace

class MySqlEquipmentRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl() { database.close(); database = QSqlDatabase(); removeMySqlDatabase(connectionName); }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};
MySqlEquipmentRepository::MySqlEquipmentRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlEquipmentRepository::~MySqlEquipmentRepository() = default;

DbResult<std::unique_ptr<MySqlEquipmentRepository>> MySqlEquipmentRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlEquipmentRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || !config.port || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("MySQL 设备仓储连接参数不完整"), QStringLiteral("MYSQL_EQUIPMENT_CONFIG_INCOMPLETE")));
    auto impl = std::make_unique<Impl>(QStringLiteral("powercommscada-equipment-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    impl->database = registerMySqlDatabase(impl->connectionName);
    impl->database.setHostName(config.host); impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName); impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 设备仓储"), impl->database.lastError(), QStringLiteral("MYSQL_EQUIPMENT_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置设备仓储 UTC 时区"), timezone.lastError(), QStringLiteral("MYSQL_EQUIPMENT_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlEquipmentRepository>(new MySqlEquipmentRepository(std::move(impl))));
}

DbResult<std::optional<equipment::EquipmentDirectoryRecord>> MySqlEquipmentRepository::find(
    QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<std::optional<equipment::EquipmentDirectoryRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-equipment-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId) || !id(revisionId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("设备目录查询标识无效"), QStringLiteral("EQUIPMENT_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectDirectory + QStringLiteral("WHERE r.project_id=? AND d.revision_id=? LIMIT 1"));
    query.addBindValue(projectId.toString()); query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取设备目录"), query.lastError(), QStringLiteral("MYSQL_EQUIPMENT_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readDirectory(query); if (!record) return Result::failure(record.error());
    return Result::success(record.takeValue());
}
DbResult<std::optional<equipment::EquipmentDirectoryRecord>> MySqlEquipmentRepository::findPublished(QStringView projectId)
{
    using Result = DbResult<std::optional<equipment::EquipmentDirectoryRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-equipment-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("已发布设备目录查询标识无效"), QStringLiteral("EQUIPMENT_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectDirectory + QStringLiteral("JOIN projects p ON p.project_id=r.project_id AND p.active_revision_id=r.revision_id "
        "WHERE p.project_id=? AND p.project_status='active' AND r.revision_status='published' LIMIT 1"));
    query.addBindValue(projectId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取已发布设备目录"), query.lastError(), QStringLiteral("MYSQL_EQUIPMENT_PUBLISHED_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readDirectory(query); if (!record) return Result::failure(record.error());
    return Result::success(record.takeValue());
}
namespace {
DbResult<std::optional<equipment::EquipmentOperationRecord>> lookupOperation(
    QSqlDatabase &db, QStringView projectId, QStringView operationId)
{
    using Result = DbResult<std::optional<equipment::EquipmentOperationRecord>>;
    if (!id(projectId) || !id(operationId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("设备操作查询标识无效"), QStringLiteral("EQUIPMENT_OPERATION_QUERY_INVALID")));
    QSqlQuery query(db);
    query.prepare(selectOperation + QStringLiteral("WHERE project_id=? AND operation_id=? LIMIT 1"));
    query.addBindValue(projectId.toString()); query.addBindValue(operationId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法查证设备操作"), query.lastError(), QStringLiteral("MYSQL_EQUIPMENT_OPERATION_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto operation = readOperation(query); if (!operation) return Result::failure(operation.error());
    return Result::success(operation.takeValue());
}

// The screen editor may append an explicitly modelled pending device. All
// existing catalogue fields, bindings, templates and locations remain unchanged.
// For rollback compare in reverse, using only the original server-side snapshot.
bool wiringOnly(const equipment::EquipmentDirectory &before, const equipment::EquipmentDirectory &after)
{
    if (!after.primaryWiring || after.equipment.size() < before.equipment.size()) return false;
    QHash<QString, QString> kinds;
    for (const auto &member : after.primaryWiring->devices)
        kinds.insert(member.equipmentId, member.kind);
    for (auto i = before.equipment.size(); i < after.equipment.size(); ++i) {
        const auto &item = after.equipment.at(i);
        if (kinds.value(item.equipmentId) != item.category || !item.areaId.isEmpty()
            || item.configurationStatus != equipment::ConfigurationStatus::Pending
            || !item.attributeDefinitions.isEmpty() || !item.attributeValues.isEmpty()
            || !item.pointSlots.isEmpty() || !item.pointBindings.isEmpty() || item.auxiliaryMonitoring
            || item.cardTemplate || item.projectTemplate || item.runtimeStatistics || item.auxiliarySpatial)
            return false;
    }
    auto previous = after;
    previous.equipment.resize(before.equipment.size());
    previous.primaryWiring = before.primaryWiring;
    return equipment::encodeEquipmentDirectory(previous) == equipment::encodeEquipmentDirectory(before);
}

} // namespace

DbResult<std::optional<equipment::EquipmentOperationRecord>> MySqlEquipmentRepository::findOperation(
    QStringView projectId, QStringView operationId)
{
    using Result = DbResult<std::optional<equipment::EquipmentOperationRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-equipment-repository"));
    if (!thread) return Result::failure(thread.error());
    return lookupOperation(m_impl->database, projectId, operationId);
}

DbResult<equipment::EquipmentSaveResult> MySqlEquipmentRepository::saveDraft(
    const equipment::EquipmentDirectoryRecord &candidate, quint64 expectedDirectoryRowVersion,
    quint64 expectedRevisionRowVersion, QStringView operationId, QStringView actorUserId, std::function<bool()> authorize)
{
    using Result = DbResult<equipment::EquipmentSaveResult>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-equipment-repository"));
    if (!thread) return Result::failure(thread.error());
    return writeEquipmentDraft(m_impl->database, candidate, expectedDirectoryRowVersion,
                               expectedRevisionRowVersion, operationId, actorUserId, authorize, nullptr);
}

DbResult<equipment::EquipmentSaveResult> writeEquipmentDraft(
    QSqlDatabase &db, const equipment::EquipmentDirectoryRecord &candidate,
    quint64 expectedDirectoryRowVersion, quint64 expectedRevisionRowVersion,
    QStringView operationId, QStringView actorUserId,
    const std::function<bool()> &authorize, WiringBatchWrite *batch)
{
    using Result = DbResult<equipment::EquipmentSaveResult>;
    equipment::EquipmentDirectory directory;
    if (!equipment::validateEquipmentDirectoryRecord(candidate)
        || !equipment::decodeEquipmentDirectory(candidate.directoryJson, &directory)
        || !id(operationId) || !id(actorUserId) || !expectedRevisionRowVersion
        || expectedRevisionRowVersion == std::numeric_limits<quint64>::max()
        || expectedDirectoryRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("设备目录或并发版本参数无效"), QStringLiteral("EQUIPMENT_SAVE_INVALID")));
    auto canonical = candidate;
    canonical.directoryJson = equipment::encodeEquipmentDirectory(directory);
    canonical.sha256 = digest(canonical.directoryJson);
    QDeadlineTimer budget(20000);
    const auto requestSha = batch ? batch->requestSha256
        : requestDigest(canonical, expectedDirectoryRowVersion, expectedRevisionRowVersion, operationId, actorUserId);
    if (!batch && !db.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始设备目录事务"), db.lastError(), QStringLiteral("MYSQL_EQUIPMENT_BEGIN_FAILED")));
    const auto fail = [&](DbError failure) {
        if (!batch && !db.rollback()) db.close();
        return Result::failure(std::move(failure));
    };
    // All configuration writers share this lock order. The operation lookup is
    // inside the project lock, so concurrent retries cannot apply twice.
    QSqlQuery project(db);
    project.prepare(QStringLiteral("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR UPDATE"));
    project.addBindValue(candidate.projectId);
    if (!project.exec()) return fail(sqlError(QStringLiteral("无法锁定设备工程"), project.lastError(), QStringLiteral("MYSQL_EQUIPMENT_PROJECT_LOCK_FAILED")));
    if (!project.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程不存在"), QStringLiteral("PROJECT_NOT_FOUND")));
    const auto active = project.value(0).toString(); const auto projectStatus = project.value(1).toString();
    project.finish();
    auto prior = lookupOperation(db, candidate.projectId, operationId);
    if (!prior) return fail(prior.error());
    if (prior.value()) {
        // A joint replay has already been resolved by the outer receipt.
        if (batch || prior.value()->requestSha256 != requestSha || prior.value()->actorUserId != actorUserId)
            return fail(error(DbErrorCode::Conflict, QStringLiteral("操作 ID 已被不同内容或操作者使用"), QStringLiteral("EQUIPMENT_OPERATION_CONFLICT")));
        db.rollback();
        const auto &receipt = *prior.value();
        return Result::success({receipt.projectId, receipt.revisionId, receipt.operationId,
            receipt.directoryRowVersion, receipt.revisionRowVersion, receipt.contentSha256, true});
    }
    if (projectStatus != u"active" && projectStatus != u"pending_activation")
        return fail(error(DbErrorCode::Conflict, QStringLiteral("工程已停用，不能保存设备草稿"), QStringLiteral("EQUIPMENT_PROJECT_UNAVAILABLE")));
    QSqlQuery revision(db);
    revision.prepare(QStringLiteral("SELECT project_id,based_on_revision_id,revision_status,row_version FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(candidate.revisionId);
    if (!revision.exec()) return fail(sqlError(QStringLiteral("无法锁定设备草稿"), revision.lastError(), QStringLiteral("MYSQL_EQUIPMENT_REVISION_LOCK_FAILED")));
    if (!revision.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程修订不存在"), QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != candidate.projectId)
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("设备目录修订不属于该工程"), QStringLiteral("EQUIPMENT_PROJECT_MISMATCH")));
    if (revision.value(1).toString() != active || revision.value(2).toString() != u"draft"
        || revision.value(3).toULongLong() != expectedRevisionRowVersion)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("修订已变化、不是当前基线草稿或已经发布"), QStringLiteral("EQUIPMENT_REVISION_CONFLICT")));
    revision.finish();
    QSqlQuery current(db);
    current.prepare(QStringLiteral("SELECT row_version,directory_json FROM project_equipment_directories WHERE revision_id=? FOR UPDATE"));
    current.addBindValue(candidate.revisionId);
    if (!current.exec()) return fail(sqlError(QStringLiteral("无法锁定设备目录"), current.lastError(), QStringLiteral("MYSQL_EQUIPMENT_DIRECTORY_LOCK_FAILED")));
    const bool hasCurrent = current.next();
    const auto actualDirectoryVersion = hasCurrent ? current.value(0).toULongLong() : quint64(0);
    equipment::EquipmentDirectory previous;
    if (hasCurrent && (!equipment::decodeEquipmentDirectory(current.value(1).toByteArray(), &previous)
        || previous.projectId != candidate.projectId))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("原设备目录损坏，不能覆盖"), QStringLiteral("MYSQL_EQUIPMENT_DIRECTORY_INVALID")));
    current.finish();
    if (actualDirectoryVersion != expectedDirectoryRowVersion)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("设备目录已被修改，请重新读取"), QStringLiteral("EQUIPMENT_DIRECTORY_CONFLICT")));
    if(!candidate.templateLibraryBaseSha256.isEmpty()&&candidate.templateLibraryBaseSha256!=digest(QJsonDocument(previous.projectTemplates.value_or(QJsonObject{})).toJson(QJsonDocument::Compact)))
        return fail(error(DbErrorCode::Conflict,QStringLiteral("模板库在授权核对后已变化，请重新读取"),QStringLiteral("EQUIPMENT_TEMPLATE_AUTHORIZATION_BASE_CHANGED")));
    // Older full-directory editors must not implicitly discard wiring.
    // Removing all primary members requires an explicit empty model.
    if (batch) {
        if (!hasCurrent || !(batch->restoring ? wiringOnly(directory, previous) : wiringOnly(previous, directory)))
            return fail(error(DbErrorCode::InvalidData, QStringLiteral("联合保存只允许修改一次接线并新增待组态一次设备"),
                              QStringLiteral("SCREEN_WIRING_SCOPE_INVALID")));
        batch->before = QJsonDocument::fromJson(equipment::encodeEquipmentDirectory(previous)).object();
        batch->after = directory;
    } else if (previous.primaryWiring && !directory.primaryWiring)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("设备目录存在一次接线，请保留模型或显式清空接线"),
                          QStringLiteral("EQUIPMENT_WIRING_OMITTED")));
    if ((!batch || !batch->restoring) && previous.primaryWiring && previous.primaryWiring->schemes
        && !previous.primaryWiring->schemes->isEmpty() && directory.primaryWiring && !directory.primaryWiring->schemes)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("一次接线已保存方案，请保留方案或显式清空方案列表"),
                          QStringLiteral("EQUIPMENT_SCHEMES_OMITTED")));
    if (!equipment::validateProjectTemplateTransition(previous, directory))
        return fail(error(DbErrorCode::Conflict, QStringLiteral("模板版本不可删除、改写或采用停用版本"), QStringLiteral("EQUIPMENT_TEMPLATE_TRANSITION_INVALID")));
    // Deleting a container cannot silently cascade through hidden children.
    // Engineers first move or delete leaves in a separate, versioned operation.
    QSet<QString> stationIds;
    QSet<QString> areaIds;
    for (const auto &station : directory.stations) stationIds.insert(station.stationId);
    for (const auto &area : directory.areas) areaIds.insert(area.areaId);
    for (const auto &station : previous.stations) {
        if (stationIds.contains(station.stationId)) continue;
        for (const auto &area : previous.areas)
            if (area.stationId == station.stationId)
                return fail(error(DbErrorCode::Conflict, QStringLiteral("非空站点不能级联删除，请先处理下级对象"), QStringLiteral("EQUIPMENT_CONTAINER_NOT_EMPTY")));
        for (const auto &item : previous.equipment)
            if (item.stationId == station.stationId)
                return fail(error(DbErrorCode::Conflict, QStringLiteral("非空站点不能级联删除，请先处理下级对象"), QStringLiteral("EQUIPMENT_CONTAINER_NOT_EMPTY")));
    }
    for (const auto &area : previous.areas) {
        if (areaIds.contains(area.areaId)) continue;
        for (const auto &child : previous.areas)
            if (child.parentAreaId == area.areaId)
                return fail(error(DbErrorCode::Conflict, QStringLiteral("非空区域不能级联删除，请先处理下级对象"), QStringLiteral("EQUIPMENT_CONTAINER_NOT_EMPTY")));
        for (const auto &item : previous.equipment)
            if (item.areaId == area.areaId)
                return fail(error(DbErrorCode::Conflict, QStringLiteral("非空区域不能级联删除，请先处理下级对象"), QStringLiteral("EQUIPMENT_CONTAINER_NOT_EMPTY")));
    }
    QSet<QString> equipmentIds;
    for (const auto &item : directory.equipment) equipmentIds.insert(item.equipmentId);
    const auto siteCheck=validateSiteOwners(db,candidate.revisionId,directory);
    if(!siteCheck)return fail(siteCheck.error());
    // Revisioned primary ownership is separate from UI slot bindings. Removing
    // its target must first be an explicit ownership change, under the same
    // project lock, rather than leaving an invalid draft that cannot be repaired
    // through the bounded per-point API.
    QSqlQuery primaryOwners(db);
    primaryOwners.prepare(QStringLiteral("SELECT point_id,owner_type,owner_id FROM project_point_assignments WHERE revision_id=? ORDER BY point_id LIMIT 10001 FOR UPDATE"));
    primaryOwners.addBindValue(candidate.revisionId);
    if(!primaryOwners.exec())return fail(sqlError(QStringLiteral("无法核对点主归属引用"),primaryOwners.lastError(),QStringLiteral("MYSQL_EQUIPMENT_PRIMARY_OWNER_READ_FAILED")));
    qsizetype ownerRows=0;
    while(primaryOwners.next()) {
        if(++ownerRows>equipment::MaximumPointAssignments||budget.hasExpired())return fail(error(DbErrorCode::CapacityExceeded,QStringLiteral("主归属引用核对超过完整检查预算"),QStringLiteral("EQUIPMENT_PRIMARY_OWNER_LIMIT")));
        const auto type=primaryOwners.value(1).toString(),owner=primaryOwners.value(2).toString();
        const bool exists=type==u"unassigned"?owner.isEmpty():type==u"station"?stationIds.contains(owner):type==u"area"?areaIds.contains(owner):type==u"equipment"?equipmentIds.contains(owner):false;
        if(!exists)return fail(error(DbErrorCode::Conflict,QStringLiteral("目录对象仍是逻辑点主归属，请先明确迁移或取消主归属"),QStringLiteral("EQUIPMENT_PRIMARY_OWNER_REFERENCED")));
    }
    primaryOwners.finish();
    QHash<QString, QStringList> removedScopeIds;
    for (const auto &station : previous.stations)
        if (!stationIds.contains(station.stationId)) removedScopeIds[QStringLiteral("station")].append(station.stationId);
    for (const auto &area : previous.areas)
        if (!areaIds.contains(area.areaId)) removedScopeIds[QStringLiteral("area")].append(area.areaId);
    for (const auto &item : previous.equipment)
        if (!equipmentIds.contains(item.equipmentId)) removedScopeIds[QStringLiteral("equipment")].append(item.equipmentId);
    // Scope references are immediate IAM state, including disabled bindings.
    // IAM administration shares the project lock, so no scope can appear
    // between this check and the configuration commit.
    for (auto ids = removedScopeIds.begin(); ids != removedScopeIds.end(); ++ids) {
        ids->sort();
        for (qsizetype offset = 0; offset < ids->size(); offset += 256) {
            if (budget.hasExpired())
                return fail(error(DbErrorCode::Timeout, QStringLiteral("设备保存超过任务预算，配置已回滚"), QStringLiteral("EQUIPMENT_SAVE_TIMEOUT")));
            const auto count = qMin(qsizetype(256), ids->size() - offset);
            QStringList placeholders;
            for (qsizetype index = 0; index < count; ++index) placeholders.append(QStringLiteral("?"));
            QSqlQuery scope(db);
            scope.prepare(QStringLiteral("SELECT binding_id FROM iam_subject_role_scope_bindings WHERE project_id=? AND scope_type=? AND scope_id IN (")
                + placeholders.join(u',') + QStringLiteral(") LIMIT 1 FOR UPDATE"));
            scope.addBindValue(candidate.projectId); scope.addBindValue(ids.key());
            for (qsizetype index = 0; index < count; ++index) scope.addBindValue((*ids)[offset + index]);
            if (!scope.exec())
                return fail(sqlError(QStringLiteral("无法核对设备目录的授权范围引用"), scope.lastError(), QStringLiteral("MYSQL_EQUIPMENT_SCOPE_READ_FAILED")));
            if (scope.next())
                return fail(error(DbErrorCode::Conflict, QStringLiteral("目录对象仍被授权范围引用，请先处理范围绑定"), QStringLiteral("EQUIPMENT_SCOPE_REFERENCED")));
        }
    }
    const auto references = equipment::equipmentPointReferences(directory);
    // The joint path validates the post-edit drawing set after writing all
    // members. The pre-edit drawings may still refer to devices being removed.
    if (!batch) {
        QSqlQuery scenes(db);scenes.prepare(QStringLiteral("SELECT scene_json FROM project_screen_scenes WHERE revision_id=? LIMIT 101"));scenes.addBindValue(candidate.revisionId);
        if(!scenes.exec())return fail(sqlError(QStringLiteral("无法核对画面设备引用"),scenes.lastError(),QStringLiteral("MYSQL_EQUIPMENT_SCREEN_READ_FAILED")));
        qsizetype screenCount=0,screenBytes=0;
        while(scenes.next()){
            const auto raw=scenes.value(0).toByteArray();screenBytes+=raw.size();QJsonObject scene;QString validation;
            if(++screenCount>screens::MaximumRevisionScreens||screenBytes>screens::MaximumScreenListBytes||!screens::decodeScreenScene(raw,&scene)
                ||!screens::validateScreenEquipmentReferences(scene,directory,&validation, screens::ScreenEquipmentCheck::DirectoryDraftEdit))
                return fail(error(DbErrorCode::Conflict,QStringLiteral("目录变更影响画面设备或底图位置，请先处理关联画面"),QStringLiteral("EQUIPMENT_SCREEN_REFERENCED")));
        }
    }
    QHash<QString, QPair<QString, QString>> pointSemantics;
    QSet<QString> distinctPoints;
    for (const auto &reference : references) distinctPoints.insert(reference.pointId);
    auto pointIds = distinctPoints.values();
    std::sort(pointIds.begin(), pointIds.end());
    // A bounded batch avoids one database round trip per slot. Stable point
    // ordering also preserves the lock order used by configuration transactions.
    constexpr qsizetype pointBatchSize = 256;
    for (qsizetype offset = 0; offset < pointIds.size(); offset += pointBatchSize) {
        if (budget.hasExpired())
            return fail(error(DbErrorCode::Timeout, QStringLiteral("设备保存超过任务预算，配置已回滚"), QStringLiteral("EQUIPMENT_SAVE_TIMEOUT")));
        const auto count = qMin(pointBatchSize, pointIds.size() - offset);
        QStringList placeholders;
        for (qsizetype index = 0; index < count; ++index) placeholders.append(QStringLiteral("?"));
        QSqlQuery point(db);
        point.prepare(QStringLiteral("SELECT point_id,point_type,unit FROM logical_points WHERE revision_id=? AND point_id IN (")
            + placeholders.join(u',') + QStringLiteral(") ORDER BY point_id FOR UPDATE"));
        point.addBindValue(candidate.revisionId);
        for (qsizetype index = 0; index < count; ++index) point.addBindValue(pointIds[offset + index]);
        if (!point.exec()) return fail(sqlError(QStringLiteral("无法核对设备槽点位"), point.lastError(), QStringLiteral("MYSQL_EQUIPMENT_POINT_READ_FAILED")));
        qsizetype found = 0;
        while (point.next()) {
            ++found;
            pointSemantics.insert(point.value(0).toString(), {point.value(1).toString(), point.value(2).toString()});
        }
        if (point.lastError().isValid())
            return fail(sqlError(QStringLiteral("设备槽点位读取中断"), point.lastError(), QStringLiteral("MYSQL_EQUIPMENT_POINT_READ_FAILED")));
        if (found != count)
            return fail(error(DbErrorCode::InvalidData, QStringLiteral("设备槽点位不存在"), QStringLiteral("EQUIPMENT_POINT_REFERENCE_INVALID")));
    }
    for (const auto &reference : references) {
        const auto semantic = pointSemantics.constFind(reference.pointId);
        if (semantic == pointSemantics.cend() || !matchesPointType(reference, semantic->first)
            || (!reference.unit.isEmpty() && reference.unit != semantic->second))
            return fail(error(DbErrorCode::InvalidData, QStringLiteral("设备槽点位不存在、类型或单位不兼容"), QStringLiteral("EQUIPMENT_POINT_REFERENCE_INVALID")));
    }
    if (budget.hasExpired())
        return fail(error(DbErrorCode::Timeout, QStringLiteral("设备保存超过任务预算，配置已回滚"), QStringLiteral("EQUIPMENT_SAVE_TIMEOUT")));
    const auto templateSaved=applyFixedTemplateSuggestions(db,candidate,directory);
    if(!templateSaved)return fail(templateSaved.error());
    qsizetype defaultAlarmChanges = 0;
    if (!batch && projectStatus == u"pending_activation" && active.isEmpty()) {
        QSqlQuery setup(db);
        setup.prepare(QStringLiteral("SELECT JSON_UNQUOTE(JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.scheme')) "
            "FROM project_engineering_setups WHERE revision_id=?"));
        setup.addBindValue(candidate.revisionId);
        if (!setup.exec()) return fail(sqlError(QStringLiteral("无法读取建站工程类型"), setup.lastError(),
            QStringLiteral("MYSQL_EQUIPMENT_SCHEME_READ_FAILED")));
        const bool auxiliary = setup.next() && setup.value(0).toString() == u"auxiliary";
        if (setup.lastError().isValid()) return fail(sqlError(QStringLiteral("无法读取建站工程类型"), setup.lastError(),
            QStringLiteral("MYSQL_EQUIPMENT_SCHEME_READ_FAILED")));
        setup.finish();
        if (auxiliary) {
            const auto synced = auxiliary_default_alarms::sync(db, candidate.revisionId, directory, budget);
            if (!synced) return fail(synced.error());
            defaultAlarmChanges = synced.value();
        }
    }
    QSqlQuery write(db);
    if (!expectedDirectoryRowVersion)
        write.prepare(QStringLiteral("INSERT INTO project_equipment_directories (directory_json,revision_id,row_version) VALUES (?,?,1)"));
    else
        write.prepare(QStringLiteral("UPDATE project_equipment_directories SET directory_json=?,row_version=row_version+1 WHERE revision_id=? AND row_version=?"));
    write.addBindValue(canonical.directoryJson); write.addBindValue(candidate.revisionId);
    if (expectedDirectoryRowVersion) write.addBindValue(QVariant::fromValue(expectedDirectoryRowVersion));
    if (!write.exec()) return fail(sqlError(QStringLiteral("无法保存设备目录"), write.lastError(), QStringLiteral("MYSQL_EQUIPMENT_WRITE_FAILED")));
    if (write.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("设备目录版本已变化"), QStringLiteral("EQUIPMENT_DIRECTORY_CONFLICT")));
    write.finish();
    QSqlQuery bump(db);
    bump.prepare(QStringLiteral("UPDATE project_revisions SET row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND row_version=? AND revision_status='draft'"));
    bump.addBindValue(candidate.revisionId); bump.addBindValue(QVariant::fromValue(expectedRevisionRowVersion));
    if (!bump.exec()) return fail(sqlError(QStringLiteral("无法更新设备草稿版本"), bump.lastError(), QStringLiteral("MYSQL_EQUIPMENT_REVISION_BUMP_FAILED")));
    if (bump.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("草稿版本已变化"), QStringLiteral("EQUIPMENT_REVISION_CONFLICT")));
    bump.finish();
    QSqlQuery audit(db);
    audit.prepare(QStringLiteral("INSERT INTO project_equipment_operations "
        "(project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,"
        "saved_directory_row_version,saved_revision_row_version,created_at) VALUES (?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))"));
    audit.addBindValue(candidate.projectId); audit.addBindValue(candidate.revisionId); audit.addBindValue(operationId.toString());
    audit.addBindValue(actorUserId.toString()); audit.addBindValue(requestSha.toHex()); audit.addBindValue(canonical.sha256.toHex());
    audit.addBindValue(QVariant::fromValue(expectedDirectoryRowVersion + 1));
    const quint64 finalRevisionVersion = expectedRevisionRowVersion + 1 + (batch ? quint64(batch->screenCount) : 0);
    audit.addBindValue(QVariant::fromValue(finalRevisionVersion));
    if (!audit.exec()) return fail(sqlError(QStringLiteral("无法保存设备操作审计，配置已回滚"), audit.lastError(), QStringLiteral("MYSQL_EQUIPMENT_AUDIT_WRITE_FAILED")));
    audit.finish();
    // Read the server timestamp before committing, avoiding a second query that
    // could turn an acknowledged commit into an unnecessarily unknown result.
    auto receipt = lookupOperation(db, candidate.projectId, operationId);
    if (!receipt) return fail(receipt.error());
    if (!receipt.value()) return fail(error(DbErrorCode::Internal, QStringLiteral("事务中的设备操作回执缺失"), QStringLiteral("MYSQL_EQUIPMENT_OPERATION_MISSING")));
    if (budget.hasExpired())
        return fail(error(DbErrorCode::Timeout, QStringLiteral("设备保存超过任务预算，配置已回滚"), QStringLiteral("EQUIPMENT_SAVE_TIMEOUT")));
    if (authorize && !authorize())
        return fail(error(DbErrorCode::PermissionDenied, QStringLiteral("当前设备编辑授权已失效，配置已回滚"), QStringLiteral("EQUIPMENT_AUTHORIZATION_REVOKED")));
    identity::audit::AuditEvent sharedAudit;
    sharedAudit.projectId=candidate.projectId; sharedAudit.actorId=actorUserId.toString();
    sharedAudit.action=QStringLiteral("equipment.directory.save"); sharedAudit.subjectType=QStringLiteral("equipment");
    sharedAudit.subjectId=candidate.revisionId; sharedAudit.outcome=QStringLiteral("success");
    sharedAudit.occurredAtUtc=receipt.value()->createdAtUtc; sharedAudit.moduleId=QStringLiteral("equipment");
    sharedAudit.context=candidate.auditContext;
    if(sharedAudit.context.sourceId.isEmpty())sharedAudit.context.sourceId=QStringLiteral("equipment.repository");
    sharedAudit.context.taskId=operationId.toString();
    sharedAudit.context.configRevision=candidate.revisionId;
    sharedAudit.context.reasonCode=QStringLiteral("EQUIPMENT_DRAFT_SAVED");
    sharedAudit.details={{"operationId",operationId.toString()},{"revisionId",candidate.revisionId},
        {"expectedRowVersion",QString::number(expectedDirectoryRowVersion)},
        {"rowVersion",QString::number(receipt.value()->directoryRowVersion)},
        {"changedFields",QJsonArray{QStringLiteral("directory")}}};
    if(!candidate.templateApplications.isEmpty()){sharedAudit.details["count"]=candidate.templateApplications.size();sharedAudit.details["changesDigest"]=QString::fromLatin1(digest(QJsonDocument(candidate.templateApplications).toJson(QJsonDocument::Compact)).toHex());sharedAudit.details["changedFields"]=QJsonArray{QStringLiteral("directory"),QStringLiteral("rules")};}
    if (defaultAlarmChanges) {
        sharedAudit.details["count"] = candidate.templateApplications.size() + defaultAlarmChanges;
        sharedAudit.details["changedFields"] = QJsonArray{QStringLiteral("directory"), QStringLiteral("rules")};
    }
    const auto sharedSaved=appendAuditWithinTransaction(db,sharedAudit);
    if(!sharedSaved)return fail(sharedSaved.error());
    if (budget.hasExpired() || (authorize && !authorize()))
        return fail(error(DbErrorCode::PermissionDenied,QStringLiteral("审计提交前设备编辑授权或预算已失效"),QStringLiteral("EQUIPMENT_AUDIT_AUTHORIZATION_EXPIRED")));
    if (!batch && !db.commit()) {
        // QMYSQL can report a lost COMMIT acknowledgement as StatementError
        // (notably native 2006/2013/2055). Neither its category nor a subsequent
        // successful ROLLBACK proves that COMMIT did not reach the server.
        // Close this session so a later same-connection read cannot mistake an
        // uncommitted receipt for proof; verification uses a fresh connection.
        db.close();
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("设备保存结果未知，请按原 operationId 重新连接查证"),
            QStringLiteral("MYSQL_EQUIPMENT_COMMIT_FAILED")));
    }
    const auto &stored = *receipt.value();
    return Result::success({stored.projectId, stored.revisionId, stored.operationId,
        stored.directoryRowVersion, stored.revisionRowVersion, stored.contentSha256, false});
}
} // namespace powercommscada::persistence::mysql
