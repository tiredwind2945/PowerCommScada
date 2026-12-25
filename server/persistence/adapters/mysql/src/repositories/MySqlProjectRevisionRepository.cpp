#include "../infrastructure/AlarmMmsSourcePrivate.h"
#include "../infrastructure/ControlConfigurationStorage.h"
#include "../infrastructure/ForwardingControlReferences.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "../infrastructure/EquipmentPersistencePrivate.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "../infrastructure/ForwardingArtifactPrivate.h"
#include "../infrastructure/ControlPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EngineeringSourceOrder.h"

#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include <QSqlDatabase>
#include <QCryptographicHash>
#include <QSqlError>
#include <QSqlQuery>
#include <QRegularExpression>
#include <QTimeZone>
#include <QUuid>

#include <limits>

namespace powercommscada::persistence::mysql {
namespace {

DbError sqlError(QString message, const QSqlError &error, QString fallback)
{
    bool numeric = false;
    const int code = error.nativeErrorCode().toInt(&numeric);
    DbErrorCode category = DbErrorCode::Internal;
    bool retryable = false;
    if (numeric && code == 1062)
        category = DbErrorCode::Conflict;
    else if (numeric && (code == 1044 || code == 1045 || code == 1142))
        category = DbErrorCode::PermissionDenied;
    else if (numeric && (code == 1205 || code == 1213)) {
        category = DbErrorCode::Timeout;
        retryable = true;
    } else if (error.type() == QSqlError::ConnectionError) {
        category = DbErrorCode::Unavailable;
        retryable = true;
    }
    return {category, std::move(message),
            error.nativeErrorCode().isEmpty()
                ? std::move(fallback)
                : QStringLiteral("QMYSQL:%1").arg(error.nativeErrorCode()),
            retryable};
}

DbError simpleError(DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

DbResult<project::ProjectRevision> decode(const QSqlQuery &query)
{
    project::ProjectRevision revision;
    revision.revisionId = query.value(0).toString();
    revision.projectId = query.value(1).toString();
    revision.basedOnRevisionId = query.value(2).toString();
    revision.revisionNumber = query.value(3).toULongLong();
    if (!project::parseProjectRevisionStatus(query.value(4).toString(),
                                             &revision.status)) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::InvalidData, QStringLiteral("工程修订状态未知"),
            QStringLiteral("MYSQL_REVISION_STATUS_UNKNOWN")));
    }
    revision.changeNote = query.value(5).toString();
    revision.rowVersion = query.value(6).toULongLong();
    revision.createdAtUtc = utcDateTime(query.value(7));
    revision.updatedAtUtc = utcDateTime(query.value(8));
    const bool hasModel = !query.value(9).isNull();
    const bool hasDigest = !query.value(10).isNull();
    const bool hasSourceVersion = !query.value(11).isNull();
    if (hasModel != hasDigest || hasModel != hasSourceVersion) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::InvalidData, QStringLiteral("运行工件字段不完整"),
            QStringLiteral("FORWARD_RUNTIME_ARTIFACT_INCOMPLETE")));
    }
    if (hasModel) {
        revision.forwardRuntimeModelJson = query.value(9).toByteArray();
        revision.forwardRuntimeModelSha256 = query.value(10).toByteArray();
        revision.forwardRuntimeSourceRowVersion = query.value(11).toULongLong();
    }
    QString validation;
    if (!revision.createdAtUtc.isValid() || !revision.updatedAtUtc.isValid()
        || !project::validateProjectRevision(revision, &validation)) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::InvalidData,
            QStringLiteral("数据库工程修订记录无效：%1").arg(validation),
            QStringLiteral("MYSQL_REVISION_RECORD_INVALID")));
    }
    return DbResult<project::ProjectRevision>::success(std::move(revision));
}

// Project runtime models can exceed 200 MiB. Graph reads use only the metadata.
const QString kVersionMetadata = QStringLiteral(
    "SELECT revision_id, project_id, based_on_revision_id, revision_number, "
    "revision_status, change_note, row_version, created_at, updated_at, "
    "NULL, NULL, NULL FROM project_revisions ");

const QString kSelectRevision = QStringLiteral(
    "SELECT revision_id, project_id, based_on_revision_id, revision_number, "
    "revision_status, change_note, row_version, created_at, updated_at, "
    "forward_runtime_model, forward_runtime_sha256, "
    "forward_runtime_source_row_version "
    "FROM project_revisions ");

// The project row is already locked. Restoring historical slot references
// must neither restore historical IAM grants nor orphan current ownership.
DbResult<void> validateGraphRestoreScope(QSqlDatabase &db, const project::ProjectRevision &draft)
{
    using Result = DbResult<void>;
    QSqlQuery q(db);
    const auto readError = [&] {
        return Result::failure(sqlError(QStringLiteral("无法核对历史图模与现行授权范围"),
            q.lastError(), QStringLiteral("GRAPH_RESTORE_SCOPE_READ_FAILED")));
    };
    equipment::EquipmentDirectory active, restored;
    active.projectId = restored.projectId = draft.projectId;
    q.prepare(QStringLiteral("SELECT revision_id,directory_json FROM project_equipment_directories "
                             "WHERE revision_id IN (?,?) FOR UPDATE"));
    q.addBindValue(draft.basedOnRevisionId);
    q.addBindValue(draft.revisionId);
    if (!q.exec()) return readError();
    while (q.next()) {
        auto &directory = q.value(0).toString() == draft.revisionId ? restored : active;
        if (!equipment::decodeEquipmentDirectory(q.value(1).toByteArray(), &directory)
            || directory.projectId != draft.projectId)
            return Result::failure(simpleError(DbErrorCode::InvalidData,
                QStringLiteral("工程设备目录损坏"), QStringLiteral("GRAPH_RESTORE_DIRECTORY_INVALID")));
    }
    if (q.lastError().isValid()) return readError();
    q.finish();
    if (active.projectTemplates != restored.projectTemplates
        || !equipment::validateProjectTemplateTransition(active, restored))
        return Result::failure(simpleError(DbErrorCode::Conflict,
            QStringLiteral("历史图模与当前设备模板库不兼容"), QStringLiteral("GRAPH_RESTORE_TEMPLATE_CONFLICT")));

    const auto targets = [](const equipment::EquipmentDirectory &d) {
        QSet<QString> ids;
        for (const auto &s : d.stations) ids.insert(QStringLiteral("station/") + s.stationId);
        for (const auto &a : d.areas) ids.insert(QStringLiteral("area/") + a.areaId);
        for (const auto &e : d.equipment) ids.insert(QStringLiteral("equipment/") + e.equipmentId);
        return ids;
    };
    const auto prior = targets(active), next = targets(restored);
    // Bound the result by distinct targets rather than the number of points.
    q.prepare(QStringLiteral("SELECT DISTINCT owner_type,owner_id FROM project_point_assignments "
                             "WHERE revision_id=? LIMIT ?"));
    q.addBindValue(draft.revisionId);
    // One unassigned row is legal. The lookahead forces a dangling owner to
    // appear even if all valid targets have been encountered already.
    q.addBindValue(int(equipment::MaximumEquipmentDirectoryNodes) + 2);
    if (!q.exec()) return readError();
    while (q.next()) {
        const auto type = q.value(0).toString(), id = q.value(1).toString();
        if (type == u"unassigned" && id.isEmpty()) continue;
        if (!next.contains(type + u'/' + id))
            return Result::failure(simpleError(DbErrorCode::Conflict,
                QStringLiteral("历史图模缺少现行点位的主归属对象"), QStringLiteral("EQUIPMENT_PRIMARY_OWNER_REFERENCED")));
    }
    if (q.lastError().isValid()) return readError();
    q.finish();
    const auto removed = (prior - next).values();
    for (qsizetype offset = 0; offset < removed.size(); offset += 256) {
        const auto group = removed.mid(offset, 256);
        q.prepare(QStringLiteral("SELECT 1 FROM iam_subject_role_scope_bindings WHERE project_id=? "
                                 "AND CONCAT(scope_type,'/',scope_id) IN (")
            + QStringList(group.size(), QStringLiteral("?")).join(u',') + QStringLiteral(") LIMIT 1 FOR UPDATE"));
        q.addBindValue(draft.projectId);
        for (const auto &id : group) q.addBindValue(id);
        if (!q.exec()) return readError();
        if (q.next()) return Result::failure(simpleError(DbErrorCode::Conflict,
            QStringLiteral("历史图模缺少现行授权范围引用的对象"), QStringLiteral("EQUIPMENT_SCOPE_REFERENCED")));
        if (q.lastError().isValid()) return readError();
        q.finish();
    }
    return Result::success();
}

constexpr qsizetype maximumModelChannels = 256;
constexpr qsizetype maximumModelPoints = project::MaximumEngineeringRows;
// Paged forwarding source queries can inspect the full forward draft.
constexpr qsizetype maximumSourcePagePoints = 200000;

}  // namespace

class MySqlProjectRevisionRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        removeMySqlDatabase(connectionName);
    }
    DbResult<void> verifyThread() const
    {
        return owner.verifyAccess(QStringLiteral("mysql-project-revision-repository"));
    }

    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlProjectRevisionRepository::MySqlProjectRevisionRepository(
    std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlProjectRevisionRepository::~MySqlProjectRevisionRepository() = default;

DbResult<std::unique_ptr<MySqlProjectRevisionRepository>>
MySqlProjectRevisionRepository::connect(const MySqlProbeConfig &config,
                                        QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<std::unique_ptr<MySqlProjectRevisionRepository>>::failure(
            simpleError(DbErrorCode::Unavailable,
                        QStringLiteral("Qt QMYSQL 驱动不可用"),
                        QStringLiteral("QMYSQL_DRIVER_MISSING")));
    }
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty()) {
        return DbResult<std::unique_ptr<MySqlProjectRevisionRepository>>::failure(
            simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("MySQL 修订仓储连接参数不完整"),
                        QStringLiteral("MYSQL_REVISION_CONFIG_INCOMPLETE")));
    }
    const QString name = QStringLiteral("powercommscada-revision-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString())) {
        return DbResult<std::unique_ptr<MySqlProjectRevisionRepository>>::failure(
            sqlError(QStringLiteral("无法连接 MySQL 修订仓储"),
                     impl->database.lastError(),
                     QStringLiteral("MYSQL_REVISION_CONNECT_FAILED")));
    }
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'"))) {
        return DbResult<std::unique_ptr<MySqlProjectRevisionRepository>>::failure(
            sqlError(QStringLiteral("无法将 MySQL 修订仓储设置为 UTC"),
                     timezone.lastError(),
                     QStringLiteral("MYSQL_REVISION_TIMEZONE_FAILED")));
    }
    return DbResult<std::unique_ptr<MySqlProjectRevisionRepository>>::success(
        std::unique_ptr<MySqlProjectRevisionRepository>(
            new MySqlProjectRevisionRepository(std::move(impl))));
}

DbResult<project::ProjectRevision> MySqlProjectRevisionRepository::createDraft(
    const project::ProjectRevision &candidate,
    quint64 expectedProjectRowVersion,
    quint64 expectedBaseRowVersion)
{
    return createDraftInternal(candidate, expectedProjectRowVersion, expectedBaseRowVersion, nullptr, {});
}

DbResult<project::ProjectRevision> MySqlProjectRevisionRepository::restoreGraphVersion(
    const project::GraphRestoreRequest &request, std::function<bool()> authorize)
{
    using Result = DbResult<project::ProjectRevision>;
    if (const auto thread = m_impl->verifyThread(); !thread) return Result::failure(thread.error());
    if (!screens::isScreenIdentifier(request.sourceRevisionId)
        || !screens::isScreenIdentifier(request.expectedActiveRevisionId)
        || request.revisionId == request.sourceRevisionId || !request.expectedSourceRowVersion)
        return Result::failure(simpleError(DbErrorCode::InvalidData,
            QStringLiteral("图模回滚修订或版本无效"), QStringLiteral("GRAPH_RESTORE_INVALID")));
    if (!authorize || !authorize())
        return Result::failure(simpleError(DbErrorCode::PermissionDenied,
            QStringLiteral("当前授权不允许恢复图模"), QStringLiteral("GRAPH_RESTORE_DENIED")));
    project::ProjectRevision draft;
    draft.projectId = request.projectId;
    draft.revisionId = request.revisionId;
    draft.basedOnRevisionId = request.expectedActiveRevisionId;
    draft.changeNote = request.changeNote;
    return createDraftInternal(draft, request.expectedProjectRowVersion, 0, &request, authorize);
}

