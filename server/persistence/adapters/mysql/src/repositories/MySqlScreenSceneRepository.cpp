#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/equipment/EquipmentDirectory.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QCryptographicHash>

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
const QString selectScene = QStringLiteral(
    "SELECT r.project_id, s.revision_id, s.screen_id, s.row_version, s.scene_json "
    "FROM project_screen_scenes s JOIN project_revisions r ON r.revision_id=s.revision_id ");

DbResult<screens::ScreenSceneRecord> readScene(QSqlQuery &query)
{
    screens::ScreenSceneRecord record{query.value(0).toString(), query.value(1).toString(),
        query.value(2).toString(), query.value(3).toULongLong(), query.value(4).toByteArray()};
    if (!screens::validateScreenSceneRecord(record))
        return DbResult<screens::ScreenSceneRecord>::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库画面记录校验失败"), QStringLiteral("MYSQL_SCREEN_RECORD_INVALID")));
    return DbResult<screens::ScreenSceneRecord>::success(std::move(record));
}
}

class MySqlScreenSceneRepository::Impl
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

MySqlScreenSceneRepository::MySqlScreenSceneRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
MySqlScreenSceneRepository::~MySqlScreenSceneRepository() = default;

DbResult<std::unique_ptr<MySqlScreenSceneRepository>> MySqlScreenSceneRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlScreenSceneRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0 || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("MySQL 画面仓储连接参数不完整"),
            QStringLiteral("MYSQL_SCREEN_CONFIG_INCOMPLETE")));
    const auto name = QStringLiteral("powercommscada-screen-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 画面仓储"),
            impl->database.lastError(), QStringLiteral("MYSQL_SCREEN_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置画面仓储 UTC 时区"),
            timezone.lastError(), QStringLiteral("MYSQL_SCREEN_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlScreenSceneRepository>(new MySqlScreenSceneRepository(std::move(impl))));
}

