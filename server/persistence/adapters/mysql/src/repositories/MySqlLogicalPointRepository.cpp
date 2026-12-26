#include "../infrastructure/PointAddressOrderPrivate.h"
#include "../infrastructure/MmsPartitionInputsPrivate.h"
#include "../infrastructure/ControlConfigurationStorage.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/AlarmMmsSourcePrivate.h"
#include "../infrastructure/ForwardingPersistencePrivate.h"
#include "../infrastructure/EquipmentPersistencePrivate.h"
#include "../infrastructure/CalculationPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/project/EngineeringSetup.h"

#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/screens/ScreenScene.h"
#include "powercommscada/screens/ScreenComposition.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/control/Control.h"
#include "powercommscada/equipment/EquipmentDirectory.h"

#include <QSqlDatabase>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDataStream>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QSet>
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

DbError historyReadError(QString message, const QSqlError &source, QString fallback)
{
    // A closed idle session can surface as a statement failure in QMYSQL.
    // Do not retire any input on a failed metadata read.
    const auto code = source.nativeErrorCode().toInt();
    if (code == 2006 || code == 2013 || code == 2055 || code == 4031)
        return {DbErrorCode::Unavailable, std::move(message), QStringLiteral("QMYSQL:%1").arg(code), true};
    return sqlError(std::move(message), source, std::move(fallback));
}

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

DbResult<project::LogicalPoint> readPointRow(const QSqlQuery &query)
{
    using Result = DbResult<project::LogicalPoint>;
    project::LogicalPoint point;
    point.projectId = query.value(0).toString();
    point.revisionId = query.value(1).toString();
    point.pointId = query.value(2).toString();
    if (!project::parseLogicalPointType(query.value(3).toString(), &point.type))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库逻辑点类型未知"), QStringLiteral("MYSQL_POINT_TYPE_UNKNOWN")));
    point.name = query.value(4).toString();
    point.unit = query.value(5).toString();
    point.rowVersion = query.value(6).toULongLong();
    point.createdAtUtc = utcDateTime(query.value(7));
    point.updatedAtUtc = utcDateTime(query.value(8));
    if (!query.value(9).isNull()
        && !project::decodeIec104InputBindings(
            query.value(9).toString().toUtf8(), &point.iec104Inputs))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库逻辑点输入绑定无效"), QStringLiteral("MYSQL_POINT_BINDINGS_INVALID")));
    if (!query.value(10).isNull()) {
        history::HistoryRecordPolicy policy;
        if (!project::decodeHistoryRecordPolicy(query.value(10).toString().toUtf8(), &policy))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("数据库逻辑点历史策略无效"),
                QStringLiteral("MYSQL_POINT_HISTORY_POLICY_INVALID")));
        point.historyPolicy = policy;
    }
    if (!query.value(12).isNull() && query.value(12).toULongLong() > 1024)
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库逻辑点状态含义超限"), QStringLiteral("MYSQL_POINT_STATE_SEMANTICS_INVALID")));
    if (!query.value(11).isNull()) {
        project::SinglePointStateSemantics mapping;
        if (!project::decodeSinglePointStateSemantics(query.value(11).toString().toUtf8(), &mapping))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("数据库逻辑点状态含义无效"), QStringLiteral("MYSQL_POINT_STATE_SEMANTICS_INVALID")));
        point.stateSemantics = mapping;
    }
    QString validation;
    if (!project::validateLogicalPoint(point, &validation))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库逻辑点记录无效：%1").arg(validation),
            QStringLiteral("MYSQL_POINT_RECORD_INVALID")));
    return Result::success(std::move(point));
}

}  // namespace

class MySqlLogicalPointRepository::Impl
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

MySqlLogicalPointRepository::MySqlLogicalPointRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
MySqlLogicalPointRepository::~MySqlLogicalPointRepository() = default;

DbResult<QHash<QString, project::Iec104InputBinding>>
MySqlLogicalPointRepository::publishedInputBindings(
    QStringView projectId, QStringView revisionId, QStringView nodeId, bool allowHistorical, const QStringList &selectedPoints)
{
    using Result = DbResult<QHash<QString, project::Iec104InputBinding>>;
    if (!m_impl->owner.isOwnerThread() || projectId.isEmpty()
        || revisionId.isEmpty() || nodeId.isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("已发布点位查询参数或线程无效"),
            QStringLiteral("POINT_PUBLISHED_QUERY_INVALID")));
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral(
        "SELECT p.active_revision_id, r.revision_status, p.project_status FROM projects p "
        "JOIN project_revisions r ON r.revision_id=? AND r.project_id=p.project_id "
        "WHERE p.project_id=?"));
    revision.addBindValue(revisionId.toString());
    revision.addBindValue(projectId.toString());
    if (!revision.exec())
        return Result::failure(sqlError(QStringLiteral("无法核对已生效修订"),
            revision.lastError(), QStringLiteral("MYSQL_PUBLISHED_POINT_REVISION_FAILED")));
    if (!revision.next() || (!allowHistorical && revision.value(0).toString() != revisionId)
        || revision.value(1).toString() != QStringLiteral("published")
        || revision.value(2).toString() != QStringLiteral("active"))
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("修订不是当前已发布版本"),
            QStringLiteral("POINT_REVISION_NOT_ACTIVE")));

    QSqlQuery channels(m_impl->database);
    channels.prepare(QStringLiteral(
        "SELECT channel_id FROM project_channels WHERE revision_id=? AND node_id=? "
        "AND enabled=1 AND channel_role IN ('acquisition','bidirectional') "
        "AND protocol_id='iec104'"));
    channels.addBindValue(revisionId.toString());
    channels.addBindValue(nodeId.toString());
    if (!channels.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取节点已发布通道"),
            channels.lastError(), QStringLiteral("MYSQL_PUBLISHED_CHANNELS_FAILED")));
    QSet<QString> channelIds;
    while (channels.next()) {
        if (channelIds.size() >= 256)
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("节点已发布通道超限"),
                QStringLiteral("PUBLISHED_CHANNEL_LIMIT_EXCEEDED")));
        channelIds.insert(channels.value(0).toString());
    }

    if(selectedPoints.size()>1024)return Result::failure(error(DbErrorCode::CapacityExceeded,
        "事件点位核验超过批预算","PUBLISHED_SELECTED_POINT_LIMIT"));
    QStringList placeholders;
    for(const auto &id:selectedPoints) {
        if(!project::isForwardingIdentifier(id))return Result::failure(error(DbErrorCode::InvalidData,
            "事件点位身份无效","PUBLISHED_SELECTED_POINT_INVALID"));
        placeholders.append("?");
    }
    QSqlQuery points(m_impl->database);
    points.prepare(QStringLiteral("SELECT point_id, iec104_inputs FROM logical_points WHERE revision_id=?")
        +(selectedPoints.isEmpty()?QString{}:QStringLiteral(" AND point_id IN (")+placeholders.join(',')+')')
        +QStringLiteral(" LIMIT 200001"));
    points.addBindValue(revisionId.toString());
    for(const auto &id:selectedPoints)points.addBindValue(id);
    if (!points.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取已发布逻辑点"),
            points.lastError(), QStringLiteral("MYSQL_PUBLISHED_POINTS_FAILED")));
    QHash<QString, project::Iec104InputBinding> result;
    QSet<QString> bindingIds;
    qsizetype scanned = 0;
    while (points.next()) {
        if (++scanned > 200000)
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("已发布逻辑点超限"),
                QStringLiteral("PUBLISHED_POINT_LIMIT_EXCEEDED")));
        if (points.value(1).isNull()) continue;
        QVector<project::Iec104InputBinding> inputs;
        if (!project::decodeIec104InputBindings(
                points.value(1).toString().toUtf8(), &inputs))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("已发布点位输入绑定损坏"),
                QStringLiteral("PUBLISHED_POINT_BINDING_INVALID")));
        for (const auto &input : inputs) {
            if (!input.enabled || !channelIds.contains(input.channelId)) continue;
            const QString pointId = points.value(0).toString();
            if (result.contains(pointId))
                return Result::failure(error(DbErrorCode::InvalidData,
                    QStringLiteral("已发布逻辑点在节点上有多个采集来源"),
                    QStringLiteral("PUBLISHED_POINT_DUPLICATE_SOURCE")));
            if (bindingIds.contains(input.bindingId))
                return Result::failure(error(DbErrorCode::InvalidData,
                    QStringLiteral("已发布输入绑定被多个点使用"),
                    QStringLiteral("PUBLISHED_BINDING_DUPLICATE")));
            bindingIds.insert(input.bindingId);
            result.insert(pointId, input);
        }
    }
    return Result::success(std::move(result));
}

DbResult<QHash<QString, integration::forward_::PublishedInputBinding>>
MySqlLogicalPointRepository::publishedForwardInputBindings(
    QStringView projectId, QStringView revisionId, QStringView nodeId, bool allowHistorical, const QStringList &selectedPoints)
{
    using Result=DbResult<QHash<QString,integration::forward_::PublishedInputBinding>>;
    if (!m_impl->owner.isOwnerThread()) return Result::failure(error(DbErrorCode::InvalidData,
        "已发布输入线程无效","PUBLISHED_SOURCE_THREAD_INVALID"));
    QSqlQuery artifact(m_impl->database);
    artifact.prepare(QStringLiteral("SELECT a.model_json,a.model_sha256 FROM project_node_runtime_artifacts a "
        "JOIN project_revisions r ON r.revision_id=a.revision_id JOIN projects p ON p.project_id=r.project_id "
        "WHERE p.project_id=? AND r.revision_id=? AND a.node_id=? AND r.revision_status='published' "
        "AND p.project_status='active' AND (?=1 OR p.active_revision_id=r.revision_id)"));
    artifact.addBindValue(projectId.toString());artifact.addBindValue(revisionId.toString());
    artifact.addBindValue(nodeId.toString());artifact.addBindValue(allowHistorical?1:0);
    if (!artifact.exec()) return Result::failure(sqlError("无法查询已发布节点工件",artifact.lastError(),"PUBLISHED_SOURCE_READ_FAILED"));
    if (artifact.next()) {
        const auto model=artifact.value(0).toByteArray();
        const auto digest=artifact.value(1).toString().toLatin1();
        // The decoder below verifies schema 6 on a cache miss, and its cache
        // contains only projections of successfully decoded exact model bytes.
        // Keep the actual-byte digest check on every source query, while
        // avoiding a second full JSON parse before a projection-cache hit.
        if (model.isEmpty() || model.size()>project::MaximumForwardRuntimeModelBytes || digest.size()!=64
            || QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex()!=digest)
            return Result::failure(error(DbErrorCode::InvalidData,"已发布节点工件摘要损坏","PUBLISHED_SOURCE_DIGEST_INVALID"));
        QHash<QString,integration::forward_::PublishedInputBinding> bindings;
        if (!integration::forward_::FrameworkAppRuntimeModelValidator{}.inputBindings(model,&bindings))
            return Result::failure(error(DbErrorCode::InvalidData,"已发布节点工件输入模型无效","PUBLISHED_SOURCE_MODEL_INVALID"));
        return Result::success(std::move(bindings));
    }
    const auto legacy=publishedInputBindings(projectId,revisionId,nodeId,allowHistorical,selectedPoints);
    if (!legacy) return Result::failure(legacy.error());
    QHash<QString,integration::forward_::PublishedInputBinding> converted;
    for (auto it=legacy.value().cbegin();it!=legacy.value().cend();++it)
        converted.insert(it.key(),{it->bindingId,it->channelId,it->ioa,it->typeId,it->enabled});
    if (!appendMmsPartitionInputs(m_impl->database, projectId, revisionId, nodeId, std::nullopt, selectedPoints, converted))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("分块 MMS 绑定与发布计划不一致"),
                                     QStringLiteral("PUBLISHED_MMS_PARTITION_INPUT_INVALID")));
    return Result::success(std::move(converted));
}

DbResult<QJsonObject> MySqlLogicalPointRepository::mmsEngineeringOrigins(QStringView revisionId)
{
    QJsonObject origins;
    if (!m_impl->owner.isOwnerThread() || revisionId.isEmpty() ||
        !loadMmsEngineeringOrigins(m_impl->database,revisionId,origins))
        return DbResult<QJsonObject>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("无法核验 MMS 测点来源"),QStringLiteral("MMS_ORIGINS_INVALID")));
    return DbResult<QJsonObject>::success(std::move(origins));
}

DbResult<bool> MySqlLogicalPointRepository::historyRecordingEnabled(QStringView revisionId)
{
    bool central = false;
    return readHistorySwitch(revisionId, central);
}