DbResult<project::ProjectRevision> MySqlProjectRevisionRepository::createDraftInternal(
    const project::ProjectRevision &candidate, quint64 expectedProjectRowVersion,
    quint64 expectedBaseRowVersion, const project::GraphRestoreRequest *restore,
    const std::function<bool()> &authorize)
{
    using Result = DbResult<project::ProjectRevision>;
    QDeadlineTimer deadline(30000);
    const auto thread = m_impl->verifyThread();
    if (!thread)
        return DbResult<project::ProjectRevision>::failure(thread.error());
    project::ProjectRevision draft = candidate;
    draft.status = project::ProjectRevisionStatus::Draft;
    draft.revisionNumber = 1;
    draft.rowVersion = 1;
    draft.forwardRuntimeModelJson.clear();
    draft.forwardRuntimeModelSha256.clear();
    draft.forwardRuntimeSourceRowVersion = 0;
    draft.changeNote = draft.changeNote.trimmed();
    draft.createdAtUtc = {};
    draft.updatedAtUtc = {};
    QString validation;
    if (expectedProjectRowVersion == 0
        || (!restore && draft.basedOnRevisionId.isEmpty() != (expectedBaseRowVersion == 0))
        || candidate.status != project::ProjectRevisionStatus::Draft
        || !project::validateProjectRevision(draft, &validation)) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::InvalidData,
            QStringLiteral("草稿参数无效：%1").arg(validation),
            QStringLiteral("PROJECT_REVISION_DRAFT_INVALID")));
    }
    if (!m_impl->database.transaction()) {
        return DbResult<project::ProjectRevision>::failure(sqlError(
            QStringLiteral("无法开始草稿事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_REVISION_BEGIN_FAILED")));
    }
    const auto fail = [this](DbError error) {
        if (!m_impl->database.rollback()) m_impl->database.close();
        return Result::failure(std::move(error));
    };
    QSqlQuery project(m_impl->database);
    project.prepare(QStringLiteral(
        "SELECT row_version, active_revision_id, project_status FROM projects WHERE project_id=? FOR UPDATE"));
    project.addBindValue(draft.projectId);
    if (!project.exec()) {
        const DbError error = sqlError(QStringLiteral("无法锁定工程"),
                                       project.lastError(),
                                       QStringLiteral("MYSQL_REVISION_PROJECT_LOCK_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(error);
    }
    if (!project.next()) {
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::NotFound, QStringLiteral("工程不存在"),
            QStringLiteral("PROJECT_NOT_FOUND")));
    }
    const quint64 actualProjectVersion = project.value(0).toULongLong();
    if (restore && (project.value(1).toString() != draft.basedOnRevisionId
        || project.value(2).toString() != u"active"))
        return fail(simpleError(DbErrorCode::Conflict, QStringLiteral("工程生效版本已变化"),
                                QStringLiteral("GRAPH_RESTORE_BASE_CONFLICT")));
    project.finish();
    if (actualProjectVersion != expectedProjectRowVersion) {
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::Conflict, QStringLiteral("工程版本已变化"),
            QStringLiteral("PROJECT_ROW_VERSION_CONFLICT")));
    }
    if (!draft.basedOnRevisionId.isEmpty()) {
        QSqlQuery base(m_impl->database);
        base.prepare(QStringLiteral(
            "SELECT project_id, row_version, revision_status FROM project_revisions "
            "WHERE revision_id=? FOR UPDATE"));
        base.addBindValue(draft.basedOnRevisionId);
        if (!base.exec()) {
            const DbError error = sqlError(QStringLiteral("无法读取基线修订"),
                                           base.lastError(),
                                           QStringLiteral("MYSQL_REVISION_BASE_READ_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(error);
        }
        const bool foundBase = base.next();
        const bool validBase = foundBase
            && base.value(0).toString() == draft.projectId
            && (!restore || base.value(2).toString() == u"published");
        const quint64 actualBaseVersion = foundBase
            ? base.value(1).toULongLong() : 0;
        base.finish();
        if (!validBase) {
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(simpleError(
                DbErrorCode::InvalidData, QStringLiteral("基线修订不属于该工程"),
                QStringLiteral("PROJECT_REVISION_BASE_INVALID")));
        }
        if (!actualBaseVersion || (!restore && actualBaseVersion != expectedBaseRowVersion)) {
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(simpleError(
                DbErrorCode::Conflict, QStringLiteral("基线修订版本已变化"),
                QStringLiteral("PROJECT_REVISION_BASE_VERSION_CONFLICT")));
        }
    }
    // Only the two revision-owned graph tables use the historical source.
    // The lineage, channel configuration and trusted point ownership stay current.
    const auto &graphSource = restore ? restore->sourceRevisionId : draft.basedOnRevisionId;
    if (restore) {
        QSqlQuery source(m_impl->database);
        source.prepare(QStringLiteral(
            "SELECT row_version FROM project_revisions WHERE project_id=? AND revision_id=? "
            "AND revision_status='published' FOR UPDATE"));
        source.addBindValue(draft.projectId);
        source.addBindValue(graphSource);
        if (!source.exec()) return fail(sqlError(QStringLiteral("无法读取图模历史修订"),
            source.lastError(), QStringLiteral("GRAPH_RESTORE_SOURCE_READ_FAILED")));
        if (!source.next() || source.value(0).toULongLong() != restore->expectedSourceRowVersion)
            return fail(simpleError(DbErrorCode::Conflict, QStringLiteral("历史版本不属于当前工程或版本已变化"),
                                    QStringLiteral("GRAPH_RESTORE_SOURCE_CONFLICT")));
    }
    QSqlQuery latest(m_impl->database);
    latest.prepare(QStringLiteral(
        "SELECT COALESCE(MAX(revision_number), 0) FROM project_revisions "
        "WHERE project_id=?"));
    latest.addBindValue(draft.projectId);
    if (!latest.exec() || !latest.next()) {
        const DbError error = sqlError(QStringLiteral("无法分配修订版本号"),
                                       latest.lastError(),
                                       QStringLiteral("MYSQL_REVISION_NUMBER_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(error);
    }
    const quint64 previous = latest.value(0).toULongLong();
    latest.finish();
    if (previous == std::numeric_limits<quint64>::max()) {
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::CapacityExceeded, QStringLiteral("修订版本号已耗尽"),
            QStringLiteral("PROJECT_REVISION_NUMBER_EXHAUSTED")));
    }
    draft.revisionNumber = previous + 1;
    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral(
        "INSERT INTO project_revisions (revision_id, project_id, "
        "based_on_revision_id, revision_number, revision_status, change_note, "
        "row_version, created_at, updated_at) VALUES (?, ?, NULLIF(?, ''), "
        "?, 'draft', COALESCE(?, ''), 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
    insert.addBindValue(draft.revisionId);
    insert.addBindValue(draft.projectId);
    insert.addBindValue(draft.basedOnRevisionId);
    insert.addBindValue(QVariant::fromValue(draft.revisionNumber));
    insert.addBindValue(draft.changeNote);
    if (!insert.exec()) {
        const DbError error = sqlError(QStringLiteral("无法创建草稿修订"),
                                       insert.lastError(),
                                       QStringLiteral("MYSQL_REVISION_CREATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(error);
    }
    insert.finish();
    if (!draft.basedOnRevisionId.isEmpty()) {
        QSqlQuery copyChannels(m_impl->database);
        copyChannels.prepare(QStringLiteral(
            "INSERT INTO project_channels (revision_id, channel_id, node_id, "
            "channel_role, protocol_id, enabled, row_version, created_at, updated_at, "
            "protocol_config) "
            "SELECT ?, channel_id, node_id, channel_role, protocol_id, enabled, 1, "
            "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), protocol_config "
            "FROM project_channels WHERE revision_id=?"));
        copyChannels.addBindValue(draft.revisionId);
        copyChannels.addBindValue(draft.basedOnRevisionId);
        if (!copyChannels.exec()) {
            const DbError error = sqlError(
                QStringLiteral("无法复制基线通道"), copyChannels.lastError(),
                QStringLiteral("MYSQL_REVISION_CHANNEL_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(error);
        }
        copyChannels.finish();
        QSqlQuery copyPoints(m_impl->database);
        copyPoints.prepare(QStringLiteral(
            "INSERT INTO logical_points (revision_id, point_id, point_type, "
            "point_name, unit, row_version, created_at, updated_at, iec104_inputs, "
            "history_policy, state_semantics, maintenance_order) "
            "SELECT ?, point_id, point_type, point_name, unit, 1, "
            "created_at, UTC_TIMESTAMP(6), iec104_inputs, history_policy, state_semantics, maintenance_order "
            "FROM logical_points WHERE revision_id=?"));
        copyPoints.addBindValue(draft.revisionId);
        copyPoints.addBindValue(draft.basedOnRevisionId);
        if (!copyPoints.exec()) {
            const DbError error = sqlError(
                QStringLiteral("无法复制基线逻辑点"), copyPoints.lastError(),
                QStringLiteral("MYSQL_REVISION_POINT_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(error);
        }
        copyPoints.finish();
        QSqlQuery copyScreens(m_impl->database);
        copyScreens.prepare(QStringLiteral(
            "INSERT INTO project_screen_scenes (revision_id, screen_id, row_version, scene_json) "
            "SELECT ?, screen_id, 1, scene_json FROM project_screen_scenes WHERE revision_id=?"));
        copyScreens.addBindValue(draft.revisionId);
        copyScreens.addBindValue(graphSource);
        if (!copyScreens.exec()) {
            const DbError error = sqlError(QStringLiteral("无法复制基线画面及资源"),
                copyScreens.lastError(), QStringLiteral("MYSQL_REVISION_SCREEN_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(error);
        }
        copyScreens.finish();
        QSqlQuery copyAlarmRules(m_impl->database);
        copyAlarmRules.prepare(QStringLiteral(
            "INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,"
            "point_id,binding_id,channel_id,enabled,row_version,conditions_json) "
            "SELECT ?,rule_id,node_id,rule_version,point_id,binding_id,channel_id,"
            "enabled,1,conditions_json FROM project_alarm_rules WHERE revision_id=?"));
        copyAlarmRules.addBindValue(draft.revisionId);
        copyAlarmRules.addBindValue(draft.basedOnRevisionId);
        if (!copyAlarmRules.exec()) {
            const auto failure = sqlError(QStringLiteral("无法复制基线告警规则"),
                copyAlarmRules.lastError(), QStringLiteral("MYSQL_REVISION_ALARM_RULE_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(failure);
        }
        copyAlarmRules.finish();
        QSqlQuery copyEquipment(m_impl->database);
        copyEquipment.prepare(QStringLiteral(
            "INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) "
            "SELECT ?,1,directory_json FROM project_equipment_directories WHERE revision_id=?"));
        copyEquipment.addBindValue(draft.revisionId);
        copyEquipment.addBindValue(graphSource);
        if (!copyEquipment.exec()) {
            const auto failure=sqlError(QStringLiteral("无法复制基线设备目录"),copyEquipment.lastError(),
                QStringLiteral("MYSQL_REVISION_EQUIPMENT_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(failure);
        }
        copyEquipment.finish();
        const auto inheritedAssignments = MySqlEquipmentScopeRepository::inheritAssignmentsInTransaction(
            m_impl->database, draft.basedOnRevisionId, draft.revisionId);
        if (!inheritedAssignments) {
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(inheritedAssignments.error());
        }
        QSqlQuery copyEngineering(m_impl->database);
        copyEngineering.prepare(QStringLiteral(
            "INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) "
            "SELECT ?,1,setup_json FROM project_engineering_setups WHERE revision_id=?"));
        copyEngineering.addBindValue(draft.revisionId);
        copyEngineering.addBindValue(draft.basedOnRevisionId);
        if (!copyEngineering.exec()) {
            const auto failure=sqlError(QStringLiteral("无法复制工程输入与生成来源"),copyEngineering.lastError(),
                QStringLiteral("MYSQL_REVISION_ENGINEERING_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(failure);
        }
        copyEngineering.finish();
        QString afterBaseline=QStringLiteral("");int baselineCount=0;
        for(;;) {
            QSqlQuery page(m_impl->database);
            page.prepare(QStringLiteral("SELECT point_id FROM project_engineering_point_baselines WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 500"));
            page.addBindValue(draft.basedOnRevisionId);page.addBindValue(afterBaseline);
            if(!page.exec()) {
                const auto failure=sqlError(QStringLiteral("无法读取逐点来源基线"),page.lastError(),QStringLiteral("MYSQL_REVISION_BASELINE_COPY_FAILED"));
                m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(failure);
            }
            QString last=afterBaseline;int count=0;while(page.next()){last=page.value(0).toString();++count;}page.finish();
            if(!count)break;
            baselineCount+=count;
            if(baselineCount>100000) {
                m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure({DbErrorCode::CapacityExceeded,QStringLiteral("来源基线超过10万条"),QStringLiteral("MYSQL_REVISION_BASELINE_COPY_BUDGET"),false});
            }
            QSqlQuery copyBaselines(m_impl->database);
            copyBaselines.prepare(QStringLiteral("INSERT INTO project_engineering_point_baselines(revision_id,point_id,source_sha256,row_version,point_json,origin_json) SELECT ?,point_id,source_sha256,1,point_json,origin_json FROM project_engineering_point_baselines WHERE revision_id=? AND point_id>? AND point_id<=? ORDER BY point_id"));
            copyBaselines.addBindValue(draft.revisionId);copyBaselines.addBindValue(draft.basedOnRevisionId);copyBaselines.addBindValue(afterBaseline);copyBaselines.addBindValue(last);
            if(!copyBaselines.exec()) {
                const auto failure=sqlError(QStringLiteral("无法复制逐点来源基线"),copyBaselines.lastError(),QStringLiteral("MYSQL_REVISION_BASELINE_COPY_FAILED"));
                m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(failure);
            }
            copyBaselines.finish();afterBaseline=last;
        }
        QSqlQuery copyForwarding(m_impl->database);
        copyForwarding.prepare(QStringLiteral(
            "INSERT INTO project_forwarding_configs(revision_id,row_version,configuration_json) "
            "SELECT ?,1,configuration_json FROM project_forwarding_configs WHERE revision_id=?"));
        copyForwarding.addBindValue(draft.revisionId);
        copyForwarding.addBindValue(draft.basedOnRevisionId);
        if (!copyForwarding.exec()) {
            const auto failure=sqlError(QStringLiteral("无法复制基线转发配置"),copyForwarding.lastError(),
                QStringLiteral("MYSQL_REVISION_FORWARDING_COPY_FAILED"));
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(failure);
        }
        copyForwarding.finish();
        QSqlQuery calculation(m_impl->database);
        calculation.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=?"));
        calculation.addBindValue(draft.basedOnRevisionId);
        if (!calculation.exec()) {
            const auto failure=sqlError(QStringLiteral("无法继承中心计算配置"),calculation.lastError(),QStringLiteral("MYSQL_CALCULATION_INHERIT_FAILED"));
            m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(failure);
        }
        if (calculation.next()) {
            project::CalculationConfiguration config;
            if (!project::decodeCalculationConfiguration(calculation.value(0).toByteArray(),&config)
                || config.projectId!=draft.projectId || config.revisionId!=draft.basedOnRevisionId) {
                m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(simpleError(
                    DbErrorCode::InvalidData,QStringLiteral("基线计算配置已损坏"),QStringLiteral("CALCULATION_INHERIT_INVALID")));
            }
            config.revisionId=draft.revisionId;calculation.finish();
            calculation.prepare(QStringLiteral("INSERT INTO project_calculation_configs(revision_id,row_version,configuration_json) VALUES(?,1,?)"));
            calculation.addBindValue(draft.revisionId);calculation.addBindValue(project::encodeCalculationConfiguration(config));
            if (!calculation.exec()) {
                const auto failure=sqlError(QStringLiteral("无法复制中心计算配置"),calculation.lastError(),QStringLiteral("MYSQL_CALCULATION_INHERIT_FAILED"));
                m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(failure);
            }
        }
        calculation.finish();
        QSqlQuery controlTargets(m_impl->database);
        controlTargets.prepare(QStringLiteral("SELECT targets_json FROM project_control_targets WHERE revision_id=?"));
        controlTargets.addBindValue(draft.basedOnRevisionId);
        if (!controlTargets.exec()) {
            const auto failure = sqlError(QStringLiteral("无法读取基线控制目标"),controlTargets.lastError(),
                QStringLiteral("MYSQL_REVISION_CONTROL_READ_FAILED"));
            m_impl->database.rollback(); return DbResult<project::ProjectRevision>::failure(failure);
        }
        if (controlTargets.next()) {
            control::ControlTargetSet set;
            if (!decodeStoredControlTargets(m_impl->database,controlTargets.value(0).toByteArray(),&set)
                || set.projectId != draft.projectId || set.revisionId != draft.basedOnRevisionId) {
                m_impl->database.rollback();
                return DbResult<project::ProjectRevision>::failure(simpleError(DbErrorCode::InvalidData,
                    QStringLiteral("基线控制目标无效"),QStringLiteral("MYSQL_REVISION_CONTROL_INVALID")));
            }
            controlTargets.finish(); set.revisionId = draft.revisionId;
            set.rowVersion = 1; set.revisionRowVersion = 1;
            for (auto &target : set.targets) target.configRevision = draft.revisionId;
            const auto bytes = controlConfigurationHeader(set);
            controlTargets.prepare(QStringLiteral("INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,1,?)"));
            controlTargets.addBindValue(draft.revisionId); controlTargets.addBindValue(bytes);
            if (bytes.isEmpty() || !controlTargets.exec() || !writeControlConfigurationItems(m_impl->database,set)) {
                const auto failure = sqlError(QStringLiteral("无法继承基线控制目标"),controlTargets.lastError(),
                    QStringLiteral("MYSQL_REVISION_CONTROL_COPY_FAILED"));
                m_impl->database.rollback(); return DbResult<project::ProjectRevision>::failure(failure);
            }
        }
        controlTargets.finish();
    }
    if (restore) {
        const auto scope = validateGraphRestoreScope(m_impl->database, draft);
        if (!scope) return fail(scope.error());
        const auto catalogue = validateEquipmentReferences(m_impl->database, draft.projectId, draft.revisionId);
        if (!catalogue) return fail(catalogue.error());
        const auto drawings = validateScreenPublication(m_impl->database, draft.projectId, draft.revisionId);
        if (!drawings) return fail(drawings.error());
    }
    QSqlQuery bump(m_impl->database);
    bump.prepare(QStringLiteral(
        "UPDATE projects SET row_version=row_version+1, "
        "updated_at=UTC_TIMESTAMP(6) WHERE project_id=? AND row_version=?"));
    bump.addBindValue(draft.projectId);
    bump.addBindValue(QVariant::fromValue(expectedProjectRowVersion));
    if (!bump.exec() || bump.numRowsAffected() != 1) {
        const DbError error = bump.lastError().isValid()
            ? sqlError(QStringLiteral("无法更新工程版本"), bump.lastError(),
                       QStringLiteral("MYSQL_REVISION_PROJECT_BUMP_FAILED"))
            : simpleError(DbErrorCode::Conflict,
                          QStringLiteral("工程版本已变化"),
                          QStringLiteral("PROJECT_ROW_VERSION_CONFLICT"));
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(error);
    }
    bump.finish();
    if (restore && !authorize())
        return fail(simpleError(DbErrorCode::PermissionDenied, QStringLiteral("恢复图模前授权已失效"),
                                QStringLiteral("GRAPH_RESTORE_DENIED")));
    if (restore && deadline.hasExpired())
        return fail(simpleError(DbErrorCode::Timeout, QStringLiteral("历史图模恢复超时，未创建草稿"),
                                QStringLiteral("GRAPH_RESTORE_TIMEOUT")));
    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        const bool unknown = error.type() == QSqlError::ConnectionError;
        if (!unknown)
            m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("草稿提交结果未知，请按 revisionId 查证")
                    : QStringLiteral("无法提交草稿事务"),
            QStringLiteral("MYSQL_REVISION_COMMIT_FAILED")));
    }
    const auto stored = restore ? graphVersion(draft.projectId, draft.revisionId) : findById(draft.revisionId);
    if (!stored && !restore)
        return DbResult<project::ProjectRevision>::failure(stored.error());
    if (!stored || !stored.value()) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::CommitResultUnknown,
            QStringLiteral("草稿提交后无法确认结果"),
            QStringLiteral("MYSQL_REVISION_RESULT_UNKNOWN")));
    }
    return DbResult<project::ProjectRevision>::success(*stored.value());
}

DbResult<std::optional<project::ProjectRevision>>
MySqlProjectRevisionRepository::findById(QStringView revisionId)
{
    return findOne(QStringLiteral("revision_id"), revisionId, false);
}

DbResult<std::optional<project::ProjectRevision>>
MySqlProjectRevisionRepository::latestForProject(QStringView projectId)
{
    return findOne(QStringLiteral("project_id"), projectId, true);
}

DbResult<project::DraftRevisionPage>
MySqlProjectRevisionRepository::listCurrentDrafts(
    QStringView projectId, quint64 beforeRevisionNumber, int limit)
{
    using Result = DbResult<project::DraftRevisionPage>;
    const auto versions = listVersions(projectId, beforeRevisionNumber, limit, false);
    if (!versions) return Result::failure(versions.error());
    const auto &v = versions.value();
    project::DraftRevisionPage page{projectId.toString(), v.activeRevisionId, v.projectRowVersion,
                                    {}, v.nextBeforeRevisionNumber};
    for (const auto &r : v.versions)
        page.drafts.append({r.projectId, r.revisionId, r.basedOnRevisionId, r.revisionNumber,
                            r.rowVersion, r.changeNote, r.updatedAtUtc});
    return Result::success(std::move(page));
}

DbResult<void> MySqlProjectRevisionRepository::checkGraphPublication(
    QStringView projectId, QStringView revisionId, quint64 expectedRevisionRowVersion)
{
    using Result = DbResult<void>;
    if (const auto thread = m_impl->verifyThread(); !thread) return thread;
    if (!screens::isScreenIdentifier(projectId) || !screens::isScreenIdentifier(revisionId)
        || !expectedRevisionRowVersion)
        return Result::failure(simpleError(DbErrorCode::InvalidData,
            QStringLiteral("图模校验版本无效"), QStringLiteral("GRAPH_CHECK_INVALID")));

    // Project and draft locks keep all reads on the same baseline. The
    // publication validators take locking reads, so READ ONLY is unsuitable.
    // No write statements run here and even successful checks roll back.
    auto &db = m_impl->database;
    if (!db.transaction()) return Result::failure(sqlError(
        QStringLiteral("无法开始图模校验"), db.lastError(), QStringLiteral("GRAPH_CHECK_BEGIN_FAILED")));
    const auto check = [&]() -> Result {
        QSqlQuery q(db);
        const auto readFailure = [&] {
            return Result::failure(sqlError(QStringLiteral("无法读取图模校验基线"),
                q.lastError(), QStringLiteral("GRAPH_CHECK_READ_FAILED")));
        };
        const auto stale = [] {
            return Result::failure(simpleError(DbErrorCode::Conflict,
                QStringLiteral("当前草稿或生效基线已变化，请重新核对图模"),
                QStringLiteral("GRAPH_CHECK_VERSION_CONFLICT")));
        };
        q.prepare(QStringLiteral("SELECT project_status, active_revision_id FROM projects "
                                 "WHERE project_id=? FOR SHARE"));
        q.addBindValue(projectId.toString());
        if (!q.exec()) return readFailure();
        if (!q.next()) return q.lastError().isValid() ? readFailure() : stale();
        const auto active = q.value(1).toString();
        const bool pending = q.value(0).toString() == u"pending_activation" && q.value(1).isNull();
        if (!pending && (q.value(0).toString() != u"active" || !screens::isScreenIdentifier(active)))
            return stale();
        q.finish();

        q.prepare(QStringLiteral(
            "SELECT r.row_version FROM project_revisions r "
            "LEFT JOIN project_revisions a ON a.project_id=r.project_id AND a.revision_id=r.based_on_revision_id "
            "WHERE r.project_id=? AND r.revision_id=? AND r.revision_status='draft' "
            "AND r.based_on_revision_id <=> NULLIF(?, '') "
            "AND (r.based_on_revision_id IS NULL OR a.revision_status='published') FOR SHARE"));
        q.addBindValue(projectId.toString());
        q.addBindValue(revisionId.toString());
        q.addBindValue(active);
        if (!q.exec()) return readFailure();
        if (!q.next()) return q.lastError().isValid() ? readFailure() : stale();
        if (q.value(0).toULongLong() != expectedRevisionRowVersion) return stale();
        q.finish();

        const auto directory = validateEquipmentReferences(db, projectId, revisionId);
        if (!directory) return directory;
        return validateScreenPublication(db, projectId, revisionId);
    };
    const auto result = check();
    if (!db.rollback()) {
        const auto error = db.lastError();
        db.close();
        if (result) return Result::failure(sqlError(QStringLiteral("无法结束图模校验"),
            error, QStringLiteral("GRAPH_CHECK_FINISH_FAILED")));
    }
    return result;
}

DbResult<std::optional<project::ProjectRevision>>
MySqlProjectRevisionRepository::graphVersion(QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<std::optional<project::ProjectRevision>>;
    const auto thread = m_impl->verifyThread();
    if (!thread) return Result::failure(thread.error());
    if (!screens::isScreenIdentifier(projectId) || !screens::isScreenIdentifier(revisionId))
        return Result::failure(simpleError(DbErrorCode::InvalidData,
            QStringLiteral("图模版本标识无效"), QStringLiteral("GRAPH_VERSION_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(kVersionMetadata + QStringLiteral("WHERE project_id=? AND revision_id=?"));
    query.addBindValue(projectId.toString());
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取图模版本"),
        query.lastError(), QStringLiteral("GRAPH_VERSION_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    const auto version = decode(query);
    if (!version) return Result::failure(version.error());
    return Result::success(version.value());
}

DbResult<project::GraphVersionPage>
MySqlProjectRevisionRepository::graphVersions(QStringView projectId, quint64 beforeRevisionNumber)
{
    return listVersions(projectId, beforeRevisionNumber, 50, true);
}

DbResult<project::GraphVersionPage>
MySqlProjectRevisionRepository::listVersions(QStringView projectId, quint64 beforeRevisionNumber,
                                            int limit, bool includePublished)
{
    using Result = DbResult<project::GraphVersionPage>;
    const auto thread = m_impl->verifyThread();
    if (!thread) return Result::failure(thread.error());
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId.toString()).hasMatch() || limit < 1 || limit > 50)
        return Result::failure(simpleError(DbErrorCode::InvalidData,
            QStringLiteral("草稿列表分页参数无效"),
            QStringLiteral("DRAFT_REVISION_LIST_INVALID")));
    QSqlQuery isolation(m_impl->database);
    if (!isolation.exec(QStringLiteral(
            "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ, READ ONLY")))
        return Result::failure(sqlError(QStringLiteral("无法设置草稿列表快照"),
            isolation.lastError(), QStringLiteral("DRAFT_LIST_ISOLATION_FAILED")));
    isolation.finish();
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始草稿列表快照"),
            m_impl->database.lastError(), QStringLiteral("DRAFT_LIST_BEGIN_FAILED")));
    const auto fail = [this](DbError error) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(error));
    };
    project::GraphVersionPage page;
    {
        QSqlQuery query(m_impl->database);
        query.prepare(QStringLiteral(
            "SELECT p.project_status, p.active_revision_id, p.row_version, "
            "r.project_id, r.revision_status FROM projects p "
            "LEFT JOIN project_revisions r ON r.revision_id=p.active_revision_id "
            "WHERE p.project_id=? LIMIT 1"));
        query.addBindValue(projectId.toString());
        if (!query.exec())
            return fail(sqlError(QStringLiteral("无法读取工程草稿基线"),
                query.lastError(), QStringLiteral("DRAFT_LIST_PROJECT_FAILED")));
        if (!query.next())
            return fail(simpleError(DbErrorCode::NotFound,
                QStringLiteral("工程不存在"), QStringLiteral("PROJECT_NOT_FOUND")));
        project::ProjectStatus status;
        page.activeRevisionId = query.value(1).toString();
        page.projectRowVersion = query.value(2).toULongLong();
        if (!project::parseProjectStatus(query.value(0).toString(), &status)
            || !page.projectRowVersion
            || (!page.activeRevisionId.isEmpty()
                && !idPattern.match(page.activeRevisionId).hasMatch()))
            return fail(simpleError(DbErrorCode::InvalidData,
                QStringLiteral("工程状态或基线记录无效"),
                QStringLiteral("DRAFT_LIST_PROJECT_INVALID")));
        if (status == project::ProjectStatus::Disabled
            || (status == project::ProjectStatus::Active
                && (page.activeRevisionId.isEmpty()
                    || query.value(3).toString() != projectId.toString()
                    || query.value(4).toString() != QStringLiteral("published")))
            || (status == project::ProjectStatus::PendingActivation
                && !page.activeRevisionId.isEmpty()))
            return fail(simpleError(DbErrorCode::Conflict,
                QStringLiteral("工程不可编辑或生效基线不可用"),
                QStringLiteral("DRAFT_PROJECT_NOT_EDITABLE")));
    }
    {
        // The bounded list never selects runtime model, digest or resource bytes.
        QSqlQuery query(m_impl->database);
        QString statement = kVersionMetadata + QStringLiteral("WHERE project_id=? AND (");
        if (includePublished) statement.append(QStringLiteral("revision_status='published' OR "));
        statement.append(QStringLiteral(
            "(revision_status='draft' AND based_on_revision_id <=> NULLIF(?, ''))) "));
        if (beforeRevisionNumber) statement.append(QStringLiteral("AND revision_number<? "));
        statement.append(QStringLiteral("ORDER BY revision_number DESC LIMIT ?"));
        query.prepare(statement);
        query.addBindValue(projectId.toString());
        query.addBindValue(page.activeRevisionId);
        if (beforeRevisionNumber) query.addBindValue(QVariant::fromValue(beforeRevisionNumber));
        query.addBindValue(limit + 1);
        if (!query.exec())
            return fail(sqlError(QStringLiteral("无法读取工程草稿列表"),
                query.lastError(), QStringLiteral("DRAFT_LIST_QUERY_FAILED")));
        quint64 previous = beforeRevisionNumber;
        while (query.next()) {
            auto row = decode(query);
            if (!row) return fail(row.error());
            const auto &revision = row.value();
            const bool published = revision.status == project::ProjectRevisionStatus::Published;
            if (revision.projectId != projectId
                || (published ? !includePublished : revision.basedOnRevisionId != page.activeRevisionId)
                || (previous && revision.revisionNumber >= previous)
                || page.versions.size() >= limit + 1)
                return fail(simpleError(DbErrorCode::InvalidData,
                    QStringLiteral("工程版本列表记录无效"),
                    QStringLiteral("DRAFT_LIST_RECORD_INVALID")));
            previous = revision.revisionNumber;
            page.versions.append(row.takeValue());
        }
        if (query.lastError().isValid())
            return fail(sqlError(QStringLiteral("工程版本列表读取中断"),
                query.lastError(), QStringLiteral("DRAFT_LIST_QUERY_FAILED")));
    }
    if (page.versions.size() > limit) {
        page.versions.removeLast();
        page.nextBeforeRevisionNumber = page.versions.last().revisionNumber;
    }
    if (!m_impl->database.commit()) {
        const auto error = m_impl->database.lastError();
        m_impl->database.rollback();
        return Result::failure(sqlError(QStringLiteral("无法结束草稿列表快照"),
            error, QStringLiteral("DRAFT_LIST_COMMIT_FAILED")));
    }
    return Result::success(std::move(page));
}

DbResult<project::DraftRuntimeModelSource>
MySqlProjectRevisionRepository::loadDraftRuntimeModelSource(QStringView revisionId)
{
    return loadRuntimeSource(revisionId, false);
}

DbResult<project::DraftRuntimeModelSource>
MySqlProjectRevisionRepository::loadDraftRealtimeBundleSource(QStringView revisionId)
{
    return loadRuntimeSource(revisionId, true);
}

DbResult<project::DraftRuntimeModelSource>
MySqlProjectRevisionRepository::loadDraftSourcePage(QStringView revisionId,
    const project::DraftSourcePageRequest &page)
{
    return loadRuntimeSource(revisionId, false, &page);
}

DbResult<project::DraftRuntimeModelSource>
MySqlProjectRevisionRepository::loadRuntimeSource(QStringView revisionId, bool realtimeOnly, const project::DraftSourcePageRequest *page)
{
    using Result = DbResult<project::DraftRuntimeModelSource>;
    const auto thread = m_impl->verifyThread();
    if (!thread) return Result::failure(thread.error());
    if (revisionId.isEmpty() || revisionId.size() > 64
        || (page && (page->afterPointId.size()>64 || page->search.size()>128
            || page->nodeId.size()>64 || page->limit<1
            || page->limit>project::MaximumDraftSourcePageRows || page->pageNumber<0
            || (page->pageNumber>0 && (page->pageSize<1 || page->pageSize>100))
            || page->channelId.size()>64 || page->pointType.size()>32
            || page->selectedPointIds.size()>200000 || page->searchSelectionIndexes.size()>200000)))
        return Result::failure(simpleError(DbErrorCode::InvalidData,
            QStringLiteral("草稿修订查询参数无效"),
            QStringLiteral("MODEL_SOURCE_QUERY_INVALID")));
    if(page){
        bool invalid=page->selectedOnly&&page->pageNumber<1;
        invalid|=page->includeOriginalOrder&&(page->pageNumber!=1||page->lastPage||page->channelId.isEmpty()||page->nodeId.isEmpty()||!page->pointType.isEmpty()||!page->search.isEmpty()||!page->acquiredOnly||page->selectedOnly);
        for(const auto &id:page->selectedPointIds)invalid|=!project::isForwardingIdentifier(id);
        QSet<int> indexes;for(int index:page->searchSelectionIndexes){invalid|=!page->selectedOnly||index<0||index>=page->selectedPointIds.size()||indexes.contains(index);indexes.insert(index);}
        if(invalid)return Result::failure(simpleError(DbErrorCode::InvalidData,QStringLiteral("已选映射范围无效"),QStringLiteral("SOURCE_SELECTION_INVALID")));
    }
    QSqlQuery isolation(m_impl->database);
    if (!isolation.exec(QStringLiteral(
            "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ")))
        return Result::failure(sqlError(QStringLiteral("无法设置草稿快照隔离级别"),
            isolation.lastError(), QStringLiteral("MODEL_SOURCE_ISOLATION_FAILED")));
    isolation.finish();
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始草稿快照事务"),
            m_impl->database.lastError(), QStringLiteral("MODEL_SOURCE_BEGIN_FAILED")));
    const auto fail = [this](DbError error) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(error));
    };
    project::DraftRuntimeModelSource source;
    QJsonObject orderSetup;
    {
        QSqlQuery revision(m_impl->database);
        revision.prepare(kSelectRevision + QStringLiteral("WHERE revision_id=? LIMIT 1"));
        revision.addBindValue(revisionId.toString());
        if (!revision.exec())
            return fail(sqlError(QStringLiteral("无法读取草稿修订"),
                revision.lastError(), QStringLiteral("MODEL_SOURCE_REVISION_READ_FAILED")));
        if (!revision.next())
            return fail(simpleError(DbErrorCode::NotFound,
                QStringLiteral("草稿修订不存在"), QStringLiteral("MODEL_SOURCE_NOT_FOUND")));
        auto decoded = decode(revision);
        if (!decoded) return fail(decoded.error());
        source.revision = decoded.takeValue();
        if (source.revision.status != project::ProjectRevisionStatus::Draft)
            return fail(simpleError(DbErrorCode::Conflict,
                QStringLiteral("修订不是草稿"), QStringLiteral("MODEL_SOURCE_NOT_DRAFT")));
    }
    qsizetype modelPointLimit = maximumModelPoints;
    if (!page) {
        QSqlQuery setting(m_impl->database);
        setting.prepare(QStringLiteral("SELECT JSON_UNQUOTE(JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.scheme')) FROM project_engineering_setups WHERE revision_id=?"));
        setting.addBindValue(revisionId.toString());
        if (!setting.exec()) return fail(sqlError(QStringLiteral("无法读取工程用途"),setting.lastError(),QStringLiteral("HISTORY_SELECTION_SETUP_FAILED")));
        const auto scheme=setting.next() ? setting.value(0).toString() : QString{};
        const bool central=(scheme==u"central"||scheme==u"auxiliary");
        if (scheme==u"forward") modelPointLimit=project::MaximumForwardEngineeringRows;
        if (setting.lastError().isValid()) return fail(sqlError(QStringLiteral("读取工程用途时连接中断"),setting.lastError(),QStringLiteral("HISTORY_SELECTION_SETUP_FAILED")));
        setting.finish();
        if (central) {
            QSqlQuery count(m_impl->database);
            count.prepare(QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? AND history_policy IS NOT NULL LIMIT 1 OFFSET ?"));
            count.addBindValue(revisionId.toString()); count.addBindValue(history::MaximumHistoryPoints);
            if (!count.exec()) return fail(sqlError(QStringLiteral("无法核对留史点数量"),count.lastError(),QStringLiteral("HISTORY_SELECTION_COUNT_FAILED")));
            if (count.next()) return fail(simpleError(DbErrorCode::CapacityExceeded,QStringLiteral("留史点超过 %1，请减少选择后再发布").arg(history::MaximumHistoryPoints),QStringLiteral("HISTORY_SELECTION_POINT_LIMIT")));
            if (count.lastError().isValid()) return fail(sqlError(QStringLiteral("读取留史点数量时连接中断"),count.lastError(),QStringLiteral("HISTORY_SELECTION_COUNT_FAILED")));
        }
    }
    {
        QSqlQuery channels(m_impl->database);
        channels.prepare(QStringLiteral(
            "SELECT channel_id, node_id, channel_role, protocol_id, enabled, "
            "row_version, created_at, updated_at, protocol_config "
            "FROM project_channels WHERE revision_id=? ORDER BY channel_id LIMIT 257"));
        channels.addBindValue(revisionId.toString());
        if (!channels.exec())
            return fail(sqlError(QStringLiteral("无法读取草稿通道"),
                channels.lastError(), QStringLiteral("MODEL_SOURCE_CHANNEL_READ_FAILED")));
        while (channels.next()) {
            if (source.channels.size() >= (realtimeOnly ? 100 : maximumModelChannels))
                return fail(simpleError(DbErrorCode::CapacityExceeded,
                    QStringLiteral("草稿通道超过运行模型生成上限"),
                    QStringLiteral("MODEL_SOURCE_CHANNEL_LIMIT")));
            project::Channel channel;
            channel.projectId = source.revision.projectId;
            channel.revisionId = source.revision.revisionId;
            channel.channelId = channels.value(0).toString();
            channel.nodeId = channels.value(1).toString();
            if (!project::parseChannelRole(channels.value(2).toString(), &channel.role))
                return fail(simpleError(DbErrorCode::InvalidData,
                    QStringLiteral("草稿通道角色无效"),
                    QStringLiteral("MODEL_SOURCE_CHANNEL_ROLE_INVALID")));
            channel.protocolId = channels.value(3).toString();
            channel.enabled = channels.value(4).toInt() != 0;
            channel.rowVersion = channels.value(5).toULongLong();
            channel.createdAtUtc = utcDateTime(channels.value(6));
            channel.updatedAtUtc = utcDateTime(channels.value(7));
            if (!channels.value(8).isNull()) {
                project::Iec104ClientSettings settings;
                if (!project::decodeIec104ClientSettings(
                        channels.value(8).toString().toUtf8(), &settings))
                    return fail(simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("草稿通道协议参数无效"),
                        QStringLiteral("MODEL_SOURCE_CHANNEL_CONFIG_INVALID")));
                channel.iec104Client = std::move(settings);
            }
            if (!project::validateChannel(channel))
                return fail(simpleError(DbErrorCode::InvalidData,
                    QStringLiteral("草稿通道记录无效"),
                    QStringLiteral("MODEL_SOURCE_CHANNEL_INVALID")));
            source.channels.append(std::move(channel));
        }
    }
    const bool hasMms = std::any_of(source.channels.cbegin(), source.channels.cend(),
        [](const auto &c){return c.protocolId=="iec61850";});
    if (hasMms && !loadMmsEngineeringOrigins(m_impl->database,revisionId,source.mmsPointOrigins))
        return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("MMS 来源目录无效"),"MMS_ORIGINS_INVALID"));
    if(!page && hasMms) {
        QSqlQuery setup(m_impl->database);
        setup.prepare(QStringLiteral("SELECT setup_json FROM project_engineering_setups WHERE revision_id=?"));
        setup.addBindValue(revisionId.toString());
        if(!setup.exec())return fail(sqlError(QStringLiteral("无法读取 MMS 组态"),setup.lastError(),"MMS_SETUP_READ_FAILED"));
        if(setup.next()) {
            const auto raw=setup.value(0).toByteArray();
            if(!project::decodeEngineeringSetup(raw,&source.mmsEngineeringSetup))
                return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("MMS 组态无效"),"MMS_SETUP_INVALID"));
        }
    }
    {
        // Count and rows share predicates, bindings and the repeatable-read snapshot.
        QString from=QStringLiteral(" FROM logical_points");QVariantList selectionValues;
        if(page&&page->selectedOnly){
            QJsonArray ids;for(const auto &id:page->selectedPointIds)ids.append(id);
            selectionValues.append(QString::fromUtf8(QJsonDocument(ids).toJson(QJsonDocument::Compact)));
            from+=QStringLiteral(" JOIN JSON_TABLE(?, '$[*]' COLUMNS(selected_point_id VARCHAR(64) PATH '$', selection_index FOR ORDINALITY)) selected_sources ON CONVERT(selected_sources.selected_point_id USING ascii) COLLATE ascii_bin=logical_points.point_id");
        }
        QString filters=QStringLiteral(" WHERE revision_id=?");QVariantList filterValues{revisionId.toString()};
        if(page){
            if(!page->search.isEmpty()){
                QString literal=page->search;literal.replace(u'!',QStringLiteral("!!"));literal.replace(u'%',QStringLiteral("!%"));literal.replace(u'_',QStringLiteral("!_"));literal.prepend(u'%');literal.append(u'%');
                filters+=QStringLiteral(" AND (LOWER(CONVERT(point_id USING utf8mb4)) COLLATE utf8mb4_bin LIKE LOWER(CONVERT(? USING utf8mb4)) COLLATE utf8mb4_bin ESCAPE _utf8mb4'!' COLLATE utf8mb4_bin OR LOWER(point_name) COLLATE utf8mb4_bin LIKE LOWER(CONVERT(? USING utf8mb4)) COLLATE utf8mb4_bin ESCAPE _utf8mb4'!' COLLATE utf8mb4_bin");
                filterValues.append(literal);filterValues.append(literal);
                if(!page->searchSelectionIndexes.isEmpty()){QStringList marks;for(int index:page->searchSelectionIndexes){marks.append("?");filterValues.append(index+1);}filters+=QStringLiteral(" OR selected_sources.selection_index IN (")+marks.join(',')+')';}
                filters+=')';
            }
            // The point page and its count share the same MMS scope as its rows.
            auto addMmsScope=[&](const QSet<QString> &channelIds) {
                QJsonArray ids;
                for(auto it=source.mmsPointOrigins.begin();it!=source.mmsPointOrigins.end();++it)
                    if(channelIds.contains(it.value().toObject()["channelId"].toString())) ids.append(it.key());
                if(ids.isEmpty()) return QString{};
                filterValues.append(QString::fromUtf8(QJsonDocument(ids).toJson(QJsonDocument::Compact)));
                return QStringLiteral(" OR logical_points.point_id IN (SELECT src_id FROM JSON_TABLE(?, '$[*]' COLUMNS(src_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$')) mms_ids)");
            };
            if(!page->nodeId.isEmpty()){
                filters+=QStringLiteral(" AND ((EXISTS(SELECT 1 FROM project_channels c WHERE c.revision_id=logical_points.revision_id AND c.node_id=? AND JSON_CONTAINS(logical_points.iec104_inputs,JSON_OBJECT('channelId',c.channel_id))) OR (COALESCE(JSON_LENGTH(iec104_inputs),0)=0 AND EXISTS(SELECT 1 FROM project_calculation_configs cc WHERE cc.revision_id=logical_points.revision_id AND JSON_CONTAINS(JSON_EXTRACT(cc.configuration_json,'$.definitions'),JSON_OBJECT('pointId',logical_points.point_id)))))");filterValues.append(page->nodeId);QSet<QString> matching;for(const auto &c:source.channels)if(c.nodeId==page->nodeId)matching.insert(c.channelId);filters+=addMmsScope(matching)+")";
            }
            if(!page->channelId.isEmpty()){filters+=QStringLiteral(" AND (JSON_CONTAINS(iec104_inputs,JSON_OBJECT('channelId',?))");filterValues.append(page->channelId);filters+=addMmsScope({page->channelId})+")";}
            if(!page->pointType.isEmpty()){filters+=QStringLiteral(" AND point_type=?");filterValues.append(page->pointType);}
            if(page->acquiredOnly)filters+=QStringLiteral(" AND NOT (COALESCE(JSON_LENGTH(iec104_inputs),0)=0 AND EXISTS(SELECT 1 FROM project_calculation_configs cc WHERE cc.revision_id=logical_points.revision_id AND JSON_CONTAINS(JSON_EXTRACT(cc.configuration_json,'$.definitions'),JSON_OBJECT('pointId',logical_points.point_id))))");
        }
        const bool numbered=page&&page->pageNumber>0;
        qint64 offset=0;
        if(numbered){
            QSqlQuery count(m_impl->database);count.prepare(QStringLiteral("SELECT COUNT(*)")+from+filters);for(const auto &value:selectionValues)count.addBindValue(value);for(const auto &value:filterValues)count.addBindValue(value);
            if(!count.exec()||!count.next())return fail(sqlError(QStringLiteral("无法统计转发源点"),count.lastError(),QStringLiteral("SOURCE_PAGE_COUNT_FAILED")));
            source.sourceTotalCount=count.value(0).toULongLong();count.finish();
            if(source.sourceTotalCount>200000)return fail(simpleError(DbErrorCode::CapacityExceeded,QStringLiteral("转发源点超过查询预算"),QStringLiteral("SOURCE_PAGE_COUNT_LIMIT")));
            source.sourceTotalPages=qMax(1,int((source.sourceTotalCount+page->pageSize-1)/page->pageSize));source.sourcePageNumber=page->lastPage?source.sourceTotalPages:qMin(page->pageNumber,source.sourceTotalPages);offset=qint64(source.sourcePageNumber-1)*page->pageSize;
            QSqlQuery setup(m_impl->database);setup.prepare(QStringLiteral("SELECT setup_json FROM project_engineering_setups WHERE revision_id=?"));setup.addBindValue(revisionId.toString());
            if(!setup.exec())return fail(sqlError(QStringLiteral("无法读取采集通道名称"),setup.lastError(),QStringLiteral("SOURCE_PAGE_SETUP_FAILED")));
            if(setup.next()){QJsonObject value;if(!project::decodeEngineeringSetup(setup.value(0).toByteArray(),&value))return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("工程采集资料无效"),QStringLiteral("SOURCE_PAGE_SETUP_INVALID")));if(page->includeOriginalOrder)orderSetup=value;for(const auto &item:value.value("sources").toArray()){const auto object=item.toObject();source.sourceChannelNames.insert(object.value("channelId").toString(),object.value("name").toString());}}
        }
        // Null QStrings bind as SQL NULL; an initial cursor must be empty text.
        QString afterPoint=page&&!page->afterPointId.isEmpty()?page->afterPointId:QStringLiteral("");
        for(;;){
            qsizetype pageCount=0;QSqlQuery points(m_impl->database);
            QString pointSql=QStringLiteral("SELECT point_id, point_type, point_name, unit, row_version, created_at, updated_at, CASE WHEN OCTET_LENGTH(iec104_inputs)<=16384 THEN iec104_inputs END, CASE WHEN OCTET_LENGTH(history_policy)<=1024 THEN history_policy END, CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END, OCTET_LENGTH(state_semantics), OCTET_LENGTH(iec104_inputs), OCTET_LENGTH(history_policy)")+(page&&page->selectedOnly?QStringLiteral(", selection_index"):QString{})+from+filters;
            if(!numbered)pointSql+=QStringLiteral(" AND point_id>?");
            pointSql+=QStringLiteral(" ORDER BY point_id");if(page&&page->selectedOnly)pointSql+=QStringLiteral(", selection_index");
            pointSql+=numbered?QStringLiteral(" LIMIT ? OFFSET ?"):QStringLiteral(" LIMIT ?");
            points.prepare(pointSql);for(const auto &value:selectionValues)points.addBindValue(value);for(const auto &value:filterValues)points.addBindValue(value);
            if(!numbered)points.addBindValue(afterPoint);points.addBindValue(page?page->limit:500);if(numbered)points.addBindValue(offset);
            if (!points.exec())
                return fail(sqlError(QStringLiteral("无法读取草稿逻辑点"),
                    points.lastError(), QStringLiteral("MODEL_SOURCE_POINT_READ_FAILED")));
            while (points.next()) {
                if (source.points.size() >= (realtimeOnly ? 200000 : page ? maximumSourcePagePoints : modelPointLimit))
                    return fail(simpleError(DbErrorCode::CapacityExceeded,
                        QStringLiteral("草稿逻辑点超过运行模型生成上限"),
                        QStringLiteral("MODEL_SOURCE_POINT_LIMIT")));
                if ((!points.value(11).isNull() && points.value(11).toULongLong() > 16384)
                    || (!points.value(12).isNull() && points.value(12).toULongLong() > 1024))
                    return fail(simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("草稿点定义字段超限"), QStringLiteral("MODEL_SOURCE_POINT_FIELD_LIMIT")));
                project::LogicalPoint point;
                point.projectId = source.revision.projectId;
                point.revisionId = source.revision.revisionId;
                point.pointId = points.value(0).toString();
                if (!project::parseLogicalPointType(points.value(1).toString(), &point.type))
                    return fail(simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("草稿逻辑点类型无效"),
                        QStringLiteral("MODEL_SOURCE_POINT_TYPE_INVALID")));
                point.name = points.value(2).toString();
                point.unit = points.value(3).toString();
                point.rowVersion = points.value(4).toULongLong();
                point.createdAtUtc = utcDateTime(points.value(5));
                point.updatedAtUtc = utcDateTime(points.value(6));
                if (!points.value(7).isNull()
                    && !project::decodeIec104InputBindings(
                        points.value(7).toString().toUtf8(), &point.iec104Inputs))
                    return fail(simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("草稿逻辑点输入绑定无效"),
                        QStringLiteral("MODEL_SOURCE_POINT_BINDINGS_INVALID")));
                if (!points.value(8).isNull()) {
                    history::HistoryRecordPolicy policy;
                    if (!project::decodeHistoryRecordPolicy(
                            points.value(8).toString().toUtf8(), &policy))
                        return fail(simpleError(DbErrorCode::InvalidData,
                            QStringLiteral("草稿逻辑点历史策略无效"),
                            QStringLiteral("MODEL_SOURCE_POINT_HISTORY_POLICY_INVALID")));
                    point.historyPolicy = policy;
                }
                if (!points.value(10).isNull() && points.value(10).toULongLong() > 1024)
                    return fail(simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("草稿逻辑点状态含义超限"),
                        QStringLiteral("MODEL_SOURCE_POINT_STATE_SEMANTICS_INVALID")));
                if (!points.value(9).isNull()) {
                    project::SinglePointStateSemantics mapping;
                    if (!project::decodeSinglePointStateSemantics(points.value(9).toByteArray(), &mapping))
                        return fail(simpleError(DbErrorCode::InvalidData,
                            QStringLiteral("草稿逻辑点状态含义无效"),
                            QStringLiteral("MODEL_SOURCE_POINT_STATE_SEMANTICS_INVALID")));
                    point.stateSemantics = mapping;
                }
                if (!project::validateLogicalPoint(point))
                    return fail(simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("草稿逻辑点记录无效"),
                        QStringLiteral("MODEL_SOURCE_POINT_INVALID")));
                afterPoint = point.pointId; ++pageCount;
                if(page&&page->selectedOnly)source.sourceSelectionIndexes.append(points.value(13).toInt()-1);
                source.points.append(std::move(point));
            }
            points.finish();
            if (page || pageCount < 500) break;
        }
    }
    if (realtimeOnly) {
        QHash<QString,const project::LogicalPoint*> points;
        QHash<QString,const project::Channel*> channels;
        for(const auto &point:source.points)points.insert(point.pointId,&point);
        for(const auto &channel:source.channels)channels.insert(channel.channelId,&channel);
        QSqlQuery alarms(m_impl->database);
        alarms.prepare(QStringLiteral("SELECT rule_id,node_id,rule_version,point_id,binding_id,channel_id,conditions_json FROM project_alarm_rules WHERE revision_id=? LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));
        alarms.addBindValue(revisionId.toString());
        if (!alarms.exec()) return fail(sqlError(QStringLiteral("无法核对分区告警策略"),
            alarms.lastError(), QStringLiteral("REALTIME_BUNDLE_ALARM_READ_FAILED")));
        int count=0;
        while(alarms.next()) {
            auto object=QJsonDocument::fromJson(alarms.value(6).toByteArray()).object();
            const QStringList fields{"ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"};
            bool duplicate=object.contains("projectId")||object.contains("configRevision");
            for(int i=0;i<fields.size();++i){duplicate|=object.contains(fields[i]);object[fields[i]]=alarms.value(i).toString();}
            object["projectId"]=source.revision.projectId;object["configRevision"]=revisionId.toString();
            alarm::AlarmRule rule;
            if(++count>alarm::MaximumRevisionAlarmRules || duplicate
                || !alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact),&rule)
                || alarm::observationMono(rule)||alarm::connectionAlarm(rule)||rule.calculation||rule.inhibition
                ||rule.activationDelayMillis||rule.recoveryDelayMillis||!rule.inputs.isEmpty()
                ||rule.kind==alarm::AlarmConditionKind::CrossPoint||rule.kind==alarm::AlarmConditionKind::HeartbeatTimeout)
                return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("分区告警暂只接受无延时的单点规则"),QStringLiteral("REALTIME_BUNDLE_ALARM_UNSUPPORTED")));
            const auto *point=points.value(rule.pointId,nullptr);const auto *channel=channels.value(rule.channelId,nullptr);
            if (point && channel && channel->enabled && channel->nodeId == rule.nodeId
                && channel->protocolId == u"iec61850" && point->iec104Inputs.isEmpty()) {
                const auto input = mmsPartitionInput(point->pointId,source.mmsPointOrigins.value(point->pointId).toObject());
                if (input && alarm_mms_private::matches(rule,*input)) continue;
            }
            if(!point||!channel||!channel->enabled||channel->nodeId!=rule.nodeId||point->iec104Inputs.size()!=1
                ||!point->iec104Inputs[0].enabled||point->iec104Inputs[0].bindingId!=rule.bindingId
                ||point->iec104Inputs[0].channelId!=rule.channelId)
                return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("分区告警来源引用不一致"),QStringLiteral("REALTIME_BUNDLE_ALARM_SOURCE_INVALID")));
        }
    }
    {
        QSqlQuery forwarding(m_impl->database);
        forwarding.prepare(QStringLiteral("SELECT configuration_json FROM project_forwarding_configs WHERE revision_id=?"));
        forwarding.addBindValue(revisionId.toString());
        if (!forwarding.exec())
            return fail(sqlError(QStringLiteral("无法读取中心转发配置"),forwarding.lastError(),QStringLiteral("MODEL_SOURCE_FORWARDING_READ_FAILED")));
        if (forwarding.next()) {
            project::ForwardingConfiguration configuration;
            if (!project::decodeForwardingConfiguration(forwarding.value(0).toByteArray(),&configuration)
                || configuration.projectId!=source.revision.projectId)
                return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("中心转发配置无效"),QStringLiteral("MODEL_SOURCE_FORWARDING_INVALID")));
            forwarding.finish();
            const auto controlMappings=validateForwardingControlReferences(m_impl->database,source.revision.projectId,revisionId,configuration);
            if(!controlMappings)return fail(controlMappings.error());
            source.forwarding=std::move(configuration);
        }
    }
    {
        QSqlQuery calculation(m_impl->database);
        calculation.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=?"));
        calculation.addBindValue(revisionId.toString());
        if (!calculation.exec()) return fail(sqlError(QStringLiteral("无法读取中心计算配置"),calculation.lastError(),QStringLiteral("MODEL_CALCULATION_READ_FAILED")));
        if (calculation.next()) {
            project::CalculationConfiguration configuration;
            if (!project::decodeCalculationConfiguration(calculation.value(0).toByteArray(),&configuration)
                || configuration.projectId!=source.revision.projectId || configuration.revisionId!=source.revision.revisionId)
                return fail(simpleError(DbErrorCode::InvalidData,QStringLiteral("中心计算配置无效"),QStringLiteral("MODEL_CALCULATION_INVALID")));
            source.calculations=std::move(configuration);
        }
    }
    if (page && page->includeOriginalOrder) {
        bool matchingChannel=false;for(const auto &channel:source.channels)matchingChannel|=channel.channelId==page->channelId&&channel.nodeId==page->nodeId&&channel.protocolId==u"iec104";
        if(!matchingChannel)return fail(simpleError(DbErrorCode::Conflict,"采集通道节点已变化","SOURCE_ORDER_CHANNEL_CHANGED"));
        auto origins=orderSetup.value("generated").toObject().value("origins").toObject();
        QSqlQuery provenance(m_impl->database);
        provenance.prepare("SELECT point_id,CASE WHEN OCTET_LENGTH(origin_json)<=16384 THEN origin_json END FROM project_engineering_point_baselines WHERE revision_id=? AND JSON_UNQUOTE(JSON_EXTRACT(origin_json,'$.channelId'))=? ORDER BY point_id LIMIT 200001");
        provenance.addBindValue(revisionId.toString());provenance.addBindValue(page->channelId);
        if(!provenance.exec())return fail(sqlError("无法读取点表来源",provenance.lastError(),"SOURCE_ORDER_READ_FAILED"));
        int count=0;while(provenance.next()) {
            if(++count>200000)return fail(simpleError(DbErrorCode::CapacityExceeded,"点表来源超过预算","SOURCE_ORDER_LIMIT"));
            const auto doc=QJsonDocument::fromJson(provenance.value(1).toByteArray());const auto id=provenance.value(0).toString();
            if(!doc.isObject()||(origins.contains(id)&&origins.value(id)!=doc.object()))return fail(simpleError(DbErrorCode::InvalidData,"点表来源无效","SOURCE_ORDER_INVALID"));
            origins.insert(id,doc.object());
        }
        const auto order=project::engineeringOriginalOrder(orderSetup,origins,page->channelId);
        if(!order)return fail(simpleError(DbErrorCode::InvalidData,"原始点表顺序无法核验，请核对点表资料","SOURCE_ORDER_INVALID"));
        source.originalOrder=*order;
    }
    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        m_impl->database.rollback();
        return Result::failure(sqlError(QStringLiteral("无法结束草稿快照事务"),
            error, QStringLiteral("MODEL_SOURCE_COMMIT_FAILED")));
    }
    return Result::success(std::move(source));
}

