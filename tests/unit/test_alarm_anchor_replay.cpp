#include "powercommscada/alarm/AlarmAnchorReplay.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include <QJsonDocument>
#include <QtTest>

using namespace powercommscada;
namespace {
alarm::AlarmRule rule(QString id = QStringLiteral("rule-1"))
{
    return {"project-1","node-1",std::move(id),"v1","revision-1","point-1","binding-1","channel-1"};
}
realtime::PointState point(quint64 sequence, bool value)
{
    return {"point-1","binding-1","channel-1",5,value,
        {realtime::Validity::Good,realtime::Freshness::Fresh,false,false,realtime::RawQuality{"iec104",0}},
        realtime::SourceInstant{{qint64(sequence),234000000},realtime::TimePrecision::Millisecond,false},
        {qint64(100+sequence),345000000}};
}
alarm::AlarmRecoveryAnchorView view(quint64 ordinal, quint64 next, bool value = false)
{
    alarm::AlarmRecoveryAnchorView v;
    v.ordinal=ordinal;
    v.anchor.anchorId=QStringLiteral("anchor-%1").arg(ordinal);
    v.anchor.identity={"project-1","node-1",QStringLiteral("instance-%1").arg(ordinal),
        "revision-1",QStringLiteral("point-stream-%1").arg(ordinal)};
    v.anchor.snapshotId=QStringLiteral("snapshot-%1").arg(ordinal);
    v.anchor.sessionEpoch=ordinal; v.anchor.pointNextSequence=1;
    v.anchor.chunksSha256=QByteArray(32,char(ordinal));
    v.anchor.eventStreamId="events-1"; v.anchor.eventReplayFrom=1;
    v.anchor.eventNextSequence=next; v.anchor.captureId="capture-1";
    v.point=point(next-1,value); v.pointRules={rule()};
    v.receivedNextSequence=next; v.consumerNextSequence=1;
    v.inputStatus=alarm::AlarmAnchorInputStatus::Covered;
    return v;
}
QJsonObject sampleEvent(quint64 seq, bool value)
{
    auto v=view(1,seq+1,value);
    auto e=alarm::encodeAlarmRecoveryAnchorViewJson(v).value("point").toObject();
    e["eventId"]=QStringLiteral("event-%1").arg(seq);
    e["sequence"]=QString::number(seq); e["eventKind"]="pointTransition";
    e["effectiveConfigRevision"]="revision-1"; e["origin"]="replay";
    e["sourceEventId"]=QJsonValue::Null; e["sourceSequence"]=QJsonValue::Null;
    return e;
}
bool gap(const alarm::AlarmAnchorReplayReport &report, QStringView code)
{
    for(const auto &g:report.gaps) if(g.code==code) return true;
    return false;
}
constexpr realtime::UtcInstant Processed{500,678000000};
}
class AlarmAnchorReplayTest final : public QObject {
    Q_OBJECT
private slots:
    void snapshotSeedReplaysExactRangeWithoutBecomingComplete();
    void snapshotAbnormalityHasItsOwnOccurrenceWithoutAnActivation();
    void otherPointInputsAdvanceSequenceButNeverLeakToReport();
    void endpointMetadataMismatchDoesNotOverwriteCandidate();
    void delayedAndHystereticRulesRemainUnsupported();
    void sourceQualityGapCannotBridgeLaterTransitions();
    void sourceAndRevisionGaps_data();
    void sourceAndRevisionGaps();
    void endpointGenerationChangeIsAnExplicitGap();
    void truncatedDuplicateAndInvalidRangesStopBeforeUntrustedInput();
    void rejectsUnrelatedAnchorsOrChangedOriginalRules();
    void deterministicReportsRejectForgedEvidence();
    void inputAndTransitionBudgetsAreBounded();
};

