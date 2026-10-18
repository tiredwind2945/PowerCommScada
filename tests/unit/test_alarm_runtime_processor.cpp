#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"

#include <QJsonDocument>
#include <QTest>

using namespace powercommscada;
namespace {
alarm::AlarmRule rule()
{
    alarm::AlarmRule r; r.projectId="project-1"; r.nodeId="node-1"; r.ruleId="rule-1";
    r.ruleVersion="version-1"; r.configRevision="revision-1"; r.pointId="point-1";
    r.bindingId="binding-1"; r.channelId="channel-1"; return r;
}
realtime::PointState point(bool value, qint64 second=100)
{
    realtime::PointState p; p.pointId="point-1"; p.bindingId="binding-1"; p.channelId="channel-1";
    p.sourceGeneration=7; p.value=value; p.quality.validity=realtime::Validity::Good;
    p.quality.freshness=realtime::Freshness::Fresh; p.quality.raw=realtime::RawQuality{"iec104",0x1234};
    p.sourceTime=realtime::SourceInstant{{99,123456789},realtime::TimePrecision::Nanosecond,false};
    p.receivedTime={second,999}; return p;
}
realtime::PointPartitionSnapshot snapshot(bool value=false)
{
    realtime::PointPartitionSnapshot s; s.identity={"project-1","node-1","instance-1","revision-1","stream-1"};
    s.snapshotId="snapshot-1"; s.sessionEpoch=1; s.nextSequence=1;
    s.points.insert("point-1",point(value)); s.sourceGenerations.insert("binding-1",7); return s;
}
realtime::PointPartitionBatch batch(quint64 sequence,bool value,qint64 second=101)
{
    return {snapshot().identity,1,{{sequence,point(value,second)}}};
}
class Repository final : public alarm::IAlarmRuntimeRepository {
public:
    std::optional<alarm::AlarmRuntimeRecord> stored;
    QVector<alarm::AlarmTransitionRecord> transitions;
    bool fail=false; std::function<void()> beforeWrite;
    persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>> findState(const alarm::AlarmRule &rule) override
    { return persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>>::success(stored
        && alarm::alarmRuleFingerprint(stored->rule)==alarm::alarmRuleFingerprint(rule) ? stored : std::nullopt); }
    persistence::DbResult<QVector<alarm::AlarmRuntimeRecord>> listStates(QStringView,QStringView,qsizetype,QStringView) override
    { return persistence::DbResult<QVector<alarm::AlarmRuntimeRecord>>::success(stored ? QVector<alarm::AlarmRuntimeRecord>{*stored} : QVector<alarm::AlarmRuntimeRecord>{}); }
    persistence::DbResult<QVector<alarm::AlarmTransitionRecord>> listTransitions(QStringView,QStringView,QStringView,qsizetype,quint64) override
    { return persistence::DbResult<QVector<alarm::AlarmTransitionRecord>>::success(transitions); }
    persistence::DbResult<void> replaceState(const alarm::AlarmRuntimeRecord &r,quint64 expected,
        const std::optional<alarm::AlarmTransition> &transition) override {
        if(beforeWrite) beforeWrite();
        if(fail) return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,"故障","TEST_FAULT",false});
        const bool sameKey=stored && stored->rule.projectId==r.rule.projectId && stored->rule.configRevision==r.rule.configRevision && stored->rule.ruleId==r.rule.ruleId;
        if((sameKey ? stored->state.rowVersion : 0)!=expected || !alarm::validateAlarmRuntimeRecord(r))
            return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,"冲突","TEST_CAS",false});
        stored=r; if(transition) transitions.append({quint64(transitions.size()+1),r.rule,*transition});
        return persistence::DbResult<void>::success();
    }
};
}
class TestAlarmRuntimeProcessor : public QObject {
    Q_OBJECT
private slots:
    void persistBeforeInstallAndFailedWriteDoesNotAdvance();
    void restoreStaleNeedsBoundaryAndRetainsAcknowledgement();
    void acknowledgementRechecksPermissionAndVersion();
    void delayBaselineSurvivesRepositoryReopen();
    void corruptOrMismatchedRuntimeRecordsAreRejected();
    void sourceSemanticsAndBackupRoundTrip();
    void boundariesNeverInventTransitionsAndGenerationChangeRequiresSync();
    void publicationRetiresOldRevisionForEveryNode();
    void capturesOnlyExactOwnerBoundaryWithoutRestoringOrWriting();
};
void TestAlarmRuntimeProcessor::capturesOnlyExactOwnerBoundaryWithoutRestoringOrWriting()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State owner; alarm::AlarmRuntimeProcessor processor(repo,owner);
    QVERIFY(!processor.captureBoundary(snapshot(),{rule()})); QVERIFY(owner.machines.empty());
    auto delayed=rule(); delayed.activationDelayMillis=2000;
    auto initial=snapshot(true);
    QVERIFY(processor.processBoundary(initial,{delayed}));
    const auto version=repo.stored->state.rowVersion; const auto bytes=repo.stored->checkpointBytes;
    repo.beforeWrite=[] { QFAIL("Read-only capture cannot write the runtime repository"); };
    const auto captured=processor.captureBoundary(initial,{delayed}); QVERIFY(captured);
    QCOMPARE(captured.value().size(),1); QCOMPARE(captured.value()[0].checkpointBytes,bytes);
    QVERIFY(captured.value()[0].state.pendingActive.has_value());
    QCOMPARE(captured.value()[0].state.pendingSince->seconds,initial.points["point-1"].receivedTime.seconds);
    QCOMPARE(repo.stored->state.rowVersion,version);
    auto changed=initial; changed.identity.instanceId="new-instance"; QVERIFY(!processor.captureBoundary(changed,{delayed}));
    changed=initial; changed.points["point-1"].sourceTime->trusted=true; QVERIFY(!processor.captureBoundary(changed,{delayed}));
    changed=initial; changed.points["point-1"].quality.raw->bits++; QVERIFY(!processor.captureBoundary(changed,{delayed}));
    auto altered=delayed; altered.activationDelayMillis++; QVERIFY(!processor.captureBoundary(initial,{altered}));
    alarm::AlarmRuntimeProcessor::State empty; alarm::AlarmRuntimeProcessor other(repo,empty);
    QVERIFY(!other.captureBoundary(initial,{delayed})); QVERIFY(empty.machines.empty());
    repo.beforeWrite={}; QVERIFY(processor.processBatch(batch(1,true),{delayed},{200,0}));
    QVERIFY(!processor.captureBoundary(initial,{delayed}));
    QVERIFY(processor.markStale(QStringLiteral("project-1"),QStringLiteral("node-1")));
    QVERIFY(!processor.captureBoundary(initial,{delayed}));
}
void TestAlarmRuntimeProcessor::persistBeforeInstallAndFailedWriteDoesNotAdvance()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state;int callbacks=0;
    alarm::AlarmRuntimeProcessor processor(repo,state,[&](const alarm::AlarmTransition &transition,quint64 epoch){++callbacks;QCOMPARE(epoch,quint64(1));QCOMPARE(transition.kind,alarm::AlarmTransitionKind::Activated);QCOMPARE(repo.transitions.size(),1);});
    QVERIFY(processor.processBoundary(snapshot(),{rule()}));QCOMPARE(callbacks,0);
    repo.beforeWrite=[&]{QCOMPARE(state.machines.begin()->second->state().rowVersion,quint64(1));};
    repo.fail=true; QVERIFY(!processor.processBatch(batch(1,true),{rule()},{200,0}));QCOMPARE(callbacks,0);
    QCOMPARE(state.machines.begin()->second->state().rowVersion,quint64(1));
    QCOMPARE(repo.stored->state.lastSequence,quint64(0)); QVERIFY(repo.transitions.isEmpty());
    repo.fail=false; QVERIFY(processor.processBatch(batch(1,true),{rule()},{200,0}));
    QCOMPARE(state.machines.begin()->second->state().rowVersion,quint64(2)); QCOMPARE(repo.transitions.size(),1);
    QVERIFY(processor.processBatch(batch(1,true),{rule()},{200,0})); QCOMPARE(repo.transitions.size(),1);QCOMPARE(callbacks,1);
}
void TestAlarmRuntimeProcessor::restoreStaleNeedsBoundaryAndRetainsAcknowledgement()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; alarm::AlarmRuntimeProcessor p(repo,state);
    QVERIFY(p.processBoundary(snapshot(),{rule()})); QVERIFY(p.processBatch(batch(1,true),{rule()},{200,0}));
    const alarm::AlarmAcknowledgement ack{repo.stored->state.occurrenceId,"operator-1","ack-1",{300,456}};
    QVERIFY(p.acknowledge(rule(),ack,2,[]{return true;}));
    alarm::AlarmRuntimeProcessor::State restored; alarm::AlarmRuntimeProcessor restart(repo,restored);
    QVERIFY(!restart.processBatch(batch(2,false,102),{rule()},{400,0}));
    QVERIFY(!restored.machines.begin()->second->state().synchronized);
    QVERIFY(restored.machines.begin()->second->state().acknowledged);
    auto boundary=snapshot(true); boundary.nextSequence=2; boundary.points["point-1"].receivedTime={102,0};
    QVERIFY(restart.processBoundary(boundary,{rule()})); QVERIFY(repo.stored->state.acknowledged);
    QCOMPARE(repo.transitions.size(),2); QVERIFY(restart.processBatch(batch(2,false,103),{rule()},{401,0}));
    QCOMPARE(repo.transitions.size(),3); QVERIFY(repo.stored->state.acknowledged);
}
void TestAlarmRuntimeProcessor::acknowledgementRechecksPermissionAndVersion()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; alarm::AlarmRuntimeProcessor p(repo,state);
    QVERIFY(p.processBoundary(snapshot(),{rule()})); QVERIFY(p.processBatch(batch(1,true),{rule()},{200,0}));
    const alarm::AlarmAcknowledgement ack{repo.stored->state.occurrenceId,"operator-1","ack-1",{300,456}};
    int authorizationCalls=0;
    auto denied=p.acknowledge(rule(),ack,2,[&]{return ++authorizationCalls==1;});
    QVERIFY(!denied); QCOMPARE(denied.error().code,persistence::DbErrorCode::PermissionDenied);
    QCOMPARE(repo.stored->state.rowVersion,quint64(2)); QCOMPARE(repo.transitions.size(),1);
    QVERIFY(!p.acknowledge(rule(),ack,1,[]{return true;})); QVERIFY(!p.acknowledge(rule(),ack,2,{}));
    QVERIFY(p.acknowledge(rule(),ack,2,[]{return true;})); QVERIFY(p.acknowledge(rule(),ack,2,[]{return true;}));
    QCOMPARE(repo.transitions.size(),2); QCOMPARE(repo.stored->state.acknowledgedBy,QStringLiteral("operator-1"));
}
void TestAlarmRuntimeProcessor::delayBaselineSurvivesRepositoryReopen()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; auto delayed=rule(); delayed.activationDelayMillis=2000;
    {alarm::AlarmRuntimeProcessor p(repo,state); QVERIFY(p.processBoundary(snapshot(),{delayed}));
        QVERIFY(p.processBatch(batch(1,true),{delayed},{200,0}));}
    {alarm::AlarmRuntimeProcessor p(repo,state); QVERIFY(p.processBatch(batch(2,true,102),{delayed},{201,0})); QVERIFY(repo.transitions.isEmpty());}
    {alarm::AlarmRuntimeProcessor p(repo,state); QVERIFY(p.processBatch(batch(3,true,103),{delayed},{202,0})); QCOMPARE(repo.transitions.size(),1);}
}
void TestAlarmRuntimeProcessor::corruptOrMismatchedRuntimeRecordsAreRejected()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; alarm::AlarmRuntimeProcessor p(repo,state);
    QVERIFY(p.processBoundary(snapshot(),{rule()})); auto original=*repo.stored;
    QVERIFY(alarm::validateAlarmRuntimeRecord(original)); auto changed=original; changed.state.active=true;
    QVERIFY(!alarm::validateAlarmRuntimeRecord(changed)); changed=original; changed.checkpointBytes[45]^=1;
    QVERIFY(!alarm::validateAlarmRuntimeRecord(changed)); changed=original; changed.rule.ruleVersion="other";
    QVERIFY(!alarm::validateAlarmRuntimeRecord(changed));
    auto encoded=alarm::encodeAlarmRuntimeRecord(original); alarm::AlarmRuntimeRecord decoded;
    QVERIFY(alarm::decodeAlarmRuntimeRecord(encoded,&decoded)); auto json=QJsonDocument::fromJson(encoded).object(); json["schemaVersion"]=2;
    QVERIFY(!alarm::decodeAlarmRuntimeRecord(QJsonDocument(json).toJson(QJsonDocument::Compact),&decoded));
}
void TestAlarmRuntimeProcessor::sourceSemanticsAndBackupRoundTrip()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; auto qualityRule=rule(); qualityRule.kind=alarm::AlarmConditionKind::QualityAbnormal;
    auto initial=snapshot(); initial.points["point-1"].value=quint64(18446744073709551614ULL);
    alarm::AlarmRuntimeProcessor p(repo,state); QVERIFY(p.processBoundary(initial,{qualityRule}));
    auto update=batch(1,false); update.updates[0].point.value=quint64(18446744073709551614ULL); update.updates[0].point.quality.test=true;
    QVERIFY(p.processBatch(update,{qualityRule},{200,123})); QCOMPARE(repo.transitions.size(),1);
    auto event=repo.transitions.first(); auto encoded=alarm::encodeAlarmTransitionRecord(event); alarm::AlarmTransitionRecord decoded;
    QVERIFY(alarm::decodeAlarmTransitionRecord(encoded,&decoded));
    QCOMPARE(std::get<quint64>(decoded.transition.point.value),quint64(18446744073709551614ULL));
    QCOMPARE(decoded.transition.point.sourceTime->instant.nanos,quint32(123456789));
    QCOMPARE(decoded.transition.point.quality.raw->bits,quint64(0x1234));
    auto bad=event; bad.transition.identity.nodeId="other-node"; QVERIFY(alarm::encodeAlarmTransitionRecord(bad).isEmpty());
    alarm::AlarmAcknowledgement operation{repo.stored->state.occurrenceId,"operator-1","shelve-1",{300,0}};
    operation.shelving=alarm::AlarmShelving{operation.occurrenceId,"shelve-1","operator-1",QStringLiteral("检修"),{300,0},{1200,0}};
    QVERIFY(!p.acknowledge(qualityRule,operation,repo.stored->state.rowVersion,[]{return false;}));
    QVERIFY(p.acknowledge(qualityRule,operation,repo.stored->state.rowVersion,[]{return true;}));
    QCOMPARE(repo.transitions.size(),1);QVERIFY(repo.stored->state.shelving);
    auto stateBytes=project::AlarmRuntimePackageCodec::encodeState(*repo.stored);
    std::optional<alarm::AlarmRuntimeRecord> restored;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(stateBytes,project::ProjectPackageImportMode::BackupRestore,&restored)); QVERIFY(restored);
    QCOMPARE(restored->checkpointBytes,repo.stored->checkpointBytes);
    QCOMPARE(restored->state.shelving->reason,QStringLiteral("检修"));
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(stateBytes,project::ProjectPackageImportMode::Clone,&restored)); QVERIFY(!restored);
    auto transitionBytes=project::AlarmRuntimePackageCodec::encodeTransition(event); std::optional<alarm::AlarmTransitionRecord> transition;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(transitionBytes,project::ProjectPackageImportMode::BackupRestore,&transition)); QVERIFY(transition);
    QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(transitionBytes,project::ProjectPackageImportMode::Clone,&transition)); QVERIFY(!transition);
    QCOMPARE(project::AlarmRuntimePackageCodec::stateDescriptor().coverage,QVector<project::PackageCoverage>{project::PackageCoverage::FullBackup});
}
void TestAlarmRuntimeProcessor::boundariesNeverInventTransitionsAndGenerationChangeRequiresSync()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; alarm::AlarmRuntimeProcessor p(repo,state);
    QVERIFY(p.processBoundary(snapshot(true),{rule()})); QVERIFY(repo.stored->state.active); QVERIFY(repo.transitions.isEmpty());
    auto changed=batch(1,false); changed.updates[0].point.sourceGeneration=8;
    QVERIFY(!p.processBatch(changed,{rule()},{200,0})); QVERIFY(!repo.stored->state.synchronized); QVERIFY(repo.transitions.isEmpty());
    QVERIFY(p.markStale(u"project-1",u"node-1"));
}
void TestAlarmRuntimeProcessor::publicationRetiresOldRevisionForEveryNode()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State state; alarm::AlarmRuntimeProcessor p(repo,state);
    QVERIFY(p.processBoundary(snapshot(),{rule()}));
    auto other=rule(); other.nodeId="node-2"; other.ruleId="other-rule";
    auto retired=std::make_unique<alarm::AlarmStateMachine>(other);
    auto identity=snapshot().identity; identity.nodeId="node-2";
    const auto before=retired->prepareBoundary({identity,0,"old-boundary",alarm::AlarmInputOrigin::Live,point(false)});
    QVERIFY(retired->commit(before)); state.machines.emplace("retired-other-node",std::move(retired));
    QCOMPARE(state.machines.size(),size_t(2));
    auto current=rule(); current.nodeId="node-2"; current.configRevision="revision-2";
    auto boundary=snapshot(); boundary.identity.nodeId="node-2"; boundary.identity.configRevision="revision-2";
    QVERIFY(p.processBoundary(boundary,{current})); QCOMPARE(state.machines.size(),size_t(1));
    QCOMPARE(state.machines.begin()->second->rule().configRevision,QStringLiteral("revision-2"));
}
QTEST_GUILESS_MAIN(TestAlarmRuntimeProcessor)
#include "test_alarm_runtime_processor.moc"
