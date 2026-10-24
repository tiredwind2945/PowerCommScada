#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
using namespace alarm;
namespace {
AlarmRule rule() {
    AlarmRule r;r.projectId="project";r.configRevision="revision";r.nodeId="node";r.pointId="point";
    r.bindingId="binding";r.channelId="channel";r.ruleId="connection";r.ruleVersion="v1";
    r.kind=AlarmConditionKind::NodeConnectionLost;r.severity="warning";r.activationDelayMillis=1000;return r;
}
AlarmConnectionEvidence evidence(quint64 epoch,bool connected,qint64 seconds=100,
    integration::forward_::ForwardSessionCloseReason reason=integration::forward_::ForwardSessionCloseReason::TransportDisconnected) {
    return {"runtime",epoch,connected,{seconds,0},connected?integration::forward_::ForwardSessionCloseReason::None:reason};
}
class Repository final:public IAlarmRuntimeRepository {
public:
    std::optional<AlarmRuntimeRecord> state;QVector<AlarmTransitionRecord> events;bool fail=false;
    persistence::DbResult<std::optional<AlarmRuntimeRecord>> findState(const AlarmRule &) override{return decltype(findState(rule()))::success(state);}
    persistence::DbResult<QVector<AlarmRuntimeRecord>> listStates(QStringView,QStringView,qsizetype,QStringView) override{return persistence::DbResult<QVector<AlarmRuntimeRecord>>::success({});}
    persistence::DbResult<QVector<AlarmTransitionRecord>> listTransitions(QStringView,QStringView,QStringView,qsizetype,quint64) override{return persistence::DbResult<QVector<AlarmTransitionRecord>>::success(events);}
    persistence::DbResult<void> replaceState(const AlarmRuntimeRecord &next,quint64 expected,const std::optional<AlarmTransition> &event) override{
        using R=persistence::DbResult<void>;
        if(fail)return R::failure({persistence::DbErrorCode::Unavailable,"injected","INJECTED",false});
        if((state?state->state.rowVersion:0)!=expected||!validateAlarmRuntimeRecord(next)||(event&&!validateAlarmTransition(next.rule,*event)))
            return R::failure({persistence::DbErrorCode::InvalidData,"invalid","INVALID",false});
        state=next;if(event)events.append({quint64(events.size()+1),next.rule,*event});return R::success();
    }
};
}
class NodeConnectionAlarmTest:public QObject {
    Q_OBJECT
private slots:
    void versionAndEvidence();
    void delayedOccurrenceConfirmationAndRecovery();
    void managementAndOldSessions();
    void restartAndBackup();
    void failedPersistenceAndNoActionObserver();
    void sharesRuntimeCapacityWithPointRules();
};
void NodeConnectionAlarmTest::versionAndEvidence(){
    auto r=rule();QVERIFY(validateAlarmRule(r));AlarmRule decoded;
    AlarmRuleRecord restored;const auto package=project::AlarmRulePackageCodec::encode({r,true,1},project::PackageCoverage::FullBackup);
    QVERIFY(project::AlarmRulePackageCodec::decode(package,project::ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(alarmRuleFingerprint(r),alarmRuleFingerprint(restored.rule));
    project::ReferenceRewriteMap rewrites;
    for(const auto &entry:{std::pair{u"project",u"project"},std::pair{u"projectRevision",u"revision"},std::pair{u"logicalPoint",u"point"},std::pair{u"sourceBinding",u"binding"},std::pair{u"channel",u"channel"},std::pair{u"alarmRule",u"connection"}})
        QVERIFY(rewrites.add(entry.first,entry.second,QString::fromUtf16(entry.second)+"-copy"));
    QVERIFY(project::AlarmRulePackageCodec::decode(package,project::ProjectPackageImportMode::Clone,rewrites,&restored));QVERIFY(!restored.enabled);QCOMPARE(restored.rule.nodeId,QStringLiteral("unassigned"));QCOMPARE(restored.rule.pointId,QStringLiteral("point-copy"));

    const auto bytes=encodeAlarmRule(r);QCOMPARE(QJsonDocument::fromJson(bytes)["schemaVersion"].toInt(),6);
    QVERIFY(decodeAlarmRule(bytes,&decoded));QCOMPARE(alarmRuleFingerprint(r),alarmRuleFingerprint(decoded));
    auto bad=QJsonDocument::fromJson(bytes).object();bad["schemaVersion"]=4;QVERIFY(!decodeAlarmRule(QJsonDocument(bad).toJson(),&decoded));
    r.activationDelayMillis=99;QVERIFY(!validateAlarmRule(r));r=rule();r.recoveryDelayMillis=1;QVERIFY(!validateAlarmRule(r));
    auto e=evidence(1,false);AlarmConnectionEvidence copy;QVERIFY(decodeAlarmConnectionEvidence(encodeAlarmConnectionEvidence(e),&copy));
    auto json=encodeAlarmConnectionEvidence(e);json["sessionEpoch"]="01";QVERIFY(!decodeAlarmConnectionEvidence(json,&copy));
    json=encodeAlarmConnectionEvidence(e);json["connected"]=true;QVERIFY(!decodeAlarmConnectionEvidence(json,&copy));
}
void NodeConnectionAlarmTest::delayedOccurrenceConfirmationAndRecovery(){
    AlarmStateMachine machine(rule());
    QCOMPARE(machine.prepareConnection(evidence(1,false),{100,0}).decision,AlarmDecision::DuplicateOrOld);
    auto next=machine.prepareConnection(evidence(1,true),{100,0});QVERIFY(!next.transition);QVERIFY(machine.commit(next));
    next=machine.prepareConnection(evidence(1,false,101),{101,0});QVERIFY(machine.commit(next));QVERIFY(machine.state().pendingActive);
    QCOMPARE(machine.prepareElapsed(machine.state().rowVersion,1000,{101,0}).decision,AlarmDecision::DuplicateOrOld);
    QCOMPARE(machine.prepareElapsed(machine.state().rowVersion,999,{102,0}).decision,AlarmDecision::DuplicateOrOld);
    next=machine.prepareElapsed(machine.state().rowVersion,1000,{102,0});QVERIFY(next.transition);QVERIFY(validateAlarmTransition(rule(),*next.transition));
    QVERIFY(machine.commit(next));QVERIFY(machine.state().active);QVERIFY(!machine.state().lastPoint);const auto occurrence=machine.state().occurrenceId;
    next=machine.prepareAcknowledgement({occurrence,"operator","ack",{103,0}});QVERIFY(next.transition);QVERIFY(machine.commit(next));QVERIFY(machine.state().active);
    next=machine.prepareConnection(evidence(2,true,104),{104,0});QVERIFY(next.transition);QCOMPARE(next.transition->kind,AlarmTransitionKind::Recovered);
    QVERIFY(machine.commit(next));QVERIFY(!machine.state().active);QVERIFY(machine.state().acknowledged);QCOMPARE(machine.state().occurrenceId,occurrence);
}
void NodeConnectionAlarmTest::managementAndOldSessions(){
    using Reason=integration::forward_::ForwardSessionCloseReason;
    for(auto reason:{Reason::ConfigurationChanged,Reason::SessionReplaced,Reason::ServiceStopped,Reason::CenterRevoked,Reason::CenterProcessingFailed}){
        AlarmStateMachine machine(rule());QVERIFY(machine.commit(machine.prepareConnection(evidence(1,true),{100,0})));
        auto next=machine.prepareConnection(evidence(1,false,101,reason),{101,0});QVERIFY(!next.transition);QVERIFY(machine.commit(next));
        QVERIFY(machine.state().indeterminate);QVERIFY(!machine.state().pendingActive);QVERIFY(!machine.state().active);
    }
    AlarmStateMachine machine(rule());QVERIFY(machine.commit(machine.prepareConnection(evidence(1,true),{100,0})));
    QVERIFY(machine.commit(machine.prepareConnection(evidence(1,false,101),{101,0})));
    QVERIFY(machine.commit(machine.prepareConnection(evidence(2,true,102),{102,0})));
    QVERIFY(!machine.state().pendingActive);QCOMPARE(machine.prepareConnection(evidence(1,false,103),{103,0}).decision,AlarmDecision::DuplicateOrOld);
}
void NodeConnectionAlarmTest::restartAndBackup(){
    AlarmStateMachine machine(rule());QVERIFY(machine.commit(machine.prepareConnection(evidence(1,true),{100,0})));
    QVERIFY(machine.commit(machine.prepareConnection(evidence(1,false,101),{101,0})));
    auto next=machine.prepareElapsed(machine.state().rowVersion,1000,{102,0});const auto transition=*next.transition;QVERIFY(machine.commit(next));
    AlarmRuntimeRecord original{rule(),machine.state(),machine.checkpoint()};QVERIFY(validateAlarmRuntimeRecord(original));
    const auto bytes=project::AlarmRuntimePackageCodec::encodeState(original);std::optional<AlarmRuntimeRecord> copy;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(bytes,project::ProjectPackageImportMode::BackupRestore,&copy));QVERIFY(copy);QVERIFY(copy->state.connection);QVERIFY(!copy->state.lastPoint);
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(bytes,project::ProjectPackageImportMode::Clone,&copy));QVERIFY(!copy);
    std::optional<AlarmTransitionRecord> event;
    const auto eventBytes=project::AlarmRuntimePackageCodec::encodeTransition({1,rule(),transition});
    QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(eventBytes,project::ProjectPackageImportMode::BackupRestore,&event));QVERIFY(event);QVERIFY(event->transition.connection);
    AlarmStateMachine restored(rule());QVERIFY(restored.restoreStale(machine.checkpoint()));QVERIFY(restored.state().active);QVERIFY(!restored.state().synchronized);
    QCOMPARE(restored.prepareElapsed(restored.state().rowVersion,100000,{200,0}).decision,AlarmDecision::NotSynchronized);
    auto fresh=evidence(1,true,201);fresh.runtimeId="new-runtime";next=restored.prepareConnection(fresh,{201,0});QVERIFY(next.transition);QVERIFY(restored.commit(next));QVERIFY(!restored.state().active);
}
void NodeConnectionAlarmTest::failedPersistenceAndNoActionObserver(){
    Repository repo;AlarmRuntimeProcessor::State state;int actions=0;AlarmRuntimeProcessor processor(repo,state,[&](const auto &,quint64){++actions;});
    QVERIFY(processor.processConnection({rule()},evidence(1,true),{100,0}));QVERIFY(processor.processConnection({rule()},evidence(1,false,101),{101,0}));
    const auto version=repo.state->state.rowVersion;repo.fail=true;
    QVERIFY(!processor.processElapsed(rule(),version,1000,{102,0},[]{return true;}));QCOMPARE(repo.state->state.rowVersion,version);QVERIFY(!state.machines.begin()->second->state().active);
    repo.fail=false;QVERIFY(processor.processElapsed(rule(),version,1000,{102,0},[]{return true;}));QCOMPARE(repo.events.size(),1);QCOMPARE(actions,0);
    auto ack=AlarmAcknowledgement{repo.state->state.occurrenceId,"operator","ack",{103,0}};
    QVERIFY(!processor.acknowledge(rule(),ack,repo.state->state.rowVersion,[]{return false;}));QVERIFY(!repo.state->state.acknowledged);
}
void NodeConnectionAlarmTest::sharesRuntimeCapacityWithPointRules(){
    Repository repo;AlarmRuntimeProcessor::State state;
    for(qsizetype i=0;i<MaximumAlarmRuntimeRules;++i){auto r=rule();r.ruleId=QStringLiteral("point-rule-%1").arg(i);r.kind=AlarmConditionKind::BooleanEquals;
        state.machines.emplace(QString::number(i),std::make_unique<AlarmStateMachine>(r));}
    AlarmRuntimeProcessor processor(repo,state);
    const auto result=processor.processConnection({rule()},evidence(1,true),{100,0});QVERIFY(!result);
    QCOMPARE(result.error().code,persistence::DbErrorCode::CapacityExceeded);QVERIFY(!repo.state);QVERIFY(repo.events.isEmpty());
}
QTEST_APPLESS_MAIN(NodeConnectionAlarmTest)
#include "test_node_connection_alarm.moc"