DbResult<std::optional<project::RuntimeBundleArtifact>>
MySqlProjectRevisionRepository::runtimeBundle(QStringView revision,QStringView node)
{
    using R=DbResult<std::optional<project::RuntimeBundleArtifact>>;
    using namespace PowerComm::ForwardWire;
    const auto thread=m_impl->verifyThread();if(!thread)return R::failure(thread.error());
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    if(!id.matchView(revision).hasMatch()||!id.matchView(node).hasMatch())return R::failure(simpleError(DbErrorCode::InvalidData,"运行工件键无效","BUNDLE_KEY"));
    QSqlQuery isolation(m_impl->database);
    if(!isolation.exec("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ")||!m_impl->database.transaction())
        return R::failure(simpleError(DbErrorCode::Unavailable,"运行工件快照不可用","BUNDLE_BEGIN"));
    const auto fail=[&](DbErrorCode code,QString reason){m_impl->database.rollback();return R::failure(simpleError(code,"运行工件读取失败",reason));};
    QSqlQuery q(m_impl->database);
    q.prepare("SELECT project_id,source_row_version,row_version,CASE WHEN OCTET_LENGTH(plan_bytes)<=33554432 THEN plan_bytes END,plan_sha256,CASE WHEN OCTET_LENGTH(manifest_bytes)<=8388608 THEN manifest_bytes END,manifest_sha256 FROM project_runtime_bundles WHERE revision_id=? AND node_id=?");
    q.addBindValue(revision.toString());q.addBindValue(node.toString());
    if(!q.exec())return fail(DbErrorCode::Unavailable,"BUNDLE_READ");
    if(!q.next()){q.finish();m_impl->database.rollback();return R::success(std::nullopt);}
    const auto planBytes=q.value(3).toByteArray(),manifestBytes=q.value(5).toByteArray();
    const auto plan=decodeRuntimePartitionPlan(planBytes);const auto manifest=decodeRuntimeBundleManifest(manifestBytes);
    if(!plan||!manifest||runtimePartitionPlanDigest(*plan)!=q.value(4).toByteArray()
        ||QCryptographicHash::hash(manifestBytes,QCryptographicHash::Sha256).toHex()!=q.value(6).toByteArray()
        ||manifest->projectId!=q.value(0).toString()||manifest->sourceRowVersion!=q.value(1).toULongLong()
        ||manifest->revisionId!=revision||manifest->nodeId!=node||!q.value(2).toULongLong())
        return fail(DbErrorCode::InvalidData,"BUNDLE_HEADER_CORRUPT");
    project::RuntimeBundleArtifact artifact;artifact.bundle.manifest=*manifest;artifact.plan=*plan;artifact.rowVersion=q.value(2).toULongLong();q.finish();
    // One bounded block per query, in a single repeatable-read snapshot.
    for(qsizetype index=0;index<manifest->blocks.size();++index) {
        QSqlQuery block(m_impl->database);
        block.prepare("SELECT CASE WHEN OCTET_LENGTH(block_bytes)<=716800 THEN block_bytes END,block_sha256 FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=?");
        block.addBindValue(revision.toString());block.addBindValue(node.toString());block.addBindValue(index);
        if(!block.exec())return fail(DbErrorCode::Unavailable,"BUNDLE_BLOCK_READ");
        if(!block.next()||block.value(1).toByteArray()!=manifest->blocks[index].sha256)
            return fail(DbErrorCode::InvalidData,"BUNDLE_BLOCK_MISSING");
        artifact.bundle.blocks.append(block.value(0).toByteArray());
    }
    QSqlQuery count(m_impl->database);count.prepare("SELECT COUNT(*) FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=?");
    count.addBindValue(revision.toString());count.addBindValue(node.toString());
    if(!count.exec()||!count.next()||count.value(0).toLongLong()!=manifest->blocks.size())return fail(DbErrorCode::InvalidData,"BUNDLE_BLOCK_COUNT");count.finish();
    integration::forward_::FrameworkAppRuntimeModelBuilder builder;
    const auto decoded=builder.validatedBundlePlan(artifact.bundle);
    if(!decoded||encodeRuntimePartitionPlan(*decoded)!=planBytes)return fail(DbErrorCode::InvalidData,"BUNDLE_CONTENT_CORRUPT");
    if(!m_impl->database.commit())return fail(DbErrorCode::Unavailable,"BUNDLE_READ_COMMIT");
    return R::success(std::move(artifact));
}

