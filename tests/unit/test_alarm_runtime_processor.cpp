#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"

#include "powercommscada/alarm/ObservationRecovery.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QSet>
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
class Repository : public alarm::IAlarmRuntimeRepository {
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
class AtomicRepository final : public Repository {
public:
    QHash<QString,alarm::AlarmRuntimeRecord> states;
    QVector<qsizetype> groupSizes;
    qsizetype failAttempt=0;
    bool unknownAfterCommit=false,sequenceMode=false;
    std::function<void()> beforeGroup;
    persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>> findState(const alarm::AlarmRule &r) override {
        const auto found=states.constFind(r.ruleId);
        return persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>>::success(
            found==states.cend()?std::nullopt:std::optional<alarm::AlarmRuntimeRecord>(*found));
    }
    persistence::DbResult<void> replaceState(const alarm::AlarmRuntimeRecord &r,quint64 expected,
        const std::optional<alarm::AlarmTransition> &transition) override {
        stored=states.contains(r.rule.ruleId)?std::optional<alarm::AlarmRuntimeRecord>(states.value(r.rule.ruleId)):std::nullopt;
        const auto result=Repository::replaceState(r,expected,transition);
        if(result)states.insert(r.rule.ruleId,r);
        return result;
    }
    qsizetype maximumAtomicWrites() const override { return alarm::MaximumAlarmAtomicWrites; }
    qsizetype maximumSequentialWrites() const override { return sequenceMode?alarm::MaximumAlarmAtomicWrites:1; }
    persistence::DbResult<void> replaceSequenceGuarded(const QVector<alarm::AlarmRuntimeWrite> &writes,const std::function<bool()> &current={}) override { return replaceGroup(writes,current,true); }
    persistence::DbResult<void> replaceStatesGuarded(const QVector<alarm::AlarmRuntimeWrite> &writes,
        const std::function<bool()> &current={}) override {
        return replaceGroup(writes,current,false);
    }
    persistence::DbResult<void> replaceGroup(const QVector<alarm::AlarmRuntimeWrite> &writes,const std::function<bool()> &current,bool sequential) {
        using R=persistence::DbResult<void>;
        groupSizes.append(writes.size());
        if(beforeGroup)beforeGroup();
        if(writes.isEmpty()||writes.size()>maximumAtomicWrites()||groupSizes.size()==failAttempt||(current&&!current()))
            return R::failure({persistence::DbErrorCode::Unavailable,{},"TEST_ATOMIC_FAILURE",true});
        AtomicRepository pending;pending.states=states;pending.stored=stored;pending.transitions=transitions;
        QSet<QString> rules;
        for(const auto &write:writes){
            if(!sequential&&rules.contains(write.candidate.rule.ruleId))
                return R::failure({persistence::DbErrorCode::Conflict,{},"TEST_REPEATED_RULE",false});
            rules.insert(write.candidate.rule.ruleId);
            const auto result=pending.replaceState(write.candidate,write.expectedRowVersion,write.transition);
            if(!result)return result;
        }
        states=std::move(pending.states);stored=std::move(pending.stored);transitions=std::move(pending.transitions);
        if(unknownAfterCommit)return R::failure({persistence::DbErrorCode::CommitResultUnknown,{},"TEST_COMMIT_UNKNOWN",true});
        return R::success();
    }
};
realtime::PointPartitionBatch alternatingBatch(qsizetype count)
{
    auto result=batch(1,true);result.updates.clear();
    for(qsizetype i=1;i<=count;++i)result.updates.append({quint64(i),point(i%2!=0,100+i)});
    return result;
}
struct RuleGroup {
    QVector<alarm::AlarmRule> rules;
    realtime::PointPartitionSnapshot initial=snapshot();
    realtime::PointPartitionBatch changes=batch(1,true);
    explicit RuleGroup(qsizetype count){
        initial.points.clear();changes.updates.clear();
        for(qsizetype i=1;i<=count;++i){
            auto r=rule();r.ruleId=QStringLiteral("rule-%1").arg(i);r.pointId=QStringLiteral("point-%1").arg(i);
            auto p=point(false);p.pointId=r.pointId;initial.points.insert(p.pointId,p);
            p.value=true;p.receivedTime={101,999};changes.updates.append({quint64(i),p});rules.append(r);
        }
    }
};
}
class TestAlarmRuntimeProcessor : public QObject {
    Q_OBJECT
private slots:
    void coverageBoundaryPreservesRealSamplesAndMissingOperands();
    void orderedCoverageEvidenceDoesNotReplayBaseline();
    void unrelatedObservationsKeepEvidenceAndSkipMachines();
    void independentEvidenceWritesOnlyCommittedGroups();
    void capacityBoundaryTailUpdateAndRecoveryRecords();
    void maintenancePreservesRecordingAndBlocksActions();
    void compoundDelayAndBackupKeepOriginalConditions();
    void heartbeatTransactionsNeverNotifyControl();
    void elapsedDelayRequiresFenceAndAtomicPersistence();
    void persistBeforeInstallAndFailedWriteDoesNotAdvance();
    void restoreStaleNeedsBoundaryAndRetainsAcknowledgement();
    void acknowledgementRechecksPermissionAndVersion();
    void delayBaselineSurvivesRepositoryReopen();
    void corruptOrMismatchedRuntimeRecordsAreRejected();
    void sourceSemanticsAndBackupRoundTrip();
    void boundariesNeverInventTransitionsAndGenerationChangeRequiresSync();
    void publicationRetiresOldRevisionForEveryNode();
    void capturesOnlyExactOwnerBoundaryWithoutRestoringOrWriting();
    void orderedChainsKeepEveryTransitionAndAtomicPrefix();
    void atomicGroupPreservesEveryFlipAndObserverState();
    void atomicGroupFailurePreservesOnlyEarlierCommittedGroups();
    void atomicUnknownCommitDoesNotInstallOrNotify();
    void atomicGenerationChangePersistsStaleWithoutInventingTransition();
    void atomicRepeatedRuleRetainsSameTimestampQualityChanges();
    void atomicBoundaryGroupsStayBoundedAndCaptureOnlyCommittedState();
    void atomicBoundaryFailurePreservesOnlyCommittedPrefix();
    void atomicBoundaryCasConflictRollsBackWholeGroup();
    void atomicBoundaryUnknownCommitCannotBecomeCaptureEvidence();
    void atomicBoundaryCompositeUsesPreparedSourcesAcrossGroups();
    void atomicBoundaryRetiresEveryOldNodeBeforeCurrentGroup();
};
void TestAlarmRuntimeProcessor::capacityBoundaryTailUpdateAndRecoveryRecords()
{
    QElapsedTimer elapsed;elapsed.start();
    RuleGroup group(alarm::MaximumAlarmRuntimeRules);AtomicRepository repo;
    alarm::AlarmRuntimeProcessor::State owner;int notifications=0;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++notifications;});
    const auto baseline=processor.processBoundary(group.initial,group.rules);
    QVERIFY2(baseline,baseline?"":qPrintable(baseline.error().diagnosticCode));
    QCOMPARE(owner.machines.size(),size_t(alarm::MaximumAlarmRuntimeRules));
    QCOMPARE(repo.states.size(),alarm::MaximumAlarmRuntimeRules);QCOMPARE(notifications,0);
    const auto capture=processor.captureBoundary(group.initial,group.rules);QVERIFY(capture);
    QCOMPARE(capture.value().size(),alarm::MaximumAlarmRuntimeRules);
    alarm::ObservationRecoveryReport report;
    report.startBoundaryId="start";report.endBoundaryId="end";report.streamId="raw-stream";
    report.fromSequence=2;report.throughSequence=2;report.inputSha256=QByteArray(64,'a');report.ruleSha256=QByteArray(64,'b');
    report.rawInputComplete=true;report.rulesComplete=true;report.states=capture.value();
    alarm::ObservationRecoveryOperation operation{"operation","project-1","node-1",{100,0},QByteArray(64,'a'),QByteArray(64,'b'),report};
    const auto bytes=alarm::encodeObservationRecoveryOperation(operation);QVERIFY(bytes.size()>2*1024*1024);
    alarm::ObservationRecoveryOperation decoded;QVERIFY(alarm::decodeObservationRecoveryOperation(bytes,&decoded));
    QCOMPARE(decoded.report.states.size(),alarm::MaximumAlarmRuntimeRules);
    alarm::ObservationRecoveryInstallation receipt{"installation","operation","project-1","node-1",QByteArray(64,'a'),{},"raw-stream",2,2,1};
    for(const auto &record:capture.value()){
        alarm::AlarmStateMachine stale(record.rule);QVERIFY(stale.restoreStale(record.checkpointBytes));
        receipt.states.append({record.rule,stale.state(),stale.checkpoint()});
    }
    const auto receiptBytes=alarm::encodeObservationRecoveryInstallation(receipt);QVERIFY(receiptBytes.size()>2*1024*1024);
    alarm::ObservationRecoveryInstallation restored;QVERIFY(alarm::decodeObservationRecoveryInstallation(receiptBytes,&restored));
    QCOMPARE(restored.states.size(),alarm::MaximumAlarmRuntimeRules);
    auto tail=group.changes;tail.updates={group.changes.updates.last()};
    QVERIFY(processor.processBatch(tail,group.rules,{101,999}));
    QVERIFY(repo.states[group.rules.last().ruleId].state.active);QVERIFY(!repo.states[group.rules.first().ruleId].state.active);
    QCOMPARE(notifications,1);
    auto excess=group.rules;auto extra=rule();extra.ruleId="overflow";excess.append(extra);
    QVERIFY(!processor.processBoundary(group.initial,excess));
    QCOMPARE(owner.machines.size(),size_t(alarm::MaximumAlarmRuntimeRules));
    qInfo()<<"capacity rules"<<group.rules.size()<<"recovery bytes"<<bytes.size()<<"installation bytes"<<receiptBytes.size()<<"elapsed ms"<<elapsed.elapsed();
}
void TestAlarmRuntimeProcessor::orderedChainsKeepEveryTransitionAndAtomicPrefix()
{
    for(const int mode:{0,1,2}){
        AtomicRepository repo;repo.sequenceMode=true;alarm::AlarmRuntimeProcessor::State owner;QVector<quint64> notifications;
        alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &transition,quint64){
            const auto &state=owner.machines.begin()->second->state();
            QCOMPARE(state.lastSequence,transition.sequence);QCOMPARE(state.active,transition.kind==alarm::AlarmTransitionKind::Activated);
            QVERIFY(repo.transitions.size()>=qsizetype(transition.sequence));notifications.append(transition.sequence);
        });
        QVERIFY(processor.processBoundary(snapshot(),{rule()}));repo.groupSizes.clear();
        repo.failAttempt=mode==1?2:0;repo.unknownAfterCommit=mode==2;
        const auto result=processor.processBatch(alternatingBatch(70),{rule()},{200,0});
        if(mode==2){QVERIFY(!result);QCOMPARE(notifications.size(),0);QCOMPARE(owner.machines.begin()->second->state().lastSequence,quint64(0));QCOMPARE(repo.transitions.size(),32);continue;}
        if(mode==1){QVERIFY(!result);QCOMPARE(notifications.size(),32);QCOMPARE(repo.transitions.size(),32);
            repo.failAttempt=0;QVERIFY(processor.processBatch(alternatingBatch(70),{rule()},{200,0}));}
        else {QVERIFY(result);QCOMPARE(repo.groupSizes,(QVector<qsizetype>{32,32,6}));}
        QCOMPARE(repo.transitions.size(),70);QCOMPARE(notifications.size(),70);
        for(int i=0;i<70;++i)QCOMPARE(notifications[i],quint64(i+1));
        QVERIFY(processor.processBatch(alternatingBatch(70),{rule()},{200,0}));QCOMPARE(notifications.size(),70);
    }
}
void TestAlarmRuntimeProcessor::atomicGroupPreservesEveryFlipAndObserverState()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;QVector<quint64> notifications;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &transition,quint64 epoch){
        QCOMPARE(epoch,quint64(1));
        // A repeated rule flushes before the next write. Action consumers see
        // each persisted intermediate recovery/occurrence in source order.
        QCOMPARE(repo.transitions.size(),qsizetype(transition.sequence));
        QCOMPARE(repo.stored->state.rowVersion,transition.sequence+1);
        const auto &current=owner.machines.begin()->second->state();
        QCOMPARE(current.lastSequence,transition.sequence);
        QCOMPARE(current.rowVersion,transition.sequence+1);
        QCOMPARE(current.active,transition.kind==alarm::AlarmTransitionKind::Activated);
        notifications.append(transition.sequence);
    });
    QVERIFY(processor.processBoundary(snapshot(),{rule()}));repo.groupSizes.clear();
    repo.beforeGroup=[&]{QCOMPARE(owner.machines.begin()->second->state().rowVersion,quint64(repo.groupSizes.size()));
        QCOMPARE(repo.transitions.size(),repo.groupSizes.size()-1);};
    const auto result=processor.processBatch(alternatingBatch(3),{rule()},{200,0});
    QVERIFY(result);QCOMPARE(result.value(),qsizetype(3));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{1,1,1}));
    QCOMPARE(notifications,(QVector<quint64>{1,2,3}));
    QCOMPARE(repo.transitions[0].transition.kind,alarm::AlarmTransitionKind::Activated);
    QCOMPARE(repo.transitions[1].transition.kind,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(repo.transitions[2].transition.kind,alarm::AlarmTransitionKind::Activated);
    repo.beforeGroup={};
    QVERIFY(processor.processBatch(alternatingBatch(3),{rule()},{200,0}));
    QCOMPARE(repo.groupSizes.size(),3);QCOMPARE(notifications.size(),3);
}
void TestAlarmRuntimeProcessor::atomicGroupFailurePreservesOnlyEarlierCommittedGroups()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;QVector<quint64> notifications;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &transition,quint64){notifications.append(transition.sequence);});
    const RuleGroup group(65);
    QVERIFY(processor.processBoundary(group.initial,group.rules));repo.groupSizes.clear();repo.failAttempt=2;
    QVERIFY(!processor.processBatch(group.changes,group.rules,{300,0}));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{32,32}));
    QCOMPARE(repo.transitions.size(),32);QCOMPARE(notifications.size(),32);
    for(const auto &entry:owner.machines){
        const int index=entry.second->rule().ruleId.mid(5).toInt();
        QCOMPARE(entry.second->state().lastSequence,index<=32?quint64(index):quint64(0));
        QCOMPARE(entry.second->state().rowVersion,index<=32?quint64(2):quint64(1));
    }
    repo.failAttempt=0;QVERIFY(processor.processBatch(group.changes,group.rules,{300,0}));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{32,32,32,1}));
    QCOMPARE(repo.transitions.size(),65);QCOMPARE(notifications.size(),65);
    for(qsizetype i=0;i<65;++i)QCOMPARE(notifications[i],quint64(i+1));
    for(const auto &entry:owner.machines)QCOMPARE(entry.second->state().rowVersion,quint64(2));
}
void TestAlarmRuntimeProcessor::atomicUnknownCommitDoesNotInstallOrNotify()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;int notifications=0;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++notifications;});
    const RuleGroup group(3);
    QVERIFY(processor.processBoundary(group.initial,group.rules));repo.groupSizes.clear();repo.unknownAfterCommit=true;
    const auto result=processor.processBatch(group.changes,group.rules,{200,0});
    QVERIFY(!result);QCOMPARE(result.error().code,persistence::DbErrorCode::CommitResultUnknown);
    QCOMPARE(repo.transitions.size(),3);
    for(const auto &entry:owner.machines){
        QCOMPARE(repo.states.value(entry.second->rule().ruleId).state.rowVersion,quint64(2));
        QCOMPARE(entry.second->state().rowVersion,quint64(1));QCOMPARE(entry.second->state().lastSequence,quint64(0));
    }
    QCOMPARE(notifications,0);
}
void TestAlarmRuntimeProcessor::atomicGenerationChangePersistsStaleWithoutInventingTransition()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;QVector<quint64> notifications;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &transition,quint64){notifications.append(transition.sequence);});
    QVERIFY(processor.processBoundary(snapshot(),{rule()}));repo.groupSizes.clear();
    auto updates=alternatingBatch(3);updates.updates[2].point.sourceGeneration=8;
    const auto result=processor.processBatch(updates,{rule()},{200,0});
    QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("ALARM_RESYNC_REQUIRED"));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{1,1,1}));QCOMPARE(notifications,(QVector<quint64>{1,2}));
    QCOMPARE(repo.transitions.size(),2);QVERIFY(!repo.stored->state.synchronized);
    QVERIFY(!owner.machines.begin()->second->state().synchronized);
}
void TestAlarmRuntimeProcessor::atomicRepeatedRuleRetainsSameTimestampQualityChanges()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;QVector<bool> quality;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &transition,quint64){
        quality.append(transition.point.quality.test);
        QCOMPARE(owner.machines.begin()->second->state().lastPoint->quality.test,transition.point.quality.test);
    });
    auto r=rule();r.kind=alarm::AlarmConditionKind::QualityAbnormal;
    QVERIFY(processor.processBoundary(snapshot(),{r}));repo.groupSizes.clear();auto updates=alternatingBatch(3);
    for(qsizetype i=0;i<updates.updates.size();++i){
        auto &p=updates.updates[i].point;p.value=false;p.receivedTime={101,999};p.quality.test=i%2==0;
    }
    QVERIFY(processor.processBatch(updates,{r},{200,0}));
    QCOMPARE(quality,(QVector<bool>{true,false,true}));QCOMPARE(repo.transitions.size(),3);
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{1,1,1}));
    QCOMPARE(repo.stored->state.lastSequence,quint64(3));
}
void TestAlarmRuntimeProcessor::atomicBoundaryGroupsStayBoundedAndCaptureOnlyCommittedState()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;int notifications=0;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++notifications;});
    RuleGroup group(65);
    for(auto &p:group.initial.points)p.value=true;
    repo.beforeGroup=[&]{
        const qsizetype committed=qMin<qsizetype>((repo.groupSizes.size()-1)*32,65);
        QCOMPARE(repo.states.size(),committed);
        QVERIFY(!processor.captureBoundary(group.initial,group.rules));
        for(const auto &entry:owner.machines){
            const auto index=entry.second->rule().ruleId.mid(5).toInt();
            QCOMPARE(entry.second->state().rowVersion,index<=committed?quint64(1):quint64(0));
        }
    };
    const auto result=processor.processBoundary(group.initial,group.rules);
    QVERIFY(result);QCOMPARE(result.value(),qsizetype(65));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{32,32,1}));
    QCOMPARE(repo.states.size(),65);QCOMPARE(notifications,0);QVERIFY(repo.transitions.isEmpty());
    const auto captured=processor.captureBoundary(group.initial,group.rules);
    QVERIFY(captured);QCOMPARE(captured.value().size(),65);
    for(const auto &r:captured.value()){
        QCOMPARE(r.checkpointBytes,repo.states.value(r.rule.ruleId).checkpointBytes);
        QVERIFY(r.state.synchronized);QVERIFY(r.state.active);QCOMPARE(r.state.lastSequence,quint64(0));
    }
}
void TestAlarmRuntimeProcessor::atomicBoundaryFailurePreservesOnlyCommittedPrefix()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;
    alarm::AlarmRuntimeProcessor processor(repo,owner);
    const RuleGroup group(65);repo.failAttempt=2;
    const auto result=processor.processBoundary(group.initial,group.rules);
    QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("TEST_ATOMIC_FAILURE"));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{32,32}));QCOMPARE(repo.states.size(),32);
    for(const auto &entry:owner.machines){
        const auto index=entry.second->rule().ruleId.mid(5).toInt();
        QCOMPARE(entry.second->state().rowVersion,index<=32?quint64(1):quint64(0));
        QCOMPARE(entry.second->state().synchronized,index<=32);
    }
    QVERIFY(!processor.captureBoundary(group.initial,group.rules));QVERIFY(repo.transitions.isEmpty());
    repo.failAttempt=0;
    QVERIFY(processor.processBoundary(group.initial,group.rules));
    QVERIFY(processor.captureBoundary(group.initial,group.rules));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{32,32,32,32,1}));
}
void TestAlarmRuntimeProcessor::atomicBoundaryUnknownCommitCannotBecomeCaptureEvidence()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;int notifications=0;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++notifications;});
    RuleGroup group(3);for(auto &p:group.initial.points)p.value=true;
    repo.unknownAfterCommit=true;
    const auto result=processor.processBoundary(group.initial,group.rules);
    QVERIFY(!result);QCOMPARE(result.error().code,persistence::DbErrorCode::CommitResultUnknown);
    QCOMPARE(repo.states.size(),3);QCOMPARE(repo.groupSizes,(QVector<qsizetype>{3}));
    for(const auto &entry:owner.machines){
        QCOMPARE(repo.states.value(entry.second->rule().ruleId).state.rowVersion,quint64(1));
        QCOMPARE(entry.second->state().rowVersion,quint64(0));QVERIFY(!entry.second->state().synchronized);
    }
    QVERIFY(!processor.captureBoundary(group.initial,group.rules));
    QCOMPARE(notifications,0);QVERIFY(repo.transitions.isEmpty());
    // A fresh owner must read back the durable original checkpoints before a
    // new confirmed boundary can become capture evidence.
    repo.unknownAfterCommit=false;alarm::AlarmRuntimeProcessor::State reopened;
    alarm::AlarmRuntimeProcessor fresh(repo,reopened);
    QVERIFY(!fresh.captureBoundary(group.initial,group.rules));
    QVERIFY(fresh.processBoundary(group.initial,group.rules));
    const auto captured=fresh.captureBoundary(group.initial,group.rules);QVERIFY(captured);
    for(const auto &r:captured.value()){QCOMPARE(r.state.rowVersion,quint64(2));QVERIFY(r.state.active);}
}
void TestAlarmRuntimeProcessor::atomicBoundaryCasConflictRollsBackWholeGroup()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;
    alarm::AlarmRuntimeProcessor processor(repo,owner);
    const RuleGroup group(3);QVERIFY(processor.processBoundary(group.initial,group.rules));
    repo.groupSizes.clear();
    const auto source=group.rules[1];
    alarm::AlarmStateMachine concurrent(source);
    QVERIFY(concurrent.restoreStale(repo.states.value(source.ruleId).checkpointBytes));
    auto changed=group.initial;changed.points[source.pointId].value=true;
    const auto prepared=concurrent.prepareBoundary({changed.identity,0,"concurrent-boundary",
        alarm::AlarmInputOrigin::Live,changed.points[source.pointId]});
    QVERIFY(concurrent.commit(prepared));
    const alarm::AlarmRuntimeRecord newer{source,concurrent.state(),concurrent.checkpoint()};
    QVERIFY(alarm::validateAlarmRuntimeRecord(newer));repo.states.insert(source.ruleId,newer);
    const auto result=processor.processBoundary(changed,group.rules);
    QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("TEST_CAS"));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{3}));
    QCOMPARE(repo.states.value(group.rules.first().ruleId).state.rowVersion,quint64(1));
    QCOMPARE(repo.states.value(source.ruleId).checkpointBytes,newer.checkpointBytes);
    for(const auto &entry:owner.machines)QCOMPARE(entry.second->state().rowVersion,quint64(1));
    QVERIFY(!processor.captureBoundary(changed,group.rules));QVERIFY(repo.transitions.isEmpty());
}
void TestAlarmRuntimeProcessor::atomicBoundaryCompositeUsesPreparedSourcesAcrossGroups()
{
    for(const qsizetype count:{qsizetype(2),qsizetype(32)}){
        AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;int notifications=0;
        alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++notifications;});
        RuleGroup group(count);for(auto &p:group.initial.points)p.value=true;
        auto composite=group.rules.first();composite.ruleId="combined";composite.kind=alarm::AlarmConditionKind::CrossPoint;composite.severity="warning";
        for(const auto &source:{group.rules.first(),group.rules.last()})
            composite.inputs.append({source.ruleId,source.pointId,source.bindingId,source.channelId});
        group.rules.prepend(composite); // Input directory order must not precede source preparation.
        const auto result=processor.processBoundary(group.initial,group.rules);
        QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QCOMPARE(result.value(),count+1);
        QCOMPARE(repo.groupSizes,count==2?QVector<qsizetype>{3}:(QVector<qsizetype>{32,1}));
        const auto combined=repo.states.value(composite.ruleId);
        QVERIFY(combined.state.synchronized);QVERIFY(combined.state.active);QVERIFY(!combined.state.indeterminate);
        QVERIFY(combined.state.composite);QCOMPARE(combined.state.composite->operands.size(),2);
        for(const auto &operand:combined.state.composite->operands)
            QCOMPARE(operand.checkpoint,repo.states.value(operand.rule.ruleId).checkpointBytes);
        QCOMPARE(notifications,0);QVERIFY(repo.transitions.isEmpty());
        QVERIFY(processor.captureBoundary(group.initial,group.rules));
    }
}
void TestAlarmRuntimeProcessor::atomicBoundaryRetiresEveryOldNodeBeforeCurrentGroup()
{
    AtomicRepository repo;alarm::AlarmRuntimeProcessor::State owner;
    alarm::AlarmRuntimeProcessor processor(repo,owner);
    QVERIFY(processor.processBoundary(snapshot(),{rule()}));
    auto other=rule();other.nodeId="node-2";other.ruleId="other-rule";
    auto otherSnapshot=snapshot();otherSnapshot.identity.nodeId=other.nodeId;
    QVERIFY(processor.processBoundary(otherSnapshot,{other}));
    QCOMPARE(owner.machines.size(),size_t(2));repo.groupSizes.clear();
    auto current=rule();current.ruleId="new-rule";current.configRevision="revision-2";
    auto currentSnapshot=snapshot();currentSnapshot.identity.configRevision=current.configRevision;
    QVector<QString> retired;
    repo.beforeWrite=[&]{
        // Retirement stays in the original map order, ahead of any current
        // baseline group, and includes the other node in this project.
        QVERIFY(repo.groupSizes.isEmpty());
        QVERIFY(repo.stored);retired.append(repo.stored->rule.ruleId);
    };
    repo.beforeGroup=[&]{
        QCOMPARE(retired,(QVector<QString>{"other-rule","rule-1"}));
        QVERIFY(!repo.states.value("rule-1").state.synchronized);
        QVERIFY(!repo.states.value("other-rule").state.synchronized);
        QCOMPARE(owner.machines.size(),size_t(1));
        QCOMPARE(owner.machines.begin()->second->rule().configRevision,current.configRevision);
    };
    QVERIFY(processor.processBoundary(currentSnapshot,{current}));
    QCOMPARE(repo.groupSizes,(QVector<qsizetype>{1}));
    QVERIFY(processor.captureBoundary(currentSnapshot,{current}));
}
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
void TestAlarmRuntimeProcessor::elapsedDelayRequiresFenceAndAtomicPersistence()
{
    Repository repo; alarm::AlarmRuntimeProcessor::State owner;
    int notifications=0;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++notifications;});
    auto r=rule();r.activationDelayMillis=1000;
    QVERIFY(!processor.processElapsed(r,1,1000,{300,0},[]{return true;}));
    QVERIFY(owner.machines.empty());
    QVERIFY(processor.processBoundary(snapshot(),{r}));
    QVERIFY(processor.processBatch(batch(1,true),{r},{200,0}));
    const auto before=*repo.stored;
    QVERIFY(!processor.processElapsed(r,before.state.rowVersion,1000,{300,0},{}));
    int calls=0;
    QVERIFY(!processor.processElapsed(r,before.state.rowVersion,1000,{300,0},[&]{return ++calls==1;}));
    QCOMPARE(repo.stored->state.rowVersion,before.state.rowVersion);
    repo.fail=true;
    QVERIFY(!processor.processElapsed(r,before.state.rowVersion,1000,{300,0},[]{return true;}));
    QCOMPARE(repo.stored->checkpointBytes,before.checkpointBytes);
    repo.fail=false;
    const auto result=processor.processElapsed(r,before.state.rowVersion,1000,{300,0},[]{return true;});
    QVERIFY(result);QVERIFY(result.value());QCOMPARE(repo.transitions.size(),1);
    QVERIFY(repo.stored->state.active);QCOMPARE(notifications,0);
    const auto encoded=alarm::encodeAlarmTransitionRecord(repo.transitions.first());
    QVERIFY(!encoded.isEmpty());alarm::AlarmTransitionRecord decoded;
    QVERIFY(alarm::decodeAlarmTransitionRecord(encoded,&decoded));
    QCOMPARE(decoded.transition.inputId,QStringLiteral("alarm-delay"));
    const auto repeated=processor.processElapsed(r,repo.stored->state.rowVersion,2000,{301,0},[]{return true;});
    QVERIFY(repeated);QVERIFY(!repeated.value());QCOMPARE(repo.transitions.size(),1);
}

