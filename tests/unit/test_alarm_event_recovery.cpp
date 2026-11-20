#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include <QJsonDocument>
#include <QTest>
#include <QElapsedTimer>

using namespace powercommscada;
namespace {
alarm::AlarmRule rule() {
    alarm::AlarmRule r;r.projectId="project-1";r.nodeId="node-1";r.ruleId="rule-1";r.ruleVersion="version-old";
    r.configRevision="revision-old";r.pointId="point-1";r.bindingId="binding-1";r.channelId="channel-1";return r;
}
QJsonObject input(quint64 sequence,bool value,qint64 seconds=100) {
    return {{"eventId",QStringLiteral("event-%1").arg(sequence)},{"eventKind","pointTransition"},{"pointId","point-1"},
        {"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","7"},{"sequence",QString::number(sequence)},
        {"sourceEventId","设备原始事件"},{"sourceSequence",QString::number(sequence+1000)},{"effectiveConfigRevision","revision-old"},
        {"origin","replay"},{"value",QJsonObject{{"kind","singlePoint"},{"value",value}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},
            {"raw",QJsonObject{{"protocol","iec104"},{"bits","0"}}}}},
        {"sourceTime",QJsonObject{{"seconds","-1"},{"nanos",123456789},{"precision","nanosecond"},{"trust","untrusted"}}},
        {"receivedTime",QJsonObject{{"seconds",QString::number(seconds)},{"nanos",123456789}}}};
}
event::EventConsumerPage page(QJsonArray inputs={}) {
    return {{{"project-1","node-1","stream-1"},alarm::AlarmEventRecovery::consumerId(),1,0,{}},std::move(inputs)};
}
alarm::AlarmEventRecovery::PolicyLoader catalog(QVector<alarm::AlarmRule> rules={rule()}) {
    return [rules](QStringView project,QStringView revision,QStringView node) {
        using R=persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>;
        QVector<alarm::AlarmRule> selected;for(const auto &r:rules)if(r.projectId==project&&r.nodeId==node&&r.configRevision==revision)selected.append(r);
        return selected.isEmpty()?R::success(std::nullopt):R::success(selected);
    };
}
event::EventConsumerPage nextPage(const alarm::AlarmRecoveryCandidate &candidate,QJsonArray inputs) {
    auto cp=candidate.expected;cp.nextSequence=candidate.nextSequence;cp.stateBytes=candidate.stateBytes;++cp.rowVersion;
    return {cp,std::move(inputs)};
}
QVector<alarm::AlarmRecoveryRecord> transitions(const alarm::AlarmRecoveryCandidate &candidate) {
    QVector<alarm::AlarmRecoveryRecord> records;for(const auto &r:candidate.records)if(r.kind==alarm::AlarmRecoveryRecordKind::Transition)records.append(r);return records;
}
bool hasGap(const alarm::AlarmRecoveryCandidate &candidate,alarm::AlarmRecoveryGapCode code) {
    for(const auto &r:candidate.records)if(r.gapCode==code)return true;return false;
}
QJsonObject bad(QJsonObject event) {auto q=event["quality"].toObject();q["validity"]="bad";event["quality"]=q;return event;}
QJsonObject analog(QJsonObject event,double value) {event["value"]=QJsonObject{{"kind","float64"},{"value",value}};return event;}
}