DbResult<bool> MySqlLogicalPointRepository::readHistorySwitch(QStringView revisionId, bool &central)
{
    central = false;
    if (!m_impl->owner.isOwnerThread() || revisionId.isEmpty())
        return DbResult<bool>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("历史开关查询参数或线程无效"),QStringLiteral("HISTORY_SWITCH_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    if (!query.prepare(QStringLiteral("SELECT JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.historyRecordingEnabled'), "
        "JSON_UNQUOTE(JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.scheme')) "
        "FROM project_engineering_setups WHERE revision_id=?")))
        return DbResult<bool>::failure(historyReadError(QStringLiteral("无法准备工程历史开关读取"),
            query.lastError(), QStringLiteral("MYSQL_HISTORY_SWITCH_READ_FAILED")));
    query.addBindValue(revisionId.toString());
    if (!query.exec())
        return DbResult<bool>::failure(historyReadError(QStringLiteral("无法读取工程历史开关"),
            query.lastError(), QStringLiteral("MYSQL_HISTORY_SWITCH_READ_FAILED")));
    bool enabled=false, countPolicies=false;
    if (query.next()) {
        const auto scheme=query.value(1).toString();
        central=scheme==u"central";
        countPolicies=central||scheme==u"auxiliary";
        // The forwarding business is realtime only. A stored switch or point
        // policy cannot enable history for it.
        if (scheme==u"forward") return DbResult<bool>::success(false);
        if (query.value(0).isNull()) {
            enabled=scheme==u"central";
        } else {
            const auto value=query.value(0).toString();
            if (value!=u"true" && value!=u"false")
                return DbResult<bool>::failure(error(DbErrorCode::InvalidData,
                    QStringLiteral("工程历史开关内容损坏"),QStringLiteral("HISTORY_SWITCH_INVALID")));
            enabled=value==u"true";
        }
    }
    if (query.lastError().isValid())
        return DbResult<bool>::failure(historyReadError(QStringLiteral("读取工程历史开关时连接中断"),
            query.lastError(), QStringLiteral("MYSQL_HISTORY_SWITCH_READ_FAILED")));
    if (!enabled) return DbResult<bool>::success(false);
    // Both SCADA businesses count explicitly selected policies.
    // Forward is rejected above; existing policies are preserved.
    QSqlQuery size(m_impl->database);
    if (!size.prepare(countPolicies ? QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? AND history_policy IS NOT NULL LIMIT 1 OFFSET ?")
                                    : QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? LIMIT 1 OFFSET ?")))
        return DbResult<bool>::failure(historyReadError(QStringLiteral("无法准备工程历史点数核对"),
            size.lastError(), QStringLiteral("MYSQL_HISTORY_POINT_COUNT_FAILED")));
    size.addBindValue(revisionId.toString());
    size.addBindValue(history::MaximumHistoryPoints);
    if (!size.exec())
        return DbResult<bool>::failure(historyReadError(QStringLiteral("无法核对工程历史点数上限"),
            size.lastError(), QStringLiteral("MYSQL_HISTORY_POINT_COUNT_FAILED")));
    if (size.next()) return DbResult<bool>::success(false);
    if (size.lastError().isValid()) return DbResult<bool>::failure(historyReadError(QStringLiteral("读取历史点数时连接中断"),
        size.lastError(), QStringLiteral("MYSQL_HISTORY_POINT_COUNT_FAILED")));
    return DbResult<bool>::success(true);
}

DbResult<MySqlLogicalPointRepository::CalculatedHistoryPolicies>
MySqlLogicalPointRepository::calculatedHistoryPolicies(
    QStringView projectId, QStringView revisionId, const QSet<QString> &pointIds)
{
    using Result = DbResult<CalculatedHistoryPolicies>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return Result::failure(thread.error());
    if (projectId.isEmpty() || projectId.size() > 64 || revisionId.isEmpty() || revisionId.size() > 64
        || pointIds.isEmpty() || pointIds.size() > MaximumCalculatedHistoryPointsPerRead)
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("计算历史点位批次无效"),
                                     QStringLiteral("CALCULATED_HISTORY_METADATA_INVALID")));
    for (const auto &id : pointIds)
        if (id.isEmpty() || id.size() > 64)
            return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("逻辑点查询参数无效"),
                                         QStringLiteral("POINT_QUERY_INVALID")));
    bool central = false;
    const auto enabled = readHistorySwitch(revisionId, central);
    if (!enabled) return Result::failure(enabled.error());
    if (!enabled.value()) return Result::success({});

    // Use the same decoder as find(). A malformed row affects only that
    // point, whereas an SQL error must never look like an absent policy.
    QSqlQuery query(m_impl->database);
    const auto failed = [&] {
        return Result::failure(historyReadError(QStringLiteral("无法读取计算历史点位"),
            query.lastError(), QStringLiteral("MYSQL_POINT_READ_FAILED")));
    };
    if (!query.prepare(QStringLiteral(
        "SELECT r.project_id, p.revision_id, p.point_id, p.point_type, "
        "p.point_name, p.unit, p.row_version, p.created_at, p.updated_at, "
        "p.iec104_inputs, p.history_policy, CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END, OCTET_LENGTH(p.state_semantics) "
        "FROM logical_points p JOIN project_revisions r ON r.revision_id=p.revision_id "
        "WHERE p.revision_id=? AND p.point_id IN (")
        + QStringLiteral("?,").repeated(pointIds.size()).chopped(1) + QLatin1Char(')')))
        return failed();
    query.addBindValue(revisionId.toString());
    for (const auto &id : pointIds) query.addBindValue(id);
    if (!query.exec()) return failed();
    CalculatedHistoryPolicies result;
    while (query.next()) {
        const auto id = query.value(2).toString();
        const auto point = readPointRow(query);
        if (!point) {
            result.rejected.insert(id, point.error());
            continue;
        }
        if (point.value().projectId != projectId) {
            result.rejected.insert(id, error(DbErrorCode::InvalidData, QStringLiteral("计算历史工程与修订不符"),
                                             QStringLiteral("CALCULATED_HISTORY_PROJECT_MISMATCH")));
            continue;
        }
        const auto &policy = point.value().historyPolicy;
        if (policy && (central || policy->inputSource == history::HistoryInputSource::Realtime))
            result.policies.insert(id, *policy);
    }
    if (query.lastError().isValid()) return failed();
    return Result::success(std::move(result));
}

DbResult<bool> MySqlLogicalPointRepository::centralHistoryRevision(QStringView revisionId)
{
    if (!m_impl->owner.isOwnerThread() || revisionId.isEmpty())
        return DbResult<bool>::failure(error(DbErrorCode::InvalidData,QStringLiteral("工程用途查询无效"),QStringLiteral("HISTORY_SCHEME_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral("SELECT JSON_UNQUOTE(JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.scheme')) FROM project_engineering_setups WHERE revision_id=?"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return DbResult<bool>::failure(sqlError(QStringLiteral("无法读取工程用途"),query.lastError(),QStringLiteral("HISTORY_SCHEME_READ_FAILED")));
    const bool central=query.next() && query.value(0).toString()==u"central";
    if (query.lastError().isValid()) return DbResult<bool>::failure(sqlError(QStringLiteral("读取工程用途时连接中断"),query.lastError(),QStringLiteral("HISTORY_SCHEME_READ_FAILED")));
    return DbResult<bool>::success(central);
}

DbResult<project::HistorySelectionPreview>
MySqlLogicalPointRepository::previewHistorySelection(
    QStringView projectId, QStringView revisionId,
    const QMap<QString, history::HistoryRecordPolicy> &manualPolicies)
{
    return loadHistorySelection(projectId, revisionId, manualPolicies, false);
}

DbResult<project::HistorySelectionPreview>
MySqlLogicalPointRepository::previewStoredHistorySelection(QStringView projectId, QStringView revisionId)
{
    return loadHistorySelection(projectId, revisionId, {}, true);
}

DbResult<project::EngineeringWriteResult> MySqlLogicalPointRepository::updateHistoryPoliciesInDraft(
    QStringView projectId, QStringView revisionId, quint64 expectedRevisionRowVersion,
    const QMap<QString, std::optional<history::HistoryRecordPolicy>> &changes,
    const project::EngineeringWriteContext &context)
{
    using Result = DbResult<project::EngineeringWriteResult>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!screens::isScreenIdentifier(projectId) || !screens::isScreenIdentifier(revisionId)
        || !expectedRevisionRowVersion || expectedRevisionRowVersion == std::numeric_limits<quint64>::max()
        || !screens::isScreenIdentifier(context.operationId) || !screens::isScreenIdentifier(context.actorUserId)
        || changes.isEmpty() || changes.size() > history::MaximumHistorySelectionChanges || !context.authorize)
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("历史选点修改参数无效"),
                                     QStringLiteral("HISTORY_SELECTION_WRITE_INVALID")));
    QByteArray canonical;
    QDataStream stream(&canonical, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << QStringLiteral("history-selection-v1") << projectId.toString() << revisionId.toString()
           << expectedRevisionRowVersion << quint32(changes.size());
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        if (!screens::isScreenIdentifier(it.key()) || (it.value() && !history::validateHistoryRecordPolicy(*it.value())))
            return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("历史点位或策略无效"),
                                         QStringLiteral("HISTORY_SELECTION_POLICY_INVALID")));
        stream << it.key() << bool(it.value()) << (it.value() ? project::encodeHistoryRecordPolicy(*it.value()) : QByteArray{});
    }
    const auto digest = QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex();
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始历史选点事务"), m_impl->database.lastError(),
                                        QStringLiteral("HISTORY_SELECTION_BEGIN_FAILED")));
    struct Rollback { QSqlDatabase &db; bool armed = true; ~Rollback() { if (armed && !db.rollback()) db.close(); } } rollback{m_impl->database};
    if (!context.authorize()) return Result::failure(error(DbErrorCode::PermissionDenied, QStringLiteral("历史选点授权已失效"),
                                                            QStringLiteral("HISTORY_SELECTION_FORBIDDEN")));
    // Engineering setup writes serialize on the project row before consulting
    // the shared operation-id ledger. Use the same order here so a future
    // reservation cannot race a history write or invert the lock order.
    QSqlQuery projectLock(m_impl->database);
    projectLock.prepare(QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"));
    projectLock.addBindValue(projectId.toString());
    if (!projectLock.exec()) return Result::failure(sqlError(QStringLiteral("无法锁定工程"), projectLock.lastError(),
                                                              QStringLiteral("HISTORY_SELECTION_PROJECT_LOCK_FAILED")));
    if (!projectLock.next()) {
        if (projectLock.lastError().isValid()) return Result::failure(sqlError(QStringLiteral("无法读取工程"), projectLock.lastError(),
                                                                                QStringLiteral("HISTORY_SELECTION_PROJECT_LOCK_FAILED")));
        return Result::failure(error(DbErrorCode::NotFound, QStringLiteral("工程不存在"), QStringLiteral("ENGINEERING_PROJECT_NOT_FOUND")));
    }
    projectLock.finish();
    QSqlQuery previous(m_impl->database);
    previous.prepare(QStringLiteral("SELECT revision_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at "
                                    "FROM project_engineering_operations WHERE project_id=? AND operation_id=? FOR UPDATE"));
    previous.addBindValue(projectId.toString()); previous.addBindValue(context.operationId);
    if (!previous.exec()) return Result::failure(sqlError(QStringLiteral("无法核查历史选点操作"), previous.lastError(),
                                                           QStringLiteral("HISTORY_SELECTION_RECEIPT_READ_FAILED")));
    if (previous.next()) {
        project::EngineeringOperationRecord op{projectId.toString(), previous.value(0).toString(), context.operationId,
            previous.value(1).toString(), previous.value(2).toString(), previous.value(3).toByteArray(),
            previous.value(4).toULongLong(), previous.value(5).toULongLong(), utcDateTime(previous.value(6))};
        if (!project::validateEngineeringOperationRecord(op) || op.revisionId != revisionId
            || op.actorUserId != context.actorUserId || op.action != u"historySelect" || op.requestSha256 != digest)
            return Result::failure(error(DbErrorCode::Conflict, QStringLiteral("操作 ID 已用于其他请求"),
                                         QStringLiteral("HISTORY_SELECTION_OPERATION_CONFLICT")));
        if (!context.authorize()) return Result::failure(error(DbErrorCode::PermissionDenied, QStringLiteral("历史选点授权已失效"),
                                                                QStringLiteral("HISTORY_SELECTION_FORBIDDEN")));
        return Result::success({std::move(op), true});
    }
    if (previous.lastError().isValid()) return Result::failure(sqlError(QStringLiteral("无法读取历史选点操作"), previous.lastError(),
                                                                        QStringLiteral("HISTORY_SELECTION_RECEIPT_READ_FAILED")));
    previous.finish();
    project::LogicalPoint identity;
    identity.projectId = projectId.toString(); identity.revisionId = revisionId.toString();
    const auto locked = lockDraft(identity, expectedRevisionRowVersion);
    if (!locked) return Result::failure(locked.error());
    if (!context.authorize()) return Result::failure(error(DbErrorCode::PermissionDenied, QStringLiteral("历史选点授权已失效"),
                                                    QStringLiteral("HISTORY_SELECTION_FORBIDDEN")));
    QSqlQuery setup(m_impl->database);
    setup.prepare(QStringLiteral("SELECT row_version,setup_json FROM project_engineering_setups WHERE revision_id=?"));
    setup.addBindValue(revisionId.toString());
    if (!setup.exec()) return Result::failure(sqlError(QStringLiteral("无法读取工程设置"), setup.lastError(), QStringLiteral("HISTORY_SELECTION_SETUP_FAILED")));
    QJsonObject setupJson;
    if (!setup.next() || !setup.value(0).toULongLong()
        || !project::decodeEngineeringSetup(setup.value(1).toByteArray(), &setupJson)
        || setupJson.value("projectId").toString() != projectId || (setupJson.value("scheme").toString() != u"central" && setupJson.value("scheme").toString() != u"auxiliary"))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("当前业务不支持留史点选择或工程设置无效"), QStringLiteral("HISTORY_SELECTION_SETUP_INVALID")));
    const quint64 setupVersion = setup.value(0).toULongLong(); setup.finish();
    QDeadlineTimer deadline(30000);
    // Keep one CAS/audit transaction, but avoid a read and write round trip per
    // point. Short chunks bound query buffers, even for a complete replacement.
    constexpr qsizetype chunkSize = 512;
    for (auto cursor = changes.cbegin(); cursor != changes.cend();) {
        if (deadline.hasExpired()) return Result::failure(error(DbErrorCode::Timeout, QStringLiteral("历史选点保存超时"),
                                                                 QStringLiteral("HISTORY_SELECTION_TIMEOUT")));
        QStringList ids;
        for (; cursor != changes.cend() && ids.size() < chunkSize; ++cursor) ids.append(cursor.key());
        QSqlQuery read(m_impl->database);
        const QString placeholders = QStringList(ids.size(), QStringLiteral("?")).join(u',');
        if (!read.prepare(QStringLiteral(
            "SELECT ?, p.revision_id, p.point_id, p.point_type, p.point_name, p.unit, p.row_version, "
            "p.created_at, p.updated_at, p.iec104_inputs, p.history_policy, "
            "CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END, "
            "OCTET_LENGTH(p.state_semantics) FROM logical_points p WHERE p.revision_id=? AND p.point_id IN (%1) "
            "ORDER BY p.point_id FOR UPDATE").arg(placeholders)))
            return Result::failure(sqlError(QStringLiteral("无法准备历史点读取"), read.lastError(),
                                            QStringLiteral("HISTORY_SELECTION_READ_FAILED")));
        read.addBindValue(projectId.toString());
        read.addBindValue(revisionId.toString());
        for (const auto &id : ids) read.addBindValue(id);
        if (!read.exec()) return Result::failure(sqlError(QStringLiteral("无法读取历史点"), read.lastError(),
                                                         QStringLiteral("HISTORY_SELECTION_READ_FAILED")));
        QJsonArray rows;
        while (read.next()) {
            auto found = readPointRow(read);
            if (!found) return Result::failure(found.error());
            auto point = found.takeValue();
            const auto change = changes.constFind(point.pointId);
            if (change == changes.cend()) return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("历史点位身份不匹配"), QStringLiteral("HISTORY_SELECTION_POINT_INVALID")));
            point.historyPolicy = change.value();
            QString validation;
            if (!project::validateLogicalPoint(point, &validation) || point.rowVersion == std::numeric_limits<quint64>::max())
                return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("历史策略无效：%1").arg(validation),
                                             QStringLiteral("HISTORY_SELECTION_POLICY_INVALID")));
            const auto policy = point.historyPolicy ? QJsonValue(QJsonDocument::fromJson(
                project::encodeHistoryRecordPolicy(*point.historyPolicy)).object()) : QJsonValue(QJsonValue::Null);
            rows.append(QJsonObject{{"id",point.pointId},{"version",QString::number(point.rowVersion)},{"policy",policy}});
        }
        if (read.lastError().isValid()) return Result::failure(sqlError(QStringLiteral("读取历史点中断"), read.lastError(),
                                                                        QStringLiteral("HISTORY_SELECTION_READ_FAILED")));
        read.finish();
        if (rows.size() != ids.size()) return Result::failure(error(DbErrorCode::NotFound, QStringLiteral("历史点位不存在"),
                                                                    QStringLiteral("HISTORY_SELECTION_POINT_NOT_FOUND")));
        QSqlQuery update(m_impl->database);
        if (!update.prepare(QStringLiteral(
            "UPDATE JSON_TABLE(?, '$[*]' COLUMNS(pid VARCHAR(64) PATH '$.id' ERROR ON EMPTY ERROR ON ERROR,"
            "version BIGINT UNSIGNED PATH '$.version' ERROR ON EMPTY ERROR ON ERROR,"
            "policy JSON PATH '$.policy' ERROR ON EMPTY ERROR ON ERROR)) j "
            "STRAIGHT_JOIN logical_points p ON p.revision_id=? AND "
            "p.point_id=CONVERT(j.pid USING ascii) COLLATE ascii_bin AND p.row_version=j.version "
            "SET p.history_policy=j.policy,p.row_version=p.row_version+1,p.updated_at=UTC_TIMESTAMP(6)")))
            return Result::failure(sqlError(QStringLiteral("无法准备历史策略批量保存"), update.lastError(),
                                            QStringLiteral("HISTORY_SELECTION_UPDATE_FAILED")));
        update.addBindValue(QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact)));
        update.addBindValue(revisionId.toString());
        if (!update.exec()) return Result::failure(sqlError(QStringLiteral("无法保存历史策略"), update.lastError(),
                                                            QStringLiteral("HISTORY_SELECTION_UPDATE_FAILED")));
        if (update.numRowsAffected() != rows.size()) return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("点位版本已变化"), QStringLiteral("POINT_ROW_VERSION_CONFLICT")));
    }
    QSqlQuery count(m_impl->database);
    count.prepare(QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? AND history_policy IS NOT NULL LIMIT 1 OFFSET ?"));
    count.addBindValue(revisionId.toString()); count.addBindValue(history::MaximumHistoryPoints);
    if (!count.exec()) return Result::failure(sqlError(QStringLiteral("无法核对历史点数"), count.lastError(),
                                                        QStringLiteral("HISTORY_SELECTION_COUNT_FAILED")));
    if (count.next()) return Result::failure(error(DbErrorCode::CapacityExceeded, QStringLiteral("留史点超过 %1").arg(history::MaximumHistoryPoints),
                                                    QStringLiteral("HISTORY_SELECTION_POINT_LIMIT")));
    if (count.lastError().isValid()) return Result::failure(sqlError(QStringLiteral("无法读取历史点数"), count.lastError(),
                                                                      QStringLiteral("HISTORY_SELECTION_COUNT_FAILED")));
    if (deadline.hasExpired()) return Result::failure(error(DbErrorCode::Timeout, QStringLiteral("历史选点保存超时"),
                                                             QStringLiteral("HISTORY_SELECTION_TIMEOUT")));
    if (!context.authorize()) return Result::failure(error(DbErrorCode::PermissionDenied, QStringLiteral("历史选点授权已失效"),
                                                    QStringLiteral("HISTORY_SELECTION_FORBIDDEN")));
    const auto bumped = bumpRevision(revisionId, expectedRevisionRowVersion);
    if (!bumped) return Result::failure(bumped.error());
    const auto now = QDateTime::currentDateTimeUtc();
    project::EngineeringOperationRecord op{projectId.toString(), revisionId.toString(), context.operationId,
        context.actorUserId, QStringLiteral("historySelect"), digest, setupVersion, expectedRevisionRowVersion + 1, now};
    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,?)"));
    insert.addBindValue(op.projectId); insert.addBindValue(op.revisionId); insert.addBindValue(op.operationId);
    insert.addBindValue(op.actorUserId); insert.addBindValue(op.action); insert.addBindValue(QString::fromLatin1(op.requestSha256));
    insert.addBindValue(QVariant::fromValue(op.setupRowVersion)); insert.addBindValue(QVariant::fromValue(op.revisionRowVersion)); insert.addBindValue(now);
    if (!insert.exec()) return Result::failure(sqlError(QStringLiteral("无法保存历史选点操作回执"), insert.lastError(),
                                                          QStringLiteral("HISTORY_SELECTION_RECEIPT_WRITE_FAILED")));
    identity::audit::AuditEvent event;
    event.projectId = op.projectId; event.actorId = op.actorUserId; event.action = QStringLiteral("project.engineering.historySelect");
    event.subjectType = QStringLiteral("project"); event.subjectId = op.projectId; event.outcome = QStringLiteral("success");
    event.moduleId = QStringLiteral("project"); event.occurredAtUtc = now; event.context = context.auditContext;
    event.context.taskId = op.operationId; event.context.configRevision = op.revisionId;
    event.details = {{"revisionId", op.revisionId}, {"operationId", op.operationId},
                     {"rowVersion", QString::number(op.revisionRowVersion)}, {"changesDigest", QString::fromLatin1(digest)}};
    const auto audit = appendAuditWithinTransaction(m_impl->database, event);
    if (!audit) return Result::failure(audit.error());
    if (!context.authorize()) return Result::failure(error(DbErrorCode::PermissionDenied, QStringLiteral("历史选点授权已失效"),
                                                            QStringLiteral("HISTORY_SELECTION_FORBIDDEN")));
    if (!m_impl->database.commit()) {
        const auto source = m_impl->database.lastError();
        const int nativeCode = source.nativeErrorCode().toInt();
        const bool unknown = source.type() == QSqlError::ConnectionError
            || nativeCode == 2006 || nativeCode == 2013 || nativeCode == 2055;
        if (unknown) rollback.armed = false;
        return Result::failure(error(unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("历史选点提交结果未知，请核查原操作") : QStringLiteral("无法提交历史选点事务"),
            QStringLiteral("HISTORY_SELECTION_COMMIT_FAILED")));
    }
    rollback.armed = false;
    return Result::success({std::move(op), false});
}