DbResult<project::DraftArtifactVersions> MySqlProjectRevisionRepository::runtimeBundleVersions(
    QStringView project, QStringView revision, QStringView node, bool bundleAvailable)
{
    using R = DbResult<project::DraftArtifactVersions>;
    const auto thread = m_impl->verifyThread(); if (!thread) return R::failure(thread.error());
    QSqlQuery q(m_impl->database);
    q.prepare(QStringLiteral("SELECT r.row_version,b.row_version,b.source_row_version, "
        "IF(?, EXISTS(SELECT 1 FROM logical_points p JOIN project_channels c ON c.revision_id=p.revision_id "
        "WHERE p.revision_id=r.revision_id AND c.node_id=? AND c.enabled=1 AND c.protocol_id='iec104' "
        "AND c.channel_role IN ('acquisition','bidirectional') AND "
        "JSON_CONTAINS(p.iec104_inputs,JSON_OBJECT('channelId',c.channel_id,'enabled',CAST('true' AS JSON)))) "
        "OR EXISTS(SELECT 1 FROM project_channels c JOIN project_engineering_setups e ON e.revision_id=c.revision_id "
        "JOIN JSON_TABLE(CONVERT(e.setup_json USING utf8mb4), '$.sources[*]' COLUMNS("
        "channel_key VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$.channelId', "
        "mms_present INT EXISTS PATH '$.mms')) AS s ON s.channel_key=c.channel_id AND s.mms_present=1 "
        "WHERE c.revision_id=r.revision_id AND c.node_id=? AND c.enabled=1 AND c.protocol_id='iec61850'),0), "
        "EXISTS(SELECT 1 FROM project_forwarding_configs f WHERE f.revision_id=r.revision_id "
        "AND JSON_LENGTH(JSON_EXTRACT(CONVERT(f.configuration_json USING utf8mb4),'$.controlMappings'))>0) "
        "FROM project_revisions r LEFT JOIN project_runtime_bundles b ON b.revision_id=r.revision_id AND b.node_id=? "
        "WHERE r.project_id=? AND r.revision_id=? AND r.revision_status='draft'"));
    q.addBindValue(bundleAvailable); q.addBindValue(node.toString()); q.addBindValue(node.toString()); q.addBindValue(node.toString());
    q.addBindValue(project.toString()); q.addBindValue(revision.toString());
    if (!q.exec()) return R::failure(sqlError("工件版本读取失败",q.lastError(),"BUNDLE_VERSION_READ"));
    if (!q.next()) return R::failure(simpleError(DbErrorCode::NotFound,"草稿不存在","BUNDLE_DRAFT_NOT_FOUND"));
    project::DraftArtifactVersions v{project.toString(),revision.toString(),node.toString(),
        q.value(0).toULongLong(),q.value(1).toULongLong(),
        !q.value(1).isNull() && q.value(0).toULongLong()==q.value(2).toULongLong()};
    v.iec104ControlInventoryRequired=q.value(4).toBool();
    v.artifactFormat=(!q.value(1).isNull() || q.value(3).toBool() || v.iec104ControlInventoryRequired)
        ? "bundle_v1" : "legacy";
    return R::success(v);
}

