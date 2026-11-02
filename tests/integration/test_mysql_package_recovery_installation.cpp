#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryProjectInstallationPrivate.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryAlarmInstallationPrivate.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryControlInstallationPrivate.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryControlHistoryInstallationPrivate.h"
#include "powercommscada/persistence/mysql/MySqlControlRepository.h"
#include "powercommscada/app/Application.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageJobRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageRecoveryIsolationRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/PackageImportPreparationService.h"
#include "powercommscada/project/PackageRecoveryIsolationService.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/identity/Session.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSqlError>
#include <QSqlQuery>
#include <powercomm/controlwire/ProtocolCommand.h>
#include <QTemporaryDir>
#include <QTest>
#include <limits>
#include <stdexcept>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
using namespace project;
namespace {
PackageCaptureControl allowed(){PackageCaptureControl c;c.authorize=[](QString*){return true;};return c;}
class Keys final:public IPackageRecoveryIsolationKeyProvider {
public:
    PackageRecoveryIsolationKey value;std::function<void()> onRead;
    DbResult<PackageRecoveryIsolationKey> readCurrent(const PackageRecoveryTargetBinding &)override{
        if(onRead)onRead();return DbResult<PackageRecoveryIsolationKey>::success(value);
    }
};
}
class InstallationTest final:public QObject {
    Q_OBJECT
    MySqlProbeConfig config;QSqlDatabase admin,writer;QTemporaryDir root;bool available=false,createdDatabase=false,createdLimitedUser=false;
    const PackageRecoveryTargetBinding binding{"installation-instance","target-deployment","target-domain"};
    PackageOperationActor actor;InstanceGrantConfiguration grants;QString grantPath;
    std::unique_ptr<MySqlIdentityRepository> identities;std::unique_ptr<MySqlSessionRepository> sessions;
    std::unique_ptr<DeploymentInstanceGrantProvider> provider;std::unique_ptr<PackageOperationAuthorization> authorization;
    PackageParticipantRegistry registry;std::unique_ptr<PackageImportStaging> staging;
    std::unique_ptr<MySqlPackageJobRepository> jobs;std::unique_ptr<MySqlPackageRecoveryTargetRepository> target;
    std::unique_ptr<MySqlPackageRecoveryIsolationRepository> repository;
    std::unique_ptr<PackageImportPreparationService> preparation;std::unique_ptr<PackageRecoveryPlanningService> planning;
    std::unique_ptr<PackageRecoveryIsolationService> isolation;std::unique_ptr<PackageRecoveryStoredSourceService> reader;
    UnresolvedPackageRecoveryDependencies dependencies;Keys keys;PackageRecoveryStoredPlan plan;
    std::unique_ptr<app::Application> owner;std::shared_ptr<IPackageRecoveryRuntimeGuard> runtime;
    QByteArray sourceKey=QByteArray(32,'s');int operation=0;
    QVector<Channel> sourceChannels;
    QVector<LogicalPoint> sourcePoints;
    QVector<equipment::EquipmentDirectoryRecord> sourceEquipment;
    QVector<screens::ScreenSceneRecord> sourceScreens;
    QVector<EngineeringSetupRecord> sourceEngineering;
    QVector<ForwardingConfigurationRecord> sourceForwarding;
    QVector<alarm::AlarmRuleRecord> sourceAlarmRules;
    QVector<control::ControlTargetSet> sourceControlTargets;
    identity::SystemSubject sourceSystem;
    QString fixtureError;
    std::function<void(const package_recovery::ProjectInstallationProgress &)> progress;
    bool sql(const QString &text){QSqlQuery q(writer);if(q.exec(text))return true;fixtureError="INSTALLATION_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;}
    quint64 scalar(const QString &text){QSqlQuery q(writer);return q.exec(text)&&q.next()?q.value(0).toULongLong():std::numeric_limits<quint64>::max();}
    bool saveGrant(){QSaveFile f(grantPath);const auto bytes=InstanceGrantConfigurationCodec::encode(grants);
        return f.open(QIODevice::WriteOnly)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(bytes)==bytes.size()&&f.commit();}
    bool sourceAcquisitionRows(){
        sourceChannels.clear();sourcePoints.clear();
        const auto created=QDateTime::fromString("2026-10-01T00:00:00.000Z",Qt::ISODateWithMs);
        const auto updated=created.addDays(1);
        for(const auto &revision:{QStringLiteral("z-base"),QStringLiteral("a-child")}){
            for(int n=0;n<2;++n){
                Channel c;c.projectId="source-p";c.revisionId=revision;c.channelId=n==0?"channel-1":"metadata-only";c.nodeId="source-node";
                c.role=n==1?ChannelRole::Forward:revision==u"z-base"?ChannelRole::Acquisition:ChannelRole::Bidirectional;
                c.protocolId=n==0?"iec104":"iec61850";c.enabled=n==0;c.rowVersion=7+n;c.createdAtUtc=created;c.updatedAtUtc=updated;
                if(n==0){Iec104ClientSettings settings;settings.remoteAddress="192.0.2.10";settings.port=2410;settings.localAddress="127.0.0.1";
                    settings.commonAddress=42;settings.stationTimeZone="Asia/Shanghai";settings.autoReconnect=false;settings.reconnectIntervalMs=7000;settings.automaticGeneralInterrogation=false;c.iec104Client=settings;}
                if(!validateChannel(c,&fixtureError))return false;
                QSqlQuery q(writer);q.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,?,?,?,?,?,?,?)");
                for(const auto &v:QVariantList{c.revisionId,c.channelId,c.nodeId,channelRoleName(c.role),c.protocolId,c.enabled?1:0,QVariant::fromValue(c.rowVersion),c.createdAtUtc,c.updatedAtUtc,c.iec104Client?QVariant(QString::fromUtf8(encodeIec104ClientSettings(*c.iec104Client))):QVariant{}})q.addBindValue(v);
                if(!q.exec()){fixtureError="INSTALLATION_CHANNEL_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;}sourceChannels.append(c);
            }
            for(int n=0;n<7;++n){
                const LogicalPointType types[]{LogicalPointType::SinglePoint,LogicalPointType::DoublePoint,LogicalPointType::Analog,LogicalPointType::Counter,LogicalPointType::Enumeration,LogicalPointType::Text,LogicalPointType::Analog};
                LogicalPoint p;p.projectId="source-p";p.revisionId=revision;p.pointId=QStringLiteral("point-%1").arg(n);p.type=types[n];p.name=QStringLiteral("原始点 %1").arg(n);p.unit=n==2?"℃":"";
                p.rowVersion=11+n;p.createdAtUtc=created;p.updatedAtUtc=updated;
                if(n<3||n==6)p.iec104Inputs.append({QStringLiteral("binding-%1").arg(n),"channel-1",quint32(100+n),quint8(n==0?30:n==1?31:n==2?36:35),true});
                if(n==0)p.iec104Inputs.append({"disabled-original","missing-disabled-channel",999,30,false});
                if(n==2||n==3){history::HistoryRecordPolicy policy;policy.periodicMillis=1500;policy.maximumGapMillis=15000;policy.floatDeadband=n==2?0.25:0;
                    policy.inputSource=n==2?history::HistoryInputSource::Realtime:history::HistoryInputSource::Events;p.historyPolicy=policy;}
                if(!validateLogicalPoint(p,&fixtureError))return false;
                QSqlQuery q(writer);q.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy) VALUES(?,?,?,?,?,?,?,?,?,?)");
                for(const auto &v:QVariantList{p.revisionId,p.pointId,logicalPointTypeName(p.type),p.name,p.unit,QVariant::fromValue(p.rowVersion),p.createdAtUtc,p.updatedAtUtc,QString::fromUtf8(encodeIec104InputBindings(p.iec104Inputs)),p.historyPolicy?QVariant(QString::fromUtf8(encodeHistoryRecordPolicy(*p.historyPolicy))):QVariant{}})q.addBindValue(v);
                if(!q.exec()){fixtureError="INSTALLATION_POINT_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;}sourcePoints.append(p);
            }
        }
        return true;
    }
    bool insertAlarmRule(const alarm::AlarmRuleRecord &v){
        if(!alarm::validateAlarmRuleRecord(v)){fixtureError="INSTALLATION_ALARM_FIXTURE_INVALID";return false;}
        const auto &r=v.rule;auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();
        for(const auto *key:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})conditions.remove(key);
        QSqlQuery q(writer);q.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES(?,?,?,?,?,?,?,?,?,?)");
        for(const auto &arg:QVariantList{r.configRevision,r.ruleId,r.nodeId,r.ruleVersion,r.pointId,r.bindingId,r.channelId,v.enabled?1:0,QVariant::fromValue(v.rowVersion),QString::fromUtf8(QJsonDocument(conditions).toJson(QJsonDocument::Compact))})q.addBindValue(arg);
        if(q.exec())return true;fixtureError="INSTALLATION_ALARM_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;
    }
    bool sourceAlarmRows(){
        sourceAlarmRules.clear();using K=alarm::AlarmConditionKind;
        const K kinds[]{K::BooleanEquals,K::DoublePointEquals,K::AnalogHigh,K::AnalogLow,K::QualityAbnormal,K::IntegerHigh,K::IntegerLow,K::HeartbeatTimeout,K::Compound,K::Compound,K::BooleanEquals};
        for(const auto &revision:{QStringLiteral("z-base"),QStringLiteral("a-child")})for(int n=0;n<11;++n){
            alarm::AlarmRuleRecord v;v.rowVersion=43+n;v.enabled=n!=10;auto &r=v.rule;
            r.projectId="source-p";r.configRevision=revision;r.ruleId=QStringLiteral("alarm-%1").arg(n);r.ruleVersion="source-rule-v2";r.nodeId=n==10?"unassigned":"source-node";
            const int point=n==1?1:n==2||n==3||n==8?2:n==5||n==6||n==9?6:0;
            r.pointId=QStringLiteral("point-%1").arg(point);r.bindingId=QStringLiteral("binding-%1").arg(point);r.channelId="channel-1";
            r.kind=kinds[n];r.booleanValue=false;r.doublePointValue=realtime::DoublePointState::Off;
            r.activationDelayMillis=n==7?1500:250;r.recoveryDelayMillis=n==7?0:750;r.severity="major";r.guidance="保留原始处置说明\n核对现场后确认";
            if(n==2||n==3||n==5||n==6){r.threshold=n==5?9007199254740992.0:n==6?-50.5:81.25;r.hysteresis=n==5?2.0:0.5;}
            if(n==8||n==9){r.combination=n==8?alarm::AlarmCombination::Any:alarm::AlarmCombination::All;
                r.conditions={{n==8?K::AnalogHigh:K::IntegerHigh,90.5,0.5},{n==8?K::AnalogLow:K::IntegerLow,-2.5,0.25}};}
            if(n==0||n==5){r.severity.clear();r.guidance.clear();}
            if(!insertAlarmRule(v))return false;sourceAlarmRules.append(v);
        }
        return true;
    }
    bool sourceControlRows(){
        sourceControlTargets.clear();sourceSystem={"source-rules","source-p","原规则主体","","","scada.rules","internal_rules",true,7,13,
            QDateTime::fromString("2026-10-01T00:00:00.000Z",Qt::ISODateWithMs),QDateTime::fromString("2026-10-02T00:00:00.000Z",Qt::ISODateWithMs)};
        if(SystemSubjectPackageCodec::encode(sourceSystem).isEmpty()){fixtureError="CONTROL_SUBJECT_FIXTURE_INVALID";return false;}
        if(!sql("INSERT INTO iam_system_subjects(system_id,project_id,display_name,enabled,authz_version,row_version,node_id,channel_id,peer_identity,trust_mode,created_at,updated_at) VALUES('source-rules','source-p','原规则主体',1,7,13,'','','scada.rules','internal_rules','2026-10-01 00:00:00','2026-10-02 00:00:00')"))return false;
        for(const auto &revision:{QStringLiteral("z-base"),QStringLiteral("a-child")}){
            control::ControlTargetSet set;set.projectId="source-p";set.revisionId=revision;set.rowVersion=59;set.revisionRowVersion=revision==u"z-base"?3:5;
            control::ControlTarget base;base.targetId="manual-sim";base.equipmentId="device-1";base.nodeId="source-node";base.pointId="point-1";base.targetBindingId="binding-1";
            base.action=control::ControlAction::Open;base.approvalRequired=true;base.configRevision=revision;base.sourceGeneration="9007199254740993";base.enabled=true;
            base.permissives={{"permit","point-0","binding-0","17",false}};base.feedback=control::ControlFeedback{"point-0","binding-0","19",false,1700};set.targets.append(base);
            auto protocol=base;protocol.targetId="protocol";protocol.executionMode="protocol";protocol.protocolControl=control::ControlProtocol{"channel-1",42,0xabcdef,false};set.targets.append(protocol);
            auto integer=base;integer.targetId="integer";integer.equipmentId.clear();integer.pointId="point-6";integer.targetBindingId="binding-6";integer.action=control::ControlAction::Setpoint;integer.parameterType=control::ControlParameterType::Int64;
            integer.minimum="-9223372036854775808";integer.maximum="9223372036854775807";integer.permissives.clear();integer.feedback.reset();set.targets.append(integer);
            auto decimal=integer;decimal.targetId="decimal";decimal.pointId="point-2";decimal.targetBindingId="binding-2";decimal.parameterType=control::ControlParameterType::Decimal;decimal.minimum="-9007199254740993.50";decimal.maximum="9007199254740993.50";set.targets.append(decimal);
            auto boolean=integer;boolean.targetId="boolean";boolean.equipmentId="fire-controller";boolean.pointId="point-0";boolean.targetBindingId="binding-0";boolean.parameterType=control::ControlParameterType::Boolean;boolean.minimum.clear();boolean.maximum.clear();boolean.approvalRequired=false;set.targets.append(boolean);
            auto disabled=base;disabled.targetId="disabled";disabled.nodeId=revision==u"z-base"?QString{}:QStringLiteral("unassigned");disabled.enabled=false;set.targets.append(disabled);
            set.scenes={{"manual","人工场景",true,{{"manual-sim",{control::ControlParameterType::None,{}}}},{}},
                {"protocol-scene","协议场景",true,{{"protocol",{control::ControlParameterType::None,{}}}},{}},
                {"integer-scene","整数边界",false,{{"integer",{control::ControlParameterType::Int64,"9223372036854775807"}}},{}},
                {"decimal-scene","精确小数",false,{{"decimal",{control::ControlParameterType::Decimal,"9007199254740993.50"}}},{}}};
            for(int n=0;n<4;++n){control::ControlScene scene;scene.sceneId=QStringLiteral("automatic-%1").arg(n);scene.name="原始自动条件";scene.enabled=n!=2;scene.steps={{"boolean",{control::ControlParameterType::Boolean,"false"}}};
                scene.trigger=control::ControlSceneTrigger{n==0?"pointBoolean":n==1?"pointHigh":n==2?"pointLow":"alarmActivated","source-rules","source-node",n==1?"point-2":n==2?"point-6":"point-0",n==1?"binding-2":n==2?"binding-6":"binding-0",n==3?"alarm-0":"",n==0?"false":n==1?"9007199254740993.50":n==2?"-12.50":""};set.scenes.append(scene);}
            if(!control::validateControlTargetSet(set,&fixtureError)||ControlTargetPackageCodec::encode(set).isEmpty())return false;
            auto stored=set;stored.revisionRowVersion=1; // Native capture must derive the real parent version.
            QSqlQuery q(writer);q.prepare("INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,?,?)");q.addBindValue(revision);q.addBindValue(QVariant::fromValue(set.rowVersion));q.addBindValue(QString::fromUtf8(control::encodeControlTargetSet(stored)));
            if(!q.exec()){fixtureError="CONTROL_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;}sourceControlTargets.append(set);
        }
        return true;
    }
    QVector<control::ControlCommand> sourceCommands;
    QVector<ControlTargetOperationRecord> sourceOperations;
    QVector<control::ControlRecoveryRecord> sourceRecovery;
    bool sourceHistoryRows(bool archived=false){
        sourceCommands.clear();sourceOperations.clear();sourceRecovery.clear();
        const auto put=[&](const char *statement,const QVariantList &args){QSqlQuery q(writer);q.prepare(QString::fromLatin1(statement));for(const auto &v:args)q.addBindValue(v);
            if(q.exec())return true;fixtureError="CONTROL_HISTORY_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;};
        const auto created=QDateTime::fromString("2026-10-02T00:00:00.123Z",Qt::ISODateWithMs);
        for(const auto &set:sourceControlTargets){
            ControlTargetOperationRecord op;op.projectId=set.projectId;op.operationId="operation-"+set.revisionId;op.actorId="retired-operator";
            op.requestSha256=QByteArray(64,'a');op.result=set;op.result.rowVersion=2;op.result.revisionRowVersion=1;op.createdAtUtc=created;
            if(ControlTargetOperationPackageCodec::encode(op).isEmpty()){fixtureError="CONTROL_OPERATION_FIXTURE_INVALID";return false;}
            if(!put("INSERT INTO project_control_operations(project_id,operation_id,revision_id,actor_id,request_sha256,result_json,created_at) VALUES(?,?,?,?,?,?,?)",
                {op.projectId,op.operationId,op.result.revisionId,op.actorId,op.requestSha256,QString::fromUtf8(control::encodeControlTargetSet(op.result)),op.createdAtUtc}))return false;
            sourceOperations.append(op);
        }
        for(int n=0;n<10;++n){
            control::ControlCommand c;c.projectId="source-p";c.commandId=QStringLiteral("command-%1").arg(n);c.idempotencyKey=QStringLiteral("idempotency-%1").arg(n);
            c.target=sourceControlTargets[n%2].targets[n==1?2:n==4?3:n==5?1:n==6?4:0];
            if(n!=2&&n!=3)c.target.feedback.reset();
            c.parameter=c.target.parameterType==control::ControlParameterType::Int64?control::ControlParameter{control::ControlParameterType::Int64,"9223372036854775807"}:
                c.target.parameterType==control::ControlParameterType::Decimal?control::ControlParameter{control::ControlParameterType::Decimal,"9007199254740993.50"}:
                c.target.parameterType==control::ControlParameterType::Boolean?control::ControlParameter{control::ControlParameterType::Boolean,"false"}:control::ControlParameter{};
            c.actor={"retired-operator","83111e8b-98f2-4a0f-a3b4-453cb72ab7b2",9007199254740993ULL};
            c.createdAtUtc=created;c.updatedAtUtc=created.addSecs(2);c.deadlineUtc=created.addSecs(120);c.rowVersion=9007199254740995ULL;
            c.status=static_cast<control::ControlStatus>(n);c.archived=archived||n==9;
            if(n!=0){c.approver={"retired-approver","b6efc105-a340-42df-97b5-ea8f0a5c3fea",9};c.approvedAtUtc=created.addSecs(1);}
            if(n==2||n==3||n==4||n==5||n==9)c.executionGeneration=9007199254740997ULL;
            if(n==2||n==3){control::ControlFeedbackEvidence e;e.armedAtUtc=created.addSecs(1);e.deadlineUtc=e.armedAtUtc.addMSecs(1700);e.streamId="historical-stream";
                e.baselineReceived={created.toSecsSinceEpoch(),123000000};
                if(n==3){e.protocolCompletedAtUtc=created.addMSecs(1500);c.reasonCode="CONTROL_FEEDBACK_PENDING";}
                c.feedbackEvidence=e;}
            c.requestSha256=control::controlCommandDigest(c);
            if(!control::validateControlCommand(c,&fixtureError))return false;
            if(!put("INSERT INTO control_commands(project_id,command_id,actor_id,node_id,target_binding_id,idempotency_key,request_sha256,row_version,command_status,deadline_at,updated_at,archived,command_json) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)",
                {c.projectId,c.commandId,c.actor.actorId,c.target.nodeId,c.target.targetBindingId,c.idempotencyKey,c.requestSha256,QVariant::fromValue(c.rowVersion),control::controlStatusName(c.status),c.deadlineUtc,c.updatedAtUtc,c.archived?1:0,QString::fromUtf8(control::encodeControlCommand(c))}))return false;
            sourceCommands.append(c);
        }
        return true;
    }
    bool sourceRecoveryRows(bool archived=false){
        if(!sourceHistoryRows(archived))return false;
        auto original=sourceCommands[5];original.archived=false;original.status=control::ControlStatus::Dispatching;
        if(!control::validateControlCommand(original,&fixtureError))return false;
        const auto &target=original.target;const auto &p=*target.protocolControl;
        PowerComm::ControlWire::Execution execution{original.projectId,original.commandId,target.nodeId,p.channelId,target.configRevision,target.targetBindingId,
            target.sourceGeneration,original.executionGeneration,7,p.commonAddress,p.ioa,p.close,original.deadlineUtc,control::controlCommandToJson(original)};
        const QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",original.projectId},{"commandId",original.commandId},
            {"nodeId",target.nodeId},{"instanceId","historical-instance"},{"sessionEpoch",QString::number(original.executionGeneration)},{"channelGeneration","7"},
            {"executionSha256",QString::fromLatin1(execution.digest().toHex())},{"command",control::controlCommandToJson(original)}};
        if(!execution.valid()||!PowerComm::ControlWire::requestExecution(request)){fixtureError="CONTROL_RECOVERY_DISPATCH_FIXTURE_INVALID";return false;}
        for(const QString kind:{QStringLiteral("execution"),QStringLiteral("release"),QStringLiteral("occupancy")}){
            control::ControlRecoveryRecord r;r.projectId="source-p";r.commandId=kind=="execution"?original.commandId:QStringLiteral("command-9");r.kind=kind;
            r.recordId=control::recoveryRecordId(kind,r.commandId);r.archived=archived;r.resourceKey=QStringLiteral("");
            if(kind=="execution")r.payload={{"request",request},{"executionSha256",request["executionSha256"]}};
            if(kind=="release")r.payload={{"schemaVersion",1},{"projectId",r.projectId},{"commandId",r.commandId},{"operationId",r.recordId},{"rowVersion","1"},{"reviewVersion","1"},
                {"status","awaiting_approval"},{"requestedActor",QJsonObject{{"actorId","retired-operator"}}},{"approvedActor",QJsonObject{{"actorId","retired-approver"}}},
                {"evidence",QJsonObject{{"finding","physical review"}}},{"reviews",QJsonArray{QJsonObject{{"actor",QJsonObject{{"actorId","prior-reviewer"}}}}}}};
            if(kind=="occupancy"){r.payload={{"resource",QJsonArray{"equipment","source-p","device-1"}}};r.resourceKey=control::recoveryDigest(r.payload);r.occupied=!archived;}
            if(ControlRecoveryPackageCodec::encode(r).isEmpty()){fixtureError="CONTROL_RECOVERY_FIXTURE_INVALID_"+kind;return false;}
            QSqlQuery q(writer);q.prepare("INSERT INTO control_recovery_records(project_id,record_kind,record_id,command_id,row_version,archived,occupied,resource_key,record_json) VALUES(?,?,?,?,?,?,?,?,?)");
            for(const auto &value:QVariantList{r.projectId,r.kind,r.recordId,r.commandId,QVariant::fromValue(r.rowVersion),r.archived,r.occupied,r.resourceKey,control::recoveryCanonical(control::controlRecoveryRecordToJson(r))})q.addBindValue(value);
            if(!q.exec()){fixtureError="CONTROL_RECOVERY_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;}sourceRecovery.append(r);
        }
        return true;
    }
    bool sourceConfigurationRows(){
        sourceEquipment.clear();sourceScreens.clear();sourceEngineering.clear();sourceForwarding.clear();
        const auto bytes=[](const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);};
        const auto digest=[](QByteArrayView v){return QCryptographicHash::hash(v,QCryptographicHash::Sha256);};
        const auto put=[&](const char *sqlText,const QVariantList &args){QSqlQuery q(writer);q.prepare(QString::fromLatin1(sqlText));for(const auto &v:args)q.addBindValue(v);
            if(q.exec())return true;fixtureError="INSTALLATION_CONFIGURATION_FIXTURE_SQL_"+q.lastError().nativeErrorCode();return false;};
        QFile cadFile(QFINDTESTDATA("../../contracts/screens/v1/examples/cad-floor.scene.json"));
        if(!cadFile.open(QIODevice::ReadOnly)){fixtureError="CAD_FIXTURE_MISSING";return false;}const auto cadTemplate=QJsonDocument::fromJson(cadFile.readAll()).object();
        QFile drawingFile(QFINDTESTDATA("../fixtures/cad/simple-floor-2018.dwg"));
        if(!drawingFile.open(QIODevice::ReadOnly)){fixtureError="DWG_FIXTURE_MISSING";return false;}const auto drawing=drawingFile.readAll();
        const auto png=QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jvSQAAAAASUVORK5CYII=");
        for(const auto &revision:{QStringLiteral("z-base"),QStringLiteral("a-child")}){
            equipment::EquipmentDirectory directory;directory.projectId="source-p";directory.auxiliaryModules=QStringList{"fire","general"};
            directory.stations.append({"station-1","原始站","S1","保留说明"});equipment::Area area;
            area.areaId="area-1";area.stationId="station-1";area.name="设备室";area.type=equipment::AreaType::Room;directory.areas.append(area);
            equipment::Equipment device;device.equipmentId="device-1";device.stationId="station-1";device.areaId="area-1";device.name="原始断路器";device.category="breaker";
            device.configurationStatus=equipment::ConfigurationStatus::Ready;device.pointSlots.append({"position","位置",{equipment::PointSemantic::DoublePoint},"",true});device.pointBindings.append({"equipment-position","position","point-1"});device.pointSlots.append({"permit","许可及反馈",{equipment::PointSemantic::SinglePoint},"",true});device.pointBindings.append({"equipment-permit","permit","point-0"});
            equipment::AttributeDefinition counter;counter.attributeId="operations";counter.name="操作次数";counter.type=equipment::AttributeType::Int64;counter.unit="次";counter.required=true;
            equipment::AttributeDefinition decimal;decimal.attributeId="rated";decimal.name="额定电流";decimal.type=equipment::AttributeType::Decimal;decimal.unit="A";decimal.precision=2;decimal.required=true;
            device.attributeDefinitions={counter,decimal};device.attributeValues={{"operations",QStringLiteral("9223372036854775807")},{"rated",QStringLiteral("9007199254740993.50")}};
            directory.equipment.append(device);
            equipment::Equipment fire;fire.equipmentId="fire-controller";fire.stationId="station-1";fire.areaId="area-1";fire.name="消防主机";fire.category="fire";
            fire.pointSlots.append({"fire","火警",{equipment::PointSemantic::SinglePoint},"",true});fire.pointBindings.append({"equipment-fire","fire","point-0"});
            equipment::AuxiliaryMonitoring monitoring;monitoring.profileId="fireController";monitoring.externalSystemId="external-system";monitoring.externalObjectId="source-object";monitoring.signalBindings.append({"fire","fire",false});fire.auxiliaryMonitoring=monitoring;directory.equipment.append(fire);
            equipment::EquipmentDirectoryRecord equipmentRecord{"source-p",revision,23,equipment::encodeEquipmentDirectory(directory),{}};
            if(equipmentRecord.directoryJson.isEmpty()||EquipmentDirectoryPackageCodec::encode(equipmentRecord).isEmpty()){fixtureError="EQUIPMENT_FIXTURE_INVALID";return false;}
            equipmentRecord.sha256=digest(equipmentRecord.directoryJson);
            if(!put("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,?,?)",{revision,QVariant::fromValue(equipmentRecord.rowVersion),QString::fromUtf8(equipmentRecord.directoryJson)}))return false;sourceEquipment.append(equipmentRecord);
            for(const auto &screenId:{QStringLiteral("main"),QStringLiteral("other")}){
                auto scene=cadTemplate;scene["projectId"]="source-p";scene["screenId"]=screenId;
                auto background=scene["cadBackground"].toObject();background["sourceFileId"]="drawing-original";background["sourceSha256"]=QString::fromLatin1(digest(drawing).toHex());background["sourceName"]="floor.dwg";scene["cadBackground"]=background;
                auto elements=scene["elements"].toArray();auto label=elements[0].toObject();label["linkScreenId"]=screenId==u"main"?"other":"main";elements[0]=label;
                auto value=elements[1].toObject();auto binding=value["binding"].toObject();binding["nodeId"]="source-node";value["binding"]=binding;elements[1]=value;
                auto image=label;image["id"]="image-1";image["kind"]="image";image.remove("cornerRadius");image.remove("linkScreenId");image.remove("equipmentId");image.remove("groupId");image["resourceId"]="logo";elements.append(image);scene["elements"]=elements;
                scene["resources"]=QJsonArray{QJsonObject{{"id","logo"},{"mediaType","image/png"},{"sha256",QString::fromLatin1(digest(png).toHex())},{"dataBase64",QString::fromLatin1(png.toBase64())}}};
                screens::ScreenSceneRecord record{"source-p",revision,screenId,29,bytes(scene)};
                if(!screens::validateScreenSceneRecord(record,&fixtureError))return false;
                if(!put("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES(?,?,?,?)",{revision,screenId,QVariant::fromValue(record.rowVersion),QString::fromUtf8(record.sceneJson)}))return false;sourceScreens.append(record);
            }
            auto setup=emptyEngineeringSetup(u"source-p",u"auxiliary");const QByteArray csv="sourcePointId,name,type,ioa,typeId\ns01,Fire,single_point,100,30\n";
            QJsonObject file{{"fileId","input-original"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},{"sha256",QString::fromLatin1(digest(csv).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
            QJsonObject source{{"channelId","channel-1"},{"name","原始来源"},{"vendor","原厂"},{"protocolId","iec104"},{"nodeId","source-node"},{"remoteAddress","192.0.2.10"},{"port",2410},{"commonAddress",42},{"stationTimeZone","Asia/Shanghai"},{"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","S1"},{"stationName","原始站"},{"files",QJsonArray{file}}};
            setup["sources"]=QJsonArray{source};auto drawingInput=file;drawingInput["fileId"]="drawing-original";drawingInput["name"]="floor.dwg";drawingInput["format"]="dwg";drawingInput["contentBase64"]=QString::fromLatin1(drawing.toBase64());drawingInput["sha256"]=QString::fromLatin1(digest(drawing).toHex());setup["drawings"]=QJsonArray{drawingInput};
            EngineeringSetupRecord engineering{"source-p",revision,31,bytes(setup)};if(!validateEngineeringSetupRecord(engineering,&fixtureError))return false;
            if(!put("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,?,?)",{revision,QVariant::fromValue(engineering.rowVersion),QString::fromUtf8(engineering.setupJson)}))return false;sourceEngineering.append(engineering);
            ForwardingConfiguration configuration;configuration.projectId="source-p";
            ForwardingDestination udp;udp.destinationId="udp";udp.name="原始UDP";udp.nodeId="source-node";udp.enabled=true;udp.protocol=ForwardingProtocol::UdpSender;
            ForwardingUdpSenderSettings udpSettings;udpSettings.remoteAddress="192.0.2.20";udpSettings.remotePort=39991;udpSettings.localAddress="127.0.0.1";udpSettings.maximumPendingBatches=128;udp.udpSender=udpSettings;udp.sendPolicy.mode=ForwardingSendMode::ChangeOrPeriodic;udp.sendPolicy.intervalMs=2000;configuration.destinations.append(udp);
            ForwardingDestination iec;iec.destinationId="iec104";iec.name="原始104";iec.nodeId="source-node";iec.enabled=false;iec.protocol=ForwardingProtocol::Iec104Server;iec.iec104Server=ForwardingIec104ServerSettings{};iec.iec104Server->listenAddress="127.0.0.1";iec.iec104Server->port=12404;iec.iec104Server->commonAddress=42;configuration.destinations.append(iec);
            ForwardingDestination modbus;modbus.destinationId="modbus";modbus.name="原始Modbus";modbus.nodeId="source-node";modbus.enabled=true;modbus.protocol=ForwardingProtocol::ModbusTcpServer;modbus.modbusTcpServer=ForwardingModbusTcpServerSettings{};modbus.modbusTcpServer->listenAddress="127.0.0.1";modbus.modbusTcpServer->port=1502;configuration.destinations.append(modbus);
            ForwardingMapping state;state.mappingId="fire";state.destinationId="udp";state.sourcePointId="point-0";state.enabled=true;state.operation=ForwardingOperation::BoolInvert;state.udpAddress=ForwardingUdpAddress{"fire.state"};configuration.mappings.append(state);
            ForwardingMapping integer;integer.mappingId="integer";integer.destinationId="iec104";integer.sourcePointId="point-6";integer.expectedPointType=LogicalPointType::Analog;integer.enabled=false;integer.iec104Address=ForwardingIec104Address{200,35};configuration.mappings.append(integer);
            ForwardingMapping real;real.mappingId="real";real.destinationId="modbus";real.sourcePointId="point-2";real.expectedPointType=LogicalPointType::Analog;real.enabled=true;real.operation=ForwardingOperation::ScaleOffset;real.scale=1.25;real.offset=-2.5;real.modbusAddress=ForwardingModbusAddress{};real.modbusAddress->valueEncoding=ForwardingModbusEncoding::Float64;real.modbusAddress->registerCount=4;configuration.mappings.append(real);
            ForwardingConfigurationRecord forwarding{"source-p",revision,37,encodeForwardingConfiguration(configuration),{}};
            if(forwarding.configurationJson.isEmpty()||!validateForwardingConfiguration(configuration,&fixtureError))return false;forwarding.sha256=digest(forwarding.configurationJson);
            if(!put("INSERT INTO project_forwarding_configs(revision_id,row_version,configuration_json) VALUES(?,?,?)",{revision,QVariant::fromValue(forwarding.rowVersion),QString::fromUtf8(forwarding.configurationJson)}))return false;sourceForwarding.append(forwarding);
        }
        return true;
    }
    bool sourceRows(bool cycle=false){
        if(!sql("INSERT INTO projects VALUES('source-p','恢复原始工程','active','a-child',9,'2026-10-01 00:00:00','2026-10-02 00:00:00')"))return false;
        if(!sql("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('z-base','source-p',NULL,1,'published','基线',3,'2026-10-01 00:00:00','2026-10-02 00:00:00')"))return false;
        if(!sql("UPDATE project_revisions SET forward_runtime_model='{\"schemaVersion\":6}',forward_runtime_sha256=SHA2('{\"schemaVersion\":6}',256),forward_runtime_source_row_version=3 WHERE revision_id='z-base'"))return false;
        if(!sql("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('a-child','source-p','z-base',2,'published','后继',5,'2026-10-01 00:00:00','2026-10-02 00:00:00')"))return false;
        return sourceAcquisitionRows()&&sourceConfigurationRows()&&sourceAlarmRows()&&sourceControlRows()&&(!cycle||sql("UPDATE project_revisions SET based_on_revision_id='a-child' WHERE revision_id='z-base'"));
    }
    bool removeSourceRows(){return sql("DELETE FROM control_recovery_records WHERE project_id='source-p'")&&sql("DELETE FROM control_commands WHERE project_id='source-p'")
        &&sql("DELETE FROM project_control_operations WHERE project_id='source-p'")
        &&sql("DELETE FROM project_control_targets WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM iam_system_subjects WHERE system_id='source-rules' AND project_id='source-p'")
        &&sql("DELETE FROM project_alarm_rules WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM project_engineering_setups WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM project_screen_scenes WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM project_equipment_directories WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM project_forwarding_configs WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM logical_points WHERE revision_id IN ('z-base','a-child')")
        &&sql("DELETE FROM project_channels WHERE revision_id IN ('z-base','a-child')")
        &&sql("UPDATE project_revisions SET based_on_revision_id=NULL WHERE project_id='source-p'")
        &&sql("DELETE FROM project_revisions WHERE project_id='source-p'")&&sql("DELETE FROM projects WHERE project_id='source-p'");}
    bool createSealedSource(bool cycle,PackageRecoveryStoredPlan *out,QString *error,std::function<bool()> change={},QString *attemptedJob=nullptr){
        const auto cleanup=qScopeGuard([&]{removeSourceRows();});
        if(!sourceRows(cycle)){if(error)*error=fixtureError;return false;}
        if(change&&!change()){if(error)*error=fixtureError;return false;}
        const auto path=root.filePath(QStringLiteral("source-%1.pcspkg").arg(++operation));
        auto capture=EncryptedPackageCaptureWriter::open(path,sourceKey,registry,{},error);if(!capture)return false;
        auto native=MySqlPackageSnapshotRepository::connect(config,{});if(!native)return false;
        auto captured=native.value()->captureInstance([&](QStringView id,QByteArrayView payload,QString *why){return capture->append(id,payload,why);});
        if(!captured){if(error)*error=captured.error().diagnosticCode;return false;}const auto &s=captured.value();PackageManifest manifest;
        manifest.formatVersion=2;manifest.scope=PackageScope::Instance;manifest.packageType=PackageCoverage::FullBackup;
        manifest.packageId=s.captureId;manifest.producerVersion="installation-test";manifest.sourceDeploymentId="source-deployment";
        manifest.sourceIdentityDomainId="source-domain";manifest.sourceSchemaVersion=quint32(s.sourceSchemaVersion);manifest.exportBoundaryUtc=s.boundaryUtc;
        manifest.security={true,"AES-256-GCM","test:source-key"};manifest.projects=s.projects;manifest.identitySnapshot=s.identitySnapshot;
        manifest.watermarks=s.watermarks;manifest.externalSecretRefs=s.externalSecretRefs;
        for(const auto &d:registry.descriptors())manifest.modules.append({d.participantId,productionPackageParticipantSchemaVersion(d,manifest.sourceSchemaVersion),true});manifest.entries=capture->entries();
        if(!capture->finish(manifest,error))return false;capture.reset();if(!removeSourceRows())return false;
        QFile file(path);if(!file.open(QIODevice::ReadOnly))return false;OwnedPackageArtifactRef artifact;PackageJob job;
        if(!preparation->upload(actor,file,nullptr,&artifact,error)||!preparation->createUploaded(QStringLiteral("install-operation-%1").arg(operation),actor,artifact,nullptr,&job,error))return false;
        if(attemptedJob)*attemptedJob=job.jobId;
        PackageImportPreflightReport preflight;PackageRecoveryPlan staged;
        if(!preparation->prepare(job.jobId,actor,sourceKey,nullptr,&job,&preflight,error)||!planning->createPlan(job.jobId,actor,sourceKey,nullptr,&staged,error))return false;
        PackageRecoveryIsolationReceipt receipt;
        return isolation->isolate(staged,actor,sourceKey,nullptr,&receipt,error)
            &&staging->remove(artifact,error)&&reader->createPlan(job.jobId,actor,nullptr,out,error);
    }
    auto rehearse(const PackageRecoveryStoredPlan &selected,const MySqlProbeConfig &connection,const PackageCancellationToken *token=nullptr){
        const PackageOperationAuthorizationRequest request{binding.instanceId,actor,InstancePackageOperation::BackupRestore,PackageAuthorizationStage::Commit,actor.subjectId};
        return package_recovery::rehearseProjectInstallation(connection,{},runtime,binding,request,
            DeploymentInstanceGrantProvider::protectedFileReader(grantPath),grants.grants[0].grantId,selected,dependencies,keys,allowed(),token,{}, {},progress);
    }
    bool emptyBusinessTables(){
        for(const auto *table:{"projects","project_revisions","project_channels","logical_points","project_equipment_directories","project_screen_scenes","project_engineering_setups","project_forwarding_configs","project_alarm_rules","project_control_targets","control_commands","project_control_operations","control_recovery_records"})
            if(scalar("SELECT COUNT(*) FROM "+QString::fromLatin1(table))!=0)return false;
        return scalar("SELECT COUNT(*) FROM iam_system_subjects WHERE system_id='source-rules'")==0;
    }
    bool discardNegativeSource(const PackageRecoveryStoredPlan &extra){
        // Only this case's fixture rows in our disposable database. Prevent
        // repeated captures from recursively archiving every prior negative.
        if(extra.plan.jobId.isEmpty()||extra.plan.jobId==plan.plan.jobId||!writer.transaction())return false;
        QString generationId=extra.generationId;
        if(generationId.isEmpty()){
            QSqlQuery q(writer);q.prepare("SELECT generation_id FROM recovery_generations WHERE job_id=? AND owner_actor_id=?");q.addBindValue(extra.plan.jobId);q.addBindValue(actor.subjectId);
            if(!q.exec()){writer.rollback();return false;}if(q.next())generationId=q.value(0).toString();
        }
        for(const auto &command:QList<QPair<QString,QString>>{
            {"DELETE FROM recovery_chunks WHERE generation_id=?",generationId},
            {"DELETE FROM recovery_generations WHERE generation_id=? AND job_id=?",generationId},
            {"DELETE FROM package_jobs WHERE job_id=?",extra.plan.jobId}}){
            QSqlQuery q(writer);q.prepare(command.first);q.addBindValue(command.second);
            if(command.first.contains("AND job_id"))q.addBindValue(extra.plan.jobId);
            if(!q.exec()){writer.rollback();return false;}
        }
        return writer.commit();
    }
    bool refreshRuntime(QString *error){
        runtime.reset();owner.reset();app::AppConfig settings;settings.http.port=0;settings.identity.enabled=true;settings.identity.mysql.host=config.host;settings.identity.mysql.port=config.port;settings.identity.mysql.databaseName=config.databaseName;settings.identity.mysql.username=config.username;settings.identity.mysql.allowEmptyPassword=true;settings.identity.passwordPepperSecretRefs.insert("identity.password.pepper.v1","env:POWERCOMMSCADA_PROJECT_INSTALL_TEST_PEPPER");
        owner=std::make_unique<app::Application>(settings);if(!owner->start(error))return false;
        runtime=owner->stopForRecovery(QDeadlineTimer(120000),error);return bool(runtime);
    }
private slots:
    void initTestCase(){
        const auto base=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!base.startsWith("powercommscada_package_snapshot_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable fixture required");
        config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.username="root";
        config.databaseName=QStringLiteral("powercommscada_recovery_installation_%1").arg(QCoreApplication::applicationPid());
        admin=QSqlDatabase::addDatabase("QMYSQL","installation-admin");admin.setHostName(config.host);admin.setPort(config.port);admin.setDatabaseName(base);QVERIFY(admin.open("root",{}));
        {QSqlQuery q(admin);QVERIFY(q.exec("CREATE DATABASE "+config.databaseName+" CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"));}
        createdDatabase=true;
        const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="installation-test";options.backupConfirmed=true;
        auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
        writer=QSqlDatabase::addDatabase("QMYSQL","installation-writer");writer.setHostName(config.host);writer.setPort(config.port);writer.setDatabaseName(config.databaseName);QVERIFY(writer.open("root",{}));QVERIFY(sql("SET time_zone='+00:00'"));
        auto i=MySqlIdentityRepository::connect(config,{});QVERIFY(i);identities=i.takeValue();
        identity::LoginIdentityRecord account;account.user.userId="restore-user";account.user.username=account.user.normalizedUsername="restore-user";account.user.displayName="Restore user";
        account.password={identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,QByteArray(16,'s'),QByteArray(32,'h'),"fixture.pepper.v1"};
        auto created=identities->create(account);QVERIFY(created);auto issued=identity::SessionTokenService{}.issue(created.value().user,QDateTime::currentDateTimeUtc());QVERIFY(issued);
        auto sess=MySqlSessionRepository::connect(config,{});QVERIFY(sess);sessions=sess.takeValue();QVERIFY(sessions->create(issued->record));actor={created.value().user.userId,issued->record.sessionId,created.value().user.authzVersion};
        QVERIFY(root.isValid());const auto now=QDateTime::currentDateTimeUtc();grants={1,binding.instanceId,{{"installation-grant",binding.instanceId,actor.subjectId,PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore),actor.authzVersion,now.addSecs(-60),now.addSecs(1800),true}}};
        grantPath=root.filePath("grants.json");QVERIFY(saveGrant());provider=std::make_unique<DeploymentInstanceGrantProvider>(binding.instanceId,DeploymentInstanceGrantProvider::humanSessionReader(*identities,*sessions),DeploymentInstanceGrantProvider::protectedFileReader(grantPath));authorization=std::make_unique<PackageOperationAuthorization>(*provider);
        QString error;QVERIFY(registerProductionPackageParticipants(&registry,&error));const auto privatePath=root.filePath("ciphertext");QVERIFY(QDir().mkdir(privatePath));QVERIFY(QFile::setPermissions(privatePath,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));staging=PackageImportStaging::open(privatePath,registry,{},&error);QVERIFY2(staging,qPrintable(error));
        auto j=MySqlPackageJobRepository::connect(config,{});QVERIFY(j);jobs=j.takeValue();auto t=MySqlPackageRecoveryTargetRepository::connect(config,{},binding);QVERIFY(t);target=t.takeValue();auto r=MySqlPackageRecoveryIsolationRepository::connect(config,{},binding);QVERIFY(r);repository=r.takeValue();
        preparation=std::make_unique<PackageImportPreparationService>(binding.instanceId,*staging,*jobs,*authorization);QVERIFY(preparation->reconcileInterrupted());planning=std::make_unique<PackageRecoveryPlanningService>(binding.instanceId,*staging,*jobs,*target,dependencies,*authorization);
        keys.value={binding,"vault:installation-key","version-1",QByteArray(32,'k')};isolation=std::make_unique<PackageRecoveryIsolationService>(binding.instanceId,*staging,*jobs,*repository,*target,dependencies,keys,*authorization);QVERIFY(isolation->reconcileInterrupted());reader=std::make_unique<PackageRecoveryStoredSourceService>(binding.instanceId,*repository,*target,dependencies,keys,*authorization);
        QVERIFY2(createSealedSource(false,&plan,&error),qPrintable(error));
        QCOMPARE(plan.plan.source.schemaVersion,quint32(37));
        QCOMPARE(plan.plan.target.schemaVersion,quint32(37));
        QVERIFY(qputenv("POWERCOMMSCADA_PROJECT_INSTALL_TEST_PEPPER",QByteArray(32,'p')));available=true;
    }
    void init(){
        if(!available)return;QString error;
        QVERIFY2(refreshRuntime(&error),qPrintable(error));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&plan,&error),qPrintable(error));
    }
    void pendingRowsRoundTripThenRollback(){
        if(!available)QSKIP("Fixture unavailable");const auto before=target->capture(allowed());QVERIFY(before);
        PackageRecoveryProjectRecords selected;PackageRecoveryCommitCheck checked;QString error;
        QVERIFY2(reader->checkProjectRecordsBeforeCommit(plan,actor,nullptr,&checked,&selected,&error),qPrintable(error));
        QCOMPARE(selected.controlTargets.size(),sourceControlTargets.size());QCOMPARE(selected.systemSubjectEvidence.size(),1);
        QCOMPARE(SystemSubjectPackageCodec::encode(selected.systemSubjectEvidence[0].value),SystemSubjectPackageCodec::encode(sourceSystem));
        for(const auto &v:sourceControlTargets){bool found=false;for(const auto &r:selected.controlTargets)if(r.value.revisionId==v.revisionId){QCOMPARE(ControlTargetPackageCodec::encode(r.value),ControlTargetPackageCodec::encode(v));found=true;}QVERIFY(found);}
        QCOMPARE(selected.alarmRules.size(),sourceAlarmRules.size());
        for(const auto &v:sourceAlarmRules){bool found=false;for(const auto &r:selected.alarmRules)if(r.value.rule.configRevision==v.rule.configRevision&&r.value.rule.ruleId==v.rule.ruleId){QCOMPARE(AlarmRulePackageCodec::encode(r.value),AlarmRulePackageCodec::encode(v));found=true;}QVERIFY(found);}
        QCOMPARE(selected.channels.size(),sourceChannels.size());QCOMPARE(selected.points.size(),sourcePoints.size());
        QCOMPARE(selected.equipment.size(),sourceEquipment.size());QCOMPARE(selected.screens.size(),sourceScreens.size());
        QCOMPARE(selected.engineering.size(),sourceEngineering.size());QCOMPARE(selected.forwarding.size(),sourceForwarding.size());
        for(const auto &v:sourceChannels){bool found=false;for(const auto &record:selected.channels)if(record.value==v)found=true;QVERIFY(found);}
        for(const auto &v:sourcePoints){bool found=false;for(const auto &record:selected.points)if(record.value==v)found=true;QVERIFY(found);}
        for(const auto &v:sourceEquipment){bool found=false;for(const auto &r:selected.equipment)if(r.value.revisionId==v.revisionId){QCOMPARE(EquipmentDirectoryPackageCodec::encode(r.value),EquipmentDirectoryPackageCodec::encode(v));found=true;}QVERIFY(found);}
        for(const auto &v:sourceScreens){bool found=false;for(const auto &r:selected.screens)if(r.value.revisionId==v.revisionId&&r.value.screenId==v.screenId){QCOMPARE(ScreenScenePackageCodec::encode(r.value),ScreenScenePackageCodec::encode(v));found=true;}QVERIFY(found);}
        for(const auto &v:sourceEngineering){bool found=false;for(const auto &r:selected.engineering)if(r.value.revisionId==v.revisionId){QCOMPARE(r.value.setupJson,v.setupJson);QCOMPARE(r.value.rowVersion,v.rowVersion);found=true;}QVERIFY(found);}
        for(const auto &v:sourceForwarding){bool found=false;for(const auto &r:selected.forwarding)if(r.value.revisionId==v.revisionId){QCOMPARE(ForwardingConfigurationPackageCodec::encode(r.value),ForwardingConfigurationPackageCodec::encode(v));found=true;}QVERIFY(found);}
        for(int n=0;n<2;++n){const auto result=rehearse(plan,config);QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));
            QCOMPARE(result.value().insertedProjects,quint64(1));QCOMPARE(result.value().insertedRevisions,quint64(2));QCOMPARE(result.value().runtimeArtifactsOmitted,quint64(1));QCOMPARE(result.value().verifiedRows,quint64(55));
            QCOMPARE(result.value().insertedControlTargets,quint64(2));QCOMPARE(result.value().insertedAlarmRules,quint64(22));QCOMPARE(result.value().insertedChannels,quint64(4));QCOMPARE(result.value().insertedPoints,quint64(14));
            QCOMPARE(result.value().insertedEquipment,quint64(2));QCOMPARE(result.value().insertedScreens,quint64(4));QCOMPARE(result.value().insertedEngineering,quint64(2));QCOMPARE(result.value().insertedForwarding,quint64(2));QVERIFY(emptyBusinessTables());
            QVERIFY(result.value().rolledBack&&!result.value().executionEligible&&!result.value().activationEligible&&!result.value().pendingRegistrationComplete);
            QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
            QCOMPARE(scalar("SELECT COUNT(*) FROM project_channels"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM logical_points"),quint64(0));}
        const auto after=target->capture(allowed());QVERIFY(after);QCOMPARE(after.value().inventorySha256,before.value().inventorySha256);
        {const auto restore=qScopeGuard([&]{grants.grants[0].enabled=true;QVERIFY(saveGrant());});
            grants.grants[0].enabled=false;QVERIFY(saveGrant());
            QVERIFY(!reader->checkProjectRecordsBeforeCommit(plan,actor,nullptr,&checked,&selected,&error));
            QVERIFY(selected.projects.isEmpty()&&selected.alarmRules.isEmpty()&&selected.forwarding.isEmpty()&&selected.controlTargets.isEmpty()&&selected.systemSubjectEvidence.isEmpty());QVERIFY(!checked.evidenceCurrent);
        }
    }
    void identicalActiveRowsKeptAndContentOrGlobalIdConflictsBlock(){
        if(!available)QSKIP("Fixture unavailable");QString error;QVERIFY(sourceRows());PackageRecoveryStoredPlan current;
        const auto cleanup=qScopeGuard([&]{removeSourceRows();sql("DELETE FROM project_revisions WHERE project_id='elsewhere'");sql("DELETE FROM projects WHERE project_id='elsewhere'");});
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));auto kept=rehearse(current,config);QVERIFY2(kept,kept?"":qPrintable(kept.error().diagnosticCode));
        QCOMPARE(kept.value().keptProjects,quint64(1));QCOMPARE(kept.value().keptRevisions,quint64(2));QCOMPARE(kept.value().insertedRevisions,quint64(0));
        QCOMPARE(kept.value().keptChannels,quint64(4));QCOMPARE(kept.value().keptPoints,quint64(14));QCOMPARE(kept.value().verifiedRows,quint64(55));
        QCOMPARE(kept.value().keptControlTargets,quint64(2));QCOMPARE(kept.value().keptAlarmRules,quint64(22));QCOMPARE(kept.value().keptEquipment,quint64(2));QCOMPARE(kept.value().keptScreens,quint64(4));QCOMPARE(kept.value().keptEngineering,quint64(2));QCOMPARE(kept.value().keptForwarding,quint64(2));
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_status='active' AND active_revision_id='a-child'"),quint64(1));
        QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions WHERE forward_runtime_model IS NOT NULL"),quint64(1));
        QVERIFY(sql("UPDATE projects SET name='conflicting content' WHERE project_id='source-p'"));QVERIFY(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error));
        auto conflict=rehearse(current,config);QVERIFY(!conflict);QCOMPARE(conflict.error().diagnosticCode,QStringLiteral("RECOVERY_PROJECT_CONFLICT"));QVERIFY(removeSourceRows());
        QVERIFY(sql("INSERT INTO projects VALUES('elsewhere','Elsewhere','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('a-child','elsewhere',NULL,2,'draft','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error));QVERIFY(!rehearse(current,config));QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_id='source-p'"),quint64(0));
        QVERIFY(sql("DELETE FROM project_revisions WHERE project_id='elsewhere'"));QVERIFY(sql("DELETE FROM projects WHERE project_id='elsewhere'"));
    }
    void revisionInsertPermissionDeniedRollsBackProjectInsert(){
        if(!available)QSKIP("Fixture unavailable");QVERIFY(sql("CREATE USER 'installation_limited'@'127.0.0.1' IDENTIFIED BY ''"));
        createdLimitedUser=true;
        const auto cleanup=qScopeGuard([&]{if(createdLimitedUser&&sql("DROP USER 'installation_limited'@'127.0.0.1'"))createdLimitedUser=false;});
        QVERIFY(sql("GRANT SELECT,LOCK TABLES,TRIGGER ON "+config.databaseName+".* TO 'installation_limited'@'127.0.0.1'"));
        QVERIFY(sql("GRANT INSERT ON "+config.databaseName+".projects TO 'installation_limited'@'127.0.0.1'"));
        auto limited=config;limited.username="installation_limited";const auto result=rehearse(plan,limited);
        QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_REVISION_WRITE_FAILED"));QCOMPARE(result.error().code,DbErrorCode::PermissionDenied);
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
        QVERIFY(sql("DROP USER 'installation_limited'@'127.0.0.1'"));
        createdLimitedUser=false;
    }
    void acquisitionConflictsAndExistingRevisionAdditionsAreRejected(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan current;
        QVERIFY(sourceRows());const auto cleanup=qScopeGuard([&]{removeSourceRows();});
        QVERIFY(sql("UPDATE project_channels SET node_id='changed-node' WHERE revision_id='a-child' AND channel_id='channel-1'"));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));
        const auto channelConflict=rehearse(current,config);QVERIFY(!channelConflict);QCOMPARE(channelConflict.error().diagnosticCode,QStringLiteral("RECOVERY_PROJECT_CONFLICT"));
        QVERIFY(removeSourceRows());QVERIFY(sourceRows());
        QVERIFY(sql("UPDATE logical_points SET unit='changed' WHERE revision_id='a-child' AND point_id='point-2'"));
        QVERIFY(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error));
        const auto pointConflict=rehearse(current,config);QVERIFY(!pointConflict);QCOMPARE(pointConflict.error().diagnosticCode,QStringLiteral("RECOVERY_PROJECT_CONFLICT"));
        QVERIFY(removeSourceRows());QVERIFY(sourceRows());
        QVERIFY(sql("DELETE FROM logical_points WHERE revision_id='a-child' AND point_id='point-2'"));
        QVERIFY(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error));const auto point=rehearse(current,config);
        QVERIFY(!point);QCOMPARE(point.error().diagnosticCode,QStringLiteral("RECOVERY_POINT_EXISTING_REVISION_WRITE_FORBIDDEN"));
        QVERIFY(removeSourceRows());QVERIFY(sourceRows());
        QVERIFY(sql("DELETE FROM project_channels WHERE revision_id='a-child' AND channel_id='metadata-only'"));
        QVERIFY(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error));const auto channel=rehearse(current,config);
        QVERIFY(!channel);QCOMPARE(channel.error().diagnosticCode,QStringLiteral("RECOVERY_CHANNEL_EXISTING_REVISION_WRITE_FORBIDDEN"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_status='active' AND active_revision_id='a-child'"),quint64(1));
        QCOMPARE(scalar("SELECT COUNT(*) FROM project_channels"),quint64(3));QCOMPARE(scalar("SELECT COUNT(*) FROM logical_points"),quint64(14));
    }
    void acquisitionInsertPermissionsRollBackAllEarlierRows(){
        if(!available)QSKIP("Fixture unavailable");QVERIFY(sql("CREATE USER 'installation_limited'@'127.0.0.1' IDENTIFIED BY ''"));createdLimitedUser=true;
        const auto cleanup=qScopeGuard([&]{if(createdLimitedUser&&sql("DROP USER 'installation_limited'@'127.0.0.1'"))createdLimitedUser=false;});
        QVERIFY(sql("GRANT SELECT,LOCK TABLES,TRIGGER ON "+config.databaseName+".* TO 'installation_limited'@'127.0.0.1'"));
        QVERIFY(sql("GRANT INSERT ON "+config.databaseName+".projects TO 'installation_limited'@'127.0.0.1'"));
        QVERIFY(sql("GRANT INSERT ON "+config.databaseName+".project_revisions TO 'installation_limited'@'127.0.0.1'"));
        auto limited=config;limited.username="installation_limited";
        auto result=rehearse(plan,limited);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_CHANNEL_WRITE_FAILED"));QCOMPARE(result.error().code,DbErrorCode::PermissionDenied);
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
        QVERIFY(sql("GRANT INSERT ON "+config.databaseName+".project_channels TO 'installation_limited'@'127.0.0.1'"));
        result=rehearse(plan,limited);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_POINT_WRITE_FAILED"));QCOMPARE(result.error().code,DbErrorCode::PermissionDenied);
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
        QCOMPARE(scalar("SELECT COUNT(*) FROM project_channels"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM logical_points"),quint64(0));
        QVERIFY(sql("DROP USER 'installation_limited'@'127.0.0.1'"));createdLimitedUser=false;
    }
    void lateFailuresAfterActualInsertRollBack(){
        if(!available)QSKIP("Fixture unavailable");const auto original=keys.value;
        for(int mode=0;mode<4;++mode){bool observed=false;PackageCancellationToken token;
            progress=[&](const auto &p){if(!observed&&p.insertedProjects==1){observed=true;if(mode==0)keys.value.key=QByteArray(32,'x');if(mode==1){grants.grants[0].enabled=false;QVERIFY(saveGrant());}if(mode==2)token.cancel();if(mode==3)throw std::runtime_error("observer unavailable");}};
            const auto result=rehearse(plan,config,&token);progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());
            QVERIFY2(observed,"No actual provisional INSERT was observed");QVERIFY(!result);QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
        }
    }
    void lateAcquisitionFailuresRollBackTheWholeRehearsal(){
        if(!available)QSKIP("Fixture unavailable");const auto original=keys.value;
        for(int boundary=0;boundary<3;++boundary)for(int mode=0;mode<4;++mode){
            bool observed=false;PackageCancellationToken token;
            progress=[&](const auto &p){
                const bool reached=boundary==0?p.insertedChannels==4&&p.insertedPoints==0:boundary==1?p.insertedPoints==1:p.insertedPoints==14;
                if(!observed&&reached){observed=true;if(mode==0)keys.value.key=QByteArray(32,'x');
                    if(mode==1){grants.grants[0].enabled=false;QVERIFY(saveGrant());}if(mode==2)token.cancel();if(mode==3)throw std::runtime_error("acquisition observer unavailable");}
            };
            const auto result=rehearse(plan,config,&token);progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());
            QVERIFY2(observed,"The required actual acquisition INSERT/readback boundary was not reached");QVERIFY(!result);
            QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
            QCOMPARE(scalar("SELECT COUNT(*) FROM project_channels"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM logical_points"),quint64(0));
        }
    }
    void enabledBindingToAnOutputChannelCannotBeInstalled(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan invalid;
        QVERIFY2(createSealedSource(false,&invalid,&error,[&]{return sql("UPDATE project_channels SET channel_role='forward',protocol_config=NULL WHERE channel_id='channel-1'");}),qPrintable(error));
        const auto result=rehearse(invalid,config);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_POINT_INPUT_CHANNEL_INVALID"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_channels"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM logical_points"),quint64(0));
    }
    void configurationConflictsAndExistingRevisionAdditionsAreRejected(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan current;
        struct Target {const char *table,*field,*path;};
        const Target targets[]={{"project_equipment_directories","directory_json","$.equipment[0].name"},{"project_screen_scenes","scene_json","$.name"},
            {"project_engineering_setups","setup_json","$.sources[0].name"},{"project_forwarding_configs","configuration_json","$.destinations[0].name"}};
        const auto cleanup=qScopeGuard([&]{removeSourceRows();});
        for(const auto &t:targets){
            QVERIFY(removeSourceRows());QVERIFY2(sourceRows(),qPrintable(fixtureError));
            QVERIFY2(sql("UPDATE "+QString::fromLatin1(t.table)+" SET "+QString::fromLatin1(t.field)+"=JSON_SET(CONVERT("+QString::fromLatin1(t.field)+" USING utf8mb4),'"+QString::fromLatin1(t.path)+"','changed content') WHERE revision_id='a-child'"),qPrintable(fixtureError));
            QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));const auto conflict=rehearse(current,config);
            QVERIFY(!conflict);QCOMPARE(conflict.error().diagnosticCode,QStringLiteral("RECOVERY_CONFIGURATION_CONFLICT"));
            QVERIFY(removeSourceRows());QVERIFY2(sourceRows(),qPrintable(fixtureError));
            QVERIFY(sql("DELETE FROM "+QString::fromLatin1(t.table)+" WHERE revision_id='a-child'"));
            QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));const auto missing=rehearse(current,config);
            QVERIFY(!missing);QCOMPARE(missing.error().diagnosticCode,QStringLiteral("RECOVERY_CONFIGURATION_EXISTING_REVISION_WRITE_FORBIDDEN"));
            QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_status='active' AND active_revision_id='a-child'"),quint64(1));
        }
    }
    void configurationInsertPermissionsRollBackAllEarlierRows(){
        if(!available)QSKIP("Fixture unavailable");QVERIFY(sql("CREATE USER 'installation_limited'@'127.0.0.1' IDENTIFIED BY ''"));createdLimitedUser=true;
        const auto cleanup=qScopeGuard([&]{if(createdLimitedUser&&sql("DROP USER 'installation_limited'@'127.0.0.1'"))createdLimitedUser=false;});
        QVERIFY(sql("GRANT SELECT,LOCK TABLES,TRIGGER ON "+config.databaseName+".* TO 'installation_limited'@'127.0.0.1'"));
        for(const auto *table:{"projects","project_revisions","project_channels","logical_points","project_alarm_rules","project_control_targets"})
            QVERIFY(sql("GRANT INSERT ON "+config.databaseName+"."+QString::fromLatin1(table)+" TO 'installation_limited'@'127.0.0.1'"));
        auto limited=config;limited.username="installation_limited";
        for(const auto *table:{"project_equipment_directories","project_screen_scenes","project_engineering_setups","project_forwarding_configs"}){
            const auto rejected=rehearse(plan,limited);QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("RECOVERY_CONFIGURATION_WRITE_FAILED"));QCOMPARE(rejected.error().code,DbErrorCode::PermissionDenied);QVERIFY(emptyBusinessTables());
            QVERIFY(sql("GRANT INSERT ON "+config.databaseName+"."+QString::fromLatin1(table)+" TO 'installation_limited'@'127.0.0.1'"));
        }
        const auto accepted=rehearse(plan,limited);QVERIFY2(accepted,accepted?"":qPrintable(accepted.error().diagnosticCode));QCOMPARE(accepted.value().verifiedRows,quint64(55));QVERIFY(accepted.value().rolledBack);QVERIFY(emptyBusinessTables());
        QVERIFY(sql("DROP USER 'installation_limited'@'127.0.0.1'"));createdLimitedUser=false;
    }
    void configurationLateFailures_data(){
        QTest::addColumn<int>("boundary");QTest::newRow("equipment")<<0;QTest::newRow("screens")<<1;QTest::newRow("engineering")<<2;QTest::newRow("forwarding")<<3;
    }
    void configurationLateFailures(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,boundary);const auto original=keys.value;
        for(int mode=0;mode<4;++mode){bool observed=false;PackageCancellationToken token;
            progress=[&](const auto &p){
                const bool reached=boundary==0?p.insertedEquipment==2:boundary==1?p.insertedScreens==4:boundary==2?p.insertedEngineering==2:p.insertedForwarding==2;
                if(!observed&&reached){observed=true;if(mode==0)keys.value.key=QByteArray(32,'x');if(mode==1){grants.grants[0].enabled=false;QVERIFY(saveGrant());}if(mode==2)token.cancel();if(mode==3)throw std::runtime_error("configuration observer unavailable");}
            };
            const auto result=rehearse(plan,config,&token);progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());
            QVERIFY2(observed,"Required actual configuration INSERT/readback boundary was not reached");QVERIFY(!result);QVERIFY(emptyBusinessTables());
        }
    }
    void incompatibleConfigurationReferences_data(){
        QTest::addColumn<int>("variant");QTest::addColumn<QString>("code");
        QTest::newRow("slot-type")<<0<<QStringLiteral("RECOVERY_EQUIPMENT_POINT_INVALID");
        QTest::newRow("cad-equipment-binding")<<1<<QStringLiteral("RECOVERY_SCREEN_EQUIPMENT_INVALID");
        QTest::newRow("screen-node")<<2<<QStringLiteral("RECOVERY_SCREEN_POINT_NODE_INVALID");
        QTest::newRow("screen-link")<<3<<QStringLiteral("RECOVERY_SCREEN_LINK_MISSING");
        QTest::newRow("forward-node")<<4<<QStringLiteral("RECOVERY_FORWARDING_NODE_MISMATCH");
        QTest::newRow("forward-integer-real-family")<<5<<QStringLiteral("RECOVERY_FORWARDING_POINT_INVALID");
    }
    void incompatibleConfigurationReferences(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,variant);QFETCH(QString,code);QString error;PackageRecoveryStoredPlan invalid;
        const char *changes[]={
            "UPDATE project_equipment_directories SET directory_json=JSON_SET(CONVERT(directory_json USING utf8mb4),'$.equipment[0].slots[0].allowedPointTypes',JSON_ARRAY('analog'))",
            "UPDATE project_screen_scenes SET scene_json=JSON_SET(CONVERT(scene_json USING utf8mb4),'$.elements[1].binding.pointId','point-2')",
            "UPDATE project_screen_scenes SET scene_json=JSON_SET(CONVERT(scene_json USING utf8mb4),'$.elements[1].binding.nodeId','other-node')",
            "UPDATE project_screen_scenes SET scene_json=JSON_SET(CONVERT(scene_json USING utf8mb4),'$.elements[0].linkScreenId','missing-screen')",
            "UPDATE project_forwarding_configs SET configuration_json=JSON_SET(CONVERT(configuration_json USING utf8mb4),'$.destinations[0].nodeId','other-node')",
            "UPDATE project_forwarding_configs SET configuration_json=JSON_SET(CONVERT(configuration_json USING utf8mb4),'$.mappings[1].iec104Address.typeId',36)"};
        QVERIFY2(createSealedSource(false,&invalid,&error,[&]{return sql(QString::fromLatin1(changes[variant]));}),qPrintable(error));
        const auto cleanup=qScopeGuard([&]{QVERIFY(discardNegativeSource(invalid));});
        const auto result=rehearse(invalid,config);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,code);QVERIFY(emptyBusinessTables());
    }
    void alarmRuleConflictsAndExistingRevisionAdditionsAreRejected(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan current;
        const auto cleanup=qScopeGuard([&]{removeSourceRows();});
        QVERIFY2(sourceRows(),qPrintable(fixtureError));
        QVERIFY(sql("UPDATE project_alarm_rules SET conditions_json=JSON_SET(CONVERT(conditions_json USING utf8mb4),'$.booleanValue',true) WHERE revision_id='a-child' AND rule_id='alarm-0'"));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));
        const auto conflict=rehearse(current,config);QVERIFY(!conflict);QCOMPARE(conflict.error().diagnosticCode,QStringLiteral("RECOVERY_ALARM_CONFLICT"));
        QVERIFY(removeSourceRows());QVERIFY(sourceRows());QVERIFY(sql("DELETE FROM project_alarm_rules WHERE revision_id='a-child' AND rule_id='alarm-0'"));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));
        const auto missing=rehearse(current,config);QVERIFY(!missing);QCOMPARE(missing.error().diagnosticCode,QStringLiteral("RECOVERY_ALARM_EXISTING_REVISION_WRITE_FORBIDDEN"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_status='active' AND active_revision_id='a-child'"),quint64(1));
        QCOMPARE(scalar("SELECT COUNT(*) FROM project_alarm_rules"),quint64(21));
    }
    void alarmRuleInsertPermissionRollsBackAllEarlierRows(){
        if(!available)QSKIP("Fixture unavailable");QVERIFY(sql("CREATE USER 'installation_limited'@'127.0.0.1' IDENTIFIED BY ''"));createdLimitedUser=true;
        const auto cleanup=qScopeGuard([&]{if(createdLimitedUser&&sql("DROP USER 'installation_limited'@'127.0.0.1'"))createdLimitedUser=false;});
        QVERIFY(sql("GRANT SELECT,LOCK TABLES,TRIGGER ON "+config.databaseName+".* TO 'installation_limited'@'127.0.0.1'"));
        for(const auto *table:{"projects","project_revisions","project_channels","logical_points","project_equipment_directories","project_screen_scenes","project_engineering_setups","project_forwarding_configs","project_control_targets"})
            QVERIFY(sql("GRANT INSERT ON "+config.databaseName+"."+QString::fromLatin1(table)+" TO 'installation_limited'@'127.0.0.1'"));
        bool earlier=false;progress=[&](const auto &p){earlier|=p.insertedForwarding==2;};
        const auto cleanupProgress=qScopeGuard([&]{progress={};});auto limited=config;limited.username="installation_limited";
        const auto denied=rehearse(plan,limited);QVERIFY(earlier);QVERIFY(!denied);QCOMPARE(denied.error().diagnosticCode,QStringLiteral("RECOVERY_ALARM_WRITE_FAILED"));QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);QVERIFY(emptyBusinessTables());
        QVERIFY(sql("GRANT INSERT ON "+config.databaseName+".project_alarm_rules TO 'installation_limited'@'127.0.0.1'"));
        const auto accepted=rehearse(plan,limited);QVERIFY2(accepted,accepted?"":qPrintable(accepted.error().diagnosticCode));
        QCOMPARE(accepted.value().verifiedRows,quint64(55));QCOMPARE(accepted.value().insertedAlarmRules,quint64(22));QVERIFY(accepted.value().rolledBack);QVERIFY(emptyBusinessTables());
    }
    void alarmRuleUnexpectedTriggerIsRejectedBeforeInsert(){
        if(!available)QSKIP("Fixture unavailable");
        QVERIFY(sql("CREATE TRIGGER installation_corrupt_rule BEFORE INSERT ON project_alarm_rules FOR EACH ROW SET NEW.rule_version='changed-by-trigger'"));
        const auto cleanup=qScopeGuard([&]{progress={};QVERIFY(sql("DROP TRIGGER installation_corrupt_rule"));});
        bool earlier=false;progress=[&](const auto &p){earlier|=p.insertedForwarding==2;};
        const auto result=rehearse(plan,config);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_UNSUPPORTED_TRIGGER"));QVERIFY(!earlier);QVERIFY(emptyBusinessTables());
    }
    void alarmRuleLateFailures_data(){
        QTest::addColumn<int>("boundary");QTest::newRow("first-rule")<<1;QTest::newRow("last-rule")<<22;
    }
    void alarmRuleLateFailures(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,boundary);const auto original=keys.value;
        const auto cleanup=qScopeGuard([&]{progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());});
        for(int mode=0;mode<4;++mode){bool observed=false;PackageCancellationToken token;
            progress=[&](const auto &p){if(!observed&&p.insertedAlarmRules==quint64(boundary)){
                observed=true;QCOMPARE(p.insertedForwarding,quint64(2));QCOMPARE(p.verifiedRows,quint64(31+boundary));
                if(mode==0)keys.value.key=QByteArray(32,'x');if(mode==1){grants.grants[0].enabled=false;QVERIFY(saveGrant());}if(mode==2)token.cancel();if(mode==3)throw std::runtime_error("alarm observer unavailable");
            }};
            const auto result=rehearse(plan,config,&token);progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());
            QVERIFY2(observed,"Actual alarm INSERT/readback boundary must be reached");QVERIFY(!result);QVERIFY(emptyBusinessTables());
        }
    }
    void incompatibleAlarmSources_data(){
        QTest::addColumn<int>("variant");
        const char *names[]={"boolean-double-point","integer-float-input","float-integer-input","node","foreign-point-binding","output-channel","disabled-binding","compound-source-family","disabled-foreign-node"};
        for(int n=0;n<9;++n)QTest::newRow(names[n])<<n;
    }
    void incompatibleAlarmSources(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,variant);QString error,attemptedJob;PackageRecoveryStoredPlan invalid;
        const char *changes[]={
            "UPDATE project_alarm_rules SET point_id='point-1',binding_id='binding-1' WHERE rule_id='alarm-0'",
            "UPDATE project_alarm_rules SET point_id='point-2',binding_id='binding-2' WHERE rule_id='alarm-5'",
            "UPDATE project_alarm_rules SET point_id='point-6',binding_id='binding-6' WHERE rule_id='alarm-2'",
            "UPDATE project_alarm_rules SET node_id='other-node' WHERE rule_id='alarm-0'",
            "UPDATE project_alarm_rules SET binding_id='binding-1' WHERE rule_id='alarm-0'",
            "UPDATE project_alarm_rules SET channel_id='metadata-only' WHERE rule_id='alarm-0'",
            "UPDATE project_alarm_rules SET binding_id='inactive-input' WHERE rule_id='alarm-0'",
            "UPDATE project_alarm_rules SET point_id='point-6',binding_id='binding-6' WHERE rule_id='alarm-8'",
            "UPDATE project_alarm_rules SET node_id='other-node' WHERE rule_id='alarm-10'"};
        const bool sealed=createSealedSource(false,&invalid,&error,[&]{
            if(variant==6){for(const auto &p:sourcePoints)if(p.pointId==u"point-0"){
                auto inputs=p.iec104Inputs;inputs.append({"inactive-input","channel-1",1010,30,false});
                QSqlQuery q(writer);q.prepare("UPDATE logical_points SET iec104_inputs=? WHERE revision_id=? AND point_id=?");q.addBindValue(QString::fromUtf8(encodeIec104InputBindings(inputs)));q.addBindValue(p.revisionId);q.addBindValue(p.pointId);if(!q.exec())return false;
            }}
            return sql(QString::fromLatin1(changes[variant]));
        },&attemptedJob);
        PackageRecoveryStoredPlan disposable=invalid;disposable.plan.jobId=attemptedJob;
        const auto cleanup=qScopeGuard([&]{QVERIFY(discardNegativeSource(disposable));});
        if(variant==3||variant==4||variant==5){
            QVERIFY(!sealed);QCOMPARE(error,QStringLiteral("RECOVERY_BINDING_RELATION_INVALID"));
            QVERIFY(invalid.generationId.isEmpty());QVERIFY(emptyBusinessTables());return;
        }
        QVERIFY2(sealed,qPrintable(error));
        // This source has passed native capture, GCM, typed validation, full
        // reference closure and isolation. Semantic rejection must precede INSERT.
        bool inserted=false;progress=[&](const auto &p){inserted|=p.insertedProjects!=0;};
        const auto cleanupProgress=qScopeGuard([&]{progress={};});
        const auto result=rehearse(invalid,config);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_ALARM_SOURCE_INVALID"));QVERIFY(!inserted);QVERIFY(emptyBusinessTables());
    }
    void alarmRuleCapacityIsCheckedBeforeAnyInsert(){
        if(!available)QSKIP("Fixture unavailable");QString error;
        PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck checked;
        QVERIFY2(reader->checkProjectRecordsBeforeCommit(plan,actor,nullptr,&checked,&records,&error),qPrintable(error));
        const auto original=records.alarmRules[0];records.alarmRules.clear();
        // Component boundary check: these synthetic extras are deliberately
        // NOT an authenticated source. An unopened database proves that quota
        // and decision rejection precede every target SQL operation. The full
        // authenticated source path is exercised with 22 actual source rules.
        QSqlDatabase unopened;PackageRecoveryPlan noDecisions;QSet<QString> newRevisions{"a-child"};
        for(int n=0;n<257;++n){auto next=original;next.value.rule.configRevision="a-child";next.value.rule.ruleId=QStringLiteral("limit-%1").arg(n);records.alarmRules.append(next);
            if(n==255||n==256){package_recovery::ProjectInstallationRehearsal report;
                const auto result=package_recovery::prepareAlarmInstallation(unopened,records,noDecisions,newRevisions,report,[]{});
                QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QString::fromLatin1(n==255?"RECOVERY_ALARM_DECISION_MISMATCH":"RECOVERY_ALARM_COUNT_LIMIT"));
                if(n==256)QCOMPARE(result.error().code,DbErrorCode::CapacityExceeded);
                QCOMPARE(report.insertedAlarmRules,quint64(0));QVERIFY(emptyBusinessTables());
            }
        }
    }
    void controlTargetConflictsAndExistingRevisionAdditionsAreRejected(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan current;
        const auto cleanup=qScopeGuard([&]{removeSourceRows();});QVERIFY2(sourceRows(),qPrintable(fixtureError));
        QVERIFY(sql("UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.targets[0].sourceGeneration','21') WHERE revision_id='a-child'"));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));const auto conflict=rehearse(current,config);
        QVERIFY(!conflict);QCOMPARE(conflict.error().diagnosticCode,QStringLiteral("RECOVERY_CONTROL_CONFLICT"));
        QVERIFY(removeSourceRows());QVERIFY(sourceRows());QVERIFY(sql("DELETE FROM project_control_targets WHERE revision_id='a-child'"));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));const auto missing=rehearse(current,config);
        QVERIFY(!missing);QCOMPARE(missing.error().diagnosticCode,QStringLiteral("RECOVERY_CONTROL_EXISTING_REVISION_WRITE_FORBIDDEN"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_status='active' AND active_revision_id='a-child'"),quint64(1));
        QCOMPARE(scalar("SELECT COUNT(*) FROM project_control_targets"),quint64(1));
    }
    void controlSubjectContentConflictCannotBeRestoredThroughScene(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan current;
        const auto cleanup=qScopeGuard([&]{removeSourceRows();});QVERIFY(sourceRows());
        QVERIFY(sql("UPDATE iam_system_subjects SET display_name='different current subject' WHERE system_id='source-rules'"));
        QVERIFY2(reader->createPlan(plan.plan.jobId,actor,nullptr,&current,&error),qPrintable(error));const auto conflict=rehearse(current,config);
        QVERIFY(!conflict);QCOMPARE(conflict.error().diagnosticCode,QStringLiteral("RECOVERY_CONTROL_TRIGGER_SUBJECT_CONFLICT"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM iam_system_subjects WHERE system_id='source-rules' AND display_name='different current subject'"),quint64(1));
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),quint64(0));
    }
    void controlTargetInsertPermissionRollsBackAllEarlierRows(){
        if(!available)QSKIP("Fixture unavailable");QVERIFY(sql("CREATE USER 'installation_limited'@'127.0.0.1' IDENTIFIED BY ''"));createdLimitedUser=true;
        const auto cleanup=qScopeGuard([&]{progress={};if(createdLimitedUser&&sql("DROP USER 'installation_limited'@'127.0.0.1'"))createdLimitedUser=false;});
        QVERIFY(sql("GRANT SELECT,LOCK TABLES,TRIGGER ON "+config.databaseName+".* TO 'installation_limited'@'127.0.0.1'"));
        for(const auto *table:{"projects","project_revisions","project_channels","logical_points","project_equipment_directories","project_screen_scenes","project_engineering_setups","project_forwarding_configs","project_alarm_rules"})
            QVERIFY(sql("GRANT INSERT ON "+config.databaseName+"."+QString::fromLatin1(table)+" TO 'installation_limited'@'127.0.0.1'"));
        bool earlier=false;progress=[&](const auto &p){earlier|=p.insertedAlarmRules==22;};auto limited=config;limited.username="installation_limited";
        const auto denied=rehearse(plan,limited);QVERIFY(earlier);QVERIFY(!denied);QCOMPARE(denied.error().diagnosticCode,QStringLiteral("RECOVERY_CONTROL_WRITE_FAILED"));QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);QVERIFY(emptyBusinessTables());
        QVERIFY(sql("GRANT INSERT ON "+config.databaseName+".project_control_targets TO 'installation_limited'@'127.0.0.1'"));
        const auto accepted=rehearse(plan,limited);QVERIFY2(accepted,accepted?"":qPrintable(accepted.error().diagnosticCode));
        QCOMPARE(accepted.value().insertedControlTargets,quint64(2));QCOMPARE(accepted.value().verifiedRows,quint64(55));QVERIFY(accepted.value().rolledBack);QVERIFY(emptyBusinessTables());
        QVERIFY(!accepted.value().executionEligible&&!accepted.value().activationEligible&&!accepted.value().pendingRegistrationComplete);
        QVERIFY(accepted.value().blockers.contains("IDENTITY_INDEPENDENT_REVIEW_REQUIRED"));QVERIFY(accepted.value().blockers.contains("IDENTITY_DOMAIN_MAPPING_REQUIRED"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_control_operations"),quint64(0));
    }
    void controlTargetLateFailures_data(){
        QTest::addColumn<int>("boundary");QTest::newRow("first-set")<<1;QTest::newRow("last-set")<<2;
    }
    void controlTargetLateFailures(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,boundary);const auto original=keys.value;
        const auto cleanup=qScopeGuard([&]{progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());});
        for(int mode=0;mode<4;++mode){bool observed=false;PackageCancellationToken token;
            progress=[&](const auto &p){if(!observed&&p.insertedControlTargets==quint64(boundary)){
                observed=true;QCOMPARE(p.insertedAlarmRules,quint64(22));QCOMPARE(p.verifiedRows,quint64(53+boundary));
                if(mode==0)keys.value.key=QByteArray(32,'x');if(mode==1){grants.grants[0].enabled=false;QVERIFY(saveGrant());}if(mode==2)token.cancel();if(mode==3)throw std::runtime_error("control observer unavailable");
            }};
            const auto result=rehearse(plan,config,&token);progress={};keys.value=original;grants.grants[0].enabled=true;QVERIFY(saveGrant());
            QVERIFY2(observed,"Actual control target INSERT/readback boundary must be reached");QVERIFY(!result);QVERIFY(emptyBusinessTables());
            QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_control_operations"),quint64(0));
        }
    }
    void controlPreflightRejectsForgedParentAndMixedChildActionsWithoutSql(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck checked;
        QVERIFY2(reader->checkProjectRecordsBeforeCommit(plan,actor,nullptr,&checked,&records,&error),qPrintable(error));QVERIFY(!records.controlTargets.isEmpty());
        // Component adversarial inputs only. These edits are not authenticated
        // sources/plans and do not bypass the outer full-source plan gate.
        QSqlDatabase unopened;QSet<QString> newRevisions;for(const auto &r:records.revisions)newRevisions.insert(r.value.revisionId);
        auto wrongParent=records;++wrongParent.controlTargets[0].value.revisionRowVersion;package_recovery::ProjectInstallationRehearsal report;
        const auto version=package_recovery::prepareControlInstallation(unopened,wrongParent,plan.plan,newRevisions,report,[]{});
        QVERIFY(!version);QCOMPARE(version.error().diagnosticCode,QStringLiteral("RECOVERY_CONTROL_REVISION_VERSION_MISMATCH"));
        auto mixed=plan.plan;bool changed=false;for(auto &d:mixed.decisions)if(!changed&&d.participantId==u"control.targets"&&d.key.kind==u"control_target"&&d.key.revisionId==records.controlTargets[0].value.revisionId){
            d.classification=PackageRecoveryDecisionClass::IdenticalEntity;d.action=PackageRecoveryDecisionAction::KeepExisting;changed=true;
        }QVERIFY(changed);
        const auto child=package_recovery::prepareControlInstallation(unopened,records,mixed,newRevisions,report,[]{});
        QVERIFY(!child);QCOMPARE(child.error().diagnosticCode,QStringLiteral("RECOVERY_CONTROL_EMBEDDED_ACTION_MISMATCH"));QVERIFY(emptyBusinessTables());
    }
    void incompatibleControlConfiguration_data(){
        QTest::addColumn<int>("variant");QTest::addColumn<QString>("code");
        const char *names[]={"equipment-binding","permissive-type","feedback-type","protocol-address","parameter-source","trigger-type","trigger-alarm","disabled-subject","unreviewed-subject"};
        const char *codes[]={"RECOVERY_CONTROL_EQUIPMENT_POINT_MISMATCH","RECOVERY_CONTROL_PERMISSIVE_TYPE_INVALID","RECOVERY_CONTROL_FEEDBACK_TYPE_INVALID","RECOVERY_CONTROL_PROTOCOL_INVALID","RECOVERY_CONTROL_PARAMETER_SOURCE_INVALID","RECOVERY_CONTROL_TRIGGER_TYPE_INVALID","RECOVERY_CONTROL_TRIGGER_ALARM_INVALID","RECOVERY_CONTROL_TRIGGER_SUBJECT_INVALID","RECOVERY_CONTROL_TRIGGER_SUBJECT_INVALID"};
        for(int n=0;n<9;++n)QTest::newRow(names[n])<<n<<QString::fromLatin1(codes[n]);
    }
    void incompatibleControlConfiguration(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,variant);QFETCH(QString,code);QString error;PackageRecoveryStoredPlan invalid;
        const char *changes[]={
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.targets[0].equipmentId','fire-controller')",
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.targets[0].permissives[0].pointId','point-2','$.targets[0].permissives[0].bindingId','binding-2')",
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.targets[0].feedback.pointId','point-2','$.targets[0].feedback.bindingId','binding-2')",
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.targets[1].protocolControl.commonAddress',43)",
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.targets[2].pointId','point-2','$.targets[2].targetBindingId','binding-2')",
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.scenes[4].trigger.pointId','point-2','$.scenes[4].trigger.bindingId','binding-2')",
            "UPDATE project_control_targets SET targets_json=JSON_SET(CONVERT(targets_json USING utf8mb4),'$.scenes[7].trigger.ruleId','alarm-1')",
            "UPDATE iam_system_subjects SET enabled=0 WHERE system_id='source-rules'",
            "UPDATE iam_system_subjects SET trust_mode='unverified',peer_identity='' WHERE system_id='source-rules'"};
        QVERIFY2(createSealedSource(false,&invalid,&error,[&]{return sql(QString::fromLatin1(changes[variant]));}),qPrintable(error));
        const auto cleanup=qScopeGuard([&]{progress={};QVERIFY(discardNegativeSource(invalid));});bool inserted=false;
        progress=[&](const auto &p){inserted|=p.insertedProjects!=0;};const auto result=rehearse(invalid,config);progress={};
        QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,code);QVERIFY(!inserted);QVERIFY(emptyBusinessTables());
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_control_operations"),quint64(0));
    }
    void cyclicRevisionSourceIsAuthenticatedButCannotBeInstalled(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan cyclic;
        QVERIFY2(createSealedSource(true,&cyclic,&error),qPrintable(error));const auto result=rehearse(cyclic,config);
        QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_REVISION_BASE_ORDER_INVALID"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(0));QCOMPARE(scalar("SELECT COUNT(*) FROM project_revisions"),quint64(0));
    }
    void controlHistoryRoundTripThenRollback(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceHistoryRows();}),qPrintable(error));
        const auto discard=qScopeGuard([&]{progress={};discardNegativeSource(historical);});
        PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck checked;
        QVERIFY2(reader->checkProjectRecordsBeforeCommit(historical,actor,nullptr,&checked,&records,&error),qPrintable(error));
        QCOMPARE(records.controlCommands.size(),10);QCOMPARE(records.controlOperations.size(),2);
        for(const auto &r:records.controlCommands){QVERIFY(r.value.archived);bool found=false;for(auto c:sourceCommands)if(c.commandId==r.value.commandId){c.archived=true;QCOMPARE(control::encodeControlCommand(r.value),control::encodeControlCommand(c));found=true;}QVERIFY(found);}
        for(const auto &r:records.controlOperations){QCOMPARE(r.value.result.rowVersion,quint64(2));QCOMPARE(r.value.result.revisionRowVersion,quint64(1));QCOMPARE(r.value.createdAtUtc.time().msec(),123);}
        bool final=false;progress=[&](const auto &p){if(p.insertedControlCommands==10){final=true;QCOMPARE(p.insertedControlOperations,quint64(2));QCOMPARE(p.verifiedRows,quint64(67));}};
        const auto result=rehearse(historical,config);QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QVERIFY(final);
        QCOMPARE(result.value().insertedControlCommands,quint64(10));QCOMPARE(result.value().insertedControlOperations,quint64(2));
        QVERIFY(result.value().rolledBack&&!result.value().activationEligible&&!result.value().executionEligible&&!result.value().pendingRegistrationComplete);
        QVERIFY(result.value().blockers.contains("SOURCE_ARCHIVE_NAMESPACE_REQUIRED"));QVERIFY(emptyBusinessTables());progress={};
        // Current archive fixtures exercise the normal repository's exclusion
        // paths independently. The recovery owner above has already rolled back.
        const auto cleanup=qScopeGuard([&]{removeSourceRows();});QVERIFY(sourceRows());QVERIFY(sourceHistoryRows(true));
        auto repo=MySqlControlRepository::connect(config,{});QVERIFY(repo);auto pending=repo.value()->pendingFeedback(u"source-p");QVERIFY(pending);QVERIFY(pending.value().isEmpty());
        const auto reconciled=repo.value()->reconcileInterrupted(QDateTime::currentDateTimeUtc());QVERIFY(reconciled);QCOMPARE(reconciled.value(),quint64(0));
        const auto listed=repo.value()->listCommands(u"source-p",50);QVERIFY(listed);QCOMPARE(listed.value().size(),10);for(const auto &c:listed.value())QVERIFY(c.archived);
        QVERIFY2(reader->createPlan(historical.plan.jobId,actor,nullptr,&historical,&error),qPrintable(error));
        const auto kept=rehearse(historical,config);QVERIFY2(kept,kept?"":qPrintable(kept.error().diagnosticCode));
        QCOMPARE(kept.value().keptControlCommands,quint64(10));QCOMPARE(kept.value().keptControlOperations,quint64(2));QCOMPARE(kept.value().verifiedRows,quint64(67));QVERIFY(kept.value().rolledBack);
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands WHERE archived=FALSE"),quint64(0));
    }
    void controlRecoveryArchivesPreserveEvidenceWithoutLiveClaims(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceRecoveryRows();}),qPrintable(error));
        const auto cleanup=qScopeGuard([&]{progress={};removeSourceRows();discardNegativeSource(historical);});
        PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck loaded;
        QVERIFY2(reader->checkProjectRecordsBeforeCommit(historical,actor,nullptr,&loaded,&records,&error),qPrintable(error));
        QCOMPARE(records.controlRecovery.size(),3);QCOMPARE(records.controlCommands.size(),10);
        for(const auto &record:records.controlRecovery){QVERIFY(record.value.archived);QVERIFY(!record.value.occupied);bool found=false;
            for(const auto &source:sourceRecovery)if(source.kind==record.value.kind){QCOMPARE(record.value.payload,source.payload);QCOMPARE(record.value.resourceKey,source.resourceKey);found=true;}QVERIFY(found);}
        bool complete=false;progress=[&](const auto &p){if(p.insertedControlRecovery==3){complete=true;QCOMPARE(p.insertedControlCommands,quint64(10));QCOMPARE(p.verifiedRows,quint64(70));}};
        const auto restored=rehearse(historical,config);QVERIFY2(restored,restored?"":qPrintable(restored.error().diagnosticCode));QVERIFY(complete);
        QCOMPARE(restored.value().insertedControlRecovery,quint64(3));QVERIFY(restored.value().rolledBack&&!restored.value().activationEligible&&!restored.value().executionEligible);
        QVERIFY(emptyBusinessTables());QCOMPARE(scalar("SELECT COUNT(*) FROM control_resource_guards"),quint64(0));progress={};
        QVERIFY(sourceRows());QVERIFY2(sourceRecoveryRows(true),qPrintable(fixtureError));
        QVERIFY2(reader->createPlan(historical.plan.jobId,actor,nullptr,&historical,&error),qPrintable(error));
        const auto kept=rehearse(historical,config);QVERIFY2(kept,kept?"":qPrintable(kept.error().diagnosticCode));
        QCOMPARE(kept.value().keptControlRecovery,quint64(3));QCOMPARE(kept.value().verifiedRows,quint64(70));QVERIFY(kept.value().rolledBack);
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_recovery_records WHERE archived=FALSE OR occupied=TRUE"),quint64(0));
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_resource_guards"),quint64(0));
        auto repository=MySqlControlRepository::connect(config,{});QVERIFY(repository);
        const auto pending=repository.value()->pendingFeedback(u"source-p");QVERIFY(pending);QVERIFY(pending.value().isEmpty());
    }
    void controlRecoveryTamperedSourceRejectsBeforeTargetSql(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceRecoveryRows();}),qPrintable(error));
        const auto cleanup=qScopeGuard([&]{discardNegativeSource(historical);});PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck loaded;
        QVERIFY2(reader->checkProjectRecordsBeforeCommit(historical,actor,nullptr,&loaded,&records,&error),qPrintable(error));
        const QSet<QString> projects{"source-p"};QSqlDatabase unopened;
        for(int mode=0;mode<4;++mode){auto changed=records;auto changedPlan=historical.plan;
            if(mode==0)changed.controlRecovery[0].value.archived=false;
            if(mode==1)changed.controlRecovery[0].value.occupied=true;
            if(mode==2){changed.controlRecovery.append(changed.controlRecovery[0]);QCryptographicHash hash(QCryptographicHash::Sha256);
                for(const auto &r:changed.controlRecovery){hash.addData(r.authenticatedEnvelope);hash.addData(QByteArrayView("\n",1));}
                for(auto &decision:changedPlan.decisions)if(decision.participantId==u"control.recovery")decision.sourceSha256=hash.result().toHex();}
            if(mode==3)changed.controlRecovery[0].authenticatedEnvelope.append(' ');
            package_recovery::ProjectInstallationRehearsal report;
            const auto rejected=package_recovery::prepareControlHistoryInstallation(unopened,changed,changedPlan,projects,report,[]{});QVERIFY(!rejected);
            QCOMPARE(rejected.error().diagnosticCode,QString(mode==2?"RECOVERY_CONTROL_RECOVERY_SOURCE_DUPLICATE":mode==3?"RECOVERY_CONTROL_HISTORY_DECISION_MISMATCH":"RECOVERY_CONTROL_RECOVERY_SOURCE_INVALID"));
        }
    }
    void controlHistoryInsertPermissionsRollBackEarlierParticipants(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceHistoryRows();}),qPrintable(error));
        const auto cleanup=qScopeGuard([&]{progress={};discardNegativeSource(historical);if(createdLimitedUser&&sql("DROP USER 'installation_limited'@'127.0.0.1'"))createdLimitedUser=false;});
        QVERIFY(sql("CREATE USER 'installation_limited'@'127.0.0.1' IDENTIFIED BY ''"));createdLimitedUser=true;
        QVERIFY(sql("GRANT SELECT,LOCK TABLES,TRIGGER ON "+config.databaseName+".* TO 'installation_limited'@'127.0.0.1'"));
        for(const auto *table:{"projects","project_revisions","project_channels","logical_points","project_equipment_directories","project_screen_scenes","project_engineering_setups","project_forwarding_configs","project_alarm_rules","project_control_targets"})
            QVERIFY(sql("GRANT INSERT ON "+config.databaseName+"."+QString::fromLatin1(table)+" TO 'installation_limited'@'127.0.0.1'"));
        auto limited=config;limited.username="installation_limited";
        for(int n=0;n<2;++n){bool earlier=false;progress=[&](const auto &p){earlier|=n==0?p.insertedControlTargets==2:p.insertedControlOperations==2;};
            const auto denied=rehearse(historical,limited);QVERIFY(earlier);QVERIFY(!denied);QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);
            QCOMPARE(denied.error().diagnosticCode,QString(n==0?"RECOVERY_CONTROL_OPERATION_WRITE_FAILED":"RECOVERY_CONTROL_COMMAND_WRITE_FAILED"));QVERIFY(emptyBusinessTables());
            QVERIFY(sql("GRANT INSERT ON "+config.databaseName+"."+QString(n==0?"project_control_operations":"control_commands")+" TO 'installation_limited'@'127.0.0.1'"));
        }
        progress={};const auto accepted=rehearse(historical,limited);QVERIFY2(accepted,accepted?"":qPrintable(accepted.error().diagnosticCode));QCOMPARE(accepted.value().verifiedRows,quint64(67));QVERIFY(emptyBusinessTables());
    }
    void controlHistoryLateFailures_data(){QTest::addColumn<int>("boundary");for(int n=0;n<4;++n)QTest::newRow(QByteArray::number(n).constData())<<n;}
    void controlHistoryLateFailures(){
        if(!available)QSKIP("Fixture unavailable");QFETCH(int,boundary);QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceHistoryRows();}),qPrintable(error));
        const auto oldKey=keys.value;const auto oldGrants=grants;
        const auto cleanup=qScopeGuard([&]{progress={};keys.value=oldKey;grants=oldGrants;saveGrant();discardNegativeSource(historical);});
        for(int mode=0;mode<4;++mode){
            QVERIFY(refreshRuntime(&error));QVERIFY2(reader->createPlan(historical.plan.jobId,actor,nullptr,&historical,&error),qPrintable(error));
            PackageCancellationToken token;bool observed=false;
            progress=[&](const auto &p){const bool at=boundary<2?p.insertedControlOperations==quint64(boundary+1)&&p.insertedControlCommands==0:p.insertedControlCommands==quint64(boundary==2?1:10);
                if(observed||!at)return;observed=true;QCOMPARE(p.insertedControlTargets,quint64(2));
                QCOMPARE(p.verifiedRows,quint64(boundary<2?56+boundary:boundary==2?58:67));
                if(mode==0)token.cancel();else if(mode==1)throw std::runtime_error("fixture");else if(mode==2){grants.grants.clear();QVERIFY(saveGrant());}else keys.value.key=QByteArray(32,'x');};
            const auto failed=rehearse(historical,config,&token);QVERIFY(observed);QVERIFY(!failed);QVERIFY(emptyBusinessTables());
            progress={};keys.value=oldKey;grants=oldGrants;QVERIFY(saveGrant());
        }
    }
