#include "PackageRecoveryProjectInstallationPrivate.h"
#include "PackageRecoveryConfigurationInstallationPrivate.h"
#include "PackageRecoveryAlarmInstallationPrivate.h"
#include "PackageRecoveryControlInstallationPrivate.h"
#include "PackageRecoveryControlHistoryInstallationPrivate.h"
#include "PackageIsolationPersistencePrivate.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/PackageJobPackageCodec.h"
#include "../../../../../project/src/package/PackageSensitiveKeyPrivate.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <openssl/crypto.h>
#include <set>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
using namespace project;
struct Failure{DbError error;};
void need(bool ok,const char *code,DbErrorCode kind=DbErrorCode::InvalidData){
    if(!ok)throw Failure{{kind,QStringLiteral("恢复工程类型化写入验证未完成"),QString::fromLatin1(code),false}};
}
QSqlQuery query(QSqlDatabase &db,const QString &sql,const QVariantList &args,const char *code){
    QSqlQuery q(db);bool ok=q.prepare(sql);for(const auto &arg:args)q.addBindValue(arg);
    if(ok&&q.exec())return q;
    const auto n=q.lastError().nativeErrorCode();
    auto kind=n==u"1062"?DbErrorCode::Conflict:n==u"1142"||n==u"1143"||n==u"1044"?DbErrorCode::PermissionDenied:
        n==u"1205"||n==u"1213"?DbErrorCode::Timeout:DbErrorCode::Unavailable;
    need(false,code,kind);return q;
}
QDateTime utc(QVariant value){auto t=value.toDateTime();t.setTimeZone(QTimeZone::UTC);return t;}
Project readProject(QSqlDatabase &db,const QString &id){
    auto q=query(db,QStringLiteral("SELECT project_id,name,project_status,active_revision_id,row_version,created_at,updated_at FROM projects WHERE project_id=?"),{id},"RECOVERY_PROJECT_READ_FAILED");
    need(q.next(),"RECOVERY_PROJECT_TARGET_CHANGED",DbErrorCode::Conflict);Project p;
    p.projectId=q.value(0).toString();p.name=q.value(1).toString();need(parseProjectStatus(q.value(2).toString(),&p.status),"RECOVERY_PROJECT_ROW_INVALID");
    p.activeRevisionId=q.value(3).toString();p.rowVersion=q.value(4).toULongLong();p.createdAtUtc=utc(q.value(5));p.updatedAtUtc=utc(q.value(6));
    need(validateProject(p)&&!q.next(),"RECOVERY_PROJECT_ROW_INVALID");return p;
}
ProjectRevision readRevision(QSqlDatabase &db,const QString &id){
    auto q=query(db,QStringLiteral("SELECT revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at,forward_runtime_model,forward_runtime_sha256,forward_runtime_source_row_version FROM project_revisions WHERE revision_id=?"),{id},"RECOVERY_REVISION_READ_FAILED");
    need(q.next(),"RECOVERY_REVISION_TARGET_CHANGED",DbErrorCode::Conflict);ProjectRevision r;
    r.revisionId=q.value(0).toString();r.projectId=q.value(1).toString();r.basedOnRevisionId=q.value(2).toString();r.revisionNumber=q.value(3).toULongLong();
    need(parseProjectRevisionStatus(q.value(4).toString(),&r.status),"RECOVERY_REVISION_ROW_INVALID");
    r.changeNote=q.value(5).toString();r.rowVersion=q.value(6).toULongLong();r.createdAtUtc=utc(q.value(7));r.updatedAtUtc=utc(q.value(8));
    r.forwardRuntimeModelJson=q.value(9).toByteArray();r.forwardRuntimeModelSha256=q.value(10).toByteArray();r.forwardRuntimeSourceRowVersion=q.value(11).toULongLong();
    need(validateProjectRevision(r)&&!q.next(),"RECOVERY_REVISION_ROW_INVALID");return r;
}
// The parent revision has already been authenticated and checked against SQL.
Channel readChannel(QSqlDatabase &db,const Channel &source){
    auto q=query(db,"SELECT channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config FROM project_channels WHERE revision_id=? AND channel_id=?",
        {source.revisionId,source.channelId},"RECOVERY_CHANNEL_READ_FAILED");
    need(q.next(),"RECOVERY_CHANNEL_TARGET_CHANGED",DbErrorCode::Conflict);Channel v;
    v.projectId=source.projectId;v.revisionId=source.revisionId;v.channelId=q.value(0).toString();v.nodeId=q.value(1).toString();
    need(parseChannelRole(q.value(2).toString(),&v.role),"RECOVERY_CHANNEL_ROW_INVALID");v.protocolId=q.value(3).toString();
    need(q.value(4).toInt()==0||q.value(4).toInt()==1,"RECOVERY_CHANNEL_ROW_INVALID");v.enabled=q.value(4).toInt()==1;
    v.rowVersion=q.value(5).toULongLong();v.createdAtUtc=utc(q.value(6));v.updatedAtUtc=utc(q.value(7));
    if(!q.value(8).isNull()){Iec104ClientSettings settings;need(decodeIec104ClientSettings(q.value(8).toByteArray(),&settings),"RECOVERY_CHANNEL_ROW_INVALID");v.iec104Client=std::move(settings);}
    need(validateChannel(v)&&!q.next(),"RECOVERY_CHANNEL_ROW_INVALID");return v;
}
LogicalPoint readPoint(QSqlDatabase &db,const LogicalPoint &source){
    auto q=query(db,"SELECT point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END,OCTET_LENGTH(state_semantics) FROM logical_points WHERE revision_id=? AND point_id=?",
        {source.revisionId,source.pointId},"RECOVERY_POINT_READ_FAILED");
    need(q.next(),"RECOVERY_POINT_TARGET_CHANGED",DbErrorCode::Conflict);LogicalPoint v;
    v.projectId=source.projectId;v.revisionId=source.revisionId;v.pointId=q.value(0).toString();
    need(parseLogicalPointType(q.value(1).toString(),&v.type),"RECOVERY_POINT_ROW_INVALID");v.name=q.value(2).toString();v.unit=q.value(3).toString();
    v.rowVersion=q.value(4).toULongLong();v.createdAtUtc=utc(q.value(5));v.updatedAtUtc=utc(q.value(6));
    if(!q.value(7).isNull())need(decodeIec104InputBindings(q.value(7).toByteArray(),&v.iec104Inputs),"RECOVERY_POINT_ROW_INVALID");
    if(!q.value(8).isNull()){history::HistoryRecordPolicy policy;need(decodeHistoryRecordPolicy(q.value(8).toByteArray(),&policy),"RECOVERY_POINT_ROW_INVALID");v.historyPolicy=policy;}
    need(q.value(10).isNull()||q.value(10).toULongLong()<=1024,"RECOVERY_POINT_ROW_INVALID");
    if(!q.value(9).isNull()){SinglePointStateSemantics mapping;need(decodeSinglePointStateSemantics(q.value(9).toByteArray(),&mapping),"RECOVERY_POINT_ROW_INVALID");v.stateSemantics=mapping;}
    need(validateLogicalPoint(v)&&!q.next(),"RECOVERY_POINT_ROW_INVALID");return v;
}
PackageRecoveryEntityKey acquisitionKey(QString kind,const QString &project,const QString &revision,const QString &id){
    return {std::move(kind),project,revision,id,{}};
}
quint64 count(QSqlDatabase &db,const QString &sql,const QVariantList &args){auto q=query(db,sql,args,"RECOVERY_PROJECT_COUNT_FAILED");need(q.next(),"RECOVERY_PROJECT_COUNT_FAILED");return q.value(0).toULongLong();}
QByteArray sha(QStringView kind,const QByteArray &v){return packageRecoveryEntityContentSha256(kind,QJsonDocument::fromJson(v).object());}
bool sameBinding(const PackageRecoveryTargetBinding&a,const PackageRecoveryTargetBinding&b){return a.instanceId==b.instanceId&&a.deploymentId==b.deploymentId&&a.identityDomainId==b.identityDomainId;}
struct Wipe {QByteArray &bytes;~Wipe(){if(!bytes.isEmpty())OPENSSL_cleanse(bytes.data(),bytes.size());}};
}
DbResult<ProjectInstallationRehearsal> rehearseProjectInstallation(
    const MySqlProbeConfig &config,QStringView password,std::shared_ptr<const IPackageRecoveryRuntimeGuard> runtime,
    const PackageRecoveryTargetBinding &binding,const PackageOperationAuthorizationRequest &request,
    DeploymentInstanceGrantProvider::ProtectedConfigurationReader configuration,QString grant,
    const PackageRecoveryStoredPlan &stored,IPackageRecoveryDependencyProvider &dependencies,
    IPackageRecoveryIsolationKeyProvider &keys,const PackageCaptureControl &control,
    const PackageCancellationToken *token,const PackageRecoveryCatalogLimits &limits,std::function<QDateTime()> clock,
    std::function<void(const ProjectInstallationProgress &)> progress){
    using R=DbResult<ProjectInstallationRehearsal>;std::unique_ptr<ExclusiveTransaction> transaction;
    try{
        if(!clock)clock=[]{return QDateTime::currentDateTimeUtc();};
        auto bounded=control;bounded.isCancelled=[&]{return (token&&token->cancelled())||(control.isCancelled&&control.isCancelled());};
        auto acquired=acquireMaintenanceTransaction(config,password,std::move(runtime),bounded,recoverySqlAuthorization(request,configuration,grant,clock));
        if(!acquired)return R::failure(acquired.error());
        transaction=acquired.takeValue();
        {auto settings=query(transaction->database(),"SELECT @@SESSION.foreign_key_checks,@@SESSION.unique_checks,@@SESSION.sql_mode",{},"RECOVERY_PROJECT_SQL_MODE_READ_FAILED");
            need(settings.next(),"RECOVERY_PROJECT_SQL_MODE_READ_FAILED");const auto modes=settings.value(2).toString().split(u',');
            need(settings.value(0).toInt()==1&&settings.value(1).toInt()==1
                &&(modes.contains(QStringLiteral("STRICT_TRANS_TABLES"))||modes.contains(QStringLiteral("STRICT_ALL_TABLES"))),"RECOVERY_PROJECT_SQL_CONSTRAINT_MODE_REQUIRED");}
        const auto before=package_isolation::readByJobWithinTransaction(transaction->database(),stored.plan.jobId,request.actor.subjectId);
        if(!before)throw Failure{before.error()};need(before.value().has_value(),"RECOVERY_PROJECT_SOURCE_MISSING");
        const auto generation=before.value()->generation;
        auto initial=keys.readCurrent(binding);if(!initial)throw Failure{initial.error()};auto initialKey=initial.takeValue();Wipe wipe{initialKey.key};
        FrozenPackageKey frozen(initialKey.key);
        need(frozen.valid()&&sameBinding(initialKey.target,binding)&&initialKey.reference==generation.targetKeyReference&&initialKey.versionId==generation.targetKeyVersion,"RECOVERY_PROJECT_KEY_MISMATCH");
        const auto gate=[&]{
            const auto held=transaction->checkBoundAuthorization(bounded);if(!held)throw Failure{held.error()};
            const auto now=clock();need(now.isValid()&&now>=stored.plan.createdAtUtc&&now<stored.plan.expiresAtUtc,"RECOVERY_PLAN_EXPIRED");
            auto current=keys.readCurrent(binding);if(!current)throw Failure{current.error()};auto key=current.takeValue();Wipe w{key.key};
            need(key.key.size()==32&&sameBinding(key.target,binding)&&key.reference==generation.targetKeyReference&&key.versionId==generation.targetKeyVersion
                &&CRYPTO_memcmp(key.key.constData(),frozen.view().data(),32)==0,"RECOVERY_PROJECT_KEY_CHANGED");
            const auto after=transaction->checkBoundAuthorization(bounded);if(!after)throw Failure{after.error()};
            const auto checkedAt=clock();need(checkedAt.isValid()&&checkedAt>=stored.plan.createdAtUtc&&checkedAt<stored.plan.expiresAtUtc,"RECOVERY_PLAN_EXPIRED");
        };
        gate();PackageRecoveryProjectRecords records;
        const auto checked=checkLockedStoredPlan(*transaction,binding,request,configuration,grant,stored,dependencies,keys,bounded,token,limits,clock,&records);
        if(!checked)throw Failure{checked.error()};gate();
        ProjectInstallationRehearsal report;report.planId=stored.plan.planId;report.generationId=stored.generationId;report.blockers=checked.value().blockers;
        QMap<QString,const PackageRecoveryDecision*> decisions;
        for(const auto &d:stored.plan.decisions)decisions.insert(packageRecoveryEntityKeyString(d.key),&d);
        const auto decision=[&](const PackageRecoveryEntityKey &key,QStringView participant,const QByteArray &digest)->const PackageRecoveryDecision&{
            const auto d=decisions.value(packageRecoveryEntityKeyString(key),nullptr);
            need(d&&d->participantId==participant&&d->sourceSha256==digest,"RECOVERY_PROJECT_DECISION_MISMATCH");
            need((d->classification==PackageRecoveryDecisionClass::NewEntity&&d->action==PackageRecoveryDecisionAction::StagePendingActivation)
                ||(d->classification==PackageRecoveryDecisionClass::IdenticalEntity&&d->action==PackageRecoveryDecisionAction::KeepExisting),"RECOVERY_PROJECT_CONFLICT",DbErrorCode::Conflict);
            return *d;
        };
        QMap<QString,const PackageRecoveryProjectRecord*> projects;QMap<QString,const PackageRecoveryRevisionRecord*> revisions;
        QSet<QString> newProjects,newRevisions;
        for(const auto &p:records.projects){
            gate();const auto &v=p.value;need(!projects.contains(v.projectId),"RECOVERY_PROJECT_DUPLICATE");projects.insert(v.projectId,&p);
            const auto &d=decision({"project",{},{},v.projectId,{}},u"project.metadata",p.sourceSha256);
            if(d.action==PackageRecoveryDecisionAction::KeepExisting){const auto actual=readProject(transaction->database(),v.projectId);
                need(d.hasTargetRowVersion&&actual.rowVersion==d.targetRowVersion&&sha(u"project",ProjectPackageCodec::encode(actual))==p.sourceSha256,"RECOVERY_PROJECT_TARGET_CHANGED",DbErrorCode::Conflict);++report.keptProjects;++report.verifiedRows;
            }else{need(count(transaction->database(),"SELECT COUNT(*) FROM projects WHERE project_id=?",{v.projectId})==0,"RECOVERY_PROJECT_TARGET_CHANGED",DbErrorCode::Conflict);newProjects.insert(v.projectId);}
        }
        for(const auto &r:records.revisions){
            gate();const auto &v=r.value;need(!revisions.contains(v.revisionId),"RECOVERY_REVISION_GLOBAL_ID_DUPLICATE",DbErrorCode::Conflict);revisions.insert(v.revisionId,&r);
            need(projects.contains(v.projectId),"RECOVERY_REVISION_PROJECT_MISSING");
            const auto &d=decision({"revision",v.projectId,{},v.revisionId,{}},u"project.revisions",r.sourceSha256);
            const auto &n=decision({"revision_number",v.projectId,{},QString::number(v.revisionNumber),{}},u"project.revisions",r.numberSourceSha256);
            need(d.action==n.action,"RECOVERY_REVISION_NUMBER_CONFLICT",DbErrorCode::Conflict);
            if(d.action==PackageRecoveryDecisionAction::KeepExisting){const auto actual=readRevision(transaction->database(),v.revisionId);
                need(d.hasTargetRowVersion&&n.hasTargetRowVersion&&actual.rowVersion==d.targetRowVersion&&actual.rowVersion==n.targetRowVersion
                    &&sha(u"revision",ProjectRevisionPackageCodec::encode(actual))==r.sourceSha256,"RECOVERY_REVISION_TARGET_CHANGED",DbErrorCode::Conflict);++report.keptRevisions;++report.verifiedRows;
            }else{
                need(newProjects.contains(v.projectId),"RECOVERY_REVISION_EXISTING_PROJECT_WRITE_FORBIDDEN",DbErrorCode::Conflict);
                need(count(transaction->database(),"SELECT COUNT(*) FROM project_revisions WHERE revision_id=? OR (project_id=? AND revision_number=?)",{v.revisionId,v.projectId,QVariant::fromValue(v.revisionNumber)})==0,"RECOVERY_REVISION_TARGET_CHANGED",DbErrorCode::Conflict);
                newRevisions.insert(v.revisionId);
            }
        }
        QMap<QString,int> degree;QMap<QString,QStringList> children;std::set<QString> ready;QStringList order;
        for(const auto &[id,record]:revisions.asKeyValueRange()){
            gate();const auto &v=record->value;
            if(!v.basedOnRevisionId.isEmpty()){
                const auto base=revisions.value(v.basedOnRevisionId,nullptr);
                need(base&&base->value.projectId==v.projectId,"RECOVERY_REVISION_BASE_MISSING");
                need(base->value.revisionNumber<v.revisionNumber,"RECOVERY_REVISION_BASE_ORDER_INVALID");
            }
            if(!newRevisions.contains(id))continue;
            degree[id]=!v.basedOnRevisionId.isEmpty()&&newRevisions.contains(v.basedOnRevisionId)?1:0;
            if(degree[id])children[v.basedOnRevisionId].append(id);else ready.insert(id);
        }
        while(!ready.empty()){const auto id=*ready.begin();ready.erase(ready.begin());order.append(id);for(const auto &child:children.value(id))if(--degree[child]==0)ready.insert(child);}
        need(order.size()==newRevisions.size(),"RECOVERY_REVISION_BASE_CYCLE");
        QMap<QString,const PackageRecoveryChannelRecord*> channels;
        QSet<QString> newChannels,newPoints,seenPoints;
        const auto parent=[&](const auto &v){
            const auto r=revisions.value(v.revisionId,nullptr);
            need(r&&r->value.projectId==v.projectId,"RECOVERY_ACQUISITION_REVISION_MISSING");
        };
        for(const auto &record:records.channels){
            gate();const auto &v=record.value;parent(v);
            const auto key=acquisitionKey("channel",v.projectId,v.revisionId,v.channelId);
            const auto id=packageRecoveryEntityKeyString(key);
            need(!channels.contains(id),"RECOVERY_CHANNEL_DUPLICATE");channels.insert(id,&record);
            const auto &d=decision(key,u"project.channels",record.sourceSha256);
            if(d.action==PackageRecoveryDecisionAction::KeepExisting){
                const auto actual=readChannel(transaction->database(),v);
                need(d.hasTargetRowVersion&&actual.rowVersion==d.targetRowVersion
                    &&sha(u"channel",ChannelPackageCodec::encode(actual,PackageCoverage::FullBackup))==record.sourceSha256,"RECOVERY_CHANNEL_TARGET_CHANGED",DbErrorCode::Conflict);
                ++report.keptChannels;++report.verifiedRows;
            }else{
                need(newRevisions.contains(v.revisionId),"RECOVERY_CHANNEL_EXISTING_REVISION_WRITE_FORBIDDEN",DbErrorCode::Conflict);
                need(count(transaction->database(),"SELECT COUNT(*) FROM project_channels WHERE revision_id=? AND channel_id=?",{v.revisionId,v.channelId})==0,"RECOVERY_CHANNEL_TARGET_CHANGED",DbErrorCode::Conflict);
                newChannels.insert(id);
            }
        }
        for(const auto &record:records.points){
            gate();const auto &v=record.value;parent(v);
            const auto key=acquisitionKey("logical_point",v.projectId,v.revisionId,v.pointId);
            const auto id=packageRecoveryEntityKeyString(key);need(!seenPoints.contains(id),"RECOVERY_POINT_DUPLICATE");seenPoints.insert(id);
            const auto &d=decision(key,u"project.logicalPoints",record.sourceSha256);
            need(record.bindingSourceSha256.size()==v.iec104Inputs.size(),"RECOVERY_POINT_BINDING_PROJECTION_INVALID");
            for(qsizetype i=0;i<v.iec104Inputs.size();++i){
                const auto &input=v.iec104Inputs[i];
                const auto &b=decision({"source_binding",v.projectId,v.revisionId,input.bindingId,v.pointId},u"project.logicalPoints",record.bindingSourceSha256[i]);
                need(b.action==d.action,"RECOVERY_POINT_BINDING_ACTION_MISMATCH",DbErrorCode::Conflict);
                if(input.enabled){
                    const auto channel=channels.value(packageRecoveryEntityKeyString(acquisitionKey("channel",v.projectId,v.revisionId,input.channelId)),nullptr);
                    need(channel&&channel->value.enabled&&channel->value.protocolId==u"iec104"
                        &&(channel->value.role==ChannelRole::Acquisition||channel->value.role==ChannelRole::Bidirectional),"RECOVERY_POINT_INPUT_CHANNEL_INVALID");
                }
            }
            if(d.action==PackageRecoveryDecisionAction::KeepExisting){
                const auto actual=readPoint(transaction->database(),v);
                need(d.hasTargetRowVersion&&actual.rowVersion==d.targetRowVersion
                    &&sha(u"logical_point",LogicalPointPackageCodec::encode(actual,PackageCoverage::FullBackup))==record.sourceSha256,"RECOVERY_POINT_TARGET_CHANGED",DbErrorCode::Conflict);
                ++report.keptPoints;++report.verifiedRows;
            }else{
                need(newRevisions.contains(v.revisionId),"RECOVERY_POINT_EXISTING_REVISION_WRITE_FORBIDDEN",DbErrorCode::Conflict);
                need(count(transaction->database(),"SELECT COUNT(*) FROM logical_points WHERE revision_id=? AND point_id=?",{v.revisionId,v.pointId})==0,"RECOVERY_POINT_TARGET_CHANGED",DbErrorCode::Conflict);
                newPoints.insert(id);
            }
        }
        auto configuration=prepareConfigurationInstallation(transaction->database(),records,stored.plan,newRevisions,report,gate);
        if(!configuration)throw Failure{configuration.error()};
        auto alarms=prepareAlarmInstallation(transaction->database(),records,stored.plan,newRevisions,report,gate);
        if(!alarms)throw Failure{alarms.error()};
        auto controls=prepareControlInstallation(transaction->database(),records,stored.plan,newRevisions,report,gate);
        if(!controls)throw Failure{controls.error()};
        auto controlHistory=prepareControlHistoryInstallation(transaction->database(),records,stored.plan,newProjects,report,gate);
        if(!controlHistory)throw Failure{controlHistory.error()};
        const auto notifyProgress=[&]{
            if(progress)progress({report.insertedProjects,report.insertedRevisions,report.verifiedRows,report.insertedChannels,report.insertedPoints,
                report.insertedEquipment,report.insertedScreens,report.insertedEngineering,report.insertedForwarding,report.insertedAlarmRules,report.insertedControlTargets,report.insertedControlCommands,report.insertedControlOperations,report.insertedControlRecovery});
            gate();
        };
        for(const auto &id:newProjects){
            gate();auto v=projects[id]->value;v.status=ProjectStatus::PendingActivation;v.activeRevisionId.clear();
            auto q=query(transaction->database(),"INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) VALUES(?,?,'pending_activation',NULL,?,?,?)",
                {v.projectId,v.name,QVariant::fromValue(v.rowVersion),v.createdAtUtc,v.updatedAtUtc},"RECOVERY_PROJECT_WRITE_FAILED");need(q.numRowsAffected()==1,"RECOVERY_PROJECT_WRITE_COUNT");q.finish();
            gate();need(readProject(transaction->database(),id)==v,"RECOVERY_PROJECT_READBACK_MISMATCH");++report.insertedProjects;++report.verifiedRows;
            notifyProgress();
        }
        for(const auto &id:order){
            gate();const auto &r=*revisions[id];const auto &v=r.value;
            auto q=query(transaction->database(),"INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at,forward_runtime_model,forward_runtime_sha256,forward_runtime_source_row_version) VALUES(?,?,?,?,?,?,?,?,?,NULL,NULL,NULL)",
                {v.revisionId,v.projectId,v.basedOnRevisionId.isEmpty()?QVariant{}:QVariant(v.basedOnRevisionId),QVariant::fromValue(v.revisionNumber),projectRevisionStatusName(v.status),v.changeNote,QVariant::fromValue(v.rowVersion),v.createdAtUtc,v.updatedAtUtc},"RECOVERY_REVISION_WRITE_FAILED");need(q.numRowsAffected()==1,"RECOVERY_REVISION_WRITE_COUNT");q.finish();
            gate();need(readRevision(transaction->database(),id)==v,"RECOVERY_REVISION_READBACK_MISMATCH");++report.insertedRevisions;++report.verifiedRows;if(r.runtimeArtifactRemoved)++report.runtimeArtifactsOmitted;
            notifyProgress();
        }
        for(const auto &id:newChannels){
            gate();const auto &v=channels[id]->value;
            auto q=query(transaction->database(),"INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,?,?,?,?,?,?,?)",
                {v.revisionId,v.channelId,v.nodeId,channelRoleName(v.role),v.protocolId,v.enabled?1:0,QVariant::fromValue(v.rowVersion),v.createdAtUtc,v.updatedAtUtc,
                    v.iec104Client?QVariant(QString::fromUtf8(encodeIec104ClientSettings(*v.iec104Client))):QVariant{}},"RECOVERY_CHANNEL_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_CHANNEL_WRITE_COUNT");q.finish();gate();
            need(readChannel(transaction->database(),v)==v,"RECOVERY_CHANNEL_READBACK_MISMATCH");++report.insertedChannels;++report.verifiedRows;notifyProgress();
        }
        for(const auto &record:records.points){
            const auto &v=record.value;
            if(!newPoints.contains(packageRecoveryEntityKeyString(acquisitionKey("logical_point",v.projectId,v.revisionId,v.pointId))))continue;
            gate();auto q=query(transaction->database(),"INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy,state_semantics) VALUES(?,?,?,?,?,?,?,?,?,?,?)",
                {v.revisionId,v.pointId,logicalPointTypeName(v.type),v.name,v.unit,QVariant::fromValue(v.rowVersion),v.createdAtUtc,v.updatedAtUtc,
                    QString::fromUtf8(encodeIec104InputBindings(v.iec104Inputs)),v.historyPolicy?QVariant(QString::fromUtf8(encodeHistoryRecordPolicy(*v.historyPolicy))):QVariant{},v.stateSemantics?QVariant(QString::fromUtf8(encodeSinglePointStateSemantics(*v.stateSemantics))):QVariant{}},"RECOVERY_POINT_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_POINT_WRITE_COUNT");q.finish();gate();
            need(readPoint(transaction->database(),v)==v,"RECOVERY_POINT_READBACK_MISMATCH");++report.insertedPoints;++report.verifiedRows;notifyProgress();
        }
        const auto configured=writeConfigurationInstallation(transaction->database(),configuration.value(),report,gate,notifyProgress);
        if(!configured)throw Failure{configured.error()};
        const auto alarmWritten=writeAlarmInstallation(transaction->database(),alarms.value(),report,gate,notifyProgress);
        if(!alarmWritten)throw Failure{alarmWritten.error()};
        const auto controlWritten=writeControlInstallation(transaction->database(),controls.value(),report,gate,notifyProgress);
        if(!controlWritten)throw Failure{controlWritten.error()};
        const auto historyWritten=writeControlHistoryInstallation(transaction->database(),controlHistory.value(),report,gate,notifyProgress);
        if(!historyWritten)throw Failure{historyWritten.error()};
        gate();const auto latest=package_isolation::readByJobWithinTransaction(transaction->database(),stored.plan.jobId,request.actor.subjectId);
        if(!latest)throw Failure{latest.error()};need(latest.value().has_value()
            &&PackageRecoveryGenerationPackageCodec::encodeGeneration(latest.value()->generation)==PackageRecoveryGenerationPackageCodec::encodeGeneration(generation)
            &&PackageJobPackageCodec::encode(latest.value()->job)==PackageJobPackageCodec::encode(before.value()->job),"RECOVERY_PROJECT_SOURCE_CHANGED");
        gate();const auto rolled=transaction->rollback();if(!rolled)throw Failure{rolled.error()};
        const auto finished=clock();need(finished.isValid()&&finished>=stored.plan.createdAtUtc&&finished<stored.plan.expiresAtUtc,"RECOVERY_PLAN_EXPIRED");
        need(!(token&&token->cancelled())&&!(control.isCancelled&&control.isCancelled()),"RECOVERY_PROJECT_CANCELLED");
        report.rolledBack=true;return R::success(std::move(report));
    }catch(const Failure &f){if(transaction)transaction->rollback();return R::failure(f.error);}
    catch(...){if(transaction)transaction->rollback();return R::failure({DbErrorCode::Internal,QStringLiteral("恢复写入验证已中止"),QStringLiteral("RECOVERY_PROJECT_REHEARSAL_FAILED"),false});}
}
}