DbResult<std::optional<screens::ScreenSceneRecord>> MySqlScreenSceneRepository::find(
    QStringView projectId, QStringView revisionId, QStringView screenId)
{
    using Result = DbResult<std::optional<screens::ScreenSceneRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-screen-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!screens::isScreenIdentifier(projectId) || !screens::isScreenIdentifier(revisionId)
        || !screens::isScreenIdentifier(screenId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面查询标识无效"), QStringLiteral("SCREEN_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectScene + QStringLiteral("WHERE r.project_id=? AND s.revision_id=? AND s.screen_id=? LIMIT 1"));
    query.addBindValue(projectId.toString());
    query.addBindValue(revisionId.toString());
    query.addBindValue(screenId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取画面"), query.lastError(), QStringLiteral("MYSQL_SCREEN_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readScene(query);
    if (!record) return Result::failure(record.error());
    return Result::success(record.takeValue());
}

DbResult<QList<screens::ScreenSceneRecord>> MySqlScreenSceneRepository::list(
    QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<QList<screens::ScreenSceneRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-screen-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!screens::isScreenIdentifier(projectId) || !screens::isScreenIdentifier(revisionId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面列表标识无效"), QStringLiteral("SCREEN_LIST_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectScene + QStringLiteral("WHERE r.project_id=? AND s.revision_id=? ORDER BY s.screen_id LIMIT 101"));
    query.addBindValue(projectId.toString());
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取画面列表"), query.lastError(), QStringLiteral("MYSQL_SCREEN_LIST_FAILED")));
    QList<screens::ScreenSceneRecord> records;
    qsizetype totalBytes = 0;
    while (query.next()) {
        if (records.size() >= screens::MaximumRevisionScreens)
            return Result::failure(error(DbErrorCode::CapacityExceeded, QStringLiteral("工程修订超过 100 张画面上限"), QStringLiteral("SCREEN_LIST_LIMIT")));
        auto record = readScene(query);
        if (!record) return Result::failure(record.error());
        totalBytes += record.value().sceneJson.size();
        if (totalBytes > screens::MaximumScreenListBytes)
            return Result::failure(error(DbErrorCode::CapacityExceeded,
                QStringLiteral("画面列表超过 16 MiB 读取上限"), QStringLiteral("SCREEN_LIST_BYTES_LIMIT")));
        records.append(record.takeValue());
    }
    return Result::success(std::move(records));
}

DbResult<screens::ScreenSaveResult> MySqlScreenSceneRepository::saveDraft(
    const screens::ScreenSceneRecord &candidate, quint64 expectedScreenRowVersion,
    quint64 expectedRevisionRowVersion, std::function<bool()> authorize)
{ return saveDraftInternal(candidate, expectedScreenRowVersion, expectedRevisionRowVersion, std::move(authorize), true, {}); }

DbResult<screens::ScreenSaveResult> MySqlScreenSceneRepository::saveDraftInternal(
    const screens::ScreenSceneRecord &candidate, quint64 expectedScreenRowVersion,
    quint64 expectedRevisionRowVersion, std::function<bool()> authorize, bool ownTransaction, const QSet<QString> &batchIds)
{
    using Result = DbResult<screens::ScreenSaveResult>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-screen-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!screens::validateScreenSceneRecord(candidate) || !expectedRevisionRowVersion
        || expectedRevisionRowVersion == std::numeric_limits<quint64>::max()
        || expectedScreenRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面或并发版本参数无效"), QStringLiteral("SCREEN_SAVE_INVALID")));
    QJsonObject scene;
    if (!screens::decodeScreenScene(candidate.sceneJson, &scene))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("画面内容无效"), QStringLiteral("SCREEN_SAVE_INVALID")));
    if (ownTransaction && !m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始画面事务"), m_impl->database.lastError(), QStringLiteral("MYSQL_SCREEN_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    // Lock in project -> revision order, as draft creation and publication do.
    QSqlQuery project(m_impl->database);
    project.prepare(QStringLiteral("SELECT active_revision_id, project_status FROM projects WHERE project_id=? FOR UPDATE"));
    project.addBindValue(candidate.projectId);
    if (!project.exec()) return fail(sqlError(QStringLiteral("无法锁定画面工程"), project.lastError(), QStringLiteral("MYSQL_SCREEN_PROJECT_LOCK_FAILED")));
    if (!project.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程不存在"), QStringLiteral("PROJECT_NOT_FOUND")));
    const auto activeRevision = project.value(0).toString();
    const auto projectStatus = project.value(1).toString();
    if (projectStatus != QStringLiteral("active") && projectStatus != QStringLiteral("pending_activation"))
        return fail(error(DbErrorCode::Conflict, QStringLiteral("工程已停用，不能保存画面草稿"), QStringLiteral("SCREEN_PROJECT_UNAVAILABLE")));
    project.finish();
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral("SELECT project_id, based_on_revision_id, revision_status, row_version FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(candidate.revisionId);
    if (!revision.exec()) return fail(sqlError(QStringLiteral("无法锁定画面草稿"), revision.lastError(), QStringLiteral("MYSQL_SCREEN_REVISION_LOCK_FAILED")));
    if (!revision.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程修订不存在"), QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != candidate.projectId)
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("画面修订不属于该工程"), QStringLiteral("SCREEN_PROJECT_MISMATCH")));
    if (revision.value(2).toString() != QStringLiteral("draft")
        || revision.value(1).toString() != activeRevision
        || revision.value(3).toULongLong() != expectedRevisionRowVersion)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("修订已变化、不是当前基线草稿或已经发布"), QStringLiteral("SCREEN_REVISION_CONFLICT")));
    revision.finish();
    bool equipmentReferences=scene.contains("cadBackground");
    for(const auto &v:scene.value("elements").toArray())equipmentReferences|=v.toObject().contains("equipmentId");
    if(equipmentReferences){
        QSqlQuery query(m_impl->database);query.prepare(QStringLiteral("SELECT directory_json FROM project_equipment_directories WHERE revision_id=?"));query.addBindValue(candidate.revisionId);
        if(!query.exec())return fail(sqlError(QStringLiteral("无法核对定位设备目录"),query.lastError(),QStringLiteral("MYSQL_SCREEN_EQUIPMENT_READ_FAILED")));
        equipment::EquipmentDirectory directory;QString validation;
        if(!query.next()||!equipment::decodeEquipmentDirectory(query.value(0).toByteArray(),&directory)
            ||!screens::validateScreenEquipmentReferences(scene,directory,&validation))
            return fail(error(DbErrorCode::InvalidData,validation.isEmpty()?QStringLiteral("定位设备目录不存在"):validation,QStringLiteral("SCREEN_EQUIPMENT_REFERENCE_INVALID")));
    }
    // The same revision lock serializes all existing point/channel draft edits.
    // Check source references again inside this transaction, independent of API checks.
    for (const auto &reference : screens::screenPointReferences(scene)) {
        QSqlQuery point(m_impl->database);
        point.prepare(QStringLiteral(
            "SELECT p.point_type FROM logical_points p JOIN project_channels c "
            "ON c.revision_id=p.revision_id AND c.node_id=? "
            "WHERE p.revision_id=? AND p.point_id=? AND "
            "JSON_CONTAINS(p.iec104_inputs, JSON_OBJECT('channelId', c.channel_id))=1 LIMIT 1"));
        point.addBindValue(reference.nodeId);
        point.addBindValue(candidate.revisionId);
        point.addBindValue(reference.pointId);
        if (!point.exec()) return fail(sqlError(QStringLiteral("无法检查画面点位引用"), point.lastError(), QStringLiteral("MYSQL_SCREEN_POINT_CHECK_FAILED")));
        if (!point.next()) return fail(error(DbErrorCode::InvalidData, QStringLiteral("画面点位不存在或节点来源绑定不一致"), QStringLiteral("SCREEN_POINT_REFERENCE_INVALID")));
        QString bindingError;
        if(!screens::validateCollectorPointType(scene,reference.pointId,reference.nodeId,point.value(0).toString(),&bindingError))return fail(error(DbErrorCode::InvalidData,bindingError,QStringLiteral("SCREEN_POINT_TYPE_INVALID")));
    }
    for (const auto &value : scene.value("elements").toArray()) {
        const auto link = value.toObject().value("linkScreenId").toString();
        if (link.isEmpty() || link == candidate.screenId || batchIds.contains(link)) continue;
        QSqlQuery target(m_impl->database);
        target.prepare(QStringLiteral("SELECT 1 FROM project_screen_scenes WHERE revision_id=? AND screen_id=? LIMIT 1"));
        target.addBindValue(candidate.revisionId);
        target.addBindValue(link);
        if (!target.exec()) return fail(sqlError(QStringLiteral("无法检查画面跳转目标"), target.lastError(), QStringLiteral("MYSQL_SCREEN_LINK_CHECK_FAILED")));
        if (!target.next()) return fail(error(DbErrorCode::InvalidData, QStringLiteral("画面跳转目标不存在"), QStringLiteral("SCREEN_LINK_REFERENCE_INVALID")));
    }
    const auto canonical = QJsonDocument(scene).toJson(QJsonDocument::Compact);
    QSqlQuery count(m_impl->database);
    count.prepare(QStringLiteral("SELECT COUNT(*),COALESCE(SUM(OCTET_LENGTH(scene_json)),0),COALESCE(MAX(CASE WHEN screen_id=? THEN OCTET_LENGTH(scene_json) ELSE 0 END),0) FROM project_screen_scenes WHERE revision_id=?"));
    count.addBindValue(candidate.screenId);count.addBindValue(candidate.revisionId);
    if(!count.exec()||!count.next())return fail(sqlError(QStringLiteral("无法检查画面容量"),count.lastError(),QStringLiteral("MYSQL_SCREEN_COUNT_FAILED")));
    if((!expectedScreenRowVersion&&count.value(0).toULongLong()>=quint64(screens::MaximumRevisionScreens))
        ||count.value(1).toULongLong()-count.value(2).toULongLong()+quint64(canonical.size())>quint64(screens::MaximumScreenListBytes))
        return fail(error(DbErrorCode::CapacityExceeded,QStringLiteral("全部画面内容超过数量或 16 MiB 总容量预算"),QStringLiteral("SCREEN_TOTAL_LIMIT")));
    count.finish();
    QSqlQuery write(m_impl->database);
    if (!expectedScreenRowVersion) {
        write.prepare(QStringLiteral("INSERT INTO project_screen_scenes (revision_id, screen_id, row_version, scene_json) VALUES (?, ?, 1, ?)"));
        write.addBindValue(candidate.revisionId);
        write.addBindValue(candidate.screenId);
        write.addBindValue(canonical);
    } else {
        write.prepare(QStringLiteral("UPDATE project_screen_scenes SET row_version=row_version+1, scene_json=? WHERE revision_id=? AND screen_id=? AND row_version=?"));
        write.addBindValue(canonical);
        write.addBindValue(candidate.revisionId);
        write.addBindValue(candidate.screenId);
        write.addBindValue(QVariant::fromValue(expectedScreenRowVersion));
    }
    if (!write.exec()) return fail(sqlError(QStringLiteral("无法保存画面"), write.lastError(), QStringLiteral("MYSQL_SCREEN_WRITE_FAILED")));
    if (write.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("画面已被修改或不存在"), QStringLiteral("SCREEN_ROW_VERSION_CONFLICT")));
    write.finish();
    QSqlQuery bump(m_impl->database);
    bump.prepare(QStringLiteral("UPDATE project_revisions SET row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND row_version=? AND revision_status='draft'"));
    bump.addBindValue(candidate.revisionId);
    bump.addBindValue(QVariant::fromValue(expectedRevisionRowVersion));
    if (!bump.exec()) return fail(sqlError(QStringLiteral("无法更新画面草稿版本"), bump.lastError(), QStringLiteral("MYSQL_SCREEN_REVISION_BUMP_FAILED")));
    if (bump.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("草稿版本已变化"), QStringLiteral("SCREEN_REVISION_CONFLICT")));
    bump.finish();
    if(authorize&&!authorize())return fail(error(DbErrorCode::PermissionDenied,QStringLiteral("画面提交前当前授权已失效"),QStringLiteral("SCREEN_SAVE_AUTHORIZATION_CHANGED")));
    if (ownTransaction && !m_impl->database.commit()) {
        const auto source = m_impl->database.lastError();
        const bool unknown = source.type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return Result::failure(error(unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("画面提交结果未知，请按工程、修订和画面 ID 查证") : QStringLiteral("无法提交画面事务"),
            QStringLiteral("MYSQL_SCREEN_COMMIT_FAILED")));
    }
    screens::ScreenSceneRecord saved = candidate;
    saved.sceneJson = canonical;
    saved.rowVersion = expectedScreenRowVersion + 1;
    return Result::success({std::move(saved), expectedRevisionRowVersion + 1});
}

