#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "../infrastructure/ForwardingArtifactPrivate.h"
#include "../infrastructure/ControlPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/Project.h"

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

const QString kSelectRevision = QStringLiteral(
    "SELECT revision_id, project_id, based_on_revision_id, revision_number, "
    "revision_status, change_note, row_version, created_at, updated_at, "
    "forward_runtime_model, forward_runtime_sha256, "
    "forward_runtime_source_row_version "
    "FROM project_revisions ");

constexpr qsizetype maximumModelChannels = 256;
constexpr qsizetype maximumModelPoints = 4096;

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
        || (draft.basedOnRevisionId.isEmpty() != (expectedBaseRowVersion == 0))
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
    QSqlQuery project(m_impl->database);
    project.prepare(QStringLiteral(
        "SELECT row_version FROM projects WHERE project_id=? FOR UPDATE"));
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
            "SELECT project_id, row_version FROM project_revisions "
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
            && base.value(0).toString() == draft.projectId;
        const quint64 actualBaseVersion = foundBase
            ? base.value(1).toULongLong() : 0;
        base.finish();
        if (!validBase) {
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(simpleError(
                DbErrorCode::InvalidData, QStringLiteral("基线修订不属于该工程"),
                QStringLiteral("PROJECT_REVISION_BASE_INVALID")));
        }
        if (actualBaseVersion != expectedBaseRowVersion) {
            m_impl->database.rollback();
            return DbResult<project::ProjectRevision>::failure(simpleError(
                DbErrorCode::Conflict, QStringLiteral("基线修订版本已变化"),
                QStringLiteral("PROJECT_REVISION_BASE_VERSION_CONFLICT")));
        }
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
            "history_policy, state_semantics) "
            "SELECT ?, point_id, point_type, point_name, unit, 1, "
            "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), iec104_inputs, history_policy, state_semantics "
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
        copyScreens.addBindValue(draft.basedOnRevisionId);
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
        copyEquipment.addBindValue(draft.basedOnRevisionId);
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
            if (!control::decodeControlTargetSet(controlTargets.value(0).toByteArray(),&set)
                || set.projectId != draft.projectId || set.revisionId != draft.basedOnRevisionId) {
                m_impl->database.rollback();
                return DbResult<project::ProjectRevision>::failure(simpleError(DbErrorCode::InvalidData,
                    QStringLiteral("基线控制目标无效"),QStringLiteral("MYSQL_REVISION_CONTROL_INVALID")));
            }
            controlTargets.finish(); set.revisionId = draft.revisionId;
            set.rowVersion = 1; set.revisionRowVersion = 1;
            for (auto &target : set.targets) target.configRevision = draft.revisionId;
            const auto bytes = control::encodeControlTargetSet(set);
            controlTargets.prepare(QStringLiteral("INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,1,?)"));
            controlTargets.addBindValue(draft.revisionId); controlTargets.addBindValue(bytes);
            if (bytes.isEmpty() || !controlTargets.exec()) {
                const auto failure = sqlError(QStringLiteral("无法继承基线控制目标"),controlTargets.lastError(),
                    QStringLiteral("MYSQL_REVISION_CONTROL_COPY_FAILED"));
                m_impl->database.rollback(); return DbResult<project::ProjectRevision>::failure(failure);
            }
        }
        controlTargets.finish();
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
    const auto stored = findById(draft.revisionId);
    if (!stored)
        return DbResult<project::ProjectRevision>::failure(stored.error());
    if (!stored.value()) {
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
    project::DraftRevisionPage page;
    page.projectId = projectId.toString();
    {
        QSqlQuery query(m_impl->database);
        query.prepare(QStringLiteral(
            "SELECT p.project_status, p.active_revision_id, p.row_version, "
            "r.project_id, r.revision_status FROM projects p "
            "LEFT JOIN project_revisions r ON r.revision_id=p.active_revision_id "
            "WHERE p.project_id=? LIMIT 1"));
        query.addBindValue(page.projectId);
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
                    || query.value(3).toString() != page.projectId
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
        QString statement = QStringLiteral(
            "SELECT revision_id, project_id, based_on_revision_id, revision_number, "
            "revision_status, change_note, row_version, created_at, updated_at "
            "FROM project_revisions WHERE project_id=? AND revision_status='draft' "
            "AND based_on_revision_id <=> NULLIF(?, '') ");
        if (beforeRevisionNumber) statement.append(QStringLiteral("AND revision_number<? "));
        statement.append(QStringLiteral("ORDER BY revision_number DESC LIMIT ?"));
        query.prepare(statement);
        query.addBindValue(page.projectId);
        query.addBindValue(page.activeRevisionId);
        if (beforeRevisionNumber) query.addBindValue(QVariant::fromValue(beforeRevisionNumber));
        query.addBindValue(limit + 1);
        if (!query.exec())
            return fail(sqlError(QStringLiteral("无法读取工程草稿列表"),
                query.lastError(), QStringLiteral("DRAFT_LIST_QUERY_FAILED")));
        quint64 previous = beforeRevisionNumber;
        while (query.next()) {
            project::ProjectRevision revision;
            revision.revisionId = query.value(0).toString();
            revision.projectId = query.value(1).toString();
            revision.basedOnRevisionId = query.value(2).toString();
            revision.revisionNumber = query.value(3).toULongLong();
            revision.changeNote = query.value(5).toString();
            revision.rowVersion = query.value(6).toULongLong();
            revision.createdAtUtc = utcDateTime(query.value(7));
            revision.updatedAtUtc = utcDateTime(query.value(8));
            if (query.value(4).toString() != QStringLiteral("draft")
                || revision.projectId != page.projectId
                || revision.basedOnRevisionId != page.activeRevisionId
                || (previous && revision.revisionNumber >= previous)
                || !revision.createdAtUtc.isValid() || !revision.updatedAtUtc.isValid()
                || !project::validateProjectRevision(revision)
                || page.drafts.size() >= limit + 1)
                return fail(simpleError(DbErrorCode::InvalidData,
                    QStringLiteral("工程草稿列表记录无效"),
                    QStringLiteral("DRAFT_LIST_RECORD_INVALID")));
            previous = revision.revisionNumber;
            page.drafts.append({revision.projectId, revision.revisionId,
                revision.basedOnRevisionId, revision.revisionNumber, revision.rowVersion,
                revision.changeNote, revision.updatedAtUtc});
        }
    }
    if (page.drafts.size() > limit) {
        page.drafts.removeLast();
        page.nextBeforeRevisionNumber = page.drafts.last().revisionNumber;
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
    using Result = DbResult<project::DraftRuntimeModelSource>;
    const auto thread = m_impl->verifyThread();
    if (!thread) return Result::failure(thread.error());
    if (revisionId.isEmpty() || revisionId.size() > 64)
        return Result::failure(simpleError(DbErrorCode::InvalidData,
            QStringLiteral("草稿修订查询参数无效"),
            QStringLiteral("MODEL_SOURCE_QUERY_INVALID")));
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
            if (source.channels.size() >= maximumModelChannels)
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
    {
        QSqlQuery points(m_impl->database);
        points.prepare(QStringLiteral(
            "SELECT point_id, point_type, point_name, unit, row_version, "
            "created_at, updated_at, iec104_inputs, history_policy, CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END, OCTET_LENGTH(state_semantics) FROM logical_points "
            "WHERE revision_id=? ORDER BY point_id LIMIT 4097"));
        points.addBindValue(revisionId.toString());
        if (!points.exec())
            return fail(sqlError(QStringLiteral("无法读取草稿逻辑点"),
                points.lastError(), QStringLiteral("MODEL_SOURCE_POINT_READ_FAILED")));
        while (points.next()) {
            if (source.points.size() >= maximumModelPoints)
                return fail(simpleError(DbErrorCode::CapacityExceeded,
                    QStringLiteral("草稿逻辑点超过运行模型生成上限"),
                    QStringLiteral("MODEL_SOURCE_POINT_LIMIT")));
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
            source.points.append(std::move(point));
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
    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        m_impl->database.rollback();
        return Result::failure(sqlError(QStringLiteral("无法结束草稿快照事务"),
            error, QStringLiteral("MODEL_SOURCE_COMMIT_FAILED")));
    }
    return Result::success(std::move(source));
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