class TestAlarmEventRecovery:public QObject {
    Q_OBJECT
private slots:
    void eightyRulesPreservePagedTransitionsAndRejectChangedCatalog();
    void compoundReplayUsesOriginalCondition();
    void heartbeatReplayReportsCoverageGap();
    void isolatedNormalAbnormalNormalAndStableIdentity();
    void firstAbnormalNeverInventsActivationOrPairedRecovery();
    void originalPublishedRulesAndMissingVersionAreDistinctFromFailure();
    void inputDrivenDelaysSurviveRestartWithoutUsingProcessingTime();
    void indeterminateQualityCancelsHistoryTimingAndCoverage();
    void qualityRulesRetainTypedPayloadAndIndependentTimes();
    void generationAndReceiveTimeChangesCannotBridgeHistory();
    void bindingOrTypeMismatchIsAnExplicitGap();
    void zeroGenerationIsReportedWithoutPoisoningLaterInput();
    void hysteresisRequiresUnambiguousHistoricalBaseline();
    void corruptCheckpointAndNoncontinuousInputDoNotAdvance();
    void checkpointCannotForgeKnownStateOrExpiredPendingTimer();
    void immutableCatalogConflictIsRejected();
    void boundedInputAndRulesRejectWithoutPartialCandidate();
    void strictRecordCodecRejectsInventedAcknowledgementAndEvidence();
    void backupRoundTripRetainsEvidenceButImportDropsExecutionRecords();
    void backupConsumerPositionAlwaysResetsToRawInputStart();
};
void TestAlarmEventRecovery::eightyRulesPreservePagedTransitionsAndRejectChangedCatalog() {
    QVector<alarm::AlarmRule> rules; QJsonArray baseline, changes;
    const auto eventAt=[](quint64 seq,int index,bool value) {
        auto event=input(seq,value,100+qint64(seq));
        for(const auto key:{"pointId","bindingId","channelId"})
            event[key]=QString::fromLatin1(key)+QString::number(index);
        return event;
    };
    for(int i=0;i<80;++i){auto r=rule();r.ruleId="rule-"+QString::number(i);
        r.pointId="pointId"+QString::number(i);r.bindingId="bindingId"+QString::number(i);r.channelId="channelId"+QString::number(i);
        rules.append(r);baseline.append(eventAt(i+1,i,false));}
    for(int i=0;i<100;++i)changes.append(eventAt(81+i,i%80,i<80));
    QElapsedTimer elapsed;elapsed.start();
    const auto initial=alarm::AlarmEventRecovery::prepare(page(baseline),catalog(rules),{500,0});QVERIFY(initial);
    const auto replay=nextPage(initial.value(),changes);
    const auto result=alarm::AlarmEventRecovery::prepare(replay,catalog(rules),{500,0});QVERIFY(result);
    qInfo("80-rule baseline plus 100 changes: %lld ms",qlonglong(elapsed.elapsed()));
    QCOMPARE(result.value().nextSequence,quint64(181));
    const auto events=transitions(result.value());QCOMPARE(events.size(),100);
    for(int i=0;i<100;++i){QCOMPARE(events[i].sequence,quint64(81+i));
        QCOMPARE(events[i].ruleId,rules[i%80].ruleId);
        QCOMPARE(events[i].transition,i<80?alarm::AlarmTransitionKind::Activated:alarm::AlarmTransitionKind::Recovered);}
    rules.last().booleanValue=false;
    QVERIFY(!alarm::AlarmEventRecovery::prepare(replay,catalog(rules),{500,0}));
}
void TestAlarmEventRecovery::isolatedNormalAbnormalNormalAndStableIdentity() {
    const auto original=page({input(1,false),input(2,true,101),input(3,false,102)});
    const auto result=alarm::AlarmEventRecovery::prepare(original,catalog(),{500,100});QVERIFY(result);
    QCOMPARE(original.checkpoint.nextSequence,quint64(1));QVERIFY(original.checkpoint.stateBytes.isEmpty());
    QCOMPARE(result.value().processed,qsizetype(3));QCOMPARE(result.value().nextSequence,quint64(4));
    QVERIFY(hasGap(result.value(),alarm::AlarmRecoveryGapCode::InitialBaselineMissing));
    const auto records=transitions(result.value());QCOMPARE(records.size(),2);
    QCOMPARE(records[0].transition,alarm::AlarmTransitionKind::Activated);QCOMPARE(records[1].transition,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(records[0].occurrenceId,records[0].recordId);QCOMPARE(records[1].occurrenceId,records[0].occurrenceId);
    QCOMPARE(records[0].event,input(2,true,101));QCOMPARE(records[0].processedTime.seconds,qint64(500));
    const auto retry=alarm::AlarmEventRecovery::prepare(original,catalog(),{999,0});QVERIFY(retry);
    QCOMPARE(result.value().stateBytes,retry.value().stateBytes);QCOMPARE(result.value().records.size(),retry.value().records.size());
    for(int i=0;i<result.value().records.size();++i) {
        QCOMPARE(result.value().records[i].recordId,retry.value().records[i].recordId);
        QVERIFY(!result.value().records[i].complete);QVERIFY(alarm::validateAlarmRecoveryRecord(result.value().records[i]));
    }
    QVERIFY(alarm::AlarmEventRecovery::validateState(original.checkpoint.stream,4,result.value().stateBytes));
}
void TestAlarmEventRecovery::firstAbnormalNeverInventsActivationOrPairedRecovery() {
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,true),input(2,false,101),input(3,true,102)}),catalog(),{500,0});QVERIFY(result);
    const auto records=transitions(result.value());QCOMPARE(records.size(),1);QCOMPARE(records[0].sequence,quint64(3));
    QCOMPARE(records[0].transition,alarm::AlarmTransitionKind::Activated);QCOMPARE(result.value().records.size(),3);
    QVERIFY(result.value().records[0].gapCode==alarm::AlarmRecoveryGapCode::InitialBaselineMissing);
    QVERIFY(result.value().records[1].gapCode==alarm::AlarmRecoveryGapCode::InitialBaselineMissing);
}
void TestAlarmEventRecovery::originalPublishedRulesAndMissingVersionAreDistinctFromFailure() {
    auto old=rule(),current=rule();current.configRevision="revision-current";current.ruleVersion="version-current";current.booleanValue=false;
    auto a=input(4,true,103),b=input(5,false,104);a["effectiveConfigRevision"]="revision-current";b["effectiveConfigRevision"]="revision-current";
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,false),input(2,true,101),input(3,false,102),a,b}),catalog({old,current}),{500,0});QVERIFY(result);
    const auto records=transitions(result.value());QCOMPARE(records.size(),3);QCOMPARE(records[0].rule->ruleVersion,QStringLiteral("version-old"));
    QCOMPARE(records[2].rule->ruleVersion,QStringLiteral("version-current"));QCOMPARE(records[2].sequence,quint64(5));
    auto missing=input(1,false);missing["effectiveConfigRevision"]="missing";
    const auto gap=alarm::AlarmEventRecovery::prepare(page({missing}),catalog(),{500,0});QVERIFY(gap);
    QCOMPARE(gap.value().nextSequence,quint64(2));QVERIFY(hasGap(gap.value(),alarm::AlarmRecoveryGapCode::RuleVersionMissing));QVERIFY(!gap.value().records[0].rule);
    const auto failed=alarm::AlarmEventRecovery::prepare(page({missing}),[](QStringView,QStringView,QStringView) {
        return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::failure({persistence::DbErrorCode::Unavailable,"故障","TEST",true});
    },{500,0});QVERIFY(!failed);QCOMPARE(failed.error().code,persistence::DbErrorCode::Unavailable);
}
void TestAlarmEventRecovery::inputDrivenDelaysSurviveRestartWithoutUsingProcessingTime() {
    auto delayed=rule();delayed.activationDelayMillis=4000;delayed.recoveryDelayMillis=2000;
    const auto first=alarm::AlarmEventRecovery::prepare(page({input(1,false,100),input(2,true,101)}),catalog({delayed}),{9000,0});QVERIFY(first);
    QVERIFY(transitions(first.value()).isEmpty());
    const auto second=alarm::AlarmEventRecovery::prepare(nextPage(first.value(),{input(3,true,104)}),catalog({delayed}),{99999,0});QVERIFY(second);
    QVERIFY(transitions(second.value()).isEmpty());
    const auto third=alarm::AlarmEventRecovery::prepare(nextPage(second.value(),{input(4,true,105),input(5,false,106),input(6,false,108)}),catalog({delayed}),{1,0});QVERIFY(third);
    const auto records=transitions(third.value());QCOMPARE(records.size(),2);QCOMPARE(records[0].sequence,quint64(4));QCOMPARE(records[1].sequence,quint64(6));
    QCOMPARE(records[0].processedTime.seconds,qint64(1));QCOMPARE(records[0].event["receivedTime"].toObject()["seconds"].toString(),QStringLiteral("105"));
}
void TestAlarmEventRecovery::indeterminateQualityCancelsHistoryTimingAndCoverage() {
    auto delayed=rule();delayed.activationDelayMillis=4000;
    const auto first=alarm::AlarmEventRecovery::prepare(page({input(1,false,100),input(2,true,101),bad(input(3,true,103)),input(4,true,109),input(5,false,110),input(6,true,111)}),catalog({delayed}),{500,0});QVERIFY(first);
    QVERIFY(transitions(first.value()).isEmpty());QVERIFY(hasGap(first.value(),alarm::AlarmRecoveryGapCode::QualityIndeterminate));
    const auto second=alarm::AlarmEventRecovery::prepare(nextPage(first.value(),{input(7,true,114),input(8,true,115)}),catalog({delayed}),{500,0});QVERIFY(second);
    QCOMPARE(transitions(second.value()).size(),1);QCOMPARE(transitions(second.value())[0].sequence,quint64(8));
}
void TestAlarmEventRecovery::qualityRulesRetainTypedPayloadAndIndependentTimes() {
    auto quality=rule();quality.kind=alarm::AlarmConditionKind::QualityAbnormal;
    auto normal=input(1,false),abnormal=bad(input(2,false,101)),recovered=input(3,false,102);
    for(auto *e:{&normal,&abnormal,&recovered})(*e)["value"]=QJsonObject{{"kind","uint64"},{"value","18446744073709551615"}};
    const auto result=alarm::AlarmEventRecovery::prepare(page({normal,abnormal,recovered}),catalog({quality}),{500,999});QVERIFY(result);
    const auto records=transitions(result.value());QCOMPARE(records.size(),2);QCOMPARE(records[0].event,abnormal);
    alarm::AlarmRecoveryRecord decoded;QVERIFY(alarm::decodeAlarmRecoveryRecord(alarm::encodeAlarmRecoveryRecord(records[0]),&decoded));
    QCOMPARE(decoded.event,abnormal);QCOMPARE(decoded.processedTime.nanos,quint32(999));QCOMPARE(decoded.event["sourceTime"].toObject()["seconds"].toString(),QStringLiteral("-1"));
}
void TestAlarmEventRecovery::generationAndReceiveTimeChangesCannotBridgeHistory() {
    auto changed=input(3,false,102);changed["sourceGeneration"]="8";
    auto old=input(4,true,103);old["sourceGeneration"]="7";
    auto good=input(5,true,104);good["sourceGeneration"]="8";
    auto regress=input(6,false,90);regress["sourceGeneration"]="8";
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,false),input(2,true,101),changed,old,good,regress}),catalog(),{500,0});QVERIFY(result);
    QVERIFY(hasGap(result.value(),alarm::AlarmRecoveryGapCode::SourceChanged));QVERIFY(hasGap(result.value(),alarm::AlarmRecoveryGapCode::OldGeneration));
    QVERIFY(hasGap(result.value(),alarm::AlarmRecoveryGapCode::ReceiveTimeRegression));const auto records=transitions(result.value());QCOMPARE(records.size(),2);
    QCOMPARE(records[0].sequence,quint64(2));QCOMPARE(records[1].sequence,quint64(5));QVERIFY(records[0].occurrenceId!=records[1].occurrenceId);
}
void TestAlarmEventRecovery::bindingOrTypeMismatchIsAnExplicitGap() {
    auto wrong=input(2,true,101);wrong["bindingId"]="other";auto type=input(3,true,102);type["value"]=QJsonObject{{"kind","int64"},{"value","1"}};
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,false),wrong,type,input(4,true,103)}),catalog(),{500,0});QVERIFY(result);
    QVERIFY(transitions(result.value()).isEmpty());int count=0;for(const auto &r:result.value().records)if(r.gapCode==alarm::AlarmRecoveryGapCode::InvalidBindingOrType)++count;QCOMPARE(count,2);
}
void TestAlarmEventRecovery::hysteresisRequiresUnambiguousHistoricalBaseline() {
    auto high=rule();high.kind=alarm::AlarmConditionKind::AnalogHigh;high.threshold=10;high.hysteresis=2;
    const auto result=alarm::AlarmEventRecovery::prepare(page({analog(input(1,false),9),analog(input(2,false,101),9),analog(input(3,false,102),8),
        analog(input(4,false,103),11),analog(input(5,false,104),9),analog(input(6,false,105),8)}),catalog({high}),{500,0});QVERIFY(result);
    QVERIFY(hasGap(result.value(),alarm::AlarmRecoveryGapCode::IncompleteInputBoundary));const auto records=transitions(result.value());QCOMPARE(records.size(),2);
    QCOMPARE(records[0].sequence,quint64(4));QCOMPARE(records[1].sequence,quint64(6));
}
void TestAlarmEventRecovery::zeroGenerationIsReportedWithoutPoisoningLaterInput() {
    auto unknown=input(1,true);unknown["sourceGeneration"]="0";
    const auto first=alarm::AlarmEventRecovery::prepare(page({unknown}),catalog(),{500,0});QVERIFY(first);
    QCOMPARE(first.value().nextSequence,quint64(2));QVERIFY(hasGap(first.value(),alarm::AlarmRecoveryGapCode::InvalidBindingOrType));
    QVERIFY(transitions(first.value()).isEmpty());
    const auto second=alarm::AlarmEventRecovery::prepare(nextPage(first.value(),{input(2,false,101),input(3,true,102)}),catalog(),{500,0});QVERIFY(second);
    QVERIFY(hasGap(second.value(),alarm::AlarmRecoveryGapCode::InitialBaselineMissing));QCOMPARE(transitions(second.value()).size(),1);
    QCOMPARE(transitions(second.value())[0].sequence,quint64(3));
}
void TestAlarmEventRecovery::corruptCheckpointAndNoncontinuousInputDoNotAdvance() {
    auto broken=page({input(1,false),input(3,true)});QVERIFY(!alarm::AlarmEventRecovery::prepare(broken,catalog(),{500,0}));QCOMPARE(broken.checkpoint.nextSequence,quint64(1));
    const auto first=alarm::AlarmEventRecovery::prepare(page({input(1,false)}),catalog(),{500,0});QVERIFY(first);
    auto restart=nextPage(first.value(),{input(2,true,101)});restart.checkpoint.stateBytes="corrupt";QVERIFY(!alarm::AlarmEventRecovery::prepare(restart,catalog(),{500,0}));
    restart=nextPage(first.value(),{input(2,true,101)});auto state=QJsonDocument::fromJson(restart.checkpoint.stateBytes).object();state["nextSequence"]="3";
    restart.checkpoint.stateBytes=QJsonDocument(state).toJson();QVERIFY(!alarm::AlarmEventRecovery::prepare(restart,catalog(),{500,0}));
    broken=page({input(1,false)});broken.events[0]=QJsonObject{{"bad",true}};QVERIFY(!alarm::AlarmEventRecovery::prepare(broken,catalog(),{500,0}));
}
void TestAlarmEventRecovery::immutableCatalogConflictIsRejected() {
    const auto first=alarm::AlarmEventRecovery::prepare(page({input(1,false)}),catalog(),{500,0});QVERIFY(first);
    auto changed=rule();changed.booleanValue=false;
    QVERIFY(!alarm::AlarmEventRecovery::prepare(nextPage(first.value(),{input(2,true,101)}),catalog({changed}),{500,0}));
    const auto noRules=alarm::AlarmEventRecovery::prepare(page({input(1,false)}),[](QStringView,QStringView,QStringView) {
        return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(QVector<alarm::AlarmRule>{});
    },{500,0});QVERIFY(noRules);QVERIFY(noRules.value().records.isEmpty());QCOMPARE(noRules.value().nextSequence,quint64(2));
}
void TestAlarmEventRecovery::checkpointCannotForgeKnownStateOrExpiredPendingTimer() {
    const auto first=alarm::AlarmEventRecovery::prepare(page({input(1,false)}),catalog(),{500,0});QVERIFY(first);
    auto state=QJsonDocument::fromJson(first.value().stateBytes).object();auto rules=state["rules"].toArray();auto entry=rules[0].toObject();
    entry["known"]=false;rules[0]=entry;state["rules"]=rules;
    QVERIFY(!alarm::AlarmEventRecovery::validateState(first.value().expected.stream,2,QJsonDocument(state).toJson()));
    auto delayed=rule();delayed.activationDelayMillis=4000;
    const auto pending=alarm::AlarmEventRecovery::prepare(page({input(1,false,100),input(2,true,101),input(3,true,104)}),catalog({delayed}),{500,0});QVERIFY(pending);
    state=QJsonDocument::fromJson(pending.value().stateBytes).object();rules=state["rules"].toArray();entry=rules[0].toObject();
    entry["pendingSince"]=QJsonObject{{"seconds","100"},{"nanos",123456789}};rules[0]=entry;state["rules"]=rules;
    QVERIFY(!alarm::AlarmEventRecovery::validateState(pending.value().expected.stream,4,QJsonDocument(state).toJson()));
    state=QJsonDocument::fromJson(pending.value().stateBytes).object();rules=state["rules"].toArray();entry=rules[0].toObject();
    entry["pendingActive"]=false;rules[0]=entry;state["rules"]=rules;
    QVERIFY(!alarm::AlarmEventRecovery::validateState(pending.value().expected.stream,4,QJsonDocument(state).toJson()));
}
void TestAlarmEventRecovery::boundedInputAndRulesRejectWithoutPartialCandidate() {
    auto tooMany=page();for(quint64 seq=1;seq<=101;++seq)tooMany.events.append(input(seq,false));QVERIFY(!alarm::AlarmEventRecovery::prepare(tooMany,catalog(),{500,0}));
    QVector<alarm::AlarmRule> rules;for(int i=0;i<alarm::AlarmEventRecovery::MaximumRules+1;++i){auto r=rule();r.ruleId=QStringLiteral("rule-%1").arg(i);rules.append(r);}
    const auto overflow=alarm::AlarmEventRecovery::prepare(page({input(1,false)}),catalog(rules),{500,0});QVERIFY(!overflow);QCOMPARE(overflow.error().code,persistence::DbErrorCode::CapacityExceeded);
    auto oversized=input(1,false);oversized["sourceEventId"]=QString(1024*1024,'x');QVERIFY(!alarm::AlarmEventRecovery::prepare(page({oversized}),catalog(),{500,0}));
}
void TestAlarmEventRecovery::strictRecordCodecRejectsInventedAcknowledgementAndEvidence() {
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,false),input(2,true,101)}),catalog(),{500,0});QVERIFY(result);
    const auto record=transitions(result.value())[0];alarm::AlarmRecoveryRecord parsed;auto object=alarm::encodeAlarmRecoveryRecordJson(record);
    QVERIFY(alarm::decodeAlarmRecoveryRecord(QJsonDocument(object).toJson(),&parsed));
    auto corrupt=object;corrupt["complete"]=true;QVERIFY(!alarm::decodeAlarmRecoveryRecord(QJsonDocument(corrupt).toJson(),&parsed));
    corrupt=object;corrupt["transition"]="acknowledged";QVERIFY(!alarm::decodeAlarmRecoveryRecord(QJsonDocument(corrupt).toJson(),&parsed));
    corrupt=object;auto event=corrupt["event"].toObject();event["sequence"]="9";corrupt["event"]=event;QVERIFY(!alarm::decodeAlarmRecoveryRecord(QJsonDocument(corrupt).toJson(),&parsed));
    corrupt=object;corrupt["ruleFingerprint"]="other";QVERIFY(!alarm::decodeAlarmRecoveryRecord(QJsonDocument(corrupt).toJson(),&parsed));
    corrupt=object;corrupt["approved"]=true;QVERIFY(!alarm::decodeAlarmRecoveryRecord(QJsonDocument(corrupt).toJson(),&parsed));
    corrupt=object;corrupt["occurrenceId"]="other";QVERIFY(!alarm::decodeAlarmRecoveryRecord(QJsonDocument(corrupt).toJson(),&parsed));
}
void TestAlarmEventRecovery::backupRoundTripRetainsEvidenceButImportDropsExecutionRecords() {
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,false),input(2,true,101)}),catalog(),{500,0});QVERIFY(result);
    const alarm::AlarmRecoveryStoredRecord stored{17,transitions(result.value())[0]};
    const auto bytes=project::AlarmRecoveryPackageCodec::encode(stored);QVERIFY(!bytes.isEmpty());
    std::optional<alarm::AlarmRecoveryStoredRecord> restored;
    QVERIFY(project::AlarmRecoveryPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
    QCOMPARE(restored->ordinal,quint64(17));QCOMPARE(restored->record.recordId,stored.record.recordId);QCOMPARE(restored->record.event,stored.record.event);
    QVERIFY(project::AlarmRecoveryPackageCodec::decode(bytes,project::ProjectPackageImportMode::ProjectImport,&restored));QVERIFY(!restored);
    QVERIFY(project::AlarmRecoveryPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    auto object=QJsonDocument::fromJson(bytes).object();auto record=object["record"].toObject();record["complete"]=true;object["record"]=record;
    QVERIFY(!project::AlarmRecoveryPackageCodec::decode(QJsonDocument(object).toJson(),project::ProjectPackageImportMode::ProjectImport,&restored));
}
void TestAlarmEventRecovery::backupConsumerPositionAlwaysResetsToRawInputStart() {
    const auto result=alarm::AlarmEventRecovery::prepare(page({input(1,false),input(2,true,101)}),catalog(),{500,0});QVERIFY(result);
    const auto cp=nextPage(result.value(),{}).checkpoint;
    const auto bytes=project::EventConsumerCheckpointPackageCodec::encode(cp);QVERIFY(!bytes.isEmpty());std::optional<event::EventConsumerCheckpoint> restored;
    QVERIFY(project::EventConsumerCheckpointPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
    QCOMPARE(restored->consumerId,alarm::AlarmEventRecovery::consumerId());QCOMPARE(restored->nextSequence,quint64(1));QCOMPARE(restored->rowVersion,quint64(0));QVERIFY(restored->stateBytes.isEmpty());
    QVERIFY(project::EventConsumerCheckpointPackageCodec::decode(bytes,project::ProjectPackageImportMode::ProjectImport,&restored));QVERIFY(!restored);
    auto object=QJsonDocument::fromJson(bytes).object();object["stateBase64"]=QString::fromLatin1(QByteArray("corrupt").toBase64());
    QVERIFY(!project::EventConsumerCheckpointPackageCodec::decode(QJsonDocument(object).toJson(),project::ProjectPackageImportMode::BackupRestore,&restored));
}
void TestAlarmEventRecovery::heartbeatReplayReportsCoverageGap()
{
    auto r=rule();r.kind=alarm::AlarmConditionKind::HeartbeatTimeout;r.severity="warning";r.activationDelayMillis=1000;
    auto result=alarm::AlarmEventRecovery::prepare(page({input(1,true,100),input(2,false,200)}),catalog({r}),{300,0});
    QVERIFY(result);QVERIFY(transitions(result.value()).isEmpty());
    QVERIFY(hasGap(result.value(),alarm::AlarmRecoveryGapCode::IncompleteInputBoundary));
    QCOMPARE(result.value().nextSequence,quint64(3));
}
void TestAlarmEventRecovery::compoundReplayUsesOriginalCondition()
{
    auto r=rule();r.kind=alarm::AlarmConditionKind::Compound;r.severity="warning";r.combination=alarm::AlarmCombination::Any;
    r.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
    auto result=alarm::AlarmEventRecovery::prepare(page({analog(input(1,false),20),analog(input(2,false,101),35),analog(input(3,false,102),29)}),catalog({r}),{200,0});
    QVERIFY(result);const auto events=transitions(result.value());QCOMPARE(events.size(),2);
    QCOMPARE(*events[0].transition,alarm::AlarmTransitionKind::Activated);QCOMPARE(*events[1].transition,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(alarm::alarmRuleFingerprint(*events[0].rule),alarm::alarmRuleFingerprint(r));
}
QTEST_GUILESS_MAIN(TestAlarmEventRecovery)
#include "test_alarm_event_recovery.moc"
