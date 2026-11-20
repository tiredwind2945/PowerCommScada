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
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include "powercommscada/project/RetentionTaskPackageCodec.h"
#include "powercommscada/project/PublicationTaskPackageCodec.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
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
alarm::AlarmRecoveryAnchorRecord anchorRecord(){
    alarm::AlarmRecoveryAnchorRecord record;record.ordinal=11;auto &a=record.anchor;
    a.anchorId="anchor-a";a.identity={"project-a","node-a","instance-a","revision-a","point-stream"};
    a.sessionEpoch=9;a.snapshotId="snapshot-a";a.pointNextSequence=5;a.chunksSha256=QByteArray(32,'a');
    a.eventStreamId="stream-a";a.eventReplayFrom=1;a.eventNextSequence=3;a.captureId="capture-a";
    auto &image=record.snapshot;image.identity=historyAt(4).identity;image.sessionEpoch=9;
    image.snapshotId=a.snapshotId;image.nextSequence=5;image.availability=realtime::PartitionAvailability::Current;
    auto point=historyAt(4).point;point.sourceTime->instant={-1,123456789};point.sourceTime->precision=realtime::TimePrecision::Nanosecond;
    point.quality.raw=realtime::RawQuality{"iec104",17};point.receivedTime.nanos=987654321;
    image.points.insert(point.pointId,point);image.sourceGenerations.insert(point.bindingId,point.sourceGeneration);
    alarm::AlarmRule rule;rule.projectId="project-a";rule.nodeId="node-a";rule.configRevision="revision-a";
    rule.ruleId="rule-a";rule.ruleVersion="v1";rule.pointId="point-a";rule.bindingId="binding-a";rule.channelId="channel-a";
    record.rules={rule};return record;
}
alarm::AlarmRecoveryCheckpointRecord checkpointFor(const alarm::AlarmRecoveryAnchorRecord &record,bool acknowledged=false){
    const auto &a=record.anchor;alarm::AlarmStateMachine machine(record.rules[0]);
    if(!machine.commit(machine.prepareBoundary({record.snapshot.identity,4,"boundary-input",alarm::AlarmInputOrigin::Live,record.snapshot.points.value("point-a")})))return {};
    if(acknowledged&&!machine.commit(machine.prepareAcknowledgement({machine.state().occurrenceId,"operator-a","ack-a",{200,1}})))return {};
    alarm::AlarmRuntimeRecord runtime{machine.rule(),machine.state(),machine.checkpoint()};
    return {record.ordinal,alarm::alarmRecoveryCheckpointId(a,runtime),a,{300,2},runtime};
}
QByteArray capture(const QString&directory,bool account=false,bool declarePepper=true,quint32 version=31){
    auto r=registry();
    {PackageParticipantRegistry old;for(const auto &d:r.descriptors())if(d.introducedSourceSchemaVersion<=version)old.add(d);r=old;}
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
    void coverageCheckpointIncludesUnobservedReferences();
    void typedConfigurationClosureAndHashOnlyMetadata();
    void conditionalAlarmReferencesMustClose();
    void crossPointProofBindsSourceDefinitions();
    void pinnedTemplatesAddRequiredLocalSlotReferences();
    void auxiliaryMonitoringAddsTypedRequiredReferences();
    void sourceMissingReferencesRejectButTargetInventoryPreservesDraft();
    void duplicateEntityAndPhysicalRevisionNumberReject();
    void disabledReferencesRemainExplicitHistoricalReview();
    void actualConsumerCursorAndSourceSequenceWatermark();
    void retainedRawPrefixUsesFullBaselineAndExactLeafJoin();
    void historyRowsDoNotGrowEntityIndexAndQuotasReject();
    void completeAuthenticationPrecedesAnySourceProjection();
    void stageAnalysisRetainsImmutableReportsAndPepperClosure();
    void allProductionParticipantsStrictlyRejectMalformedPayload();
    void keyViewsCanAliasClearedOutputs();
    void historicalMissingScopeRequiresReviewButExistingMismatchRejects();
    void conflictingRequiredFingerprintsNeverOverwriteEarlierEvidence();
    void eventHistoryMustMatchExactRawInputInEitherOrder();
    void alarmRecoveryRecordsRetainExactInputAndUniqueIdentity();
    void rawEventIdentityAndPointStreamSqlKeysAreUnique();
    void checkpointsBindActualAnchorOrdinalHeaderRuleAndPoint();
    void checkpointSqlUniquenessPreservesPendingAndAcknowledgedEvidence();
    void transientRelationIndexIsBoundedAndFailureReturnsNoCatalog();
    void publicationBundleBindingRequiresMatchingTask();
};
void TestPackageRecoverySourceCatalog::publicationBundleBindingRequiresMatchingTask(){
    PublicationTask task;task.publicationId="publication-a";task.projectId="project-a";task.revisionId="revision-a";task.nodeId="node-a";task.initiatedBy="user-a";
    task.sourceRowVersion=2;task.artifactRowVersion=1;task.modelSha256=QByteArray(64,'a');task.createdAtUtc=task.updatedAtUtc=Now;task.artifactFormat="bundle_v1";
    const auto taskBytes=PublicationTaskPackageCodec::encode(task);QVERIFY(!taskBytes.isEmpty());
    PublicationBundleBindingRecord binding{"publication-a","project-a","revision-a","node-a",QByteArray(64,'a'),QByteArray(64,'b')};
    const auto bindingBytes=RuntimeBundlePackageCodec::encodeBinding(binding);std::optional<PublicationBundleBindingRecord> restored;
    QVERIFY(RuntimeBundlePackageCodec::decodeBinding(bindingBytes,&restored,ProjectPackageImportMode::BackupRestore));QVERIFY(restored);QCOMPARE(restored->manifestSha256,binding.manifestSha256);
    QVERIFY(RuntimeBundlePackageCodec::decodeBinding(bindingBytes,&restored,ProjectPackageImportMode::Clone));QVERIFY(!restored);
    for(int variant=0;variant<3;++variant){
        PackageRecoveryCatalogProjector projector(registry());QString error;QVERIFY(append(projector,configuration()));
        QVERIFY2(projector.appendValidatedRecord(u"project.publicationTasks",taskBytes,&error),qPrintable(error));
        if(variant!=1){auto record=binding;if(variant==2)record.manifestSha256=QByteArray(64,'c');
            QVERIFY2(projector.appendValidatedRecord(u"project.publicationBundleBindings",RuntimeBundlePackageCodec::encodeBinding(record),&error),qPrintable(error));}
        PackageRecoveryCatalog catalog;
        if(variant==0)QVERIFY2(projector.finish(50,true,&catalog,&error),qPrintable(error));
        else QVERIFY(!projector.finish(50,true,&catalog,&error));
    }
}
void TestPackageRecoverySourceCatalog::retainedRawPrefixUsesFullBaselineAndExactLeafJoin(){
    using R=history::RetentionTaskRecord;const history::RetentionTarget target{"eventInputs","project-a",{},"node-a","stream-a"};const auto key=history::retentionTargetKey(target);const auto raw=QJsonDocument(eventAt(1)).toJson(QJsonDocument::Compact);const auto sha=[](const QByteArray &v){return QString::fromLatin1(QCryptographicHash::hash(v,QCryptographicHash::Sha256).toHex());};
    event::EventConsumerPage page{{{"project-a","node-a","stream-a"},"alarm-events-v1",1,0,{}},QJsonArray{eventAt(1)}};const auto recovered=alarm::AlarmEventRecovery::prepare(page,[](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(std::nullopt);},{500,0});QVERIFY(recovered);
    const auto historyState=QJsonDocument(QJsonObject{{"schemaVersion",1},{"points",QJsonArray{eventAt(1)}}}).toJson(QJsonDocument::Compact);history::RetentionDependencySnapshot dependencies;dependencies.sourceRetainedFrom=1;dependencies.sourceNextSequence=3;dependencies.complete=true;dependencies.consumers={{"history-events-v1",2,1,historyState,sha(historyState)},{"alarm-events-v1",2,1,recovered.value().stateBytes,sha(recovered.value().stateBytes)}};
    auto dependency=history::retentionDependencyJson(dependencies,true);dependency.remove("proofSha256");dependencies.proofSha256=sha(QJsonDocument(dependency).toJson(QJsonDocument::Compact));
    QJsonObject leaf{{"sequence","1"},{"recordSha256",sha(raw)},{"recordBytes",QString::number(raw.size())},{"position",QJsonObject{{"eventId",eventAt(1)["eventId"]},{"eventKind",eventAt(1)["eventKind"]},{"configRevision","revision-a"},{"pointId","point-a"},{"bindingId","binding-a"},{"channelId","channel-a"}}},{"payloadDeleted",true}};const auto leafBytes=QJsonDocument(leaf).toJson(QJsonDocument::Compact);const auto prefixSha=sha(QByteArray::number(leafBytes.size())+":"+leafBytes);const auto stamp=Now.toString(Qt::ISODateWithMs);
    R baseline{"rawBaseline",key,target,2,{{"previousRetainedFrom","1"},{"retainedFrom","2"},{"sourceNextSequence","3"},{"prefixSha256",prefixSha},{"previousBaselineSha256",""},{"lastRecordBase64",QString::fromLatin1(raw.toBase64())},{"lastRecordSha256",sha(raw)},{"consumers",history::retentionDependencyJson(dependencies,true)["consumers"]},{"fixedIntervals",QJsonArray{}},{"baselineEvidence",QJsonObject{}},{"dependencySha256",dependencies.proofSha256},{"taskId","retained-task"},{"chunkId","retained-chunk"}}};auto archive=baseline;archive.recordType="rawBaselineArchive";archive.recordId="retained-chunk";
    R head{"rawHead",key,target,2,{{"retainedFrom","2"},{"sourceNextSequence","3"},{"baselineSha256",sha(history::encodeRetentionTaskRecord(baseline))},{"lastTaskId","retained-task"},{"lastChunkId","retained-chunk"}}};
    R task{"task","retained-task",target,3,{{"state","completed"},{"actorId","retention-admin"},{"sessionId","10000000-0000-4000-8000-000000000045"},{"authzVersion","1"},{"policyVersion","2"},{"cutoff",stamp},{"createdAt",stamp},{"expiresAt",Now.addDays(1).toString(Qt::ISODateWithMs)},{"nextEligibleAt",stamp},{"sourceCeiling","3"},{"chunkOrdinal","1"},{"committedRows","1"},{"committedBytes",QString::number(raw.size())},{"activeChunkId",""},{"lastChunkId","retained-chunk"},{"blockedReason",""}}};
    R chunk{"chunk","retained-chunk",target,2,{{"taskId","retained-task"},{"ordinal","1"},{"state","committed"},{"from","1"},{"through","2"},{"headVersion","1"},{"candidateCount","1"},{"candidateBytes",QString::number(raw.size())},{"candidateSha256",prefixSha},{"dependencySha256",dependencies.proofSha256},{"commitDependencySha256",dependencies.proofSha256},{"preparedAt",stamp},{"committedAt",stamp}}};leaf["taskId"]="retained-task";leaf["chunkId"]="retained-chunk";R evidence{"evidence","retained-leaf",target,1,leaf};
    for(int variant=0;variant<4;++variant){PackageRecoveryCatalogProjector projector(registry());QString error;QVERIFY(append(projector,configuration()));
        for(const auto &r:{head,baseline,archive,task,chunk,evidence}){if(variant==1&&r.recordType==u"evidence")continue;const auto bytes=RetentionTaskPackageCodec::encode(r);QVERIFY2(!bytes.isEmpty(),qPrintable(r.recordType));QVERIFY2(projector.appendValidatedRecord(u"history.retentionTasks",bytes,&error),qPrintable(error));}
        QVERIFY(projector.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(2)}})));
        QVERIFY(projector.appendValidatedRecord(u"event.inputStreamCheckpoints",EventInputStreamPackageCodec::encode({"project-a","node-a","stream-a",3,"checkpoint-a",2})));
        QVERIFY(projector.appendValidatedRecord(u"event.consumerCheckpoints",EventConsumerCheckpointPackageCodec::encode({{"project-a","node-a","stream-a"},"history-events-v1",2,1,historyState,quint64(variant==2?1:2)})));
        auto archivedEvent=eventAt(1);if(variant==3)archivedEvent["value"]=QJsonObject{{"kind","singlePoint"},{"value",false}};
        const bool archivedAppended=projector.appendValidatedRecord(u"history.eventSamples",EventHistorySamplePackageCodec::encode({{"project-a","node-a","stream-a"},archivedEvent}),&error);
        PackageRecoveryCatalog catalog;if(variant==3){QVERIFY(!archivedAppended||!projector.finish(45,true,&catalog,&error));continue;}QVERIFY2(archivedAppended,qPrintable(error));if(variant)QVERIFY2(!projector.finish(45,true,&catalog,&error),qPrintable(error));else{QVERIFY2(projector.finish(45,true,&catalog,&error),qPrintable(error));QVERIFY(catalog.unresolvedChecks.contains("RETAINED_LEAVES_ARE_ARCHIVAL_NOT_REPLAY_INPUT"));}
    }
}

