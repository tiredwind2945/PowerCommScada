#include "powercommscada/project/ControlPackageCodec.h"
#include <QJsonDocument>
#include <QTest>

using namespace powercommscada;
namespace {
control::ControlTargetSet sourceSet() {
    control::ControlTarget target;
    target.targetId="open-1"; target.equipmentId="breaker-1"; target.nodeId="node-1";
    target.pointId="point-1"; target.targetBindingId="binding-1"; target.configRevision="revision-1";
    target.sourceGeneration="9007199254740993"; target.enabled=true;
    control::ControlTargetSet set;set.projectId="project-1";set.revisionId="revision-1";
    set.rowVersion=9007199254740993ULL;set.revisionRowVersion=9007199254740995ULL;set.targets={target};set.scenes={{"scene-1","设备场景",true,{{"open-1",{}}}}};return set;
}
control::ControlCommand approved() {
    control::ControlCommand command;command.projectId="project-1";command.commandId="command-1";command.idempotencyKey="key-1";
    command.target=sourceSet().targets.first();command.actor={"operator-1","83111e8b-98f2-4a0f-a3b4-453cb72ab7b2",7};
    command.approver={"operator-2","b6efc105-a340-42df-97b5-ea8f0a5c3fea",9};
    command.createdAtUtc=QDateTime::fromString("2026-10-13T00:00:00.000Z",Qt::ISODateWithMs);
    command.updatedAtUtc=command.approvedAtUtc=command.createdAtUtc.addSecs(1);command.deadlineUtc=command.createdAtUtc.addSecs(120);
    command.status=control::ControlStatus::Ready;command.rowVersion=2;command.requestSha256=control::controlCommandDigest(command);return command;
}
}
class ControlPackageTest final : public QObject {
    Q_OBJECT
private slots:
    void automaticReferenceRewrites();
    void permissiveReferenceRewrite();
    void targetBackupAndSafeImport();
    void cloneAndCorruptionAreAtomic();
    void commandBackupPreservesApprovalButCannotExecute();
    void targetOperationEvidenceCoverageAndDiscard();
};
void ControlPackageTest::automaticReferenceRewrites(){
 auto set=sourceSet();set.targets[0].approvalRequired=false;set.scenes[0].trigger=control::ControlSceneTrigger{"alarmActivated","rules","node-1","point-1","binding-1","alarm",""};
 auto payload=project::ControlTargetPackageCodec::encode(set);QVERIFY(!payload.isEmpty());control::ControlTargetSet restored;
 QVERIFY(project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(control::encodeControlTargetSet(restored),control::encodeControlTargetSet(set));
 project::ReferenceRewriteMap map;map.add(u"project",u"project-1",u"copy");map.add(u"projectRevision",u"revision-1",u"copy-r");map.add(u"controlTarget",u"open-1",u"copy-t");map.add(u"equipment",u"breaker-1",u"copy-e");map.add(u"logicalPoint",u"point-1",u"copy-p");map.add(u"sourceBinding",u"binding-1",u"copy-b");
 QVERIFY(!project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,map,&restored));map.add(u"systemSubject",u"rules",u"copy-s");map.add(u"alarmRule",u"alarm",u"copy-a");
 QVERIFY(project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,map,&restored));
 QVERIFY(!restored.scenes[0].enabled);QCOMPARE(restored.scenes[0].trigger->systemId,QStringLiteral("copy-s"));QCOMPARE(restored.scenes[0].trigger->ruleId,QStringLiteral("copy-a"));QVERIFY(restored.scenes[0].trigger->nodeId.isEmpty());
}
void ControlPackageTest::targetBackupAndSafeImport() {
    const auto set=sourceSet();const auto payload=project::ControlTargetPackageCodec::encode(set);QVERIFY(!payload.isEmpty());
    control::ControlTargetSet restored;QString error;
    QVERIFY2(project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
    QCOMPARE(control::encodeControlTargetSet(restored),control::encodeControlTargetSet(set));
    QVERIFY(project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::ProjectImport,{},&restored));
    QVERIFY(!restored.scenes.first().enabled);QCOMPARE(restored.scenes.first().steps.first().targetId,QStringLiteral("open-1"));
    QCOMPARE(restored.rowVersion,quint64(1));QVERIFY(!restored.targets.first().enabled);QVERIFY(restored.targets.first().nodeId.isEmpty());
    QCOMPARE(restored.targets.first().sourceGeneration,QStringLiteral("9007199254740993"));
    QVERIFY(project::ControlTargetPackageCodec::encode(set,project::PackageCoverage::SanitizedTemplate).isEmpty());
}
void ControlPackageTest::cloneAndCorruptionAreAtomic() {
    const auto payload=project::ControlTargetPackageCodec::encode(sourceSet());
    project::ReferenceRewriteMap rewrites;
    rewrites.add(u"project",u"project-1",u"project-copy");rewrites.add(u"projectRevision",u"revision-1",u"revision-copy");
    rewrites.add(u"controlTarget",u"open-1",u"open-copy");rewrites.add(u"equipment",u"breaker-1",u"breaker-copy");
    rewrites.add(u"logicalPoint",u"point-1",u"point-copy");
    control::ControlTargetSet result=sourceSet();const auto original=control::encodeControlTargetSet(result);
    QVERIFY(!project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,rewrites,&result));
    QCOMPARE(control::encodeControlTargetSet(result),original);
    rewrites.add(u"sourceBinding",u"binding-1",u"binding-copy");
    QVERIFY(project::ControlTargetPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,rewrites,&result));
    QVERIFY(!result.scenes.first().enabled);QCOMPARE(result.scenes.first().steps.first().targetId,QStringLiteral("open-copy"));
    QCOMPARE(result.projectId,QStringLiteral("project-copy"));QCOMPARE(result.revisionId,QStringLiteral("revision-copy"));
    QCOMPARE(result.targets.first().configRevision,result.revisionId);QCOMPARE(result.targets.first().targetBindingId,QStringLiteral("binding-copy"));
    QVERIFY(result.targets.first().nodeId.isEmpty());QVERIFY(!result.targets.first().enabled);
    auto corrupt=QJsonDocument::fromJson(payload).object();corrupt["contentSha256"]=QString(64,'0');
    const auto before=control::encodeControlTargetSet(result);
    QVERIFY(!project::ControlTargetPackageCodec::decode(QJsonDocument(corrupt).toJson(QJsonDocument::Compact),
        project::ProjectPackageImportMode::BackupRestore,{},&result));QCOMPARE(control::encodeControlTargetSet(result),before);
    corrupt=QJsonDocument::fromJson(payload).object();corrupt["schemaVersion"]=2;
    QVERIFY(!project::ControlTargetPackageCodec::decode(QJsonDocument(corrupt).toJson(QJsonDocument::Compact),
        project::ProjectPackageImportMode::BackupRestore,{},&result));
}
void ControlPackageTest::commandBackupPreservesApprovalButCannotExecute() {
    const auto source=approved();QVERIFY(control::validateControlCommand(source));
    const auto payload=project::ControlCommandPackageCodec::encode(source);QVERIFY(!payload.isEmpty());
    std::optional<control::ControlCommand> restored;
    QVERIFY(project::ControlCommandPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
    QVERIFY(restored->archived);QCOMPARE(restored->status,source.status);QCOMPARE(restored->requestSha256,source.requestSha256);
    QCOMPARE(restored->approver.actorId,source.approver.actorId);QCOMPARE(restored->approvedAtUtc,source.approvedAtUtc);
    QCOMPARE(restored->parameter.type,source.parameter.type);QCOMPARE(restored->parameter.value,source.parameter.value);
    QVERIFY(control::validateControlCommand(*restored));
    for(auto mode:{project::ProjectPackageImportMode::ProjectImport,project::ProjectPackageImportMode::Clone}) {
        QVERIFY(project::ControlCommandPackageCodec::decode(payload,mode,&restored));QVERIFY(!restored);
    }
    QCOMPARE(project::ControlCommandPackageCodec::descriptor().coverage,QVector<project::PackageCoverage>{project::PackageCoverage::FullBackup});
}
void ControlPackageTest::targetOperationEvidenceCoverageAndDiscard() {
    project::ControlTargetOperationRecord source;source.projectId="project-1";source.operationId="operation-1";source.actorId="operator-1";
    source.requestSha256=QByteArray(64,'a');source.result=sourceSet();source.createdAtUtc=approved().createdAtUtc;
    const auto bytes=project::ControlTargetOperationPackageCodec::encode(source);QVERIFY(!bytes.isEmpty());
    std::optional<project::ControlTargetOperationRecord> result;
    QVERIFY(project::ControlTargetOperationPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&result));QVERIFY(result);
    QCOMPARE(result->requestSha256,source.requestSha256);QCOMPARE(result->result.rowVersion,source.result.rowVersion);
    QVERIFY(project::ControlTargetOperationPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&result));QVERIFY(!result);
    QCOMPARE(project::ControlTargetOperationPackageCodec::descriptor().coverage,QVector<project::PackageCoverage>{project::PackageCoverage::FullBackup});
    QCOMPARE(project::ControlTargetPackageCodec::descriptor().coverage.size(),2);
}
void ControlPackageTest::permissiveReferenceRewrite(){
    auto set=sourceSet();set.targets[0].permissives={{"remote","remote-point","remote-binding","1",true}};
    set.targets[0].feedback=control::ControlFeedback{"feedback-point","feedback-binding","1",true,5000};
    set.targets[0].executionMode="protocol";set.targets[0].protocolControl=control::ControlProtocol{"command-channel",1,500,true};
    const auto bytes=project::ControlTargetPackageCodec::encode(set);control::ControlTargetSet restored;
    QVERIFY(project::ControlTargetPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,{},&restored));
    QCOMPARE(control::encodeControlTargetSet(restored),control::encodeControlTargetSet(set));
    project::ReferenceRewriteMap map;
    map.add(u"project",u"project-1",u"copy");map.add(u"projectRevision",u"revision-1",u"copy-r");map.add(u"controlTarget",u"open-1",u"copy-t");
    map.add(u"equipment",u"breaker-1",u"copy-e");map.add(u"logicalPoint",u"point-1",u"copy-p");map.add(u"sourceBinding",u"binding-1",u"copy-b");
    QVERIFY(!project::ControlTargetPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,map,&restored));
    map.add(u"logicalPoint",u"remote-point",u"copy-remote");map.add(u"sourceBinding",u"remote-binding",u"copy-remote-binding");
    QVERIFY(!project::ControlTargetPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,map,&restored));
    map.add(u"logicalPoint",u"feedback-point",u"copy-feedback");map.add(u"sourceBinding",u"feedback-binding",u"copy-feedback-binding");
    QVERIFY(!project::ControlTargetPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,map,&restored));
    map.add(u"channel",u"command-channel",u"copy-channel");
    QVERIFY(project::ControlTargetPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,map,&restored));
    QCOMPARE(restored.targets[0].protocolControl->channelId,QStringLiteral("copy-channel"));
    QVERIFY(!restored.targets[0].enabled);QVERIFY(restored.targets[0].nodeId.isEmpty());
    QCOMPARE(restored.targets[0].feedback->pointId,QStringLiteral("copy-feedback"));
    QCOMPARE(restored.targets[0].permissives[0].pointId,QStringLiteral("copy-remote"));
    QCOMPARE(restored.targets[0].permissives[0].bindingId,QStringLiteral("copy-remote-binding"));
}

QTEST_GUILESS_MAIN(ControlPackageTest)
#include "test_control_package.moc"