DbResult<project::RuntimeBundleArtifact> MySqlProjectRevisionRepository::prepareRuntimeBundle(
    QStringView revision,quint64 expectedDraftVersion,QStringView node,quint64 expectedArtifactVersion,
    const equipment::ScopeAuthorization *actor, qsizetype pointsPerPartition)
{
    using R=DbResult<project::RuntimeBundleArtifact>;
    using namespace PowerComm::ForwardWire;
    const auto thread=m_impl->verifyThread();if(!thread)return R::failure(thread.error());
    if(!expectedDraftVersion||expectedArtifactVersion==std::numeric_limits<quint64>::max())
        return R::failure(simpleError(DbErrorCode::InvalidData,"运行工件版本无效","BUNDLE_VERSION"));
    const auto source=findById(revision);if(!source)return R::failure(source.error());
    if(!source.value()||source.value()->rowVersion!=expectedDraftVersion||source.value()->status!=project::ProjectRevisionStatus::Draft)
        return R::failure(simpleError(DbErrorCode::Conflict,"草稿已变化","BUNDLE_DRAFT_CAS"));
    if(!source.value()->forwardRuntimeModelJson.isEmpty())
        return R::failure(simpleError(DbErrorCode::Conflict,"修订不能混用分块与旧运行工件","BUNDLE_MIXED_FORMATS"));
    std::optional<RuntimePartitionPlan> previous;
    if(!source.value()->basedOnRevisionId.isEmpty()) {
        const auto base=runtimeBundle(source.value()->basedOnRevisionId,node);
        if(!base)return R::failure(base.error());if(base.value())previous=base.value()->plan;
    }
    // Repeated preparation of the same editable revision also retains membership.
    const auto existing=runtimeBundle(revision,node);if(!existing)return R::failure(existing.error());
    if(existing.value())previous=existing.value()->plan;
    integration::forward_::FrameworkAppRuntimeModelBuilder builder;
    project::DraftRuntimeModelService service(*this,builder);
    RuntimePartitionPlan plan;
    const auto built=service.buildRealtimeBundleForNode(revision,expectedDraftVersion,node,previous?&*previous:nullptr,pointsPerPartition,&plan);
    if(!built)return R::failure(built.error());
    const auto &m=built.value().manifest;const auto manifestBytes=encodeRuntimeBundleManifest(m),planBytes=encodeRuntimePartitionPlan(plan);
    if(!m_impl->database.transaction())return R::failure(simpleError(DbErrorCode::Unavailable,"工件保存事务不可用","BUNDLE_SAVE_BEGIN"));
    const auto fail=[&](DbError e){if(!m_impl->database.rollback())m_impl->database.close();return R::failure(std::move(e));};
    const auto reject=[&](DbErrorCode code,QString reason){return fail(simpleError(code,"运行工件未保存",reason));};
    QSqlQuery projectLock(m_impl->database);projectLock.prepare("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE");projectLock.addBindValue(m.projectId);
    if(!projectLock.exec()||!projectLock.next())return reject(DbErrorCode::Unavailable,"BUNDLE_PROJECT_LOCK");projectLock.finish();
    QSqlQuery lock(m_impl->database);lock.prepare("SELECT project_id,revision_status,row_version,forward_runtime_model IS NOT NULL FROM project_revisions WHERE revision_id=? FOR UPDATE");lock.addBindValue(revision.toString());
    if(!lock.exec()||!lock.next())return reject(DbErrorCode::Unavailable,"BUNDLE_REVISION_LOCK");
    if(lock.value(0).toString()!=m.projectId||lock.value(1).toString()!="draft"||lock.value(2).toULongLong()!=expectedDraftVersion)
        return reject(DbErrorCode::Conflict,"BUNDLE_DRAFT_CAS");
    if(lock.value(3).toBool())return reject(DbErrorCode::Conflict,"BUNDLE_MIXED_FORMATS");lock.finish();
    QSqlQuery tasks(m_impl->database);tasks.prepare("SELECT publication_id FROM project_publication_tasks WHERE project_id=? AND revision_id=? AND task_status IN ('preparing','prepared','activating','node_applied_pending_commit','actual_unknown') LIMIT 1 FOR UPDATE");
    tasks.addBindValue(m.projectId);tasks.addBindValue(m.revisionId);
    if(!tasks.exec())return reject(DbErrorCode::Unavailable,"BUNDLE_TASK_READ");
    if(tasks.next())return reject(DbErrorCode::Conflict,"BUNDLE_PUBLICATION_UNSETTLED");tasks.finish();
    QSqlQuery batches(m_impl->database);
    batches.prepare("SELECT batch_id FROM project_publication_batches WHERE project_id=? AND revision_id=? AND batch_status<>'ready' LIMIT 1 FOR UPDATE");
    batches.addBindValue(m.projectId);batches.addBindValue(m.revisionId);
    if(!batches.exec())return reject(DbErrorCode::Unavailable,"BUNDLE_BATCH_READ");
    if(batches.next())return reject(DbErrorCode::Conflict,"BUNDLE_PUBLICATION_UNSETTLED");batches.finish();
    QSqlQuery legacy(m_impl->database);legacy.prepare("SELECT node_id FROM project_node_runtime_artifacts WHERE revision_id=? LIMIT 1");legacy.addBindValue(m.revisionId);
    if(!legacy.exec())return reject(DbErrorCode::Unavailable,"BUNDLE_LEGACY_READ");
    if(legacy.next())return reject(DbErrorCode::Conflict,"BUNDLE_MIXED_FORMATS");legacy.finish();
    QSqlQuery control(m_impl->database);control.prepare("SELECT revision_id FROM project_control_targets WHERE revision_id=? LIMIT 1");control.addBindValue(m.revisionId);
    if(!control.exec())return reject(DbErrorCode::Unavailable,"BUNDLE_CONTROL_READ");
    if(control.next())return reject(DbErrorCode::InvalidData,"BUNDLE_CONTROL_UNSUPPORTED");control.finish();
    const auto equipment=validateEquipmentReferences(m_impl->database,m.projectId,m.revisionId);if(!equipment)return fail(equipment.error());
    const auto drawings = validateScreenPublication(m_impl->database, m.projectId, m.revisionId);
    if (!drawings) return fail(drawings.error());
    const auto controls=validateControlReferences(m_impl->database,m.projectId,m.revisionId);if(!controls)return fail(controls.error());
    if (actor) {
        const auto check = MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(
            m_impl->database, m.projectId, *actor, false, true);
        if (!check) return fail(check.error());
    }
    QSqlQuery row(m_impl->database);row.prepare("SELECT row_version FROM project_runtime_bundles WHERE revision_id=? AND node_id=? FOR UPDATE");row.addBindValue(m.revisionId);row.addBindValue(m.nodeId);
    if(!row.exec())return reject(DbErrorCode::Unavailable,"BUNDLE_CAS_READ");const auto version=row.next()?row.value(0).toULongLong():0;row.finish();
    if(version!=expectedArtifactVersion)return reject(DbErrorCode::Conflict,"BUNDLE_ARTIFACT_CAS");
    QSqlQuery header(m_impl->database);
    header.prepare(version?"UPDATE project_runtime_bundles SET project_id=?,source_row_version=?,row_version=?,plan_bytes=?,plan_sha256=?,manifest_bytes=?,manifest_sha256=?,updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND node_id=?"
        :"INSERT INTO project_runtime_bundles(project_id,source_row_version,row_version,plan_bytes,plan_sha256,manifest_bytes,manifest_sha256,revision_id,node_id,updated_at) VALUES(?,?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))");
    header.addBindValue(m.projectId);header.addBindValue(QString::number(expectedDraftVersion));header.addBindValue(QString::number(version+1));
    header.addBindValue(planBytes);header.addBindValue(m.planSha256);header.addBindValue(manifestBytes);header.addBindValue(QCryptographicHash::hash(manifestBytes,QCryptographicHash::Sha256).toHex());
    header.addBindValue(m.revisionId);header.addBindValue(m.nodeId);
    if(!header.exec())return fail(sqlError("工件清单保存失败",header.lastError(),"BUNDLE_HEADER_WRITE"));header.finish();
    QSqlQuery remove(m_impl->database);remove.prepare("DELETE FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=?");remove.addBindValue(m.revisionId);remove.addBindValue(m.nodeId);
    if(!remove.exec())return reject(DbErrorCode::Unavailable,"BUNDLE_BLOCK_REPLACE");remove.finish();
    for(qsizetype index=0;index<m.blocks.size();++index) {
        QSqlQuery block(m_impl->database);block.prepare("INSERT INTO project_runtime_bundle_blocks(revision_id,node_id,block_index,block_bytes,block_sha256) VALUES(?,?,?,?,?)");
        block.addBindValue(m.revisionId);block.addBindValue(m.nodeId);block.addBindValue(index);block.addBindValue(built.value().blocks[index]);block.addBindValue(m.blocks[index].sha256);
        if(!block.exec())return fail(sqlError("工件块保存失败",block.lastError(),"BUNDLE_BLOCK_WRITE"));
    }
    if (actor) {
        identity::audit::AuditEvent event;
        event.projectId=m.projectId; event.actorId=actor->actorUserId;
        event.action="project.artifact.prepare"; event.subjectType="project";
        event.subjectId=m.projectId; event.outcome="success"; event.occurredAtUtc=QDateTime::currentDateTimeUtc(); event.moduleId="project";
        event.context.configRevision=m.revisionId; event.context.sourceId="artifact.repository";
        event.context.sessionId=actor->sessionId; event.context.authzVersion=actor->authzVersion;
        event.context.reasonCode="RUNTIME_BUNDLE_PREPARED";
        const auto audit=appendAuditWithinTransaction(m_impl->database,event);
        if (!audit) return fail(audit.error());
        const auto check=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(
            m_impl->database,m.projectId,*actor,false,true);
        if (!check) return fail(check.error());
    }
    if(!m_impl->database.commit()) {
        // QMYSQL can report a lost COMMIT reply as a statement error as well
        // as a connection error. Retire the session and query the same
        // revision/node and artifact version before deciding whether to retry.
        m_impl->database.close();
        return R::failure(simpleError(DbErrorCode::CommitResultUnknown,"工件提交未知，按原修订和节点核查","BUNDLE_COMMIT_UNKNOWN"));
    }
    return R::success({built.value(),std::move(plan),version+1});
}

