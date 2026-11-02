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
    ~Transaction(){if(open)db.rollback();}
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
        QSqlQuery q(db);q.prepare(std::move(statement));for(const auto &value:values)q.addBindValue(value);
        if(!q.exec())throw Failure{sqlError(q.lastError())};return q;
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
        if(q.next()){r.rowVersion=q.value(0).toULongLong();r.setupJson=q.value(1).toByteArray();if(!validateEngineeringSetupRecord(r))reject(DbErrorCode::InvalidData,QStringLiteral("工程输入记录无法核验"),QStringLiteral("ENGINEERING_SETUP_INVALID"));}return r;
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
    EngineeringWriteResult receipt(QStringView projectId,QStringView revisionId,QString action,quint64 setupVersion,quint64 revisionVersion,const EngineeringWriteContext &context) {
        query(QStringLiteral("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))"),
            {projectId.toString(),revisionId.toString(),context.operationId,context.actorUserId,action,context.requestSha256,QVariant::fromValue(setupVersion),QVariant::fromValue(revisionVersion)});
        identity::audit::AuditEvent event;event.projectId=projectId.toString();event.actorId=context.actorUserId;event.action=QStringLiteral("project.engineering.")+action;
        event.subjectType=QStringLiteral("project");event.subjectId=projectId.toString();event.outcome=QStringLiteral("success");event.moduleId=QStringLiteral("project");event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context=context.auditContext;event.context.taskId=context.operationId;event.context.configRevision=revisionId.toString();
        event.details.insert(QStringLiteral("revisionId"),revisionId.toString());event.details.insert(QStringLiteral("operationId"),context.operationId);
        event.details.insert(QStringLiteral("rowVersion"),QString::number(revisionVersion));event.details.insert(QStringLiteral("changesDigest"),QString::fromLatin1(context.requestSha256));
        const auto saved=appendAuditWithinTransaction(db,event);if(!saved)throw Failure{saved.error()};
        return {*operationRecord(projectId,context.operationId),false};
    }
    void verify(const EngineeringSnapshot &expected) {
        const auto p=projectRecord(expected.project.projectId,true);const auto r=revisionRecord(p.projectId,expected.revision.revisionId,true);
        const auto setup=setupRecord(p.projectId,r.revisionId,true);
        if(p.rowVersion!=expected.project.rowVersion||p.activeRevisionId!=expected.project.activeRevisionId||p.status==ProjectStatus::Disabled
            ||r.status!=ProjectRevisionStatus::Draft||r.basedOnRevisionId!=p.activeRevisionId||r.rowVersion!=expected.revision.rowVersion
            ||setup.rowVersion!=expected.setup.rowVersion||setup.setupJson!=expected.setup.setupJson)
            reject(DbErrorCode::Conflict,QStringLiteral("工程、草稿或输入已变化，请重新读取并检查"),QStringLiteral("ENGINEERING_VERSION_CONFLICT"));
        if(r.rowVersion==std::numeric_limits<quint64>::max()||setup.rowVersion==std::numeric_limits<quint64>::max())
            reject(DbErrorCode::InvalidData,QStringLiteral("版本已达上限"),QStringLiteral("ENGINEERING_VERSION_EXHAUSTED"));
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

DbResult<EngineeringSnapshot> MySqlEngineeringSetupRepository::snapshot(QStringView projectId,QStringView revisionId) {
    using Result=DbResult<EngineeringSnapshot>;
    try {
        m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId))reject(DbErrorCode::InvalidData,QStringLiteral("工程或修订 ID 无效"),QStringLiteral("ENGINEERING_QUERY_INVALID"));
        m_impl->query(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));Transaction transaction(m_impl->db);
        EngineeringSnapshot s;s.project=m_impl->projectRecord(projectId);s.revision=m_impl->revisionRecord(projectId,revisionId);s.setup=m_impl->setupRecord(projectId,revisionId);
        auto channels=m_impl->query(QStringLiteral("SELECT channel_id,node_id,channel_role,protocol_id,enabled,row_version,protocol_config FROM project_channels WHERE revision_id=? ORDER BY channel_id LIMIT 257"),{revisionId.toString()});
        while(channels.next()){Channel c;c.projectId=projectId.toString();c.revisionId=revisionId.toString();c.channelId=channels.value(0).toString();c.nodeId=channels.value(1).toString();c.protocolId=channels.value(3).toString();c.enabled=channels.value(4).toBool();c.rowVersion=channels.value(5).toULongLong();
            if(!channels.value(6).isNull()){Iec104ClientSettings settings;if(!decodeIec104ClientSettings(channels.value(6).toByteArray(),&settings))reject(DbErrorCode::InvalidData,QStringLiteral("通道参数无效"),QStringLiteral("ENGINEERING_CHANNEL_INVALID"));c.iec104Client=settings;}
            if(!parseChannelRole(channels.value(2).toString(),&c.role)||!validateChannel(c))reject(DbErrorCode::InvalidData,QStringLiteral("通道记录无效"),QStringLiteral("ENGINEERING_CHANNEL_INVALID"));s.channels.append(c);}
        auto points=m_impl->query(QStringLiteral("SELECT point_id,point_type,point_name,unit,row_version,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics) FROM logical_points WHERE revision_id=? ORDER BY point_id LIMIT 2001"),{revisionId.toString()});
        while(points.next()){LogicalPoint p;p.projectId=projectId.toString();p.revisionId=revisionId.toString();p.pointId=points.value(0).toString();p.name=points.value(2).toString();p.unit=points.value(3).toString();p.rowVersion=points.value(4).toULongLong();
            if(!points.value(5).isNull()&&!decodeIec104InputBindings(points.value(5).toByteArray(),&p.iec104Inputs))reject(DbErrorCode::InvalidData,QStringLiteral("点输入无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));
            if(!points.value(6).isNull()){history::HistoryRecordPolicy policy;if(!decodeHistoryRecordPolicy(points.value(6).toByteArray(),&policy))reject(DbErrorCode::InvalidData,QStringLiteral("历史策略无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));p.historyPolicy=policy;}
            if(!points.value(8).isNull()&&points.value(8).toULongLong()>1024)reject(DbErrorCode::InvalidData,QStringLiteral("状态含义超限"),QStringLiteral("ENGINEERING_POINT_INVALID"));
            if(!points.value(7).isNull()){SinglePointStateSemantics mapping;if(!decodeSinglePointStateSemantics(points.value(7).toByteArray(),&mapping))reject(DbErrorCode::InvalidData,QStringLiteral("状态含义无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));p.stateSemantics=mapping;}
            if(!parseLogicalPointType(points.value(1).toString(),&p.type)||!validateLogicalPoint(p))reject(DbErrorCode::InvalidData,QStringLiteral("点记录无效"),QStringLiteral("ENGINEERING_POINT_INVALID"));s.points.append(p);}
        if(s.channels.size()>256||s.points.size()>MaximumEngineeringRows)reject(DbErrorCode::InvalidData,QStringLiteral("当前工程超过自动组态预算，请继续使用详细配置"),QStringLiteral("ENGINEERING_SNAPSHOT_BUDGET"));
        auto directory=m_impl->query(QStringLiteral("SELECT row_version,directory_json FROM project_equipment_directories WHERE revision_id=?"),{revisionId.toString()});
        s.directory.projectId=projectId.toString();s.directory.revisionId=revisionId.toString();
        if(directory.next()){s.directory.rowVersion=directory.value(0).toULongLong();s.directory.directoryJson=directory.value(1).toByteArray();s.directory.sha256=QCryptographicHash::hash(s.directory.directoryJson,QCryptographicHash::Sha256);
            if(!equipment::validateEquipmentDirectoryRecord(s.directory))reject(DbErrorCode::InvalidData,QStringLiteral("设备目录无法核验"),QStringLiteral("ENGINEERING_DIRECTORY_INVALID"));}
        auto scenes=m_impl->query(QStringLiteral("SELECT screen_id,row_version,scene_json FROM project_screen_scenes WHERE revision_id=? ORDER BY screen_id LIMIT 101"),{revisionId.toString()});qsizetype totalSceneBytes=0;
        while(scenes.next()){screens::ScreenSceneRecord r{projectId.toString(),revisionId.toString(),scenes.value(0).toString(),scenes.value(1).toULongLong(),scenes.value(2).toByteArray()};totalSceneBytes+=r.sceneJson.size();
            if(!screens::validateScreenSceneRecord(r)||totalSceneBytes>screens::MaximumScreenListBytes)reject(DbErrorCode::InvalidData,QStringLiteral("画面无效或超过读取预算"),QStringLiteral("ENGINEERING_SCREEN_INVALID"));s.screens.append(r);}
        if(s.screens.size()>screens::MaximumRevisionScreens)reject(DbErrorCode::InvalidData,QStringLiteral("画面数量超限"),QStringLiteral("ENGINEERING_SCREEN_BUDGET"));
        transaction.commit();return Result::success(std::move(s));
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<EngineeringWriteResult> MySqlEngineeringSetupRepository::initialize(QStringView projectId,QStringView revisionId,quint64 expectedProjectVersion,QStringView name,QStringView scheme,const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringWriteResult>;
    try {
        m_impl->thread();validateContext(context);if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(revisionId)||!expectedProjectVersion)reject(DbErrorCode::InvalidData,QStringLiteral("初始化标识无效"),QStringLiteral("ENGINEERING_INITIALIZE_INVALID"));
        const auto initial=emptyEngineeringSetup(projectId,scheme);QJsonObject checked;if(!decodeEngineeringSetup(QJsonDocument(initial).toJson(QJsonDocument::Compact),&checked))reject(DbErrorCode::InvalidData,QStringLiteral("工程用途无效"),QStringLiteral("ENGINEERING_SCHEME_INVALID"));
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

DbResult<EngineeringWriteResult> MySqlEngineeringSetupRepository::save(const EngineeringSnapshot &snapshot,quint64 expectedSetupVersion,const QByteArray &data,const EngineeringWriteContext &context) {
    using Result=DbResult<EngineeringWriteResult>;
    try {
        m_impl->thread();validateContext(context);QJsonObject input,previous;
        if(expectedSetupVersion!=snapshot.setup.rowVersion||!decodeEngineeringSetup(data,&input)||input.value("projectId").toString()!=snapshot.project.projectId)
            reject(DbErrorCode::InvalidData,QStringLiteral("工程输入或预期版本无效"),QStringLiteral("ENGINEERING_INPUT_INVALID"));
        if(snapshot.setup.rowVersion){
            if(!decodeEngineeringSetup(snapshot.setup.setupJson,&previous))reject(DbErrorCode::InvalidData,QStringLiteral("工程原始类型无法核验"),QStringLiteral("ENGINEERING_SETUP_INVALID"));
            if(input.value("scheme")!=previous.value("scheme"))reject(DbErrorCode::Conflict,QStringLiteral("工程创建后不能修改业务类型"),QStringLiteral("ENGINEERING_SCHEME_IMMUTABLE"));
        }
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
        const auto storedData=QJsonDocument(input).toJson(QJsonDocument::Compact);
        Transaction transaction(m_impl->db);m_impl->projectRecord(snapshot.project.projectId,true);
        if(auto replay=m_impl->replay(snapshot.project.projectId,context,u"save")){transaction.commit();return Result::success(*replay);}
        m_impl->verify(snapshot);m_impl->writeSetup(snapshot.revision.revisionId,expectedSetupVersion+1,storedData);m_impl->advanceRevision(snapshot.revision.revisionId);
        const auto result=m_impl->receipt(snapshot.project.projectId,snapshot.revision.revisionId,QStringLiteral("save"),expectedSetupVersion+1,snapshot.revision.rowVersion+1,context);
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
        m_impl->verify(snapshot);
        for(const auto &c:channels)m_impl->query(QStringLiteral("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?) ON DUPLICATE KEY UPDATE node_id=VALUES(node_id),channel_role=VALUES(channel_role),protocol_id=VALUES(protocol_id),enabled=VALUES(enabled),protocol_config=VALUES(protocol_config),row_version=row_version+1,updated_at=UTC_TIMESTAMP(6)"),
            {c.revisionId,c.channelId,c.nodeId,channelRoleName(c.role),c.protocolId,c.enabled,c.iec104Client?QVariant(QString::fromUtf8(encodeIec104ClientSettings(*c.iec104Client))):QVariant{}});
        for(const auto &p:points)m_impl->query(QStringLiteral("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,state_semantics) VALUES(?,?,?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,?) ON DUPLICATE KEY UPDATE point_type=VALUES(point_type),point_name=VALUES(point_name),unit=VALUES(unit),iec104_inputs=VALUES(iec104_inputs),history_policy=VALUES(history_policy),state_semantics=VALUES(state_semantics),row_version=row_version+1,updated_at=UTC_TIMESTAMP(6)"),
            {p.revisionId,p.pointId,logicalPointTypeName(p.type),p.name,p.unit,QString::fromUtf8(encodeIec104InputBindings(p.iec104Inputs)),p.historyPolicy?QVariant(QString::fromUtf8(encodeHistoryRecordPolicy(*p.historyPolicy))):QVariant{},p.stateSemantics?QVariant(QString::fromUtf8(encodeSinglePointStateSemantics(*p.stateSemantics))):QVariant{}});
        m_impl->query(QStringLiteral("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?) ON DUPLICATE KEY UPDATE row_version=row_version+1,directory_json=VALUES(directory_json)"),{snapshot.revision.revisionId,directory});
        for(const auto &scene:plan.projection.screens)m_impl->query(QStringLiteral("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES(?,?,1,?) ON DUPLICATE KEY UPDATE row_version=row_version+1,scene_json=VALUES(scene_json)"),{scene.revisionId,scene.screenId,scene.sceneJson});
        m_impl->writeSetup(snapshot.revision.revisionId,snapshot.setup.rowVersion+1,data);m_impl->advanceRevision(snapshot.revision.revisionId);
        const auto result=m_impl->receipt(snapshot.project.projectId,snapshot.revision.revisionId,QStringLiteral("generate"),snapshot.setup.rowVersion+1,snapshot.revision.rowVersion+1,context);
        authorize(context);transaction.commit();return Result::success(result);
    }catch(const Failure &e){return Result::failure(e.error);}
}

DbResult<std::optional<EngineeringOperationRecord>> MySqlEngineeringSetupRepository::operation(QStringView projectId,QStringView operationId) {
    try {m_impl->thread();if(!equipment::isEquipmentIdentifier(projectId)||!equipment::isEquipmentIdentifier(operationId))reject(DbErrorCode::InvalidData,QStringLiteral("操作 ID 无效"),QStringLiteral("ENGINEERING_OPERATION_INVALID"));
        return DbResult<std::optional<EngineeringOperationRecord>>::success(m_impl->operationRecord(projectId,operationId));}
    catch(const Failure &e){return DbResult<std::optional<EngineeringOperationRecord>>::failure(e.error);}
}
} // namespace powercommscada::persistence::mysql