DbResult<project::HistorySelectionPreview>
MySqlLogicalPointRepository::loadHistorySelection(
    QStringView projectId, QStringView revisionId,
    const QMap<QString, history::HistoryRecordPolicy> &manualPolicies, bool fromStoredPolicies)
{
    using Result = DbResult<project::HistorySelectionPreview>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!access) return Result::failure(access.error());
    if (!screens::isScreenIdentifier(projectId) || !screens::isScreenIdentifier(revisionId)
        || manualPolicies.size() > history::MaximumHistoryPoints)
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("历史选点参数无效"),
                                     QStringLiteral("HISTORY_SELECTION_INVALID")));
    QSqlQuery query(m_impl->database);
    if (!query.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        || !query.exec(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT")))
        return Result::failure(sqlError(QStringLiteral("无法读取历史选点快照"), query.lastError(),
                                        QStringLiteral("HISTORY_SELECTION_SNAPSHOT_FAILED")));
    struct Rollback { QSqlDatabase &database; ~Rollback() { database.rollback(); } } rollback{m_impl->database};
    query.prepare(QStringLiteral("SELECT project_id,row_version FROM project_revisions WHERE revision_id=?"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取工程修订"), query.lastError(),
                                                       QStringLiteral("HISTORY_SELECTION_REVISION_READ_FAILED")));
    if (!query.next() || query.value(0).toString() != projectId)
        return Result::failure(error(DbErrorCode::NotFound, QStringLiteral("工程修订不存在"),
                                     QStringLiteral("HISTORY_SELECTION_REVISION_NOT_FOUND")));
    const auto revisionRowVersion = query.value(1).toULongLong();
    if (!revisionRowVersion)
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("工程修订版本无效"),
                                     QStringLiteral("HISTORY_SELECTION_REVISION_INVALID")));
    query.finish();
    QDeadlineTimer deadline(30000);
    QVector<project::LogicalPoint> allPoints;
    QMap<QString, history::HistoryRecordPolicy> selectedPolicies = manualPolicies;
    QString after = QStringLiteral("");
    for (;;) {
        if (deadline.hasExpired())
            return Result::failure(error(DbErrorCode::Timeout, QStringLiteral("历史选点读取超时"),
                                         QStringLiteral("HISTORY_SELECTION_TIMEOUT")));
        const auto page = list(revisionId, after, {}, 100);
        if (!page) return Result::failure(page.error());
        for (const auto &point : page.value()) {
            if (allPoints.size() >= 100000)
                return Result::failure(error(DbErrorCode::CapacityExceeded, QStringLiteral("工程点数超过选点预算"),
                                             QStringLiteral("HISTORY_SELECTION_POINT_BUDGET")));
            allPoints.append(point);
            if (fromStoredPolicies && point.historyPolicy) {
                if (selectedPolicies.size() >= history::MaximumHistoryPoints)
                    return Result::failure(error(DbErrorCode::CapacityExceeded, QStringLiteral("已配置历史的点数超过 %1").arg(history::MaximumHistoryPoints),
                                                 QStringLiteral("HISTORY_SELECTION_POINT_LIMIT")));
                selectedPolicies.insert(point.pointId, *point.historyPolicy);
            }
            after = point.pointId;
        }
        if (page.value().size() < 100) break;
    }
    query.prepare(QStringLiteral("SELECT screen_id,row_version,CASE WHEN OCTET_LENGTH(scene_json)<=2097152 "
                                 "THEN scene_json END FROM project_screen_scenes WHERE revision_id=? "
                                 "ORDER BY screen_id LIMIT 101"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取画面"), query.lastError(),
                                                       QStringLiteral("HISTORY_SELECTION_SCREENS_READ_FAILED")));
    QVector<screens::ScreenSceneRecord> allScreens;
    while (query.next()) {
        if (deadline.hasExpired())
            return Result::failure(error(DbErrorCode::Timeout, QStringLiteral("历史选点读取超时"),
                                         QStringLiteral("HISTORY_SELECTION_TIMEOUT")));
        if (allScreens.size() >= screens::MaximumRevisionScreens || query.value(2).isNull())
            return Result::failure(error(DbErrorCode::CapacityExceeded, QStringLiteral("画面超过选点预算"),
                                         QStringLiteral("HISTORY_SELECTION_SCREEN_BUDGET")));
        allScreens.append({projectId.toString(), revisionId.toString(), query.value(0).toString(),
                           query.value(1).toULongLong(), query.value(2).toByteArray()});
    }
    if (query.lastError().isValid())
        return Result::failure(sqlError(QStringLiteral("读取画面时连接中断"), query.lastError(),
                                        QStringLiteral("HISTORY_SELECTION_SCREENS_READ_FAILED")));
    query.finish();
    QMap<QString, QStringList> screenReferences;
    QString message;
    if (!screens::screenPointUsage(allScreens, projectId, revisionId, &screenReferences, &message))
        return Result::failure(error(DbErrorCode::InvalidData, message, QStringLiteral("HISTORY_SELECTION_INVALID")));
    // A scene may have been saved against a different node. Never offer that
    // reference as a shortcut without rechecking its current draft binding.
    QHash<QString, QString> channelNodes;
    query.prepare(QStringLiteral("SELECT channel_id,node_id FROM project_channels WHERE revision_id=? ORDER BY channel_id LIMIT 257"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取画面来源通道"), query.lastError(),
                                                        QStringLiteral("HISTORY_SELECTION_CHANNELS_READ_FAILED")));
    while (query.next()) {
        const auto channelId=query.value(0).toString(), nodeId=query.value(1).toString();
        if (channelNodes.size() >= 256 || !screens::isScreenIdentifier(channelId) || !screens::isScreenIdentifier(nodeId)
            || channelNodes.contains(channelId))
            return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面来源通道无效"), QStringLiteral("HISTORY_SELECTION_CHANNEL_INVALID")));
        channelNodes.insert(channelId,nodeId);
    }
    if (query.lastError().isValid()) return Result::failure(sqlError(QStringLiteral("读取画面来源通道中断"), query.lastError(),
                                                                      QStringLiteral("HISTORY_SELECTION_CHANNELS_READ_FAILED")));
    query.finish();
    QHash<QString,QSet<QString>> pointNodes;
    for (const auto &point:allPoints) {
        if (!screenReferences.contains(point.pointId)) continue;
        QSet<QString> nodes;
        for (const auto &input:point.iec104Inputs) if (channelNodes.contains(input.channelId)) nodes.insert(channelNodes.value(input.channelId));
        if (!nodes.isEmpty()) pointNodes.insert(point.pointId,std::move(nodes));
    }
    for (const auto &screen:allScreens) {
        QJsonObject scene;
        if (!screens::decodeScreenScene(screen.sceneJson,&scene))
            return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面内容无效"), QStringLiteral("HISTORY_SELECTION_SCREEN_INVALID")));
        for (const auto &reference:screens::screenPointReferences(scene))
            if (!pointNodes.value(reference.pointId).contains(reference.nodeId))
                return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面绑定的节点与点位来源不一致"), QStringLiteral("HISTORY_SELECTION_BINDING_INVALID")));
    }
    QMap<QString, project::SelectedHistoryPoint> selection;
    if (!project::resolveHistorySelection(projectId, revisionId, allPoints, allScreens,
                                          selectedPolicies, &selection, &message))
        return Result::failure(error(DbErrorCode::InvalidData, message, QStringLiteral("HISTORY_SELECTION_INVALID")));
    QMap<QString, project::LogicalPointType> pointTypes;
    QMap<QString, QString> selectedPointNames;
    for (const auto &point : allPoints) {
        if (screenReferences.contains(point.pointId) || selection.contains(point.pointId)) pointTypes.insert(point.pointId, point.type);
        if (selection.contains(point.pointId)) selectedPointNames.insert(point.pointId, point.name);
    }
    if (deadline.hasExpired())
        return Result::failure(error(DbErrorCode::Timeout, QStringLiteral("历史选点读取超时"),
                                     QStringLiteral("HISTORY_SELECTION_TIMEOUT")));
    return Result::success({projectId.toString(), revisionId.toString(), revisionRowVersion,
                            std::move(selection), std::move(screenReferences), std::move(pointTypes), std::move(selectedPointNames)});
}