DbResult<std::optional<project::ProjectRevision>>
MySqlProjectRevisionRepository::findOne(QStringView column, QStringView value,
                                        bool latest)
{
    const auto thread = m_impl->verifyThread();
    if (!thread)
        return DbResult<std::optional<project::ProjectRevision>>::failure(
            thread.error());
    if ((column != QStringLiteral("revision_id")
         && column != QStringLiteral("project_id"))
        || value.isEmpty() || value.size() > 64) {
        return DbResult<std::optional<project::ProjectRevision>>::failure(
            simpleError(DbErrorCode::InvalidData,
                        QStringLiteral("工程修订查询参数无效"),
                        QStringLiteral("PROJECT_REVISION_QUERY_INVALID")));
    }
    QSqlQuery query(m_impl->database);
    query.prepare(kSelectRevision + QStringLiteral("WHERE %1=? ").arg(column)
                  + (latest
                         ? QStringLiteral("ORDER BY revision_number DESC LIMIT 1")
                         : QStringLiteral("LIMIT 1")));
    query.addBindValue(value.toString());
    if (!query.exec()) {
        return DbResult<std::optional<project::ProjectRevision>>::failure(
            sqlError(QStringLiteral("无法读取工程修订"), query.lastError(),
                     QStringLiteral("MYSQL_REVISION_READ_FAILED")));
    }
    if (!query.next()) {
        return DbResult<std::optional<project::ProjectRevision>>::success(
            std::nullopt);
    }
    auto decoded = decode(query);
    if (!decoded) {
        return DbResult<std::optional<project::ProjectRevision>>::failure(
            decoded.error());
    }
    return DbResult<std::optional<project::ProjectRevision>>::success(
        decoded.takeValue());
}