void TestAlarmRuntimeProcessor::heartbeatTransactionsNeverNotifyControl()
{
    Repository repo;alarm::AlarmRuntimeProcessor::State owner;int actions=0;
    alarm::AlarmRuntimeProcessor processor(repo,owner,[&](const auto &,quint64){++actions;});
    auto r=rule();r.kind=alarm::AlarmConditionKind::HeartbeatTimeout;r.severity="warning";r.activationDelayMillis=1000;
    QVERIFY(processor.processBoundary(snapshot(),{r}));
    QVERIFY(processor.processBatch(batch(1,false),{r},{101,999}));
    const auto before=repo.stored->checkpointBytes;repo.fail=true;
    QVERIFY(!processor.processElapsed(r,repo.stored->state.rowVersion,1000,{103,0},[]{return true;}));
    QCOMPARE(repo.stored->checkpointBytes,before);repo.fail=false;
    QVERIFY(processor.processElapsed(r,repo.stored->state.rowVersion,1000,{103,0},[]{return true;}));
    QVERIFY(repo.stored->state.active);QCOMPARE(repo.transitions.size(),1);
    QVERIFY(processor.processBatch(batch(2,true,104),{r},{104,999}));
    QVERIFY(!repo.stored->state.active);QCOMPARE(repo.transitions.size(),2);QCOMPARE(actions,0);
    const auto encoded=project::AlarmRuntimePackageCodec::encodeState(*repo.stored);
    QVERIFY(!encoded.isEmpty());
    std::optional<alarm::AlarmRuntimeRecord> restored;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(encoded,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
    QCOMPARE(alarm::alarmRuleFingerprint(restored->rule),alarm::alarmRuleFingerprint(r));
    for(const auto &event:repo.transitions){
        std::optional<alarm::AlarmTransitionRecord> decoded;
        QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(project::AlarmRuntimePackageCodec::encodeTransition(event),project::ProjectPackageImportMode::BackupRestore,&decoded));QVERIFY(decoded);
    }
}