DbResult<QHash<QString, history::HistoryRecordPolicy>>
MySqlLogicalPointRepository::publishedHistoryPolicies(
    QStringView projectId, QStringView revisionId, QStringView nodeId, bool allowHistorical, const QStringList &selectedPoints, bool eventConsumer)
{
    using Result = DbResult<QHash<QString, history::HistoryRecordPolicy>>;
    const auto bindings = publishedForwardInputBindings(projectId, revisionId, nodeId, allowHistorical, selectedPoints);
    if (!bindings) return Result::failure(bindings.error());
    const auto enabled = historyRecordingEnabled(revisionId);
    if (!enabled) return Result::failure(enabled.error());
    if (!enabled.value()) return Result::success({});
    const auto central=centralHistoryRevision(revisionId);if(!central)return Result::failure(central.error());
    QStringList placeholders;for(const auto &id:selectedPoints){Q_UNUSED(id);placeholders.append("?");}
    QSqlQuery query(m_impl->database);
    if (!query.prepare(QStringLiteral(
        "SELECT point_id, history_policy FROM logical_points "
        "WHERE revision_id=? AND history_policy IS NOT NULL")
        +(selectedPoints.isEmpty()?QString{}:QStringLiteral(" AND point_id IN (")+placeholders.join(',')+')')))
        return Result::failure(sqlError(QStringLiteral("无法准备已发布历史策略读取"),
            query.lastError(), QStringLiteral("MYSQL_HISTORY_POLICY_PREPARE_FAILED")));
    query.addBindValue(revisionId.toString());
    for(const auto &id:selectedPoints)query.addBindValue(id);
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取已发布历史策略"),
            query.lastError(), QStringLiteral("MYSQL_HISTORY_POLICY_READ_FAILED")));
    QHash<QString, history::HistoryRecordPolicy> result;
    while (query.next()) {
        history::HistoryRecordPolicy policy;
        if (!project::decodeHistoryRecordPolicy(
                query.value(1).toString().toUtf8(), &policy))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("已发布历史策略内容损坏"),
                QStringLiteral("PUBLISHED_HISTORY_POLICY_INVALID")));
        if (central.value()) policy.inputSource=eventConsumer?history::HistoryInputSource::Events:history::HistoryInputSource::Realtime;
        const QString pointId = query.value(0).toString();
        if (bindings.value().contains(pointId))
            result.insert(pointId, policy);
    }
    return Result::success(std::move(result));
}

DbResult<std::unique_ptr<MySqlLogicalPointRepository>>
MySqlLogicalPointRepository::connect(const MySqlProbeConfig &config,
                                     QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable())
        return DbResult<std::unique_ptr<MySqlLogicalPointRepository>>::failure(error(
            DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return DbResult<std::unique_ptr<MySqlLogicalPointRepository>>::failure(error(
            DbErrorCode::InvalidData, QStringLiteral("MySQL 逻辑点连接参数不完整"),
            QStringLiteral("MYSQL_POINT_CONFIG_INCOMPLETE")));
    const QString name = QStringLiteral("powercommscada-point-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return DbResult<std::unique_ptr<MySqlLogicalPointRepository>>::failure(sqlError(
            QStringLiteral("无法连接 MySQL 逻辑点仓储"), impl->database.lastError(),
            QStringLiteral("MYSQL_POINT_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return DbResult<std::unique_ptr<MySqlLogicalPointRepository>>::failure(sqlError(
            QStringLiteral("无法设置 MySQL 逻辑点仓储 UTC 时区"), timezone.lastError(),
            QStringLiteral("MYSQL_POINT_TIMEZONE_FAILED")));
    return DbResult<std::unique_ptr<MySqlLogicalPointRepository>>::success(
        std::unique_ptr<MySqlLogicalPointRepository>(
            new MySqlLogicalPointRepository(std::move(impl))));
}

DbResult<void> MySqlLogicalPointRepository::lockDraft(
    const project::LogicalPoint &point, quint64 expectedRevisionRowVersion)
{
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT project_id, revision_status, row_version FROM project_revisions "
        "WHERE revision_id=? FOR UPDATE"));
    query.addBindValue(point.revisionId);
    if (!query.exec())
        return DbResult<void>::failure(sqlError(QStringLiteral("无法锁定草稿修订"),
                                                query.lastError(),
                                                QStringLiteral("MYSQL_POINT_REVISION_LOCK_FAILED")));
    if (!query.next())
        return DbResult<void>::failure(error(DbErrorCode::NotFound,
            QStringLiteral("工程修订不存在"), QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    if (query.value(0).toString() != point.projectId)
        return DbResult<void>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("逻辑点工程与修订不一致"), QStringLiteral("POINT_PROJECT_MISMATCH")));
    if (query.value(1).toString() != QStringLiteral("draft"))
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("已发布修订不可编辑"), QStringLiteral("REVISION_NOT_DRAFT")));
    if (query.value(2).toULongLong() != expectedRevisionRowVersion)
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("草稿修订版本已变化"), QStringLiteral("REVISION_ROW_VERSION_CONFLICT")));
    return DbResult<void>::success();
}

DbResult<void> MySqlLogicalPointRepository::bumpRevision(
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
                                                query.lastError(),
                                                QStringLiteral("MYSQL_POINT_REVISION_BUMP_FAILED")));
    if (query.numRowsAffected() != 1)
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("草稿修订版本已变化"), QStringLiteral("REVISION_ROW_VERSION_CONFLICT")));
    return DbResult<void>::success();
}

DbResult<void> MySqlLogicalPointRepository::validateInputChannels(
    const project::LogicalPoint &point)
{
    for (const auto &binding : point.iec104Inputs) {
        QSqlQuery query(m_impl->database);
        query.prepare(QStringLiteral(
            "SELECT channel_role, protocol_id, protocol_config FROM project_channels "
            "WHERE revision_id=? AND channel_id=?"));
        query.addBindValue(point.revisionId);
        query.addBindValue(binding.channelId);
        if (!query.exec())
            return DbResult<void>::failure(sqlError(
                QStringLiteral("无法读取输入绑定通道"), query.lastError(),
                QStringLiteral("MYSQL_POINT_BINDING_CHANNEL_READ_FAILED")));
        if (!query.next()
            || query.value(0).toString() == QStringLiteral("forward")
            || query.value(1).toString() != QStringLiteral("iec104"))
            return DbResult<void>::failure(error(
                DbErrorCode::InvalidData, QStringLiteral("输入绑定通道不存在或协议不匹配"),
                QStringLiteral("POINT_BINDING_CHANNEL_INVALID")));
        if (binding.enabled) {
            if (query.value(2).isNull())
                return DbResult<void>::failure(error(
                    DbErrorCode::InvalidData, QStringLiteral("启用的输入绑定缺少通道协议参数"),
                    QStringLiteral("POINT_BINDING_CHANNEL_UNCONFIGURED")));
            project::Iec104ClientSettings settings;
            if (!project::decodeIec104ClientSettings(
                    query.value(2).toString().toUtf8(), &settings))
                return DbResult<void>::failure(error(
                    DbErrorCode::InvalidData, QStringLiteral("输入绑定通道协议参数无效"),
                    QStringLiteral("POINT_BINDING_CHANNEL_CONFIG_INVALID")));
            if ((binding.typeId == 30 || binding.typeId == 31
                 || binding.typeId == 34 || binding.typeId == 35
                 || binding.typeId == 36)
                && settings.stationTimeZone.isEmpty())
                return DbResult<void>::failure(error(
                    DbErrorCode::InvalidData, QStringLiteral("CP56 输入绑定要求通道时区"),
                    QStringLiteral("POINT_BINDING_TIMEZONE_REQUIRED")));
        }
    }
    return DbResult<void>::success();
}

DbResult<project::LogicalPoint> MySqlLogicalPointRepository::finishWrite(
    QStringView revisionId, QStringView pointId)
{
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        const bool unknown = source.type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(error(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("逻辑点提交结果未知，请按修订和点位 ID 查证")
                    : QStringLiteral("无法提交逻辑点事务"),
            QStringLiteral("MYSQL_POINT_COMMIT_FAILED")));
    }
    const auto stored = find(revisionId, pointId);
    if (!stored) return DbResult<project::LogicalPoint>::failure(stored.error());
    if (!stored.value()) return DbResult<project::LogicalPoint>::failure(error(
        DbErrorCode::CommitResultUnknown, QStringLiteral("提交后无法确认逻辑点结果"),
        QStringLiteral("MYSQL_POINT_RESULT_UNKNOWN")));
    return DbResult<project::LogicalPoint>::success(*stored.value());
}

DbResult<project::LogicalPoint> MySqlLogicalPointRepository::createInDraft(
    const project::LogicalPoint &candidate, quint64 expectedRevisionRowVersion)
{
    return createPointInDraft(candidate,expectedRevisionRowVersion,{},0);
}
// Caller holds the draft revision lock and owns the transaction.
DbResult<void> MySqlLogicalPointRepository::shiftGeneratedDraftAddresses(
    const project::LogicalPoint &point, const project::LogicalPoint &reference, quint32 insertedCount)
{
    using Result=DbResult<void>;
    using Type=project::LogicalPointType;
    auto unsafe=[](const QString &reason){
        return Result::failure(error(DbErrorCode::Conflict,reason,QStringLiteral("POINT_SHIFT_UNSAFE")));
    };
    const auto &binding=point.iec104Inputs.first();
    const auto family=[](Type type){return type==Type::DoublePoint?Type::SinglePoint:type;};
    if (!binding.enabled || reference.iec104Inputs.size()!=1 || !reference.iec104Inputs.first().enabled
        || reference.iec104Inputs.first().ioa>=0xffffff || reference.iec104Inputs.first().ioa+1!=binding.ioa
        || !insertedCount || insertedCount>0x1000000u-binding.ioa
        || (family(point.type)!=Type::SinglePoint&&point.type!=Type::Analog&&point.type!=Type::Counter))
        return unsafe(QStringLiteral("只能在同类、单绑定、已启用的参考点下一号插入。"));

    struct Shift { QString pointId; quint64 rowVersion; project::Iec104InputBinding binding; };
    QList<Shift> chain;
    QSqlQuery scan(m_impl->database);
    scan.prepare(QStringLiteral(
        "SELECT p.point_id,p.point_type,p.row_version,p.iec104_inputs,b.ioa "
        "FROM logical_points p JOIN JSON_TABLE(p.iec104_inputs,'$[*]' COLUMNS("
        "channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$.channelId',"
        "ioa INT UNSIGNED PATH '$.ioa')) b "
        "WHERE p.revision_id=? AND b.channel_id=? AND b.ioa>=? ORDER BY b.ioa,p.point_id LIMIT 10001"));
    scan.addBindValue(point.revisionId);
    scan.addBindValue(binding.channelId);
    scan.addBindValue(binding.ioa);
    if(!scan.exec())return Result::failure(sqlError("无法读取连续采集点号",scan.lastError(),"POINT_SHIFT_READ"));
    // Reserve the full insertion block, then advance only rows it displaces.
    // Gaps beyond that block absorb the shift; later unrelated rows stay put.
    quint32 lastAssigned=binding.ioa+insertedCount-1;
    quint32 previous=0;
    while(scan.next()){
        const auto ioa=scan.value(4).toUInt();
        if(ioa>lastAssigned)break;
        const auto id=scan.value(0).toString();
        const auto version=scan.value(2).toULongLong();
        Type type;
        QVector<project::Iec104InputBinding> existing;
        if(ioa<=previous || lastAssigned==0xffffff || chain.size()>=10000
            || !version || version==std::numeric_limits<quint64>::max()
            || !project::parseLogicalPointType(scan.value(1).toString(),&type) || family(type)!=family(point.type)
            || !project::decodeIec104InputBindings(scan.value(3).toString().toUtf8(),&existing)
            || existing.size()!=1 || !existing.first().enabled || existing.first().channelId!=binding.channelId
            || existing.first().ioa!=ioa)
            return unsafe(QStringLiteral("连续号段里有重复点号、其他点类型、停用或多重绑定，或已超出可顺延范围。未改动任何点号。"));
        auto shifted=existing.first();
        shifted.ioa=++lastAssigned;
        previous=ioa;
        chain.append({id,version,shifted});
    }
    if(scan.lastError().isValid())return Result::failure(sqlError("读取顺延号段中断",scan.lastError(),"POINT_SHIFT_READ"));
    scan.finish();
    if(chain.isEmpty())return Result::success(); // The next address was already free.

    // Move tail first, retaining each logical point and binding ID.
    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral("UPDATE logical_points SET iec104_inputs=?,row_version=row_version+1,"
        "updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND point_id=? AND row_version=?"));
    for(auto it=chain.crbegin();it!=chain.crend();++it){
        update.bindValue(0,QString::fromUtf8(project::encodeIec104InputBindings({it->binding})));
        update.bindValue(1,point.revisionId);
        update.bindValue(2,it->pointId);
        update.bindValue(3,it->rowVersion);
        if(!update.exec())return Result::failure(sqlError("无法顺延采集点号",update.lastError(),"POINT_SHIFT_UPDATE"));
        if(update.numRowsAffected()!=1)return unsafe(QStringLiteral("号段已变化，请重新读取。"));
    }
    return Result::success();
}