DbResult<project::ProjectRevision>
MySqlProjectRevisionRepository::updateDraftNote(
    QStringView revisionId, quint64 expectedRowVersion, QStringView changeNote)
{
    const auto thread = m_impl->verifyThread();
    if (!thread)
        return DbResult<project::ProjectRevision>::failure(thread.error());
    const QString note = changeNote.toString().trimmed();
    if (revisionId.isEmpty() || revisionId.size() > 64
        || expectedRowVersion == 0 || note.size() > 500) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::InvalidData, QStringLiteral("草稿修改参数无效"),
            QStringLiteral("PROJECT_REVISION_UPDATE_INVALID")));
    }
    if (!m_impl->database.transaction()) {
        return DbResult<project::ProjectRevision>::failure(sqlError(
            QStringLiteral("无法开始草稿更新事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_REVISION_UPDATE_BEGIN_FAILED")));
    }
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "UPDATE project_revisions SET change_note=?, "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND row_version=? AND revision_status='draft'"));
    query.addBindValue(note);
    query.addBindValue(revisionId.toString());
    query.addBindValue(QVariant::fromValue(expectedRowVersion));
    if (!query.exec()) {
        const DbError error = sqlError(
            QStringLiteral("无法修改草稿说明"), query.lastError(),
            QStringLiteral("MYSQL_REVISION_UPDATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(error);
    }
    if (query.numRowsAffected() != 1) {
        query.finish();
        m_impl->database.rollback();
        const auto existing = findById(revisionId);
        if (!existing)
            return DbResult<project::ProjectRevision>::failure(existing.error());
        return DbResult<project::ProjectRevision>::failure(simpleError(
            existing.value() ? DbErrorCode::Conflict : DbErrorCode::NotFound,
            existing.value() ? QStringLiteral("草稿已被修改或已发布")
                             : QStringLiteral("草稿不存在"),
            existing.value() ? QStringLiteral("PROJECT_REVISION_CONFLICT")
                             : QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    }
    query.finish();
    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        const bool unknown = error.type() == QSqlError::ConnectionError;
        if (!unknown)
            m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("草稿更新结果未知，请按 revisionId 查证")
                    : QStringLiteral("无法提交草稿更新事务"),
            QStringLiteral("MYSQL_REVISION_UPDATE_COMMIT_FAILED")));
    }
    const auto updated = findById(revisionId);
    if (!updated)
        return DbResult<project::ProjectRevision>::failure(updated.error());
    if (!updated.value()) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::CommitResultUnknown,
            QStringLiteral("草稿更新后无法确认结果"),
            QStringLiteral("MYSQL_REVISION_UPDATE_RESULT_UNKNOWN")));
    }
    return DbResult<project::ProjectRevision>::success(*updated.value());
}