void TestPackageRecoverySourceCatalog::crossPointProofBindsSourceDefinitions(){
    auto anchor=anchorRecord();auto a=anchor.rules[0],b=a;b.ruleId="rule-b";b.pointId="point-b";b.bindingId="binding-b";
    auto combined=a;combined.ruleId="combined";combined.kind=alarm::AlarmConditionKind::CrossPoint;combined.severity="warning";
    combined.inputs={{a.ruleId,a.pointId,a.bindingId,a.channelId},{b.ruleId,b.pointId,b.bindingId,b.channelId}};
    alarm::AlarmStateMachine first(a),second(b),target(combined);auto original=anchor.snapshot.points.value("point-a");auto other=original;other.pointId=b.pointId;other.bindingId=b.bindingId;
    QVERIFY(first.commit(first.prepareBoundary({anchor.snapshot.identity,4,"first-boundary",alarm::AlarmInputOrigin::Live,original})));
    QVERIFY(second.commit(second.prepareBoundary({anchor.snapshot.identity,4,"second-boundary",alarm::AlarmInputOrigin::Live,other})));
    alarm::AlarmCompositeEvidence proof{b.ruleId,{{a,first.checkpoint()},{b,second.checkpoint()}}};QVERIFY(target.commit(target.prepareComposite(proof,anchor.snapshot.identity,4,{300,0},true)));
    LogicalPoint point;point.projectId="project-a";point.revisionId="revision-a";point.pointId=b.pointId;point.name="condition";point.type=LogicalPointType::SinglePoint;point.iec104Inputs.append({b.bindingId,"channel-a",2,30,true});point.rowVersion=1;point.createdAtUtc=point.updatedAtUtc=Now;
    for(const bool changed:{false,true}){
        PackageRecoveryCatalogProjector projector(registry());QVERIFY(append(projector,configuration()));QVERIFY(projector.appendValidatedRecord(u"project.logicalPoints",LogicalPointPackageCodec::encode(point)));
        auto definition=b;if(changed)definition.booleanValue=false;
        for(const auto &r:{a,definition,combined})QVERIFY(projector.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({r})));
        QString error;QVERIFY2(projector.appendValidatedRecord(u"alarm.runtimeStates",AlarmRuntimePackageCodec::encodeState({combined,target.state(),target.checkpoint()}),&error),qPrintable(error));
        PackageRecoveryCatalog catalog;
        if(changed)QVERIFY(!projector.finish(35,true,&catalog,&error));else QVERIFY2(projector.finish(35,true,&catalog,&error),qPrintable(error));
    }
}
void TestPackageRecoverySourceCatalog::conditionalAlarmReferencesMustClose(){
    auto source=anchorRecord().rules[0];source.ruleId="condition";source.pointId="point-b";source.bindingId="binding-b";
    auto target=anchorRecord().rules[0];target.severity="warning";
    target.inhibition=alarm::AlarmInhibition{source.ruleId,source.pointId,source.bindingId,source.channelId};
    LogicalPoint point;point.projectId="project-a";point.revisionId="revision-a";point.pointId=source.pointId;point.name="condition";
    point.type=LogicalPointType::SinglePoint;point.iec104Inputs.append({source.bindingId,"channel-a",2,30,true});point.rowVersion=1;point.createdAtUtc=point.updatedAtUtc=Now;
    for(const bool includeSource:{false,true}){
        PackageRecoveryCatalogProjector projector(registry());QVERIFY(append(projector,configuration()));
        QVERIFY(projector.appendValidatedRecord(u"project.logicalPoints",LogicalPointPackageCodec::encode(point)));
        QVERIFY(projector.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({target})));
        if(includeSource)QVERIFY(projector.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({source})));
        PackageRecoveryCatalog catalog;QString error;
        if(!includeSource){QVERIFY(!projector.finish(35,true,&catalog,&error));QVERIFY(catalog.entities.isEmpty());continue;}
        QVERIFY2(projector.finish(35,true,&catalog,&error),qPrintable(error));
        QVERIFY(std::any_of(catalog.references.begin(),catalog.references.end(),[](const auto &ref){return ref.from.kind=="alarm_rule"&&ref.from.localId=="rule-a"&&ref.to.kind=="alarm_rule"&&ref.to.localId=="condition"&&ref.referenceKind==PackageRecoveryReferenceKind::Required;}));
    }
}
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