DbResult<project::LogicalPoint> MySqlLogicalPointRepository::createReferencedInDraft(
    const project::LogicalPoint &candidate, quint64 expectedRevisionRowVersion, QStringView reference, quint64 referenceVersion, bool shiftGeneratedAddresses)
{
    if(reference.isEmpty()||!referenceVersion)return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::InvalidData,"参考点参数无效","POINT_REFERENCE_INVALID"));
    return createPointInDraft(candidate,expectedRevisionRowVersion,reference,referenceVersion,shiftGeneratedAddresses);
}
DbResult<project::LogicalPoint> MySqlLogicalPointRepository::createPointInDraft(
    const project::LogicalPoint &candidate, quint64 expectedRevisionRowVersion, QStringView reference, quint64 referenceVersion, bool shiftGeneratedAddresses)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return DbResult<project::LogicalPoint>::failure(thread.error());
    project::LogicalPoint point = candidate;
    point.name = point.name.trimmed();
    point.unit = point.unit.trimmed();
    if (point.unit.isNull()) point.unit = QStringLiteral("");
    point.rowVersion = 1;
    point.createdAtUtc = {};
    point.updatedAtUtc = {};
    QString validation;
    if (!expectedRevisionRowVersion || !project::validateLogicalPoint(point, &validation))
        return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("逻辑点参数无效：%1").arg(validation),
            QStringLiteral("POINT_CREATE_INVALID")));
    if (!m_impl->database.transaction())
        return DbResult<project::LogicalPoint>::failure(sqlError(
            QStringLiteral("无法开始逻辑点事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_POINT_BEGIN_FAILED")));
    const auto locked = lockDraft(point, expectedRevisionRowVersion);
    if (!locked) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(locked.error()); }
    const auto inputs = validateInputChannels(point);
    if (!inputs) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(inputs.error()); }
    QVariant maintenanceOrder;
    if(!reference.isEmpty()) {
        const auto ref=find(point.revisionId,reference);
        auto fail=[&](DbError failure){m_impl->database.rollback();return DbResult<project::LogicalPoint>::failure(std::move(failure));};
        if(!ref)return fail(ref.error());
        if(!ref.value()||ref.value()->rowVersion!=referenceVersion||ref.value()->type!=point.type||point.iec104Inputs.size()!=1)
            return fail(error(DbErrorCode::Conflict,"参考点已变化，请重新读取","POINT_REFERENCE_CHANGED"));
        int matches=0;for(const auto &binding:ref.value()->iec104Inputs)matches+=binding.channelId==point.iec104Inputs.first().channelId;
        if(matches!=1)return fail(error(DbErrorCode::InvalidData,"参考点采集通道不唯一或不匹配","POINT_REFERENCE_CHANNEL"));
        if(shiftGeneratedAddresses){
            const auto shifted=shiftGeneratedDraftAddresses(point,*ref.value());
            if(!shifted)return fail(shifted.error());
        }else{
            QSqlQuery occupied(m_impl->database);
            occupied.prepare("SELECT 1 FROM logical_points WHERE revision_id=? AND JSON_CONTAINS(iec104_inputs,JSON_OBJECT('channelId',?,'ioa',?)) LIMIT 1");
            occupied.addBindValue(point.revisionId);occupied.addBindValue(point.iec104Inputs.first().channelId);occupied.addBindValue(point.iec104Inputs.first().ioa);
            if(!occupied.exec())return fail(sqlError("无法核验采集地址",occupied.lastError(),"POINT_REFERENCE_ADDRESS_READ"));
            if(occupied.next())return fail(error(DbErrorCode::Conflict,"采集地址已被使用，请填写空闲地址","POINT_REFERENCE_ADDRESS_OCCUPIED"));
            occupied.finish();
        }

        // The draft lock serializes this metadata update with other point writes.
        // Unranked rows (including ordinary adds) always trail ranked rows.
        QSqlQuery order(m_impl->database);
        auto readOrder = [&]() {
            order.prepare(QStringLiteral(
                "SELECT r.maintenance_order,(SELECT MIN(n.maintenance_order) FROM logical_points n "
                "WHERE n.revision_id=r.revision_id AND n.maintenance_order>r.maintenance_order) "
                "FROM logical_points r WHERE r.revision_id=? AND r.point_id=?"));
            order.addBindValue(point.revisionId);
            order.addBindValue(reference.toString());
            return order.exec() && order.next();
        };
        if(!readOrder())return fail(sqlError("无法读取参考点顺序",order.lastError(),"POINT_ORDER_READ"));
        auto rank=order.value(0).toULongLong();
        auto next=order.value(1).toULongLong();
        order.finish();
        if(!rank || (next && (next<=rank || next-rank<=1))){
            QSqlQuery reindex(m_impl->database);
            reindex.prepare(QStringLiteral(
                "UPDATE logical_points p JOIN (SELECT point_id, "
                "1024*ROW_NUMBER() OVER (ORDER BY maintenance_order IS NULL, maintenance_order, created_at, point_id) AS new_rank "
                "FROM logical_points WHERE revision_id=?) ranks ON p.point_id=ranks.point_id "
                "SET p.maintenance_order=ranks.new_rank WHERE p.revision_id=?"));
            reindex.addBindValue(point.revisionId);
            reindex.addBindValue(point.revisionId);
            if(!reindex.exec())return fail(sqlError("无法整理采集点列表顺序",reindex.lastError(),"POINT_ORDER_REINDEX"));
            reindex.finish();
            if(!readOrder())return fail(sqlError("无法重新读取参考点顺序",order.lastError(),"POINT_ORDER_READ"));
            rank=order.value(0).toULongLong();
            next=order.value(1).toULongLong();
            order.finish();
        }
        if(!rank || (next && (next<=rank || next-rank<=1)) || (!next&&rank>std::numeric_limits<quint64>::max()-1024))
            return fail(error(DbErrorCode::InvalidData,"无法在参考点后安排列表位置","POINT_ORDER_INVALID"));
        maintenanceOrder=QVariant::fromValue(rank+(next?(next-rank)/2:1024));
    }
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "INSERT INTO logical_points (revision_id, point_id, point_type, point_name, "
        "unit, row_version, created_at, updated_at, iec104_inputs, history_policy, state_semantics, maintenance_order) "
        "VALUES (?, ?, ?, ?, ?, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), ?, ?, ?, ?)"));
    query.addBindValue(point.revisionId);
    query.addBindValue(point.pointId);
    query.addBindValue(project::logicalPointTypeName(point.type));
    query.addBindValue(point.name);
    query.addBindValue(point.unit);
    query.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings(
        point.iec104Inputs)));
    query.addBindValue(point.historyPolicy
        ? QVariant(QString::fromUtf8(project::encodeHistoryRecordPolicy(
            *point.historyPolicy))) : QVariant{});
    query.addBindValue(point.stateSemantics
        ? QVariant(QString::fromUtf8(project::encodeSinglePointStateSemantics(*point.stateSemantics))) : QVariant{});
    query.addBindValue(maintenanceOrder);
    if (!query.exec()) {
        const DbError failure = sqlError(QStringLiteral("无法创建逻辑点"), query.lastError(),
                                         QStringLiteral("MYSQL_POINT_INSERT_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(failure);
    }
    query.finish();
    const auto forwarding = validateForwardingReferences(m_impl->database,point.projectId,point.revisionId);
    if (!forwarding) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(forwarding.error()); }
    const auto bumped = bumpRevision(point.revisionId, expectedRevisionRowVersion);
    if (!bumped) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(bumped.error()); }
    return finishWrite(point.revisionId, point.pointId);
}

DbResult<quint64> MySqlLogicalPointRepository::createBatchInDraft(
    const QVector<project::LogicalPoint> &candidates, quint64 expectedRevisionRowVersion)
{
    return insertDraftBatch(candidates, expectedRevisionRowVersion, {}, 0, {});
}

DbResult<quint64> MySqlLogicalPointRepository::pasteInDraft(
    const QVector<project::LogicalPoint> &candidates, quint64 expectedRevisionRowVersion,
    QStringView reference, quint64 referenceVersion, const std::function<bool()> &authorize)
{
    using Result=DbResult<quint64>;
    if(!authorize || !authorize())
        return Result::failure(error(DbErrorCode::PermissionDenied, "无权编辑该工程点位", "POINT_PASTE_ACCESS_DENIED"));
    if(candidates.isEmpty() || candidates.size()>100 || reference.isEmpty()!=(referenceVersion==0)
        || (!reference.isEmpty()&&!project::isForwardingIdentifier(reference)))
        return Result::failure(error(DbErrorCode::InvalidData, "粘贴点批次参数无效", "POINT_PASTE_INVALID"));
    using Type=project::LogicalPointType;
    const auto &first=candidates.first();
    QSet<quint32> ioas;
    for(const auto &point:candidates){
        if(point.type!=first.type || (point.type!=Type::SinglePoint&&point.type!=Type::DoublePoint&&point.type!=Type::Analog&&point.type!=Type::Counter)
            || point.pointId==reference || point.iec104Inputs.size()!=1 || !point.iec104Inputs.first().enabled)
            return Result::failure(error(DbErrorCode::InvalidData, "粘贴仅支持单通道、同类型的已启用绑定点", "POINT_PASTE_POINT_INVALID"));
        const auto &binding=point.iec104Inputs.first();
        if(binding.channelId!=first.iec104Inputs.first().channelId || !binding.ioa || ioas.contains(binding.ioa)
            || (!reference.isEmpty() && binding.ioa!=first.iec104Inputs.first().ioa+quint32(ioas.size())))
            return Result::failure(error(DbErrorCode::InvalidData, "粘贴批次通道或地址无效，插入地址须连续", "POINT_PASTE_ADDRESS_INVALID"));
        ioas.insert(binding.ioa);
    }
    return insertDraftBatch(candidates, expectedRevisionRowVersion, reference, referenceVersion, authorize);
}