void TestAlarmRuntimeProcessor::compoundDelayAndBackupKeepOriginalConditions()
{
    Repository repo;alarm::AlarmRuntimeProcessor::State owner;
    alarm::AlarmRuntimeProcessor processor(repo,owner);
    auto r=rule();r.kind=alarm::AlarmConditionKind::Compound;r.severity="warning";r.activationDelayMillis=500;r.recoveryDelayMillis=500;
    r.combination=alarm::AlarmCombination::Any;r.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
    auto baseline=snapshot();baseline.points["point-1"].value=20.0;QVERIFY(processor.processBoundary(baseline,{r}));
    auto update=batch(1,false);update.updates[0].point.value=35.0;QVERIFY(processor.processBatch(update,{r},{101,999}));
    const auto before=repo.stored->checkpointBytes;repo.fail=true;
    QVERIFY(!processor.processElapsed(r,repo.stored->state.rowVersion,500,{102,0},[]{return true;}));QCOMPARE(repo.stored->checkpointBytes,before);repo.fail=false;
    QVERIFY(processor.processElapsed(r,repo.stored->state.rowVersion,500,{102,0},[]{return true;}));QVERIFY(repo.stored->state.active);
    update=batch(2,false,103);update.updates[0].point.value=20.0;QVERIFY(processor.processBatch(update,{r},{103,999}));
    QVERIFY(processor.processElapsed(r,repo.stored->state.rowVersion,500,{104,0},[]{return true;}));QVERIFY(!repo.stored->state.active);
    QCOMPARE(repo.transitions.size(),2);
    for(const auto &event:repo.transitions){std::optional<alarm::AlarmTransitionRecord> restored;
        QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(project::AlarmRuntimePackageCodec::encodeTransition(event),project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
        QCOMPARE(alarm::alarmRuleFingerprint(restored->rule),alarm::alarmRuleFingerprint(r));}
}

void TestAlarmRuntimeProcessor::maintenancePreservesRecordingAndBlocksActions()
{
    Repository repository; alarm::AlarmRuntimeProcessor::State state;int actions=0;
    alarm::AlarmRuntimeProcessor processor(repository,state,[&](const auto &,quint64){++actions;});
    QVERIFY(processor.processBoundary(snapshot(),{rule()}));
    alarm::AlarmAcknowledgement request;request.shelving=alarm::AlarmShelving{rule().ruleId,"maintenance","operator","检修",{101,0},{201,0},{},true};
    QVERIFY(!processor.acknowledge(rule(),request,repository.stored->state.rowVersion,[]{return false;}));
    repository.fail=true;QVERIFY(!processor.acknowledge(rule(),request,repository.stored->state.rowVersion,[]{return true;}));repository.fail=false;
    QVERIFY(!repository.stored->state.shelving);
    QVERIFY(processor.acknowledge(rule(),request,repository.stored->state.rowVersion,[]{return true;}));
    QVERIFY(!repository.stored->state.active);QVERIFY(!repository.stored->state.acknowledged);
    QVERIFY(processor.processBatch(batch(1,true,102),{rule()},{102,0}));
    QVERIFY(processor.processBatch(batch(2,false,103),{rule()},{103,0}));
    QVERIFY(processor.processBatch(batch(3,true,104),{rule()},{104,0}));
    QCOMPARE(actions,0);QCOMPARE(repository.transitions.size(),3);QVERIFY(repository.stored->state.active);
    QVERIFY(alarm::alarmShelvingActive(*repository.stored->state.shelving,repository.stored->state.occurrenceId,{100,0}));
    const auto bytes=project::AlarmRuntimePackageCodec::encodeState(*repository.stored);std::optional<alarm::AlarmRuntimeRecord> restored;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored->state.shelving->ruleScope);
    alarm::AlarmStateMachine machine(rule());QVERIFY(machine.restoreStale(restored->checkpointBytes));QVERIFY(!machine.state().synchronized);
    QVERIFY(!alarm::alarmShelvingActive(*restored->state.shelving,restored->state.occurrenceId,{201,0}));
    QVERIFY(processor.processBatch(batch(4,false,202),{rule()},{202,0}));
    QVERIFY(processor.processBatch(batch(5,true,203),{rule()},{203,0}));QCOMPARE(actions,2);QCOMPARE(repository.transitions.size(),5);
    auto changed=request;changed.shelving->ruleScope=false;QVERIFY(!processor.acknowledge(rule(),changed,repository.stored->state.rowVersion,[]{return true;}));
}
void TestAlarmRuntimeProcessor::coverageBoundaryPreservesRealSamplesAndMissingOperands()
{
    RuleGroup group(3);
    group.rules[1].activationDelayMillis = 5000;
    auto composite = group.rules[1]; composite.ruleId = "combined";
    composite.kind = alarm::AlarmConditionKind::CrossPoint; composite.severity = "warning"; composite.activationDelayMillis = 0;
    for (const auto &source : {group.rules[1], group.rules.last()})
        composite.inputs.append({source.ruleId, source.pointId, source.bindingId, source.channelId});
    group.rules.append(composite);
    const auto missing = group.rules[2];
    auto &inhibited = group.rules[0]; inhibited.severity = "warning";
    inhibited.inhibition = alarm::AlarmInhibition{missing.ruleId, missing.pointId, missing.bindingId, missing.channelId};
    QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog;
    for (const auto &point : group.initial.points)
        catalog.append({point.pointId, point.bindingId, point.channelId, "iec104", "singlePoint", 1});
    group.initial.coverage = realtime::PointCoverageSnapshot{
        PowerComm::ForwardWire::pointCoverageCatalogDigest(group.initial.identity.projectId,
            group.initial.identity.configRevision, group.initial.identity.nodeId, catalog), {}};
    for (const auto &entry : catalog) group.initial.coverage->entries.insert(entry.pointId,
        {entry, realtime::PointAvailability::Current, 1});
    group.initial.points.remove(missing.pointId);
    group.initial.coverage->entries[missing.pointId].availability = realtime::PointAvailability::MissingFirstValue;
    AtomicRepository repository; alarm::AlarmRuntimeProcessor::State state;
    alarm::AlarmRuntimeProcessor processor(repository, state);
    const auto result = processor.processBoundary(group.initial, group.rules);
    QVERIFY2(result, result ? "" : qPrintable(result.error().diagnosticCode));
    QCOMPARE(result.value(), 4);
    for (const auto &id : {inhibited.ruleId, missing.ruleId, composite.ruleId}) {
        const auto &saved = repository.states[id];
        QVERIFY(!saved.state.synchronized); QVERIFY(saved.state.indeterminate);
        QVERIFY(saved.state.coverageEvidence); QVERIFY(!saved.state.lastPoint);
        QVERIFY(alarm::validateAlarmRuntimeRecord(saved));
        alarm::AlarmRuntimeRecord decoded;
        const auto bytes = alarm::encodeAlarmRuntimeRecord(saved);
        QCOMPARE(QJsonDocument::fromJson(bytes).object()["schemaVersion"], QJsonValue(6));
        QVERIFY(alarm::decodeAlarmRuntimeRecord(bytes, &decoded));
        QCOMPARE(decoded.checkpointBytes, saved.checkpointBytes);
    }
    QVERIFY(repository.states[group.rules[1].ruleId].state.synchronized);
    QVERIFY(!repository.states[group.rules[1].ruleId].state.indeterminate);
    QVERIFY(repository.transitions.isEmpty());
    realtime::PointPartitionStore store; QVERIFY(store.installSnapshot(group.initial));
    auto healthy = group.initial.points.value(group.rules[1].pointId); healthy.value = true; healthy.receivedTime = {101, 999};
    const realtime::PointEvidenceBatch observed{store.readView().identity(), 1, store.readView().catalogDigest(),
        {{1, realtime::PointEvidenceKind::Observation, healthy.pointId, realtime::PointAvailability::Current, healthy}}};
    QVERIFY(store.applyEvidence(observed));
    const auto live = processor.processBatch({observed.identity, 1, {{1, healthy}}}, group.rules, {102, 0});
    QVERIFY2(live, live ? "" : qPrintable(live.error().diagnosticCode));
    const auto healthyBefore = repository.states[group.rules[1].ruleId];
    QVERIFY(healthyBefore.state.pendingActive); QVERIFY(*healthyBefore.state.pendingActive);
    QVERIFY(store.applyEvidence({store.readView().identity(), 1, store.readView().catalogDigest(),
        {{2, realtime::PointEvidenceKind::PointUnavailable, missing.pointId, realtime::PointAvailability::SourceUnavailable, {}}}}));
    const auto lost = processor.processCoverageBoundary(store.readView(), {missing.pointId});
    QVERIFY2(lost, lost ? "" : qPrintable(lost.error().diagnosticCode)); QCOMPARE(lost.value(), 3);
    QCOMPARE(repository.states[group.rules[1].ruleId].checkpointBytes, healthyBefore.checkpointBytes);
    auto recovered = point(true, 103); recovered.pointId = missing.pointId;
    QVERIFY(store.applyEvidence({store.readView().identity(), 1, store.readView().catalogDigest(),
        {{3, realtime::PointEvidenceKind::Baseline, missing.pointId, realtime::PointAvailability::Current, recovered}}}));
    const auto restored = processor.processCoverageBoundary(store.readView(), {missing.pointId});
    QVERIFY2(restored, restored ? "" : qPrintable(restored.error().diagnosticCode)); QCOMPARE(restored.value(), 3);
    QCOMPARE(repository.states[group.rules[1].ruleId].checkpointBytes, healthyBefore.checkpointBytes);
    QVERIFY(repository.states[missing.ruleId].state.synchronized);
    QVERIFY(!repository.states[missing.ruleId].state.coverageEvidence);
    QVERIFY(repository.transitions.isEmpty());
    // The absence of explicit directory coverage remains a whole-boundary error.
    auto legacy = group.initial; legacy.coverage.reset();
    QVERIFY(!processor.processBoundary(legacy, group.rules));
}

