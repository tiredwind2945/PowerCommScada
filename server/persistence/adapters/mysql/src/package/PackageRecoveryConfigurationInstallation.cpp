#include "PackageRecoveryConfigurationInstallationPrivate.h"
#include "powercommscada/screens/ScreenComposition.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSqlError>
#include <QSqlQuery>
#include <utility>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
using namespace project;
struct Failure {DbError error;};
void need(bool value,const char *code,DbErrorCode kind=DbErrorCode::InvalidData){
    if(!value)throw Failure{{kind,QStringLiteral("恢复配置类型化写入验证未完成"),QString::fromLatin1(code),false}};
}
struct Specification {const char *participant,*entity,*read,*write;};
Specification specification(ConfigurationKind kind){
    switch(kind){
    case ConfigurationKind::Equipment:return {"equipment.directory","equipment_directory",
        "SELECT row_version,directory_json FROM project_equipment_directories WHERE revision_id=?",
        "INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,?,?)"};
    case ConfigurationKind::PointAssignments:return {"equipment.pointAssignments","point_assignment_set",
        "SELECT row_version FROM project_point_assignment_sets WHERE revision_id=?",
        "INSERT INTO project_point_assignment_sets(revision_id,row_version) VALUES(?,?)"};
    case ConfigurationKind::Screen:return {"screens.scenes","screen",
        "SELECT row_version,scene_json FROM project_screen_scenes WHERE revision_id=? AND screen_id=?",
        "INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES(?,?,?,?)"};
    case ConfigurationKind::Engineering:return {"project.engineeringSetups","engineering_setup",
        "SELECT row_version,setup_json FROM project_engineering_setups WHERE revision_id=?",
        "INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,?,?)"};
    case ConfigurationKind::Forwarding:return {"project.forwardingConfiguration","forwarding_configuration",
        "SELECT row_version,configuration_json FROM project_forwarding_configs WHERE revision_id=?",
        "INSERT INTO project_forwarding_configs(revision_id,row_version,configuration_json) VALUES(?,?,?)"};
    }
    need(false,"RECOVERY_CONFIGURATION_KIND_INVALID");return {};
}
QSqlQuery query(QSqlDatabase &db,const char *sql,const QVariantList &args,const char *code){
    QSqlQuery q(db);bool ready=q.prepare(QString::fromLatin1(sql));for(const auto &arg:args)q.addBindValue(arg);
    if(ready&&q.exec())return q;
    const auto n=q.lastError().nativeErrorCode();
    const auto kind=n==u"1062"?DbErrorCode::Conflict:n==u"1142"||n==u"1143"||n==u"1044"?DbErrorCode::PermissionDenied:
        n==u"1205"||n==u"1213"?DbErrorCode::Timeout:DbErrorCode::Unavailable;
    need(false,code,kind);return q;
}
QByteArray envelope(const ConfigurationRow &row,quint64 version,QByteArray payload){
    switch(row.kind){
    case ConfigurationKind::Equipment:return EquipmentDirectoryPackageCodec::encode({row.projectId,row.revisionId,version,std::move(payload),{}},PackageCoverage::FullBackup);
    case ConfigurationKind::PointAssignments:{equipment::PointAssignmentRecord record;if(!equipment::decodePointAssignments(payload,&record))return {};record.rowVersion=version;return PointAssignmentPackageCodec::encode(record,PackageCoverage::FullBackup);}
    case ConfigurationKind::Screen:return ScreenScenePackageCodec::encode({row.projectId,row.revisionId,row.localId,version,std::move(payload)},PackageCoverage::FullBackup);
    case ConfigurationKind::Engineering:return EngineeringSetupPackageCodec::encode({row.projectId,row.revisionId,version,std::move(payload)},PackageCoverage::FullBackup);
    case ConfigurationKind::Forwarding:return ForwardingConfigurationPackageCodec::encode({row.projectId,row.revisionId,version,std::move(payload),{}},PackageCoverage::FullBackup);
    }
    return {};
}
struct Readback {bool exists=false;quint64 version=0;QByteArray envelope;};
Readback read(QSqlDatabase &db,const ConfigurationRow &row){
    QVariantList args{row.revisionId};if(row.kind==ConfigurationKind::Screen)args.append(row.localId);
    auto q=query(db,specification(row.kind).read,args,"RECOVERY_CONFIGURATION_READ_FAILED");Readback result;
    if(q.next()){
        result.exists=true;result.version=q.value(0).toULongLong();
        if(row.kind==ConfigurationKind::PointAssignments){equipment::PointAssignmentRecord record{row.projectId,row.revisionId,result.version,{}};auto rows=query(db,"SELECT point_id,owner_type,owner_id,row_version FROM project_point_assignments WHERE revision_id=? ORDER BY point_id",{row.revisionId},"RECOVERY_POINT_ASSIGNMENTS_READ_FAILED");while(rows.next()){need(record.assignments.size()<equipment::MaximumPointAssignments,"RECOVERY_POINT_ASSIGNMENTS_LIMIT");record.assignments.append({rows.value(0).toString(),rows.value(1).toString(),rows.value(2).toString(),rows.value(3).toULongLong()});}result.envelope=PointAssignmentPackageCodec::encode(record,PackageCoverage::FullBackup);}
        else result.envelope=envelope(row,result.version,q.value(1).toByteArray());
        need(result.version&&!result.envelope.isEmpty()&&!q.next(),"RECOVERY_CONFIGURATION_ROW_INVALID");
    }
    need(!q.lastError().isValid(),"RECOVERY_CONFIGURATION_READ_FAILED",DbErrorCode::Unavailable);return result;
}
QString identity(QStringView project,QStringView revision,QStringView local={}){
    return QString::fromUtf8(QJsonDocument(QJsonArray{project.toString(),revision.toString(),local.toString()}).toJson(QJsonDocument::Compact));
}
QString group(QStringView participant,QStringView project,QStringView revision){
    return identity(participant,project,revision);
}
void kept(ConfigurationKind kind,ProjectInstallationRehearsal &r){
    switch(kind){case ConfigurationKind::PointAssignments:break;case ConfigurationKind::Equipment:++r.keptEquipment;break;case ConfigurationKind::Screen:++r.keptScreens;break;
    case ConfigurationKind::Engineering:++r.keptEngineering;break;case ConfigurationKind::Forwarding:++r.keptForwarding;break;}
    ++r.verifiedRows;
}
void inserted(ConfigurationKind kind,ProjectInstallationRehearsal &r){
    switch(kind){case ConfigurationKind::PointAssignments:break;case ConfigurationKind::Equipment:++r.insertedEquipment;break;case ConfigurationKind::Screen:++r.insertedScreens;break;
    case ConfigurationKind::Engineering:++r.insertedEngineering;break;case ConfigurationKind::Forwarding:++r.insertedForwarding;break;}
    ++r.verifiedRows;
}
}
DbResult<ConfigurationInstallation> prepareConfigurationInstallation(QSqlDatabase &db,
    const project::PackageRecoveryProjectRecords &records,const project::PackageRecoveryPlan &plan,
    const QSet<QString> &newRevisions,ProjectInstallationRehearsal &report,const std::function<void()> &gate){
    using R=DbResult<ConfigurationInstallation>;
    try{
        // Source schema 53 introduced separately stored generation baselines.
        // Until typed baseline installation and readback exist, silently
        // skipping their plan entries would install an incomplete setup.
        // Legacy plans have no such participant and keep their existing path.
        for(const auto &d:plan.decisions) if(d.participantId==u"project.engineeringPointBaselines") {
            gate();
            need(false,"RECOVERY_ENGINEERING_BASELINE_INSTALL_UNSUPPORTED");
        }
        QMap<QString,const PackageRecoveryDecision*> decisions;
        QMap<QString,QVector<const PackageRecoveryDecision*>> groups;
        for(const auto &d:plan.decisions){
            decisions.insert(packageRecoveryEntityKeyString(d.key),&d);
            if(d.participantId==u"equipment.pointAssignments"||d.participantId==u"equipment.directory"||d.participantId==u"project.forwardingConfiguration")
                groups[group(d.participantId,d.key.projectId,d.key.revisionId)].append(&d);
        }
        QMap<QString,QString> revisions;
        for(const auto &r:records.revisions)revisions.insert(r.value.revisionId,r.value.projectId);
        QMap<QString,const LogicalPoint*> points;QMap<QString,const Channel*> channels;
        for(const auto &p:records.points)points.insert(identity(p.value.projectId,p.value.revisionId,p.value.pointId),&p.value);
        for(const auto &c:records.channels)channels.insert(identity(c.value.projectId,c.value.revisionId,c.value.channelId),&c.value);
        QMap<QString,equipment::EquipmentDirectory> directories;
        QMap<QString, screens::ScreenCompositionGraph> compositions;
        QSet<QString> screenIds;QMap<QString,quint64> screenCounts,screenBytes;
        ConfigurationInstallation prepared;
        const auto add=[&](ConfigurationRow row){
            gate();need(revisions.value(row.revisionId)==row.projectId,"RECOVERY_CONFIGURATION_REVISION_MISSING");
            row.envelope=envelope(row,row.rowVersion,row.payload);need(!row.envelope.isEmpty(),"RECOVERY_CONFIGURATION_PROJECTION_INVALID");
            const auto spec=specification(row.kind);
            const auto key=PackageRecoveryEntityKey{QString::fromLatin1(spec.entity),row.projectId,row.revisionId,row.localId,{}};
            const auto d=decisions.value(packageRecoveryEntityKeyString(key),nullptr);
            need(d&&d->participantId==QLatin1String(spec.participant)&&d->sourceSha256==row.sourceSha256,"RECOVERY_CONFIGURATION_DECISION_MISMATCH");
            need((d->classification==PackageRecoveryDecisionClass::NewEntity&&d->action==PackageRecoveryDecisionAction::StagePendingActivation)
                ||(d->classification==PackageRecoveryDecisionClass::IdenticalEntity&&d->action==PackageRecoveryDecisionAction::KeepExisting),"RECOVERY_CONFIGURATION_CONFLICT",DbErrorCode::Conflict);
            for(const auto *child:groups.value(group(d->participantId,row.projectId,row.revisionId)))
                need(child->classification==d->classification&&child->action==d->action,"RECOVERY_CONFIGURATION_EMBEDDED_ACTION_MISMATCH",DbErrorCode::Conflict);
            const auto actual=read(db,row);gate();
            row.insert=d->action==PackageRecoveryDecisionAction::StagePendingActivation;
            if(row.insert){
                need(newRevisions.contains(row.revisionId),"RECOVERY_CONFIGURATION_EXISTING_REVISION_WRITE_FORBIDDEN",DbErrorCode::Conflict);
                need(!actual.exists,"RECOVERY_CONFIGURATION_TARGET_CHANGED",DbErrorCode::Conflict);
            }else{
                need(actual.exists&&d->hasTargetRowVersion&&actual.version==d->targetRowVersion
                    &&packageRecoveryEntityContentSha256(QString::fromLatin1(spec.entity),QJsonDocument::fromJson(actual.envelope).object())==row.sourceSha256,"RECOVERY_CONFIGURATION_TARGET_CHANGED",DbErrorCode::Conflict);
                kept(row.kind,report);
            }
            prepared.rows.append(std::move(row));
        };
        for(const auto &r:records.equipment){
            gate();const auto &v=r.value;equipment::EquipmentDirectory directory;
            need(equipment::decodeEquipmentDirectory(v.directoryJson,&directory),"RECOVERY_EQUIPMENT_DIRECTORY_INVALID");
            const auto id=identity(v.projectId,v.revisionId);need(!directories.contains(id),"RECOVERY_EQUIPMENT_DIRECTORY_DUPLICATE");
            for(const auto &ref:equipment::equipmentPointReferences(directory)){
                gate();const auto p=points.value(identity(v.projectId,v.revisionId,ref.pointId),nullptr);equipment::PointSemantic semantic;
                need(p&&equipment::parsePointSemantic(logicalPointTypeName(p->type),&semantic)&&ref.allowedPointTypes.contains(semantic)
                    &&(ref.unit.isEmpty()||ref.unit==p->unit),"RECOVERY_EQUIPMENT_POINT_INVALID");
            }
            directories.insert(id,std::move(directory));
            add({ConfigurationKind::Equipment,v.projectId,v.revisionId,"directory",v.rowVersion,v.directoryJson,{},r.sourceSha256});
        }
        for(const auto &r:records.pointAssignments){
            gate();const auto &value=r.value;const auto id=identity(value.projectId,value.revisionId);equipment::EquipmentDirectory directory=directories.value(id);directory.projectId=value.projectId;QSet<QString> pointIds;for(const auto &p:records.points)if(p.value.projectId==value.projectId&&p.value.revisionId==value.revisionId)pointIds.insert(p.value.pointId);
            need(equipment::validatePointAssignments(value,directory,pointIds),"RECOVERY_POINT_ASSIGNMENTS_REFERENCES_INVALID");
            add({ConfigurationKind::PointAssignments,value.projectId,value.revisionId,"assignments",value.rowVersion,equipment::encodePointAssignments(value),{},r.sourceSha256});
        }
        for(const auto &r:records.screens){
            gate();const auto &v=r.value;const auto revision=identity(v.projectId,v.revisionId),id=identity(v.projectId,v.revisionId,v.screenId);
            need(!screenIds.contains(id),"RECOVERY_SCREEN_DUPLICATE");screenIds.insert(id);
            need(++screenCounts[revision]<=quint64(screens::MaximumRevisionScreens),"RECOVERY_SCREEN_TOTAL_LIMIT",DbErrorCode::CapacityExceeded);
            screenBytes[revision]+=quint64(v.sceneJson.size());need(screenBytes[revision]<=quint64(screens::MaximumScreenListBytes),"RECOVERY_SCREEN_TOTAL_LIMIT",DbErrorCode::CapacityExceeded);
        }
        for(const auto &r:records.screens){
            gate();const auto &v=r.value;QJsonObject scene;need(screens::decodeScreenScene(v.sceneJson,&scene),"RECOVERY_SCREEN_INVALID");
            const auto composition = screens::screenComposition(scene);
            compositions[identity(v.projectId,v.revisionId)].insert(v.screenId, composition);
            if (screens::screenRequiresEquipmentDirectory(scene)) {
                const auto directory=directories.constFind(identity(v.projectId,v.revisionId));
                need(directory!=directories.cend()&&screens::validateScreenEquipmentReferences(scene,*directory),"RECOVERY_SCREEN_EQUIPMENT_INVALID");}
            for(const auto &ref:screens::screenPointReferences(scene)){
                gate();const auto p=points.value(identity(v.projectId,v.revisionId,ref.pointId),nullptr);bool found=false;
                if(p)for(const auto &input:p->iec104Inputs){const auto c=channels.value(identity(v.projectId,v.revisionId,input.channelId),nullptr);if(c&&c->nodeId==ref.nodeId)found=true;}
                need(found,"RECOVERY_SCREEN_POINT_NODE_INVALID");
                need(p && composition.acceptsSourceType(ref.pointId, logicalPointTypeName(p->type)), "RECOVERY_SCREEN_SOURCE_TYPE_INVALID");
            }
            for(const auto &e:scene["elements"].toArray()){const auto link=e.toObject()["linkScreenId"].toString();
                need(link.isEmpty()||screenIds.contains(identity(v.projectId,v.revisionId,link)),"RECOVERY_SCREEN_LINK_MISSING");}
        }
        for (const auto &graph : std::as_const(compositions)) {
            gate();
            need(screens::validateScreenEmbeddings(graph), "RECOVERY_SCREEN_EMBED_INVALID");
        }
        for (const auto &r : records.screens) {
            const auto &v = r.value;
            add({ConfigurationKind::Screen,v.projectId,v.revisionId,v.screenId,v.rowVersion,v.sceneJson,{},r.sourceSha256});
        }
        for(const auto &r:records.engineering){const auto &v=r.value;
            add({ConfigurationKind::Engineering,v.projectId,v.revisionId,"setup",v.rowVersion,v.setupJson,{},r.sourceSha256});}
        for(const auto &r:records.forwarding){
            gate();const auto &v=r.value;ForwardingConfiguration configuration;
            need(decodeForwardingConfiguration(v.configurationJson,&configuration),"RECOVERY_FORWARDING_INVALID");
            QMap<QString,const ForwardingDestination*> destinations;
            for(const auto &d:configuration.destinations)destinations.insert(d.destinationId,&d);
            for(const auto &mapping:configuration.mappings){
                gate();const auto point=points.value(identity(v.projectId,v.revisionId,mapping.sourcePointId),nullptr);
                const auto d=destinations.value(mapping.destinationId,nullptr);
                need(point&&d&&validateForwardingSourcePoint(mapping,*point),"RECOVERY_FORWARDING_POINT_INVALID");
                if(!mapping.enabled||!d->enabled)continue;
                int active=0;QString inputNode;
                for(const auto &input:point->iec104Inputs)if(input.enabled){
                    const auto c=channels.value(identity(v.projectId,v.revisionId,input.channelId),nullptr);
                    need(c&&c->enabled&&c->role!=ChannelRole::Forward&&c->protocolId==u"iec104"&&c->iec104Client.has_value(),"RECOVERY_FORWARDING_INPUT_INVALID");
                    ++active;inputNode=c->nodeId;
                }
                need(active==1&&!inputNode.isEmpty()&&inputNode!=u"unassigned"&&inputNode==d->nodeId,"RECOVERY_FORWARDING_NODE_MISMATCH");
            }
            add({ConfigurationKind::Forwarding,v.projectId,v.revisionId,"configuration",v.rowVersion,v.configurationJson,{},r.sourceSha256});
        }
        gate();return R::success(std::move(prepared));
    }catch(const Failure &f){return R::failure(f.error);}
}
DbResult<void> writeConfigurationInstallation(QSqlDatabase &db,const ConfigurationInstallation &prepared,
    ProjectInstallationRehearsal &report,const std::function<void()> &gate,const std::function<void()> &progress){
    try{
        for(const auto &row:prepared.rows)if(row.insert){
            gate();QVariantList args{row.revisionId};if(row.kind==ConfigurationKind::Screen)args.append(row.localId);
            args.append(QVariant::fromValue(row.rowVersion));if(row.kind!=ConfigurationKind::PointAssignments)args.append(QString::fromUtf8(row.payload));
            auto q=query(db,specification(row.kind).write,args,"RECOVERY_CONFIGURATION_WRITE_FAILED");need(q.numRowsAffected()==1,"RECOVERY_CONFIGURATION_WRITE_COUNT");q.finish();gate();
            if(row.kind==ConfigurationKind::PointAssignments){equipment::PointAssignmentRecord record;need(equipment::decodePointAssignments(row.payload,&record),"RECOVERY_POINT_ASSIGNMENTS_INVALID");for(const auto &point:record.assignments){gate();auto inserted=query(db,"INSERT INTO project_point_assignments(revision_id,point_id,owner_type,owner_id,row_version) VALUES(?,?,?,?,?)",{row.revisionId,point.pointId,point.ownerType,point.ownerId,QVariant::fromValue(point.rowVersion)},"RECOVERY_POINT_ASSIGNMENT_WRITE_FAILED");need(inserted.numRowsAffected()==1,"RECOVERY_POINT_ASSIGNMENT_WRITE_COUNT");}}
            const auto actual=read(db,row);need(actual.exists&&actual.version==row.rowVersion&&actual.envelope==row.envelope,"RECOVERY_CONFIGURATION_READBACK_MISMATCH");
            inserted(row.kind,report);progress();gate();
        }
        return DbResult<void>::success();
    }catch(const Failure &f){return DbResult<void>::failure(f.error);}
}
}