DbResult<quint64> MySqlLogicalPointRepository::insertDraftBatch(
    const QVector<project::LogicalPoint> &candidates, quint64 expectedRevisionRowVersion,
    QStringView reference, quint64 referenceVersion, const std::function<bool()> &authorize)
{
    using Result = DbResult<quint64>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return Result::failure(thread.error());
    if (candidates.isEmpty() || candidates.size() > 500 || !expectedRevisionRowVersion
        || expectedRevisionRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData, "草稿点批次参数无效", "POINT_BATCH_INPUT_INVALID"));
    auto points = candidates;
    QSet<QString> ids, bindingIds, inputChecks;
    project::LogicalPoint channelChecks = points.first(); channelChecks.iec104Inputs.clear();
    QVector<QByteArray> inputs, policies, semantics;
    qsizetype bytes = 0;
    for (auto &point : points) {
        point.name = point.name.trimmed(); point.unit = point.unit.trimmed();
        if (point.unit.isNull()) point.unit = QStringLiteral("");
        point.rowVersion = 1; point.createdAtUtc = {}; point.updatedAtUtc = {};
        if (point.projectId != points.first().projectId || point.revisionId != points.first().revisionId
            || !project::validateLogicalPoint(point) || ids.contains(point.pointId))
            return Result::failure(error(DbErrorCode::InvalidData, "草稿点批次定义无效", "POINT_BATCH_DEFINITION_INVALID"));
        ids.insert(point.pointId);
        for (const auto &binding : point.iec104Inputs) {
            if (bindingIds.contains(binding.bindingId))
                return Result::failure(error(DbErrorCode::InvalidData, "草稿点批次绑定重复", "POINT_BATCH_BINDING_DUPLICATE"));
            bindingIds.insert(binding.bindingId);
            const auto key = binding.channelId + '/' + QString::number(binding.typeId) + '/' + QString::number(binding.enabled);
            if (!inputChecks.contains(key)) { inputChecks.insert(key); channelChecks.iec104Inputs.append(binding); }
        }
        inputs.append(project::encodeIec104InputBindings(point.iec104Inputs));
        policies.append(point.historyPolicy ? project::encodeHistoryRecordPolicy(*point.historyPolicy) : QByteArray{});
        semantics.append(point.stateSemantics ? project::encodeSinglePointStateSemantics(*point.stateSemantics) : QByteArray{});
        bytes += inputs.last().size() + policies.last().size() + semantics.last().size()
            + point.name.toUtf8().size() + point.unit.toUtf8().size() + 512;
        if (bytes > 8 * 1024 * 1024)
            return Result::failure(error(DbErrorCode::CapacityExceeded, "草稿点批次字节超限", "POINT_BATCH_BYTE_LIMIT"));
    }
    if (!m_impl->database.transaction())
        return Result::failure(sqlError("无法开始点批次事务", m_impl->database.lastError(), "POINT_BATCH_BEGIN_FAILED"));
    const auto fail = [&](DbError failure) -> Result { m_impl->database.rollback(); return Result::failure(std::move(failure)); };
    const auto locked = lockDraft(points.first(), expectedRevisionRowVersion);
    if (!locked) return fail(locked.error());
    const auto checked = validateInputChannels(channelChecks);
    if (!checked) return fail(checked.error());
    if (!reference.isEmpty()) {
        const auto ref=find(points.first().revisionId, reference);
        if (!ref) return fail(ref.error());
        if (!ref.value() || ref.value()->rowVersion!=referenceVersion || ref.value()->type!=points.first().type
            || ref.value()->iec104Inputs.size()!=1
            || ref.value()->iec104Inputs.first().channelId!=points.first().iec104Inputs.first().channelId)
            return fail(error(DbErrorCode::Conflict, "参考点已变化，请重新读取", "POINT_REFERENCE_CHANGED"));
        const auto shifted=shiftGeneratedDraftAddresses(points.first(),*ref.value(),quint32(points.size()));
        if (!shifted) return fail(shifted.error());
    } else if (authorize) {
        QJsonArray ioas;
        for (const auto &point:points) ioas.append(int(point.iec104Inputs.first().ioa));
        QSqlQuery occupied(m_impl->database);
        occupied.prepare(QStringLiteral(
            "SELECT 1 FROM logical_points p JOIN JSON_TABLE(p.iec104_inputs,'$[*]' COLUMNS("
            "channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$.channelId',"
            "ioa INT UNSIGNED PATH '$.ioa')) b "
            "JOIN JSON_TABLE(?,'$[*]' COLUMNS(requested_ioa INT UNSIGNED PATH '$')) a ON a.requested_ioa=b.ioa "
            "WHERE p.revision_id=? AND b.channel_id=? LIMIT 1"));
        occupied.addBindValue(QString::fromUtf8(QJsonDocument(ioas).toJson(QJsonDocument::Compact)));
        occupied.addBindValue(points.first().revisionId);
        occupied.addBindValue(points.first().iec104Inputs.first().channelId);
        if (!occupied.exec()) return fail(sqlError("无法核验粘贴点地址",occupied.lastError(),"POINT_PASTE_ADDRESS_READ"));
        if (occupied.next()) return fail(error(DbErrorCode::Conflict, "粘贴地址已占用，请重新读取", "POINT_PASTE_ADDRESS_OCCUPIED"));
        if (occupied.lastError().isValid()) return fail(sqlError("核验粘贴点地址中断",occupied.lastError(),"POINT_PASTE_ADDRESS_READ"));
    }
    QStringList rows;
    for (qsizetype i = 0; i < points.size(); ++i)
        rows.append("(?, ?, ?, ?, ?, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), ?, ?, ?)");
    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral("INSERT INTO logical_points (revision_id, point_id, point_type, point_name, "
        "unit, row_version, created_at, updated_at, iec104_inputs, history_policy, state_semantics) VALUES ") + rows.join(','));
    for (qsizetype i = 0; i < points.size(); ++i) {
        const auto &point = points[i];
        insert.addBindValue(point.revisionId); insert.addBindValue(point.pointId);
        insert.addBindValue(project::logicalPointTypeName(point.type));
        insert.addBindValue(point.name); insert.addBindValue(point.unit);
        insert.addBindValue(QString::fromUtf8(inputs[i]));
        insert.addBindValue(point.historyPolicy ? QVariant(QString::fromUtf8(policies[i])) : QVariant{});
        insert.addBindValue(point.stateSemantics ? QVariant(QString::fromUtf8(semantics[i])) : QVariant{});
    }
    if (!insert.exec()) return fail(sqlError("无法保存草稿点批次", insert.lastError(), "POINT_BATCH_INSERT_FAILED"));
    if (insert.numRowsAffected() != points.size())
        return fail(error(DbErrorCode::Internal, "草稿点批次写入不完整", "POINT_BATCH_INSERT_COUNT"));
    insert.finish();
    const auto forwarding = validateForwardingReferences(m_impl->database,points.first().projectId,points.first().revisionId);
    if (!forwarding) return fail(forwarding.error());
    const auto bumped = bumpRevision(points.first().revisionId, expectedRevisionRowVersion);
    if (!bumped) return fail(bumped.error());
    if (authorize && !authorize())
        return fail(error(DbErrorCode::PermissionDenied, "授权已变化，未保存点位", "POINT_PASTE_ACCESS_DENIED"));
    if (!m_impl->database.commit()) {
        const auto source = m_impl->database.lastError();
        if (source.type() != QSqlError::ConnectionError) return fail(sqlError("无法提交草稿点批次", source, "POINT_BATCH_COMMIT_FAILED"));
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            "草稿点批次提交结果未知，须按原修订及点ID核查", "POINT_BATCH_COMMIT_UNKNOWN"));
    }
    return Result::success(expectedRevisionRowVersion + 1);
}

DbResult<std::optional<project::LogicalPoint>> MySqlLogicalPointRepository::find(
    QStringView revisionId, QStringView pointId)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return DbResult<std::optional<project::LogicalPoint>>::failure(thread.error());
    if (revisionId.isEmpty() || revisionId.size() > 64 || pointId.isEmpty() || pointId.size() > 64)
        return DbResult<std::optional<project::LogicalPoint>>::failure(error(
            DbErrorCode::InvalidData, QStringLiteral("逻辑点查询参数无效"),
            QStringLiteral("POINT_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT r.project_id, p.revision_id, p.point_id, p.point_type, "
        "p.point_name, p.unit, p.row_version, p.created_at, p.updated_at, "
        "p.iec104_inputs, p.history_policy, CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END, OCTET_LENGTH(p.state_semantics) "
        "FROM logical_points p JOIN project_revisions r ON r.revision_id=p.revision_id "
        "WHERE p.revision_id=? AND p.point_id=?"));
    query.addBindValue(revisionId.toString());
    query.addBindValue(pointId.toString());
    if (!query.exec()) return DbResult<std::optional<project::LogicalPoint>>::failure(sqlError(
        QStringLiteral("无法读取逻辑点"), query.lastError(), QStringLiteral("MYSQL_POINT_READ_FAILED")));
    if (!query.next()) return DbResult<std::optional<project::LogicalPoint>>::success(std::nullopt);
    const auto point = readPointRow(query);
    if (!point) return DbResult<std::optional<project::LogicalPoint>>::failure(point.error());
    return DbResult<std::optional<project::LogicalPoint>>::success(point.value());
}

DbResult<QList<project::LogicalPoint>> MySqlLogicalPointRepository::list(
    QStringView revisionId, QStringView afterPointId, QStringView channelId, int limit)
{
    return listFiltered(revisionId, afterPointId, channelId, {}, limit);
}

DbResult<QList<project::LogicalPoint>> MySqlLogicalPointRepository::search(
    QStringView revisionId, QStringView afterPointId, QStringView text, int limit)
{
    const QString normalized = text.toString().trimmed();
    return listFiltered(revisionId, afterPointId, {}, normalized, limit);
}

DbResult<QList<project::LogicalPoint>> MySqlLogicalPointRepository::searchInChannel(
    QStringView revisionId, QStringView afterPointId, QStringView channelId, QStringView text, int limit)
{
    const QString normalized = text.toString().trimmed();
    return listFiltered(revisionId, afterPointId, channelId, normalized, limit);
}

namespace {
QString pointListFilter(QStringView channelId, QStringView search, QStringView kind = {})
{
    QString sql;
    // The same predicate protects channel deletion; disabled references remain visible.
    if (!channelId.isEmpty())
        sql += QStringLiteral(" AND JSON_CONTAINS(p.iec104_inputs, JSON_OBJECT('channelId', ?))=1");
    // A fixed explicit escape character avoids dependence on NO_BACKSLASH_ESCAPES.
    // Bind the escaped literal; '%' and '_' in user text never become wildcards.
    // IDs are ASCII while names are UTF-8: normalize all search operands and the
    // escape operand explicitly, so a Unicode term is never coerced into ASCII.
    if (!search.isEmpty())
        sql += QStringLiteral(" AND (LOWER(CONVERT(p.point_id USING utf8mb4)) COLLATE utf8mb4_bin"
            " LIKE LOWER(CONVERT(? USING utf8mb4)) COLLATE utf8mb4_bin"
            " ESCAPE _utf8mb4'!' COLLATE utf8mb4_bin"
            " OR LOWER(p.point_name) COLLATE utf8mb4_bin"
            " LIKE LOWER(CONVERT(? USING utf8mb4)) COLLATE utf8mb4_bin"
            " ESCAPE _utf8mb4'!' COLLATE utf8mb4_bin)");
    if(kind==u"signal")sql+=" AND p.point_type IN ('single_point','double_point')";
    if(kind==u"measurement")sql+=" AND p.point_type='analog'";
    if(kind==u"other")sql+=" AND p.point_type NOT IN ('single_point','double_point','analog')";
    return sql;
}
void bindPointListFilter(QSqlQuery &query, QStringView channelId, QStringView search)
{
    if (!channelId.isEmpty()) query.addBindValue(channelId.toString());
    if (!search.isEmpty()) {
        QString literal = search.toString();
        literal.replace(u'!', QStringLiteral("!!"));
        literal.replace(u'%', QStringLiteral("!%"));
        literal.replace(u'_', QStringLiteral("!_"));
        literal.prepend(u'%');
        literal.append(u'%');
        query.addBindValue(literal);
        query.addBindValue(literal);
    }
}
} // namespace

DbResult<QList<project::LogicalPoint>> MySqlLogicalPointRepository::listFiltered(
    QStringView revisionId, QStringView afterPointId, QStringView channelId,
    QStringView search, int limit, qint64 offset, QStringView kind)
{
    using Result = DbResult<QList<project::LogicalPoint>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return Result::failure(thread.error());
    if (revisionId.isEmpty() || revisionId.size() > 64 || afterPointId.size() > 64
        || channelId.size() > 64 || search.size() > 128 || limit < 1 || limit > 101 || offset < 0)
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("逻辑点分页参数无效"), QStringLiteral("POINT_LIST_INVALID")));
    QString sql = QStringLiteral(
        "SELECT r.project_id, p.revision_id, p.point_id, p.point_type, "
        "p.point_name, p.unit, p.row_version, p.created_at, p.updated_at, "
        "p.iec104_inputs, p.history_policy, CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END, OCTET_LENGTH(p.state_semantics) FROM logical_points p "
        "JOIN project_revisions r ON r.revision_id=p.revision_id "
        "WHERE p.revision_id=? AND p.point_id>?");
    sql += pointListFilter(channelId, search,kind);
    const bool sortByAddress=!channelId.isEmpty()&&!kind.isEmpty();
    sql += sortByAddress?pointAddressOrderSql(QStringLiteral("p")):QStringLiteral(" ORDER BY p.point_id");
    sql += QStringLiteral(" LIMIT ? OFFSET ?");
    QSqlQuery query(m_impl->database);
    if (!query.prepare(sql)) return Result::failure(sqlError(
        QStringLiteral("无法准备逻辑点列表"), query.lastError(), QStringLiteral("MYSQL_POINT_LIST_PREPARE_FAILED")));
    query.addBindValue(revisionId.toString());
    query.addBindValue(afterPointId.isEmpty() ? QStringLiteral("") : afterPointId.toString());
    bindPointListFilter(query, channelId, search);
    if(sortByAddress)query.addBindValue(channelId.toString());
    query.addBindValue(limit);
    query.addBindValue(offset);
    if (!query.exec()) return Result::failure(sqlError(
        QStringLiteral("无法读取逻辑点列表"), query.lastError(), QStringLiteral("MYSQL_POINT_LIST_FAILED")));
    QList<project::LogicalPoint> points;
    while (query.next()) {
        const auto point = readPointRow(query);
        if (!point) return Result::failure(point.error());
        points.append(point.value());
    }
    if (query.lastError().isValid()) return Result::failure(sqlError(
        QStringLiteral("读取逻辑点列表时连接中断"), query.lastError(), QStringLiteral("MYSQL_POINT_LIST_FAILED")));
    return Result::success(std::move(points));
}

