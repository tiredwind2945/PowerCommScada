#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include <QJsonDocument>
#include <QTest>
#include <limits>
using namespace powercommscada;
namespace fw=integration::forward_;
namespace {
fw::AlarmRecoveryAnchor anchor() {
    fw::AlarmRecoveryAnchor a;a.anchorId="checkpoint-anchor";a.identity={"project-1","node-1","instance-1","revision-1","point-stream-1"};
    a.sessionEpoch=1;a.snapshotId="snapshot-1";a.pointNextSequence=5;a.chunksSha256=QByteArray(32,'a');
    a.eventStreamId="event-stream-1";a.eventReplayFrom=1;a.eventNextSequence=3;a.captureId="capture-1";return a;
}
alarm::AlarmRule rule(bool pending=false) {
    alarm::AlarmRule r;r.projectId="project-1";r.nodeId="node-1";r.configRevision="revision-1";
    r.ruleId="rule-1";r.ruleVersion="version-1";r.pointId="point-1";r.bindingId="binding-1";r.channelId="channel-1";
    r.activationDelayMillis=pending?500:0;r.recoveryDelayMillis=1000;return r;
}
realtime::PointState point() {
    realtime::PointState p;p.pointId="point-1";p.bindingId="binding-1";p.channelId="channel-1";p.sourceGeneration=7;p.value=true;
    p.quality={realtime::Validity::Good,realtime::Freshness::Fresh,false,false,realtime::RawQuality{"iec104",std::numeric_limits<quint64>::max()}};
    p.sourceTime=realtime::SourceInstant{{-1,123456789},realtime::TimePrecision::Nanosecond,false};p.receivedTime={100,987654321};return p;
}
alarm::AlarmRecoveryCheckpointRecord record(bool pending=false,bool ack=false) {
    const auto a=anchor();alarm::AlarmStateMachine machine(rule(pending));
    const realtime::PointPartitionIdentity identity{a.identity.projectId,a.identity.nodeId,a.identity.instanceId,a.identity.configRevision,a.identity.streamId};
    if(!machine.commit(machine.prepareBoundary({identity,4,"boundary-input",alarm::AlarmInputOrigin::Live,point()})))return {};
    if(ack&&!machine.commit(machine.prepareAcknowledgement({machine.state().occurrenceId,"operator-1","ack-1",{200,1}})))return {};
    alarm::AlarmRuntimeRecord runtime{machine.rule(),machine.state(),machine.checkpoint()};
    return {11,alarm::alarmRecoveryCheckpointId(a,runtime),a,{300,2},runtime};
}
alarm::AlarmRecoveryAnchorView view(const alarm::AlarmRecoveryCheckpointRecord &r) {
    return {r.anchorOrdinal,r.anchor,*r.runtime.state.lastPoint,{r.runtime.rule},3,1,alarm::AlarmAnchorInputStatus::Covered};
}
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
}
class AlarmRecoveryCheckpointTest final:public QObject {
    Q_OBJECT
private slots:
    void exactPendingAndAcknowledgementSurviveHistoricalRoundTrip();
    void idUsesOriginalAnchorRuleAndStateButNotProcessingTimeOrOrdinal();
    void fullPointRuleAndCursorMustMatchTheSelectedBoundary();
    void malformedAndForgedStateEvidenceIsRejected();
    void fullBackupPreservesEvidenceAndEngineeringImportDropsIt();
};
void AlarmRecoveryCheckpointTest::exactPendingAndAcknowledgementSurviveHistoricalRoundTrip() {
    for(const auto &original:{record(true),record(false,true)}) {
        QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(original,view(original)));
        alarm::AlarmRecoveryCheckpointRecord decoded;
        const auto encoded=alarm::encodeAlarmRecoveryCheckpointRecord(original);QVERIFY(!encoded.isEmpty());
        QVERIFY(alarm::decodeAlarmRecoveryCheckpointRecord(encoded,&decoded));
        QCOMPARE(alarm::encodeAlarmRuntimeRecord(decoded.runtime),alarm::encodeAlarmRuntimeRecord(original.runtime));
        QCOMPARE(decoded.runtime.checkpointBytes,original.runtime.checkpointBytes);QVERIFY(decoded.runtime.state.synchronized);
        QCOMPARE(decoded.runtime.state.lastPoint->quality.raw->bits,std::numeric_limits<quint64>::max());
        QCOMPARE(decoded.runtime.state.lastPoint->sourceTime->instant.nanos,quint32(123456789));
        QVERIFY(!decoded.runtime.state.lastPoint->sourceTime->trusted);
    }
    const auto pending=record(true);QVERIFY(pending.runtime.state.pendingActive);QVERIFY(*pending.runtime.state.pendingActive);
    QCOMPARE(pending.runtime.state.pendingSince->seconds,qint64(100));QCOMPARE(pending.runtime.state.pendingSince->nanos,quint32(987654321));
    const auto ack=record(false,true);QVERIFY(ack.runtime.state.active);QVERIFY(ack.runtime.state.acknowledged);
    QCOMPARE(ack.runtime.state.acknowledgedBy,QStringLiteral("operator-1"));QCOMPARE(ack.runtime.state.acknowledgementId,QStringLiteral("ack-1"));
    QCOMPARE(ack.runtime.state.acknowledgedTime->nanos,quint32(1));
    alarm::AlarmStateMachine live(ack.runtime.rule);QVERIFY(live.restoreStale(ack.runtime.checkpointBytes));
    QVERIFY(!live.state().synchronized);QVERIFY(live.state().acknowledged);QVERIFY(!live.state().pendingActive);
}
void AlarmRecoveryCheckpointTest::idUsesOriginalAnchorRuleAndStateButNotProcessingTimeOrOrdinal() {
    const auto original=record();auto changed=original;changed.anchorOrdinal=99;changed.capturedTime={1000,3};
    QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(changed));QCOMPARE(changed.checkpointId,original.checkpointId);
    auto a=original.anchor;a.anchorId="other-anchor";QVERIFY(alarm::alarmRecoveryCheckpointId(a,original.runtime)!=original.checkpointId);
    const auto ack=record(false,true);QVERIFY(ack.checkpointId!=original.checkpointId);
    const auto pending=record(true);QVERIFY(pending.checkpointId!=original.checkpointId);
    QCOMPARE(original.checkpointId.size(),64);
}
void AlarmRecoveryCheckpointTest::fullPointRuleAndCursorMustMatchTheSelectedBoundary() {
    const auto original=record(false,true);const auto selected=view(original);
    auto bad=selected;bad.ordinal++;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.point.quality.raw->bits--;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.point.sourceTime->trusted=true;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.point.receivedTime.nanos++;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.point.sourceGeneration++;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.point.value=false;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.pointRules[0].recoveryDelayMillis++;QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    bad=selected;bad.pointRules.clear();QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(original,bad));
    auto changed=original;changed.anchor.pointNextSequence++;changed.checkpointId=alarm::alarmRecoveryCheckpointId(changed.anchor,changed.runtime);
    QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(changed));
    changed=original;changed.anchor.identity.instanceId="other-instance";changed.checkpointId=alarm::alarmRecoveryCheckpointId(changed.anchor,changed.runtime);
    QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(changed));
    changed=original;changed.runtime.state.acknowledgedBy="forged-operator";QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(changed));
    alarm::AlarmStateMachine stale(original.runtime.rule);QVERIFY(stale.restoreStale(original.runtime.checkpointBytes));
    changed=original;changed.runtime={stale.rule(),stale.state(),stale.checkpoint()};changed.checkpointId=alarm::alarmRecoveryCheckpointId(changed.anchor,changed.runtime);
    QVERIFY(alarm::validateAlarmRuntimeRecord(changed.runtime));QVERIFY(!alarm::validateAlarmRecoveryCheckpointRecord(changed));
}
void AlarmRecoveryCheckpointTest::malformedAndForgedStateEvidenceIsRejected() {
    const auto object=QJsonDocument::fromJson(alarm::encodeAlarmRecoveryCheckpointRecord(record())).object();alarm::AlarmRecoveryCheckpointRecord out;
    const QVector<QPair<QString,QJsonValue>> changes{{"schemaVersion",2},{"provenance","live"},{"checkpointId",QString(64,'f')},
        {"anchorOrdinal","0"},{"anchorOrdinal","011"},{"capturedTime",QJsonObject{{"seconds","1"},{"nanos",1000000000}}},{"execute",true}};
    for(const auto &change:changes){auto altered=object;altered[change.first]=change.second;QVERIFY2(!alarm::decodeAlarmRecoveryCheckpointRecord(bytes(altered),&out),qPrintable(change.first));}
    auto altered=object;auto runtime=altered["runtime"].toObject();runtime["checkpointBase64"]="eA==";altered["runtime"]=runtime;
    QVERIFY(!alarm::decodeAlarmRecoveryCheckpointRecord(bytes(altered),&out));
    QVERIFY(!alarm::decodeAlarmRecoveryCheckpointRecord(QByteArray(alarm::MaximumAlarmRecoveryCheckpointBytes+1,' '),&out));
    QVERIFY(!alarm::decodeAlarmRecoveryCheckpointRecord(bytes(object),nullptr));
    QCOMPARE(alarm::MaximumAlarmRecoveryCheckpoints,alarm::MaximumConfiguredAlarmRules);
}
void AlarmRecoveryCheckpointTest::fullBackupPreservesEvidenceAndEngineeringImportDropsIt() {
    const auto descriptor=project::AlarmRecoveryCheckpointPackageCodec::descriptor();QCOMPARE(descriptor.participantId,QStringLiteral("alarm.recoveryCheckpoints"));
    QCOMPARE(descriptor.coverage.size(),qsizetype(1));QVERIFY(descriptor.coverage.contains(project::PackageCoverage::FullBackup));
    QVERIFY(descriptor.dependencies.contains("alarm.recoveryAnchors"));QVERIFY(descriptor.dependencies.contains("alarm.rules"));
    QVERIFY(descriptor.dependencies.contains("project.logicalPoints"));
    for(const auto &original:{record(true),record(false,true)}) {
        const auto encoded=project::AlarmRecoveryCheckpointPackageCodec::encode(original);QVERIFY(!encoded.isEmpty());
        std::optional<alarm::AlarmRecoveryCheckpointRecord> decoded;
        QVERIFY(project::AlarmRecoveryCheckpointPackageCodec::decode(encoded,project::ProjectPackageImportMode::BackupRestore,&decoded));QVERIFY(decoded);
        QCOMPARE(alarm::encodeAlarmRecoveryCheckpointRecord(*decoded),alarm::encodeAlarmRecoveryCheckpointRecord(original));
        for(auto mode:{project::ProjectPackageImportMode::ProjectImport,project::ProjectPackageImportMode::Clone}) {
            decoded=original;QVERIFY(project::AlarmRecoveryCheckpointPackageCodec::decode(encoded,mode,&decoded));QVERIFY(!decoded);
        }
        auto altered=QJsonDocument::fromJson(encoded).object();auto source=altered["record"].toObject();source["checkpointId"]=QString(64,'0');altered["record"]=source;
        QVERIFY(!project::AlarmRecoveryCheckpointPackageCodec::decode(bytes(altered),project::ProjectPackageImportMode::Clone,&decoded));
    }
}
QTEST_GUILESS_MAIN(AlarmRecoveryCheckpointTest)
#include "test_alarm_recovery_checkpoint.moc"