void AlarmAnchorReplayTest::snapshotSeedReplaysExactRangeWithoutBecomingComplete()
{
    const auto start=view(1,10),end=view(2,13);
    QVERIFY(start.anchor.identity.instanceId!=end.anchor.identity.instanceId);
    const auto prepared=alarm::AlarmAnchorReplay::prepare(start,end,{sampleEvent(10,true),sampleEvent(11,true),sampleEvent(12,false)},Processed);
    QVERIFY(prepared); const auto &report=prepared.value();
    QCOMPARE(report.checkedNextSequence,quint64(13)); QCOMPARE(report.pointInputCount,qsizetype(3));
    QCOMPARE(report.pointComparison,alarm::AlarmAnchorReplayComparison::Match);
    QCOMPARE(report.rules.size(),1); QCOMPARE(report.rules[0].comparison,alarm::AlarmAnchorReplayComparison::Match);
    QCOMPARE(report.transitions.size(),2); QCOMPARE(report.gaps.size(),1);
    QVERIFY(gap(report,u"SoeOnlyCoverage"));
    QCOMPARE(report.transitions[0].transition,alarm::AlarmTransitionKind::Activated);
    QCOMPARE(report.transitions[1].transition,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(report.transitions[0].recordId,report.transitions[0].occurrenceId);
    QCOMPARE(report.transitions[0].occurrenceId,report.transitions[1].occurrenceId);
    QCOMPARE(report.transitions[1].occurrenceOrigin,alarm::AlarmAnchorReplayOccurrenceOrigin::Event);
    QVERIFY(alarm::validateAlarmAnchorReplayReport(report));
    const auto json=alarm::encodeAlarmAnchorReplayReportJson(report);
    QCOMPARE(json.size(),19); QCOMPARE(json["coverage"].toString(),QString("soeOnly"));
    QCOMPARE(json["complete"],QJsonValue(false)); QCOMPARE(json["installable"],QJsonValue(false));
    QVERIFY(!json.contains("inputEvents"));
    QCOMPARE(json["rules"].toArray().first().toObject()["rule"].toObject()["ruleVersion"].toString(),QString("v1"));
    QVERIFY(!json.contains("acknowledged"));
}
void AlarmAnchorReplayTest::snapshotAbnormalityHasItsOwnOccurrenceWithoutAnActivation()
{
    const auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10,true),view(2,11),{sampleEvent(10,false)},Processed);
    QVERIFY(prepared); const auto &report=prepared.value();
    QCOMPARE(report.transitions.size(),1);
    QCOMPARE(report.transitions[0].transition,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(report.transitions[0].occurrenceOrigin,alarm::AlarmAnchorReplayOccurrenceOrigin::Snapshot);
    QVERIFY(report.transitions[0].recordId!=report.transitions[0].occurrenceId);
    QCOMPARE(report.transitions[0].occurrenceId.size(),64);
    QCOMPARE(report.gaps.size(),1); QVERIFY(gap(report,u"SoeOnlyCoverage"));
    auto end=view(2,10,true); end.point=view(1,10,true).point;
    const auto noEvents=alarm::AlarmAnchorReplay::prepare(view(1,10,true),end,{},Processed);
    QVERIFY(noEvents); QVERIFY(noEvents.value().transitions.isEmpty());
    QCOMPARE(noEvents.value().pointComparison,alarm::AlarmAnchorReplayComparison::Match);
}
void AlarmAnchorReplayTest::otherPointInputsAdvanceSequenceButNeverLeakToReport()
{
    auto other=sampleEvent(11,true); other["pointId"]="private-other-point"; other["bindingId"]="private-binding";
    const auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,13),{sampleEvent(10,true),other,sampleEvent(12,false)},Processed);
    QVERIFY(prepared); QCOMPARE(prepared.value().pointInputCount,qsizetype(2));
    QCOMPARE(prepared.value().checkedNextSequence,quint64(13)); QCOMPARE(prepared.value().transitions.size(),2);
    const auto bytes=QJsonDocument(alarm::encodeAlarmAnchorReplayReportJson(prepared.value())).toJson(QJsonDocument::Compact);
    QVERIFY(!bytes.contains("private-other-point")); QVERIFY(!bytes.contains("private-binding"));
}
void AlarmAnchorReplayTest::endpointMetadataMismatchDoesNotOverwriteCandidate()
{
    auto end=view(2,11,true); end.point.receivedTime.seconds++;
    end.point.sourceTime->trusted=true; end.point.quality.raw->bits=1;
    const auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10),end,{sampleEvent(10,true)},Processed);
    QVERIFY(prepared); const auto &report=prepared.value();
    QCOMPARE(report.pointComparison,alarm::AlarmAnchorReplayComparison::Mismatch);
    QCOMPARE(report.rules[0].comparison,alarm::AlarmAnchorReplayComparison::Match);
    QVERIFY(gap(report,u"EndEvidenceMismatch"));
    QCOMPARE(report.candidatePoint->receivedTime.seconds,qint64(110));
    QVERIFY(!report.candidatePoint->sourceTime->trusted);
    QCOMPARE(report.candidatePoint->quality.raw->bits,quint64(0));
    const auto candidate=alarm::encodeAlarmAnchorReplayReportJson(report)["pointComparison"].toObject()["candidate"].toObject();
    QCOMPARE(candidate["sourceTime"].toObject()["trust"].toString(),QString("untrusted"));
    QCOMPARE(candidate["receivedTime"].toObject()["nanos"].toInt(),345000000);
}
void AlarmAnchorReplayTest::delayedAndHystereticRulesRemainUnsupported()
{
    auto start=view(1,10),end=view(2,11,true);
    start.pointRules[0].activationDelayMillis=10; end.pointRules=start.pointRules;
    auto delayed=alarm::AlarmAnchorReplay::prepare(start,end,{sampleEvent(10,true)},Processed);
    QVERIFY(delayed); QVERIFY(delayed.value().transitions.isEmpty());
    QVERIFY(gap(delayed.value(),u"DelayStateMissing"));
    QCOMPARE(delayed.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Unsupported);
    auto analog=rule(); analog.kind=alarm::AlarmConditionKind::AnalogHigh; analog.threshold=10; analog.hysteresis=1;
    start.pointRules={analog}; end.pointRules={analog}; start.point.value=8.0; end.point.value=12.0;
    auto input=sampleEvent(10,true); input["value"]=QJsonObject{{"kind","float64"},{"value",12.0}};
    auto hysteretic=alarm::AlarmAnchorReplay::prepare(start,end,{input},Processed);
    QVERIFY(hysteretic); QVERIFY(hysteretic.value().transitions.isEmpty());
    QVERIFY(gap(hysteretic.value(),u"HysteresisStateMissing"));
}
void AlarmAnchorReplayTest::sourceQualityGapCannotBridgeLaterTransitions()
{
    auto bad=sampleEvent(11,false); auto quality=bad["quality"].toObject(); quality["validity"]="bad"; bad["quality"]=quality;
    const auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,14),
        {sampleEvent(10,true),bad,sampleEvent(12,true),sampleEvent(13,false)},Processed);
    QVERIFY(prepared); const auto &report=prepared.value();
    QCOMPARE(report.transitions.size(),1); QVERIFY(gap(report,u"QualityIndeterminate"));
    QCOMPARE(report.rules[0].comparison,alarm::AlarmAnchorReplayComparison::Indeterminate);
    auto start=view(1,10); start.point.quality.validity=realtime::Validity::Bad;
    const auto baseline=alarm::AlarmAnchorReplay::prepare(start,view(2,12),{sampleEvent(10,true),sampleEvent(11,false)},Processed);
    QVERIFY(baseline); QVERIFY(baseline.value().transitions.isEmpty());
    QVERIFY(gap(baseline.value(),u"BaselineIndeterminate"));
}
void AlarmAnchorReplayTest::sourceAndRevisionGaps_data()
{
    QTest::addColumn<QString>("field"); QTest::addColumn<QJsonValue>("value"); QTest::addColumn<QString>("code");
    QTest::newRow("new source")<<QString("sourceGeneration")<<QJsonValue("6")<<QString("SourceChanged");
    QTest::newRow("old source")<<QString("sourceGeneration")<<QJsonValue("4")<<QString("OldGeneration");
    QTest::newRow("binding mismatch")<<QString("bindingId")<<QJsonValue("different")<<QString("InvalidBindingOrType");
    QTest::newRow("type mismatch")<<QString("value")<<QJsonValue(QJsonObject{{"kind","int64"},{"value","1"}})<<QString("InvalidBindingOrType");
    QTest::newRow("old revision")<<QString("effectiveConfigRevision")<<QJsonValue("older-revision")<<QString("RevisionChanged");
    QTest::newRow("receive regression")<<QString("receivedTime")<<QJsonValue(QJsonObject{{"seconds","1"},{"nanos",0}})<<QString("ReceiveTimeRegression");
}
void AlarmAnchorReplayTest::sourceAndRevisionGaps()
{
    QFETCH(QString,field); QFETCH(QJsonValue,value); QFETCH(QString,code);
    auto changed=sampleEvent(10,true); changed[field]=value;
    const auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,13),{changed,sampleEvent(11,true),sampleEvent(12,false)},Processed);
    QVERIFY(prepared); QVERIFY(gap(prepared.value(),code)); QVERIFY(prepared.value().transitions.isEmpty());
    QCOMPARE(prepared.value().pointComparison,alarm::AlarmAnchorReplayComparison::Indeterminate);
    QVERIFY(!prepared.value().candidatePoint);
}
void AlarmAnchorReplayTest::endpointGenerationChangeIsAnExplicitGap()
{
    auto end=view(2,11,true); end.point.sourceGeneration=6;
    const auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10),end,{sampleEvent(10,true)},Processed);
    QVERIFY(prepared); QVERIFY(gap(prepared.value(),u"SourceChanged"));
    QCOMPARE(prepared.value().pointComparison,alarm::AlarmAnchorReplayComparison::Indeterminate);
    QCOMPARE(prepared.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Indeterminate);
}
void AlarmAnchorReplayTest::truncatedDuplicateAndInvalidRangesStopBeforeUntrustedInput()
{
    auto missing=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,13),{sampleEvent(10,true),sampleEvent(12,false)},Processed);
    QVERIFY(missing); QCOMPARE(missing.value().checkedNextSequence,quint64(11));
    QVERIFY(gap(missing.value(),u"SequenceGap")); QCOMPARE(missing.value().transitions.size(),1);
    auto truncated=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,13),{sampleEvent(10,true)},Processed);
    QVERIFY(truncated); QCOMPARE(truncated.value().checkedNextSequence,quint64(11)); QVERIFY(gap(truncated.value(),u"SequenceGap"));
    auto duplicate=sampleEvent(11,false); duplicate["eventId"]="event-10";
    auto duplicated=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,12),{sampleEvent(10,true),duplicate},Processed);
    QVERIFY(duplicated); QVERIFY(gap(duplicated.value(),u"DuplicateEventId")); QCOMPARE(duplicated.value().checkedNextSequence,quint64(11));
    auto corrupt=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,11),{QJsonObject{{"bad",true}}},Processed);
    QVERIFY(corrupt); QVERIFY(gap(corrupt.value(),u"InvalidEvent")); QCOMPARE(corrupt.value().checkedNextSequence,quint64(10));
}
void AlarmAnchorReplayTest::rejectsUnrelatedAnchorsOrChangedOriginalRules()
{
    const auto start=view(1,10);
    QVector<alarm::AlarmRecoveryAnchorView> invalid;
    auto end=view(2,11); end.anchor.captureId="capture-new"; invalid.append(end);
    end=view(2,11); end.anchor.eventStreamId="events-new"; invalid.append(end);
    end=view(2,11); end.ordinal=1; invalid.append(end);
    end=view(2,11); end.pointRules[0].ruleVersion="v2"; invalid.append(end);
    end=view(2,11); end.pointRules.clear(); invalid.append(end);
    end=view(2,9); invalid.append(end);
    for(const auto &candidate:invalid) QVERIFY(!alarm::AlarmAnchorReplay::prepare(start,candidate,{sampleEvent(10,false)},Processed));
    QVERIFY(!alarm::AlarmAnchorReplay::prepare(start,view(2,11),{sampleEvent(10,false)},{500,1000000000}));
}
void AlarmAnchorReplayTest::deterministicReportsRejectForgedEvidence()
{
    auto prepared=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,12),{sampleEvent(10,true),sampleEvent(11,false)},Processed);
    QVERIFY(prepared); auto again=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,12),{sampleEvent(10,true),sampleEvent(11,false)},{999,0});
    QVERIFY(again); QCOMPARE(prepared.value().transitions[0].recordId,again.value().transitions[0].recordId);
    QCOMPARE(prepared.value().transitions[1].occurrenceId,again.value().transitions[1].occurrenceId);
    auto bad=prepared.value(); bad.transitions.removeLast(); QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    bad=prepared.value(); bad.transitions[0].recordId=QString(64,'b'); QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    bad=prepared.value(); bad.checkedNextSequence++; QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    bad=prepared.value(); bad.pointInputCount++; QVERIFY(alarm::encodeAlarmAnchorReplayReportJson(bad).isEmpty());
    bad=prepared.value(); bad.pointInputCount=-1; QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    if constexpr(sizeof(qsizetype)>4) {
        bad=prepared.value(); bad.pointInputCount+=qsizetype(quint64(1)<<32);
        QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    }
    bad=prepared.value(); bad.transitions[1].transition=alarm::AlarmTransitionKind::Acknowledged;
    QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    bad=prepared.value(); bad.transitions[0].occurrenceOrigin=static_cast<alarm::AlarmAnchorReplayOccurrenceOrigin>(-1);
    QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
    bad=prepared.value(); bad.rules[0].comparison=alarm::AlarmAnchorReplayComparison::Mismatch; QVERIFY(!alarm::validateAlarmAnchorReplayReport(bad));
}
void AlarmAnchorReplayTest::inputAndTransitionBudgetsAreBounded()
{
    auto tooFar=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,1011),{},Processed);
    QVERIFY(!tooFar); QCOMPARE(tooFar.error().code,persistence::DbErrorCode::CapacityExceeded);
    QJsonArray tooMany; for(int i=0;i<1001;++i) tooMany.append(sampleEvent(10,false));
    auto overloaded=alarm::AlarmAnchorReplay::prepare(view(1,10),view(2,11),tooMany,Processed);
    QVERIFY(!overloaded); QCOMPARE(overloaded.error().code,persistence::DbErrorCode::CapacityExceeded);
    auto start=view(1,10),end=view(2,27,true); start.pointRules.clear();
    for(int i=0;i<256;++i) start.pointRules.append(rule(QStringLiteral("rule-%1").arg(i)));
    end.pointRules=start.pointRules;
    QJsonArray toggles; for(int i=0;i<17;++i) toggles.append(sampleEvent(quint64(10+i),i%2==0));
    auto transitions=alarm::AlarmAnchorReplay::prepare(start,end,toggles,Processed);
    QVERIFY(!transitions); QCOMPARE(transitions.error().code,persistence::DbErrorCode::CapacityExceeded);
}
QTEST_GUILESS_MAIN(AlarmAnchorReplayTest)
#include "test_alarm_anchor_replay.moc"
