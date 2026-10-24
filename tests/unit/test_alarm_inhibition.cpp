#include "powercommscada/alarm/AlarmInhibition.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
using namespace alarm;
namespace {
AlarmRule rule(QString id="target",QString point="point") {
    AlarmRule r;r.projectId="project";r.configRevision="revision";r.nodeId="node";
    r.ruleId=id;r.ruleVersion="v1";r.pointId=point;r.bindingId=point+"-binding";r.channelId="channel";
    r.severity="warning";r.guidance="";return r;
}
AlarmInput input(const AlarmRule &r,bool value=false) {
    AlarmInput i;i.identity={r.projectId,r.nodeId,"instance",r.configRevision,"stream"};i.inputId="boundary";
    i.point.pointId=r.pointId;i.point.bindingId=r.bindingId;i.point.channelId=r.channelId;
    i.point.sourceGeneration=1;i.point.value=value;i.point.receivedTime={100,0};
    i.point.quality.validity=realtime::Validity::Good;i.point.quality.freshness=realtime::Freshness::Fresh;return i;
}
}
class AlarmInhibitionTest:public QObject {
    Q_OBJECT
private slots:
    void codecDependenciesAndClone() {
        auto source=rule("maintenance","maintenance-point"),target=rule();
        const auto legacy=encodeAlarmRule(target),fingerprint=alarmRuleFingerprint(target);
        target.inhibition=AlarmInhibition{source.ruleId,source.pointId,source.bindingId,source.channelId};
        auto bytes=encodeAlarmRule(target);QCOMPARE(QJsonDocument::fromJson(bytes).object()["schemaVersion"].toInt(),7);
        AlarmRule decoded;QVERIFY(decodeAlarmRule(bytes,&decoded));QCOMPARE(alarmRuleFingerprint(decoded),alarmRuleFingerprint(target));
        QVERIFY(alarmRuleFingerprint(target)!=fingerprint);
        QVERIFY(validateAlarmRuleDependencies({{source},{target}}));QVERIFY(!validateAlarmRuleDependencies({{target}}));
        auto disabled=AlarmRuleRecord{source,false};QVERIFY(!validateAlarmRuleDependencies({disabled,{target}}));
        auto other=source;other.nodeId="other";QVERIFY(!validateAlarmRuleDependencies({{other},{target}}));
        other=source;other.bindingId="changed";QVERIFY(!validateAlarmRuleDependencies({{other},{target}}));
        other=source;other.inhibition=AlarmInhibition{target.ruleId,target.pointId,target.bindingId,target.channelId};
        QVERIFY(!validateAlarmRuleDependencies({{other},{target}}));
        auto self=target;self.inhibition->ruleId=self.ruleId;QVERIFY(!validateAlarmRule(self));
        auto malformed=QJsonDocument::fromJson(bytes).object();malformed["schemaVersion"]=3;
        QVERIFY(!decodeAlarmRule(QJsonDocument(malformed).toJson(),&decoded));
        project::ReferenceRewriteMap rewrites;
        for(const auto &entry:{std::pair{u"project",u"project"},std::pair{u"projectRevision",u"revision"},
            std::pair{u"alarmRule",u"target"},std::pair{u"alarmRule",u"maintenance"},
            std::pair{u"logicalPoint",u"point"},std::pair{u"logicalPoint",u"maintenance-point"},
            std::pair{u"sourceBinding",u"point-binding"},std::pair{u"sourceBinding",u"maintenance-point-binding"},std::pair{u"channel",u"channel"}})
            QVERIFY(rewrites.add(entry.first,entry.second,QString::fromUtf16(entry.second)+"-copy"));
        const auto envelope=project::AlarmRulePackageCodec::encode({target},project::PackageCoverage::FullProject);
        AlarmRuleRecord restored;QVERIFY(project::AlarmRulePackageCodec::decode(envelope,project::ProjectPackageImportMode::Clone,rewrites,&restored));
        QCOMPARE(restored.rule.inhibition->ruleId,QString("maintenance-copy"));QCOMPARE(restored.rule.inhibition->pointId,QString("maintenance-point-copy"));
        QCOMPARE(restored.rule.inhibition->bindingId,QString("maintenance-point-binding-copy"));QCOMPARE(restored.rule.inhibition->channelId,QString("channel-copy"));
        QVERIFY(!restored.enabled);QCOMPARE(restored.rule.nodeId,QString("unassigned"));
        target.inhibition.reset();QCOMPARE(encodeAlarmRule(target),legacy);QCOMPARE(alarmRuleFingerprint(target),fingerprint);
        target.kind=AlarmConditionKind::Compound;target.threshold=0;target.conditions={{AlarmConditionKind::AnalogLow,10,1},{AlarmConditionKind::AnalogHigh,30,1}};
        target.inhibition=AlarmInhibition{source.ruleId,source.pointId,source.bindingId,source.channelId};
        QVERIFY(decodeAlarmRule(encodeAlarmRule(target),&decoded));QCOMPARE(decoded.conditions.size(),2);
    }
    void uncertaintyBlocksAndRecordsRemain() {
        auto source=rule("maintenance","maintenance-point"),target=rule();
        target.inhibition=AlarmInhibition{source.ruleId,source.pointId,source.bindingId,source.channelId};
        AlarmStateMachine condition(source),alarm(target);
        QVERIFY(condition.commit(condition.prepareBoundary(input(source))));QVERIFY(alarm.commit(alarm.prepareBoundary(input(target))));
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&condition.state()),AlarmInhibitionStatus::Allowed);
        auto observed=input(source,true);observed.sequence=1;observed.inputId="maintenance-active";observed.point.receivedTime={101,0};
        QVERIFY(condition.commit(condition.prepareLive(observed,{200,0})));
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&condition.state()),AlarmInhibitionStatus::Suppressed);
        auto active=input(target,true);active.sequence=2;active.inputId="alarm-active";active.point.receivedTime={102,0};
        const auto change=alarm.prepareLive(active,{200,0});QVERIFY(change.transition);QVERIFY(alarm.commit(change));QVERIFY(alarm.state().active);
        // Gate never changes the actual event, source timestamp, or checkpoint.
        const AlarmRuntimeRecord state{target,alarm.state(),alarm.checkpoint()};QVERIFY(validateAlarmRuntimeRecord(state));
        std::optional<AlarmRuntimeRecord> restored;QVERIFY(project::AlarmRuntimePackageCodec::decodeState(project::AlarmRuntimePackageCodec::encodeState(state),project::ProjectPackageImportMode::BackupRestore,&restored));
        QVERIFY(restored);QCOMPARE(alarmRuleFingerprint(restored->rule),alarmRuleFingerprint(target));
        const AlarmTransitionRecord event{1,target,*change.transition};std::optional<AlarmTransitionRecord> restoredEvent;
        QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(project::AlarmRuntimePackageCodec::encodeTransition(event),project::ProjectPackageImportMode::BackupRestore,&restoredEvent));
        QCOMPARE(restoredEvent->transition.point.receivedTime.seconds,qint64(102));
        auto unknown=condition.state();unknown.indeterminate=true;
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&unknown),AlarmInhibitionStatus::Unknown);
        unknown=condition.state();unknown.pendingActive=false;
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&unknown),AlarmInhibitionStatus::Unknown);
        unknown=condition.state();unknown.lastPoint->quality.test=true;
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&unknown),AlarmInhibitionStatus::Unknown);
        unknown=condition.state();unknown.identity.instanceId="old";
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&unknown),AlarmInhibitionStatus::Unknown);
        AlarmStateMachine restart(source);QVERIFY(restart.restoreStale(condition.checkpoint()));
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&restart.state()),AlarmInhibitionStatus::Unknown);
        observed.sequence=3;observed.inputId="maintenance-recovered";observed.point.value=false;observed.point.receivedTime={103,0};
        QVERIFY(condition.commit(condition.prepareLive(observed,{200,0})));
        QCOMPARE(evaluateAlarmInhibition(target,alarm.state(),&source,&condition.state()),AlarmInhibitionStatus::Allowed);
        QVERIFY(alarm.state().active);QVERIFY(!alarm.state().acknowledged);
    }
};
QTEST_GUILESS_MAIN(AlarmInhibitionTest)
#include "test_alarm_inhibition.moc"
