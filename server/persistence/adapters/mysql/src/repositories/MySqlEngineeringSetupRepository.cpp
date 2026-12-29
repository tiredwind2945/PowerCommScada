#include "../infrastructure/PointAddressOrderPrivate.h"
#include "../infrastructure/ControlConfigurationStorage.h"
#include "../infrastructure/AlarmRuleStoragePrivate.h"
#include "../infrastructure/AuxiliaryDefaultAlarmsPrivate.h"
#include "powercommscada/project/EngineeringReview.h"
#include "powercommscada/project/EngineeringPointBaseline.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/ForwardConfigurationImport.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/control/Control.h"
#include <QElapsedTimer>
#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <limits>
#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace {
using namespace project;
struct Failure {DbError error;};
[[noreturn]] void reject(DbErrorCode code,QString message,QString diagnostic) {throw Failure{{code,std::move(message),std::move(diagnostic),false}};}
DbError sqlError(const QSqlError &source,bool commit=false) {
    const auto native=source.nativeErrorCode();const int n=native.toInt();
    const bool lost=source.type()==QSqlError::ConnectionError||n==2006||n==2013||n==2055;
    const auto code=commit&&lost?DbErrorCode::CommitResultUnknown:n==1062?DbErrorCode::Conflict:
        n==1205||n==1213?DbErrorCode::Timeout:lost?DbErrorCode::Unavailable:DbErrorCode::Internal;
    return {code,commit&&lost?QStringLiteral("提交结果未知，请按操作 ID 查证，不要重复生成"):QStringLiteral("工程存储操作未完成"),
        native.isEmpty()?QStringLiteral("ENGINEERING_SQL_ERROR"):QStringLiteral("QMYSQL:")+native,n==1205||n==1213};
}
QDateTime utc(const QVariant &value){auto result=value.toDateTime();result.setTimeZone(QTimeZone::UTC);return result;}
void authorize(const EngineeringWriteContext &context) {
    if(!context.authorize||!context.authorize())reject(DbErrorCode::PermissionDenied,QStringLiteral("当前会话已无此工程的操作权限"),QStringLiteral("ENGINEERING_AUTHORIZATION_CHANGED"));
}
void validateContext(const EngineeringWriteContext &context) {
    if(!equipment::isEquipmentIdentifier(context.operationId)||!equipment::isEquipmentIdentifier(context.actorUserId)
        ||context.requestSha256.size()!=64||QByteArray::fromHex(context.requestSha256).toHex()!=context.requestSha256)
        reject(DbErrorCode::InvalidData,QStringLiteral("操作身份或摘要无效"),QStringLiteral("ENGINEERING_WRITE_INVALID"));
    authorize(context);
}
struct Transaction {
    QSqlDatabase &db;bool open=true;
    explicit Transaction(QSqlDatabase &database):db(database){if(!db.transaction())throw Failure{sqlError(db.lastError())};}
    ~Transaction(){if(open&&!db.rollback())db.close();}
    void commit(){if(!db.commit()){const auto error=sqlError(db.lastError(),true);if(error.code==DbErrorCode::CommitResultUnknown)open=false;throw Failure{error};}open=false;}
};
}