void TestAlarmRuntimeProcessor::orderedCoverageEvidenceDoesNotReplayBaseline()
{
    auto initial=snapshot(false);const auto original=initial.points.value("point-1");
    const PowerComm::ForwardWire::PointCoverageBinding binding{"point-1","binding-1","channel-1","iec104","singlePoint",1};
    initial.coverage=realtime::PointCoverageSnapshot{PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-1",u"revision-1",u"node-1",{binding}),
        {{"point-1",{binding,realtime::PointAvailability::Current,1}}}};
    AtomicRepository repository;alarm::AlarmRuntimeProcessor::State state;
    QVector<quint64> emitted;alarm::AlarmRuntimeProcessor processor(repository,state,[&](const auto &t,quint64){emitted.append(t.sequence);});
    QVERIFY(processor.processBoundary(initial,{rule()}));
    auto recovered=original;recovered.value=true;recovered.receivedTime={101,0};
    auto off=recovered;off.value=false;off.receivedTime={102,0};
    auto on=recovered;on.receivedTime={103,0};
    realtime::PointEvidenceBatch evidence{initial.identity,1,initial.coverage->catalogDigest,{
        {1,realtime::PointEvidenceKind::PointUnavailable,"point-1",realtime::PointAvailability::SourceUnavailable,{}},
        {2,realtime::PointEvidenceKind::Baseline,"point-1",realtime::PointAvailability::Current,recovered},
        {3,realtime::PointEvidenceKind::Observation,"point-1",realtime::PointAvailability::Current,off},
        {4,realtime::PointEvidenceKind::Observation,"point-1",realtime::PointAvailability::Current,on}}};
    const auto result=processor.processEvidence(evidence,{rule()},{104,0});QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));
    QCOMPARE(repository.states[rule().ruleId].state.lastSequence,quint64(4));
    QVERIFY(!emitted.contains(1));QVERIFY(!emitted.contains(2));QVERIFY(emitted.contains(4));
    QVERIFY(std::none_of(repository.transitions.cbegin(),repository.transitions.cend(),[](const auto &t){return t.transition.sequence<=2;}));
    const auto before=repository.states[rule().ruleId].checkpointBytes;
    evidence.changes={{5,realtime::PointEvidenceKind::Observation,"point-1",realtime::PointAvailability::Current,off},
        {7,realtime::PointEvidenceKind::Observation,"point-1",realtime::PointAvailability::Current,on}};
    QVERIFY(!processor.processEvidence(evidence,{rule()},{105,0}));
    QCOMPARE(repository.states[rule().ruleId].checkpointBytes,before); // No prefix event before sequence-gap rejection.
    QVERIFY(state.coverageInputs.value("project-1"+QString(QChar(0x1f))+"node-1")->readView().availability()==realtime::PartitionAvailability::Stale);
}

