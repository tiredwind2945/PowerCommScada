#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/equipment/EquipmentScope.h"
#include "powercommscada/identity/ScopeGraph.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include <QTest>
#include <QCryptographicHash>
#include <algorithm>
#include <QJsonDocument>
using namespace powercommscada;
namespace {
equipment::EquipmentDirectory directory() {
    equipment::EquipmentDirectory d;d.projectId="project";
    equipment::Station station;station.stationId="station";station.name="站";d.stations.append(station);
    equipment::Area area;area.areaId="area";area.stationId="station";area.name="区域";d.areas.append(area);
    equipment::Equipment device;device.equipmentId="device";device.stationId="station";device.areaId="area";device.name="设备";device.category="sensor";d.equipment.append(device);return d;
}
equipment::PointAssignmentRecord assignments() {return {"project","revision",2,{{"point","equipment","device",3}}};}
equipment::SecurityGraphRecord graph() {equipment::SecurityGraphRecord g;equipment::buildSecurityGraph(directory(),assignments(),{"point","unassigned"},{},{4,1,2,3,1},&g);return g;}
}
class EquipmentScopeTest:public QObject {
 Q_OBJECT
private slots:
 void publicationGraphSupportsTwoHundredThousandLongIdentifiers() {
    QSet<QString> ids;
    equipment::PointAssignmentRecord assignments{"project","revision",2,{}};
    ids.reserve(200001); assignments.assignments.reserve(200000);
    for (int i=0; i<200000; ++i) {
        const auto id=QString(58, QChar('x'))+QStringLiteral("%1").arg(i,6,10,QChar('0'));
        ids.insert(id); assignments.assignments.append({id,"equipment","device",1});
    }
    equipment::SecurityGraphRecord record; QString error;
    QVERIFY2(equipment::buildSecurityGraph(directory(),assignments,ids,{}, {4,1,2,3,1}, &record,&error),qPrintable(error));
    QVERIFY(record.graphJson.size()>8*1024*1024);
    QVERIFY(record.graphJson.size()<=equipment::MaximumSecurityGraphBytes);
    QVERIFY(equipment::validateSecurityGraph(record,&error));
    identity::ScopeGraph graph; QVERIFY2(identity::decodeScopeGraph(record.graphJson,&graph,&error),qPrintable(error));
    QCOMPARE(graph.points.size(),qsizetype(200000));
    auto compiled=identity::compileScopeGraph(graph,&error); QVERIFY2(compiled,qPrintable(error));
    const auto first=QString(58,QChar('x'))+QStringLiteral("000000");
    auto resolved=compiled->resolve(identity::ScopeType::Point,first); QVERIFY(resolved);
    QVERIFY(resolved->trustedAncestorIds.value(identity::ScopeType::Equipment).contains("device"));
    const auto now=QDateTime::currentDateTimeUtc();
    project::EquipmentScopeSecurityArchive archive{"graph","project",{{"graph",QJsonDocument::fromJson(record.graphJson).object()},{"contentSha256",QString::fromLatin1(record.sha256.toHex())},{"createdAt",now.toString(Qt::ISODateWithMs)}}};
    const auto payload=project::EquipmentScopeSecurityPackageCodec::encode(archive); QVERIFY(!payload.isEmpty());
    std::optional<project::EquipmentScopeSecurityArchive> restored;
    QVERIFY(project::EquipmentScopeSecurityPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&restored));
    QVERIFY(restored); QCOMPARE(restored->record["contentSha256"],archive.record["contentSha256"]);
    ids.insert(QString(58,QChar('x'))+QStringLiteral("200000"));
    QVERIFY(!equipment::buildSecurityGraph(directory(),assignments,ids,{}, {4,1,2,3,1}, &record));
 }
 void assignmentArchiveSegmentsRespectTwoHundredThousandBoundary() {
    equipment::PointAssignmentRecord page{"project","revision",1,{}};
    for(int i=0;i<500;++i) page.assignments.append({QStringLiteral("point-%1").arg(i,6,10,QChar('0')),"unassigned",{},1});
    const auto payload=project::PointAssignmentSegmentPackageCodec::encode({page,399,200000},project::PackageCoverage::FullBackup);
    QVERIFY(!payload.isEmpty()); project::PointAssignmentSegment restored;
    QVERIFY(project::PointAssignmentSegmentPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,{},&restored));
    QCOMPARE(restored.index,399); QCOMPARE(restored.totalCount,200000); QCOMPARE(restored.record.assignments.size(),qsizetype(500));
    QVERIFY(project::PointAssignmentSegmentPackageCodec::encode({page,399,200001},project::PackageCoverage::FullBackup).isEmpty());
 }
 void segmentedAssignmentArchivesRequireEveryPageAndCannotMasqueradeAsLegacy() {
    const auto now=QDateTime::currentDateTimeUtc();QVector<QPair<QString,QByteArray>> records;
    project::Project p;p.projectId="project";p.name="Segments";p.createdAtUtc=p.updatedAtUtc=now;
    project::ProjectRevision r;r.projectId=p.projectId;r.revisionId="revision";r.revisionNumber=1;r.createdAtUtc=r.updatedAtUtc=now;
    records.append({"project.metadata",project::ProjectPackageCodec::encode(p)});records.append({"project.revisions",project::ProjectRevisionPackageCodec::encode(r)});
    records.append({"equipment.directory",project::EquipmentDirectoryPackageCodec::encode({"project","revision",1,equipment::encodeEquipmentDirectory(directory()),{}})});
    equipment::PointAssignmentRecord first{"project","revision",3,{}},last=first;
    for(int i=0;i<501;++i) {
        const auto id=QString("point-%1").arg(i,5,10,QChar('0'));project::LogicalPoint point;
        point.projectId="project";point.revisionId="revision";point.pointId=id;point.name=id;point.createdAtUtc=point.updatedAtUtc=now;
        records.append({"project.logicalPoints",project::LogicalPointPackageCodec::encode(point)});
        (i<500?first:last).assignments.append({id,"equipment","device",1});
    }
    const auto a=project::PointAssignmentSegmentPackageCodec::encode({first,0,501}),b=project::PointAssignmentSegmentPackageCodec::encode({last,1,501});
    QVERIFY(!a.isEmpty()&&!b.isEmpty());project::PointAssignmentSegment decoded;equipment::PointAssignmentRecord legacy;
    QVERIFY(!project::PointAssignmentPackageCodec::decode(a,project::ProjectPackageImportMode::BackupRestore,{},&legacy));
    QVERIFY(project::PointAssignmentSegmentPackageCodec::decode(a,project::ProjectPackageImportMode::BackupRestore,{},&decoded));QCOMPARE(decoded.record.assignments.size(),500);
    auto invalid=QJsonDocument::fromJson(a).object();invalid["segment"]=QJsonObject{{"index",0},{"count",2},{"totalCount",100001}};
    QVERIFY(!project::PointAssignmentSegmentPackageCodec::decode(QJsonDocument(invalid).toJson(),project::ProjectPackageImportMode::BackupRestore,{},&decoded));
    project::ReferenceRewriteMap rewrites;QVERIFY(rewrites.add(u"project",u"project",u"cloned"));QVERIFY(rewrites.add(u"projectRevision",u"revision",u"cloned-revision"));QVERIFY(rewrites.add(u"equipment",u"device",u"cloned-device"));QVERIFY(rewrites.add(u"logicalPoint",u"point-00500",u"cloned-point"));
    QVERIFY(project::PointAssignmentSegmentPackageCodec::decode(b,project::ProjectPackageImportMode::Clone,rewrites,&decoded));QCOMPARE(decoded.record.assignments[0].pointId,QString("cloned-point"));
    auto verify=[&](const QList<QByteArray> &parts,quint32 schema,QString *error) {
        project::PackageParticipantRegistry registry;project::registerProductionPackageParticipants(&registry);project::PackageRecoveryCatalogProjector projector(registry);
        for(const auto &row:records)if(!projector.appendValidatedRecord(row.first,row.second,error))return false;
        for(const auto &part:parts)if(!projector.appendValidatedRecord(u"equipment.pointAssignments",part,error))return false;
        project::PackageRecoveryCatalog catalog;return projector.finish(schema,true,&catalog,error);
    };
    QString error;QVERIFY2(verify({b,a},53,&error),qPrintable(error));
    QVERIFY(!verify({a},53,&error));QCOMPARE(error,QString("RECOVERY_ASSIGNMENT_SEGMENTS_MISSING"));
    QVERIFY(!verify({a,a,b},53,&error));QCOMPARE(error,QString("RECOVERY_ASSIGNMENT_SEGMENT_CONFLICT"));
    QVERIFY(!verify({a,b},52,&error));QCOMPARE(error,QString("RECOVERY_ASSIGNMENT_SEGMENT_SCHEMA"));
    const auto conflicting=project::PointAssignmentSegmentPackageCodec::encode({first,0,1000});QVERIFY(!verify({b,conflicting},53,&error));
 }
 void ownershipUsesExplicitStableReferences() {
    auto a=assignments();QVERIFY(equipment::validatePointAssignments(a,directory(),{"point"}));
    a.assignments[0].ownerId="missing";QVERIFY(!equipment::validatePointAssignments(a,directory(),{"point"}));
    a=assignments();a.assignments.append(a.assignments[0]);QVERIFY(equipment::encodePointAssignments(a).isEmpty());
    a=assignments();QVERIFY(!equipment::validatePointAssignments(a,directory(),{"other"}));
 }
 void spatialBindingDoesNotExtendReadScopeToNearbyEquipmentOrItsPoint() {
    using namespace identity;
    auto model = directory();
    auto &pump = model.equipment.first();
    pump.category = "water";
    pump.auxiliarySpatial = equipment::AuxiliarySpatial{"station", "graph_studio.auxiliary.water",
        "1.0.0", QString(64, u'a'), "drain_pump"};
    pump.pointSlots = {{"level", "液位", {equipment::PointSemantic::Analog}, "m", false}};
    pump.pointBindings = {{"level-binding", "level", "point"}};
    auto other = pump;
    other.equipmentId = "other";
    other.auxiliarySpatial->instanceId = "level_transmitter";
    other.pointBindings.first().bindingId = "other-binding";
    model.equipment.append(other);
    auto owners = assignments();
    owners.assignments.first().ownerId = other.equipmentId;
    equipment::SecurityGraphRecord record;
    QVERIFY(equipment::buildSecurityGraph(model, owners, {"point"}, {}, {4,1,2,3,1}, &record));
    ScopeGraph graph;
    QVERIFY(decodeScopeGraph(record.graphJson, &graph));
    const auto visible = resolveScopeGraphResource(graph, ScopeType::Equipment, u"device");
    const auto hidden = resolveScopeGraphResource(graph, ScopeType::Equipment, u"other");
    const auto point = resolveScopeGraphResource(graph, ScopeType::Point, u"point");
    QVERIFY(visible && hidden && point);
    RoleBinding grant;
    grant.subjectId = "reader"; grant.roleId = "pump-reader"; grant.projectId = "project";
    grant.scopeType = ScopeType::Equipment; grant.scopeId = "device";
    grant.scopeMatchPolicy = ScopeMatchPolicy::DescendantReadV1;
    grant.permissions = {"workspace.ops.enter", "equipment.read", "point.read"};
    const AuthorizationEvaluator evaluator;
    const auto now = QDateTime::currentDateTimeUtc();
    QVERIFY(evaluator.allowsRead(u"reader", {grant}, u"equipment.read", *visible, now));
    QVERIFY(!evaluator.allowsRead(u"reader", {grant}, u"equipment.read", *hidden, now));
    QVERIFY(!evaluator.allowsRead(u"reader", {grant}, u"point.read", *point, now));
 }
 void pumpStatisticsScopesRequireFeedbackOwnership() {
    using namespace identity;
    auto model=directory();
    model.areas[0].type=equipment::AreaType::Floor;
    equipment::Area otherFloor=model.areas[0];otherFloor.areaId="other-floor";otherFloor.name="其他楼层";model.areas.append(otherFloor);
    auto &pump=model.equipment[0];
    pump.category="pump";
    pump.pointSlots={{"running","运行反馈",{equipment::PointSemantic::SinglePoint},"",true}};
    pump.pointBindings={{"pump-slot","running","point"}};
    equipment::Equipment remote;remote.equipmentId="other-owner";remote.name="其他设备";remote.category="sensor";
    remote.stationId="station";remote.areaId=otherFloor.areaId;model.equipment.append(remote);
    const auto now=QDateTime::currentDateTimeUtc();
    const AuthorizationEvaluator evaluator;
    for(bool owned:{true,false}){
        auto owners=assignments();
        if(!owned)owners.assignments[0].ownerId=remote.equipmentId;
        equipment::SecurityGraphRecord record;QString error;
        QVERIFY2(equipment::buildSecurityGraph(model,owners,{"point"},{},{4,1,2,3,1},&record,&error),qPrintable(error));
        ScopeGraph graph;QVERIFY(decodeScopeGraph(record.graphJson,&graph));
        const auto device=resolveScopeGraphResource(graph,ScopeType::Equipment,u"device");
        const auto feedback=resolveScopeGraphResource(graph,ScopeType::Point,u"point");
        QVERIFY(device&&feedback);
        for(auto scope:{ScopeType::Equipment,ScopeType::Area,ScopeType::Project}){
            RoleBinding binding;binding.subjectId="reader";binding.roleId="pump-reader";binding.projectId="project";
            binding.scopeType=scope;
            binding.scopeId=scope==ScopeType::Equipment?"device":scope==ScopeType::Area?"area":"project";
            binding.scopeMatchPolicy=ScopeMatchPolicy::DescendantReadV1;
            binding.permissions={"workspace.ops.enter","equipment.read","history.read","point.read"};
            const QVector<RoleBinding> one{binding};
            QVERIFY(evaluator.allowsRead(u"reader",one,u"workspace.ops.enter",*device,now));
            QVERIFY(evaluator.allowsRead(u"reader",one,u"equipment.read",*device,now));
            const bool mayReadFeedback=owned||scope==ScopeType::Project;
            for(auto key:{u"workspace.ops.enter",u"point.read",u"history.read"})
                QCOMPARE(evaluator.allowsRead(u"reader",one,key,*feedback,now),mayReadFeedback);
        }
    }
 }
 void graphSeparatesUnassignedAndRetiredPoints() {
    const auto before=graph();QVERIFY(equipment::validateSecurityGraph(before));identity::ScopeGraph decoded;QVERIFY(identity::decodeScopeGraph(before.graphJson,&decoded));
    const auto point=identity::resolveScopeGraphResource(decoded,identity::ScopeType::Point,u"point");QVERIFY(point);QVERIFY(point->trustedAncestorIds.value(identity::ScopeType::Equipment).contains("device"));
    const auto unassigned=identity::resolveScopeGraphResource(decoded,identity::ScopeType::Point,u"unassigned");QVERIFY(unassigned);QVERIFY(unassigned->trustedAncestorIds.isEmpty());
    auto next=assignments();next.revisionId="next";next.assignments.clear();equipment::SecurityGraphRecord retired;
    QVERIFY(equipment::buildSecurityGraph(directory(),next,{"replacement"},before,{1,1,0,3,2},&retired));QVERIFY(identity::decodeScopeGraph(retired.graphJson,&decoded));
    QVERIFY(!identity::scopeGraphContains(decoded,identity::ScopeType::Point,u"point"));QVERIFY(identity::scopeGraphContains(decoded,identity::ScopeType::Point,u"point",true));
    const auto old=identity::resolveScopeGraphResource(decoded,identity::ScopeType::Point,u"point");QVERIFY(old&&old->trustedAncestorIds.value(identity::ScopeType::Equipment).contains("device"));
 }
 void packageCloneRewritesEveryOwnerAndPoint() {
    const auto payload=project::PointAssignmentPackageCodec::encode(assignments());QVERIFY(!payload.isEmpty());
    equipment::PointAssignmentRecord decoded;project::ReferenceRewriteMap rewrites;
    QVERIFY(!project::PointAssignmentPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,rewrites,&decoded));
    QVERIFY(rewrites.add(u"project",u"project",u"cloned"));QVERIFY(rewrites.add(u"projectRevision",u"revision",u"cloned-revision"));QVERIFY(rewrites.add(u"logicalPoint",u"point",u"cloned-point"));QVERIFY(rewrites.add(u"equipment",u"device",u"cloned-device"));
    QVERIFY(project::PointAssignmentPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,rewrites,&decoded));QCOMPARE(decoded.projectId,QString("cloned"));QCOMPARE(decoded.assignments[0].pointId,QString("cloned-point"));QCOMPARE(decoded.assignments[0].ownerId,QString("cloned-device"));QCOMPARE(decoded.rowVersion,quint64(1));QCOMPARE(decoded.assignments[0].rowVersion,quint64(1));
    QVERIFY(project::PointAssignmentPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,{},&decoded));QCOMPARE(decoded.rowVersion,quint64(2));QCOMPARE(decoded.assignments[0].rowVersion,quint64(3));
    QVERIFY(project::PointAssignmentPackageCodec::encode(assignments(),project::PackageCoverage::SanitizedTemplate).isEmpty());
 }
 void securityArchiveCannotBecomeImportedTrust() {
    const auto source=graph();project::EquipmentScopeSecurityArchive record{"graph","project",{{"graph",QJsonDocument::fromJson(source.graphJson).object()},{"contentSha256",QString::fromLatin1(source.sha256.toHex())},{"createdAt","2026-10-23T00:00:00.000Z"}}};
    const auto payload=project::EquipmentScopeSecurityPackageCodec::encode(record);QVERIFY(!payload.isEmpty());std::optional<project::EquipmentScopeSecurityArchive> decoded;
    QVERIFY(project::EquipmentScopeSecurityPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&decoded));QVERIFY(decoded);
    QVERIFY(project::EquipmentScopeSecurityPackageCodec::decode(payload,project::ProjectPackageImportMode::ProjectImport,&decoded));QVERIFY(!decoded);
    auto envelope=QJsonDocument::fromJson(payload).object();envelope["activationEligible"]=true;QVERIFY(!project::EquipmentScopeSecurityPackageCodec::decode(QJsonDocument(envelope).toJson(),project::ProjectPackageImportMode::BackupRestore,&decoded));
    record.record["contentSha256"]=QString(64,'0');QVERIFY(project::EquipmentScopeSecurityPackageCodec::encode(record).isEmpty());
 }
 void dictionaryGraphBackupPreservesExactEvidence() {
    identity::ScopeGraph value;QVERIFY(identity::decodeScopeGraph(graph().graphJson,&value));value.points.clear();
    const QString owner="e-"+QString(40,'a');value.equipment.append({owner,value.stations.first().stationId,{}});
    for(int i=0;i<100000;++i)value.points.append({QString("p-%1").arg(i,40,16,QChar('0')),identity::PointOwnerType::Equipment,owner,false});
    const auto bytes=identity::encodeScopeGraph(value);QVERIFY(!bytes.isEmpty());
    const auto object=QJsonDocument::fromJson(bytes).object();QCOMPARE(object["schemaVersion"],QJsonValue("3"));
    project::EquipmentScopeSecurityArchive record{"graph","project",{{"graph",object},{"contentSha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},{"createdAt","2026-11-03T00:00:00.000Z"}}};
    const auto payload=project::EquipmentScopeSecurityPackageCodec::encode(record);QVERIFY(!payload.isEmpty());
    std::optional<project::EquipmentScopeSecurityArchive> decoded;
    QVERIFY(project::EquipmentScopeSecurityPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&decoded));QVERIFY(decoded);
    QCOMPARE(project::EquipmentScopeSecurityPackageCodec::encode(*decoded),payload);
    QVERIFY(project::EquipmentScopeSecurityPackageCodec::decode(payload,project::ProjectPackageImportMode::ProjectImport,&decoded));QVERIFY(!decoded);
 }
 void planAndReceiptPreserveTypedEvidence() {
    auto g=graph();equipment::EquipmentScopePlan plan;plan.projectId="project";plan.revisionId="revision";plan.planId="plan";plan.actorUserId="engineer";plan.state="prepared";plan.versions={4,1,2,3,0};plan.graphJson=g.graphJson;plan.graphSha256=g.sha256;plan.sourceSha256=QByteArray(32,'a');plan.createdAtUtc=QDateTime::fromString("2026-10-23T00:00:00.000Z",Qt::ISODateWithMs);plan.expiresAtUtc=plan.createdAtUtc.addSecs(300);
    plan.expansionRequired=true;plan.expandedPermissions={"point.read"};plan.expansions.append(QJsonObject{{"subjectType","human_user"},{"subjectId","operator"},{"bindingId","binding"},{"permission","point.read"},{"resourceType","point"},{"resourceId","point"}});
    const auto payload=project::EquipmentScopePlanPackageCodec::encode({plan,{}});QVERIFY(!payload.isEmpty());std::optional<project::EquipmentScopePlanArchive> decoded;QVERIFY(project::EquipmentScopePlanPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&decoded));QCOMPARE(decoded->plan.expansions,plan.expansions);
    plan.expiresAtUtc=plan.createdAtUtc.addSecs(301);QVERIFY(project::EquipmentScopePlanPackageCodec::encode({plan,{}}).isEmpty());
 }
 void typedBackupJoinsCurrentHeadGraphAndEveryPoint() {
    const auto now=QDateTime::fromString("2026-10-23T00:00:00.000Z",Qt::ISODateWithMs);
    project::Project p;p.projectId="project";p.name="工程";p.status=project::ProjectStatus::Active;p.activeRevisionId="revision";p.rowVersion=1;p.createdAtUtc=now;p.updatedAtUtc=now;
    project::ProjectRevision revision;revision.projectId="project";revision.revisionId="revision";revision.revisionNumber=1;revision.status=project::ProjectRevisionStatus::Published;revision.rowVersion=4;revision.createdAtUtc=now;revision.updatedAtUtc=now;
    QVector<QPair<QString,QByteArray>> records{{"project.metadata",project::ProjectPackageCodec::encode(p)},{"project.revisions",project::ProjectRevisionPackageCodec::encode(revision)}};
    for(auto id:{"point","unassigned"}) {project::LogicalPoint point;point.projectId="project";point.revisionId="revision";point.pointId=id;point.name=id;point.rowVersion=1;point.createdAtUtc=now;point.updatedAtUtc=now;records.append({"project.logicalPoints",project::LogicalPointPackageCodec::encode(point)});}
    records.append({"equipment.directory",project::EquipmentDirectoryPackageCodec::encode({"project","revision",1,equipment::encodeEquipmentDirectory(directory()),{}})});
    records.append({"equipment.pointAssignments",project::PointAssignmentPackageCodec::encode(assignments())});
    const auto g=graph();const auto graphObject=QJsonDocument::fromJson(g.graphJson).object();
    records.append({"equipment.scopeSecurity",project::EquipmentScopeSecurityPackageCodec::encode({"head","project",{{"revisionId","revision"},{"graphVersion","1"},{"iamVersion","3"},{"contentSha256",QString::fromLatin1(g.sha256.toHex())},{"pendingPublicationId",""}}})});
    records.append({"equipment.scopeSecurity",project::EquipmentScopeSecurityPackageCodec::encode({"graph","project",{{"graph",graphObject},{"contentSha256",QString::fromLatin1(g.sha256.toHex())},{"createdAt",now.toString(Qt::ISODateWithMs)}}})});
    for(auto value:graphObject["points"].toArray()){auto row=value.toObject();row["graphVersion"]="1";records.append({"equipment.scopeSecurity",project::EquipmentScopeSecurityPackageCodec::encode({"point","project",row})});}
    auto verify=[&](const auto &input,QString *error){project::PackageParticipantRegistry registry;project::registerProductionPackageParticipants(&registry);project::PackageRecoveryCatalogProjector projector(registry);for(const auto &record:input){if(record.second.isEmpty()){if(error)*error=record.first+"_EMPTY";return false;}if(!projector.appendValidatedRecord(record.first,record.second,error))return false;}project::PackageRecoveryCatalog catalog;return projector.finish(37,true,&catalog,error);};
    QString error;QVERIFY2(verify(records,&error),qPrintable(error));
    for(const auto version:{"2","3"}) {
        auto compactGraph=graphObject;QJsonArray rows,owners;
        for(const auto &value:graphObject["points"].toArray()) {
            const auto row=value.toObject();
            if(QString(version)=="2")rows.append(QJsonArray{row["pointId"],row["ownerType"],row["ownerId"],row["tombstone"]});
            else {const int owner=owners.size();owners.append(QJsonArray{row["ownerType"],row["ownerId"]});rows.append(QJsonArray{row["pointId"],owner,row["tombstone"]});}
        }
        compactGraph["schemaVersion"]=version;compactGraph["points"]=rows;if(QString(version)=="3")compactGraph["owners"]=owners;
        const auto sha=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(compactGraph).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
        auto compactRecords=records;
        for(auto &record:compactRecords)if(record.first=="equipment.scopeSecurity") {
            auto envelope=QJsonDocument::fromJson(record.second).object();auto body=envelope["record"].toObject();
            if(envelope["kind"]=="head")body["contentSha256"]=sha;
            if(envelope["kind"]=="graph"){body["graph"]=compactGraph;body["contentSha256"]=sha;}
            envelope["record"]=body;record.second=QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        }
        QVERIFY2(verify(compactRecords,&error),qPrintable(error));
        compactRecords.removeLast();QVERIFY(!verify(compactRecords,&error));QCOMPARE(error,QString("RECOVERY_SCOPE_CURRENT_POINTS_INCOMPLETE"));
    }
    auto identityRecords=[&](QString pointId,identity::ScopeType scopeType=identity::ScopeType::Point,identity::ScopeMatchPolicy policy=identity::ScopeMatchPolicy::ExactV1){
        project::IdentityPackageRecord account;account.user={"reader","scopereader","scopereader","读者",false,true,1,1,now,now};account.password=identity::StoredPasswordHash{identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,QByteArray(16,'s'),QByteArray(32,'h'),"identity.password.pepper.v1"};
        identity::RoleDefinition role;role.roleId="role";role.name="读取";role.permissions={"point.read"};role.createdAtUtc=role.updatedAtUtc=now;
        identity::SubjectRoleScopeBinding binding;binding.bindingId="reader-binding";binding.subjectId="reader";binding.roleId="role";binding.projectId="project";binding.scopeType=scopeType;binding.scopeId=pointId;binding.scopeMatchPolicy=policy;binding.createdAtUtc=binding.updatedAtUtc=now;
        return QVector<QPair<QString,QByteArray>>{{"identity.accounts",project::IdentityPackageCodec::encode(account,project::IdentityPackageExportMode::EncryptedSensitive)},{"identity.authorization",project::AuthorizationPackageCodec::encode({{role},{binding}})}};
    };
    auto unavailableTombstone=records;unavailableTombstone+=identityRecords("retired");QVERIFY(!verify(unavailableTombstone,&error));QCOMPARE(error,QString("RECOVERY_REQUIRED_REFERENCE_MISSING"));
    auto legacy=records;legacy.erase(std::remove_if(legacy.begin(),legacy.end(),[](const auto &record){return record.first=="equipment.scopeSecurity";}),legacy.end());legacy+=identityRecords("point");QVERIFY2(verify(legacy,&error),qPrintable(error));
    auto tombstoneRecords=records;identity::ScopeGraph tombstoneGraph;QVERIFY(identity::decodeScopeGraph(g.graphJson,&tombstoneGraph));tombstoneGraph.stations.append({"retired-station"});tombstoneGraph.areas.append({"retired-area","retired-station",""});tombstoneGraph.equipment.append({"retired-device","retired-station","retired-area"});tombstoneGraph.points.append({"retired",identity::PointOwnerType::Equipment,"retired-device",true});const auto tombstoneBytes=identity::encodeScopeGraph(tombstoneGraph);const auto tombstoneSha=QCryptographicHash::hash(tombstoneBytes,QCryptographicHash::Sha256).toHex();
    for(auto &record:tombstoneRecords)if(record.first=="equipment.scopeSecurity"){auto envelope=QJsonDocument::fromJson(record.second).object();auto body=envelope["record"].toObject();if(envelope["kind"]=="head")body["contentSha256"]=QString::fromLatin1(tombstoneSha);if(envelope["kind"]=="graph"){body["graph"]=QJsonDocument::fromJson(tombstoneBytes).object();body["contentSha256"]=QString::fromLatin1(tombstoneSha);}envelope["record"]=body;record.second=QJsonDocument(envelope).toJson(QJsonDocument::Compact);}
    tombstoneRecords.append({"equipment.scopeSecurity",project::EquipmentScopeSecurityPackageCodec::encode({"point","project",{{"pointId","retired"},{"graphVersion","1"},{"ownerType","equipment"},{"ownerId","retired-device"},{"tombstone",true}}})});
    for(const auto &scope:QVector<QPair<identity::ScopeType,QString>>{{identity::ScopeType::Station,"retired-station"},{identity::ScopeType::Area,"retired-area"},{identity::ScopeType::Equipment,"retired-device"}}){auto input=tombstoneRecords;input+=identityRecords(scope.second,scope.first,identity::ScopeMatchPolicy::DescendantReadV1);QVERIFY2(verify(input,&error),qPrintable(error));auto absent=records;absent+=identityRecords(scope.second,scope.first,identity::ScopeMatchPolicy::DescendantReadV1);QVERIFY(!verify(absent,&error));QCOMPARE(error,QString("RECOVERY_REQUIRED_REFERENCE_MISSING"));}
    tombstoneRecords+=identityRecords("retired");QVERIFY2(verify(tombstoneRecords,&error),qPrintable(error));
    auto missing=records;missing.removeLast();QVERIFY(!verify(missing,&error));QCOMPARE(error,QString("RECOVERY_SCOPE_CURRENT_POINTS_INCOMPLETE"));
    auto wrong=records;auto envelope=QJsonDocument::fromJson(wrong.last().second).object();auto row=envelope["record"].toObject();row["ownerType"]="equipment";row["ownerId"]="device";envelope["record"]=row;wrong.last().second=QJsonDocument(envelope).toJson(QJsonDocument::Compact);QVERIFY(!verify(wrong,&error));QCOMPARE(error,QString("RECOVERY_SCOPE_POINT_GRAPH_MISMATCH"));
 }
 void participantsAreIndependentAndVersionGated() {
    project::PackageParticipantRegistry registry;QVERIFY(project::registerProductionPackageParticipants(&registry));QVector<project::PackageParticipantDescriptor> ordered;QVERIFY(registry.resolveOrder(project::PackageCoverage::FullBackup,&ordered));int scope=0;for(const auto &descriptor:ordered)if(descriptor.participantId=="equipment.pointAssignments"||descriptor.participantId.startsWith("equipment.scope")){QCOMPARE(descriptor.introducedSourceSchemaVersion,quint32(37));++scope;}QCOMPARE(scope,4);
    QVERIFY(project::validateProductionPackagePayload(u"equipment.pointAssignments",project::PointAssignmentPackageCodec::encode(assignments())));
 }
};
QTEST_GUILESS_MAIN(EquipmentScopeTest)
#include "test_equipment_scope.moc"