DbResult<project::ProjectRevision>
MySqlProjectRevisionRepository::saveDraftForwardRuntimeModel(
    QStringView revisionId, quint64 expectedRowVersion, QByteArrayView modelJson)
{
    const auto thread = m_impl->verifyThread();
    if (!thread) return DbResult<project::ProjectRevision>::failure(thread.error());
    const QByteArray digest = QCryptographicHash::hash(
        modelJson.toByteArray(), QCryptographicHash::Sha256).toHex();
    if (revisionId.isEmpty() || revisionId.size() > 64
        || expectedRowVersion == 0
        || expectedRowVersion == std::numeric_limits<quint64>::max()
        || !project::validateForwardRuntimeModelArtifact(modelJson, digest)) {
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::InvalidData, QStringLiteral("运行工件参数无效"),
            QStringLiteral("FORWARD_RUNTIME_ARTIFACT_INVALID")));
    }
    if (!m_impl->database.transaction()) {
        return DbResult<project::ProjectRevision>::failure(sqlError(
            QStringLiteral("无法开始运行工件事务"), m_impl->database.lastError(),
            QStringLiteral("FORWARD_RUNTIME_BEGIN_FAILED")));
    }
    QSqlQuery update(m_impl->database);
    QSqlQuery source(m_impl->database);
    source.prepare(QStringLiteral("SELECT project_id,revision_status,row_version FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    source.addBindValue(revisionId.toString());
    if (!source.exec() || !source.next() || source.value(1).toString()!=QStringLiteral("draft")
        || source.value(2).toULongLong()!=expectedRowVersion) {
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(DbErrorCode::Conflict,
            QStringLiteral("草稿修订已变化或不可编辑"),QStringLiteral("FORWARD_RUNTIME_REVISION_CONFLICT")));
    }
    const auto projectId=source.value(0).toString();source.finish();
    QSqlQuery bundles(m_impl->database);bundles.prepare("SELECT node_id FROM project_runtime_bundles WHERE revision_id=? LIMIT 1");bundles.addBindValue(revisionId.toString());
    if(!bundles.exec()||bundles.next()) {m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(simpleError(DbErrorCode::Conflict,"修订不能混用分块与旧运行工件","FORWARD_RUNTIME_MIXED_FORMATS"));}bundles.finish();

    const auto forwardingArtifact=validateForwardingArtifact(m_impl->database,projectId,revisionId,{},modelJson);
    if (!forwardingArtifact) {m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(forwardingArtifact.error());}
    const auto controlReferences = validateControlReferences(m_impl->database,projectId,revisionId);
    if (!controlReferences) {m_impl->database.rollback();return DbResult<project::ProjectRevision>::failure(controlReferences.error());}
    update.prepare(QStringLiteral(
        "UPDATE project_revisions SET forward_runtime_model=?, "
        "forward_runtime_sha256=?, forward_runtime_source_row_version=?, "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND row_version=? AND revision_status='draft'"));
    update.addBindValue(modelJson.toByteArray());
    update.addBindValue(QString::fromLatin1(digest));
    update.addBindValue(QVariant::fromValue(expectedRowVersion + 1));
    update.addBindValue(revisionId.toString());
    update.addBindValue(QVariant::fromValue(expectedRowVersion));
    if (!update.exec()) {
        const DbError failure = sqlError(QStringLiteral("无法保存运行工件"),
                                         update.lastError(),
                                         QStringLiteral("FORWARD_RUNTIME_WRITE_FAILED"));
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(failure);
    }
    if (update.numRowsAffected() != 1) {
        update.finish();
        m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            DbErrorCode::Conflict, QStringLiteral("草稿修订已变化或不可编辑"),
            QStringLiteral("FORWARD_RUNTIME_REVISION_CONFLICT")));
    }
    update.finish();
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        const bool unknown = source.type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return DbResult<project::ProjectRevision>::failure(simpleError(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("运行工件提交结果未知，请按修订 ID 查证")
                    : QStringLiteral("无法提交运行工件事务"),
            QStringLiteral("FORWARD_RUNTIME_COMMIT_FAILED")));
    }
    const auto stored = findById(revisionId);
    if (!stored) return DbResult<project::ProjectRevision>::failure(stored.error());
    if (!stored.value()) return DbResult<project::ProjectRevision>::failure(simpleError(
        DbErrorCode::CommitResultUnknown, QStringLiteral("运行工件结果无法确认"),
        QStringLiteral("FORWARD_RUNTIME_RESULT_UNKNOWN")));
    return DbResult<project::ProjectRevision>::success(*stored.value());
}

}  // namespace powercommscada::persistence::mysql