void TestAlarmRuntimeProcessor::unrelatedObservationsKeepEvidenceAndSkipMachines()
{
    auto initial=snapshot();
    auto other=point(false);
    other.pointId="other";
    initial.points.insert(other.pointId,other);
    const PowerComm::ForwardWire::PointCoverageBinding first{"point-1","binding-1","channel-1","iec104","singlePoint",1};
    const PowerComm::ForwardWire::PointCoverageBinding second{"other","binding-1","channel-1","iec104","singlePoint",1};
    initial.coverage=realtime::PointCoverageSnapshot{
        PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-1",u"revision-1",u"node-1",{first,second}),
        {{"point-1",{first,realtime::PointAvailability::Current,1}},{"other",{second,realtime::PointAvailability::Current,1}}}};
    AtomicRepository repository;
    alarm::AlarmRuntimeProcessor::State state;
    QVector<quint64> emitted;
    alarm::AlarmRuntimeProcessor processor(repository,state,[&](const auto &t,quint64){ emitted.append(t.sequence); });
    QVERIFY(processor.processBoundary(initial,{rule()}));
    const auto input=state.coverageInputs.value("project-1"+QString(QChar(0x1f))+"node-1");
    QVERIFY(input);
    const auto before=repository.states[rule().ruleId].checkpointBytes;
    realtime::PointEvidenceBatch batch{initial.identity,1,initial.coverage->catalogDigest,{}};
    const auto append=[&](quint64 sequence,const realtime::PointState &p) {
        batch.changes.append({sequence,realtime::PointEvidenceKind::Observation,p.pointId,
            realtime::PointAvailability::Current,p});
    };
    for (quint64 seq=1;seq<=256;++seq) {
        other.value=seq%2==0;
        other.receivedTime={101,quint32(seq)};
        append(seq,other);
    }
    auto result=processor.processEvidence(batch,{rule()},{102,0});
    QVERIFY(result);
    QCOMPARE(result.value(),0);
    QVERIFY(processor.advancedUnrelatedEvidence());
    QCOMPARE(input->readView().nextSequence(),quint64(257));
    const auto latest=input->readView().point(u"other");
    QVERIFY(latest);
    QCOMPARE(latest->receivedTime.nanos,quint32(256));
    QCOMPARE(repository.states[rule().ruleId].checkpointBytes,before);
    batch.changes.clear();
    append(257,other);
    append(258,point(true,103));
    append(259,other);
    append(260,point(false,103));
    append(261,other);
    result=processor.processEvidence(batch,{rule()},{104,0});
    QVERIFY(result);
    QCOMPARE(result.value(),2);
    QVERIFY(!processor.advancedUnrelatedEvidence());
    QCOMPARE(emitted,QVector<quint64>({258,260}));
    QCOMPARE(input->readView().nextSequence(),quint64(262));
    QCOMPARE(repository.states[rule().ruleId].state.lastSequence,quint64(260));
    batch.changes.clear();
    append(262,other);
    append(264,other);
    QVERIFY(!processor.processEvidence(batch,{rule()},{105,0}));
    QVERIFY(!processor.advancedUnrelatedEvidence());
    QCOMPARE(input->readView().availability(),realtime::PartitionAvailability::Stale);
    QCOMPARE(repository.transitions.size(),2);
}

