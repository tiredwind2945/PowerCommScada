#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>

using namespace powercommscada;
using namespace project;
namespace {
const auto Now=QDateTime::fromString(QStringLiteral("2026-10-13T04:00:00.000Z"),Qt::ISODateWithMs);
const QByteArray CipherKey(32,'k');
using Record=QPair<QString,QByteArray>;
PackageParticipantRegistry registry(){PackageParticipantRegistry r;for(const auto &d:productionPackageParticipantDescriptors())r.add(d);return r;}
PackageCaptureControl authorized(){PackageCaptureControl c;c.authorize=[](QString*){return true;};return c;}
QByteArray projectRecord(bool active=false){return ProjectPackageCodec::encode({"project-a","private-project-name",active?ProjectStatus::Active:ProjectStatus::PendingActivation,active?QStringLiteral("revision-a"):QString{},7,Now,Now});}
QByteArray revisionRecord(QString id=QStringLiteral("revision-a"),quint64 number=1){
    ProjectRevision r;r.projectId="project-a";r.revisionId=id;r.revisionNumber=number;r.status=ProjectRevisionStatus::Published;r.rowVersion=2;r.createdAtUtc=r.updatedAtUtc=Now;
    return ProjectRevisionPackageCodec::encode(r);
}
QByteArray channelRecord(){
    Channel c;c.projectId="project-a";c.revisionId="revision-a";c.channelId="channel-a";c.nodeId="node-a";c.protocolId="iec104";
    c.iec104Client=Iec104ClientSettings{"127.0.0.1",2404,{},1,"UTC",true,5000,true};c.enabled=true;c.rowVersion=3;c.createdAtUtc=c.updatedAtUtc=Now;
    return ChannelPackageCodec::encode(c);
}
QByteArray pointRecord(bool enabled=true,QString channel=QStringLiteral("channel-a")){
    LogicalPoint p;p.projectId="project-a";p.revisionId="revision-a";p.pointId="point-a";p.name="private-point-name";p.type=LogicalPointType::SinglePoint;
    p.iec104Inputs.append({"binding-a",channel,1,30,enabled});p.rowVersion=4;p.createdAtUtc=p.updatedAtUtc=Now;
    return LogicalPointPackageCodec::encode(p);
}
QByteArray accountRecord(){
    IdentityPackageRecord r;r.user={"user-a","privateuser","privateuser","Private display",false,true,4,6,Now,Now};
    r.password=identity::StoredPasswordHash{identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,QByteArray(16,'s'),QByteArray(32,'h'),"identity.password.pepper.v1"};
    return IdentityPackageCodec::encode(r,IdentityPackageExportMode::EncryptedSensitive);
}
QVector<Record> configuration(){return {{"project.metadata",projectRecord(true)},{"project.revisions",revisionRecord()},{"project.channels",channelRecord()},{"project.logicalPoints",pointRecord()}};}
bool append(PackageRecoveryCatalogProjector &p,const QVector<Record>&records,QString*error=nullptr){for(const auto &[id,bytes]:records)if(bytes.isEmpty()||!p.appendValidatedRecord(id,bytes,error))return false;return true;}
QJsonObject eventAt(quint64 sequence){
    return {{"eventId",QStringLiteral("event-%1").arg(sequence)},{"eventKind","pointTransition"},{"pointId","point-a"},{"bindingId","binding-a"},{"channelId","channel-a"},
        {"sourceGeneration","3"},{"sequence",QString::number(sequence)},{"sourceEventId","source-event"},{"sourceSequence",QString::number(sequence)},
        {"effectiveConfigRevision","revision-a"},{"origin","replay"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonObject{{"protocol","iec104"},{"bits","0"}}}}},
        {"sourceTime",QJsonObject{{"seconds","1700000000"},{"nanos",123000000},{"precision","millisecond"},{"trust","untrusted"}}},
        {"receivedTime",QJsonObject{{"seconds","1700000000"},{"nanos",140000000}}}};
}
QVector<Record> eventRecords(quint64 consumerNext=3){
    return {{"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(1),eventAt(2)}})},
        {"event.inputStreamCheckpoints",EventInputStreamPackageCodec::encode({"project-a","node-a","stream-a",3,"checkpoint-a"})},
        {"event.consumerCheckpoints",EventConsumerCheckpointPackageCodec::encode({{"project-a","node-a","stream-a"},"history-events-v1",consumerNext,5,{}})}};
}
history::HistorySample historyAt(quint64 sequence,QString stream=QStringLiteral("point-stream")){
    history::HistorySample s;s.identity={"project-a","node-a","instance-a","revision-a",stream};s.sessionEpoch=9;s.sequence=sequence;
    s.point.pointId="point-a";s.point.bindingId="binding-a";s.point.channelId="channel-a";s.point.sourceGeneration=3;s.point.value=true;
    s.point.quality.validity=realtime::Validity::Good;s.point.quality.freshness=realtime::Freshness::Fresh;s.point.sourceTime=realtime::SourceInstant{{123,0},realtime::TimePrecision::Second,false};s.point.receivedTime={124,0};return s;
}
QByteArray capture(const QString&directory,bool account=false,bool declarePepper=true,quint32 version=31){
    auto r=registry();
    if(version<32){PackageParticipantRegistry old;for(const auto &d:r.descriptors())if(d.introducedSourceSchemaVersion<=version)old.add(d);r=old;}
    QString error;const auto path=QDir(directory).filePath(QStringLiteral("capture-%1-%2-%3").arg(account).arg(declarePepper).arg(version));auto writer=EncryptedPackageCaptureWriter::open(path,CipherKey,r,{},&error);
    if(!writer)return {};const auto payload=projectRecord();if(!writer->append(u"project.metadata",payload,&error))return {};
    QByteArray identity;if(account){identity=accountRecord();if(!writer->append(u"identity.accounts",identity,&error))return {};}
    PackageManifest m;m.packageId="package-a";m.formatVersion=2;m.scope=PackageScope::Instance;m.packageType=PackageCoverage::FullBackup;m.producerVersion="test";m.sourceDeploymentId="source-a";m.sourceIdentityDomainId="identity-source-a";m.exportBoundaryUtc=Now;m.sourceSchemaVersion=version;m.security={true,"AES-256-GCM","package.key.v1"};
    if(account&&declarePepper)m.externalSecretRefs={"identity.password.pepper.v1"};
    const auto empty=QCryptographicHash::hash(QByteArray{},QCryptographicHash::Sha256).toHex();const auto h=QCryptographicHash::hash(payload+'\n',QCryptographicHash::Sha256).toHex();
    m.projects={{"project-a",{},7,{},h}};const auto ih=account?QCryptographicHash::hash(identity+'\n',QCryptographicHash::Sha256).toHex():empty;
    m.identitySnapshot={account?quint64(1):quint64(0),0,0,ih,ih};m.entries=writer->entries();
    for(const auto &d:r.descriptors())m.modules.append({d.participantId,productionPackageParticipantSchemaVersion(d,m.sourceSchemaVersion),true});
    for(const auto &e:m.entries)m.watermarks.append({e.participantId,{},{},{},0,e.recordCount,e.sha256});
    if(!writer->finish(m,&error))return {};QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};return file.readAll();
}
bool build(QByteArray bytes,QByteArray key,PackageRecoveryCatalog *out,QString *error=nullptr,PackageRecoveryCatalogLimits limits={}){
    QBuffer b(&bytes);b.open(QIODevice::ReadOnly);auto control=authorized();control.expectedEncryptedSha256=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();PackageManifest manifest;
    return PackageRecoverySourceCatalogBuilder::build(b,key,registry(),control,{},limits,&manifest,out,error);
}
}
class TestPackageRecoverySourceCatalog final:public QObject{
    Q_OBJECT
private slots:
    void typedConfigurationClosureAndHashOnlyMetadata();
    void auxiliaryMonitoringAddsTypedRequiredReferences();
    void sourceMissingReferencesRejectButTargetInventoryPreservesDraft();
    void duplicateEntityAndPhysicalRevisionNumberReject();
    void disabledReferencesRemainExplicitHistoricalReview();
    void actualConsumerCursorAndSourceSequenceWatermark();
    void historyRowsDoNotGrowEntityIndexAndQuotasReject();
    void completeAuthenticationPrecedesAnySourceProjection();
    void stageAnalysisRetainsImmutableReportsAndPepperClosure();
    void allProductionParticipantsStrictlyRejectMalformedPayload();
    void keyViewsCanAliasClearedOutputs();
    void historicalMissingScopeRequiresReviewButExistingMismatchRejects();
    void conflictingRequiredFingerprintsNeverOverwriteEarlierEvidence();
};
void TestPackageRecoverySourceCatalog::typedConfigurationClosureAndHashOnlyMetadata(){
    QString error;PackageRecoveryCatalogProjector p(registry());auto records=configuration();records.append({"identity.accounts",accountRecord()});
    QVERIFY2(append(p,records,&error),qPrintable(error));PackageRecoveryCatalog c;QVERIFY2(p.finish(31,true,&c,&error),qPrintable(error));
    QVERIFY(validatePackageRecoveryCatalog(c,&error));QCOMPARE(c.entities.size(),qsizetype(7));QCOMPARE(c.participants.size(),qsizetype(32));QCOMPARE(c.identities.size(),qsizetype(1));
    QCOMPARE(c.identities[0].subjectId,QStringLiteral("user-a"));QCOMPARE(c.identities[0].authzVersion,quint64(4));QVERIFY(c.identities[0].hasPasswordHash);
    QCOMPARE(c.externalSecretRefs,QStringList{"identity.password.pepper.v1"});QVERIFY(c.configurationReferencesVerified);QVERIFY(c.requiredNodeIds.contains("node-a"));
    QVERIFY(c.unresolvedChecks.contains("EXTERNAL_NODE_TRUST_REVIEW_REQUIRED"));
    auto copy=c;std::reverse(copy.entities.begin(),copy.entities.end());std::reverse(copy.references.begin(),copy.references.end());QVERIFY(sealPackageRecoveryCatalog(&copy));QCOMPARE(copy.catalogSha256,c.catalogSha256);
    copy.entities[0].contentSha256=QByteArray(64,'f');QVERIFY(!validatePackageRecoveryCatalog(copy));
    // Domain object stores no payload/name/username/password hash fields.
    for(const auto&e:c.entities){QVERIFY(e.contentSha256.size()==64);QVERIFY(!packageRecoveryEntityKeyString(e.key).contains("private"));}
}
void TestPackageRecoverySourceCatalog::auxiliaryMonitoringAddsTypedRequiredReferences(){
    equipment::EquipmentDirectory d;d.projectId="project-a";
    d.stations.append({"station","station","",""});
    d.areas.append({"zone","station","",equipment::AreaType::General,"zone","","",0});
    for(const auto &pair:{qMakePair("controller","fireController"),qMakePair("detector","fireDevice"),qMakePair("camera","camera")}){
        equipment::Equipment e;e.equipmentId=QString::fromLatin1(pair.first);e.name=e.equipmentId;e.category="general";e.stationId="station";
        e.pointSlots.append({"signal","signal",{equipment::PointSemantic::SinglePoint},"",false});
        e.pointBindings.append({e.equipmentId+"-binding","signal","point-a"});
        equipment::AuxiliaryMonitoring m;m.profileId=QString::fromLatin1(pair.second);
        m.signalBindings.append({m.profileId=="camera"?"online":"fire","signal",false});
        if(m.profileId=="fireDevice"){m.controllerEquipmentId="controller";m.zoneAreaId="zone";m.circuit="loop";m.relatedEquipmentIds={"camera"};}
        e.auxiliaryMonitoring=m;d.equipment.append(e);
    }
    equipment::EquipmentDirectoryRecord record;record.projectId=d.projectId;record.revisionId="revision-a";record.rowVersion=1;record.directoryJson=equipment::encodeEquipmentDirectory(d);
    const auto bytes=EquipmentDirectoryPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
    auto records=configuration();records.append({"equipment.directory",bytes});
    QString error;PackageRecoveryCatalogProjector p(registry());QVERIFY2(append(p,records,&error),qPrintable(error));
    PackageRecoveryCatalog c;QVERIFY2(p.finish(31,true,&c,&error),qPrintable(error));
    const auto has=[&](QString kind,QString local){return std::any_of(c.references.begin(),c.references.end(),[&](const auto &ref){return ref.from.kind=="equipment"&&ref.from.localId=="detector"&&ref.to.kind==kind&&ref.to.localId==local&&ref.referenceKind==PackageRecoveryReferenceKind::Required;});};
    QVERIFY(has("equipment","controller"));QVERIFY(has("equipment","camera"));QVERIFY(has("area","zone"));QVERIFY(has("equipment_slot","signal"));
    QVERIFY(c.configurationReferencesVerified);
}
void TestPackageRecoverySourceCatalog::sourceMissingReferencesRejectButTargetInventoryPreservesDraft(){
    const QVector<Record> partial{{"project.metadata",projectRecord(true)},{"project.revisions",revisionRecord()},{"project.logicalPoints",pointRecord()}};
    QString error;PackageRecoveryCatalog c;PackageRecoveryCatalogProjector source(registry());QVERIFY(append(source,partial));QVERIFY(!source.finish(31,true,&c,&error));QVERIFY(c.entities.isEmpty());QCOMPARE(error,QStringLiteral("RECOVERY_REQUIRED_REFERENCE_MISSING"));
    PackageRecoveryCatalogProjector target(registry());QVERIFY(append(target,partial));QVERIFY2(target.finish(31,false,&c,&error),qPrintable(error));QVERIFY(!c.configurationReferencesVerified);QVERIFY(!c.entities.isEmpty());
}
void TestPackageRecoverySourceCatalog::duplicateEntityAndPhysicalRevisionNumberReject(){
    QString error;PackageRecoveryCatalogProjector p(registry());QVERIFY(p.appendValidatedRecord(u"project.metadata",projectRecord()));
    auto changed=QJsonDocument::fromJson(projectRecord()).object();changed["name"]="different";
    QVERIFY(!p.appendValidatedRecord(u"project.metadata",QJsonDocument(changed).toJson(QJsonDocument::Compact),&error));QCOMPARE(error,QStringLiteral("RECOVERY_ENTITY_DUPLICATE"));
    PackageRecoveryCatalogProjector revisions(registry());QVERIFY(revisions.appendValidatedRecord(u"project.revisions",revisionRecord()));
    QVERIFY(!revisions.appendValidatedRecord(u"project.revisions",revisionRecord("revision-b",1),&error));QCOMPARE(error,QStringLiteral("RECOVERY_ENTITY_DUPLICATE"));
}
void TestPackageRecoverySourceCatalog::disabledReferencesRemainExplicitHistoricalReview(){
    PackageRecoveryCatalogProjector p(registry());QString error;QVERIFY(append(p,{{"project.metadata",projectRecord(true)},{"project.revisions",revisionRecord()},{"project.logicalPoints",pointRecord(false,"missing-channel")}},&error));
    PackageRecoveryCatalog c;QVERIFY2(p.finish(31,true,&c,&error),qPrintable(error));QVERIFY(c.unresolvedChecks.contains("DISABLED_CONFIGURATION_REFERENCES_REVIEW_REQUIRED"));
    bool found=false;for(const auto&r:c.references)if(r.to.localId==u"missing-channel"){found=true;QCOMPARE(r.referenceKind,PackageRecoveryReferenceKind::HistoricalProvenance);}QVERIFY(found);
}
void TestPackageRecoverySourceCatalog::actualConsumerCursorAndSourceSequenceWatermark(){
    QString error;PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration(),&error));QVERIFY2(append(p,eventRecords(),&error),qPrintable(error));
    PackageRecoveryCatalog c;QVERIFY2(p.finish(31,true,&c,&error),qPrintable(error));bool found=false;
    for(const auto&s:c.streams)if(s.participantId==u"event.consumerCheckpoints"){found=true;QCOMPARE(s.nextSequence,quint64(3));}QVERIFY(found);
    for(const auto&e:c.entities)if(e.key.kind==u"event_consumer_checkpoint"){QVERIFY(e.hasRowVersion);QCOMPARE(e.rowVersion,quint64(5));}
    PackageRecoveryCatalogProjector ahead(registry());QVERIFY(append(ahead,configuration()));QVERIFY(append(ahead,eventRecords(4)));QVERIFY(!ahead.finish(31,true,&c,&error));QCOMPARE(error,QStringLiteral("RECOVERY_CONSUMER_AHEAD_OF_INPUT"));
    PackageRecoveryCatalogProjector gap(registry());const auto raw=EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(2)}});
    QVERIFY(!gap.appendValidatedRecord(u"event.inputs",raw,&error));QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_STREAM_GAP"));
}
void TestPackageRecoverySourceCatalog::historyRowsDoNotGrowEntityIndexAndQuotasReject(){
    QString error;PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration()));
    for(quint64 sequence=1;sequence<=2000;++sequence)QVERIFY2(p.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(historyAt(sequence)),&error),qPrintable(error));
    PackageRecoveryCatalog c;QVERIFY2(p.finish(31,true,&c,&error),qPrintable(error));QCOMPARE(c.entities.size(),qsizetype(6));QCOMPARE(c.streams.size(),qsizetype(1));QVERIFY(c.references.size()<20);
    QCOMPARE(c.streams[0].recordCount,quint64(2000));QCOMPARE(c.streams[0].firstSequence,quint64(1));QCOMPARE(c.streams[0].lastSequence,quint64(2000));
    for(const auto&r:c.references)if(r.from.kind==u"archive")QCOMPARE(r.occurrenceCount,quint64(2000));
    PackageRecoveryCatalogLimits limit;limit.maximumEntities=1;PackageRecoveryCatalogProjector entities(registry(),limit);QVERIFY(entities.appendValidatedRecord(u"project.metadata",projectRecord()));QVERIFY(!entities.appendValidatedRecord(u"project.revisions",revisionRecord(),&error));
    limit={};limit.maximumStreams=1;PackageRecoveryCatalogProjector streams(registry(),limit);QVERIFY(streams.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(historyAt(1))));QVERIFY(!streams.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(historyAt(1,"other-stream")),&error));QCOMPARE(error,QStringLiteral("RECOVERY_STREAM_LIMIT"));
    limit={};limit.maximumMetadataBytes=4096;PackageRecoveryCatalogProjector memory(registry(),limit);const bool appended=append(memory,configuration(),&error);QVERIFY(!appended||!memory.finish(31,true,&c,&error));
}
void TestPackageRecoverySourceCatalog::completeAuthenticationPrecedesAnySourceProjection(){
    QTemporaryDir dir;QVERIFY(dir.isValid());const auto bytes=capture(dir.path());QVERIFY(!bytes.isEmpty());PackageRecoveryCatalog c;QString error;
    QVERIFY2(build(bytes,CipherKey,&c,&error),qPrintable(error));QCOMPARE(c.entities.size(),qsizetype(1));QCOMPARE(c.participants.size(),qsizetype(32));
    QVERIFY(!build(bytes,QByteArray(32,'w'),&c,&error));QVERIFY(c.entities.isEmpty());QVERIFY(c.catalogSha256.isEmpty());
    auto tampered=bytes;tampered[tampered.size()-1]^=1;QVERIFY(!build(tampered,CipherKey,&c,&error));QVERIFY(c.entities.isEmpty());
    auto gate=authorized();gate.expectedEncryptedSha256=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();int authenticated=0;gate.validateAuthenticatedManifest=[&](const PackageManifest&,QString*){++authenticated;return true;};
    QBuffer b(&tampered);b.open(QIODevice::ReadOnly);PackageManifest m;QVERIFY(!PackageRecoverySourceCatalogBuilder::build(b,CipherKey,registry(),gate,{},{},&m,&c,&error));QCOMPARE(authenticated,0);
}
void TestPackageRecoverySourceCatalog::stageAnalysisRetainsImmutableReportsAndPepperClosure(){
    QTemporaryDir dir;QVERIFY(dir.isValid());QString error;auto store=PackageImportStaging::open(QDir(dir.path()).filePath("owned"),registry(),{},&error);QVERIFY2(store,qPrintable(error));
    auto bytes=capture(dir.path(),true,true);QVERIFY(!bytes.isEmpty());QBuffer input(&bytes);input.open(QIODevice::ReadOnly);OwnedPackageArtifactRef ref;
    QVERIFY2(store->upload(u"human-a",input,authorized(),&ref,&error),qPrintable(error));PackageImportPreflightReport before;QVERIFY2(store->preflight(ref,CipherKey,authorized(),&before,&error),qPrintable(error));
    PackageRecoverySourceAnalysis a;QVERIFY2(store->analyseRecoverySource(ref,CipherKey,authorized(),{},&a,&error),qPrintable(error));
    QCOMPARE(a.preflight.manifestSha256,before.manifestSha256);QCOMPARE(a.preflight.validationReportSha256,before.validationReportSha256);QCOMPARE(a.preflight.stagingReportSha256,before.stagingReportSha256);QVERIFY(!a.preflight.commitEligible);
    QCOMPARE(a.catalog.externalSecretRefs,QStringList{"identity.password.pepper.v1"});QVERIFY(a.catalog.configurationReferencesVerified);QCOMPARE(a.preflight.artifact.encryptedSha256,ref.encryptedSha256);
    auto denied=authorized();denied.authorize=[](QString*){return false;};QVERIFY(!store->analyseRecoverySource(ref,CipherKey,denied,{},&a,&error));QVERIFY(a.catalog.entities.isEmpty());
    const auto missing=capture(dir.path(),true,false);QVERIFY(!missing.isEmpty());QVERIFY(!build(missing,CipherKey,&a.catalog,&error));QCOMPARE(error,QStringLiteral("STAGING_SECRET_REFERENCE_UNDECLARED"));QVERIFY(a.catalog.entities.isEmpty());
}
void TestPackageRecoverySourceCatalog::allProductionParticipantsStrictlyRejectMalformedPayload(){
    for(const auto &d:productionPackageParticipantDescriptors()){
        PackageRecoveryCatalogProjector p(registry());QString error;QVERIFY2(!p.appendValidatedRecord(d.participantId,QByteArray("{}"),&error),qPrintable(d.participantId));QCOMPARE(error,QStringLiteral("RECOVERY_TYPED_RECORD_INVALID"));
        PackageRecoveryCatalog c;QVERIFY(!p.finish(31,false,&c));QVERIFY(c.entities.isEmpty());
    }
}
void TestPackageRecoverySourceCatalog::keyViewsCanAliasClearedOutputs(){
    QTemporaryDir dir;QVERIFY(dir.isValid());const auto bytes=capture(dir.path());QVERIFY(!bytes.isEmpty());QString error;
    const auto path=QDir(dir.path()).filePath("capture-0-1-31");PackageManifest manifest;
    manifest.identitySnapshot.contentSha256=CipherKey;manifest.identitySnapshot.contentSha256.detach();
    QVERIFY2(EncryptedPackageCaptureVerifier::verify(path,QByteArrayView(manifest.identitySnapshot.contentSha256),registry(),&manifest,{},&error),qPrintable(error));
    manifest.identitySnapshot.contentSha256=CipherKey;manifest.identitySnapshot.contentSha256.detach();QBuffer source;source.setData(bytes);source.open(QIODevice::ReadOnly);int visits=0;
    QVERIFY2(EncryptedPackageCaptureVerifier::visitAuthenticated(source,QByteArrayView(manifest.identitySnapshot.contentSha256),registry(),[&](QStringView,QByteArrayView,QString*){++visits;return true;},&manifest,authorized(),{},&error),qPrintable(error));QCOMPARE(visits,1);
    PackageRecoveryCatalog catalog;catalog.catalogSha256=CipherKey;catalog.catalogSha256.detach();source.seek(0);auto control=authorized();control.expectedEncryptedSha256=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
    QVERIFY2(PackageRecoverySourceCatalogBuilder::build(source,QByteArrayView(catalog.catalogSha256),registry(),control,{},{},&manifest,&catalog,&error),qPrintable(error));QVERIFY(validatePackageRecoveryCatalog(catalog));
    auto store=PackageImportStaging::open(QDir(dir.path()).filePath("owned"),registry(),{},&error);QVERIFY(store);source.seek(0);OwnedPackageArtifactRef ref;QVERIFY(store->upload(u"human-a",source,authorized(),&ref,&error));
    PackageImportPreflightReport report;report.validationReportSha256=CipherKey;report.validationReportSha256.detach();
    QVERIFY2(store->preflight(ref,QByteArrayView(report.validationReportSha256),authorized(),&report,&error),qPrintable(error));
    PackageRecoverySourceAnalysis analysis;analysis.preflight.validationReportSha256=CipherKey;analysis.preflight.validationReportSha256.detach();
    QVERIFY2(store->analyseRecoverySource(ref,QByteArrayView(analysis.preflight.validationReportSha256),authorized(),{},&analysis,&error),qPrintable(error));QVERIFY(validatePackageRecoveryCatalog(analysis.catalog));
    analysis.preflight.validationReportSha256=QByteArray(33,'z');analysis.preflight.validationReportSha256.detach();
    QVERIFY(!store->analyseRecoverySource(ref,QByteArrayView(analysis.preflight.validationReportSha256),authorized(),{},&analysis,&error));QVERIFY(analysis.catalog.entities.isEmpty());QCOMPARE(error,QStringLiteral("CAPTURE_KEY_OR_LIMITS_INVALID"));
}
void TestPackageRecoverySourceCatalog::historicalMissingScopeRequiresReviewButExistingMismatchRejects(){
    QString error;PackageRecoveryCatalog c;PackageRecoveryCatalogProjector historical(registry());
    auto sample=historyAt(1);sample.identity.configRevision="removed-revision";
    QVERIFY(historical.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample)));
    QVERIFY2(historical.finish(31,true,&c,&error),qPrintable(error));QVERIFY(c.entities.isEmpty());QVERIFY(c.unresolvedChecks.contains("HISTORICAL_PROVENANCE_REVIEW_REQUIRED"));
    for(const auto &r:c.references)if(r.referenceKind!=PackageRecoveryReferenceKind::ExternalTrust)QCOMPARE(r.referenceKind,PackageRecoveryReferenceKind::HistoricalProvenance);
    PackageRecoveryCatalogProjector mismatch(registry());QVERIFY(append(mismatch,configuration()));sample=historyAt(1);sample.identity.nodeId="wrong-node";
    QVERIFY(mismatch.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample)));QVERIFY(!mismatch.finish(31,true,&c,&error));QCOMPARE(error,QStringLiteral("RECOVERY_BINDING_RELATION_INVALID"));
    PackageRecoveryCatalogProjector raw(registry());QVERIFY(raw.appendValidatedRecord(u"project.metadata",projectRecord()));auto event=eventAt(1);event["effectiveConfigRevision"]="removed-revision";
    QVERIFY(raw.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{event}})));
    QVERIFY(raw.appendValidatedRecord(u"event.inputStreamCheckpoints",EventInputStreamPackageCodec::encode({"project-a","node-a","stream-a",2,"checkpoint-a"})));
    QVERIFY2(raw.finish(31,true,&c,&error),qPrintable(error));QCOMPARE(c.streams.size(),qsizetype(2));QVERIFY(c.unresolvedChecks.contains("HISTORICAL_PROVENANCE_REVIEW_REQUIRED"));
}
void TestPackageRecoverySourceCatalog::conflictingRequiredFingerprintsNeverOverwriteEarlierEvidence(){
    alarm::AlarmRule rule;rule.projectId="project-a";rule.nodeId="node-a";rule.configRevision="revision-a";rule.ruleId="rule-a";rule.ruleVersion="v1";rule.pointId="point-a";rule.bindingId="binding-a";rule.channelId="channel-a";
    alarm::AlarmRecoveryAnchorRecord anchor;anchor.ordinal=1;auto &a=anchor.anchor;a.anchorId="anchor-a";a.identity={"project-a","node-a","instance-a","revision-a","point-stream"};
    a.sessionEpoch=9;a.snapshotId="snapshot-a";a.pointNextSequence=5;a.chunksSha256=QByteArray(32,'a');a.eventStreamId="event-stream";a.eventReplayFrom=1;a.eventNextSequence=3;a.captureId="capture-a";
    auto &image=anchor.snapshot;image.identity={"project-a","node-a","instance-a","revision-a","point-stream"};image.sessionEpoch=9;image.snapshotId="snapshot-a";image.nextSequence=5;image.availability=realtime::PartitionAvailability::Current;
    auto point=historyAt(4).point;image.points.insert(point.pointId,point);image.sourceGenerations.insert(point.bindingId,point.sourceGeneration);anchor.rules={rule};
    const auto first=AlarmRecoveryAnchorPackageCodec::encode(anchor);QVERIFY(!first.isEmpty());
    auto same=anchor;same.ordinal=2;same.anchor.anchorId="anchor-b";const auto identical=AlarmRecoveryAnchorPackageCodec::encode(same);QVERIFY(!identical.isEmpty());
    PackageRecoveryCatalogProjector accepted(registry());QString error;QVERIFY(append(accepted,configuration()));QVERIFY(accepted.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({rule,true,3})));
    QVERIFY2(accepted.appendValidatedRecord(u"alarm.recoveryAnchors",first,&error),qPrintable(error));QVERIFY2(accepted.appendValidatedRecord(u"alarm.recoveryAnchors",identical,&error),qPrintable(error));
    PackageRecoveryCatalog catalog;QVERIFY2(accepted.finish(31,true,&catalog,&error),qPrintable(error));
    // Both anchors are independently codec-valid. A changed rule expectation
    // for the same immutable project/revision/rule key must fail immediately.
    same.rules[0].activationDelayMillis=1;const auto conflicting=AlarmRecoveryAnchorPackageCodec::encode(same);QVERIFY(!conflicting.isEmpty());
    PackageRecoveryCatalogProjector rejected(registry());QVERIFY(rejected.appendValidatedRecord(u"alarm.recoveryAnchors",first));
    QVERIFY(!rejected.appendValidatedRecord(u"alarm.recoveryAnchors",conflicting,&error));QCOMPARE(error,QStringLiteral("RECOVERY_RULE_FINGERPRINT_MISMATCH"));
    QVERIFY(!rejected.finish(31,true,&catalog));QVERIFY(catalog.entities.isEmpty());
}
QTEST_MAIN(TestPackageRecoverySourceCatalog)
#include "test_package_recovery_source_catalog.moc"