void TestPackageRecoverySourceCatalog::pinnedTemplatesAddRequiredLocalSlotReferences(){
    equipment::EquipmentDirectory d;d.projectId="project-a";d.stations.append({"station","station","",""});
    equipment::Equipment e;e.equipmentId="water";e.stationId="station";e.name="water";e.category="aux.water.v2";
    e.pointSlots.append({"signal","renamed",{equipment::PointSemantic::SinglePoint},"",true});
    e.pointBindings.append({"water-binding","signal","point-a"});
    e.cardTemplate=equipment::CardTemplateInstance{"water",2,{{"alarm","signal",false}}};d.equipment.append(e);
    equipment::EquipmentDirectoryRecord record;record.projectId=d.projectId;record.revisionId="revision-a";record.rowVersion=1;
    record.directoryJson=equipment::encodeEquipmentDirectory(d);
    const auto bytes=EquipmentDirectoryPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
    auto records=configuration();records.append({"equipment.directory",bytes});
    QString error;PackageRecoveryCatalogProjector projector(registry());QVERIFY2(append(projector,records,&error),qPrintable(error));
    PackageRecoveryCatalog catalog;QVERIFY2(projector.finish(31,true,&catalog,&error),qPrintable(error));
    QVERIFY(std::any_of(catalog.references.begin(),catalog.references.end(),[](const auto &ref){return ref.from.kind=="equipment"&&ref.from.localId=="water"&&ref.to.kind=="equipment_slot"&&ref.to.localId=="signal"&&ref.referenceKind==PackageRecoveryReferenceKind::Required;}));
    QVERIFY(catalog.configurationReferencesVerified);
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
    // A retained tail may legitimately start above one; only finish knows
    // the source version and its complete prefix proof. Legacy source31 must
    // still reject it, while a missing sequence inside a tail rejects at once.
    QVERIFY(gap.appendValidatedRecord(u"event.inputs",raw,&error));QVERIFY(!gap.finish(31,true,&c,&error));QCOMPARE(error,QStringLiteral("RECOVERY_RETAINED_RAW_TAIL_START_MISMATCH"));
    PackageRecoveryCatalogProjector middleGap(registry());QVERIFY(middleGap.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(1)}}),&error));QVERIFY(!middleGap.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(3)}}),&error));QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_STREAM_GAP"));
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
void TestPackageRecoverySourceCatalog::eventHistoryMustMatchExactRawInputInEitherOrder(){
    const auto encoded=[](const QJsonObject &event,QString stream=QStringLiteral("stream-a")){
        return EventHistorySamplePackageCodec::encode({{"project-a","node-a",stream},event});
    };
    QString error;PackageRecoveryCatalog catalog;
    for(const bool historyFirst:{false,true}){
        PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration()));
        if(historyFirst)QVERIFY(p.appendValidatedRecord(u"history.eventSamples",encoded(eventAt(1))));
        QVERIFY(append(p,eventRecords()));
        if(!historyFirst)QVERIFY(p.appendValidatedRecord(u"history.eventSamples",encoded(eventAt(1))));
        QVERIFY2(p.finish(35,true,&catalog,&error),qPrintable(error));QVERIFY(catalog.configurationReferencesVerified);
    }
    QVector<QJsonObject> mismatches;
    auto changed=eventAt(1);changed["value"]=QJsonObject{{"kind","singlePoint"},{"value",false}};mismatches.append(changed);
    changed=eventAt(1);auto quality=changed["quality"].toObject();quality["test"]=true;changed["quality"]=quality;mismatches.append(changed);
    changed=eventAt(1);quality=changed["quality"].toObject();quality["raw"]=QJsonObject{{"protocol","iec104"},{"bits","16"}};changed["quality"]=quality;mismatches.append(changed);
    changed=eventAt(1);auto time=changed["sourceTime"].toObject();time["trust"]="trusted";changed["sourceTime"]=time;mismatches.append(changed);
    changed=eventAt(1);time=changed["receivedTime"].toObject();time["nanos"]=140000001;changed["receivedTime"]=time;mismatches.append(changed);
    changed=eventAt(1);changed["sourceGeneration"]="4";mismatches.append(changed);
    changed=eventAt(1);changed["eventId"]="other-event";mismatches.append(changed);
    changed=eventAt(1);changed["effectiveConfigRevision"]="historical-revision";mismatches.append(changed);
    for(const auto &event:mismatches){
        const auto bytes=encoded(event);QVERIFY(!bytes.isEmpty());PackageRecoveryCatalogProjector p(registry());
        QVERIFY(append(p,configuration()));QVERIFY(append(p,eventRecords()));
        QVERIFY2(p.appendValidatedRecord(u"history.eventSamples",bytes,&error),qPrintable(error));
        QVERIFY(!p.finish(35,true,&catalog,&error));QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH"));QVERIFY(catalog.catalogSha256.isEmpty());
    }
    for(const QString stream:{QStringLiteral("stream-a"),QStringLiteral("other-stream")}){
        PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration()));
        if(stream==u"other-stream")QVERIFY(append(p,eventRecords()));
        QVERIFY(p.appendValidatedRecord(u"history.eventSamples",encoded(eventAt(1),stream)));
        QVERIFY(!p.finish(35,true,&catalog,&error));QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH"));
    }
}
void TestPackageRecoverySourceCatalog::rawEventIdentityAndPointStreamSqlKeysAreUnique(){
    QString error;PackageRecoveryCatalog catalog;
    PackageRecoveryCatalogProjector duplicate(registry());
    QVERIFY(duplicate.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(1)}})));
    QVERIFY(!duplicate.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-b",QJsonArray{eventAt(1)}}),&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_NATURAL_KEY_DUPLICATE"));QVERIFY(!duplicate.finish(35,true,&catalog));
    PackageRecoveryCatalogProjector caseSensitive(registry());
    QVERIFY(caseSensitive.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",QJsonArray{eventAt(1)}})));
    auto changed=eventAt(1);changed["eventId"]="Event-1";
    QVERIFY2(caseSensitive.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-b",QJsonArray{changed}}),&error),qPrintable(error));
    QVERIFY2(caseSensitive.finish(35,false,&catalog,&error),qPrintable(error));
    PackageRecoveryCatalogProjector history(registry());auto sample=historyAt(1);
    QVERIFY(history.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample)));
    sample.point.pointId="different-point";sample.point.bindingId="different-binding";
    QVERIFY(!history.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample),&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_STREAM_SEQUENCE_DUPLICATE_OR_UNORDERED"));
    PackageRecoveryCatalogProjector partitions(registry());sample=historyAt(1);
    QVERIFY(partitions.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample)));
    sample.sessionEpoch++;QVERIFY(partitions.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample)));
    sample.identity.instanceId="instance-b";QVERIFY(partitions.appendValidatedRecord(u"history.samples",HistorySamplePackageCodec::encode(sample)));
    QVERIFY(partitions.finish(35,false,&catalog));QCOMPARE(catalog.streams.size(),qsizetype(3));
}
void TestPackageRecoverySourceCatalog::checkpointsBindActualAnchorOrdinalHeaderRuleAndPoint(){
    QString error;PackageRecoveryCatalog catalog;const auto anchor=anchorRecord();const auto checkpoint=checkpointFor(anchor);
    const auto setup=[&](PackageRecoveryCatalogProjector &p){return append(p,configuration())
        &&p.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({anchor.rules[0],true,3}))
        &&p.appendValidatedRecord(u"alarm.recoveryAnchors",AlarmRecoveryAnchorPackageCodec::encode(anchor));};
    for(const bool checkpointFirst:{false,true}){
        PackageRecoveryCatalogProjector p(registry());
        if(checkpointFirst)QVERIFY(p.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(checkpoint)));
        QVERIFY(setup(p));
        if(!checkpointFirst)QVERIFY(p.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(checkpoint)));
        QVERIFY2(p.finish(35,true,&catalog,&error),qPrintable(error));
    }
    // Both referenced anchors and ordinals exist, but the selected row belongs
    // to a different header. Independent codecs and reference closure accept it.
    auto second=anchor;second.ordinal++;second.anchor.anchorId="anchor-b";
    auto wrong=checkpoint;wrong.anchorOrdinal=second.ordinal;
    PackageRecoveryCatalogProjector wrongOrdinal(registry());QVERIFY(setup(wrongOrdinal));
    QVERIFY(wrongOrdinal.appendValidatedRecord(u"alarm.recoveryAnchors",AlarmRecoveryAnchorPackageCodec::encode(second)));
    QVERIFY(wrongOrdinal.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(wrong)));
    QVERIFY(!wrongOrdinal.finish(35,true,&catalog,&error));QCOMPARE(error,QStringLiteral("RECOVERY_CHECKPOINT_ANCHOR_MISMATCH"));
    for(int field=0;field<8;++field){
        auto altered=anchor;
        if(field==0)altered.anchor.captureId="different-capture";
        if(field==1)altered.anchor.chunksSha256=QByteArray(32,'b');
        if(field==2)altered.snapshot.points["point-a"].quality.raw->bits++;
        if(field==3)altered.snapshot.points["point-a"].sourceTime->trusted=true;
        if(field==4)altered.snapshot.points["point-a"].receivedTime.nanos++;
        if(field==5)altered.snapshot.points["point-a"].sourceGeneration++;
        if(field==6)altered.snapshot.points["point-a"].value=false;
        if(field==7)altered.snapshot.points["point-a"].sourceTime->instant.nanos++;
        const auto bytes=AlarmRecoveryCheckpointPackageCodec::encode(checkpointFor(altered));QVERIFY(!bytes.isEmpty());
        PackageRecoveryCatalogProjector p(registry());QVERIFY(setup(p));QVERIFY(p.appendValidatedRecord(u"alarm.recoveryCheckpoints",bytes));
        QVERIFY(!p.finish(35,true,&catalog,&error));
        QCOMPARE(error,field<2?QStringLiteral("RECOVERY_CHECKPOINT_ANCHOR_MISMATCH"):QStringLiteral("RECOVERY_CHECKPOINT_POINT_OR_RULE_MISMATCH"));
        QVERIFY(catalog.entities.isEmpty());
    }
    auto missingRule=anchor;missingRule.rules.clear();QVERIFY(!AlarmRecoveryAnchorPackageCodec::encode(missingRule).isEmpty());
    PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration()));
    QVERIFY(p.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({anchor.rules[0],true,3})));
    QVERIFY(p.appendValidatedRecord(u"alarm.recoveryAnchors",AlarmRecoveryAnchorPackageCodec::encode(missingRule)));
    QVERIFY(p.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(checkpoint)));
    QVERIFY(!p.finish(35,true,&catalog,&error));QCOMPARE(error,QStringLiteral("RECOVERY_CHECKPOINT_POINT_OR_RULE_MISMATCH"));
}
void TestPackageRecoverySourceCatalog::checkpointSqlUniquenessPreservesPendingAndAcknowledgedEvidence(){
    QString error;PackageRecoveryCatalog catalog;
    for(const bool pending:{false,true}){
        auto anchor=anchorRecord();if(pending)anchor.rules[0].activationDelayMillis=500;
        const auto checkpoint=checkpointFor(anchor,!pending);QVERIFY(checkpoint.runtime.state.synchronized);
        if(pending)QVERIFY(checkpoint.runtime.state.pendingActive);else QVERIFY(checkpoint.runtime.state.acknowledged);
        PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration()));
        QVERIFY(p.appendValidatedRecord(u"alarm.rules",AlarmRulePackageCodec::encode({anchor.rules[0],true,3})));
        QVERIFY(p.appendValidatedRecord(u"alarm.recoveryAnchors",AlarmRecoveryAnchorPackageCodec::encode(anchor)));
        QVERIFY(p.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(checkpoint)));
        QVERIFY2(p.finish(35,true,&catalog,&error),qPrintable(error));
    }
    const auto anchor=anchorRecord();const auto unack=checkpointFor(anchor),ack=checkpointFor(anchor,true);
    QVERIFY(unack.checkpointId!=ack.checkpointId);PackageRecoveryCatalogProjector p(registry());
    QVERIFY(p.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(unack)));
    QVERIFY(!p.appendValidatedRecord(u"alarm.recoveryCheckpoints",AlarmRecoveryCheckpointPackageCodec::encode(ack),&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_NATURAL_KEY_DUPLICATE"));QVERIFY(!p.finish(35,true,&catalog));
}
void TestPackageRecoverySourceCatalog::transientRelationIndexIsBoundedAndFailureReturnsNoCatalog(){
    PackageRecoveryCatalogLimits limits;limits.maximumDistinctReferences=8;PackageRecoveryCatalogProjector p(registry(),limits);
    QJsonArray events;for(quint64 i=1;i<=5;++i)events.append(eventAt(i));QString error;
    QVERIFY(!p.appendValidatedRecord(u"event.inputs",EventInputPackageCodec::encode({"project-a","node-a","stream-a",events}),&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_RELATION_LIMIT"));PackageRecoveryCatalog catalog;
    QVERIFY(!p.finish(35,true,&catalog));QVERIFY(catalog.entities.isEmpty());QVERIFY(catalog.participants.isEmpty());QVERIFY(catalog.catalogSha256.isEmpty());
}
void TestPackageRecoverySourceCatalog::alarmRecoveryRecordsRetainExactInputAndUniqueIdentity(){
    const auto make=[](const QJsonObject &input){
        event::EventConsumerPage page{{{"project-a","node-a","stream-a"},alarm::AlarmEventRecovery::consumerId(),1,0,{}},QJsonArray{input}};
        const auto recovered=alarm::AlarmEventRecovery::prepare(page,[](QStringView,QStringView,QStringView){
            return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(std::nullopt);
        },{500,123});
        if(!recovered||recovered.value().records.size()!=1)return alarm::AlarmRecoveryStoredRecord{};
        return alarm::AlarmRecoveryStoredRecord{1,recovered.value().records[0]};
    };
    QString error;PackageRecoveryCatalog catalog;const auto original=make(eventAt(1));
    const auto bytes=AlarmRecoveryPackageCodec::encode(original);QVERIFY(!bytes.isEmpty());
    QCOMPARE(original.record.gapCode,std::optional{alarm::AlarmRecoveryGapCode::RuleVersionMissing});QVERIFY(!original.record.complete);
    for(const bool recoveryFirst:{false,true}){
        PackageRecoveryCatalogProjector p(registry());QVERIFY(append(p,configuration()));
        if(recoveryFirst)QVERIFY(p.appendValidatedRecord(u"alarm.recoveryRecords",bytes));
        QVERIFY(append(p,eventRecords()));
        if(!recoveryFirst)QVERIFY(p.appendValidatedRecord(u"alarm.recoveryRecords",bytes));
        QVERIFY2(p.finish(35,true,&catalog,&error),qPrintable(error));
        QVERIFY(catalog.unresolvedChecks.contains("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN"));
    }
    auto event=eventAt(1);event["value"]=QJsonObject{{"kind","singlePoint"},{"value",false}};
    const auto changed=AlarmRecoveryPackageCodec::encode(make(event));QVERIFY(!changed.isEmpty());
    PackageRecoveryCatalogProjector mismatch(registry());QVERIFY(append(mismatch,configuration()));QVERIFY(append(mismatch,eventRecords()));
    QVERIFY(mismatch.appendValidatedRecord(u"alarm.recoveryRecords",changed));
    QVERIFY(!mismatch.finish(35,true,&catalog,&error));QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH"));
    PackageRecoveryCatalogProjector conflictingConsumers(registry());
    QVERIFY(conflictingConsumers.appendValidatedRecord(u"history.eventSamples",EventHistorySamplePackageCodec::encode({{"project-a","node-a","stream-a"},eventAt(1)})));
    QVERIFY(!conflictingConsumers.appendValidatedRecord(u"alarm.recoveryRecords",changed,&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH"));QVERIFY(!conflictingConsumers.finish(35,true,&catalog));
    PackageRecoveryCatalogProjector duplicate(registry());QVERIFY(duplicate.appendValidatedRecord(u"alarm.recoveryRecords",bytes));
    auto replay=original;replay.ordinal++;replay.record.processedTime.nanos++;
    QVERIFY(!duplicate.appendValidatedRecord(u"alarm.recoveryRecords",AlarmRecoveryPackageCodec::encode(replay),&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_NATURAL_KEY_DUPLICATE"));QVERIFY(!duplicate.finish(35,true,&catalog));
}
void TestPackageRecoverySourceCatalog::coverageCheckpointIncludesUnobservedReferences()
{
    const auto checkpoint = [](QString pointId, bool archive) {
        realtime::PointPartitionSnapshot snapshot;
        snapshot.identity={"project-a","node-a","instance-a","revision-a","stream-a"};
        snapshot.snapshotId="snapshot-a"; snapshot.sessionEpoch=1; snapshot.nextSequence=1;
        const PowerComm::ForwardWire::PointCoverageBinding binding{pointId,"binding-a","channel-a","iec104","singlePoint",30};
        snapshot.coverage=realtime::PointCoverageSnapshot{
            PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-a",u"revision-a",u"node-a",{binding}),
            {{pointId,{binding,realtime::PointAvailability::MissingFirstValue,1}}}};
        if(archive){
            alarm::AlarmRecoveryAnchorRecord record;record.ordinal=1;record.snapshot=snapshot;auto &a=record.anchor;
            a.anchorId="anchor-coverage";a.identity={"project-a","node-a","instance-a","revision-a","stream-a"};
            a.sessionEpoch=1;a.snapshotId="snapshot-a";a.pointNextSequence=1;a.chunksSha256=QByteArray(32,'a');
            a.eventStreamId="event-stream-a";a.eventReplayFrom=a.eventNextSequence=1;a.captureId="capture-a";a.catalogDigest=snapshot.coverage->catalogDigest;
            return AlarmRecoveryAnchorPackageCodec::encode(record);
        }
        realtime::PointCheckpoint record;
        if (!realtime::makePointCheckpoint(snapshot,&record)) return QByteArray{};
        return PointCheckpointPackageCodec::encode(record);
    };
    for(const bool archive:{false,true})for (const bool missingReference : {false,true}) {
        PackageRecoveryCatalogProjector projector(registry()); QString error; PackageRecoveryCatalog catalog;
        QVERIFY(append(projector,configuration(),&error));
        const auto bytes=checkpoint(missingReference?QStringLiteral("unpublished-point"):QStringLiteral("point-a"),archive);
        QVERIFY(!bytes.isEmpty());
        const auto accepted=projector.appendValidatedRecord(archive?u"alarm.recoveryAnchors":u"realtime.pointCheckpoints",bytes,&error);
        const bool complete=accepted&&projector.finish(31,true,&catalog,&error);
        if (missingReference) QVERIFY(!complete);
        else QVERIFY2(complete,qPrintable(error));
    }
}

QTEST_MAIN(TestPackageRecoverySourceCatalog)
#include "test_package_recovery_source_catalog.moc"