void TestAlarmRuntimeProcessor::independentEvidenceWritesOnlyCommittedGroups()
{
    RuleGroup group(alarm::MaximumAlarmAtomicWrites+2);
    QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog;
    for (const auto &point:group.initial.points)
        catalog.append({point.pointId,point.bindingId,point.channelId,"iec104","singlePoint",1});
    group.initial.coverage=realtime::PointCoverageSnapshot{
        PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-1",u"revision-1",u"node-1",catalog),{}};
    for (const auto &entry:catalog)
        group.initial.coverage->entries.insert(entry.pointId,{entry,realtime::PointAvailability::Current,1});
    realtime::PointEvidenceBatch batch{group.initial.identity,1,group.initial.coverage->catalogDigest,{}};
    for (const auto &update:group.changes.updates)
        batch.changes.append({update.sequence,realtime::PointEvidenceKind::Observation,update.point.pointId,
            realtime::PointAvailability::Current,update.point});
    for (const bool failTail:{false,true}) {
        AtomicRepository repository;
        alarm::AlarmRuntimeProcessor::State state;
        QVector<quint64> emitted;
        alarm::AlarmRuntimeProcessor processor(repository,state,[&](const auto &t,quint64) { emitted.append(t.sequence); });
        QVERIFY(processor.processBoundary(group.initial,group.rules));
        repository.groupSizes.clear();
        if (failTail) repository.failAttempt=2;
        const auto result=processor.processEvidence(batch,group.rules,{102,0});
        QCOMPARE(bool(result),!failTail);
        QCOMPARE(repository.groupSizes,QVector<qsizetype>({alarm::MaximumAlarmAtomicWrites,2}));
        const auto committed=failTail ? alarm::MaximumAlarmAtomicWrites : group.rules.size();
        QCOMPARE(repository.transitions.size(),committed);
        QCOMPARE(emitted.size(),committed);
        for (qsizetype i=0;i<group.rules.size();++i) {
            const auto &stored=repository.states[group.rules[i].ruleId];
            QCOMPARE(stored.state.active,i<committed);
            if (i<committed) {
                QCOMPARE(emitted[i],quint64(i+1));
                QCOMPARE(repository.transitions[i].transition.sequence,emitted[i]);
            }
        }
        const auto input=state.coverageInputs.value("project-1"+QString(QChar(0x1f))+"node-1");
        QCOMPARE(input->readView().availability(),failTail ? realtime::PartitionAvailability::Stale
                                                           : realtime::PartitionAvailability::Current);
    }
}

QTEST_GUILESS_MAIN(TestAlarmRuntimeProcessor)
#include "test_alarm_runtime_processor.moc"