DbResult<project::LogicalPointPage> MySqlLogicalPointRepository::pageInChannel(
    QStringView revisionId, QStringView channelId, QStringView text,
    int pageNumber, int pageSize, bool lastPage, QStringView kind)
{
    using Result = DbResult<project::LogicalPointPage>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return Result::failure(thread.error());
    const auto search = text.toString().trimmed();
    if (revisionId.isEmpty() || revisionId.size() > 64 || channelId.size() > 64
        || search.size() > 128 || pageNumber < 1 || pageSize < 1 || pageSize > 100
        || (!kind.isEmpty()&&kind!=u"signal"&&kind!=u"measurement"&&kind!=u"other"))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("逻辑点分页参数无效"), QStringLiteral("POINT_PAGE_INVALID")));
    QSqlQuery count(m_impl->database);
    const auto sql = QStringLiteral("SELECT COUNT(*) FROM logical_points p WHERE p.revision_id=?")
        + pointListFilter(channelId, search,kind);
    if (!count.prepare(sql)) return Result::failure(sqlError(
        QStringLiteral("无法准备逻辑点统计"), count.lastError(), QStringLiteral("MYSQL_POINT_COUNT_PREPARE_FAILED")));
    count.addBindValue(revisionId.toString());
    bindPointListFilter(count, channelId, search);
    if (!count.exec() || !count.next()) return Result::failure(sqlError(
        QStringLiteral("无法统计逻辑点"), count.lastError(), QStringLiteral("MYSQL_POINT_COUNT_FAILED")));
    bool okay = false;
    const auto total = count.value(0).toULongLong(&okay);
    if (!okay || total > quint64(std::numeric_limits<int>::max()))
        return Result::failure(error(DbErrorCode::CapacityExceeded,
            QStringLiteral("逻辑点统计超出分页范围"), QStringLiteral("POINT_PAGE_CAPACITY")));
    count.finish();
    project::LogicalPointPage page;
    page.totalCount = total;
    page.totalPages = qMax(1, int((total + quint64(pageSize) - 1) / quint64(pageSize)));
    page.pageNumber = lastPage ? page.totalPages : qMin(pageNumber, page.totalPages);
    const qint64 offset = qint64(page.pageNumber - 1) * pageSize;
    // Read at most one predecessor as the exact published-catalog anchor.
    // Full definitions remain bounded to 101 rows, regardless of target page.
    auto rows = listFiltered(revisionId, {}, channelId, search,
        pageSize + (offset > 0 ? 1 : 0), qMax(qint64(0), offset - 1),kind);
    if (!rows) return Result::failure(rows.error());
    page.points = rows.takeValue();
    if (offset > 0 && !page.points.isEmpty()) page.afterPointId = page.points.takeFirst().pointId;
    return Result::success(std::move(page));
}