private:
    void addControlHistoryConflictRows(int begin,int end){
        QTest::addColumn<int>("variant");QTest::addColumn<QString>("code");
        const char *names[]={"command-content","unarchived-ready","idempotency-collision","primary-key-collision","operation-content","missing-command","missing-operation","deadline-index-mismatch","unarchived-terminal"};
        const char *codes[]={"RECOVERY_CONTROL_COMMAND_CONFLICT","RECOVERY_CONTROL_COMMAND_CONFLICT","RECOVERY_CONTROL_COMMAND_KEY_CONFLICT","RECOVERY_CONTROL_COMMAND_KEY_CONFLICT","RECOVERY_CONTROL_OPERATION_CONFLICT","RECOVERY_CONTROL_HISTORY_EXISTING_PROJECT_WRITE_FORBIDDEN","RECOVERY_CONTROL_HISTORY_EXISTING_PROJECT_WRITE_FORBIDDEN","RECOVERY_CONTROL_COMMAND_ROW_INVALID","RECOVERY_CONTROL_COMMAND_CONFLICT"};
        for(int n=begin;n<end;++n)QTest::newRow(names[n])<<n<<QString::fromLatin1(codes[n]);
    }
private slots:
    void controlHistoryIdentityConflicts_data(){addControlHistoryConflictRows(0,5);}
    void controlHistoryIdentityConflicts(){QFETCH(int,variant);QFETCH(QString,code);checkControlHistoryConflict(variant,code);}
    void controlHistoryExistingProjectConflicts_data(){addControlHistoryConflictRows(5,9);}
    void controlHistoryExistingProjectConflicts(){QFETCH(int,variant);QFETCH(QString,code);checkControlHistoryConflict(variant,code);}