class MySqlEngineeringSetupRepository::Impl {
public:
    ThreadBoundResource owner;QString connectionName;QSqlDatabase db;
    explicit Impl(QString name):connectionName(std::move(name)){}
    ~Impl(){db.close();db=QSqlDatabase();removeMySqlDatabase(connectionName);}
    void thread(){const auto verified=owner.verifyAccess(QStringLiteral("mysql-engineering"));if(!verified)throw Failure{verified.error()};}
    QSqlQuery query(QString statement,const QList<QVariant> &values={}) {
        const bool trace=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_TRACE_ENGINEERING_SQL")==1;
        const auto stage=statement.startsWith("INSERT INTO project_engineering_setups")?"setup":
            statement.startsWith("SELECT row_version,setup_json FROM project_engineering_setups")?"read_setup":
            statement.startsWith("INSERT INTO logical_points")?"points":
            statement.startsWith("INSERT INTO project_channels")?"channels":
            statement.startsWith("INSERT INTO project_equipment_directories")?"directory":
            statement.startsWith("UPDATE project_revisions")?"revision":
            statement.startsWith("INSERT INTO project_engineering_operations")?"receipt":"other";
        QElapsedTimer elapsed;if(trace)elapsed.start();
        const auto bytes=trace&&QByteArray(stage)=="setup"&&values.size()==3?values.at(2).toByteArray().size():0;
        QSqlQuery q(db);q.prepare(std::move(statement));for(const auto &value:values)q.addBindValue(value);
        if(!q.exec()) {if(trace)qWarning("ENGINEERING_SQL_TRACE stage=%s elapsed_ms=%lld bytes=%lld native=%s",stage,static_cast<long long>(elapsed.elapsed()),static_cast<long long>(bytes),qPrintable(q.lastError().nativeErrorCode()));throw Failure{sqlError(q.lastError())};}
        if(trace&&QByteArray(stage)=="setup")qWarning("ENGINEERING_SQL_TRACE stage=setup elapsed_ms=%lld bytes=%lld",static_cast<long long>(elapsed.elapsed()),static_cast<long long>(bytes));
        return q;
    }
    Project projectRecord(QStringView id,bool lock=false) {
        auto q=query(QStringLiteral("SELECT project_id,name,project_status,active_revision_id,row_version,created_at,updated_at FROM projects WHERE project_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{id.toString()});
        if(!q.next())reject(DbErrorCode::NotFound,QStringLiteral("工程不存在"),QStringLiteral("ENGINEERING_PROJECT_NOT_FOUND"));
        Project p;p.projectId=q.value(0).toString();p.name=q.value(1).toString();p.activeRevisionId=q.value(3).toString();p.rowVersion=q.value(4).toULongLong();p.createdAtUtc=utc(q.value(5));p.updatedAtUtc=utc(q.value(6));
        if(!parseProjectStatus(q.value(2).toString(),&p.status)||!validateProject(p))reject(DbErrorCode::InvalidData,QStringLiteral("工程记录无法核验"),QStringLiteral("ENGINEERING_PROJECT_INVALID"));return p;
    }
    ProjectRevision revisionRecord(QStringView projectId,QStringView id,bool lock=false) {
        auto q=query(QStringLiteral("SELECT revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at FROM project_revisions WHERE project_id=? AND revision_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{projectId.toString(),id.toString()});
        if(!q.next())reject(DbErrorCode::NotFound,QStringLiteral("草稿不存在"),QStringLiteral("ENGINEERING_REVISION_NOT_FOUND"));
        ProjectRevision r;r.revisionId=q.value(0).toString();r.projectId=q.value(1).toString();r.basedOnRevisionId=q.value(2).toString();r.revisionNumber=q.value(3).toULongLong();r.changeNote=q.value(5).toString();r.rowVersion=q.value(6).toULongLong();r.createdAtUtc=utc(q.value(7));r.updatedAtUtc=utc(q.value(8));
        if(!parseProjectRevisionStatus(q.value(4).toString(),&r.status)||!validateProjectRevision(r))reject(DbErrorCode::InvalidData,QStringLiteral("工程修订无法核验"),QStringLiteral("ENGINEERING_REVISION_INVALID"));return r;
    }
    EngineeringSetupRecord setupRecord(QStringView projectId,QStringView revisionId,bool lock=false) {
        EngineeringSetupRecord r{projectId.toString(),revisionId.toString(),0,{}};
        auto q=query(QStringLiteral("SELECT row_version,setup_json FROM project_engineering_setups WHERE revision_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{revisionId.toString()});
        if(q.next()){r.rowVersion=q.value(0).toULongLong();r.setupJson=q.value(1).toByteArray();if(!engineeringSetupReadProjection(r))reject(DbErrorCode::InvalidData,QStringLiteral("工程输入记录无法核验"),QStringLiteral("ENGINEERING_SETUP_INVALID"));}return r;
    }
    std::optional<EngineeringOperationRecord> operationRecord(QStringView projectId,QStringView operationId) {
        auto q=query(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at FROM project_engineering_operations WHERE project_id=? AND operation_id=?"),{projectId.toString(),operationId.toString()});
        if(!q.next())return {};
        EngineeringOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),q.value(4).toString(),q.value(5).toByteArray(),q.value(6).toULongLong(),q.value(7).toULongLong(),utc(q.value(8))};
        if(!validateEngineeringOperationRecord(r))reject(DbErrorCode::InvalidData,QStringLiteral("操作凭证无法核验"),QStringLiteral("ENGINEERING_OPERATION_INVALID"));return r;
    }
    std::optional<EngineeringWriteResult> replay(QStringView projectId,const EngineeringWriteContext &context,QStringView action) {
        auto found=operationRecord(projectId,context.operationId);if(!found)return {};
        if(found->actorUserId!=context.actorUserId||found->requestSha256!=context.requestSha256||found->action!=action)
            reject(DbErrorCode::Conflict,QStringLiteral("操作 ID 已用于其他请求，未覆盖原结果"),QStringLiteral("ENGINEERING_OPERATION_CONFLICT"));
        authorize(context);return EngineeringWriteResult{*found,true};
    }
    EngineeringWriteResult receipt(QStringView projectId,QStringView revisionId,QString action,quint64 setupVersion,quint64 revisionVersion,const EngineeringWriteContext &context, QString auditAction={}) {
        query(QStringLiteral("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))"),
            {projectId.toString(),revisionId.toString(),context.operationId,context.actorUserId,action,context.requestSha256,QVariant::fromValue(setupVersion),QVariant::fromValue(revisionVersion)});
        identity::audit::AuditEvent event;event.projectId=projectId.toString();event.actorId=context.actorUserId;event.action=QStringLiteral("project.engineering.")+(auditAction.isEmpty()?action:auditAction);
        event.subjectType=QStringLiteral("project");event.subjectId=projectId.toString();event.outcome=QStringLiteral("success");event.moduleId=QStringLiteral("project");event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context=context.auditContext;event.context.taskId=context.operationId;event.context.configRevision=revisionId.toString();
        event.details.insert(QStringLiteral("revisionId"),revisionId.toString());event.details.insert(QStringLiteral("operationId"),context.operationId);
        event.details.insert(QStringLiteral("rowVersion"),QString::number(revisionVersion));event.details.insert(QStringLiteral("changesDigest"),QString::fromLatin1(context.requestSha256));
        const auto saved=appendAuditWithinTransaction(db,event);if(!saved)throw Failure{saved.error()};
        return {*operationRecord(projectId,context.operationId),false};
    }
    QList<Channel> channels(QStringView projectId,QStringView revisionId) {
        QList<Channel> result;
        auto channels=query(QStringLiteral("SELECT channel_id,node_id,channel_role,protocol_id,enabled,row_version,protocol_config FROM project_channels WHERE revision_id=? ORDER BY channel_id LIMIT 257"),{revisionId.toString()});
        while(channels.next()){Channel c;c.projectId=projectId.toString();c.revisionId=revisionId.toString();c.channelId=channels.value(0).toString();c.nodeId=channels.value(1).toString();c.protocolId=channels.value(3).toString();c.enabled=channels.value(4).toBool();c.rowVersion=channels.value(5).toULongLong();
            if(!channels.value(6).isNull()){Iec104ClientSettings settings;if(!decodeIec104ClientSettings(channels.value(6).toByteArray(),&settings))reject(DbErrorCode::InvalidData,QStringLiteral("通道参数无效"),QStringLiteral("ENGINEERING_CHANNEL_INVALID"));c.iec104Client=settings;}
            if(!parseChannelRole(channels.value(2).toString(),&c.role)||!validateChannel(c))reject(DbErrorCode::InvalidData,QStringLiteral("通道记录无效"),QStringLiteral("ENGINEERING_CHANNEL_INVALID"));result.append(c);}
        if(result.size()>256)reject(DbErrorCode::InvalidData,QStringLiteral("通道目录超出预算"),QStringLiteral("ENGINEERING_CHANNEL_BUDGET"));
        return result;
    }
    LogicalPoint point(QSqlQuery &points,QStringView projectId,QStringView revisionId) {
        LogicalPoint p;p.projectId=projectId.toString();p.revisionId=revisionId.toString();p.pointId=points.value(0).toString();p.name=points.value(2).toString();p.unit=points.value(3).toString();p.rowVersion=points.value(4).toULongLong();
            if(!points.value(5).isNull()&&!decodeIec104InputBindings(points.value(5).toByteArray(),&p.iec104Inputs))reject(DbErrorCode::InvalidData,QStringLiteral("点输入无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));
            if(!points.value(6).isNull()){history::HistoryRecordPolicy policy;if(!decodeHistoryRecordPolicy(points.value(6).toByteArray(),&policy))reject(DbErrorCode::InvalidData,QStringLiteral("历史策略无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));p.historyPolicy=policy;}
            if(!points.value(8).isNull()&&points.value(8).toULongLong()>1024)reject(DbErrorCode::InvalidData,QStringLiteral("状态含义超限"),QStringLiteral("ENGINEERING_POINT_INVALID"));
            if(!points.value(7).isNull()){SinglePointStateSemantics mapping;if(!decodeSinglePointStateSemantics(points.value(7).toByteArray(),&mapping))reject(DbErrorCode::InvalidData,QStringLiteral("状态含义无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));p.stateSemantics=mapping;}
            if(!parseLogicalPointType(points.value(1).toString(),&p.type)||!validateLogicalPoint(p))reject(DbErrorCode::InvalidData,QStringLiteral("点记录无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));return p;
    }
    equipment::EquipmentDirectoryRecord directory(QStringView projectId,QStringView revisionId) {
        equipment::EquipmentDirectoryRecord result;
        auto directory=query(QStringLiteral("SELECT row_version,directory_json FROM project_equipment_directories WHERE revision_id=?"),{revisionId.toString()});
        result.projectId=projectId.toString();result.revisionId=revisionId.toString();
        if(directory.next()){result.rowVersion=directory.value(0).toULongLong();result.directoryJson=directory.value(1).toByteArray();result.sha256=QCryptographicHash::hash(result.directoryJson,QCryptographicHash::Sha256);
            if(!equipment::validateEquipmentDirectoryRecord(result))reject(DbErrorCode::InvalidData,QStringLiteral("设备目录无法核验"),QStringLiteral("ENGINEERING_DIRECTORY_INVALID"));}
        return result;
    }
    QList<screens::ScreenSceneRecord> screenRecords(QStringView projectId, QStringView revisionId) {
        auto rows = query("SELECT screen_id,row_version,scene_json FROM project_screen_scenes WHERE revision_id=? ORDER BY screen_id LIMIT 101", {revisionId.toString()});
        QList<screens::ScreenSceneRecord> result;
        qsizetype bytes = 0;
        while (rows.next()) {
            screens::ScreenSceneRecord scene{projectId.toString(), revisionId.toString(), rows.value(0).toString(),
                rows.value(1).toULongLong(), rows.value(2).toByteArray()};
            bytes += scene.sceneJson.size();
            if (result.size() >= screens::MaximumRevisionScreens || bytes > screens::MaximumScreenListBytes
                || !screens::validateScreenSceneRecord(scene))
                reject(DbErrorCode::InvalidData, "画面无效或超过读取预算", "ENGINEERING_SCREEN_INVALID");
            result.append(std::move(scene));
        }
        return result;
    }
    AuxiliaryBackupConfiguration auxiliaryConfiguration(const ProjectRevision &revision) {
        const auto &id = revision.revisionId;
        AuxiliaryBackupConfiguration result;
        result.screens = screenRecords(revision.projectId, id);
        auto rules = query(alarm_storage::selectRule + "WHERE a.revision_id=? ORDER BY a.rule_id LIMIT "
            + QString::number(alarm::MaximumRevisionAlarmRules + 1), {id});
        while (rules.next()) {
            auto rule = alarm_storage::readRule(alarm_storage::readRow(rules));
            if (!rule) throw Failure{rule.error()};
            result.alarms.append(rule.value());
        }
        auto controls = query("SELECT row_version,targets_json FROM project_control_targets WHERE revision_id=?", {id});
        if (controls.next()) {
            control::ControlTargetSet set;
            if (!decodeStoredControlTargets(db, controls.value(1).toByteArray(), &set)
                || set.rowVersion != controls.value(0).toULongLong())
                reject(DbErrorCode::InvalidData, "控制配置无法读取", "AUXILIARY_BACKUP_CONTROL_INVALID");
            set.revisionRowVersion = revision.rowVersion;
            result.controls = std::move(set);
        }
        auto calculations = query("SELECT row_version,configuration_json FROM project_calculation_configs WHERE revision_id=?", {id});
        if (calculations.next()) {
            const auto bytes = calculations.value(1).toByteArray();
            result.calculations = CalculationConfigurationRecord{revision.projectId, id, calculations.value(0).toULongLong(),
                bytes, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
        }
        return result;
    }
    void installAuxiliaryConfiguration(const AuxiliaryBackupConfiguration &aux, const EngineeringWriteContext &context) {
        for (const auto &scene : aux.screens)
            query("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES(?,?,1,?)",
                {scene.revisionId, scene.screenId, scene.sceneJson});
        for (const auto &entry : aux.alarms) {
            const auto &rule = entry.rule;
            auto conditions = QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object();
            for (const auto *key : {"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})
                conditions.remove(key);
            const QVariant noSource(QMetaType::fromType<QString>());
            query("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES(?,?,?,?,?,?,?,?,1,?)",
                {rule.configRevision, rule.ruleId, rule.calculation ? noSource : rule.nodeId, rule.ruleVersion, rule.pointId,
                 rule.calculation ? noSource : rule.bindingId, rule.calculation ? noSource : rule.channelId, entry.enabled,
                 QJsonDocument(conditions).toJson(QJsonDocument::Compact)});
        }
        if (aux.controls) {
            const auto &set = *aux.controls;
            const auto header = controlConfigurationHeader(set);
            if (header.isEmpty()) reject(DbErrorCode::InvalidData, "控制配置无效", "AUXILIARY_BACKUP_CONTROL_INVALID");
            query("INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,1,?)", {set.revisionId, header});
            if (!writeControlConfigurationItems(db, set))
                reject(DbErrorCode::Internal, "控制项写入失败", "AUXILIARY_RESTORE_CONTROL_WRITE_FAILED");
        }
        if (aux.calculations)
            query("INSERT INTO project_calculation_configs(revision_id,row_version,configuration_json) VALUES(?,1,?)",
                {aux.calculations->revisionId, aux.calculations->configurationJson});
        authorize(context);
    }
    ProjectRevision createRestoreDraft(const EngineeringInputState &target, const QString &newId) {
        const auto project = projectRecord(target.project.projectId, true);
        bool targetMatches = project.status != ProjectStatus::Disabled && project.rowVersion == target.project.rowVersion;
        if (targetMatches && target.revision.revisionId.isEmpty()) {
            targetMatches = project.status == ProjectStatus::PendingActivation && project.activeRevisionId.isEmpty();
        } else if (targetMatches) {
            const auto baseline = revisionRecord(project.projectId, target.revision.revisionId, true);
            const auto input = setupRecord(project.projectId, baseline.revisionId, true);
            targetMatches = baseline.rowVersion == target.revision.rowVersion && input.rowVersion == target.setup.rowVersion
                && (baseline.status == ProjectRevisionStatus::Draft || baseline.revisionId == project.activeRevisionId)
                && (!input.rowVersion || QJsonDocument::fromJson(input.setupJson).object()["scheme"] == "auxiliary");
        }
        if (!targetMatches)
            reject(DbErrorCode::Conflict, "目标工程已变化，请重新预览", "AUXILIARY_RESTORE_TARGET_CHANGED");
        auto next = query("SELECT COALESCE(MAX(revision_number),0)+1 FROM project_revisions WHERE project_id=?", {project.projectId});
        if (!next.next()) reject(DbErrorCode::Internal, "修订号分配失败", "AUXILIARY_RESTORE_REVISION_INVALID");
        query("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) "
              "VALUES(?,?,NULLIF(?,''),?,'draft',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",
              {newId, project.projectId, project.activeRevisionId, next.value(0), QStringLiteral("从辅控工程备份还原")});
        query("UPDATE projects SET row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE project_id=?", {project.projectId});
        return revisionRecord(project.projectId, newId);
    }
    void verify(const EngineeringInputState &expected) {
        const auto p=projectRecord(expected.project.projectId,true);const auto r=revisionRecord(p.projectId,expected.revision.revisionId,true);
        const auto setup=setupRecord(p.projectId,r.revisionId,true);
        if(p.rowVersion!=expected.project.rowVersion||p.activeRevisionId!=expected.project.activeRevisionId||p.status==ProjectStatus::Disabled
            ||r.status!=ProjectRevisionStatus::Draft||r.basedOnRevisionId!=p.activeRevisionId||r.rowVersion!=expected.revision.rowVersion
            ||setup.rowVersion!=expected.setup.rowVersion||setup.setupJson!=expected.setup.setupJson)
            reject(DbErrorCode::Conflict,QStringLiteral("工程、草稿或输入已变化，请重新读取并检查"),QStringLiteral("ENGINEERING_VERSION_CONFLICT"));
        if(r.rowVersion==std::numeric_limits<quint64>::max()||setup.rowVersion==std::numeric_limits<quint64>::max())
            reject(DbErrorCode::InvalidData,QStringLiteral("版本已达上限"),QStringLiteral("ENGINEERING_VERSION_EXHAUSTED"));
    }
    std::optional<EngineeringInspectionTask> inspectionRecord(QStringView projectId,QStringView taskId,bool lock=false) {
        auto q=query(QStringLiteral("SELECT row_version,CASE WHEN OCTET_LENGTH(record_json)<=524288 THEN record_json END FROM project_engineering_inspections WHERE project_id=? AND task_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{projectId.toString(),taskId.toString()});
        if(!q.next())return {};EngineeringInspectionTask t;
        if(!decodeEngineeringInspection(q.value(1).toByteArray(),&t)||t.projectId!=projectId||t.taskId!=taskId||t.rowVersion!=q.value(0).toULongLong())
            reject(DbErrorCode::InvalidData,QStringLiteral("检查任务记录无法核验"),QStringLiteral("ENGINEERING_INSPECTION_INVALID"));return t;
    }
    void inspectionAudit(const EngineeringInspectionTask &t,const EngineeringWriteContext &context,QString action) {
        identity::audit::AuditEvent event;event.projectId=t.projectId;event.actorId=context.actorUserId;event.action=QStringLiteral("project.engineering.inspection.")+action;
        event.subjectType="project";event.subjectId=t.projectId;event.outcome="success";event.moduleId="project";event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context=context.auditContext;event.context.taskId=t.taskId;event.context.configRevision=t.revisionId;
        event.details.insert("rowVersion",QString::number(t.rowVersion));event.details.insert("changesDigest",QString::fromLatin1(QCryptographicHash::hash(EngineeringInspectionPackageCodec::encode(t),QCryptographicHash::Sha256).toHex()));
        const auto result=appendAuditWithinTransaction(db,event);if(!result)throw Failure{result.error()};
    }
    std::optional<EngineeringStagingTask> stagedTask(QStringView projectId,QStringView taskId,bool lock=false) {
        auto q=query(QStringLiteral("SELECT row_version,CASE WHEN OCTET_LENGTH(record_json)<=16384 THEN record_json END FROM project_engineering_staging_tasks WHERE project_id=? AND task_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{projectId.toString(),taskId.toString()});
        if(!q.next())return {};EngineeringStagingTask t;if(!decodeEngineeringStaging(q.value(1).toByteArray(),&t)||t.projectId!=projectId||t.taskId!=taskId||t.rowVersion!=q.value(0).toULongLong())reject(DbErrorCode::InvalidData,QStringLiteral("候选任务无法核验"),"ENGINEERING_STAGING_INVALID");return t;
    }
    void stagingBaseline(const EngineeringStagingTask &t) {
        const auto p=projectRecord(t.projectId);const auto r=revisionRecord(t.projectId,t.revisionId);
        auto q=query(QStringLiteral("SELECT row_version FROM project_engineering_setups WHERE revision_id=?"),{t.revisionId});
        if(!q.next()||q.value(0).toULongLong()!=t.setupRowVersion||r.rowVersion!=t.revisionRowVersion||r.status!=ProjectRevisionStatus::Draft||r.basedOnRevisionId!=p.activeRevisionId||p.status==ProjectStatus::Disabled)
            reject(DbErrorCode::Conflict,QStringLiteral("资料或草稿已变化，旧候选不可继续使用"),"ENGINEERING_STAGING_STALE");
    }
    void stagingAudit(const EngineeringStagingTask &t,const EngineeringWriteContext &c,QString action,const QByteArray &rowDigest={}) {
        identity::audit::AuditEvent e;e.projectId=t.projectId;e.actorId=c.actorUserId;e.action="project.engineering.staging."+action;e.subjectType="project";e.subjectId=t.projectId;e.outcome="success";e.moduleId="project";e.occurredAtUtc=QDateTime::currentDateTimeUtc();e.context=c.auditContext;e.context.taskId=t.taskId;e.context.configRevision=t.revisionId;
        e.details.insert("rowVersion",QString::number(t.rowVersion));e.details.insert("changesDigest",QString::fromLatin1(QCryptographicHash::hash(EngineeringStagingPackageCodec::encode(t)+rowDigest,QCryptographicHash::Sha256).toHex()));
        auto saved=appendAuditWithinTransaction(db,e);if(!saved)throw Failure{saved.error()};
    }
    void storeStaging(EngineeringStagingTask &t,const EngineeringWriteContext &c,QString action,const QByteArray &rowDigest={}) {
        ++t.rowVersion;t.updatedAt=qMax(t.updatedAt,QDateTime::currentDateTimeUtc());const auto data=EngineeringStagingPackageCodec::encode(t);
        if(data.isEmpty())reject(DbErrorCode::InvalidData,QStringLiteral("候选任务进度无效"),"ENGINEERING_STAGING_INVALID");
        query(QStringLiteral("UPDATE project_engineering_staging_tasks SET row_version=?,record_json=? WHERE project_id=? AND task_id=?"),{QVariant::fromValue(t.rowVersion),data,t.projectId,t.taskId});stagingAudit(t,c,action,rowDigest);
    }
    void appendStaging(EngineeringStagingTask &t,QJsonArray rows) {
        for(int offset=0;offset<rows.size();offset+=100){QStringList groups;QList<QVariant> values;
            for(int i=offset;i<qMin(offset+100,int(rows.size()));++i){auto row=rows[i].toObject();row["schemaVersion"]=1;row["recordType"]="engineeringStagedRow";row["projectId"]=t.projectId;row["revisionId"]=t.revisionId;row["taskId"]=t.taskId;row["sequence"]=++t.rowCount;row["generationEligible"]=false;
                const auto data=EngineeringStagingPackageCodec::encodeRow(row);if(data.isEmpty()||t.rowCount>200000)reject(DbErrorCode::CapacityExceeded,QStringLiteral("候选行无效或超过预算"),"ENGINEERING_STAGING_ROW_INVALID");
                const auto status=row["status"].toString();t.counts[status]=t.counts[status].toInt()+1;groups.append("(?,?,?,?,?,?,?)");values.append({t.projectId,t.taskId,t.rowCount,row["pointId"].toString(),row["name"].toString(),status,data});
            }
            query(QStringLiteral("INSERT INTO project_engineering_staged_rows(project_id,task_id,row_sequence,point_id,point_name,diff_status,record_json) VALUES ")+groups.join(','),values);
        }
    }
    EngineeringStagingTask reviewTask(QStringView project,QStringView id,quint64 expected,const EngineeringWriteContext *c=nullptr) {
        auto task=stagedTask(project,id);if(!task)reject(DbErrorCode::NotFound,"候选任务不存在","ENGINEERING_STAGING_MISSING");
        if(c&&task->actorUserId!=c->actorUserId)reject(DbErrorCode::PermissionDenied,"任务属于其他用户","ENGINEERING_STAGING_OWNER");
        if(!task->commit.isEmpty()||task->state!="completed"||task->rowVersion!=expected)reject(DbErrorCode::Conflict,"请先完成暂存并核查任务版本","ENGINEERING_REVIEW_CONFLICT");stagingBaseline(*task);return *task;
    }
    EngineeringReviewContext reviewContext(const EngineeringStagingTask &task,const EngineeringWriteContext &c) {
        EngineeringReviewContext result;result.projectId=task.projectId;const auto dir=directory(task.projectId,task.revisionId);
        if(dir.rowVersion){if(!equipment::decodeEquipmentDirectory(dir.directoryJson,&result.directory))reject(DbErrorCode::InvalidData,"目录无效","ENGINEERING_DIRECTORY_INVALID");}else result.directory.projectId=task.projectId;
        result.generated=QJsonDocument::fromJson(setupRecord(task.projectId,task.revisionId).setupJson).object()["generated"].toObject();
        for(const auto &channel:channels(task.projectId,task.revisionId))result.channels.insert(channel.channelId,channel);
        auto reference=[&](const QString &point,const QString &kind){if(point.isEmpty())return;if(!equipment::isEquipmentIdentifier(point))reject(DbErrorCode::InvalidData,"引用无法核验","ENGINEERING_REVIEW_REFERENCE_INVALID");result.references[point].insert(kind);if(result.references.size()>200000)reject(DbErrorCode::CapacityExceeded,"引用索引超过预算","ENGINEERING_REVIEW_BUDGET");};
        for(const auto &device:result.directory.equipment)for(const auto &binding:device.pointBindings)reference(binding.pointId,"设备槽");
        QString after;int assignments=0;
        do{authorize(c);auto rows=query("SELECT point_id,owner_type,owner_id,row_version FROM project_point_assignments WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 500",{task.revisionId,after.isEmpty()?QStringLiteral(""):after});int count=0;
            while(rows.next()){++count;if(++assignments>100000)reject(DbErrorCode::CapacityExceeded,"主归属索引超过预算","ENGINEERING_REVIEW_BUDGET");equipment::PointAssignment a{rows.value(0).toString(),rows.value(1).toString(),rows.value(2).toString(),rows.value(3).toULongLong()};if(!equipment::isEquipmentIdentifier(a.pointId)||!QStringList{"unassigned","station","area","equipment"}.contains(a.ownerType)||(a.ownerType=="unassigned"?!a.ownerId.isEmpty():!equipment::isEquipmentIdentifier(a.ownerId))||!a.rowVersion)reject(DbErrorCode::InvalidData,"主归属无效","ENGINEERING_REVIEW_OWNER_INVALID");result.assignments.insert(a.pointId,a);after=a.pointId;}if(count<500)break;
        }while(true);
        if(result.generated.contains("pointStorage")) {
            QString cursor=QStringLiteral("");QJsonObject origins;int total=0;
            for(;;){authorize(c);auto rows=query("SELECT b.point_id,CASE WHEN OCTET_LENGTH(b.origin_json)<=16384 THEN b.origin_json END FROM project_engineering_point_baselines b LEFT JOIN project_point_assignments a ON a.revision_id=b.revision_id AND a.point_id=b.point_id WHERE b.revision_id=? AND b.point_id>? AND (a.owner_type IS NULL OR a.owner_type<>'equipment') ORDER BY b.point_id LIMIT 500",{task.revisionId,cursor});int n=0;
                while(rows.next()){cursor=rows.value(0).toString();const auto origin=QJsonDocument::fromJson(rows.value(1).toByteArray()).object();const auto owner=origin["equipmentId"].toString();if(++total>100000||!equipment::isEquipmentIdentifier(owner))reject(DbErrorCode::InvalidData,"来源主归属无法核验","ENGINEERING_BASELINE_INVALID");origins[cursor]=QJsonObject{{"equipmentId",owner}};++n;}
                if(n<500)break;
            }
            result.generated["origins"]=origins;
        }
        after.clear();int scenes=0;do{authorize(c);auto rows=query("SELECT screen_id,CASE WHEN OCTET_LENGTH(scene_json)<=2097152 THEN scene_json END FROM project_screen_scenes WHERE revision_id=? AND screen_id>? ORDER BY screen_id LIMIT 10",{task.revisionId,after.isEmpty()?QStringLiteral(""):after});int count=0;while(rows.next()){++count;if(++scenes>2000)reject(DbErrorCode::CapacityExceeded,"画面引用超过预算","ENGINEERING_REVIEW_BUDGET");QJsonObject scene;if(!screens::decodeScreenScene(rows.value(1).toByteArray(),&scene))reject(DbErrorCode::InvalidData,"画面引用无法核验","ENGINEERING_REVIEW_REFERENCE_INVALID");for(const auto &r:screens::screenPointReferences(scene))reference(r.pointId,"画面");after=rows.value(0).toString();}if(count<10)break;}while(true);
        after.clear();int alarms=0;do{authorize(c);auto rows=query("SELECT rule_id,point_id FROM project_alarm_rules WHERE revision_id=? AND rule_id>? ORDER BY rule_id LIMIT 500",{task.revisionId,after.isEmpty()?QStringLiteral(""):after});int count=0;while(rows.next()){++count;if(++alarms>100000)reject(DbErrorCode::CapacityExceeded,"告警引用超过预算","ENGINEERING_REVIEW_BUDGET");reference(rows.value(1).toString(),"告警");after=rows.value(0).toString();}if(count<500)break;}while(true);
        auto forwarding=query("SELECT CASE WHEN OCTET_LENGTH(configuration_json)<=2097152 THEN configuration_json END FROM project_forwarding_configs WHERE revision_id=?",{task.revisionId});if(forwarding.next()){ForwardingConfiguration config;if(!decodeForwardingConfiguration(forwarding.value(0).toByteArray(),&config))reject(DbErrorCode::InvalidData,"转发引用无法核验","ENGINEERING_REVIEW_REFERENCE_INVALID");for(const auto &m:config.mappings)reference(m.sourcePointId,"转发");for(const auto &t:config.controlPoints){reference(t.pointId,"采集转发控制点");if(t.feedback)reference(t.feedback->pointId,"采集转发独立反馈");}}
        auto calculations=query("SELECT CASE WHEN OCTET_LENGTH(configuration_json)<=2097152 THEN configuration_json END FROM project_calculation_configs WHERE revision_id=?",{task.revisionId});if(calculations.next()){CalculationConfiguration config;if(!decodeCalculationConfiguration(calculations.value(0).toByteArray(),&config))reject(DbErrorCode::InvalidData,"计算引用无法核验","ENGINEERING_REVIEW_REFERENCE_INVALID");for(const auto &d:config.definitions){reference(d.pointId,"计算输出");for(const auto &i:d.inputs)reference(i.pointId,"计算输入");}}
        auto controls=query("SELECT CASE WHEN OCTET_LENGTH(targets_json)<=131072 THEN targets_json END FROM project_control_targets WHERE revision_id=?",{task.revisionId});if(controls.next()){control::ControlTargetSet config;if(!decodeStoredControlTargets(db,controls.value(0).toByteArray(),&config))reject(DbErrorCode::InvalidData,"控制引用无法核验","ENGINEERING_REVIEW_REFERENCE_INVALID");for(const auto &target:config.targets){reference(target.pointId,"控制");for(const auto &p:target.permissives)reference(p.pointId,"控制许可");if(target.feedback)reference(target.feedback->pointId,"控制反馈");}}
        return result;
    }
    void commitPrepared(const EngineeringStagingTask &task,const QJsonArray &rows,const QHash<QString,QString> &owners,const QJsonObject &structure,const EngineeringWriteContext &c) {
        auto setup=QJsonDocument::fromJson(setupRecord(task.projectId,task.revisionId,true).setupJson).object();
        if(setup["scheme"]!="central"&&setup["scheme"]!="forward")reject(DbErrorCode::Conflict,"当前业务不支持候选提交","ENGINEERING_COMMIT_SCHEME");
        // Use the existing, bounded provenance format so draft inheritance and
        // complete engineering packages retain the same stable source identity.
        auto generated=setup["generated"].toObject();
        if(generated.isEmpty())generated={{"templateVersion",EngineeringTemplateVersion},{"channels",QJsonObject{}},{"points",QJsonObject{}},{"equipment",QJsonObject{}},{"screens",QJsonObject{}},{"origins",QJsonObject{}},{"screenKeys",QJsonObject{}}};
        auto baselinePoints=generated["points"].toObject(),origins=generated["origins"].toObject(),baselineChannels=generated["channels"].toObject();
        auto directory=structure["directory"].toObject();auto stations=directory["stations"].toArray(),devices=directory["equipment"].toArray();
        const auto newStations=structure["newStations"].toObject();
        for(auto i=newStations.begin();i!=newStations.end();++i){equipment::Station station;station.stationId=i.key();station.name=i.value().toObject()["name"].toString();station.code=i.value().toObject()["code"].toString();equipment::EquipmentDirectory one;one.projectId=task.projectId;one.stations.append(station);stations.append(equipment::equipmentDirectoryToJson(one)["stations"].toArray().first());}
        const auto newDevices=structure["newEquipment"].toObject();
        for(auto i=newDevices.begin();i!=newDevices.end();++i){const auto d=i.value().toObject();equipment::Equipment device;device.equipmentId=i.key();device.stationId=d["stationId"].toString();device.name=d["name"].toString();if(device.name.isEmpty())device.name=d["code"].toString();device.code=d["code"].toString();device.category=d["category"].toString();device.configurationStatus=equipment::ConfigurationStatus::Ready;equipment::EquipmentDirectory one;one.projectId=task.projectId;one.equipment.append(device);devices.append(equipment::equipmentDirectoryToJson(one)["equipment"].toArray().first());}
        directory["stations"]=stations;directory["equipment"]=devices;
        QHash<QString,QJsonObject> deviceById;for(const auto &d:devices)deviceById.insert(d.toObject()["equipmentId"].toString(),d.toObject());
        auto allChannels=channels(task.projectId,task.revisionId);
        const auto additions=structure["newChannels"].toObject();
        for(auto i=additions.begin();i!=additions.end();++i){const auto d=i.value().toObject();Channel channel;channel.enabled=true;channel.projectId=task.projectId;channel.revisionId=task.revisionId;channel.channelId=i.key();channel.nodeId=d["nodeId"].toString();channel.protocolId="iec104";Iec104ClientSettings settings;settings.remoteAddress=d["remoteAddress"].toString();settings.port=d["port"].toInt();settings.commonAddress=d["commonAddress"].toInt();settings.stationTimeZone=d["stationTimeZone"].toString();channel.iec104Client=settings;
            if(!validateChannel(channel))reject(DbErrorCode::InvalidData,"候选通道参数无效","ENGINEERING_COMMIT_CHANNEL");
            query("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)",{task.revisionId,channel.channelId,channel.nodeId,channelRoleName(channel.role),channel.protocolId,channel.enabled,QString::fromUtf8(encodeIec104ClientSettings(settings))});allChannels.append(channel);
        }
        for(const auto &channel:allChannels)baselineChannels[channel.channelId]=QJsonObject{{"nodeId",channel.nodeId},{"protocolId",channel.protocolId},{"enabled",channel.enabled},{"iec104Client",channel.iec104Client?QJsonValue(QJsonDocument::fromJson(encodeIec104ClientSettings(*channel.iec104Client)).object()):QJsonValue(QJsonValue::Null)}};
        auto nullable=[](const QJsonValue &v)->QVariant{return v.isNull()?QVariant{}:QVariant(QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact)));};
        for(const auto &value:rows){authorize(c);const auto row=value.toObject(),prepared=row["prepared"].toObject(),point=prepared["point"].toObject();const auto id=row["pointId"].toString();
            if(prepared["choice"]=="delete"){
                query("DELETE FROM project_point_assignments WHERE revision_id=? AND point_id=?",{task.revisionId,id});
                query("DELETE FROM logical_points WHERE revision_id=? AND point_id=?",{task.revisionId,id});baselinePoints.remove(id);origins.remove(id);continue;
            }
            if(point.isEmpty())continue;
            if(prepared["choice"]=="use_source")query("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,state_semantics) VALUES(?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,?) ON DUPLICATE KEY UPDATE point_type=VALUES(point_type),point_name=VALUES(point_name),unit=VALUES(unit),iec104_inputs=VALUES(iec104_inputs),history_policy=VALUES(history_policy),state_semantics=VALUES(state_semantics),row_version=row_version+1,updated_at=UTC_TIMESTAMP(6)",{task.revisionId,id,point["type"].toString(),point["name"].toString(),point["unit"].toString(),QString::fromUtf8(QJsonDocument(point["inputs"].toArray()).toJson(QJsonDocument::Compact)),nullable(point["historyPolicy"]),nullable(point["stateSemantics"])});
            const auto owner=owners.value(id);if(!deviceById.contains(owner))reject(DbErrorCode::InvalidData,"主归属设备不存在","ENGINEERING_COMMIT_OWNER");
            query("INSERT INTO project_point_assignments(revision_id,point_id,owner_type,owner_id,row_version) VALUES(?,?,'equipment',?,1) ON DUPLICATE KEY UPDATE row_version=IF(owner_type='equipment' AND owner_id=VALUES(owner_id),row_version,row_version+1),owner_type='equipment',owner_id=VALUES(owner_id)",{task.revisionId,id,owner});
            const auto candidate=row["candidate"].toObject();if(candidate.isEmpty())continue;
            // Baseline is the observed source, including when the reviewer kept
            // a manual value. A later unchanged source must not erase that value.
            auto baseline=point;baseline.remove("stateSemantics");baseline.remove("sourceRowVersion");
            for(const auto *key:{"type","name","unit"})baseline[key]=candidate[key];
            baseline["inputs"]=QJsonArray{QJsonObject{{"bindingId",candidate["bindingId"]},{"channelId",candidate["channelId"]},{"ioa",candidate["ioa"]},{"typeId",candidate["typeId"]},{"enabled",true}}};baselinePoints[id]=baseline;
            const auto device=deviceById.value(owner);origins[id]=QJsonObject{{"channelId",candidate["channelId"]},{"sourcePointKey",candidate["sourceKey"]},{"fileId",candidate["fileId"]},{"row",candidate["sourceRow"]},{"sourceSheet",candidate["sheetName"]},{"equipmentId",owner},{"equipmentCode",candidate["equipmentCode"]},{"stationId",device["stationId"]},{"stationCode",candidate["stationCode"]}};
        }
        QJsonObject baselineDevices;
        for(const auto &value:origins){const auto origin=value.toObject();if(origin["unassigned"].toBool())reject(DbErrorCode::Conflict,"存在未分配设备的来源点，请先在候选审阅中核对全部相关点的设备归属后再提交","ENGINEERING_COMMIT_UNASSIGNED_SOURCE");const auto owner=origin["equipmentId"].toString();auto device=deviceById.value(owner);if(device.isEmpty())reject(DbErrorCode::InvalidData,"来源设备身份缺失","ENGINEERING_COMMIT_BASELINE");device["areaId"]=QString{};device["slots"]=QJsonArray{};device["pointBindings"]=QJsonArray{};device.remove("auxiliaryMonitoring");device.remove("auxiliarySpatial");device.remove("cardTemplate");device.remove("projectTemplate");baselineDevices[owner]=device;}
        generated["channels"]=baselineChannels;generated["points"]=baselinePoints;generated["origins"]=origins;generated["equipment"]=baselineDevices;
        generated["inputSha256"]=QString::fromLatin1(engineeringDigest(engineeringEditableSetup(setup)));generated["revisionRowVersion"]=QString::number(task.revisionRowVersion+1);setup["generated"]=generated;
        const auto data=QJsonDocument(setup).toJson(QJsonDocument::Compact);QJsonObject checked;equipment::EquipmentDirectory checkedDirectory;
        if(!decodeEngineeringSetup(data,&checked)||!equipment::decodeEquipmentDirectory(QJsonDocument(directory).toJson(QJsonDocument::Compact),&checkedDirectory))reject(DbErrorCode::InvalidData,"提交来源基线或目录无法核验","ENGINEERING_COMMIT_BASELINE");
        query("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?) ON DUPLICATE KEY UPDATE row_version=row_version+1,directory_json=VALUES(directory_json)",{task.revisionId,equipment::encodeEquipmentDirectory(checkedDirectory)});
        query("INSERT INTO project_point_assignment_sets(revision_id,row_version) VALUES(?,1) ON DUPLICATE KEY UPDATE row_version=row_version+1",{task.revisionId});
        writeSetup(task.revisionId,task.setupRowVersion+1,data);advanceRevision(task.revisionId);
    }
    EngineeringPointBaseline baseline(QSqlQuery &q,QStringView project,QStringView revision) {
        EngineeringPointBaseline row{project.toString(),revision.toString(),q.value(0).toString(),q.value(2).toULongLong(),
            QJsonDocument::fromJson(q.value(3).toByteArray()).object(),QJsonDocument::fromJson(q.value(4).toByteArray()).object()};
        if(!validateEngineeringPointBaseline(row)||engineeringBaselineSourceKey(row.origin)!=q.value(1).toByteArray())
            reject(DbErrorCode::InvalidData,"逐点来源基线无法核验","ENGINEERING_BASELINE_INVALID");
        return row;
    }
    const QString baselineColumns="point_id,source_sha256,row_version,CASE WHEN OCTET_LENGTH(point_json)<=16384 THEN point_json END,CASE WHEN OCTET_LENGTH(origin_json)<=16384 THEN origin_json END";
    void loadBaselinePage(QStringView project,QStringView revision,const QStringList &ids,QJsonObject &generated) {
        if(!generated.contains("pointStorage")||ids.isEmpty())return;
        if(ids.size()>500)reject(DbErrorCode::CapacityExceeded,"来源基线读取超过页预算","ENGINEERING_BASELINE_BUDGET");
        QStringList marks;QList<QVariant> params{revision.toString()};for(const auto &id:ids){marks.append("?");params.append(id);}
        auto q=query("SELECT "+baselineColumns+" FROM project_engineering_point_baselines WHERE revision_id=? AND point_id IN ("+marks.join(',')+")",params);
        QJsonObject points,origins;while(q.next()){const auto row=baseline(q,project,revision);points[row.pointId]=row.point;origins[row.pointId]=row.origin;}
        generated["points"]=points;generated["origins"]=origins;
    }
    void resolveBaselineSources(QStringView project,QStringView revision,QJsonArray &rows,const QJsonObject &generated) {
        if(!generated.contains("pointStorage")||rows.isEmpty())return;
        QStringList marks;QList<QVariant> params{revision.toString()};
        for(const auto &v:rows){const auto c=v.toObject();marks.append("?");params.append(engineeringBaselineSourceKey({{"channelId",c["channelId"]},{"sourcePointKey",c["sourceKey"]}}));}
        auto q=query("SELECT "+baselineColumns+" FROM project_engineering_point_baselines WHERE revision_id=? AND source_sha256 IN ("+marks.join(',')+")",params);
        QHash<QByteArray,EngineeringPointBaseline> previous;while(q.next()){auto row=baseline(q,project,revision);previous.insert(engineeringBaselineSourceKey(row.origin),row);}
        for(int i=0;i<rows.size();++i){auto c=rows[i].toObject();const auto found=previous.constFind(engineeringBaselineSourceKey({{"channelId",c["channelId"]},{"sourcePointKey",c["sourceKey"]}}));
            if(found!=previous.cend()){
                if(found->origin["channelId"]!=c["channelId"]||found->origin["sourcePointKey"]!=c["sourceKey"])reject(DbErrorCode::InvalidData,"来源索引与身份不一致","ENGINEERING_BASELINE_INVALID");
                c["pointId"]=found->pointId;c["bindingId"]=found->point["inputs"].toArray().first().toObject()["bindingId"];rows[i]=c;
            }
        }
    }
    void writeBaselineBatch(const QList<EngineeringPointBaseline> &rows) {
        if(rows.isEmpty())return;
        QStringList groups;QList<QVariant> params;
        for(const auto &row:rows){if(!validateEngineeringPointBaseline(row))reject(DbErrorCode::InvalidData,"来源证据无法保存","ENGINEERING_BASELINE_INVALID");
            groups.append("(?,?,?,1,?,?)");params.append({row.revisionId,row.pointId,engineeringBaselineSourceKey(row.origin),
                QString::fromUtf8(QJsonDocument(row.point).toJson(QJsonDocument::Compact)),QString::fromUtf8(QJsonDocument(row.origin).toJson(QJsonDocument::Compact))});}
        query("INSERT INTO project_engineering_point_baselines(revision_id,point_id,source_sha256,row_version,point_json,origin_json) VALUES "+groups.join(',')+" ON DUPLICATE KEY UPDATE point_id=IF(point_id=VALUES(point_id),point_id,NULL),source_sha256=VALUES(source_sha256),point_json=VALUES(point_json),origin_json=VALUES(origin_json),row_version=row_version+1",params);
    }
    int verifyPointBaselines(QStringView project,QStringView revision,QStringView scheme,const QJsonObject &generated,const EngineeringWriteContext &c) {
        int total=0;QString after=QStringLiteral("");QHash<QByteArray,QString> deviceKeys;QHash<QString,QString> stationCodes;
        for(;;){authorize(c);auto q=query("SELECT "+baselineColumns+" FROM project_engineering_point_baselines FORCE INDEX(PRIMARY) WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 500",{revision.toString(),after});int count=0;QJsonObject points,origins;
            while(q.next()) {auto row=baseline(q,project,revision);after=row.pointId;++count;
                if(++total>100000)reject(DbErrorCode::CapacityExceeded,"来源基线超过预算","ENGINEERING_BASELINE_BUDGET");
                const auto o=row.origin;const auto key=engineeringDigest({{"channel",o["channelId"]},{"station",o["stationCode"]},{"equipment",o["equipmentCode"]}});
                const auto owner=o["equipmentId"].toString(),code=o["stationCode"].toString(),station=o["stationId"].toString();
                if((deviceKeys.contains(key)&&deviceKeys[key]!=owner)||(stationCodes.contains(code)&&stationCodes[code]!=station))reject(DbErrorCode::InvalidData,"来源设备或站点身份不一致","ENGINEERING_BASELINE_INVALID");
                deviceKeys[key]=owner;stationCodes[code]=station;points[row.pointId]=row.point;origins[row.pointId]=o;
            }
            auto page=generated;page.remove("pointStorage");page["points"]=points;page["origins"]=origins;
            // Saved scene provenance may refer to other pages; it is unchanged by
            // point commits and validated by the independent screen workflow.
            page["screens"]=QJsonObject{};page["screenKeys"]=QJsonObject{};
            if(!validateEngineeringGenerated(project,scheme,page,nullptr))reject(DbErrorCode::InvalidData,"逐点基线引用不完整","ENGINEERING_BASELINE_INVALID");
            if(count<500)break;
        }
        return total;
    }
    void commitPreparedLarge(const EngineeringStagingTask &task,const QHash<QString,QString> &owners,const QJsonObject &structure,const EngineeringWriteContext &c) {
        // Structure, version and provenance metadata share this transaction with
        // all point batches. No partially written draft can become visible.
        const auto input=QJsonDocument::fromJson(setupRecord(task.projectId,task.revisionId).setupJson).object();
        for(const auto &value:input["generated"].toObject()["origins"].toObject())if(value.toObject()["unassigned"].toBool())
            reject(DbErrorCode::Conflict,"当前草稿包含未分配设备的来源点，大批提交暂不支持此类草稿","ENGINEERING_COMMIT_UNASSIGNED_SOURCE");
        commitPrepared(task,{}, {},structure,c);
        auto setup=QJsonDocument::fromJson(setupRecord(task.projectId,task.revisionId).setupJson).object();
        auto generated=setup["generated"].toObject();
        QList<EngineeringPointBaseline> baselines;
        const auto oldPoints=generated["points"].toObject(),oldOrigins=generated["origins"].toObject();
        for(auto it=oldPoints.begin();it!=oldPoints.end();++it){baselines.append({task.projectId,task.revisionId,it.key(),1,it.value().toObject(),oldOrigins[it.key()].toObject()});
            if(baselines.size()==100){authorize(c);writeBaselineBatch(baselines);baselines.clear();}}
        writeBaselineBatch(baselines);baselines.clear();
        const auto directoryJson=QJsonDocument::fromJson(directory(task.projectId,task.revisionId).directoryJson).object();
        QHash<QString,QJsonObject> devices;QJsonObject baselineDevices;
        for(const auto &v:directoryJson["equipment"].toArray()){auto d=v.toObject();devices[d["equipmentId"].toString()]=d;
            d["areaId"]=QString{};d["slots"]=QJsonArray{};d["pointBindings"]=QJsonArray{};d.remove("auxiliaryMonitoring");d.remove("auxiliarySpatial");d.remove("cardTemplate");d.remove("projectTemplate");baselineDevices[d["equipmentId"].toString()]=d;}
        // The frozen sequence and digest have already been verified under the
        // project lock. Write in destination primary-key order to avoid random
        // page churn when the 100k model exceeds the MySQL buffer pool.
        int after=0;QString afterPoint=QStringLiteral("");
        for(;;){
            authorize(c);QJsonArray batch;auto q=query("SELECT point_id,record_json FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND point_id>? ORDER BY point_id LIMIT 500",{task.projectId,task.taskId,afterPoint});
            while(q.next()){const auto row=QJsonDocument::fromJson(q.value(1).toByteArray()).object();const auto id=q.value(0).toString();
                if(id<=afterPoint||row["pointId"]!=id)reject(DbErrorCode::InvalidData,"候选提交顺序变化","ENGINEERING_COMMIT_ROWS_CHANGED");afterPoint=id;++after;batch.append(row);}
            q.finish();
            for(int offset=0;offset<batch.size();offset+=100){
                authorize(c);QStringList pointGroups,ownerGroups,deleteMarks;QList<QVariant> pointParams,ownerParams,deleteParams{task.revisionId};
                for(int i=offset;i<qMin(offset+100,int(batch.size()));++i){const auto row=batch[i].toObject(),prepared=row["prepared"].toObject(),point=prepared["point"].toObject();const auto id=row["pointId"].toString();
                    if(prepared["choice"]=="delete"){deleteMarks.append("?");deleteParams.append(id);continue;}
                    if(point.isEmpty())continue;
                    if(prepared["choice"]=="use_source"){
                        auto nullable=[](const QJsonValue &v)->QVariant{return v.isNull()?QVariant{}:QVariant(QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact)));};
                        pointGroups.append("(?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,?)");
                        pointParams.append({task.revisionId,id,point["type"].toString(),point["name"].toString(),point["unit"].toString(),QString::fromUtf8(QJsonDocument(point["inputs"].toArray()).toJson(QJsonDocument::Compact)),nullable(point["historyPolicy"]),nullable(point["stateSemantics"])});
                    }
                    const auto owner=owners.value(id);if(!devices.contains(owner))reject(DbErrorCode::InvalidData,"主归属设备不存在","ENGINEERING_COMMIT_OWNER");
                    ownerGroups.append("(?,?,'equipment',?,1)");ownerParams.append({task.revisionId,id,owner});
                    const auto candidate=row["candidate"].toObject();if(candidate.isEmpty())continue;
                    auto source=point;source.remove("stateSemantics");source.remove("sourceRowVersion");for(const auto *key:{"type","name","unit"})source[key]=candidate[key];
                    source["inputs"]=QJsonArray{QJsonObject{{"bindingId",candidate["bindingId"]},{"channelId",candidate["channelId"]},{"ioa",candidate["ioa"]},{"typeId",candidate["typeId"]},{"enabled",true}}};
                    QJsonObject origin{{"channelId",candidate["channelId"]},{"sourcePointKey",candidate["sourceKey"]},{"fileId",candidate["fileId"]},{"row",candidate["sourceRow"]},{"sourceSheet",candidate["sheetName"]},{"equipmentId",owner},{"equipmentCode",candidate["equipmentCode"]},{"stationId",devices[owner]["stationId"]},{"stationCode",candidate["stationCode"]}};
                    baselines.append({task.projectId,task.revisionId,id,1,source,origin});
                }
                if(!deleteMarks.isEmpty())for(const auto *table:{"project_point_assignments","logical_points","project_engineering_point_baselines"})query(QString("DELETE FROM ")+table+" WHERE revision_id=? AND point_id IN ("+deleteMarks.join(',')+")",deleteParams);
                if(!pointGroups.isEmpty())query("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,state_semantics) VALUES "+pointGroups.join(',')+" ON DUPLICATE KEY UPDATE point_type=VALUES(point_type),point_name=VALUES(point_name),unit=VALUES(unit),iec104_inputs=VALUES(iec104_inputs),history_policy=VALUES(history_policy),state_semantics=VALUES(state_semantics),row_version=row_version+1,updated_at=UTC_TIMESTAMP(6)",pointParams);
                if(!ownerGroups.isEmpty())query("INSERT INTO project_point_assignments(revision_id,point_id,owner_type,owner_id,row_version) VALUES "+ownerGroups.join(',')+" ON DUPLICATE KEY UPDATE row_version=IF(owner_type='equipment' AND owner_id=VALUES(owner_id),row_version,row_version+1),owner_type='equipment',owner_id=VALUES(owner_id)",ownerParams);
                writeBaselineBatch(baselines);baselines.clear();
            }
            if(batch.size()<500)break;
        }
        if(after!=task.rowCount)reject(DbErrorCode::InvalidData,"候选提交不完整","ENGINEERING_COMMIT_ROWS_CHANGED");
        auto count=query("SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id=?",{task.revisionId});
        if(!count.next()||count.value(0).toULongLong()>100000)reject(DbErrorCode::CapacityExceeded,"来源基线超过10万点预算","ENGINEERING_BASELINE_BUDGET");
        generated["points"]=QJsonObject{};generated["origins"]=QJsonObject{};generated["equipment"]=baselineDevices;
        const auto expectedCount=count.value(0).toInt();count.finish();
        if(verifyPointBaselines(task.projectId,task.revisionId,setup["scheme"].toString(),generated,c)!=expectedCount)reject(DbErrorCode::InvalidData,"来源基线不完整","ENGINEERING_BASELINE_COUNT_MISMATCH");
        generated["pointStorage"]=QJsonObject{{"schemaVersion",1},{"count",expectedCount}};setup["generated"]=generated;
        const auto bytes=QJsonDocument(setup).toJson(QJsonDocument::Compact);QJsonObject checked;
        if(!decodeEngineeringSetup(bytes,&checked))reject(DbErrorCode::InvalidData,"逐点基线声明无法核验","ENGINEERING_BASELINE_INVALID");
        writeSetup(task.revisionId,task.setupRowVersion+1,bytes);
    }
    void writeSetup(QStringView revisionId,quint64 version,const QByteArray &data) {
        query(QStringLiteral("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,?,?) ON DUPLICATE KEY UPDATE row_version=VALUES(row_version),setup_json=VALUES(setup_json)"),{revisionId.toString(),QVariant::fromValue(version),data});
    }
    void advanceRevision(QStringView revisionId) {
        query(QStringLiteral("UPDATE project_revisions SET row_version=row_version+1,forward_runtime_model=NULL,forward_runtime_sha256=NULL,forward_runtime_source_row_version=NULL,updated_at=UTC_TIMESTAMP(6) WHERE revision_id=?"),{revisionId.toString()});
    }
};

MySqlEngineeringSetupRepository::MySqlEngineeringSetupRepository(std::unique_ptr<Impl> value):m_impl(std::move(value)){}
MySqlEngineeringSetupRepository::~MySqlEngineeringSetupRepository()=default;
DbResult<std::unique_ptr<MySqlEngineeringSetupRepository>> MySqlEngineeringSetupRepository::connect(const MySqlProbeConfig &config,QStringView password) {
    using Result=DbResult<std::unique_ptr<MySqlEngineeringSetupRepository>>;
    try {
        if(!MySqlConnectionProbe::isDriverAvailable())reject(DbErrorCode::Unavailable,QStringLiteral("Qt QMYSQL 驱动不可用"),QStringLiteral("QMYSQL_DRIVER_MISSING"));
        if(config.host.isEmpty()||!config.port||config.databaseName.isEmpty()||config.username.isEmpty())reject(DbErrorCode::InvalidData,QStringLiteral("工程仓储连接参数不完整"),QStringLiteral("ENGINEERING_CONNECTION_INVALID"));
        auto impl=std::make_unique<Impl>(QStringLiteral("powercommscada-engineering-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        impl->db=registerMySqlDatabase(impl->connectionName);impl->db.setHostName(config.host);impl->db.setPort(config.port);impl->db.setDatabaseName(config.databaseName);impl->db.setConnectOptions(config.connectOptions);
        if(!impl->db.open(config.username,password.toString()))throw Failure{sqlError(impl->db.lastError())};
        impl->query(QStringLiteral("SET time_zone='+00:00'"));impl->query(QStringLiteral("SET SESSION innodb_lock_wait_timeout=3"));
        return Result::success(std::unique_ptr<MySqlEngineeringSetupRepository>(new MySqlEngineeringSetupRepository(std::move(impl))));
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<QString> MySqlEngineeringSetupRepository::projectScheme(QStringView projectId,QStringView revisionId) {
    try {
        m_impl->thread();
        if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId))
            reject(DbErrorCode::InvalidData,QStringLiteral("工程或修订 ID 无效"),QStringLiteral("ENGINEERING_QUERY_INVALID"));
        m_impl->revisionRecord(projectId,revisionId);
        const auto record=m_impl->setupRecord(projectId,revisionId);
        if(!record.rowVersion)return DbResult<QString>::success(QStringLiteral("custom"));
        QJsonObject setup;
        if(!decodeEngineeringSetup(record.setupJson,&setup)||setup.value("projectId")!=projectId.toString())
            reject(DbErrorCode::InvalidData,QStringLiteral("工程方案无法核验"),QStringLiteral("ENGINEERING_SETUP_INVALID"));
        return DbResult<QString>::success(setup.value("scheme").toString());
    }catch(const Failure &e){return DbResult<QString>::failure(e.error);}
}

DbResult<EngineeringInputState> MySqlEngineeringSetupRepository::inputState(QStringView projectId,QStringView revisionId) {
    using Result=DbResult<EngineeringInputState>;
    try {
        m_impl->thread();
        if(!equipment::isEquipmentIdentifier(projectId)||(!revisionId.isEmpty()&&!equipment::isEquipmentIdentifier(revisionId)))
            reject(DbErrorCode::InvalidData,QStringLiteral("工程或修订 ID 无效"),QStringLiteral("ENGINEERING_QUERY_INVALID"));
        if(revisionId.isEmpty()){
            EngineeringInputState state;
            state.project=m_impl->projectRecord(projectId);
            state.revision.rowVersion=0;
            return Result::success(std::move(state));
        }
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        Transaction transaction(m_impl->db);
        EngineeringInputState state;
        state.project=m_impl->projectRecord(projectId);
        state.revision=m_impl->revisionRecord(projectId,revisionId);
        state.setup=m_impl->setupRecord(projectId,revisionId);
        // Scalar counts never decode model payloads. Keep the existing automatic
        // generation budgets in snapshot(), independently of input retention.
        auto counts=m_impl->query(QStringLiteral("SELECT (SELECT COUNT(*) FROM project_channels WHERE revision_id=?),"
            "(SELECT COUNT(*) FROM logical_points WHERE revision_id=?),"
            "(SELECT COUNT(*) FROM project_screen_scenes WHERE revision_id=?)"),
            {revisionId.toString(),revisionId.toString(),revisionId.toString()});
        if(!counts.next()||counts.value(0).toULongLong()>256||counts.value(1).toULongLong()>200000
            ||counts.value(2).toULongLong()>screens::MaximumRevisionScreens)
            reject(DbErrorCode::InvalidData,QStringLiteral("工程目录计数超出预算"),QStringLiteral("ENGINEERING_INPUT_COUNT_BUDGET"));
        state.channelCount=counts.value(0).toLongLong();state.pointCount=counts.value(1).toLongLong();state.screenCount=counts.value(2).toLongLong();
        transaction.commit();return Result::success(std::move(state));
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<QJsonObject> MySqlEngineeringSetupRepository::publicationImpact(QStringView projectId,QStringView revisionId)
{
    using Result=DbResult<QJsonObject>;
    try {
        m_impl->thread();
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        Transaction transaction(m_impl->db);
        const auto project=m_impl->projectRecord(projectId);
        const auto draft=m_impl->revisionRecord(projectId,revisionId);
        const auto base=project.activeRevisionId.isNull()?QStringLiteral(""):project.activeRevisionId;
        if(draft.status!=ProjectRevisionStatus::Draft||draft.basedOnRevisionId!=base)
            reject(DbErrorCode::Conflict,QStringLiteral("运行版本或草稿已变化，请重新检查发布影响"),
                QStringLiteral("PUBLICATION_IMPACT_BASE_CHANGED"));

        // All SQL identifiers and expressions below are fixed. Only revision IDs are bound.
        QJsonArray groups;
        QHash<QString,QString> channelNames;
        auto sourceNames=m_impl->query(QStringLiteral(
            "SELECT j.channel_id,j.channel_name FROM project_engineering_setups s "
            "JOIN JSON_TABLE(CONVERT(s.setup_json USING utf8mb4),'$.sources[*]' COLUMNS("
            "channel_id VARCHAR(64) PATH '$.channelId',channel_name VARCHAR(200) PATH '$.name')) j "
            "WHERE s.revision_id=? LIMIT 256"),{revisionId.toString()});
        while(sourceNames.next())channelNames.insert(sourceNames.value(0).toString(),sourceNames.value(1).toString());
        auto compare=[&](const QString &section,const QString &label,const QString &table,const QString &keys,
            const QString &equal,const QString &risk=QStringLiteral("0"),const QString &details=QString{}){
            const auto origin=QStringLiteral(" FROM %1 d LEFT JOIN %1 b ON b.revision_id=? AND (%2) WHERE d.revision_id=?").arg(table,keys);
            const auto removed=QStringLiteral(" FROM %1 b LEFT JOIN %1 d ON d.revision_id=? AND (%2) WHERE b.revision_id=? AND d.revision_id IS NULL").arg(table,keys);
            const QList<QVariant> versions{base,revisionId.toString()};
            auto rows=m_impl->query(QStringLiteral(
                "SELECT COALESCE(SUM(b.revision_id IS NULL),0),COALESCE(SUM(b.revision_id IS NOT NULL),0),"
                "COALESCE(SUM(CASE WHEN b.revision_id IS NOT NULL AND (%1) THEN 1 ELSE 0 END),0)").arg(risk)
                +origin+QStringLiteral(" AND (b.revision_id IS NULL OR NOT (%1))").arg(equal),versions);
            if(!rows.next())reject(DbErrorCode::Unavailable,"无法核对发布影响","PUBLICATION_IMPACT_READ");
            const int added=rows.value(0).toInt(),changed=rows.value(1).toInt(),sensitive=rows.value(2).toInt();
            auto deletions=m_impl->query(QStringLiteral("SELECT COUNT(*)")+removed,{revisionId.toString(),base});
            if(!deletions.next())reject(DbErrorCode::Unavailable,"无法核对移除范围","PUBLICATION_IMPACT_READ");
            const int deleted=deletions.value(0).toInt();
            if(!added&&!changed&&!deleted)return;

            QJsonArray examples;
            if(!details.isEmpty()&&changed){
                auto samples=m_impl->query(QStringLiteral("SELECT ")+details+origin
                    +QStringLiteral(" AND b.revision_id IS NOT NULL AND NOT (%1) AND (%2) LIMIT 6").arg(equal,risk),versions);
                while(samples.next())examples.append(QJsonObject{
                    {"name",(table=="project_channels"?channelNames.value(samples.value(0).toString(),samples.value(0).toString()):samples.value(0).toString()).left(200)},
                    {"before",samples.value(1).toString().left(600)},
                    {"after",samples.value(2).toString().left(600)}});
            }
            groups.append(QJsonObject{{"section",section},{"label",label},{"added",added},{"changed",changed},
                {"removed",deleted},{"sensitive",sensitive},{"examples",examples}});
        };
        compare("acquisition","采集通道","project_channels","d.channel_id=b.channel_id",
            "(d.node_id,d.channel_role,d.protocol_id,d.enabled,d.protocol_config) <=> (b.node_id,b.channel_role,b.protocol_id,b.enabled,b.protocol_config)",
            "1",
            "d.channel_id, CONCAT_WS(' · ',b.protocol_id,JSON_UNQUOTE(JSON_EXTRACT(b.protocol_config,'$.remoteAddress')),JSON_UNQUOTE(JSON_EXTRACT(b.protocol_config,'$.port')),CONCAT('公共地址 ',JSON_UNQUOTE(JSON_EXTRACT(b.protocol_config,'$.commonAddress'))),IF(b.enabled,'启用','停用')), CONCAT_WS(' · ',d.protocol_id,JSON_UNQUOTE(JSON_EXTRACT(d.protocol_config,'$.remoteAddress')),JSON_UNQUOTE(JSON_EXTRACT(d.protocol_config,'$.port')),CONCAT('公共地址 ',JSON_UNQUOTE(JSON_EXTRACT(d.protocol_config,'$.commonAddress'))),IF(d.enabled,'启用','停用'))");
        compare("acquisition","采集点位","logical_points","d.point_id=b.point_id",
            "(d.point_type,d.point_name,d.unit,d.iec104_inputs,d.history_policy,d.state_semantics) <=> (b.point_type,b.point_name,b.unit,b.iec104_inputs,b.history_policy,b.state_semantics)",
            "NOT (d.iec104_inputs <=> b.iec104_inputs)",
            "d.point_name, JSON_EXTRACT(b.iec104_inputs,'$[*].ioa'), JSON_EXTRACT(d.iec104_inputs,'$[*].ioa')");
        compare("acquisition","采集来源及导入设置","project_engineering_setups","1",
            "JSON_EXTRACT(CONVERT(d.setup_json USING utf8mb4),'$.sources') <=> JSON_EXTRACT(CONVERT(b.setup_json USING utf8mb4),'$.sources')","1");
        compare("other","工程设置、留史与图纸","project_engineering_setups","1",
            "JSON_REMOVE(CONVERT(d.setup_json USING utf8mb4),'$.generated','$.sources') <=> JSON_REMOVE(CONVERT(b.setup_json USING utf8mb4),'$.generated','$.sources')");
        const auto forwardPart=[&](const QString &label,const QString &path,const QString &risk,const QString &section=QStringLiteral("forwarding")){
            const auto select=QStringLiteral("SELECT JSON_EXTRACT(CONVERT(configuration_json USING utf8mb4),'$.%1') FROM project_forwarding_configs WHERE revision_id=?").arg(path);
            auto change=m_impl->query(QStringLiteral("SELECT NOT (COALESCE((%1), JSON_ARRAY()) <=> COALESCE((%1), JSON_ARRAY()))").arg(select),
                {revisionId.toString(),base});
            if(!change.next())reject(DbErrorCode::Unavailable,"无法核对转发发布影响","PUBLICATION_IMPACT_READ");
            if(change.value(0).toBool())groups.append(QJsonObject{{"section",section},{"label",label},
                {"added",0},{"changed",1},{"removed",0},{"sensitive",risk=="1"?1:0},{"examples",QJsonArray{}},{"configuration",true}});
        };
        forwardPart("转发目标及连接","destinations","1");
        forwardPart("转发逐点映射","mappings","0");
        forwardPart("转发地址区间","iec104Ranges","1");
        forwardPart("遥控遥调点位","controlPoints","1","acquisition");
        forwardPart("遥控遥调转发映射","controlMappings","1");
        compare("other","设备目录","project_equipment_directories","1","d.directory_json <=> b.directory_json");
        compare("other","点位归属","project_point_assignments","d.point_id=b.point_id",
            "(d.owner_type,d.owner_id) <=> (b.owner_type,b.owner_id)");
        compare("other","监控画面","project_screen_scenes","d.screen_id=b.screen_id","d.scene_json <=> b.scene_json");
        compare("other","告警规则","project_alarm_rules","d.rule_id=b.rule_id",
            "(d.node_id,d.rule_version,d.point_id,d.binding_id,d.channel_id,d.enabled,d.conditions_json) <=> (b.node_id,b.rule_version,b.point_id,b.binding_id,b.channel_id,b.enabled,b.conditions_json)");
        compare("other","计算配置","project_calculation_configs","1",
            "JSON_REMOVE(CONVERT(d.configuration_json USING utf8mb4),'$.revisionId') <=> JSON_REMOVE(CONVERT(b.configuration_json USING utf8mb4),'$.revisionId')");
        compare("other","控制策略","project_control_items","d.item_kind=b.item_kind AND d.item_id=b.item_id",
            "JSON_REMOVE(CONVERT(d.record_json USING utf8mb4),'$.configRevision','$.revisionId') <=> JSON_REMOVE(CONVERT(b.record_json USING utf8mb4),'$.configRevision','$.revisionId')");
        transaction.commit();
        return Result::success(QJsonObject{{"schemaVersion",1},{"projectId",projectId.toString()},
            {"revisionId",revisionId.toString()},{"revisionRowVersion",QString::number(draft.rowVersion)},
            {"activeRevisionId",base},{"projectRowVersion",QString::number(project.rowVersion)},{"groups",groups}});
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringSnapshot> MySqlEngineeringSetupRepository::siteSnapshot(QStringView projectId,QStringView revisionId)
{
    using Result=DbResult<EngineeringSnapshot>;
    try {
        m_impl->thread();
        if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId))
            reject(DbErrorCode::InvalidData,QStringLiteral("工程或修订 ID 无效"),QStringLiteral("ENGINEERING_QUERY_INVALID"));
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        Transaction transaction(m_impl->db);
        EngineeringSnapshot s;
        s.project=m_impl->projectRecord(projectId);
        s.revision=m_impl->revisionRecord(projectId,revisionId);
        s.setup=m_impl->setupRecord(projectId,revisionId);
        s.directory=m_impl->directory(projectId,revisionId);
        transaction.commit();
        return Result::success(std::move(s));
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringSnapshot> MySqlEngineeringSetupRepository::snapshot(QStringView projectId,QStringView revisionId) {
    using Result=DbResult<EngineeringSnapshot>;
    try {
        m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId))reject(DbErrorCode::InvalidData,QStringLiteral("工程或修订 ID 无效"),QStringLiteral("ENGINEERING_QUERY_INVALID"));
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));Transaction transaction(m_impl->db);
        EngineeringSnapshot s;s.project=m_impl->projectRecord(projectId);s.revision=m_impl->revisionRecord(projectId,revisionId);s.setup=m_impl->setupRecord(projectId,revisionId);
        if(QJsonDocument::fromJson(s.setup.setupJson).object()["generated"].toObject().contains("pointStorage"))
            reject(DbErrorCode::Conflict,"逐点来源基线须使用候选审阅流程","ENGINEERING_EXTERNAL_BASELINE_REQUIRES_STAGING");
        s.channels=m_impl->channels(projectId,revisionId);
        const auto quickRowLimit=engineeringQuickRowLimit(QJsonDocument::fromJson(s.setup.setupJson).object()["scheme"].toString());
        auto points=m_impl->query(QStringLiteral("SELECT point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics) FROM logical_points WHERE revision_id=? ORDER BY point_id LIMIT %1").arg(quickRowLimit + 1),{revisionId.toString()});
        while(points.next())s.points.append(m_impl->point(points,projectId,revisionId));
        if(s.channels.size()>256||s.points.size()>quickRowLimit)reject(DbErrorCode::InvalidData,QStringLiteral("当前工程超过自动组态预算，请继续使用详细配置"),QStringLiteral("ENGINEERING_SNAPSHOT_BUDGET"));
        s.directory=m_impl->directory(projectId,revisionId);
        s.screens = m_impl->screenRecords(projectId, revisionId);
        transaction.commit();return Result::success(std::move(s));
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<ForwardBackupInventory> MySqlEngineeringSetupRepository::forwardBackupInventory(
    QStringView projectId, QStringView revisionId, const ForwardConfigurationCaptureControl &control) {
    using Result = DbResult<ForwardBackupInventory>;
    try {
        m_impl->thread();
        auto check = [&] {
            QString error;
            if (!control.check(&error))
                reject(DbErrorCode::PermissionDenied, QStringLiteral("备份读取授权失效或操作中断"), error);
        };
        check();
        if (!equipment::isEquipmentIdentifier(projectId) || !equipment::isEquipmentIdentifier(revisionId))
            reject(DbErrorCode::InvalidData, QStringLiteral("工程或修订 ID 无效"), QStringLiteral("ENGINEERING_QUERY_INVALID"));
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        Transaction transaction(m_impl->db);
        ForwardBackupInventory result;
        result.project = m_impl->projectRecord(projectId);
        result.revision = m_impl->revisionRecord(projectId, revisionId);
        result.setup = m_impl->setupRecord(projectId, revisionId);
        if (control.auxiliary && !result.setup.rowVersion) {
            // Manually modeled revisions can predate engineering input records.
            result.setup.rowVersion = 1;
            result.setup.setupJson = QJsonDocument(emptyEngineeringSetup(projectId,u"auxiliary")).toJson(QJsonDocument::Compact);
        }
        auto channels = m_impl->query(QStringLiteral("SELECT channel_id,node_id,channel_role,protocol_id,enabled,row_version,protocol_config,created_at,updated_at FROM project_channels WHERE revision_id=? ORDER BY channel_id LIMIT 257"), {revisionId.toString()});
        while (channels.next()) {
            Channel c; c.projectId = projectId.toString(); c.revisionId = revisionId.toString();
            c.channelId = channels.value(0).toString(); c.nodeId = channels.value(1).toString();
            c.protocolId = channels.value(3).toString(); c.enabled = channels.value(4).toBool(); c.rowVersion = channels.value(5).toULongLong();
            c.createdAtUtc = utc(channels.value(7)); c.updatedAtUtc = utc(channels.value(8));
            if (!channels.value(6).isNull()) { Iec104ClientSettings settings;
                if (!decodeIec104ClientSettings(channels.value(6).toByteArray(), &settings))
                    reject(DbErrorCode::InvalidData, QStringLiteral("通道参数无效"), QStringLiteral("ENGINEERING_CHANNEL_INVALID"));
                c.iec104Client = settings;
            }
            if (!parseChannelRole(channels.value(2).toString(), &c.role) || !validateChannel(c))
                reject(DbErrorCode::InvalidData, QStringLiteral("通道记录无效"), QStringLiteral("ENGINEERING_CHANNEL_INVALID"));
            result.channels.append(std::move(c));
        }
        if (result.channels.size() > 256)
            reject(DbErrorCode::CapacityExceeded, QStringLiteral("通道目录超过预算"), QStringLiteral("ENGINEERING_CHANNEL_BUDGET"));
        check();
        auto points = m_impl->query(QStringLiteral("SELECT point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics),created_at,updated_at FROM logical_points WHERE revision_id=? ORDER BY point_id LIMIT 200001"), {revisionId.toString()});
        while (points.next()) {
            if (result.points.size() >= MaximumForwardEngineeringRows)
                reject(DbErrorCode::CapacityExceeded, QStringLiteral("点目录超过预算"), QStringLiteral("ENGINEERING_SNAPSHOT_BUDGET"));
            if (result.points.size() % 256 == 0) check();
            auto point = m_impl->point(points, projectId, revisionId);
            point.createdAtUtc = utc(points.value(9)); point.updatedAtUtc = utc(points.value(10));
            result.points.append(std::move(point));
        }
        auto baselines = m_impl->query("SELECT " + m_impl->baselineColumns + " FROM project_engineering_point_baselines WHERE revision_id=? ORDER BY point_id LIMIT 200001", {revisionId.toString()});
        while (baselines.next()) {
            if (result.baselines.size() >= MaximumForwardEngineeringRows)
                reject(DbErrorCode::CapacityExceeded, QStringLiteral("来源基线超过预算"), QStringLiteral("ENGINEERING_BASELINE_BUDGET"));
            if (result.baselines.size() % 256 == 0) check();
            result.baselines.append(m_impl->baseline(baselines, projectId, revisionId));
        }
        check();
        auto forwarding = m_impl->query(QStringLiteral("SELECT row_version,CASE WHEN OCTET_LENGTH(configuration_json)<=134217728 THEN configuration_json END FROM project_forwarding_configs WHERE revision_id=?"), {revisionId.toString()});
        if (forwarding.next()) {
            ForwardingConfigurationRecord record{projectId.toString(), revisionId.toString(), forwarding.value(0).toULongLong(), forwarding.value(1).toByteArray(), {}};
            record.sha256 = QCryptographicHash::hash(record.configurationJson, QCryptographicHash::Sha256);
            result.forwarding = std::move(record);
        }
        auto directory=m_impl->directory(projectId,revisionId);
        if(directory.rowVersion)result.directory=std::move(directory);
        auto assignmentSet=m_impl->query("SELECT row_version FROM project_point_assignment_sets WHERE revision_id=?",{revisionId.toString()});
        if(assignmentSet.next())result.assignments=equipment::PointAssignmentRecord{projectId.toString(),revisionId.toString(),assignmentSet.value(0).toULongLong(),{}};
        auto assignments=m_impl->query("SELECT point_id,owner_type,owner_id,row_version FROM project_point_assignments WHERE revision_id=? ORDER BY point_id LIMIT 200001",{revisionId.toString()});
        while(assignments.next()) {
            if(!result.assignments||result.assignments->assignments.size()>=equipment::MaximumPublishedScopePoints)
                reject(DbErrorCode::InvalidData,QStringLiteral("点归属范围或数量无效"),QStringLiteral("FORWARD_BACKUP_ASSIGNMENTS_INVALID"));
            if(result.assignments->assignments.size()%256==0)check();
            result.assignments->assignments.append({assignments.value(0).toString(),assignments.value(1).toString(),assignments.value(2).toString(),assignments.value(3).toULongLong()});
        }
        QString error;
        if (control.auxiliary) result.auxiliary = m_impl->auxiliaryConfiguration(result.revision);
        if (!validateForwardBackupInventory(result, &error))
            reject(DbErrorCode::InvalidData, QStringLiteral("备份候选范围或引用无法核验"), error);
        check(); transaction.commit(); check();
        return Result::success(std::move(result));
    } catch (const Failure &e) { return Result::failure(e.error); }
}

DbResult<PublishedConfigurationPage> MySqlEngineeringSetupRepository::publishedPage(
    QStringView projectId,QStringView revisionId,const PublishedConfigurationQuery &filter) {
    using Result=DbResult<PublishedConfigurationPage>;
    try {
        m_impl->thread();
        const auto validId=[](QStringView id){return id.isEmpty()||equipment::isEquipmentIdentifier(id);};
        bool validText=filter.text.size()<=128;
        for(const auto c:filter.text)validText&=!c.isNull()&&c.unicode()>=32;
        if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId)
            ||!validId(filter.afterPointId)||!validId(filter.channelId)||!validId(filter.equipmentId)
            ||!validText||filter.limit<1||filter.limit>100||(!filter.afterPointId.isEmpty()&&!filter.expectedRevisionRowVersion)
            ||filter.pageNumber<0||(filter.pageNumber&&!filter.afterPointId.isEmpty())||(filter.lastPage&&!filter.pageNumber)
            ||(!filter.pointKind.isEmpty()&&(!filter.pageNumber||(filter.pointKind!=u"signal"
                &&filter.pointKind!=u"measurement"&&filter.pointKind!=u"other"))))
            reject(DbErrorCode::InvalidData,QStringLiteral("点目录分页条件无效"),QStringLiteral("ENGINEERING_PAGE_INVALID"));
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        Transaction transaction(m_impl->db);
        PublishedConfigurationPage result;
        result.project=m_impl->projectRecord(projectId);
        result.revision=m_impl->revisionRecord(projectId,revisionId);
        if(result.project.activeRevisionId!=revisionId||result.revision.status!=ProjectRevisionStatus::Published
            ||(filter.expectedRevisionRowVersion&&filter.expectedRevisionRowVersion!=result.revision.rowVersion))
            reject(DbErrorCode::Conflict,QStringLiteral("已发布修订变化，请重新读取"),QStringLiteral("ENGINEERING_PUBLISHED_CHANGED"));
        result.channels=m_impl->channels(projectId,revisionId);
        result.directory=m_impl->directory(projectId,revisionId);
        if(!filter.channelId.isEmpty()&&std::none_of(result.channels.cbegin(),result.channels.cend(),[&](const Channel &c){return c.channelId==filter.channelId;}))
            reject(DbErrorCode::NotFound,QStringLiteral("已发布通道不存在"),QStringLiteral("ENGINEERING_CHANNEL_NOT_FOUND"));
        auto count=m_impl->query(QStringLiteral("SELECT COUNT(*) FROM logical_points WHERE revision_id=?"),{revisionId.toString()});
        if(!count.next()||count.value(0).toULongLong()>200000)
            reject(DbErrorCode::InvalidData,QStringLiteral("已发布目录超过20万点预算"),QStringLiteral("ENGINEERING_PAGE_BUDGET"));
        result.pointCount=count.value(0).toLongLong();
        QString where=QStringLiteral(" WHERE revision_id=?");
        QList<QVariant> values{revisionId.toString()};
        if(!filter.afterPointId.isEmpty()){
            where+=QStringLiteral(" AND point_id>?");
            values.append(filter.afterPointId);
        }
        if(filter.pointKind==u"signal")where+=QStringLiteral(" AND point_type IN ('single_point','double_point')");
        if(filter.pointKind==u"measurement")where+=QStringLiteral(" AND point_type='analog'");
        if(filter.pointKind==u"other")where+=QStringLiteral(" AND point_type NOT IN ('single_point','double_point','analog')");
        if(!filter.channelId.isEmpty()){
            // Binding objects are encoded canonically; use JSON membership,
            // never text matching against the serialized input document.
            where+=QStringLiteral(" AND JSON_CONTAINS(iec104_inputs, JSON_OBJECT('channelId', ?))");
            values.append(filter.channelId);
        }
        if(!filter.text.isEmpty()){
            // LOCATE gives literal matching for %, _ and backslashes as well.
            where+=QStringLiteral(" AND (LOCATE(LOWER(?),LOWER(CONVERT(point_id USING utf8mb4)))>0 OR LOCATE(LOWER(?),LOWER(point_name))>0)");
            values.append(filter.text);values.append(filter.text);
        }
        if(!filter.equipmentId.isEmpty()){
            equipment::EquipmentDirectory directory;
            if(!result.directory.rowVersion||!equipment::decodeEquipmentDirectory(result.directory.directoryJson,&directory))
                reject(DbErrorCode::NotFound,QStringLiteral("已发布设备不存在"),QStringLiteral("ENGINEERING_EQUIPMENT_NOT_FOUND"));
            const auto device=std::find_if(directory.equipment.cbegin(),directory.equipment.cend(),[&](const auto &d){return d.equipmentId==filter.equipmentId;});
            if(device==directory.equipment.cend())reject(DbErrorCode::NotFound,QStringLiteral("已发布设备不存在"),QStringLiteral("ENGINEERING_EQUIPMENT_NOT_FOUND"));
            QStringList placeholders;
            for(const auto &binding:device->pointBindings){placeholders.append(QStringLiteral("?"));values.append(binding.pointId);}
            where+=placeholders.isEmpty()?QStringLiteral(" AND 1=0"):QStringLiteral(" AND point_id IN (")+placeholders.join(',')+QStringLiteral(")");
        }
        int offset=0;
        if(filter.pageNumber){
            result.totalCount=result.pointCount;
            if(!filter.channelId.isEmpty()||!filter.equipmentId.isEmpty()||!filter.text.isEmpty()||!filter.pointKind.isEmpty()){
                auto filtered=m_impl->query(QStringLiteral("SELECT COUNT(*) FROM logical_points")+where,values);
                if(!filtered.next()||filtered.value(0).toULongLong()>quint64(result.pointCount))
                    reject(DbErrorCode::Unavailable,QStringLiteral("无法读取分页统计"),QStringLiteral("ENGINEERING_PAGE_COUNT"));
                result.totalCount=filtered.value(0).toLongLong();
            }
            result.totalPages=qMax(1,int((result.totalCount+filter.limit-1)/filter.limit));
            result.pageNumber=filter.lastPage?result.totalPages:qMin(filter.pageNumber,result.totalPages);
            offset=(result.pageNumber-1)*filter.limit;
        }
        const bool sortByAddress=filter.pageNumber&&!filter.channelId.isEmpty()&&!filter.pointKind.isEmpty();
        if(sortByAddress)values.append(filter.channelId);
        values.append(filter.limit+1);
        if(offset)values.append(offset-1);
        const auto order=sortByAddress?pointAddressOrderSql(QStringLiteral("logical_points")):QStringLiteral(" ORDER BY point_id");
        auto points=m_impl->query(QStringLiteral("SELECT point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics) FROM logical_points")
            +where+order+QStringLiteral(" LIMIT ?")+(offset?QStringLiteral(" OFFSET ?"):QString{}),values);
        if(offset&&points.next())result.afterPointId=points.value(0).toString();
        while(points.next())result.points.append(m_impl->point(points,projectId,revisionId));
        const bool truncated=result.points.size()>filter.limit;
        if(truncated)result.points.removeLast();
        if(!result.points.isEmpty()&&(filter.pageNumber?result.pageNumber<result.totalPages:truncated))
            result.nextAfterPointId=result.points.last().pointId;
        transaction.commit();return Result::success(std::move(result));
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringWriteResult> MySqlEngineeringSetupRepository::initialize(QStringView projectId,QStringView revisionId,quint64 expectedProjectVersion,QStringView name,QStringView scheme,const EngineeringWriteContext &context,const QJsonObject &stationInfo) {
    using Result=DbResult<EngineeringWriteResult>;
    try {
        m_impl->thread();validateContext(context);if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId)||!expectedProjectVersion)reject(DbErrorCode::InvalidData,QStringLiteral("初始化标识无效"),QStringLiteral("ENGINEERING_INITIALIZE_INVALID"));
        auto initial=emptyEngineeringSetup(projectId,scheme);if(!stationInfo.isEmpty()){if(!validateStationInfo(stationInfo)||stationInfo.value("name")!=name.toString())reject(DbErrorCode::InvalidData,QStringLiteral("站点信息无效"),QStringLiteral("ENGINEERING_STATION_INVALID"));initial.insert("stationInfo",stationInfo);}QJsonObject checked;if(!decodeEngineeringSetup(QJsonDocument(initial).toJson(QJsonDocument::Compact),&checked))reject(DbErrorCode::InvalidData,QStringLiteral("工程用途无效"),QStringLiteral("ENGINEERING_SCHEME_INVALID"));
        Transaction transaction(m_impl->db);auto p=m_impl->projectRecord(projectId,true);
        if(auto replay=m_impl->replay(projectId,context,u"initialize")){transaction.commit();return Result::success(*replay);}
        if(p.rowVersion!=expectedProjectVersion||p.status!=ProjectStatus::PendingActivation||!p.activeRevisionId.isEmpty())reject(DbErrorCode::Conflict,QStringLiteral("工程已配置或基线已变化，请继续当前工程"),QStringLiteral("ENGINEERING_INITIALIZE_CONFLICT"));
        p.name=name.toString().trimmed();if(!validateProject(p))reject(DbErrorCode::InvalidData,QStringLiteral("工程名称无效"),QStringLiteral("ENGINEERING_NAME_INVALID"));
        auto existing=m_impl->query(QStringLiteral("SELECT 1 FROM project_engineering_setups s JOIN project_revisions r ON r.revision_id=s.revision_id WHERE r.project_id=? LIMIT 1"),{projectId.toString()});
        if(existing.next())reject(DbErrorCode::Conflict,QStringLiteral("工程已经初始化，请继续已有草稿"),QStringLiteral("ENGINEERING_ALREADY_INITIALIZED"));
        auto revisions=m_impl->query(QStringLiteral("SELECT revision_id FROM project_revisions WHERE revision_id=? AND project_id=? FOR UPDATE"),{revisionId.toString(),projectId.toString()});
        quint64 revisionVersion=1;
        if(revisions.next()){const auto r=m_impl->revisionRecord(projectId,revisionId,true);if(r.status!=ProjectRevisionStatus::Draft||!r.basedOnRevisionId.isEmpty()||r.rowVersion==std::numeric_limits<quint64>::max())reject(DbErrorCode::Conflict,QStringLiteral("已有修订不可用于初始化"),QStringLiteral("ENGINEERING_INITIALIZE_REVISION_CONFLICT"));revisionVersion=r.rowVersion+1;m_impl->advanceRevision(revisionId);}
        else {auto maximum=m_impl->query(QStringLiteral("SELECT COALESCE(MAX(revision_number),0) FROM project_revisions WHERE project_id=?"),{projectId.toString()});maximum.next();const auto number=maximum.value(0).toULongLong();
            if(number==std::numeric_limits<quint64>::max())reject(DbErrorCode::InvalidData,QStringLiteral("修订号已达上限"),QStringLiteral("ENGINEERING_VERSION_EXHAUSTED"));
            m_impl->query(QStringLiteral("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES(?,?,NULL,?,'draft',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),
                {revisionId.toString(),projectId.toString(),QVariant::fromValue(number+1),QStringLiteral("创建工程配置")});}
        m_impl->query(QStringLiteral("UPDATE projects SET name=?,row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE project_id=?"),{p.name,projectId.toString()});
        m_impl->writeSetup(revisionId,1,QJsonDocument(initial).toJson(QJsonDocument::Compact));
        const auto result=m_impl->receipt(projectId,revisionId,QStringLiteral("initialize"),1,revisionVersion,context);authorize(context);transaction.commit();return Result::success(result);
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringWriteResult> MySqlEngineeringSetupRepository::save(const EngineeringInputState &snapshot,quint64 expectedSetupVersion,const QByteArray &data,const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringWriteResult>;
    try {
        m_impl->thread();validateContext(context);QJsonObject input,previous;
        if(expectedSetupVersion!=snapshot.setup.rowVersion||!decodeEngineeringSetup(data,&input)||input.value("projectId").toString()!=snapshot.project.projectId)
            reject(DbErrorCode::InvalidData,QStringLiteral("工程输入或预期版本无效"),QStringLiteral("ENGINEERING_INPUT_INVALID"));
        if(snapshot.setup.rowVersion){
            if(!decodeEngineeringSetup(snapshot.setup.setupJson,&previous))reject(DbErrorCode::InvalidData,QStringLiteral("工程原始类型无法核验"),QStringLiteral("ENGINEERING_SETUP_INVALID"));
            if(input.value("scheme")!=previous.value("scheme"))reject(DbErrorCode::Conflict,QStringLiteral("工程创建后不能修改业务类型"),QStringLiteral("ENGINEERING_SCHEME_IMMUTABLE"));
        }
        if(previous.contains("stationInfo")&&!input.contains("stationInfo"))reject(DbErrorCode::InvalidData,QStringLiteral("已初始化站点信息不可移除"),QStringLiteral("ENGINEERING_STATION_REQUIRED"));
        if(previous.contains("historyRetentionDays")&&!input.contains("historyRetentionDays"))reject(DbErrorCode::InvalidData,QStringLiteral("已设置的历史数据保存期限不可移除"),QStringLiteral("ENGINEERING_HISTORY_RETENTION_REQUIRED"));
        if(input.value("generated").toObject()!=previous.value("generated").toObject())reject(DbErrorCode::InvalidData,QStringLiteral("生成来源不可由客户端改写"),QStringLiteral("ENGINEERING_GENERATED_READ_ONLY"));
        // Upgrade legacy structural provenance from the authoritative previous
        // input, before allowing connection/mapping-only completion. Never take
        // a client-supplied fingerprint as evidence of unchanged originals.
        auto baseline=previous.value("generated").toObject();
        if(previous.contains("auxiliaryDraft")&&!baseline.isEmpty()&&!baseline.contains("structureInputSha256")){
            if(baseline.value("inputSha256").toString().toLatin1()!=engineeringDigest(engineeringEditableSetup(previous)))
                reject(DbErrorCode::Conflict,QStringLiteral("旧结构来源已变化，请先核对原件"),QStringLiteral("ENGINEERING_STRUCTURE_PROVENANCE_REQUIRED"));
            baseline["structureInputSha256"]=QString::fromLatin1(engineeringStructureDigest(previous));input["generated"]=baseline;
        }
        // Remember server-verified drawing-only changes without marking the
        // whole input generated before the location plan actually succeeds.
        if(input.value("scheme")=="auxiliary"&&!baseline.isEmpty()){
            auto before=engineeringEditableSetup(previous),after=engineeringEditableSetup(input);
            const auto previousHash=engineeringDigest(before);
            const bool current=baseline.value("inputSha256").toString().toLatin1()==previousHash
                ||baseline.value("locationInputSha256").toString().toLatin1()==previousHash;
            before.remove("drawings");after.remove("drawings");
            baseline.remove("locationInputSha256");
            const auto nextHash=engineeringDigest(engineeringEditableSetup(input));
            if(current&&before==after&&nextHash!=baseline.value("inputSha256").toString().toLatin1())baseline["locationInputSha256"]=QString::fromLatin1(nextHash);
            input["generated"]=baseline;
        }
        const auto storedData=QJsonDocument(input).toJson(QJsonDocument::Compact);
        Transaction transaction(m_impl->db);m_impl->projectRecord(snapshot.project.projectId,true);
        if(auto replay=m_impl->replay(snapshot.project.projectId,context,u"save")){transaction.commit();return Result::success(*replay);}
        m_impl->verify(snapshot);m_impl->writeSetup(snapshot.revision.revisionId,expectedSetupVersion+1,storedData);m_impl->advanceRevision(snapshot.revision.revisionId);
        if(input.contains("stationInfo")&&input.value("stationInfo").toObject().value("name")!=previous.value("stationInfo").toObject().value("name"))
            m_impl->query(QStringLiteral("UPDATE projects SET name=?,row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE project_id=?"),{input.value("stationInfo").toObject().value("name").toString(),snapshot.project.projectId});
        const auto result=m_impl->receipt(snapshot.project.projectId,snapshot.revision.revisionId,QStringLiteral("save"),expectedSetupVersion+1,snapshot.revision.rowVersion+1,context);
        authorize(context);transaction.commit();return Result::success(result);
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringWriteResult> MySqlEngineeringSetupRepository::importForwardConfiguration(
    const EngineeringInputState &target,const ForwardBackupInventory &source,QByteArrayView zipSha256,const QHash<QString,QString> &nodeMap,
    const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringWriteResult>;
    try {
        m_impl->thread();validateContext(context);
        const auto binding=forwardImportRequestSha256(target,zipSha256,nodeMap,source.auxiliary.has_value());
        if(binding.isEmpty()||binding!=context.requestSha256)
            reject(DbErrorCode::InvalidData,"导入请求绑定无效","FORWARD_IMPORT_BINDING_INVALID");
        Transaction transaction(m_impl->db);m_impl->projectRecord(target.project.projectId,true);
        const bool auxiliary = source.auxiliary.has_value();
        // An auxiliary restore initializes a separate revision with a stable identity.
        const auto revision = auxiliary ? context.operationId : target.revision.revisionId;
        const auto action = auxiliary ? QStringLiteral("initialize") : QStringLiteral("forwardImport");
        if(auto replay=m_impl->replay(target.project.projectId,context,action)){
            if(replay->operation.revisionId!=revision)
                reject(DbErrorCode::Conflict,"原操作属于不同修订","ENGINEERING_OPERATION_CONFLICT");
            transaction.commit();return Result::success(*replay);
        }
        if((!auxiliary && !target.setup.rowVersion)||target.setup.rowVersion==std::numeric_limits<quint64>::max())
            reject(DbErrorCode::InvalidData,"目标输入版本无效","FORWARD_IMPORT_TARGET_INVALID");
        ForwardBackupInventory candidate;QString error;
        auto draft = auxiliary ? m_impl->createRestoreDraft(target, revision) : target.revision;
        if(!prepareForwardConfigurationImport(source,target.project,draft,auxiliary ? 1 : target.setup.rowVersion+1,nodeMap,&candidate,&error))
            reject(DbErrorCode::InvalidData,"导入配置或节点映射无效",error);
        if (!auxiliary) {
            QJsonObject current;
            if(!decodeEngineeringSetup(target.setup.setupJson,&current))
                reject(DbErrorCode::Conflict,"目标工程已有配置","FORWARD_IMPORT_TARGET_NOT_EMPTY");
            if(current.value("historyRecordingEnabled")==QJsonValue(false))current.remove("historyRecordingEnabled");
            if(current!=emptyEngineeringSetup(target.project.projectId,u"forward"))
                reject(DbErrorCode::Conflict,"目标工程已有配置","FORWARD_IMPORT_TARGET_NOT_EMPTY");
            m_impl->verify(target);authorize(context);
            const auto countsSql=QStringLiteral("SELECT (SELECT COUNT(*) FROM project_channels WHERE revision_id=?),"
                "(SELECT COUNT(*) FROM logical_points WHERE revision_id=?),(SELECT COUNT(*) FROM project_forwarding_configs WHERE revision_id=?),"
                "(SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id=?),(SELECT COUNT(*) FROM project_equipment_directories WHERE revision_id=?),"
                "(SELECT COUNT(*) FROM project_point_assignment_sets WHERE revision_id=?),(SELECT COUNT(*) FROM project_point_assignments WHERE revision_id=?),"
                "(SELECT COUNT(*) FROM project_screen_scenes WHERE revision_id=?),(SELECT COUNT(*) FROM project_calculation_configs WHERE revision_id=?)");
            auto counts=m_impl->query(countsSql,{revision,revision,revision,revision,revision,revision,revision,revision,revision});
            if(!counts.next())reject(DbErrorCode::Unavailable,"无法读取目标工程","FORWARD_IMPORT_TARGET_INVALID");
            for(int i=0;i<9;++i)if(counts.value(i).toULongLong())
                reject(DbErrorCode::Conflict,"目标工程已有配置","FORWARD_IMPORT_TARGET_NOT_EMPTY");
            auto staged=m_impl->query("SELECT task_id FROM project_engineering_staging_tasks WHERE project_id=? LIMIT 33",{target.project.projectId});
            QStringList stagedIds;while(staged.next())stagedIds.append(staged.value(0).toString());
            if(stagedIds.size()>32)reject(DbErrorCode::CapacityExceeded,"候选任务超过预算","ENGINEERING_STAGING_BUDGET");
            for(const auto &id:stagedIds){auto task=m_impl->stagedTask(target.project.projectId,id);
                if(task&&task->revisionId==revision)reject(DbErrorCode::Conflict,"目标工程存在候选任务","FORWARD_IMPORT_TARGET_NOT_EMPTY");}
        }
        for(const auto &c:candidate.channels){authorize(context);
            m_impl->query("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)",
                {revision,c.channelId,c.nodeId,channelRoleName(c.role),c.protocolId,c.enabled,c.iec104Client?QVariant(QString::fromUtf8(encodeIec104ClientSettings(*c.iec104Client))):QVariant{}});}
        QStringList rows;QList<QVariant> values;qsizetype size=0;
        const auto flushPoints=[&]{if(rows.isEmpty())return;authorize(context);m_impl->query(QStringLiteral("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,state_semantics) VALUES")+rows.join(','),values);rows.clear();values.clear();size=0;};
        for(const auto &p:candidate.points){
            QList<QVariant> row{revision,p.pointId,logicalPointTypeName(p.type),p.name,p.unit,QString::fromUtf8(encodeIec104InputBindings(p.iec104Inputs)),
                p.historyPolicy?QVariant(QString::fromUtf8(encodeHistoryRecordPolicy(*p.historyPolicy))):QVariant{},
                p.stateSemantics?QVariant(QString::fromUtf8(encodeSinglePointStateSemantics(*p.stateSemantics))):QVariant{}};
            qsizetype bytes=256;for(const auto &v:row)if(!v.isNull())bytes+=v.toString().toUtf8().size()*2+16;
            if(bytes>4*1024*1024)reject(DbErrorCode::CapacityExceeded,"点记录超出容量","FORWARD_IMPORT_POINT_BUDGET");
            if(rows.size()>=128||size+bytes>4*1024*1024)flushPoints();
            rows.append("(?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,?)");values.append(row);size+=bytes;
        }
        flushPoints();
        for(qsizetype start=0;start<candidate.baselines.size();start+=128){authorize(context);m_impl->writeBaselineBatch(candidate.baselines.mid(start,128));}
        if(candidate.directory)m_impl->query("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?)",{revision,candidate.directory->directoryJson});
        if(candidate.assignments){
            m_impl->query("INSERT INTO project_point_assignment_sets(revision_id,row_version) VALUES(?,1)",{revision});
            QStringList assignmentRows;QList<QVariant> assignmentValues;
            const auto flushAssignments=[&]{if(assignmentRows.isEmpty())return;authorize(context);m_impl->query("INSERT INTO project_point_assignments(revision_id,point_id,owner_type,owner_id,row_version) VALUES "+assignmentRows.join(','),assignmentValues);assignmentRows.clear();assignmentValues.clear();};
            for(const auto &a:candidate.assignments->assignments){if(assignmentRows.size()>=128)flushAssignments();
                assignmentRows.append("(?,?,?,?,1)");assignmentValues.append({revision,a.pointId,a.ownerType,a.ownerId});}
            flushAssignments();
        }
        if(candidate.forwarding)m_impl->query("INSERT INTO project_forwarding_configs(revision_id,row_version,configuration_json) VALUES(?,1,?)",{revision,candidate.forwarding->configurationJson});
        if (candidate.auxiliary) m_impl->installAuxiliaryConfiguration(*candidate.auxiliary, context);
        m_impl->writeSetup(revision,candidate.setup.rowVersion,candidate.setup.setupJson);m_impl->advanceRevision(revision);
        const auto result=m_impl->receipt(target.project.projectId,revision,action,candidate.setup.rowVersion,candidate.revision.rowVersion,context,auxiliary?QStringLiteral("auxiliaryRestore"):QString{});
        authorize(context);transaction.commit();return Result::success(result);
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringWriteResult> MySqlEngineeringSetupRepository::generate(const EngineeringSnapshot &snapshot,const EngineeringPlan &plan,const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringWriteResult>;
    try {
        m_impl->thread();validateContext(context);if(!plan.ready||plan.sha256.size()!=64)reject(DbErrorCode::InvalidData,QStringLiteral("生成计划尚有阻断项"),QStringLiteral("ENGINEERING_NOT_READY"));
        QJsonObject input;if(!decodeEngineeringSetup(snapshot.setup.setupJson,&input))reject(DbErrorCode::InvalidData,QStringLiteral("生成输入无效"),QStringLiteral("ENGINEERING_INPUT_INVALID"));
        input.insert("generated",plan.projection.generated);const auto data=QJsonDocument(input).toJson(QJsonDocument::Compact);QJsonObject checked;
        if(!decodeEngineeringSetup(data,&checked))reject(DbErrorCode::InvalidData,QStringLiteral("生成来源超过预算"),QStringLiteral("ENGINEERING_GENERATED_INVALID"));
        if(!auxiliarySiteReferences(checked.value("auxiliarySites").toObject(),plan.projection.directory))
            reject(DbErrorCode::InvalidData,QStringLiteral("生成结果与现场模型引用冲突"),QStringLiteral("AUXILIARY_SITE_REFERENCE_INVALID"));
        QMap<QString,LogicalPoint> points;for(const auto &p:plan.projection.points){if(!validateLogicalPoint(p)||p.projectId!=snapshot.project.projectId||p.revisionId!=snapshot.revision.revisionId||points.contains(p.pointId))reject(DbErrorCode::InvalidData,QStringLiteral("生成点位无法核验"),QStringLiteral("ENGINEERING_PROJECTION_INVALID"));points.insert(p.pointId,p);}
        QMap<QString,Channel> channels;for(const auto &c:plan.projection.channels){if(!validateChannel(c)||c.projectId!=snapshot.project.projectId||c.revisionId!=snapshot.revision.revisionId||channels.contains(c.channelId))reject(DbErrorCode::InvalidData,QStringLiteral("生成通道无法核验"),QStringLiteral("ENGINEERING_PROJECTION_INVALID"));channels.insert(c.channelId,c);}
        for(const auto &p:points)for(const auto &b:p.iec104Inputs)if(!channels.contains(b.channelId))reject(DbErrorCode::InvalidData,QStringLiteral("生成点引用缺少通道"),QStringLiteral("ENGINEERING_REFERENCE_INVALID"));
        const auto directory=equipment::encodeEquipmentDirectory(plan.projection.directory);if(directory.isEmpty()||plan.projection.directory.projectId!=snapshot.project.projectId)reject(DbErrorCode::InvalidData,QStringLiteral("生成设备目录无法核验"),QStringLiteral("ENGINEERING_DIRECTORY_INVALID"));
        for(const auto &r:equipment::equipmentPointReferences(plan.projection.directory)){if(!points.contains(r.pointId))reject(DbErrorCode::InvalidData,QStringLiteral("设备绑定点缺失"),QStringLiteral("ENGINEERING_REFERENCE_INVALID"));
            equipment::PointSemantic semantic;if(!equipment::parsePointSemantic(logicalPointTypeName(points.value(r.pointId).type),&semantic)||!r.allowedPointTypes.contains(semantic)||(!r.unit.isEmpty()&&r.unit!=points.value(r.pointId).unit))reject(DbErrorCode::InvalidData,QStringLiteral("设备槽类型或单位与点位不匹配"),QStringLiteral("ENGINEERING_REFERENCE_INVALID"));}
        qsizetype screenBytes=0;
        for(const auto &s:plan.projection.screens){screenBytes+=s.sceneJson.size();if(screenBytes>screens::MaximumScreenListBytes||!screens::validateScreenSceneRecord(s)||s.projectId!=snapshot.project.projectId||s.revisionId!=snapshot.revision.revisionId)reject(DbErrorCode::InvalidData,QStringLiteral("生成画面无法核验或总容量超过预算"),QStringLiteral("ENGINEERING_SCREEN_INVALID"));
            QJsonObject scene;screens::decodeScreenScene(s.sceneJson,&scene);if(!screens::validateScreenEquipmentReferences(scene,plan.projection.directory))reject(DbErrorCode::InvalidData,QStringLiteral("画面设备或位置引用无效"),QStringLiteral("ENGINEERING_REFERENCE_INVALID"));for(const auto &r:screens::screenPointReferences(scene)){if(!points.contains(r.pointId))reject(DbErrorCode::InvalidData,QStringLiteral("画面绑定点缺失"),QStringLiteral("ENGINEERING_REFERENCE_INVALID"));bool belongs=false;for(const auto &b:points.value(r.pointId).iec104Inputs)belongs|=channels.value(b.channelId).nodeId==r.nodeId;if(!belongs)reject(DbErrorCode::InvalidData,QStringLiteral("画面节点与点来源不匹配"),QStringLiteral("ENGINEERING_REFERENCE_INVALID"));}}
        Transaction transaction(m_impl->db);m_impl->projectRecord(snapshot.project.projectId,true);
        if(auto replay=m_impl->replay(snapshot.project.projectId,context,u"generate")){transaction.commit();return Result::success(*replay);}
        if(input["scheme"]=="central"||input["scheme"]=="forward"){auto staged=m_impl->query("SELECT task_id FROM project_engineering_staging_tasks WHERE project_id=? LIMIT 33",{snapshot.project.projectId});QStringList ids;while(staged.next())ids.append(staged.value(0).toString());if(ids.size()>32)reject(DbErrorCode::CapacityExceeded,"候选任务超过预算","ENGINEERING_STAGING_BUDGET");for(const auto &id:ids){const auto task=m_impl->stagedTask(snapshot.project.projectId,id);if(task&&task->revisionId==snapshot.revision.revisionId)reject(DbErrorCode::Conflict,"已有候选审阅流程，请完成准备与核验后提交草稿","ENGINEERING_REVIEW_GENERATION_NOT_IMPLEMENTED");}}
        m_impl->verify(snapshot);
        if(!plan.projection.locationsOnly)for(const auto &c:channels)m_impl->query(QStringLiteral("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?) ON DUPLICATE KEY UPDATE node_id=VALUES(node_id),channel_role=VALUES(channel_role),protocol_id=VALUES(protocol_id),enabled=VALUES(enabled),protocol_config=VALUES(protocol_config),row_version=row_version+1,updated_at=UTC_TIMESTAMP(6)"),
            {c.revisionId,c.channelId,c.nodeId,channelRoleName(c.role),c.protocolId,c.enabled,c.iec104Client?QVariant(QString::fromUtf8(encodeIec104ClientSettings(*c.iec104Client))):QVariant{}});
        // Keep the same all-or-nothing transaction and per-row UPSERT/version
        // semantics, with bounded statements rather than 30k prepare/exec pairs.
        const auto pointInsert=QStringLiteral("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,state_semantics) VALUES");
        const auto pointUpdate=QStringLiteral(" ON DUPLICATE KEY UPDATE point_type=VALUES(point_type),point_name=VALUES(point_name),unit=VALUES(unit),iec104_inputs=VALUES(iec104_inputs),history_policy=VALUES(history_policy),state_semantics=VALUES(state_semantics),row_version=row_version+1,updated_at=UTC_TIMESTAMP(6)");
        QStringList pointRows;QList<QVariant> pointValues;qsizetype pointBytes=0;
        const auto flushPoints=[&](){if(pointRows.isEmpty())return;m_impl->query(pointInsert+pointRows.join(',')+pointUpdate,pointValues);pointRows.clear();pointValues.clear();pointBytes=0;};
        if(!plan.projection.locationsOnly)for(const auto &p:points){
            const QList<QVariant> values{p.revisionId,p.pointId,logicalPointTypeName(p.type),p.name,p.unit,QString::fromUtf8(encodeIec104InputBindings(p.iec104Inputs)),p.historyPolicy?QVariant(QString::fromUtf8(encodeHistoryRecordPolicy(*p.historyPolicy))):QVariant{},p.stateSemantics?QVariant(QString::fromUtf8(encodeSinglePointStateSemantics(*p.stateSemantics))):QVariant{}};
            qsizetype bytes=256;for(const auto &value:values)if(!value.isNull())bytes+=value.toString().toUtf8().size()*2+16;
            if(bytes>4*1024*1024)reject(DbErrorCode::CapacityExceeded,QStringLiteral("单点生成载荷超过批次预算"),QStringLiteral("ENGINEERING_POINT_BATCH_BUDGET"));
            if(pointRows.size()>=128||pointBytes+bytes>4*1024*1024)flushPoints();
            pointRows.append(QStringLiteral("(?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,?)"));pointValues.append(values);pointBytes+=bytes;
        }
        flushPoints();
        if(!plan.projection.locationsOnly||plan.projection.locationRoomsChanged)m_impl->query(QStringLiteral("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?) ON DUPLICATE KEY UPDATE row_version=row_version+1,directory_json=VALUES(directory_json)"),{snapshot.revision.revisionId,directory});
        for(const auto &scene:plan.projection.screens){
            if(plan.projection.locationsOnly&&std::any_of(snapshot.screens.cbegin(),snapshot.screens.cend(),[&](const auto &old){return old.screenId==scene.screenId&&old.sceneJson==scene.sceneJson;}))continue;
            m_impl->query(QStringLiteral("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES(?,?,1,?) ON DUPLICATE KEY UPDATE row_version=row_version+1,scene_json=VALUES(scene_json)"),{scene.revisionId,scene.screenId,scene.sceneJson});}
        if (!plan.projection.importedControls.isEmpty()) {
            control::ControlTargetSet set;
            set.schemaVersion = 2;
            set.projectId = snapshot.project.projectId;
            set.revisionId = snapshot.revision.revisionId;
            set.rowVersion = 1;
            set.revisionRowVersion = snapshot.revision.rowVersion + 1;
            set.targets = plan.projection.importedControls;
            if (input["scheme"] != "auxiliary" || snapshot.project.status != ProjectStatus::PendingActivation
                || !snapshot.project.activeRevisionId.isEmpty() || plan.projection.locationsOnly
                || !control::validateControlTargetSet(set))
                reject(DbErrorCode::InvalidData,"控制关联范围无效","AUXILIARY_CONTROL_INVALID");
            QSet<QPair<QString,QString>> owners;
            for (const auto &device : plan.projection.directory.equipment)
                for (const auto &binding : device.pointBindings) owners.insert({device.equipmentId,binding.pointId});
            for (const auto &target : set.targets) {
                bool linked = false;
                for (const auto &source : points.value(target.pointId).iec104Inputs)
                    linked |= source.enabled && source.bindingId == target.targetBindingId
                        && channels.value(source.channelId).nodeId == target.nodeId
                        && (!target.protocolControl || target.protocolControl->channelId == source.channelId);
                if (!linked || !owners.contains({target.equipmentId,target.pointId}) || target.enabled
                    || !target.approvalRequired || target.executionMode != "protocol" || !target.operation)
                    reject(DbErrorCode::InvalidData,"设备操作来源无效","AUXILIARY_CONTROL_SOURCE_INVALID");
            }
            auto existing = m_impl->query("SELECT row_version FROM project_control_targets WHERE revision_id=? FOR UPDATE",{set.revisionId});
            if (!existing.next()) {
                const auto header = controlConfigurationHeader(set);
                if (header.isEmpty()) reject(DbErrorCode::InvalidData,"控制关联无效","AUXILIARY_CONTROL_HEADER_INVALID");
                m_impl->query("INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,1,?)",{set.revisionId,header});
                if (!writeControlConfigurationItems(m_impl->db,set))
                    reject(DbErrorCode::Internal,"控制关联写入失败","AUXILIARY_CONTROL_WRITE_FAILED");
            }
        }
        m_impl->writeSetup(snapshot.revision.revisionId,snapshot.setup.rowVersion+1,data);
        if (input["scheme"] == "auxiliary" && snapshot.project.status == ProjectStatus::PendingActivation
            && snapshot.project.activeRevisionId.isEmpty()) {
            const auto synced = auxiliary_default_alarms::sync(m_impl->db, snapshot.revision.revisionId,
                plan.projection.directory, QDeadlineTimer(20000));
            if (!synced) throw Failure{synced.error()};
        }
        m_impl->advanceRevision(snapshot.revision.revisionId);
        const auto result=m_impl->receipt(snapshot.project.projectId,snapshot.revision.revisionId,QStringLiteral("generate"),snapshot.setup.rowVersion+1,snapshot.revision.rowVersion+1,context);
        authorize(context);transaction.commit();return Result::success(result);
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<std::optional<EngineeringOperationRecord>> MySqlEngineeringSetupRepository::operation(QStringView projectId,QStringView operationId) {
    try {m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(operationId))reject(DbErrorCode::InvalidData,QStringLiteral("操作 ID 无效"),QStringLiteral("ENGINEERING_OPERATION_INVALID"));
        return DbResult<std::optional<EngineeringOperationRecord>>::success(m_impl->operationRecord(projectId,operationId));}
    catch(const Failure &e){return DbResult<std::optional<EngineeringOperationRecord>>::failure(e.error);}
}

DbResult<std::optional<EngineeringInspectionTask>> MySqlEngineeringSetupRepository::inspection(QStringView projectId,QStringView taskId) {
    try {m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(taskId))
        reject(DbErrorCode::InvalidData,QStringLiteral("任务身份无效"),QStringLiteral("ENGINEERING_INSPECTION_QUERY"));
        return DbResult<std::optional<EngineeringInspectionTask>>::success(m_impl->inspectionRecord(projectId,taskId));
    }catch(const Failure &e){return DbResult<std::optional<EngineeringInspectionTask>>::failure(e.error);}
}
DbResult<EngineeringInspectionTask> MySqlEngineeringSetupRepository::startInspection(const EngineeringInputState &state,const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringInspectionTask>;
    try {m_impl->thread();validateContext(context);const auto proposed=createEngineeringInspection(state,context.operationId,context.actorUserId);
        if(!proposed)reject(DbErrorCode::InvalidData,QStringLiteral("请先保存有效的集控点表资料"),QStringLiteral("ENGINEERING_INSPECTION_INPUT"));
        Transaction transaction(m_impl->db);m_impl->projectRecord(state.project.projectId,true);
        if(auto prior=m_impl->inspectionRecord(state.project.projectId,context.operationId,true)){
            if(prior->actorUserId!=context.actorUserId)reject(DbErrorCode::PermissionDenied,QStringLiteral("任务属于其他用户"),QStringLiteral("ENGINEERING_INSPECTION_OWNER"));
            if(!engineeringInspectionMatches(*prior,state))reject(DbErrorCode::Conflict,QStringLiteral("任务已绑定其他资料"),QStringLiteral("ENGINEERING_INSPECTION_CONFLICT"));
            authorize(context);transaction.commit();return Result::success(*prior);
        }
        m_impl->verify(state);
        auto count=m_impl->query(QStringLiteral("SELECT COUNT(*) FROM project_engineering_inspections WHERE project_id=?"),{state.project.projectId});
        if(!count.next()||count.value(0).toInt()>=32)reject(DbErrorCode::CapacityExceeded,QStringLiteral("工程检查任务已达32个预算"),QStringLiteral("ENGINEERING_INSPECTION_BUDGET"));
        m_impl->query(QStringLiteral("INSERT INTO project_engineering_inspections(project_id,task_id,row_version,record_json) VALUES(?,?,1,?)"),{proposed->projectId,proposed->taskId,EngineeringInspectionPackageCodec::encode(*proposed)});
        m_impl->inspectionAudit(*proposed,context,"start");authorize(context);transaction.commit();return Result::success(*proposed);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<EngineeringInspectionTask> MySqlEngineeringSetupRepository::stepInspection(QStringView projectId,QStringView taskId,quint64 expectedVersion,bool cancel,const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringInspectionTask>;
    try {m_impl->thread();validateContext(context);
        if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(taskId)||context.operationId!=taskId||!expectedVersion)
            reject(DbErrorCode::InvalidData,QStringLiteral("任务参数无效"),QStringLiteral("ENGINEERING_INSPECTION_QUERY"));
        const auto task=m_impl->inspectionRecord(projectId,taskId);if(!task)reject(DbErrorCode::NotFound,QStringLiteral("检查任务不存在"),QStringLiteral("ENGINEERING_INSPECTION_MISSING"));
        if(task->actorUserId!=context.actorUserId)reject(DbErrorCode::PermissionDenied,QStringLiteral("任务属于其他用户"),QStringLiteral("ENGINEERING_INSPECTION_OWNER"));
        if(task->rowVersion!=expectedVersion||task->state!="pending")reject(DbErrorCode::Conflict,QStringLiteral("任务进度已变化"),QStringLiteral("ENGINEERING_INSPECTION_CONFLICT"));
        // Parse outside the write transaction. Re-lock input and task together
        // before committing a checkpoint so concurrent edits cannot mix inputs.
        EngineeringInputState state;
        if(!cancel){auto loaded=inputState(projectId,task->revisionId);if(!loaded)throw Failure{loaded.error()};state=loaded.takeValue();
            if(!engineeringInspectionMatches(*task,state))reject(DbErrorCode::Conflict,QStringLiteral("资料已变化，请新建检查任务"),QStringLiteral("ENGINEERING_INSPECTION_STALE"));}
        std::optional<EngineeringInspectionTask> next;
        if(cancel){next=*task;next->state="cancelled";++next->rowVersion;next->updatedAt=qMax(next->updatedAt,QDateTime::currentDateTimeUtc());}
        else {
            // Readers invoke cancellation for every record/XML token. Do not
            // submit an identity/database request for each of 100,000 rows.
            // Only pure parsing may proceed between checks; commits and output
            // still require unconditional current authorization below.
            QElapsedTimer authorizationClock;authorizationClock.start();int ticks=256;bool denied=false;
            next=advanceEngineeringInspection(*task,state,[&]{
                if(denied)return true;
                if(++ticks<256&&authorizationClock.elapsed()<100)return false;
                ticks=0;authorizationClock.restart();denied=!context.authorize||!context.authorize();return denied;
            });
        }
        authorize(context);if(!next)reject(DbErrorCode::InvalidData,QStringLiteral("分批检查未完成"),QStringLiteral("ENGINEERING_INSPECTION_INCOMPLETE"));
        Transaction transaction(m_impl->db);m_impl->projectRecord(projectId,true);
        if(!cancel)m_impl->verify(state);
        const auto current=m_impl->inspectionRecord(projectId,taskId,true);
        if(!current||current->rowVersion!=expectedVersion||current->state!="pending")reject(DbErrorCode::Conflict,QStringLiteral("任务进度已变化"),QStringLiteral("ENGINEERING_INSPECTION_CONFLICT"));
        m_impl->query(QStringLiteral("UPDATE project_engineering_inspections SET row_version=?,record_json=? WHERE project_id=? AND task_id=?"),{QVariant::fromValue(next->rowVersion),EngineeringInspectionPackageCodec::encode(*next),projectId.toString(),taskId.toString()});
        m_impl->inspectionAudit(*next,context,cancel?"cancel":"step");authorize(context);transaction.commit();return Result::success(*next);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<std::optional<EngineeringStagingTask>> MySqlEngineeringSetupRepository::staging(QStringView projectId,QStringView taskId){
    try{m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(taskId))reject(DbErrorCode::InvalidData,"任务标识无效","ENGINEERING_STAGING_QUERY");auto task=m_impl->stagedTask(projectId,taskId);if(task&&!task->reviewPlan.isEmpty()&&task->preparation.isEmpty()){try{m_impl->stagingBaseline(*task);}catch(const Failure &e){if(e.error.code!=DbErrorCode::Conflict)throw;task->reviewPlan={};}}return DbResult<std::optional<EngineeringStagingTask>>::success(task);}catch(const Failure &e){return DbResult<std::optional<EngineeringStagingTask>>::failure(e.error);}
}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::startStaging(QStringView projectId,QStringView inspectionId,const EngineeringWriteContext &c){
    using Result=DbResult<EngineeringStagingTask>;
    try{m_impl->thread();validateContext(c);if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(inspectionId))reject(DbErrorCode::InvalidData,"检查标识无效","ENGINEERING_STAGING_QUERY");
        Transaction tx(m_impl->db);m_impl->projectRecord(projectId,true);
        if(auto prior=m_impl->stagedTask(projectId,c.operationId,true)){if(prior->actorUserId!=c.actorUserId)reject(DbErrorCode::PermissionDenied,"任务属于其他用户","ENGINEERING_STAGING_OWNER");if(prior->inspectionId!=inspectionId)reject(DbErrorCode::Conflict,"任务标识已占用","ENGINEERING_STAGING_CONFLICT");authorize(c);tx.commit();return Result::success(*prior);}
        auto inspection=m_impl->inspectionRecord(projectId,inspectionId);if(!inspection)reject(DbErrorCode::NotFound,"检查任务不存在","ENGINEERING_INSPECTION_MISSING");
        if(inspection->actorUserId!=c.actorUserId)reject(DbErrorCode::PermissionDenied,"检查属于其他用户","ENGINEERING_STAGING_OWNER");
        if(!inspection->semanticCompleted||inspection->state!="completed"||engineeringInspectionJson(*inspection)["errorCount"].toInt()!=0)reject(DbErrorCode::Conflict,"须先完成零问题104输入检查","ENGINEERING_STAGING_CHECK_REQUIRED");
        for(const auto &r:inspection->reports)if(!r.toObject()["complete"].toBool())reject(DbErrorCode::Conflict,"检查资料不完整","ENGINEERING_STAGING_CHECK_REQUIRED");
        // Same transaction, no nested snapshot/inputState call.
        EngineeringInputState state;state.project=m_impl->projectRecord(projectId);state.revision=m_impl->revisionRecord(projectId,inspection->revisionId);state.setup=m_impl->setupRecord(projectId,inspection->revisionId);
        m_impl->verify(state);if(!engineeringInspectionMatches(*inspection,state))reject(DbErrorCode::Conflict,"检查已过期","ENGINEERING_STAGING_STALE");
        const auto generated=QJsonDocument::fromJson(state.setup.setupJson).object()["generated"].toObject();
        auto baselineCount=m_impl->query("SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id=?",{inspection->revisionId});
        if(!baselineCount.next()||baselineCount.value(0).toULongLong()!=quint64(generated["pointStorage"].toObject()["count"].toInt()))reject(DbErrorCode::InvalidData,"逐点来源基线不完整","ENGINEERING_BASELINE_COUNT_MISMATCH");
        auto points=m_impl->query("SELECT COUNT(*) FROM logical_points WHERE revision_id=?",{inspection->revisionId});if(!points.next()||points.value(0).toInt()>100000)reject(DbErrorCode::CapacityExceeded,"草稿超过10万点预算","ENGINEERING_STAGING_BUDGET");
        auto tasks=m_impl->query("SELECT record_json FROM project_engineering_staging_tasks WHERE project_id=? LIMIT 33",{projectId.toString()});int total=0,retained=0;while(tasks.next()){EngineeringStagingTask old;if(!decodeEngineeringStaging(tasks.value(0).toByteArray(),&old))reject(DbErrorCode::InvalidData,"任务目录无效","ENGINEERING_STAGING_INVALID");++total;if(old.state!="purged")++retained;}
        if(total>=32||retained>=4)reject(DbErrorCode::CapacityExceeded,"候选任务预算已满，请清理保留数据","ENGINEERING_STAGING_BUDGET");
        EngineeringStagingTask t;t.projectId=projectId.toString();t.revisionId=inspection->revisionId;t.taskId=c.operationId;t.inspectionId=inspectionId.toString();t.actorUserId=c.actorUserId;t.inputSha256=inspection->inputSha256;t.setupRowVersion=inspection->setupRowVersion;t.revisionRowVersion=inspection->revisionRowVersion;t.createdAt=t.updatedAt=QDateTime::currentDateTimeUtc();
        for(const auto *k:{"added","modified","unchanged","conflict","source_removed"})t.counts[k]=0;
        m_impl->query("INSERT INTO project_engineering_staging_tasks(project_id,task_id,row_version,record_json) VALUES(?,?,1,?)",{t.projectId,t.taskId,EngineeringStagingPackageCodec::encode(t)});m_impl->stagingAudit(t,c,"start");authorize(c);tx.commit();return Result::success(t);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::stepStaging(QStringView projectId,QStringView taskId,quint64 expected,QStringView action,const EngineeringWriteContext &c){
    using Result=DbResult<EngineeringStagingTask>;
    try{m_impl->thread();validateContext(c);if(c.operationId!=taskId||!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(taskId)||!expected||!QStringList{"step","cancel","purge"}.contains(action.toString()))reject(DbErrorCode::InvalidData,"任务操作无效","ENGINEERING_STAGING_QUERY");
        auto prior=m_impl->stagedTask(projectId,taskId);if(!prior)reject(DbErrorCode::NotFound,"候选任务不存在","ENGINEERING_STAGING_MISSING");if(prior->actorUserId!=c.actorUserId)reject(DbErrorCode::PermissionDenied,"任务属于其他用户","ENGINEERING_STAGING_OWNER");if(prior->rowVersion!=expected)reject(DbErrorCode::Conflict,"任务进度已变化","ENGINEERING_STAGING_CONFLICT");
        EngineeringInputState state;std::optional<EngineeringParsedChunk> chunk;QJsonObject generated;
        if(action==u"step"){
            if(prior->state!="parsing"&&prior->state!="comparing")reject(DbErrorCode::Conflict,"任务不可推进","ENGINEERING_STAGING_STATE");
            auto loaded=inputState(projectId,prior->revisionId);if(!loaded)throw Failure{loaded.error()};state=loaded.takeValue();m_impl->stagingBaseline(*prior);generated=QJsonDocument::fromJson(state.setup.setupJson).object()["generated"].toObject();
            auto inspection=m_impl->inspectionRecord(projectId,prior->inspectionId);if(!inspection||inspection->inputSha256!=prior->inputSha256||!engineeringInspectionMatches(*inspection,state))reject(DbErrorCode::Conflict,"原检查已失效","ENGINEERING_STAGING_STALE");
            if(prior->state=="parsing"){
                QElapsedTimer clock;clock.start();int ticks=256;bool denied=false;
                chunk=parseEngineeringStagingChunk(state,*inspection,prior->fileIndex,prior->afterSourceRow,[&]{if(denied)return true;if(++ticks<256&&clock.elapsed()<100)return false;ticks=0;clock.restart();denied=!c.authorize();return denied;});
                authorize(c);if(!chunk)reject(DbErrorCode::InvalidData,"候选解析未完成","ENGINEERING_STAGING_PARSE_FAILED");
            }
        }
        Transaction tx(m_impl->db);m_impl->projectRecord(projectId,true);auto current=m_impl->stagedTask(projectId,taskId,true);if(!current||current->rowVersion!=expected)reject(DbErrorCode::Conflict,"任务已变化","ENGINEERING_STAGING_CONFLICT");auto t=*current;t.reviewPlan={};t.preparation={};t.verification={};
        if(action==u"cancel") {if(t.state!="parsing"&&t.state!="comparing")reject(DbErrorCode::Conflict,"任务不可取消","ENGINEERING_STAGING_STATE");t.state="cancelled";}
        else if(action==u"purge"){
            if(t.state!="completed"&&t.state!="cancelled"&&t.state!="purging")reject(DbErrorCode::Conflict,"请先完成或取消任务再清理","ENGINEERING_STAGING_STATE");
            auto rows=m_impl->query("SELECT row_sequence,diff_status FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? ORDER BY row_sequence LIMIT 500",{t.projectId,t.taskId});QStringList marks;QList<QVariant> values{t.projectId,t.taskId};while(rows.next()){marks.append("?");values.append(rows.value(0));const auto status=rows.value(1).toString();t.counts[status]=t.counts[status].toInt()-1;--t.rowCount;}
            if(!marks.isEmpty())m_impl->query("DELETE FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND row_sequence IN ("+marks.join(',')+")",values);t.state=t.rowCount?"purging":"purged";
        }else{
            m_impl->verify(state);m_impl->stagingBaseline(t);QJsonArray results;
            const QString columns="point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics)";
            if(t.state=="parsing"){
                m_impl->resolveBaselineSources(t.projectId,t.revisionId,chunk->rows,generated);
                QStringList baselineIds;for(const auto &v:chunk->rows)baselineIds.append(v.toObject()["pointId"].toString());
                m_impl->loadBaselinePage(t.projectId,t.revisionId,baselineIds,generated);
                QHash<QString,LogicalPoint> existing;QStringList marks;QList<QVariant> values{t.revisionId};for(const auto &v:chunk->rows){marks.append("?");values.append(v.toObject()["pointId"].toString());}
                if(!marks.isEmpty()){auto q=m_impl->query("SELECT "+columns+" FROM logical_points WHERE revision_id=? AND point_id IN ("+marks.join(',')+")",values);while(q.next()){auto point=m_impl->point(q,t.projectId,t.revisionId);existing.insert(point.pointId,point);}}
                const auto channels=m_impl->channels(t.projectId,t.revisionId);
                for(const auto &v:chunk->rows){auto candidate=v.toObject();const auto id=candidate["pointId"].toString();const auto found=existing.constFind(id);auto row=engineeringStagedDifference(candidate,found==existing.cend()?std::nullopt:std::optional<LogicalPoint>(*found),generated);
                    for(const auto &channel:channels)if(channel.channelId==candidate["channelId"].toString()&&(!channel.iec104Client||channel.nodeId!=candidate["nodeId"]||channel.iec104Client->remoteAddress!=candidate["remoteAddress"]||channel.iec104Client->port!=candidate["port"].toInt()||channel.iec104Client->commonAddress!=candidate["commonAddress"].toInt()||channel.iec104Client->stationTimeZone!=candidate["stationTimeZone"])){row["status"]="conflict";row["reason"]="CHANNEL_REVIEW";}
                    results.append(row);
                }
                t.afterSourceRow=chunk->lastRow;if(!chunk->more){++t.fileIndex;t.afterSourceRow=0;auto inspection=m_impl->inspectionRecord(projectId,t.inspectionId);if(!inspection)reject(DbErrorCode::InvalidData,"原检查缺失","ENGINEERING_STAGING_INVALID");if(t.fileIndex==inspection->totalFiles)t.state="comparing";}
            }else{
                auto q=m_impl->query("SELECT "+columns+" FROM logical_points WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 500",{t.revisionId,t.afterPointId.isEmpty()?QStringLiteral(""):t.afterPointId});QList<LogicalPoint> points;while(q.next())points.append(m_impl->point(q,t.projectId,t.revisionId));
                QStringList marks;QList<QVariant> values{t.projectId,t.taskId};for(const auto &point:points){marks.append("?");values.append(point.pointId);}QSet<QString> present;
                if(!marks.isEmpty()){auto seen=m_impl->query("SELECT point_id FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND point_id IN ("+marks.join(',')+")",values);while(seen.next())present.insert(seen.value(0).toString());}
                QStringList baselineIds;for(const auto &point:points)baselineIds.append(point.pointId);
                m_impl->loadBaselinePage(t.projectId,t.revisionId,baselineIds,generated);
                const auto origins=generated["origins"].toObject();for(const auto &point:points){t.afterPointId=point.pointId;if(present.contains(point.pointId))continue;const bool removed=origins.contains(point.pointId);results.append(QJsonObject{{"pointId",point.pointId},{"name",point.name},{"status",removed?"source_removed":"unchanged"},{"reason",removed?"SOURCE_REMOVED":"EXISTING_UNMANAGED"},{"candidate",QJsonValue(QJsonValue::Null)},{"current",engineeringComparablePoint(point)}});}
                if(points.size()<500)t.state="completed";
            }
            m_impl->appendStaging(t,results);
        }
        m_impl->storeStaging(t,c,action.toString());authorize(c);tx.commit();return Result::success(t);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<EngineeringStagingPage> MySqlEngineeringSetupRepository::stagingPage(QStringView projectId,QStringView taskId,const EngineeringStagingPageQuery &filter){
    using Result=DbResult<EngineeringStagingPage>;
    try{m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(taskId)||!filter.expectedVersion||filter.afterRow<0||filter.afterRow>200000||filter.limit<1||filter.limit>100||filter.text.size()>128||(!filter.status.isEmpty()&&!QStringList{"added","modified","unchanged","conflict","source_removed"}.contains(filter.status)))reject(DbErrorCode::InvalidData,"差异分页参数无效","ENGINEERING_STAGING_QUERY");
        m_impl->query("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ");Transaction tx(m_impl->db);auto task=m_impl->stagedTask(projectId,taskId);if(!task)reject(DbErrorCode::NotFound,"候选任务不存在","ENGINEERING_STAGING_MISSING");if(task->rowVersion!=filter.expectedVersion||(task->state!="completed"&&task->state!="cancelled"))reject(DbErrorCode::Conflict,"任务尚未结束或版本已变化","ENGINEERING_STAGING_CONFLICT");m_impl->stagingBaseline(*task);
        const QString base=" WHERE project_id=? AND task_id=?";
        EngineeringStagingPage page;page.task=*task;
        QString rowsWhere=base+" AND row_sequence>?";QList<QVariant> values{task->projectId,task->taskId,filter.afterRow};
        if(filter.status.isEmpty()&&filter.text.isEmpty())page.total=task->rowCount;
        else {
            // Prepared payloads can be much larger than the original candidates.
            // Count/filter only metadata in bounded primary-key ranges; never
            // scan all row blobs in one statement under the 5s read deadline.
            QStringList conditions;QList<QVariant> predicates;
            if(!filter.status.isEmpty()){conditions.append("diff_status=?");predicates.append(filter.status);}
            if(!filter.text.isEmpty()){conditions.append("(LOCATE(LOWER(?),LOWER(CONVERT(point_id USING utf8mb4)))>0 OR LOCATE(LOWER(?),LOWER(point_name))>0)");predicates.append(filter.text);predicates.append(filter.text);}
            int after=0,counted=0;QList<int> selected;
            while(true){auto args=predicates;args.append({task->projectId,task->taskId,after});
                auto metadata=m_impl->query("SELECT row_sequence,("+conditions.join(" AND ")+") FROM project_engineering_staged_rows FORCE INDEX(PRIMARY)"+base+" AND row_sequence>? ORDER BY row_sequence LIMIT 500",args);int n=0;
                while(metadata.next()){++n;after=metadata.value(0).toInt();if(after!=++counted||counted>task->rowCount)reject(DbErrorCode::InvalidData,"候选序列无法核验","ENGINEERING_STAGING_INVALID");if(metadata.value(1).toBool()){++page.total;if(after>filter.afterRow&&selected.size()<filter.limit+1)selected.append(after);}}
                if(n<500)break;
            }
            if(counted!=task->rowCount)reject(DbErrorCode::InvalidData,"候选计数无法核验","ENGINEERING_STAGING_INVALID");
            if(selected.isEmpty()){tx.commit();return Result::success(page);}
            QStringList marks;values={task->projectId,task->taskId};for(const auto seq:selected){marks.append("?");values.append(seq);}rowsWhere=base+" AND row_sequence IN ("+marks.join(',')+")";
        }
        values.append(filter.limit+1);
        auto rows=m_impl->query("SELECT row_sequence,point_id,point_name,diff_status,CASE WHEN OCTET_LENGTH(record_json)<=16384 THEN record_json END FROM project_engineering_staged_rows FORCE INDEX(PRIMARY)"+rowsWhere+" ORDER BY row_sequence LIMIT ?",values);
        while(rows.next()){const auto row=QJsonDocument::fromJson(rows.value(4).toByteArray()).object();if(!validateEngineeringStagedRow(row)||row["projectId"].toString()!=projectId||row["taskId"].toString()!=taskId||row["revisionId"]!=task->revisionId||row["sequence"].toInt()!=rows.value(0).toInt()||row["pointId"]!=rows.value(1).toString()||row["name"]!=rows.value(2).toString()||row["status"]!=rows.value(3).toString())reject(DbErrorCode::InvalidData,"候选行无法核验","ENGINEERING_STAGING_INVALID");
            const auto prepared=row["prepared"].toObject();const bool expectedPrepared=!task->preparation.isEmpty()&&row["sequence"].toInt()<=task->preparation["afterRow"].toInt();
            if(expectedPrepared!=row.contains("prepared")||(!prepared.isEmpty()&&prepared["planTaskRowVersion"]!=task->preparation["planTaskRowVersion"]))reject(DbErrorCode::InvalidData,"准备进度与行不一致","ENGINEERING_PREPARATION_INVALID");page.rows.append(row);}
        if(page.rows.size()>filter.limit){page.rows.removeLast();page.nextAfterRow=page.rows.last().toObject()["sequence"].toInt();}tx.commit();return Result::success(page);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<QJsonArray> MySqlEngineeringSetupRepository::stagingOwners(QStringView project,QStringView taskId,quint64 expected){
    try{m_impl->thread();Transaction tx(m_impl->db);const auto task=m_impl->reviewTask(project,taskId,expected);auto record=m_impl->directory(project,task.revisionId);equipment::EquipmentDirectory directory;if(record.rowVersion&&!equipment::decodeEquipmentDirectory(record.directoryJson,&directory))reject(DbErrorCode::InvalidData,"设备目录无效","ENGINEERING_DIRECTORY_INVALID");QJsonArray owners;QHash<QString,QString> stations,areas;for(const auto &s:directory.stations)stations[s.stationId]=s.name;for(const auto &a:directory.areas)areas[a.areaId]=a.name;for(const auto &d:directory.equipment)owners.append(QJsonObject{{"equipmentId",d.equipmentId},{"name",d.name},{"stationName",stations.value(d.stationId)},{"areaName",areas.value(d.areaId)}});tx.commit();return DbResult<QJsonArray>::success(owners);
    }catch(const Failure &e){return DbResult<QJsonArray>::failure(e.error);}
}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::decideStaging(QStringView project,QStringView taskId,quint64 expected,QStringView pointId,QStringView choice,QStringView owner,const EngineeringWriteContext &c){
    using Result=DbResult<EngineeringStagingTask>;try{m_impl->thread();validateContext(c);if(c.operationId!=taskId||!equipment::isEquipmentIdentifier(pointId)||!QStringList{"auto","keep_current","use_source","delete"}.contains(choice.toString())||(!owner.isEmpty()&&!equipment::isEquipmentIdentifier(owner)))reject(DbErrorCode::InvalidData,"处理决定无效","ENGINEERING_REVIEW_DECISION_INVALID");
        Transaction tx(m_impl->db);m_impl->projectRecord(project,true);auto task=m_impl->reviewTask(project,taskId,expected,&c);if(!task.preparation.isEmpty())reject(DbErrorCode::Conflict,"计划已进入草稿准备，请清理原候选后重新解析","ENGINEERING_PREPARATION_FROZEN");const auto lockedRevision=m_impl->revisionRecord(project,task.revisionId,true);if(lockedRevision.rowVersion!=task.revisionRowVersion||lockedRevision.status!=ProjectRevisionStatus::Draft)reject(DbErrorCode::Conflict,"草稿版本已变化","ENGINEERING_STAGING_STALE");m_impl->stagingBaseline(task);
        auto q=m_impl->query("SELECT CASE WHEN OCTET_LENGTH(record_json)<=16384 THEN record_json END FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND point_id=? FOR UPDATE",{project.toString(),taskId.toString(),pointId.toString()});if(!q.next())reject(DbErrorCode::NotFound,"候选点不存在","ENGINEERING_REVIEW_POINT_MISSING");auto row=QJsonDocument::fromJson(q.value(0).toByteArray()).object();if(!validateEngineeringStagedRow(row)||row["pointId"].toString()!=pointId||row["taskId"].toString()!=taskId||row["projectId"].toString()!=project||row["revisionId"]!=task.revisionId)reject(DbErrorCode::InvalidData,"候选无法核验","ENGINEERING_STAGING_INVALID");
        if(!owner.isEmpty()){auto d=m_impl->directory(project,task.revisionId);equipment::EquipmentDirectory directory;if(!equipment::decodeEquipmentDirectory(d.directoryJson,&directory)||std::none_of(directory.equipment.cbegin(),directory.equipment.cend(),[&](const auto &item){return item.equipmentId==owner;}))reject(DbErrorCode::InvalidData,"请选择当前目录中的设备","ENGINEERING_REVIEW_OWNER_INVALID");}
        if(choice==u"auto"&&owner.isEmpty())row.remove("decision");else row["decision"]=QJsonObject{{"schemaVersion",1},{"choice",choice.toString()},{"ownerEquipmentId",owner.toString()},{"actorUserId",c.actorUserId},{"taskRowVersion",QString::number(task.rowVersion+1)},{"decidedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
        const auto data=EngineeringStagingPackageCodec::encodeRow(row);if(data.isEmpty())reject(DbErrorCode::InvalidData,"该处理不适用于此候选","ENGINEERING_REVIEW_DECISION_INVALID");
        m_impl->query("UPDATE project_engineering_staged_rows SET record_json=? WHERE project_id=? AND task_id=? AND point_id=?",{data,project.toString(),taskId.toString(),pointId.toString()});task.reviewPlan={};m_impl->storeStaging(task,c,"decision",QCryptographicHash::hash(data,QCryptographicHash::Sha256));authorize(c);tx.commit();return Result::success(task);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::reviewStaging(QStringView project,QStringView taskId,quint64 expected,const EngineeringWriteContext &c){
    using Result=DbResult<EngineeringStagingTask>;try{m_impl->thread();validateContext(c);if(c.operationId!=taskId)reject(DbErrorCode::InvalidData,"任务标识无效","ENGINEERING_REVIEW_DECISION_INVALID");
        m_impl->query("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ");Transaction tx(m_impl->db);m_impl->projectRecord(project,true);auto task=m_impl->reviewTask(project,taskId,expected,&c);if(!task.preparation.isEmpty())reject(DbErrorCode::Conflict,"计划已进入草稿准备，请清理原候选后重新解析","ENGINEERING_PREPARATION_FROZEN");const auto lockedRevision=m_impl->revisionRecord(project,task.revisionId,true);if(lockedRevision.rowVersion!=task.revisionRowVersion||lockedRevision.status!=ProjectRevisionStatus::Draft)reject(DbErrorCode::Conflict,"草稿版本已变化","ENGINEERING_STAGING_STALE");m_impl->stagingBaseline(task);
        EngineeringReviewBuilder builder(m_impl->reviewContext(task,c));int after=0,counted=0;QJsonObject counts;
        while(true){authorize(c);auto rows=m_impl->query("SELECT row_sequence,point_id,CASE WHEN OCTET_LENGTH(record_json)<=16384 THEN record_json END,point_name,diff_status FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND row_sequence>? ORDER BY row_sequence LIMIT 500",{task.projectId,task.taskId,after});int n=0;
            while(rows.next()){++n;const auto row=QJsonDocument::fromJson(rows.value(2).toByteArray()).object();const auto decision=row["decision"].toObject();after=rows.value(0).toInt();const auto status=row["status"].toString();counts[status]=counts[status].toInt()+1;if(after!=++counted||row["sequence"].toInt()!=after||row["projectId"]!=task.projectId||row["taskId"]!=task.taskId||row["revisionId"]!=task.revisionId||row["pointId"]!=rows.value(1).toString()||row["name"]!=rows.value(3).toString()||row["status"]!=rows.value(4).toString()||(!decision.isEmpty()&&(decision["actorUserId"]!=task.actorUserId||decision["taskRowVersion"].toString().toULongLong()>task.rowVersion))||!builder.append(row))reject(DbErrorCode::InvalidData,"候选或索引超过预算/无法核验","ENGINEERING_REVIEW_INVALID");}if(n<500)break;
        }
        for(auto i=task.counts.constBegin();i!=task.counts.constEnd();++i)if(i.value().toInt()!=counts[i.key()].toInt())reject(DbErrorCode::InvalidData,"候选分类计数不完整","ENGINEERING_REVIEW_INVALID");
        if(counted!=task.rowCount)reject(DbErrorCode::InvalidData,"候选计数不完整","ENGINEERING_REVIEW_INVALID");task.reviewPlan=builder.finish(task.rowVersion+1,QDateTime::currentDateTimeUtc());if(!validateEngineeringReviewPlan(task.reviewPlan))reject(DbErrorCode::InvalidData,"变更计划无法核验","ENGINEERING_REVIEW_INVALID");m_impl->stagingBaseline(task);m_impl->storeStaging(task,c,"review");authorize(c);tx.commit();return Result::success(task);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::prepareStaging(QStringView project,QStringView taskId,quint64 expected,const EngineeringWriteContext &c){
    using Result=DbResult<EngineeringStagingTask>;
    try{
        m_impl->thread();validateContext(c);
        if(c.operationId!=taskId||!equipment::isEquipmentIdentifier(project)||!equipment::isEquipmentIdentifier(taskId)||!expected)
            reject(DbErrorCode::InvalidData,"准备任务标识无效","ENGINEERING_PREPARATION_INVALID");
        m_impl->query("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ");Transaction tx(m_impl->db);
        m_impl->projectRecord(project,true);auto task=m_impl->reviewTask(project,taskId,expected,&c);
        const auto revision=m_impl->revisionRecord(project,task.revisionId,true);
        if(revision.rowVersion!=task.revisionRowVersion||revision.status!=ProjectRevisionStatus::Draft)
            reject(DbErrorCode::Conflict,"草稿版本已变化","ENGINEERING_STAGING_STALE");
        m_impl->stagingBaseline(task);
        if(task.reviewPlan.isEmpty()||task.reviewPlan["readyForGeneration"]!=true)
            reject(DbErrorCode::Conflict,"请先核对并解决计划阻断项","ENGINEERING_PREPARATION_PLAN_REQUIRED");
        if(task.preparation.value("state")=="completed")reject(DbErrorCode::Conflict,"准备已完成，请核查原任务","ENGINEERING_PREPARATION_COMPLETED");
        if(task.preparation.isEmpty()){
            EngineeringReviewContext context;context.projectId=task.projectId;context.directory.projectId=task.projectId;
            const auto directory=m_impl->directory(project,task.revisionId);
            if(directory.rowVersion&&!equipment::decodeEquipmentDirectory(directory.directoryJson,&context.directory))reject(DbErrorCode::InvalidData,"目录无法核验","ENGINEERING_DIRECTORY_INVALID");
            const auto seed=QString::fromLatin1(engineeringReviewSeed(context).toHex());
            task.preparation={{"schemaVersion",1},{"state","preparing"},{"planTaskRowVersion",QString::number(task.rowVersion)},
                {"planContentSha256",task.reviewPlan["contentSha256"]},{"sourceSha256",seed},{"preparedSha256",seed},
                {"afterRow",0},{"pointCount",0},{"startedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
        }
        auto &progress=task.preparation;int after=progress["afterRow"].toInt();QJsonArray batch;
        auto rows=m_impl->query("SELECT row_sequence,point_id,point_name,diff_status,CASE WHEN OCTET_LENGTH(record_json)<=16384 THEN record_json END FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND row_sequence>? ORDER BY row_sequence LIMIT 500",{task.projectId,task.taskId,after});
        QStringList marks;QList<QVariant> values{task.revisionId};
        while(rows.next()){
            const auto row=QJsonDocument::fromJson(rows.value(4).toByteArray()).object();const auto decision=row["decision"].toObject();
            if(!validateEngineeringStagedRow(row)||row.contains("prepared")||rows.value(0).toInt()!=++after||row["sequence"].toInt()!=after||row["projectId"]!=task.projectId||row["revisionId"]!=task.revisionId||row["taskId"]!=task.taskId||row["pointId"]!=rows.value(1).toString()||row["name"]!=rows.value(2).toString()||row["status"]!=rows.value(3).toString()||(!decision.isEmpty()&&(decision["actorUserId"]!=task.actorUserId||decision["taskRowVersion"].toString().toULongLong()>progress["planTaskRowVersion"].toString().toULongLong())))
                reject(DbErrorCode::InvalidData,"候选顺序或冻结计划无法核验","ENGINEERING_PREPARATION_INVALID");
            batch.append(row);marks.append("?");values.append(row["pointId"].toString());
        }
        if(after>task.rowCount||(batch.size()<500&&after!=task.rowCount))reject(DbErrorCode::InvalidData,"候选行缺失","ENGINEERING_PREPARATION_INVALID");
        QHash<QString,LogicalPoint> existing;
        if(!marks.isEmpty()){
            auto points=m_impl->query("SELECT point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics) FROM logical_points WHERE revision_id=? AND point_id IN ("+marks.join(',')+")",values);
            while(points.next()){auto point=m_impl->point(points,task.projectId,task.revisionId);existing.insert(point.pointId,point);}
        }
        auto sourceHash=QByteArray::fromHex(progress["sourceSha256"].toString().toLatin1());
        auto preparedHash=QByteArray::fromHex(progress["preparedSha256"].toString().toLatin1());
        int pointCount=progress["pointCount"].toInt();
        for(int offset=0;offset<batch.size();offset+=100){
            authorize(c);QStringList groups;QList<QVariant> params;
            for(int i=offset;i<qMin(offset+100,int(batch.size()));++i){
                auto row=batch[i].toObject();const auto id=row["pointId"].toString();const auto found=existing.constFind(id);
                const auto prepared=prepareEngineeringRow(row,found==existing.cend()?std::nullopt:std::optional<LogicalPoint>(*found),progress["planTaskRowVersion"].toString().toULongLong());
                if(prepared.isEmpty())reject(DbErrorCode::InvalidData,"点位待写入内容无法生成","ENGINEERING_PREPARATION_INVALID");
                sourceHash=QCryptographicHash::hash(sourceHash+QJsonDocument(row).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
                preparedHash=QCryptographicHash::hash(preparedHash+QJsonDocument(prepared).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
                if(!prepared["point"].isNull())++pointCount;
                row["prepared"]=prepared;const auto data=EngineeringStagingPackageCodec::encodeRow(row);
                if(data.isEmpty())reject(DbErrorCode::CapacityExceeded,"准备行超过持久记录预算","ENGINEERING_PREPARATION_ROW_BUDGET");
                groups.append("(?,?,?,?,?,?,?)");params.append({task.projectId,task.taskId,row["sequence"].toInt(),id,row["name"].toString(),row["status"].toString(),data});
            }
            m_impl->query("INSERT INTO project_engineering_staged_rows(project_id,task_id,row_sequence,point_id,point_name,diff_status,record_json) VALUES "+groups.join(',')+" ON DUPLICATE KEY UPDATE record_json=VALUES(record_json)",params);
        }
        progress["afterRow"]=after;progress["pointCount"]=pointCount;
        progress["sourceSha256"]=QString::fromLatin1(sourceHash.toHex());progress["preparedSha256"]=QString::fromLatin1(preparedHash.toHex());
        if(after==task.rowCount){
            if(progress["sourceSha256"]!=task.reviewPlan["contentSha256"]||pointCount!=task.reviewPlan["pointCount"].toInt())reject(DbErrorCode::InvalidData,"准备内容与冻结计划不一致","ENGINEERING_PREPARATION_DIGEST_MISMATCH");
            progress["state"]="completed";
        }
        m_impl->storeStaging(task,c,"prepare",preparedHash);authorize(c);tx.commit();return Result::success(task);
    }catch(const Failure &e){return Result::failure(e.error);}
}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::verifyStaging(QStringView project,QStringView taskId,quint64 expected,const EngineeringWriteContext &c){return verifyOrCommitStaging(project,taskId,expected,c,false);}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::commitStaging(QStringView project,QStringView taskId,quint64 expected,const EngineeringWriteContext &c){return verifyOrCommitStaging(project,taskId,expected,c,true);}
DbResult<EngineeringStagingTask> MySqlEngineeringSetupRepository::verifyOrCommitStaging(QStringView project,QStringView taskId,quint64 expected,const EngineeringWriteContext &c,bool commit){
    using Result=DbResult<EngineeringStagingTask>;
    try{
        m_impl->thread();validateContext(c);
        if(c.operationId!=taskId||!equipment::isEquipmentIdentifier(project)||!equipment::isEquipmentIdentifier(taskId)||!expected)
            reject(DbErrorCode::InvalidData,"核验任务标识无效","ENGINEERING_VERIFICATION_INVALID");
        m_impl->query("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ");Transaction tx(m_impl->db);
        m_impl->projectRecord(project,true);auto task=m_impl->reviewTask(project,taskId,expected,&c);
        const auto revision=m_impl->revisionRecord(project,task.revisionId,true);
        if(revision.rowVersion!=task.revisionRowVersion||revision.status!=ProjectRevisionStatus::Draft)
            reject(DbErrorCode::Conflict,"草稿版本已变化","ENGINEERING_STAGING_STALE");
        m_impl->stagingBaseline(task);
        if(task.preparation.value("state")!="completed")reject(DbErrorCode::Conflict,"请先完成全部分批准备","ENGINEERING_VERIFICATION_PREPARATION_REQUIRED");
        if(commit&&(task.verification.isEmpty()||task.preparation["pointCount"].toInt()>100000))reject(DbErrorCode::Conflict,"提交需要整套核验，草稿最多10万点","ENGINEERING_COMMIT_BUDGET_OR_VERIFICATION");
        const bool large=task.rowCount>MaximumEngineeringRows||QJsonDocument::fromJson(m_impl->setupRecord(project,task.revisionId).setupJson).object()["generated"].toObject().contains("pointStorage");
        auto pending=m_impl->query("SELECT publication_id FROM project_publication_tasks WHERE project_id=? AND task_status NOT IN ('completed','failed','rejected','expired') LIMIT 1",{task.projectId});
        // Project serialization protects scope installation and publication too.
        if(commit&&pending.next())reject(DbErrorCode::Conflict,"工程存在未结束发布任务","ENGINEERING_COMMIT_PUBLICATION_PENDING");
        EngineeringPreparedVerificationBuilder builder(task,m_impl->reviewContext(task,c));int after=0,currentCount=0;QJsonArray commitRows;QHash<QString,QString> commitOwners;
        for(;;){
            authorize(c);QJsonArray batch;QStringList marks;QList<QVariant> values{task.revisionId};
            auto rows=m_impl->query("SELECT row_sequence,point_id,point_name,diff_status,CASE WHEN OCTET_LENGTH(record_json)<=16384 THEN record_json END FROM project_engineering_staged_rows WHERE project_id=? AND task_id=? AND row_sequence>? ORDER BY row_sequence LIMIT 500",{task.projectId,task.taskId,after});
            while(rows.next()){
                const auto row=QJsonDocument::fromJson(rows.value(4).toByteArray()).object();
                if(rows.value(0).toInt()!=after+batch.size()+1||row.value("sequence")!=rows.value(0).toInt()||row.value("pointId")!=rows.value(1).toString()||row.value("name")!=rows.value(2).toString()||row.value("status")!=rows.value(3).toString())reject(DbErrorCode::InvalidData,"准备行索引无法核验","ENGINEERING_VERIFICATION_INVALID");
                batch.append(row);marks.append("?");values.append(row.value("pointId").toString());
            }
            QHash<QString,LogicalPoint> current;
            if(!marks.isEmpty()){
                auto points=m_impl->query("SELECT point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics) FROM logical_points WHERE revision_id=? AND point_id IN ("+marks.join(',')+")",values);
                while(points.next()){auto point=m_impl->point(points,task.projectId,task.revisionId);current.insert(point.pointId,point);++currentCount;}
            }
            for(const auto &v:batch){
                if(after%100==0)authorize(c);const auto row=v.toObject();const auto found=current.constFind(row.value("pointId").toString());
                if(!builder.append(row,found==current.cend()?std::nullopt:std::optional<LogicalPoint>(*found)))reject(DbErrorCode::InvalidData,"准备内容与冻结计划或当前点位不一致","ENGINEERING_VERIFICATION_CONTENT_MISMATCH");
                if(commit){if(!large)commitRows.append(row);commitOwners.insert(row["pointId"].toString(),builder.resolvedOwner());}
                ++after;
            }
            if(batch.size()<500)break;
        }
        auto count=m_impl->query("SELECT COUNT(*) FROM logical_points WHERE revision_id=?",{task.revisionId});
        if(!count.next()||count.value(0).toLongLong()!=currentCount)reject(DbErrorCode::InvalidData,"当前点位未完整纳入核验","ENGINEERING_VERIFICATION_POINT_COVERAGE");
        const auto verified=builder.finish(task.rowVersion+1,QDateTime::currentDateTimeUtc());
        if(verified.isEmpty())reject(DbErrorCode::InvalidData,"整套摘要、主归属或引用核验未通过","ENGINEERING_VERIFICATION_CONTENT_MISMATCH");
        m_impl->stagingBaseline(task);
        if(commit){
            for(const auto *key:{"sourceSha256","preparedSha256","structureSha256","assignmentsSha256"})if(verified[key]!=task.verification[key])reject(DbErrorCode::Conflict,"核验后内容已变化","ENGINEERING_COMMIT_VERIFICATION_CHANGED");
            auto scope=m_impl->query("SELECT pending_publication_id FROM project_scope_security_heads WHERE project_id=? FOR UPDATE",{task.projectId});if(scope.next()&&!scope.value(0).toString().isEmpty())reject(DbErrorCode::Conflict,"安全图正在安装","ENGINEERING_COMMIT_SCOPE_PENDING");
            if(large)m_impl->commitPreparedLarge(task,commitOwners,builder.structureEvidence(),c);
            else m_impl->commitPrepared(task,commitRows,commitOwners,builder.structureEvidence(),c);
            task.commit={{"schemaVersion",1},{"taskRowVersion",QString::number(task.rowVersion+1)},{"setupRowVersion",QString::number(task.setupRowVersion+1)},{"revisionRowVersion",QString::number(task.revisionRowVersion+1)},{"preparedSha256",task.preparation["preparedSha256"]},{"committedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
        }else task.verification=verified;
        m_impl->storeStaging(task,c,commit?"commit":"verify",engineeringDigest(commit?task.commit:task.verification));authorize(c);tx.commit();return Result::success(task);
    }catch(const Failure &e){return Result::failure(e.error);}
}
} // namespace powercommscada::persistence::mysql
