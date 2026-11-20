#include "powercommscada/project/ControlPackageCodec.h"
#include <QJsonDocument>
#include <QTest>
#include <powercomm/controlwire/ProtocolRecovery.h>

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
    void protocolFeedbackBackupAndSafeClone();
    void typedCommandBackupPreservesEvidence();
    void targetOperationEvidenceCoverageAndDiscard();
    void patchReceiptEvidenceCoverageAndDiscard();
    void presetCloneDoesNotInventBindings();
    void recoveryEvidenceArchivesWithoutOccupancyOrApprovalReuse();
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
void ControlPackageTest::typedCommandBackupPreservesEvidence(){
    auto c=approved();auto &t=c.target;t.executionMode="protocol";t.action=control::ControlAction::Setpoint;
    t.parameterType=control::ControlParameterType::Decimal;t.minimum="16";t.maximum="30";
    t.operation=control::ControlOperation{"温度","℃","0.5",{},0};
    t.protocolControl=control::ControlProtocol{"command-channel",1,500,false,control::ControlEncoding{50,"parameter","","1","0"}};
    t.feedback=control::ControlFeedback{"running-point","running-binding",t.sourceGeneration,false,5000,control::ControlPredicate{"range","","0.1","0.1"},true};
    c.parameter={control::ControlParameterType::Decimal,"22.5"};c.status=control::ControlStatus::ProtocolCompleted;c.executionGeneration=9;c.rowVersion=6;
    c.updatedAtUtc=c.createdAtUtc.addMSecs(4500);c.reasonCode="CONTROL_PROTOCOL_FEEDBACK_MATCHED";
    control::ControlFeedbackEvidence e;e.armedAtUtc=c.createdAtUtc.addSecs(2);e.protocolCompletedAtUtc=c.createdAtUtc.addSecs(3);
    e.deadlineUtc=c.createdAtUtc.addSecs(7);e.streamId="stream";e.baselineReceived={c.createdAtUtc.toSecsSinceEpoch(),0};
    e.sample={{"sequence","9"},{"value",control::controlObservationValueToJson(realtime::DecimalValue{225,1})},
        {"receivedSeconds",QString::number(c.createdAtUtc.addSecs(4).toSecsSinceEpoch())},{"receivedNanos",0},{"sourceTime",QJsonValue::Null},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false}}}};
    c.feedbackEvidence=e;c.requestSha256=control::controlCommandDigest(c);QString error;
    QVERIFY2(control::validateControlCommand(c,&error),qPrintable(error));
    const auto payload=project::ControlCommandPackageCodec::encode(c);QVERIFY(!payload.isEmpty());
    std::optional<control::ControlCommand> restored;
    QVERIFY2(project::ControlCommandPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&restored,&error),qPrintable(error));
    QVERIFY(restored&&restored->archived);QCOMPARE(restored->requestSha256,c.requestSha256);QCOMPARE(restored->feedbackEvidence->sample,e.sample);
    QCOMPARE(control::controlCommandToJson(*restored)["wireValue"],control::controlCommandToJson(c)["wireValue"]);
    for(auto mode:{project::ProjectPackageImportMode::ProjectImport,project::ProjectPackageImportMode::Clone}){
        QVERIFY(project::ControlCommandPackageCodec::decode(payload,mode,&restored));QVERIFY(!restored);
    }
}
void ControlPackageTest::protocolFeedbackBackupAndSafeClone(){
    auto set=sourceSet();auto &target=set.targets[0];
    target.executionMode="protocol";target.protocolControl=control::ControlProtocol{"command-channel",1,500,true};
    target.feedback=control::ControlFeedback{"running-point","running-binding","9007199254740993",true,5000};
    const auto targetBytes=project::ControlTargetPackageCodec::encode(set);QVERIFY(!targetBytes.isEmpty());
    control::ControlTargetSet restoredSet;
    QVERIFY(project::ControlTargetPackageCodec::decode(targetBytes,project::ProjectPackageImportMode::BackupRestore,{},&restoredSet));
    QCOMPARE(control::encodeControlTargetSet(restoredSet),control::encodeControlTargetSet(set));

    auto command=approved();command.target=target;command.status=control::ControlStatus::ProtocolCompleted;
    command.executionGeneration=9007199254740995ULL;command.rowVersion=6;
    command.updatedAtUtc=command.createdAtUtc.addMSecs(4500);command.reasonCode="CONTROL_PROTOCOL_FEEDBACK_MATCHED";
    control::ControlFeedbackEvidence evidence;evidence.armedAtUtc=command.createdAtUtc.addSecs(2);
    evidence.protocolCompletedAtUtc=command.createdAtUtc.addSecs(3);evidence.deadlineUtc=command.createdAtUtc.addSecs(7);
    evidence.streamId="protocol-feedback-stream";evidence.baselineReceived={command.createdAtUtc.toSecsSinceEpoch(),123456789};
    evidence.sample=QJsonObject{{"sequence","9007199254740997"},{"value",true},
        {"receivedSeconds",QString::number(command.createdAtUtc.addSecs(4).toSecsSinceEpoch())},{"receivedNanos",123456789},
        {"sourceTime",QJsonObject{{"seconds",QString::number(command.createdAtUtc.addSecs(4).toSecsSinceEpoch())},{"nanos",100000000},{"precision",3},{"trusted",true}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},
            {"raw",QJsonObject{{"protocol","iec104"},{"bits","0"}}}}}};
    command.feedbackEvidence=evidence;command.requestSha256=control::controlCommandDigest(command);
    QString error;QVERIFY2(control::validateControlCommand(command,&error),qPrintable(error));
    const auto commandBytes=project::ControlCommandPackageCodec::encode(command);QVERIFY(!commandBytes.isEmpty());
    std::optional<control::ControlCommand> restored;
    QVERIFY2(project::ControlCommandPackageCodec::decode(commandBytes,project::ProjectPackageImportMode::BackupRestore,&restored,&error),qPrintable(error));
    QVERIFY(restored);QVERIFY(restored->archived);QCOMPARE(restored->status,control::ControlStatus::ProtocolCompleted);
    auto archived=command;archived.archived=true;
    QCOMPARE(control::encodeControlCommand(*restored),control::encodeControlCommand(archived));
    QCOMPARE(restored->requestSha256,command.requestSha256);QCOMPARE(restored->reasonCode,QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));
    QCOMPARE(restored->feedbackEvidence->sample,evidence.sample);QCOMPARE(restored->feedbackEvidence->baselineReceived.nanos,quint32(123456789));
    for(auto mode:{project::ProjectPackageImportMode::ProjectImport,project::ProjectPackageImportMode::Clone}){
        QVERIFY(project::ControlCommandPackageCodec::decode(commandBytes,mode,&restored));QVERIFY(!restored);
    }

    project::ReferenceRewriteMap map;map.add(u"project",u"project-1",u"copy-project");map.add(u"projectRevision",u"revision-1",u"copy-revision");
    map.add(u"controlTarget",u"open-1",u"copy-target");map.add(u"equipment",u"breaker-1",u"copy-equipment");
    map.add(u"logicalPoint",u"point-1",u"copy-command-point");map.add(u"sourceBinding",u"binding-1",u"copy-command-binding");
    map.add(u"logicalPoint",u"running-point",u"copy-running-point");map.add(u"sourceBinding",u"running-binding",u"copy-running-binding");
    const auto before=control::encodeControlTargetSet(restoredSet);
    QVERIFY(!project::ControlTargetPackageCodec::decode(targetBytes,project::ProjectPackageImportMode::Clone,map,&restoredSet));
    QCOMPARE(control::encodeControlTargetSet(restoredSet),before);
    map.add(u"channel",u"command-channel",u"copy-command-channel");
    QVERIFY(project::ControlTargetPackageCodec::decode(targetBytes,project::ProjectPackageImportMode::Clone,map,&restoredSet));
    const auto &cloned=restoredSet.targets[0];QVERIFY(!cloned.enabled);QVERIFY(cloned.nodeId.isEmpty());
    QCOMPARE(cloned.configRevision,QStringLiteral("copy-revision"));QCOMPARE(cloned.executionMode,QStringLiteral("protocol"));
    QCOMPARE(cloned.protocolControl->channelId,QStringLiteral("copy-command-channel"));
    QCOMPARE(cloned.feedback->pointId,QStringLiteral("copy-running-point"));QCOMPARE(cloned.feedback->bindingId,QStringLiteral("copy-running-binding"));
    QCOMPARE(cloned.feedback->sourceGeneration,QStringLiteral("9007199254740993"));QCOMPARE(cloned.feedback->timeoutMillis,5000);
    QVERIFY(!restoredSet.scenes[0].enabled);QCOMPARE(restoredSet.scenes[0].steps[0].targetId,QStringLiteral("copy-target"));
    QVERIFY(project::ControlTargetPackageCodec::decode(targetBytes,project::ProjectPackageImportMode::ProjectImport,{},&restoredSet));
    QVERIFY(!restoredSet.targets[0].enabled);QVERIFY(restoredSet.targets[0].nodeId.isEmpty());QVERIFY(!restoredSet.scenes[0].enabled);
}
void ControlPackageTest::presetCloneDoesNotInventBindings(){
    control::ControlTargetSet set;set.schemaVersion=2;set.projectId="project-1";set.revisionId="revision-1";set.rowVersion=1;set.revisionRowVersion=1;
    set.targets=control::controlDevicePreset(u"airConditioner",u"air-1",u"revision-1",u"draft");
    const auto bytes=project::ControlTargetPackageCodec::encode(set);QVERIFY(!bytes.isEmpty());
    project::ReferenceRewriteMap map;map.add(u"project",u"project-1",u"copy-project");map.add(u"projectRevision",u"revision-1",u"copy-revision");map.add(u"equipment",u"air-1",u"copy-air");
    for(const auto &t:set.targets)map.add(u"controlTarget",t.targetId,"copy-"+t.targetId);
    control::ControlTargetSet restored;QVERIFY(project::ControlTargetPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,map,&restored));
    QCOMPARE(restored.targets.size(),set.targets.size());for(const auto &t:restored.targets){QVERIFY(t.pointId.isEmpty());QVERIFY(t.targetBindingId.isEmpty());QVERIFY(!t.enabled);QVERIFY(!t.protocolControl);}
}
void ControlPackageTest::patchReceiptEvidenceCoverageAndDiscard(){
    project::ControlTargetOperationRecord record;record.projectId="project-1";record.operationId="patch-1";record.actorId="operator-1";
    record.requestSha256=QByteArray(64,'a');record.createdAtUtc=approved().createdAtUtc;
    control::ControlConfigurationReceipt receipt;receipt.projectId=record.projectId;receipt.revisionId="revision-1";receipt.operationId=record.operationId;
    receipt.rowVersion=5;receipt.revisionRowVersion=9;receipt.targetCount=10000;receipt.sceneCount=100;receipt.equipmentCount=1000;
    receipt.changedTargetIds={"target-1"};receipt.configurationSha256=QByteArray(64,'b');record.patchResult=receipt;
    const auto bytes=project::ControlTargetOperationPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
    std::optional<project::ControlTargetOperationRecord> restored;
    QVERIFY(project::ControlTargetOperationPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));
    QVERIFY(restored&&restored->patchResult);QCOMPARE(restored->resultJson(),record.resultJson());QCOMPARE(restored->revisionId(),QString("revision-1"));
    QVERIFY(project::ControlTargetOperationPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    record.patchResult->operationId="other";QVERIFY(project::ControlTargetOperationPackageCodec::encode(record).isEmpty());
    record.patchResult=receipt;record.result=sourceSet();QVERIFY(project::ControlTargetOperationPackageCodec::encode(record).isEmpty());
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
void ControlPackageTest::recoveryEvidenceArchivesWithoutOccupancyOrApprovalReuse(){
    auto command=approved();command.target.executionMode="protocol";command.target.protocolControl=control::ControlProtocol{"channel-1",1,500,true};
    command.status=control::ControlStatus::Dispatching;command.executionGeneration=9;command.requestSha256=control::controlCommandDigest(command);QVERIFY(control::validateControlCommand(command));
    const auto &target=command.target;const auto &p=*target.protocolControl;
    PowerComm::ControlWire::Execution execution{command.projectId,command.commandId,target.nodeId,p.channelId,target.configRevision,target.targetBindingId,
        target.sourceGeneration,9,7,p.commonAddress,p.ioa,p.close,command.deadlineUtc,control::controlCommandToJson(command)};
    const QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",command.projectId},{"commandId",command.commandId},
        {"nodeId",target.nodeId},{"instanceId","instance-1"},{"sessionEpoch","9"},{"channelGeneration","7"},{"executionSha256",QString::fromLatin1(execution.digest().toHex())},{"command",control::controlCommandToJson(command)}};
    const QJsonObject intent{{"schemaVersion",1},{"projectId",command.projectId},{"commandId",command.commandId},{"targetKey",execution.targetKey()},{"deadline",command.deadlineUtc.toString(Qt::ISODateWithMs)},{"command",execution.routedCommand()}};
    const auto intentBytes=QJsonDocument(intent).toJson(QJsonDocument::Compact);
    const QJsonObject journal{{"schemaVersion",2},{"projectId",command.projectId},{"commandId",command.commandId},{"targetKey",execution.targetKey()},{"deadline",command.deadlineUtc.toString(Qt::ISODateWithMs)},
        {"command",execution.routedCommand()},{"payloadBase64",QString::fromLatin1(intentBytes.toBase64())},{"payloadSha256",QString::fromLatin1(QCryptographicHash::hash(intentBytes,QCryptographicHash::Sha256).toHex())},
        {"state","result_unknown"},{"version","2"},{"selectionRequestId","1"},{"reasonCode","COMMAND_RESULT_UNKNOWN"},{"endpointKey",PowerComm::ControlWire::protocolEndpointKey("127.0.0.1",2404,1,500)},
        {"equipmentKey",PowerComm::ControlWire::protocolEquipmentKey(command.projectId,target.equipmentId)},{"legacyUnmapped",false},{"released",false},{"releaseId",""},{"releaseSha256",""},{"releaseReviewVersion","0"},{"releasedAt",""},
        {"journalId","56bb69e5-a23f-4152-af76-54fe7fa7c1a7"}};
    QVERIFY(PowerComm::ControlWire::validJournalRecord(journal));
    for(const QString kind:{QStringLiteral("execution"),QStringLiteral("legacy"),QStringLiteral("release"),QStringLiteral("occupancy")}){
        control::ControlRecoveryRecord original;original.projectId=command.projectId;original.commandId=command.commandId;original.kind=kind=="legacy"?QStringLiteral("execution"):kind;original.recordId=control::recoveryRecordId(original.kind,command.commandId);
        if(kind=="execution")original.payload={{"request",request},{"executionSha256",request["executionSha256"]}};
        if(kind=="legacy")original.payload={{"request",QJsonObject{{"projectId",command.projectId},{"commandId",command.commandId}}},{"executionSha256",request["executionSha256"]},{"legacyCorrelated",true},{"journal",journal}};
        if(kind=="release")original.payload={{"schemaVersion",1},{"projectId",original.projectId},{"commandId",original.commandId},{"operationId",original.recordId},{"rowVersion","1"},{"reviewVersion","1"},
            {"status","completed"},{"requestedActor",QJsonObject{{"actorId","operator-1"}}},{"approvedActor",QJsonObject{{"actorId","operator-2"}}},{"evidence",QJsonObject{{"confirmed",true}}},{"reviews",QJsonArray{}}};
        if(kind=="occupancy"){const QJsonArray resource{"equipment",original.projectId,"breaker-1"};original.payload={{"resource",resource}};original.resourceKey=control::recoveryDigest(original.payload);original.occupied=true;}
        const auto bytes=project::ControlRecoveryPackageCodec::encode(original);QVERIFY2(!bytes.isEmpty(),qPrintable(kind));
        std::optional<control::ControlRecoveryRecord> archived;QVERIFY(project::ControlRecoveryPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&archived));QVERIFY(archived);
        QVERIFY(archived->archived);QVERIFY(!archived->occupied);QCOMPARE(archived->payload,original.payload);QCOMPARE(archived->recordId,original.recordId);QCOMPARE(archived->rowVersion,original.rowVersion);
        for(const auto mode:{project::ProjectPackageImportMode::Clone,project::ProjectPackageImportMode::ProjectImport}){QVERIFY(project::ControlRecoveryPackageCodec::decode(bytes,mode,&archived));QVERIFY(!archived);}
        auto corrupted=QJsonDocument::fromJson(bytes).object();corrupted["contentSha256"]=QString(64,'0');QVERIFY(!project::ControlRecoveryPackageCodec::decode(QJsonDocument(corrupted).toJson(),project::ProjectPackageImportMode::BackupRestore,&archived));
        if(kind=="execution"||kind=="legacy"){original.payload["executionSha256"]=QString(64,'0');QVERIFY(project::ControlRecoveryPackageCodec::encode(original).isEmpty());}
    }
    const auto descriptor=project::ControlRecoveryPackageCodec::descriptor();QCOMPARE(descriptor.introducedSourceSchemaVersion,quint32(36));QCOMPARE(descriptor.coverage,QVector<project::PackageCoverage>{project::PackageCoverage::FullBackup});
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