private:
    void checkControlHistoryConflict(int variant,const QString &code){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceHistoryRows();}),qPrintable(error));
        const auto cleanup=qScopeGuard([&]{progress={};removeSourceRows();discardNegativeSource(historical);});QVERIFY(sourceRows());QVERIFY(sourceHistoryRows(true));
        if(variant==0)QVERIFY(sql("UPDATE control_commands SET command_json=JSON_SET(CONVERT(command_json USING utf8mb4),'$.reasonCode','CHANGED_EVIDENCE') WHERE command_id='command-0'"));
        if(variant==1||variant==8)QVERIFY(sql("UPDATE control_commands SET archived=FALSE,command_json=JSON_SET(CONVERT(command_json USING utf8mb4),'$.archived',CAST('false' AS JSON)) WHERE command_id='command-"+QString(variant==1?"1":"9")+"'"));
        if(variant==2||variant==3){auto c=sourceCommands[0];if(variant==2)c.commandId="collision";else c.idempotencyKey="collision";c.requestSha256=control::controlCommandDigest(c);
            QSqlQuery q(writer);q.prepare("UPDATE control_commands SET command_id=?,idempotency_key=?,request_sha256=?,command_json=? WHERE command_id='command-0'");
            for(const auto &v:QVariantList{c.commandId,c.idempotencyKey,c.requestSha256,QString::fromUtf8(control::encodeControlCommand(c))})q.addBindValue(v);QVERIFY(q.exec());}
        if(variant==4)QVERIFY(sql("UPDATE project_control_operations SET request_sha256=REPEAT('b',64) WHERE operation_id='operation-z-base'"));
        if(variant==5)QVERIFY(sql("DELETE FROM control_commands WHERE command_id='command-0'"));
        if(variant==6)QVERIFY(sql("DELETE FROM project_control_operations WHERE operation_id='operation-z-base'"));
        if(variant==7)QVERIFY(sql("UPDATE control_commands SET deadline_at=deadline_at+INTERVAL 1 SECOND WHERE command_id='command-0'"));
        QVERIFY2(reader->createPlan(historical.plan.jobId,actor,nullptr,&historical,&error),qPrintable(error));bool inserted=false;progress=[&](const auto &){inserted=true;};
        const auto rejected=rehearse(historical,config);QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,code);QVERIFY(!inserted);
        QCOMPARE(scalar("SELECT COUNT(*) FROM projects WHERE project_status='active' AND active_revision_id='a-child'"),quint64(1));
        QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),quint64(variant==5?9:10));
    }