DbResult<std::optional<screens::ScreenBatchOperation>> MySqlScreenSceneRepository::batchOperation(QStringView projectId, QStringView operationId)
{
    using R=DbResult<std::optional<screens::ScreenBatchOperation>>;
    const auto thread=m_impl->owner.verifyAccess(u"mysql-screen-repository");if(!thread)return R::failure(thread.error());
    if(!screens::isScreenIdentifier(projectId)||!screens::isScreenIdentifier(operationId))return R::failure(error(DbErrorCode::InvalidData,"批次标识无效","SCREEN_BATCH_INVALID"));
    QSqlQuery q(m_impl->database);q.prepare("SELECT actor_user_id,request_sha256,result_json FROM project_screen_operations WHERE project_id=? AND operation_id=?");q.addBindValue(projectId.toString());q.addBindValue(operationId.toString());
    if(!q.exec())return R::failure(sqlError("无法查询画面批次",q.lastError(),"SCREEN_BATCH_READ_FAILED"));
    if(!q.next())return R::success(std::nullopt);
    const auto result=QJsonDocument::fromJson(q.value(2).toByteArray()).object();
    if(result["projectId"]!=projectId.toString()||result["operationId"]!=operationId.toString()||result["schemaVersion"]!=QJsonValue(1)||!result["screens"].isArray())return R::failure(error(DbErrorCode::InvalidData,"画面批次记录无效","SCREEN_BATCH_RECORD_INVALID"));
    return R::success(screens::ScreenBatchOperation{q.value(0).toString(),q.value(1).toString(),result});
}
DbResult<screens::ScreenBatchOperation> MySqlScreenSceneRepository::saveBatch(const screens::ScreenBatchRequest &request, std::function<bool()> authorize)
{
    using R=DbResult<screens::ScreenBatchOperation>;
    const auto thread=m_impl->owner.verifyAccess(u"mysql-screen-repository");if(!thread)return R::failure(thread.error());
    if(!screens::isScreenIdentifier(request.projectId)||!screens::isScreenIdentifier(request.revisionId)||!screens::isScreenIdentifier(request.operationId)||request.actorUserId.isEmpty()
        ||request.screens.isEmpty()||request.screens.size()>16||!request.expectedRevisionRowVersion||request.expectedRevisionRowVersion>std::numeric_limits<quint64>::max()-16)
        return R::failure(error(DbErrorCode::InvalidData,"画面批次无效","SCREEN_BATCH_INVALID"));
    QSet<QString> ids;QJsonArray inputs;qsizetype bytes=0;
    for(const auto &entry:request.screens){
        const auto &r=entry.screen;bytes+=r.sceneJson.size();
        if(r.projectId!=request.projectId||r.revisionId!=request.revisionId||ids.contains(r.screenId)||!screens::validateScreenSceneRecord(r)||bytes>8*1024*1024)
            return R::failure(error(DbErrorCode::InvalidData,"画面批次内容无效或超限","SCREEN_BATCH_INVALID"));
        ids.insert(r.screenId);inputs.append(QJsonObject{{"scene",QJsonDocument::fromJson(r.sceneJson).object()},{"expectedScreenRowVersion",QString::number(entry.expectedRowVersion)}});
    }
    const auto hash=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonObject{{"projectId",request.projectId},{"revisionId",request.revisionId},{"expectedRevisionRowVersion",QString::number(request.expectedRevisionRowVersion)},{"screens",inputs}}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
    auto &db=m_impl->database;if(!db.transaction())return R::failure(sqlError("无法开始画面批次",db.lastError(),"SCREEN_BATCH_BEGIN_FAILED"));
    const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    QSqlQuery lock(db);lock.prepare("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE");lock.addBindValue(request.projectId);
    if(!lock.exec())return fail(sqlError("无法锁定画面工程",lock.lastError(),"SCREEN_BATCH_LOCK_FAILED"));
    if(!lock.next())return fail(error(DbErrorCode::NotFound,"工程不存在","SCREEN_BATCH_PROJECT_MISSING"));lock.finish();
    const auto old=batchOperation(request.projectId,request.operationId);if(!old)return fail(old.error());
    if(old.value()){
        if(old.value()->actorUserId!=request.actorUserId||old.value()->requestSha256!=hash)return fail(error(DbErrorCode::Conflict,"操作号已用于其他内容","SCREEN_BATCH_OPERATION_CONFLICT"));
        if(authorize&&!authorize())return fail(error(DbErrorCode::PermissionDenied,"当前授权已失效","SCREEN_BATCH_DENIED"));db.rollback();return R::success(*old.value());
    }
    quint64 version=request.expectedRevisionRowVersion;QJsonArray summaries;
    for(const auto &entry:request.screens){const auto saved=saveDraftInternal(entry.screen,entry.expectedRowVersion,version,authorize,false,ids);if(!saved)return fail(saved.error());version=saved.value().revisionRowVersion;
        summaries.append(QJsonObject{{"screenId",entry.screen.screenId},{"rowVersion",QString::number(saved.value().screen.rowVersion)}});}
    QJsonObject result{{"schemaVersion",1},{"projectId",request.projectId},{"revisionId",request.revisionId},{"operationId",request.operationId},{"revisionRowVersion",QString::number(version)},{"screens",summaries}};
    QSqlQuery q(db);q.prepare("INSERT INTO project_screen_operations(project_id,operation_id,revision_id,actor_user_id,request_sha256,result_json) VALUES(?,?,?,?,?,?)");
    for(const auto &v:QStringList{request.projectId,request.operationId,request.revisionId,request.actorUserId,hash})q.addBindValue(v);q.addBindValue(QJsonDocument(result).toJson(QJsonDocument::Compact));
    if(!q.exec())return fail(sqlError("无法保存画面批次结果",q.lastError(),"SCREEN_BATCH_RECEIPT_FAILED"));q.finish();
    if(authorize&&!authorize())return fail(error(DbErrorCode::PermissionDenied,"当前授权已失效","SCREEN_BATCH_DENIED"));
    if(!db.commit()){db.close();return R::failure(error(DbErrorCode::CommitResultUnknown,"画面批次结果未知，请查询原操作号","SCREEN_BATCH_COMMIT_UNKNOWN"));}
    return R::success({request.actorUserId,hash,result});
}

}  // namespace powercommscada::persistence::mysql