DbResult<project::LogicalPoint> MySqlLogicalPointRepository::updateInDraft(
    const project::LogicalPoint &candidate, quint64 expectedRevisionRowVersion,
    quint64 expectedPointRowVersion)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return DbResult<project::LogicalPoint>::failure(thread.error());
    project::LogicalPoint point = candidate;
    point.name = point.name.trimmed();
    point.unit = point.unit.trimmed();
    if (point.unit.isNull()) point.unit = QStringLiteral("");
    QString validation;
    if (!expectedRevisionRowVersion || !expectedPointRowVersion
        || !project::validateLogicalPoint(point, &validation))
        return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("逻辑点修改参数无效：%1").arg(validation),
            QStringLiteral("POINT_UPDATE_INVALID")));
    if (!m_impl->database.transaction())
        return DbResult<project::LogicalPoint>::failure(sqlError(
            QStringLiteral("无法开始逻辑点修改事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_POINT_UPDATE_BEGIN_FAILED")));
    const auto locked = lockDraft(point, expectedRevisionRowVersion);
    if (!locked) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(locked.error()); }
    const auto inputs = validateInputChannels(point);
    if (!inputs) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(inputs.error()); }
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        point.projectId, point.revisionId, &point);
    if (!forwardingReferences) {
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(forwardingReferences.error());
    }
    // Preserve scene references while changing a logical point's physical input
    // assignments. Screen writes use this same draft lock, so the check and write
    // cannot race with a new scene binding.
    const auto equipmentReferences=validateEquipmentReferences(m_impl->database,point.projectId,point.revisionId,&point);
    if (!equipmentReferences) {
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(equipmentReferences.error());
    }
    const auto calculationReferences=validateCalculationReferences(m_impl->database,point.projectId,point.revisionId,&point);
    if (!calculationReferences) {
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(calculationReferences.error());
    }
    QSet<QString> candidateNodes;
    for (const auto &binding : point.iec104Inputs) {
        QSqlQuery channel(m_impl->database);
        channel.prepare(QStringLiteral("SELECT node_id FROM project_channels WHERE revision_id=? AND channel_id=? LIMIT 1"));
        channel.addBindValue(point.revisionId);
        channel.addBindValue(binding.channelId);
        if (!channel.exec()) {
            const auto failure = sqlError(QStringLiteral("无法核对画面引用来源"), channel.lastError(), QStringLiteral("MYSQL_POINT_SCREEN_CHANNEL_CHECK_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::LogicalPoint>::failure(failure);
        }
        if (channel.next()) candidateNodes.insert(channel.value(0).toString());
    }
    QSqlQuery scenes(m_impl->database);
    scenes.prepare(QStringLiteral(
        "SELECT scene_json FROM project_screen_scenes WHERE revision_id=? "
        "AND (JSON_CONTAINS(JSON_EXTRACT(CONVERT(scene_json USING utf8mb4), '$.elements[*].binding.pointId'), JSON_QUOTE(?))=1 "
        "OR JSON_CONTAINS(JSON_EXTRACT(CONVERT(scene_json USING utf8mb4), '$.elements[*].statusBindings.*.pointId'), JSON_QUOTE(?))=1) LIMIT 101"));
    scenes.addBindValue(point.revisionId);
    scenes.addBindValue(point.pointId);
    scenes.addBindValue(point.pointId);
    if (!scenes.exec()) {
        const auto failure = sqlError(QStringLiteral("无法核对逻辑点的画面引用"), scenes.lastError(), QStringLiteral("MYSQL_POINT_SCREEN_REFERENCES_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(failure);
    }
    qsizetype sceneCount = 0;
    while (scenes.next()) {
        QJsonObject scene;
        if (++sceneCount > screens::MaximumRevisionScreens
            || !screens::decodeScreenScene(scenes.value(0).toByteArray(), &scene)) {
            m_impl->database.rollback();
            return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("草稿画面引用记录无效"), QStringLiteral("DRAFT_SCREEN_REFERENCE_INVALID")));
        }
        const auto type = project::logicalPointTypeName(point.type);
        const auto composition = screens::screenComposition(scene);
        for (const auto &reference : screens::screenPointReferences(scene)) {
            if (reference.pointId == point.pointId && (!composition.acceptsSourceType(point.pointId, type)
                    || !screens::validateCollectorPointType(scene, point.pointId, reference.nodeId, type))) {
                m_impl->database.rollback();return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::Conflict,QStringLiteral("逻辑点类型与画面绑定不符，请先调整画面"),QStringLiteral("DRAFT_POINT_SCREEN_TYPE_CONFLICT")));
            }
            if (reference.pointId == point.pointId && !candidateNodes.contains(reference.nodeId)) {
                m_impl->database.rollback();
                return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::Conflict,
                    QStringLiteral("逻辑点仍被画面引用，请先调整画面绑定再移除或改变节点来源"), QStringLiteral("DRAFT_POINT_REFERENCED")));
            }
        }
    }
    scenes.finish();
    QSqlQuery alarmRules(m_impl->database);
    alarmRules.prepare(QStringLiteral(
        "SELECT rule_id,node_id,rule_version,binding_id,channel_id,enabled,conditions_json "
        "FROM project_alarm_rules WHERE revision_id=? AND point_id=? LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));
    alarmRules.addBindValue(point.revisionId);
    alarmRules.addBindValue(point.pointId);
    if (!alarmRules.exec()) {
        const auto failure = sqlError(QStringLiteral("无法核对逻辑点告警引用"), alarmRules.lastError(), QStringLiteral("MYSQL_POINT_ALARM_REFERENCES_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(failure);
    }
    qsizetype alarmCount = 0;
    while (alarmRules.next()) {
        const auto bytes = alarmRules.value(6).toByteArray();
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(bytes, &parse);
        auto object = document.object();
        bool duplicateMetadata = false;
        for (const auto &key : {"projectId", "configRevision", "pointId", "ruleId", "nodeId", "ruleVersion", "bindingId", "channelId"})
            duplicateMetadata = duplicateMetadata || object.contains(key);
        object["projectId"] = point.projectId; object["configRevision"] = point.revisionId;
        object["pointId"] = point.pointId; object["ruleId"] = alarmRules.value(0).toString();
        object["nodeId"] = alarmRules.value(1).toString(); object["ruleVersion"] = alarmRules.value(2).toString();
        object["bindingId"] = alarmRules.value(3).toString(); object["channelId"] = alarmRules.value(4).toString();
        alarm::AlarmRule rule;
        if (++alarmCount > alarm::MaximumRevisionAlarmRules || bytes.size() > alarm::MaximumAlarmRuleBytes
            || parse.error != QJsonParseError::NoError || !document.isObject() || duplicateMetadata
            || !alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact), &rule)) {
            m_impl->database.rollback();
            return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("草稿告警引用记录无效"), QStringLiteral("DRAFT_ALARM_REFERENCE_INVALID")));
        }
        const bool enabled = alarmRules.value(5).toInt() == 1;
        bool validBinding = false;
        for (const auto &binding : point.iec104Inputs) {
            if (binding.bindingId != rule.bindingId || binding.channelId != rule.channelId || (enabled && !binding.enabled)) continue;
            if ((alarm::alarmRuleSourceKind(rule) == alarm::AlarmConditionKind::IntegerHigh || alarm::alarmRuleSourceKind(rule) == alarm::AlarmConditionKind::IntegerLow)
                && binding.typeId != 11 && binding.typeId != 12 && binding.typeId != 35) continue;
            if (rule.kind == alarm::AlarmConditionKind::Compound
                && (alarm::alarmRuleSourceKind(rule) == alarm::AlarmConditionKind::AnalogHigh || alarm::alarmRuleSourceKind(rule) == alarm::AlarmConditionKind::AnalogLow)
                && (binding.typeId == 11 || binding.typeId == 12 || binding.typeId == 35)) continue;
            QSqlQuery channel(m_impl->database);
            channel.prepare(QStringLiteral("SELECT node_id,enabled FROM project_channels WHERE revision_id=? AND channel_id=? LIMIT 1"));
            channel.addBindValue(point.revisionId); channel.addBindValue(rule.channelId);
            if (!channel.exec()) {
                const auto failure = sqlError(QStringLiteral("无法核对告警输入通道"), channel.lastError(), QStringLiteral("MYSQL_POINT_ALARM_CHANNEL_CHECK_FAILED"));
                m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(failure);
            }
            validBinding = channel.next()
                && (channel.value(0).toString() == rule.nodeId || (!enabled && rule.nodeId == u"unassigned"))
                && (!enabled || channel.value(1).toInt() == 1);
        }
        if (point.iec104Inputs.isEmpty()) {
            QSqlQuery channel(m_impl->database);
            channel.prepare(QStringLiteral("SELECT node_id,enabled,protocol_id FROM project_channels WHERE revision_id=? AND channel_id=?"));
            channel.addBindValue(point.revisionId); channel.addBindValue(rule.channelId);
            validBinding = channel.exec() && channel.next() && channel.value(2).toString() == u"iec61850"
                && channel.value(0).toString() == rule.nodeId && (!enabled || channel.value(1).toInt() == 1)
                && alarm_mms_private::currentSource(m_impl->database,rule,expectedRevisionRowVersion);
            // Quality rules also retain the original MMS model's logical type.
            if (validBinding && rule.kind == alarm::AlarmConditionKind::QualityAbnormal) {
                auto typed = rule;
                typed.kind = point.type == project::LogicalPointType::SinglePoint ? alarm::AlarmConditionKind::BooleanEquals : alarm::AlarmConditionKind::AnalogHigh;
                validBinding = (point.type == project::LogicalPointType::SinglePoint || point.type == project::LogicalPointType::Analog)
                    && alarm_mms_private::currentSource(m_impl->database,typed,expectedRevisionRowVersion);
                if (!validBinding && point.type == project::LogicalPointType::Analog) {
                    typed.kind = alarm::AlarmConditionKind::IntegerHigh;
                    validBinding = alarm_mms_private::currentSource(m_impl->database,typed,expectedRevisionRowVersion);
                }
            }
        }
        using Kind = alarm::AlarmConditionKind;
        const bool validType = alarm::alarmRuleSourceKind(rule) == Kind::CrossPoint || alarm::alarmRuleSourceKind(rule) == Kind::ChannelConnectionLost || alarm::alarmRuleSourceKind(rule) == Kind::NodeConnectionLost || alarm::alarmRuleSourceKind(rule) == Kind::QualityAbnormal
            || ((alarm::alarmRuleSourceKind(rule) == Kind::BooleanEquals || alarm::alarmRuleSourceKind(rule) == Kind::HeartbeatTimeout) && point.type == project::LogicalPointType::SinglePoint)
            || (alarm::alarmRuleSourceKind(rule) == Kind::DoublePointEquals && point.type == project::LogicalPointType::DoublePoint)
            || ((alarm::alarmRuleSourceKind(rule) == Kind::AnalogHigh || alarm::alarmRuleSourceKind(rule) == Kind::AnalogLow || alarm::alarmRuleSourceKind(rule) == Kind::IntegerHigh || alarm::alarmRuleSourceKind(rule) == Kind::IntegerLow) && point.type == project::LogicalPointType::Analog);
        if (!validBinding || !validType) {
            m_impl->database.rollback();
            return DbResult<project::LogicalPoint>::failure(error(DbErrorCode::Conflict,
                QStringLiteral("逻辑点仍被告警规则引用，请先调整告警规则再修改输入或类型"), QStringLiteral("DRAFT_POINT_ALARM_REFERENCED")));
        }
    }
    alarmRules.finish();
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "UPDATE logical_points SET point_type=?, point_name=?, unit=?, iec104_inputs=?, "
        "history_policy=?, state_semantics=?, "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND point_id=? AND row_version=?"));
    query.addBindValue(project::logicalPointTypeName(point.type));
    query.addBindValue(point.name);
    query.addBindValue(point.unit);
    query.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings(
        point.iec104Inputs)));
    query.addBindValue(point.historyPolicy
        ? QVariant(QString::fromUtf8(project::encodeHistoryRecordPolicy(
            *point.historyPolicy))) : QVariant{});
    query.addBindValue(point.stateSemantics
        ? QVariant(QString::fromUtf8(project::encodeSinglePointStateSemantics(*point.stateSemantics))) : QVariant{});
    query.addBindValue(point.revisionId);
    query.addBindValue(point.pointId);
    query.addBindValue(QVariant::fromValue(expectedPointRowVersion));
    if (!query.exec()) {
        const DbError failure = sqlError(QStringLiteral("无法修改逻辑点"), query.lastError(),
                                         QStringLiteral("MYSQL_POINT_UPDATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::LogicalPoint>::failure(failure);
    }
    if (query.numRowsAffected() != 1) {
        query.finish();
        m_impl->database.rollback();
        const auto existing = find(point.revisionId, point.pointId);
        if (!existing) return DbResult<project::LogicalPoint>::failure(existing.error());
        return DbResult<project::LogicalPoint>::failure(error(
            existing.value() ? DbErrorCode::Conflict : DbErrorCode::NotFound,
            existing.value() ? QStringLiteral("逻辑点版本已变化") : QStringLiteral("逻辑点不存在"),
            existing.value() ? QStringLiteral("POINT_ROW_VERSION_CONFLICT")
                             : QStringLiteral("POINT_NOT_FOUND")));
    }
    query.finish();
    const auto bumped = bumpRevision(point.revisionId, expectedRevisionRowVersion);
    if (!bumped) { m_impl->database.rollback(); return DbResult<project::LogicalPoint>::failure(bumped.error()); }
    return finishWrite(point.revisionId, point.pointId);
}

DbResult<quint64> MySqlLogicalPointRepository::deleteInDraft(
    QStringView projectId, QStringView revisionId, QStringView pointId,
    quint64 expectedRevisionRowVersion, quint64 expectedPointRowVersion, const std::function<bool()> &authorize)
{
    using Result = DbResult<quint64>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-logical-point-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!equipment::isEquipmentIdentifier(projectId) || !equipment::isEquipmentIdentifier(revisionId)
        || !equipment::isEquipmentIdentifier(pointId) || !expectedRevisionRowVersion
        || !expectedPointRowVersion || expectedRevisionRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("点位删除参数无效"), QStringLiteral("POINT_DELETE_INVALID")));
    if (!m_impl->database.transaction()) return Result::failure(sqlError(
        QStringLiteral("无法开始点位删除事务"), m_impl->database.lastError(), QStringLiteral("MYSQL_POINT_DELETE_BEGIN_FAILED")));
    const auto fail = [this](DbError e) { m_impl->database.rollback(); return Result::failure(std::move(e)); };
    const auto denied = [&fail]() { return fail(error(DbErrorCode::PermissionDenied,QStringLiteral("点位编辑权限已失效"),QStringLiteral("POINT_DELETE_ACCESS_DENIED"))); };
    if(authorize&&!authorize())return denied();
    const auto referenced = [&fail](QString kind) { return fail(error(DbErrorCode::Conflict,
        QStringLiteral("点位仍被%1引用，请先处理引用").arg(kind), QStringLiteral("POINT_REFERENCED"))); };
    project::LogicalPoint identity; identity.projectId=projectId.toString(); identity.revisionId=revisionId.toString();
    const auto locked=lockDraft(identity,expectedRevisionRowVersion);
    if (!locked) return fail(locked.error());
    auto existing=find(revisionId,pointId);
    if (!existing) return fail(existing.error());
    if (!existing.value()) return fail(error(DbErrorCode::NotFound,QStringLiteral("草稿点位不存在"),QStringLiteral("POINT_NOT_FOUND")));
    const auto point=*existing.value();
    if (point.rowVersion!=expectedPointRowVersion) return fail(error(DbErrorCode::Conflict,
        QStringLiteral("点位版本已变化"),QStringLiteral("POINT_ROW_VERSION_CONFLICT")));

    // All configuration writers take the same draft lock. Decode complete bounded
    // records and fail closed if any reference cannot be checked.
    using Payload = DbResult<std::optional<QByteArray>>;
    const auto payload=[&](const QString &sql, qsizetype maxBytes)->Payload {
        QSqlQuery q(m_impl->database); q.prepare(sql); q.addBindValue(revisionId.toString());
        if(!q.exec()) return Payload::failure(sqlError(QStringLiteral("无法核对点位引用"),q.lastError(),QStringLiteral("POINT_REFERENCE_READ_FAILED")));
        if(!q.next()) return Payload::success(std::nullopt);
        const auto bytes=q.value(0).toByteArray();
        if(bytes.isEmpty()||bytes.size()>maxBytes) return Payload::failure(error(DbErrorCode::InvalidData,QStringLiteral("引用配置无效"),QStringLiteral("POINT_REFERENCE_INVALID")));
        return Payload::success(bytes);
    };
    auto forward=payload(QStringLiteral("SELECT configuration_json FROM project_forwarding_configs WHERE revision_id=?"),project::MaximumForwardingConfigurationBytes);
    if(!forward)return fail(forward.error());
    if(forward.value()){
        project::ForwardingConfiguration config;
        if(!project::decodeForwardingConfiguration(*forward.value(),&config)||config.projectId!=projectId)
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("转发配置无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        for(const auto &mapping:config.mappings) if(mapping.sourcePointId==pointId) return referenced(QStringLiteral("转发配置"));
        for(const auto &target:config.controlPoints)if(target.pointId==pointId||(target.feedback&&target.feedback->pointId==pointId))
            return referenced(QStringLiteral("采集转发控制点"));
        QVector<project::ForwardingMapping> expanded;
        if(!project::expandForwardingRangesForPoint(config,point,&expanded))
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("转发范围无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        if(!expanded.isEmpty())return referenced(QStringLiteral("转发范围"));
    }
    auto directory=payload(QStringLiteral("SELECT directory_json FROM project_equipment_directories WHERE revision_id=?"),16*1024*1024);
    if(!directory)return fail(directory.error());
    if(directory.value()){
        equipment::EquipmentDirectory config;
        if(!equipment::decodeEquipmentDirectory(*directory.value(),&config)||config.projectId!=projectId)
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("设备目录无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        for(const auto &ref:equipment::equipmentPointReferences(config)) if(ref.pointId==pointId) return referenced(QStringLiteral("设备"));
    }
    auto calculations=payload(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=?"),project::MaximumCalculationConfigurationBytes);
    if(!calculations)return fail(calculations.error());
    if(calculations.value()){
        project::CalculationConfiguration config;
        if(!project::decodeCalculationConfiguration(*calculations.value(),&config)||config.projectId!=projectId||config.revisionId!=revisionId)
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("计算配置无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        for(const auto &definition:config.definitions){if(definition.pointId==pointId)return referenced(QStringLiteral("计算配置"));
            for(const auto &input:definition.inputs)if(input.pointId==pointId)return referenced(QStringLiteral("计算配置"));}
    }
    auto controls=payload(QStringLiteral("SELECT targets_json FROM project_control_targets WHERE revision_id=?"),control::MaximumControlTargetSetBytes);
    if(!controls)return fail(controls.error());
    if(controls.value()){
        control::ControlTargetSet config;
        if(!decodeStoredControlTargets(m_impl->database,*controls.value(),&config)||config.projectId!=projectId||config.revisionId!=revisionId)
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("控制配置无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        for(const auto &target:config.targets){if(target.pointId==pointId||(target.feedback&&target.feedback->pointId==pointId))return referenced(QStringLiteral("控制配置"));
            for(const auto &input:target.permissives)if(input.pointId==pointId)return referenced(QStringLiteral("控制配置"));}
        for(const auto &scene:config.scenes)if(scene.trigger&&scene.trigger->pointId==pointId)return referenced(QStringLiteral("控制场景"));
    }
    QDeadlineTimer deadline(20000);
    QSqlQuery scenes(m_impl->database); scenes.prepare(QStringLiteral("SELECT scene_json FROM project_screen_scenes WHERE revision_id=? LIMIT 101")); scenes.addBindValue(revisionId.toString());
    if(!scenes.exec())return fail(sqlError(QStringLiteral("无法核对画面引用"),scenes.lastError(),QStringLiteral("POINT_SCREEN_READ_FAILED")));
    int count=0;
    while(scenes.next()){
        QJsonObject scene;const auto bytes=scenes.value(0).toByteArray();
        if(deadline.hasExpired()||++count>screens::MaximumRevisionScreens||!screens::decodeScreenScene(bytes,&scene))
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("画面引用无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        for(const auto &ref:screens::screenPointReferences(scene))if(ref.pointId==pointId)return referenced(QStringLiteral("画面"));
    }
    if(scenes.lastError().isValid())return fail(sqlError(QStringLiteral("无法核对画面引用"),scenes.lastError(),QStringLiteral("POINT_SCREEN_READ_FAILED")));
    scenes.finish();
    QSqlQuery alarms(m_impl->database);alarms.prepare(QStringLiteral("SELECT rule_id,node_id,rule_version,point_id,binding_id,channel_id,conditions_json FROM project_alarm_rules WHERE revision_id=? LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));alarms.addBindValue(revisionId.toString());
    if(!alarms.exec())return fail(sqlError(QStringLiteral("无法核对告警引用"),alarms.lastError(),QStringLiteral("POINT_ALARM_READ_FAILED")));
    count=0;
    while(alarms.next()){
        const auto bytes=alarms.value(6).toByteArray();QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes,&parse);auto object=doc.object();bool duplicates=false;
        for(const auto &key:{"projectId","configRevision","pointId","ruleId","nodeId","ruleVersion","bindingId","channelId"})duplicates|=object.contains(key);
        object["projectId"]=projectId.toString();object["configRevision"]=revisionId.toString();object["ruleId"]=alarms.value(0).toString();object["nodeId"]=alarms.value(1).toString();object["ruleVersion"]=alarms.value(2).toString();object["pointId"]=alarms.value(3).toString();object["bindingId"]=alarms.value(4).toString();object["channelId"]=alarms.value(5).toString();
        alarm::AlarmRule rule;
        if(deadline.hasExpired()||++count>alarm::MaximumRevisionAlarmRules||bytes.size()>alarm::MaximumAlarmRuleBytes||parse.error!=QJsonParseError::NoError||!doc.isObject()||duplicates||!alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact),&rule))
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("告警引用无法核验"),QStringLiteral("POINT_REFERENCE_INVALID")));
        if(rule.pointId==pointId)return referenced(QStringLiteral("告警"));
        for(const auto &ref:alarm::alarmRuleReferences(rule))if(ref.pointId==pointId)return referenced(QStringLiteral("告警"));
        if(rule.calculation&&rule.calculation->dependencies.contains(pointId.toString()))return referenced(QStringLiteral("告警"));
    }
    if(alarms.lastError().isValid())return fail(sqlError(QStringLiteral("无法核对告警引用"),alarms.lastError(),QStringLiteral("POINT_ALARM_READ_FAILED")));
    alarms.finish();
    if(authorize&&!authorize())return denied();
    QSqlQuery removeAssignment(m_impl->database);removeAssignment.prepare(QStringLiteral("DELETE FROM project_point_assignments WHERE revision_id=? AND point_id=?"));removeAssignment.addBindValue(revisionId.toString());removeAssignment.addBindValue(pointId.toString());
    if(!removeAssignment.exec())return fail(sqlError(QStringLiteral("无法更新点位归属"),removeAssignment.lastError(),QStringLiteral("POINT_ASSIGNMENT_DELETE_FAILED")));
    const bool assigned=removeAssignment.numRowsAffected()>0;removeAssignment.finish();
    if(assigned){QSqlQuery bump(m_impl->database);bump.prepare(QStringLiteral("INSERT INTO project_point_assignment_sets(revision_id,row_version) VALUES(?,1) ON DUPLICATE KEY UPDATE row_version=row_version+1"));bump.addBindValue(revisionId.toString());if(!bump.exec())return fail(sqlError(QStringLiteral("无法更新点位归属版本"),bump.lastError(),QStringLiteral("POINT_ASSIGNMENT_BUMP_FAILED")));}
    QSqlQuery remove(m_impl->database);remove.prepare(QStringLiteral("DELETE FROM logical_points WHERE revision_id=? AND point_id=? AND row_version=?"));remove.addBindValue(revisionId.toString());remove.addBindValue(pointId.toString());remove.addBindValue(QVariant::fromValue(expectedPointRowVersion));
    if(!remove.exec())return fail(sqlError(QStringLiteral("无法删除草稿点位"),remove.lastError(),QStringLiteral("POINT_DELETE_FAILED")));
    if(remove.numRowsAffected()!=1)return fail(error(DbErrorCode::Conflict,QStringLiteral("点位版本已变化"),QStringLiteral("POINT_ROW_VERSION_CONFLICT")));
    remove.finish();
    // Retain source baselines. A later import sees MANUAL_REMOVAL instead of
    // silently recreating the deleted point, including the large-table format.
    const auto bumped=bumpRevision(revisionId,expectedRevisionRowVersion);if(!bumped)return fail(bumped.error());
    if(authorize&&!authorize())return denied();
    if(!m_impl->database.commit()){
        const bool unknown=m_impl->database.lastError().type()==QSqlError::ConnectionError;
        if(!unknown)m_impl->database.rollback();
        return Result::failure(error(unknown?DbErrorCode::CommitResultUnknown:DbErrorCode::Internal,
            unknown?QStringLiteral("删除结果未知，请重新读取点位核验"):QStringLiteral("无法提交点位删除"),QStringLiteral("POINT_DELETE_COMMIT_FAILED")));
    }
    return Result::success(expectedRevisionRowVersion+1);
}

}  // namespace powercommscada::persistence::mysql
