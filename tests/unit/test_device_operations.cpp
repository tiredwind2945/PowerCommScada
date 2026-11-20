#include "powercommscada/control/Control.h"
#include "powercommscada/control/ControlConfiguration.h"
#include "powercommscada/control/ControlSceneRun.h"
#include <powercomm/controlwire/ExactDecimal.h>
#include <QJsonDocument>
#include <QTest>
#include <limits>
using namespace powercommscada;
using namespace powercommscada::control;
using Decimal=PowerComm::ControlWire::ExactDecimal;
namespace {
ControlTarget target(){
    ControlTarget t;t.targetId="temperature";t.equipmentId="air-1";t.nodeId="node-1";t.pointId="running";
    t.targetBindingId="running-input";t.configRevision="revision-1";t.sourceGeneration="1";t.executionMode="protocol";
    t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Decimal;t.minimum="16";t.maximum="30";
    t.operation=ControlOperation{"设定温度","℃","0.5",{},0};
    t.protocolControl=ControlProtocol{"channel-1",1,500,false,ControlEncoding{50,"parameter","","1","0"}};
    t.feedback=ControlFeedback{"setpoint-readback","setpoint-input","1",false,5000,ControlPredicate{"range","","0.1","0.1"},true};return t;
}
}
class TestDeviceOperations:public QObject {
    Q_OBJECT
private slots:
    void decimalArithmetic(){
        const auto large=Decimal::parse(u"9007199254740993"),one=Decimal::parse(u"1"),small=Decimal::parse(u"0.1");
        QVERIFY(large&&one&&small);QCOMPARE(large->add(*one)->string(),QString("9007199254740994"));
        QCOMPARE(large->subtract(*large)->string(),QString("0"));
        QCOMPARE(Decimal::parse(u"0")->subtract(*small)->string(),QString("-1e-1"));
        QCOMPARE(small->subtract(*Decimal::parse(u"0"))->string(),QString("1e-1"));
        QCOMPARE(small->multiply(*Decimal::parse(u"3"))->string(),QString("3e-1"));
        QVERIFY(Decimal::parse(u"0.3")->multipleOf(*small));QVERIFY(!Decimal::parse(u"0.3000000000000000001")->multipleOf(*small));
        QCOMPARE(Decimal::parse(u"-0")->string(),QString("0"));QVERIFY(!Decimal::parse(u"NaN"));QVERIFY(!Decimal::parse(u"1e99999"));
    }
    void protocolTypesAndBounds(){
        auto t=target();for(int type=45;type<=50;++type){ControlEncoding e{type,"fixed",type<=47?"1":"0.5","1","0"};if(type==49)e.value="32767";
            auto value=encodeControlWireValue(e,*t.operation,{});QVERIFY2(value.has_value(),qPrintable(QString::number(type)));QCOMPARE(value->typeId,type);
            QCOMPARE(value->encodedValue.size(),type<=47?1:type<=49?2:4);
            e.value=type<=47?"3":type==48?"1.00000000000000000001":type==49?"32768":"3.4028234663852887e38";
            QVERIFY(!encodeControlWireValue(e,*t.operation,{}));}
        ControlEncoding normalized{48,"fixed","-0.0000152587890625","1","0"};
        QCOMPARE(encodeControlWireValue(normalized,*t.operation,{})->encodedValue.toHex(),QByteArray("ffff"));
        normalized.value="-0.000015258789062499999999";
        QCOMPARE(encodeControlWireValue(normalized,*t.operation,{})->encodedValue.toHex(),QByteArray("0000"));
        normalized.value="0.000015258789062500000001";
        QCOMPARE(encodeControlWireValue(normalized,*t.operation,{})->encodedValue.toHex(),QByteArray("0100"));
        ControlEncoding mapped{49,"parameter","","0.1","-900719925474099.3"};
        auto value=encodeControlWireValue(mapped,*t.operation,u"9007199254740993");QVERIFY(value);QCOMPARE(value->protocolValue,QString("0"));
        mapped={50,"fixed","1e-100","1","0"};QVERIFY(!encodeControlWireValue(mapped,*t.operation,{}));
    }
    void typedFeedback(){
        ControlPredicate range{"range","","0.1","0.1"};
        QVERIFY(controlPredicateMatches(range,realtime::DecimalValue{225,1},u"22.5"));
        QVERIFY(!controlPredicateMatches(range,realtime::DecimalValue{227,1},u"22.5"));
        QVERIFY(!controlPredicateMatches(range,QString("22.5"),u"22.5"));
        QVERIFY(controlPredicateMatches({"doublePoint","on","",""},realtime::DoublePointState::On));
        QVERIFY(!controlPredicateMatches({"doublePoint","on","",""},realtime::DoublePointState::Intermediate));
        QVERIFY(controlPredicateMatches({"enum","auto","",""},realtime::EnumerationValue{"auto"}));
        QVERIFY(controlPredicateMatches({"enum","","",""},realtime::EnumerationValue{"heat"},u"heat"));
        QVERIFY(!controlPredicateMatches({"enum","","",""},realtime::EnumerationValue{"cool"},u"heat"));
        QVERIFY(controlPredicateMatches({"boolean","","",""},false,u"false"));
        QVERIFY(!controlPredicateMatches({"boolean","true","",""},qint64(1)));
        QVERIFY(controlObservationSupportsPredicate({"boolean","true","",""},false));
        QVERIFY(!controlObservationSupportsPredicate({"boolean","true","",""},qint64(1)));
        QVERIFY(controlObservationSupportsPredicate(range,realtime::DecimalValue{227,1}));
        QVERIFY(!controlObservationSupportsPredicate(range,realtime::EnumerationValue{"1"}));
        QVERIFY(!controlObservationSupportsPredicate(range,std::numeric_limits<double>::infinity()));
    }
    void frozenWireDescriptor(){
        const auto t=target();const auto &encoding=*t.protocolControl->encoding;
        const auto value=encodeControlWireValue(encoding,*t.operation,u"22.5");QVERIFY(value);
        const auto descriptor=controlWireValueToJson(*value);QVERIFY(!descriptor.isEmpty());
        QVERIFY(controlWireValueMatches(descriptor,encoding,*t.operation,u"22.5"));
        QVERIFY(!controlWireValueMatches(descriptor,encoding,*t.operation,u"23"));
        auto changed=descriptor;changed["encodedHex"]="00000000";QVERIFY(!controlWireValueMatches(changed,encoding,*t.operation,u"22.5"));
        changed=descriptor;changed["typeId"]=49;QVERIFY(!controlWireValueMatches(changed,encoding,*t.operation,u"22.5"));
        changed=descriptor;changed["approved"]=true;QVERIFY(!controlWireValueMatches(changed,encoding,*t.operation,u"22.5"));
    }
    void typedObservationEvidence(){
        const QVector<realtime::TypedValue> values{false,realtime::DoublePointState::On,qint64(-9223372036854775807LL-1),
            std::numeric_limits<quint64>::max(),-0.0,realtime::DecimalValue{225,1},realtime::EnumerationValue{"heat"}};
        for(const auto &value:values){const auto encoded=controlObservationValueToJson(value);QVERIFY(!encoded.isEmpty());
            realtime::TypedValue decoded;QVERIFY(decodeControlObservationValue(encoded,&decoded));
            QCOMPARE(controlObservationValueToJson(decoded),encoded);}
        realtime::TypedValue result;
        QVERIFY(!decodeControlObservationValue({{"type","int64"},{"value","01"}},&result));
        QVERIFY(!decodeControlObservationValue({{"type","uint64"},{"value","18446744073709551616"}},&result));
        QVERIFY(!decodeControlObservationValue({{"type","float64"},{"value","7ff0000000000000"}},&result));
        QVERIFY(!decodeControlObservationValue({{"type","boolean"},{"value",1}},&result));
        QVERIFY(!decodeControlObservationValue({{"type","doublePoint"},{"value",4}},&result));
        QVERIFY(controlObservationValueToJson(std::numeric_limits<double>::infinity()).isEmpty());
        QVERIFY(controlObservationValueToJson(QString("not a typed observation")).isEmpty());
    }
    void typedFeedbackEvidenceIsBoundToRequest(){
        auto t=target();t.enabled=true;t.approvalRequired=false;
        const auto created=QDateTime::fromString("2026-11-20T00:00:00.000Z",Qt::ISODateWithMs);
        ControlCommand c;c.projectId="project-1";c.commandId="command-1";c.idempotencyKey="command-1";c.target=t;
        c.parameter={ControlParameterType::Decimal,"22.5"};c.actor={"operator-1","83111e8b-98f2-4a0f-a3b4-453cb72ab7b2",3};
        c.createdAtUtc=created;c.updatedAtUtc=created.addSecs(3);c.deadlineUtc=created.addSecs(30);
        c.status=ControlStatus::ProtocolCompleted;c.executionGeneration=1;c.reasonCode="CONTROL_PROTOCOL_FEEDBACK_MATCHED";
        ControlFeedbackEvidence e;e.armedAtUtc=created.addSecs(1);e.protocolCompletedAtUtc=created.addSecs(2);
        e.deadlineUtc=created.addSecs(6);e.streamId="stream-1";e.baselineReceived={created.toSecsSinceEpoch(),0};
        e.sample={{"sequence","9"},{"value",controlObservationValueToJson(realtime::DecimalValue{225,1})},
            {"receivedSeconds",QString::number(created.addSecs(3).toSecsSinceEpoch())},{"receivedNanos",0},{"sourceTime",QJsonValue::Null},
            {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false}}}};
        c.feedbackEvidence=e;c.requestSha256=controlCommandDigest(c);
        QString error;QVERIFY2(validateControlCommand(c,&error),qPrintable(error));
        const auto bytes=encodeControlCommand(c);ControlCommand decoded;QVERIFY(decodeControlCommand(bytes,&decoded));
        QCOMPARE(controlCommandToJson(decoded),controlCommandToJson(c));
        auto commandJson=controlCommandToJson(c);QVERIFY(commandJson["wireValue"].isObject());
        auto wire=commandJson["wireValue"].toObject();wire["encodedHex"]="00000000";commandJson["wireValue"]=wire;
        QVERIFY(!decodeControlCommand(QJsonDocument(commandJson).toJson(QJsonDocument::Compact),&decoded));
        commandJson=controlCommandToJson(c);commandJson.remove("wireValue");
        QVERIFY(!decodeControlCommand(QJsonDocument(commandJson).toJson(QJsonDocument::Compact),&decoded));
        auto forged=c;forged.feedbackEvidence->sample["value"]=controlObservationValueToJson(realtime::DecimalValue{227,1});
        QVERIFY(!validateControlCommand(forged));
        forged=c;forged.feedbackEvidence->sample["value"]=true;QVERIFY(!validateControlCommand(forged));
        forged=c;forged.feedbackEvidence->sample["value"]=QJsonObject{{"type","float64"},{"value","7ff8000000000000"}};
        QVERIFY(!validateControlCommand(forged));
    }
    void versionedRoundTripAndStep(){
        auto t=target();QString error;QVERIFY2(validateControlTarget(t,&error),qPrintable(error));
        QVERIFY(validateControlParameter({ControlParameterType::Decimal,"22.5"},t));
        QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"22.500000000000000001"},t));
        const auto json=controlTargetToJson(t);ControlTarget copy;QVERIFY(decodeControlTarget(json,&copy));QCOMPARE(controlTargetToJson(copy),json);
        auto extra=json;extra["approved"]=true;QVERIFY(!decodeControlTarget(extra,&copy));
        ControlTargetSet set;set.projectId="project-1";set.revisionId=t.configRevision;set.targets={t};
        QVERIFY(!validateControlTargetSet(set));set.schemaVersion=2;QVERIFY(validateControlTargetSet(set));
        const auto bytes=encodeControlTargetSet(set);ControlTargetSet restored;QVERIFY(decodeControlTargetSet(bytes,&restored));QCOMPARE(restored.schemaVersion,2);QCOMPARE(encodeControlTargetSet(restored),bytes);
        t.enabled=true;t.feedback.reset();QVERIFY(!validateControlTarget(t));
    }
    void modeAndLegacyIsolation(){
        auto t=target();t.action=ControlAction::Mode;t.parameterType=ControlParameterType::Enumeration;t.minimum.clear();t.maximum.clear();t.operation->step.clear();
        t.operation->choices={{"cool","制冷","1"},{"heat","制热","2"}};t.protocolControl->encoding=ControlEncoding{49,"choice","","1","0"};
        t.feedback->parameterRelative=true;t.feedback->predicate=ControlPredicate{"enum","","",""};
        QVERIFY(validateControlTarget(t));QVERIFY(validateControlParameter({ControlParameterType::Enumeration,"heat"},t));QVERIFY(!validateControlParameter({ControlParameterType::Enumeration,"unknown"},t));
        t.operation.reset();QVERIFY(!validateControlTarget(t));
        QVERIFY(controlSceneCommandId(u"scene",QString(32,'a'),8).isEmpty());QVERIFY(!controlSceneCommandId(u"scene",QString(32,'a'),15,2).isEmpty());
    }
    void frozenSceneApprovalStopAndRestart(){
        auto t=target();t.enabled=true;
        ControlTargetSet set;set.schemaVersion=2;set.projectId="project-1";set.revisionId="revision-1";set.rowVersion=2;set.revisionRowVersion=7;set.targets={t};
        ControlScene scene;scene.sceneId="air-scene";scene.name="逐步设定";scene.enabled=true;scene.durationSeconds=900;
        for(int i=0;i<16;++i)scene.steps.append({t.targetId,{ControlParameterType::Decimal,i%2?"23":"22.5"}});set.scenes={scene};
        const auto now=QDateTime::fromString("2026-11-19T00:00:00.000Z",Qt::ISODateWithMs);
        ControlActor actor{"operator-1","83111e8b-98f2-4a0f-a3b4-453cb72ab7b2",3};
        auto frozen=freezeControlSceneRun(set,QString(32,'a'),actor,QByteArray(64,'b'),now);QVERIFY(frozen);QCOMPARE(frozen->status,ControlRunStatus::AwaitingApproval);
        auto run=*frozen;ControlSceneRun restored;QVERIFY(decodeControlSceneRun(QJsonDocument(controlSceneRunToJson(run)).toJson(QJsonDocument::Compact),&restored));
        QCOMPARE(controlSceneRunToJson(restored),controlSceneRunToJson(run));
        auto tampered=run;tampered.frozen.scenes[0].steps[0].parameter.value="25";QVERIFY(!validateControlSceneRun(tampered));
        auto approved=run;approved.status=ControlRunStatus::Ready;approved.rowVersion++;approved.updatedAtUtc=approved.approvedAtUtc=approved.startedAtUtc=now.addSecs(1);approved.deadlineUtc=approved.startedAtUtc.addSecs(900);approved.approver=actor;
        QVERIFY(!validateControlSceneRun(approved));approved.approver={"operator-2","b6efc105-a340-42df-97b5-ea8f0a5c3fea",4};
        QVERIFY(validateControlSceneRun(approved));QVERIFY(controlSceneRunTransitionAllowed(run,approved));
        auto running=approved;running.status=ControlRunStatus::Running;running.rowVersion++;running.updatedAtUtc=now.addSecs(2);running.steps[0].status=ControlRunStepStatus::Prepared;running.steps[0].commandRowVersion=1;
        QVERIFY(controlSceneRunTransitionAllowed(approved,running));
        auto rejectedWhileRunning=running;rejectedWhileRunning.steps[0].status=ControlRunStepStatus::Rejected;QVERIFY(!validateControlSceneRun(rejectedWhileRunning));
        auto outOfOrder=running;outOfOrder.steps[1].status=ControlRunStepStatus::Prepared;outOfOrder.steps[1].commandRowVersion=1;QVERIFY(!validateControlSceneRun(outOfOrder));
        auto stopping=running;stopping.rowVersion++;stopping.updatedAtUtc=stopping.stopRequestedAtUtc=now.addSecs(3);stopping.stopActor=actor;QVERIFY(controlSceneRunTransitionAllowed(running,stopping));
        auto sendAfterStop=stopping;sendAfterStop.rowVersion++;sendAfterStop.steps[0].status=ControlRunStepStatus::Sent;sendAfterStop.steps[0].commandRowVersion=2;QVERIFY(!controlSceneRunTransitionAllowed(stopping,sendAfterStop));
        auto sent=running;sent.rowVersion++;sent.updatedAtUtc=now.addSecs(3);sent.steps[0].status=ControlRunStepStatus::Sent;sent.steps[0].commandRowVersion=2;QVERIFY(controlSceneRunTransitionAllowed(running,sent));
        auto interrupted=interruptControlSceneRun(sent,now.addSecs(4));QVERIFY(validateControlSceneRun(interrupted));QVERIFY(controlSceneRunTransitionAllowed(sent,interrupted));
        QCOMPARE(interrupted.steps[0].status,ControlRunStepStatus::Unknown);QCOMPARE(interrupted.steps[1].status,ControlRunStepStatus::Cancelled);
        QVERIFY(!controlSceneRunTransitionAllowed(interrupted,running));interrupted.archived=true;QVERIFY(validateControlSceneRun(interrupted));
        auto autoSet=set;autoSet.targets[0].approvalRequired=false;autoSet.scenes[0].trigger=ControlSceneTrigger{"pointBoolean","auto-rule","node-1","running","running-input",{},"true"};
        auto automatic=freezeControlSceneRun(autoSet,QString(32,'c'),{"auto-rule",{},1,true},QByteArray(64,'d'),now);QVERIFY(automatic);QCOMPARE(automatic->status,ControlRunStatus::Ready);
        autoSet.targets[0].approvalRequired=true;QVERIFY(!freezeControlSceneRun(autoSet,QString(32,'c'),{"auto-rule",{},1,true},QByteArray(64,'d'),now));
    }
    void presetsStayUnboundAndDisabled(){
        for(const auto category:{u"lighting",u"fan",u"pump",u"airConditioner",u"generic"}){
            auto rows=controlDevicePreset(category,u"device-1",u"revision-1",u"draft");QVERIFY(!rows.isEmpty());
            for(auto t:rows){QVERIFY(!t.enabled);QVERIFY(t.approvalRequired);QVERIFY(t.pointId.isEmpty());QVERIFY(!t.protocolControl);QVERIFY(!t.feedback);
                ControlTarget restored;QVERIFY(decodeControlTarget(controlTargetToJson(t),&restored));QCOMPARE(controlTargetToJson(restored),controlTargetToJson(t));
                t.enabled=true;QVERIFY(!validateControlTarget(t));}
        }
        QVERIFY(controlDevicePreset(u"doorLock",u"device-1",u"revision-1",u"draft").isEmpty());
    }
    void configurationPatchBounds(){
        ControlConfigurationPatch p;p.projectId="project-1";p.revisionId="revision-1";p.operationId="patch-1";p.expectedRevisionRowVersion=4;
        p.upsertTargets={target()};QVERIFY(validateControlConfigurationPatch(p));
        ControlConfigurationPatch decoded;QVERIFY(decodeControlConfigurationPatch(controlConfigurationPatchToJson(p),&decoded));
        QCOMPARE(controlConfigurationPatchToJson(decoded),controlConfigurationPatchToJson(p));
        auto value=controlConfigurationPatchToJson(p);value["expectedRowVersion"]=0;QVERIFY(!decodeControlConfigurationPatch(value,&decoded));
        p.removeTargetIds={target().targetId};QVERIFY(!validateControlConfigurationPatch(p));p.removeTargetIds.clear();
        p.upsertTargets[0].configRevision="foreign";QVERIFY(!validateControlConfigurationPatch(p));p.upsertTargets.clear();QVERIFY(!validateControlConfigurationPatch(p));
        for(int i=0;i<100;++i)p.removeTargetIds.append("target-"+QString::number(i));QVERIFY(validateControlConfigurationPatch(p));
        p.removeTargetIds.append("overflow");QVERIFY(!validateControlConfigurationPatch(p));
    }
    void capacity(){
        ControlTargetSet set;set.schemaVersion=2;set.projectId="project-1";set.revisionId="revision-1";
        auto base=target();for(int i=0;i<10000;++i){auto t=base;t.targetId="target-"+QString::number(i);t.equipmentId="equipment-"+QString::number(i/10);set.targets.append(t);}
        QVERIFY(validateControlTargetSet(set));set.targets.append(base);QVERIFY(!validateControlTargetSet(set));set.targets.removeLast();
        set.targets.last().equipmentId="equipment-over-limit";QVERIFY(!validateControlTargetSet(set));
    }
};
QTEST_GUILESS_MAIN(TestDeviceOperations)
#include "test_device_operations.moc"