private slots:
    void controlHistoryRejectsDuplicateSourceKeysAndChangedDatasetBeforeSql(){
        if(!available)QSKIP("Fixture unavailable");QString error;PackageRecoveryStoredPlan historical;
        QVERIFY2(createSealedSource(false,&historical,&error,[&]{return sourceHistoryRows();}),qPrintable(error));const auto cleanup=qScopeGuard([&]{discardNegativeSource(historical);});
        PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck checked;
        QVERIFY(reader->checkProjectRecordsBeforeCommit(historical,actor,nullptr,&checked,&records,&error));
        QSqlDatabase unopened;QSet<QString> newProjects{"source-p"};
        // Component-only hostile values. They never pass the authenticated outer gate.
        for(int n=0;n<7;++n){auto changed=records;auto changedPlan=historical.plan;const QString participant=n==2?"control.targetOperations":"control.commands";
            if(n==0||n==1){auto duplicate=changed.controlCommands[0];if(n==1){duplicate.value.commandId="different-id";duplicate.value.requestSha256=control::controlCommandDigest(duplicate.value);duplicate.authenticatedEnvelope=ControlCommandPackageCodec::encode(duplicate.value);}changed.controlCommands.append(duplicate);}
            if(n==2)changed.controlOperations.append(changed.controlOperations[0]);
            if(n==3)changed.controlCommands[0].value.archived=false;
            if(n<3){QCryptographicHash hash(QCryptographicHash::Sha256);if(n==2)for(const auto &r:changed.controlOperations){hash.addData(r.authenticatedEnvelope);hash.addData(QByteArrayView("\n",1));}
                else for(const auto &r:changed.controlCommands){hash.addData(r.authenticatedEnvelope);hash.addData(QByteArrayView("\n",1));}
                for(auto &d:changedPlan.decisions)if(d.participantId==participant)d.sourceSha256=hash.result().toHex();}
            if(n==4)for(auto &d:changedPlan.decisions)if(d.participantId==participant)d.action=PackageRecoveryDecisionAction::KeepExisting;
            if(n==5)changed.controlCommands.clear();
            if(n==6)changed.controlCommands[0].authenticatedEnvelope.append(' ');
            package_recovery::ProjectInstallationRehearsal report;const auto rejected=package_recovery::prepareControlHistoryInstallation(unopened,changed,changedPlan,newProjects,report,[]{});
            QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QString(n<2?"RECOVERY_CONTROL_COMMAND_SOURCE_DUPLICATE":n==2?"RECOVERY_CONTROL_OPERATION_SOURCE_DUPLICATE":n==3?"RECOVERY_CONTROL_COMMAND_SOURCE_INVALID":"RECOVERY_CONTROL_HISTORY_DECISION_MISMATCH"));
        }
    }
    void cleanupTestCase(){
        progress={};keys.onRead={};runtime.reset();owner.reset();reader.reset();isolation.reset();planning.reset();preparation.reset();repository.reset();target.reset();jobs.reset();staging.reset();authorization.reset();provider.reset();sessions.reset();identities.reset();
        if(writer.isValid()){writer.close();writer={};QSqlDatabase::removeDatabase("installation-writer");}
        if(admin.isOpen()){QSqlQuery q(admin);if(createdLimitedUser)q.exec("DROP USER 'installation_limited'@'127.0.0.1'");if(createdDatabase)q.exec("DROP DATABASE "+config.databaseName);}
        admin.close();admin={};QSqlDatabase::removeDatabase("installation-admin");qunsetenv("POWERCOMMSCADA_PROJECT_INSTALL_TEST_PEPPER");
    }
};
QTEST_GUILESS_MAIN(InstallationTest)
#include "test_mysql_package_recovery_installation.moc"
