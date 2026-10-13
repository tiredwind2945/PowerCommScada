#include "powercommscada/alarm/AlarmCheckpointReplay.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QtTest>

using namespace powercommscada;
namespace {
alarm::AlarmRule sampleRule()
{return {"project-1","node-1","rule-1","v1","revision-1","point-1","binding-1","channel-1"};}
realtime::PointState samplePoint(quint64 sequence,bool value)
{
    return {"point-1","binding-1","channel-1",5,value,
        {realtime::Validity::Good,realtime::Freshness::Fresh,false,false,realtime::RawQuality{"iec104",0}},
        realtime::SourceInstant{{qint64(sequence),234000000},realtime::TimePrecision::Millisecond,false},
        {qint64(100+sequence),345000000}};
}
alarm::AlarmRecoveryAnchorView sampleView(quint64 ordinal,quint64 next,bool value=false)
{
    alarm::AlarmRecoveryAnchorView view;view.ordinal=ordinal;
    view.anchor.anchorId=QStringLiteral("anchor-%1").arg(ordinal);
    view.anchor.identity={"project-1","node-1",QStringLiteral("instance-%1").arg(ordinal),
        "revision-1",QStringLiteral("stream-%1").arg(ordinal)};
    view.anchor.sessionEpoch=ordinal;view.anchor.snapshotId=QStringLiteral("snapshot-%1").arg(ordinal);
    view.anchor.pointNextSequence=1;view.anchor.chunksSha256=QByteArray(32,char(ordinal));
    view.anchor.eventStreamId="event-stream-1";view.anchor.eventReplayFrom=1;view.anchor.eventNextSequence=next;
    view.anchor.captureId="capture-1";view.point=samplePoint(next-1,value);view.pointRules={sampleRule()};
    view.receivedNextSequence=next;view.consumerNextSequence=1;view.inputStatus=alarm::AlarmAnchorInputStatus::Covered;
    return view;
}
QJsonObject sampleEvent(quint64 sequence,bool value)
{
    auto view=sampleView(1,sequence+1,value);
    auto object=alarm::encodeAlarmRecoveryAnchorViewJson(view)["point"].toObject();
    object["eventId"]=QStringLiteral("event-%1").arg(sequence);object["sequence"]=QString::number(sequence);
    object["eventKind"]="pointTransition";object["effectiveConfigRevision"]="revision-1";
    object["origin"]="replay";object["sourceEventId"]=QJsonValue::Null;object["sourceSequence"]=QJsonValue::Null;
    return object;
}
alarm::AlarmRecoveryAnchorView analogView(quint64 ordinal,quint64 next,double value)
{
    auto view=sampleView(ordinal,next);view.point.value=value;
    view.pointRules[0].kind=alarm::AlarmConditionKind::AnalogHigh;
    view.pointRules[0].threshold=10;view.pointRules[0].hysteresis=2;return view;
}
QJsonObject analogEvent(quint64 sequence,double value)
{auto object=sampleEvent(sequence,false);object["value"]=QJsonObject{{"kind","float64"},{"value",value}};return object;}
alarm::AlarmInput boundary(const alarm::AlarmRecoveryAnchorView &view)
{
    const auto &i=view.anchor.identity;
    return {{i.projectId,i.nodeId,i.instanceId,i.configRevision,i.streamId},view.anchor.pointNextSequence-1,
        QStringLiteral("input-%1").arg(view.ordinal),alarm::AlarmInputOrigin::Live,view.point};
}
alarm::AlarmRecoveryCheckpointRecord wrap(const alarm::AlarmRecoveryAnchorView &view,const alarm::AlarmStateMachine &machine)
{
    alarm::AlarmRecoveryCheckpointRecord record;record.anchorOrdinal=view.ordinal;record.anchor=view.anchor;
    record.capturedTime={qint64(800+view.ordinal),567000000};
    record.runtime={machine.rule(),machine.state(),machine.checkpoint()};
    record.checkpointId=alarm::alarmRecoveryCheckpointId(record.anchor,record.runtime);return record;
}
alarm::AlarmRecoveryCheckpointRecord checkpoint(const alarm::AlarmRecoveryAnchorView &view,bool primerActive=false,bool acknowledged=false)
{
    alarm::AlarmStateMachine machine(view.pointRules[0]);
    if(primerActive) {
        auto previous=boundary(view);previous.inputId="prime";previous.point.receivedTime.seconds--;
        previous.point.value=machine.rule().kind==alarm::AlarmConditionKind::AnalogHigh
            ?realtime::TypedValue(machine.rule().threshold+machine.rule().hysteresis+1):realtime::TypedValue(true);
        if(!machine.commit(machine.prepareBoundary(previous)))return {};
    }
    if(!machine.commit(machine.prepareBoundary(boundary(view))))return {};
    if(acknowledged&&!machine.commit(machine.prepareAcknowledgement({machine.state().occurrenceId,"operator-1","ack-1",{700,123000000}})))return {};
    return wrap(view,machine);
}
alarm::AlarmRecoveryCheckpointRecord continued(const alarm::AlarmRecoveryCheckpointRecord &start,const alarm::AlarmRecoveryAnchorView &end,bool acknowledged=false)
{
    alarm::AlarmStateMachine machine(start.runtime.rule);
    if(!machine.restoreStale(start.runtime.checkpointBytes)||!machine.commit(machine.prepareBoundary(boundary(end))))return {};
    if(acknowledged&&!machine.commit(machine.prepareAcknowledgement({machine.state().occurrenceId,"operator-1","ack-1",{700,123000000}})))return {};
    return wrap(end,machine);
}
alarm::AlarmRecoveryCheckpointRecord withOriginalOccurrence(alarm::AlarmRecoveryCheckpointRecord record,QString occurrence)
{
    // Valid archived v1 state permits a stable ID which is not a hash. Preserve
    // its full checkpoint encoding, including checksum, as a historical fixture.
    auto object=QJsonDocument::fromJson(record.runtime.checkpointBytes.mid(40)).object();
    auto state=object["state"].toObject();state["occurrenceId"]=occurrence;object["state"]=state;
    const auto body=QJsonDocument(object).toJson(QJsonDocument::Compact);
    record.runtime.checkpointBytes=record.runtime.checkpointBytes.left(8)
        +QCryptographicHash::hash(body,QCryptographicHash::Sha256)+body;
    if(!alarm::AlarmStateMachine::decodeCheckpoint(record.runtime.rule,record.runtime.checkpointBytes,&record.runtime.state))return {};
    record.checkpointId=alarm::alarmRecoveryCheckpointId(record.anchor,record.runtime);return record;
}
bool hasGap(const alarm::AlarmCheckpointReplayReport &report,QStringView code)
{for(const auto &g:report.gaps)if(g.code==code)return true;return false;}
constexpr realtime::UtcInstant Processed{1000,890000000};
}
class AlarmCheckpointReplayTest final:public QObject {
    Q_OBJECT
private slots:
    void archivedActiveSeedsHysteresisWithoutChangingV1();
    void checkpointRecoveryPreservesActualOccurrenceAndAcknowledgement();
    void checkpointRecoveryPreservesNonHashOriginalOccurrence();
    void newActivationHasStableEventIdentityAndNoAcknowledgementReplay();
    void missingCheckpointsNeverFallBackToSnapshotOrLatestState();
    void delayEvidenceSurvivesButCannotAdvanceFromSoeOnly();
    void qualityAndGlobalGapsStopAllBridging();
    void acknowledgementDifferencesAreExplicitReadOnlyEvidence();
    void originalAcknowledgementChangesSurviveUnsupportedOrBlockedCandidates();
    void endpointOccurrenceNamespacesAreNotComparedAsState();
    void invalidCheckpointEvidenceAndForgedReportsAreRejected();
    void otherPointEvidenceStaysPrivateAndRangesStayBounded();
};
void AlarmCheckpointReplayTest::archivedActiveSeedsHysteresisWithoutChangingV1()
{
    const auto start=analogView(1,10,9),end=analogView(2,11,9);
    const auto first=checkpoint(start,true),last=continued(first,end);
    QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(first,start));QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(last,end));
    const auto v1=alarm::AlarmAnchorReplay::prepare(start,end,{analogEvent(10,9)},Processed);QVERIFY(v1);
    QCOMPARE(v1.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Unsupported);
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{analogEvent(10,9)},Processed);QVERIFY(result);
    QCOMPARE(result.value().rules[0].baselineCondition,alarm::AlarmAnchorReplayCondition::Abnormal);
    QVERIFY(result.value().rules[0].candidateState->active);QVERIFY(result.value().transitions.isEmpty());
    QCOMPARE(result.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Match);
    QVERIFY(hasGap(result.value(),u"SoeOnlyCoverage"));
    const auto json=alarm::encodeAlarmCheckpointReplayReportJson(result.value());QCOMPARE(json.size(),19);
    QCOMPARE(json["schemaVersion"].toInt(),2);QCOMPARE(json["complete"],QJsonValue(false));QCOMPARE(json["installable"],QJsonValue(false));
    const auto row=json["rules"].toArray().first().toObject();QCOMPARE(row.size(),11);
    QCOMPARE(row["startCheckpoint"].toObject()["provenance"].toString(),QString("postBoundary"));
    QCOMPARE(row["candidateState"].toObject().size(),9);QVERIFY(!row["candidateState"].toObject().contains("synchronized"));
    QCOMPARE(alarm::encodeAlarmAnchorReplayReportJson(v1.value())["schemaVersion"].toInt(),1);
}
void AlarmCheckpointReplayTest::checkpointRecoveryPreservesActualOccurrenceAndAcknowledgement()
{
    const auto start=analogView(1,10,9),end=analogView(2,11,7);
    const auto first=checkpoint(start,true,true),last=continued(first,end);
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{analogEvent(10,7)},Processed);QVERIFY(result);
    QCOMPARE(result.value().transitions.size(),1);const auto &transition=result.value().transitions[0];
    QCOMPARE(transition.transition,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(transition.occurrenceOrigin,alarm::AlarmCheckpointReplayOccurrenceOrigin::Checkpoint);
    QCOMPARE(transition.occurrenceId,first.runtime.state.occurrenceId);
    const auto &candidate=*result.value().rules[0].candidateState;QVERIFY(!candidate.active);QVERIFY(candidate.acknowledged);
    QCOMPARE(candidate.acknowledgementId,QString("ack-1"));QCOMPARE(candidate.acknowledgedTime->nanos,quint32(123000000));
    QCOMPARE(result.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Match);
    QCOMPARE(first.runtime.state.active,true);QCOMPARE(last.runtime.state.acknowledged,true);
}
void AlarmCheckpointReplayTest::checkpointRecoveryPreservesNonHashOriginalOccurrence()
{
    const auto start=analogView(1,10,9),end=analogView(2,11,7);
    const auto first=withOriginalOccurrence(checkpoint(start,true,true),QStringLiteral("occ-original"));
    const auto last=continued(first,end);
    QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(first,start));
    QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(last,end));
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{analogEvent(10,7)},Processed);QVERIFY(result);
    const auto again=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{analogEvent(10,7)},{2000,0});QVERIFY(again);
    QCOMPARE(result.value().transitions.size(),1);
    const auto &transition=result.value().transitions[0];
    QCOMPARE(transition.transition,alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(transition.occurrenceOrigin,alarm::AlarmCheckpointReplayOccurrenceOrigin::Checkpoint);
    QCOMPARE(transition.occurrenceId,QString("occ-original"));
    QCOMPARE(transition.recordId,again.value().transitions[0].recordId);
    QCOMPARE(result.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Match);
    const auto json=alarm::encodeAlarmCheckpointReplayReportJson(result.value());QVERIFY(!json.isEmpty());
    QCOMPARE(json["transitions"].toArray()[0].toObject()["occurrenceId"].toString(),QString("occ-original"));
    QVERIFY(result.value().rules[0].candidateState->acknowledged);
}
void AlarmCheckpointReplayTest::newActivationHasStableEventIdentityAndNoAcknowledgementReplay()
{
    const auto start=sampleView(1,10),end=sampleView(2,11,true);
    const auto first=checkpoint(start),last=checkpoint(end);
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true)},Processed);QVERIFY(result);
    const auto again=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true)},{2000,0});QVERIFY(again);
    QCOMPARE(result.value().transitions.size(),1);QCOMPARE(result.value().transitions[0].recordId,again.value().transitions[0].recordId);
    QCOMPARE(result.value().transitions[0].recordId,result.value().transitions[0].occurrenceId);
    QCOMPARE(result.value().transitions[0].occurrenceOrigin,alarm::AlarmCheckpointReplayOccurrenceOrigin::Event);
    QVERIFY(!result.value().rules[0].candidateState->acknowledged);
    QVERIFY(result.value().rules[0].candidateState->acknowledgementId.isEmpty());
}
void AlarmCheckpointReplayTest::missingCheckpointsNeverFallBackToSnapshotOrLatestState()
{
    const auto start=sampleView(1,10),end=sampleView(2,11,true);const auto first=checkpoint(start),last=checkpoint(end);
    const auto noStart=alarm::AlarmCheckpointReplay::prepare(start,end,{}, {last},{sampleEvent(10,true)},Processed);QVERIFY(noStart);
    QVERIFY(!noStart.value().rules[0].candidateState);QVERIFY(noStart.value().transitions.isEmpty());
    QVERIFY(hasGap(noStart.value(),u"StateCheckpointMissing"));
    QCOMPARE(noStart.value().pointEvidence.pointComparison,alarm::AlarmAnchorReplayComparison::Match);
    const auto noEnd=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{},{sampleEvent(10,true)},Processed);QVERIFY(noEnd);
    QVERIFY(noEnd.value().rules[0].candidateState);QVERIFY(!noEnd.value().rules[0].endCheckpoint);
    QCOMPARE(noEnd.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Indeterminate);
    auto json=alarm::encodeAlarmCheckpointReplayReportJson(noStart.value())["rules"].toArray()[0].toObject();
    QVERIFY(json["startCheckpoint"].isNull());QVERIFY(json["candidateState"].isNull());
}
void AlarmCheckpointReplayTest::delayEvidenceSurvivesButCannotAdvanceFromSoeOnly()
{
    auto start=sampleView(1,10,true),end=sampleView(2,11,true);
    start.pointRules[0].activationDelayMillis=2000;end.pointRules=start.pointRules;
    const auto first=checkpoint(start),last=continued(first,end);QVERIFY(first.runtime.state.pendingActive);
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true)},Processed);QVERIFY(result);
    QVERIFY(!result.value().rules[0].candidateState);QVERIFY(result.value().transitions.isEmpty());
    QCOMPARE(result.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Unsupported);
    QVERIFY(hasGap(result.value(),u"DelayInputCoverageMissing"));
    const auto row=alarm::encodeAlarmCheckpointReplayReportJson(result.value())["rules"].toArray()[0].toObject();
    QCOMPARE(row["startCheckpoint"].toObject()["state"].toObject()["pendingSince"].toObject()["seconds"].toString(),QString("109"));
    QCOMPARE(first.runtime.state.pendingSince->seconds,qint64(109));
}
void AlarmCheckpointReplayTest::qualityAndGlobalGapsStopAllBridging()
{
    const auto start=sampleView(1,10),end=sampleView(2,14);const auto first=checkpoint(start),last=checkpoint(end);
    auto bad=sampleEvent(11,false);auto quality=bad["quality"].toObject();quality["validity"]="bad";bad["quality"]=quality;
    const auto qualityGap=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},
        {sampleEvent(10,true),bad,sampleEvent(12,true),sampleEvent(13,false)},Processed);QVERIFY(qualityGap);
    QCOMPARE(qualityGap.value().transitions.size(),1);QVERIFY(!qualityGap.value().rules[0].candidateState);
    QVERIFY(hasGap(qualityGap.value(),u"QualityIndeterminate"));
    auto changed=sampleEvent(11,false);changed["sourceGeneration"]="6";
    const auto sourceGap=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},
        {sampleEvent(10,true),changed,sampleEvent(12,true),sampleEvent(13,false)},Processed);QVERIFY(sourceGap);
    QCOMPARE(sourceGap.value().transitions.size(),1);QVERIFY(!sourceGap.value().rules[0].candidateState);
    QVERIFY(hasGap(sourceGap.value(),u"SourceChanged"));
    const auto sequenceGap=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true),sampleEvent(12,false)},Processed);QVERIFY(sequenceGap);
    QCOMPARE(sequenceGap.value().transitions.size(),1);QVERIFY(hasGap(sequenceGap.value(),u"SequenceGap"));
}
void AlarmCheckpointReplayTest::acknowledgementDifferencesAreExplicitReadOnlyEvidence()
{
    const auto start=sampleView(1,10,true),end=sampleView(2,11,true);
    const auto first=checkpoint(start),last=checkpoint(end,false,true);
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true)},Processed);QVERIFY(result);
    QVERIFY(hasGap(result.value(),u"AcknowledgementEvidenceChanged"));
    QCOMPARE(result.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Mismatch);
    QVERIFY(!result.value().rules[0].candidateState->acknowledged);QVERIFY(last.runtime.state.acknowledged);
    QVERIFY(result.value().transitions.isEmpty());
}
void AlarmCheckpointReplayTest::originalAcknowledgementChangesSurviveUnsupportedOrBlockedCandidates()
{
    auto start=sampleView(1,10,true),end=sampleView(2,11,false);
    start.pointRules[0].recoveryDelayMillis=2000;end.pointRules=start.pointRules;
    const auto first=checkpoint(start),last=continued(first,end,true);
    QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(first,start));
    QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(last,end));
    QCOMPARE(first.runtime.state.occurrenceId,last.runtime.state.occurrenceId);
    const auto delayed=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,false)},Processed);QVERIFY(delayed);
    QVERIFY(!delayed.value().rules[0].candidateState);
    QCOMPARE(delayed.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Unsupported);
    QVERIFY(hasGap(delayed.value(),u"DelayInputCoverageMissing"));
    QVERIFY(hasGap(delayed.value(),u"AcknowledgementEvidenceChanged"));QVERIFY(delayed.value().transitions.isEmpty());

    start=sampleView(1,10,true);end=sampleView(2,12,true);
    const auto qualityFirst=checkpoint(start),qualityLast=continued(qualityFirst,end,true);
    auto bad=sampleEvent(10,false);auto quality=bad["quality"].toObject();quality["validity"]="bad";bad["quality"]=quality;
    const auto blocked=alarm::AlarmCheckpointReplay::prepare(start,end,{qualityFirst},{qualityLast},{bad,sampleEvent(11,true)},Processed);QVERIFY(blocked);
    QVERIFY(!blocked.value().rules[0].candidateState);
    QCOMPARE(blocked.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Indeterminate);
    QVERIFY(hasGap(blocked.value(),u"QualityIndeterminate"));
    QVERIFY(hasGap(blocked.value(),u"AcknowledgementEvidenceChanged"));QVERIFY(blocked.value().transitions.isEmpty());
    for(const auto *report:{&delayed.value(),&blocked.value()}) {
        qsizetype changes=0;for(const auto &gap:report->gaps)if(gap.code==u"AcknowledgementEvidenceChanged")++changes;
        QCOMPARE(changes,qsizetype(1));QVERIFY(alarm::validateAlarmCheckpointReplayReport(*report));
    }

    // A supported candidate and its original endpoint evidence can both notice
    // the same acknowledgement difference; the public gap is emitted once.
    const auto supported=alarm::AlarmCheckpointReplay::prepare(start,end,{qualityFirst},{qualityLast},
        {sampleEvent(10,true),sampleEvent(11,true)},Processed);QVERIFY(supported);
    qsizetype changes=0;for(const auto &gap:supported.value().gaps)if(gap.code==u"AcknowledgementEvidenceChanged")++changes;
    QCOMPARE(changes,qsizetype(1));QCOMPARE(supported.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Mismatch);
}
void AlarmCheckpointReplayTest::endpointOccurrenceNamespacesAreNotComparedAsState()
{
    const auto start=sampleView(1,10),end=sampleView(2,11,true);const auto first=checkpoint(start),last=checkpoint(end);
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true)},Processed);QVERIFY(result);
    QVERIFY(result.value().rules[0].candidateState->occurrenceId!=last.runtime.state.occurrenceId);
    QCOMPARE(result.value().rules[0].comparison,alarm::AlarmAnchorReplayComparison::Match);
    QVERIFY(!hasGap(result.value(),u"AcknowledgementEvidenceChanged"));
}
void AlarmCheckpointReplayTest::invalidCheckpointEvidenceAndForgedReportsAreRejected()
{
    const auto start=sampleView(1,10),end=sampleView(2,11,true);const auto first=checkpoint(start),last=checkpoint(end);
    auto corrupt=first;corrupt.runtime.checkpointBytes[45]^=1;
    QVERIFY(!alarm::AlarmCheckpointReplay::prepare(start,end,{corrupt},{last},{sampleEvent(10,true)},Processed));
    QVERIFY(!alarm::AlarmCheckpointReplay::prepare(start,end,{first,first},{last},{sampleEvent(10,true)},Processed));
    QVERIFY(!alarm::AlarmCheckpointReplay::prepare(start,end,{last},{last},{sampleEvent(10,true)},Processed));
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{sampleEvent(10,true)},Processed);QVERIFY(result);
    QVERIFY(alarm::validateAlarmCheckpointReplayReport(result.value()));
    auto fake=result.value();fake.transitions[0].transition=alarm::AlarmTransitionKind::Acknowledged;
    QVERIFY(!alarm::validateAlarmCheckpointReplayReport(fake));
    fake=result.value();fake.transitions[0].occurrenceOrigin=static_cast<alarm::AlarmCheckpointReplayOccurrenceOrigin>(9);
    QVERIFY(!alarm::validateAlarmCheckpointReplayReport(fake));
    fake=result.value();fake.rules[0].candidateState->acknowledged=true;QVERIFY(alarm::encodeAlarmCheckpointReplayReportJson(fake).isEmpty());
    fake=result.value();fake.transitions.clear();QVERIFY(!alarm::validateAlarmCheckpointReplayReport(fake));
}
void AlarmCheckpointReplayTest::otherPointEvidenceStaysPrivateAndRangesStayBounded()
{
    const auto start=sampleView(1,10),end=sampleView(2,12,true);const auto first=checkpoint(start),last=checkpoint(end);
    auto other=sampleEvent(10,false);other["pointId"]="private-point";other["bindingId"]="private-binding";
    const auto result=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{other,sampleEvent(11,true)},Processed);QVERIFY(result);
    QCOMPARE(result.value().pointEvidence.pointInputCount,qsizetype(1));QCOMPARE(result.value().transitions.size(),1);
    const auto bytes=QJsonDocument(alarm::encodeAlarmCheckpointReplayReportJson(result.value())).toJson(QJsonDocument::Compact);
    QVERIFY(!bytes.contains("private-point"));QVERIFY(!bytes.contains("private-binding"));QVERIFY(!bytes.contains("checkpointBase64"));
    other["effectiveConfigRevision"]="older-revision";
    const auto mismatch=alarm::AlarmCheckpointReplay::prepare(start,end,{first},{last},{other,sampleEvent(11,true)},Processed);QVERIFY(mismatch);
    QVERIFY(hasGap(mismatch.value(),u"RevisionChanged"));QVERIFY(mismatch.value().transitions.isEmpty());
    auto outside=sampleView(2,1011,true);const auto limit=alarm::AlarmCheckpointReplay::prepare(start,outside,{first},{},{},Processed);
    QVERIFY(!limit);QCOMPARE(limit.error().code,persistence::DbErrorCode::CapacityExceeded);
}
QTEST_GUILESS_MAIN(AlarmCheckpointReplayTest)
#include "test_alarm_checkpoint_replay.moc"
