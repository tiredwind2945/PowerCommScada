#include "powercommscada/control/ProtocolControlAuthorization.h"
#include "integration/scada/protocolauthorizationexchange.h"
#include <QtTest>
#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/controlwire/ProtocolCommand.h>
using namespace powercommscada::control;
using namespace PowerComm::ControlWire;
using PowerCommForwarder::Scada::ProtocolAuthorizationExchange;
namespace {
const auto start=QDateTime::fromString("2026-10-18T01:00:00.000Z",Qt::ISODateWithMs);
ControlCommand command(){
    ControlCommand c;c.projectId="project-1";c.commandId="command-1";c.idempotencyKey="key-1";
    c.actor={"operator-1","11111111-1111-4111-8111-111111111111",1};
    auto &t=c.target;t.targetId="target-1";t.equipmentId="fan-1";t.nodeId="node-1";t.pointId="point-1";t.targetBindingId="binding-1";
    t.configRevision="revision-1";t.sourceGeneration="3";t.enabled=true;t.approvalRequired=false;t.executionMode="protocol";
    t.protocolControl=ControlProtocol{"channel-1",1,500,true};c.status=ControlStatus::Dispatching;c.executionGeneration=9;
    c.createdAtUtc=c.updatedAtUtc=start;c.deadlineUtc=start.addSecs(60);c.rowVersion=1;c.requestSha256=controlCommandDigest(c);return c;
}
Execution execution(const ControlCommand &c){const auto &t=c.target;const auto&p=*t.protocolControl;
    return {c.projectId,c.commandId,t.nodeId,p.channelId,t.configRevision,t.targetBindingId,t.sourceGeneration,c.executionGeneration,7,p.commonAddress,p.ioa,p.close,c.deadlineUtc,controlCommandToJson(c)};}
QJsonObject check(const ControlCommand&c,QString phase="select"){return challenge(execution(c),"instance-1",phase,QString::fromLatin1(c.requestSha256));}
}
class ProtocolAuthorizationTest:public QObject {
 Q_OBJECT
private slots:
 void typedWireIsBoundAndDoesNotDowngrade(){
    auto c=command();auto &t=c.target;t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Decimal;
    t.minimum="16";t.maximum="30";t.operation=ControlOperation{"温度","℃","0.5",{},0};
    t.protocolControl=ControlProtocol{"channel-1",1,500,false,ControlEncoding{50,"parameter","","1","0"}};
    t.feedback=ControlFeedback{"feedback-1","feedback-binding-1","3",false,5000,ControlPredicate{"range","","0.1","0.1"},true};
    c.parameter={ControlParameterType::Decimal,"22.5"};ControlFeedbackEvidence e;e.armedAtUtc=start;e.deadlineUtc=start.addSecs(5);
    e.streamId="point-stream";e.baselineReceived={start.toSecsSinceEpoch(),0};c.feedbackEvidence=e;
    c.requestSha256=controlCommandDigest(c);QVERIFY(validateControlCommand(c));
    const auto original=controlCommandToJson(c);
    const auto makeRequest=[&](const QJsonObject &json){auto routed=execution(c);routed.command=json;
        return QJsonObject{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",c.projectId},{"commandId",c.commandId},
            {"nodeId",c.target.nodeId},{"instanceId","instance-1"},{"sessionEpoch","9"},{"channelGeneration","7"},
            {"executionSha256",QString::fromLatin1(routed.digest().toHex())},{"command",json}};};
    QVERIFY(requestExecution(makeRequest(original)));QVERIFY(pendingProtocolFeedback(original));
    for(int mode=0;mode<8;++mode){auto changed=original;auto wire=changed["wireValue"].toObject();
        switch(mode){case 0:wire["encodedHex"]="00000000";break;case 1:wire["encodedHex"]="0000B441";break;
        case 2:wire["encodedHex"]="0000807f";break;case 3:wire["typeId"]=49;break;
        case 4:wire["extra"]=true;break;case 5:wire["engineeringValue"]="23";break;
        case 6:changed["schemaVersion"]=1;break;case 7:changed.remove("feedbackEvidence");break;}
        if(mode<6)changed["wireValue"]=wire;QVERIFY(!requestExecution(makeRequest(changed)));
    }
    auto changed=original;auto wire=changed["wireValue"].toObject();wire["encodedHex"]="00000000";changed["wireValue"]=wire;
    QJsonObject identity;for(const auto key:{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline","wireValue"})identity[key]=changed[key];
    changed["requestSha256"]=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
    QVERIFY(!requestExecution(makeRequest(changed))); // Rehashed forged bytes still disagree with the source mapping.
    ProtocolControlAuthorization center(c,"instance-1",7,[]{return start;});QVERIFY(!center.closed());
    QVERIFY(center.respond(check(c),[](const auto &){return true;})["authorized"].toBool());
 }
 void protocolFeedbackBaselineAndDigest(){
    auto c=command();c.target.feedback=ControlFeedback{"feedback-1","feedback-binding-1","3",true,5000};
    ControlFeedbackEvidence evidence;evidence.armedAtUtc=start;evidence.deadlineUtc=start.addSecs(5);
    evidence.streamId="point-stream";evidence.baselineReceived={start.toSecsSinceEpoch(),0};c.feedbackEvidence=evidence;
    c.requestSha256=controlCommandDigest(c);QVERIFY(validateControlCommand(c));
    const auto original=controlCommandToJson(c);QVERIFY(pendingProtocolFeedback(original));
    auto makeRequest=[&](const QJsonObject &command){auto e=execution(c);e.command=command;
        return QJsonObject{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",c.projectId},
            {"commandId",c.commandId},{"nodeId",c.target.nodeId},{"instanceId","instance-1"},{"sessionEpoch","9"},
            {"channelGeneration","7"},{"executionSha256",QString::fromLatin1(e.digest().toHex())},{"command",command}};};
    const auto request=makeRequest(original);QVERIFY(requestExecution(request));
    for(int mode=0;mode<9;++mode){auto changed=original;auto e=changed["feedbackEvidence"].toObject();
        switch(mode){case 0:changed.remove("feedbackEvidence");break;
        case 1:e["protocolCompletedAt"]=start.toString(Qt::ISODateWithMs);break;
        case 2:e["sample"]=QJsonObject{{"value",true}};break;
        case 3:e["deadline"]=start.addSecs(6).toString(Qt::ISODateWithMs);break;
        case 4:e["baselineNanos"]="0";break;case 5:e["baselineSeconds"]="01";break;
        case 6:e["streamId"]="";break;case 7:e["extra"]=true;break;
        case 8:{auto t=changed["target"].toObject();t.remove("feedback");changed["target"]=t;break;}}
        if(mode!=0)changed["feedbackEvidence"]=e;
        QVERIFY(!pendingProtocolFeedback(changed));QVERIFY(!requestExecution(makeRequest(changed)));
    }
    auto changed=c;changed.feedbackEvidence->baselineReceived.nanos=1;
    QCOMPARE(controlCommandDigest(changed),c.requestSha256);
    QVERIFY(execution(changed).digest()!=execution(c).digest());
 }
 void contextWireRejectsCoercionAndUnknownFields(){
    QJsonObject q{{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"projectId","project-1"},{"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","7"},{"configRevision","revision-1"},
        {"channelId","channel-1"},{"pointId","point-1"},{"bindingId","binding-1"},{"sourceGeneration","5"},{"commonAddress",1}};
    QVERIFY(validContextQuery(q));QVERIFY(matchesContextResult(contextResult(q,9),q));QVERIFY(matchesContextResult(contextResult(q,0),q));
    for(auto value:{QJsonValue(0),QJsonValue(1.5),QJsonValue("1"),QJsonValue(65536)}){auto bad=q;bad["commonAddress"]=value;QVERIFY(!validContextQuery(bad));}
    auto bad=q;bad["extra"]=true;QVERIFY(!validContextQuery(bad));bad=q;bad["sourceGeneration"]="05";QVERIFY(!validContextQuery(bad));
    auto result=contextResult(q,9);result["available"]=false;QVERIFY(!matchesContextResult(result,q));result=contextResult(q,0);result["available"]="false";QVERIFY(!matchesContextResult(result,q));
 }
 void managedDirectConfigurationDoesNotEnableWireAdmission(){
    auto c=command();
    const auto makeRequest=[&]{
        const auto e=execution(c);
        return QJsonObject{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},
            {"projectId",c.projectId},{"commandId",c.commandId},{"nodeId",c.target.nodeId},
            {"instanceId","instance-1"},{"sessionEpoch","9"},{"channelGeneration","7"},
            {"executionSha256",QString::fromLatin1(e.digest().toHex())},{"command",controlCommandToJson(c)}};
    };
    QVERIFY(requestExecution(makeRequest()));
    c.target.protocolControl->selectBeforeExecute=false;
    c.requestSha256=controlCommandDigest(c);
    QVERIFY(validateControlCommand(c));
    QVERIFY(!requestExecution(makeRequest()));
    // The explicit loopback exception must never authorize a managed project.
    QVERIFY(!requestExecution(makeRequest(),true));
 }
 void managedDirectGrantsExactlyOneExecute(){
    auto c=command();auto &t=c.target;t.action=ControlAction::Close;t.approvalRequired=true;
    t.protocolControl->selectBeforeExecute=false;
    t.feedback=ControlFeedback{"feedback-1","feedback-binding-1","3",true,5000};
    c.approver={"operator-2","22222222-2222-4222-8222-222222222222",2};
    c.approvedAtUtc=start.addMSecs(10);c.updatedAtUtc=start.addMSecs(20);
    ControlFeedbackEvidence e;e.armedAtUtc=c.updatedAtUtc;e.deadlineUtc=e.armedAtUtc.addSecs(5);
    e.streamId="stream";e.baselineReceived={start.toSecsSinceEpoch(),0};c.feedbackEvidence=e;
    c.requestSha256=controlCommandDigest(c);QVERIFY(validateControlCommand(c));
    auto now=start.addMSecs(25);
    ProtocolControlAuthorization disabled(c,"instance-1",7,[&]{return now;});QVERIFY(disabled.closed());
    const auto execute=check(c,"execute");QVERIFY(!execute.isEmpty());QVERIFY(check(c).isEmpty());
    int calls=0;auto approve=[&](const auto &){++calls;return true;};
    ProtocolControlAuthorization mustExecute(c,"instance-1",7,[&]{return now;},true);QVERIFY(!mustExecute.closed());
    auto select=execute;select["phase"]="select";
    QVERIFY(mustExecute.respond(select,approve).isEmpty());QCOMPARE(calls,0);QVERIFY(mustExecute.closed());
    ProtocolControlAuthorization active(c,"instance-1",7,[&]{return now;},true);
    const auto result=active.respond(execute,approve);
    QVERIFY(granted(result,execute,now,c.deadlineUtc));QCOMPARE(calls,1);QVERIFY(active.closed());
    QVERIFY(active.respond(execute,approve).isEmpty());QCOMPARE(calls,1);
 }
 void phasesAndReplay(){
    const auto c=command();QVERIFY(validateControlCommand(c));auto now=start;ProtocolControlAuthorization center(c,"instance-1",7,[&]{return now;});
    ProtocolAuthorizationExchange forward;int checks=0;
    const auto select=forward.begin(execution(c),"instance-1","select",QString::fromLatin1(c.requestSha256),now);
    QVERIFY(!select.isEmpty());QVERIFY(forward.begin(execution(c),"instance-1","select",QString::fromLatin1(c.requestSha256),now).isEmpty());
    auto grant=center.respond(select,[&](const auto &bound){++checks;return bound.requestSha256==c.requestSha256;});
    QVERIFY(forward.finish(grant,now));QVERIFY(!forward.finish(grant,now));
    now=now.addMSecs(50);const auto execute=forward.begin(execution(c),"instance-1","execute",QString::fromLatin1(c.requestSha256),now);
    grant=center.respond(execute,[&](const auto &){++checks;return true;});QVERIFY(forward.finish(grant,now));QCOMPARE(checks,2);QVERIFY(center.closed());
    QVERIFY(center.respond(execute,[&](const auto&){++checks;return true;}).isEmpty());QCOMPARE(checks,2);
 }
 void tamperedContextNeverCallsAuthority(){
    const auto c=command();const QMap<QString,QJsonValue> changes{{"phase","execute"},{"executionSha256",QString(64,'0')},{"requestSha256",QString(64,'0')},
        {"sessionEpoch","10"},{"instanceId","other"},{"nodeId","other"},{"projectId","other"},{"commandId","other"},{"requestId","bad"},{"extra",true}};
    for(auto it=changes.begin();it!=changes.end();++it){ProtocolControlAuthorization center(c,"instance-1",7,[]{return start;});auto r=check(c);r[it.key()]=it.value();int calls=0;
        QVERIFY(center.respond(r,[&](const auto&){++calls;return true;}).isEmpty());QCOMPARE(calls,0);QVERIFY(center.closed());}
    ProtocolControlAuthorization wrongGeneration(c,"instance-1",8,[]{return start;});QVERIFY(wrongGeneration.respond(check(c),[](const auto&){return true;}).isEmpty());
 }
 void revokeAndSlowAuthorization(){
    const auto c=command();auto now=start;ProtocolControlAuthorization center(c,"instance-1",7,[&]{return now;});
    QVERIFY(center.respond(check(c),[](const auto&){return true;})["authorized"].toBool());
    auto denied=center.respond(check(c,"execute"),[](const auto&){return false;});QVERIFY(!denied["authorized"].toBool());QVERIFY(center.closed());
    ProtocolControlAuthorization slow(c,"instance-1",7,[&]{return now;});denied=slow.respond(check(c),[&](const auto&){now=c.deadlineUtc;return true;});QVERIFY(!denied["authorized"].toBool());
    now=start;ProtocolControlAuthorization lost(c,"instance-1",7,[&]{return now;});denied=lost.respond(check(c),[&](const auto&){lost.revoke();return true;});QVERIFY(!denied["authorized"].toBool());
 }
 void lateOrWrongPhaseResponseConsumed(){
    const auto c=command();for(int mode=0;mode<7;++mode){auto now=start;ProtocolControlAuthorization center(c,"instance-1",7,[&]{return now;});ProtocolAuthorizationExchange f;
        const auto r=f.begin(execution(c),"instance-1","select",QString::fromLatin1(c.requestSha256),now);auto g=center.respond(r,[](const auto&){return true;});
        switch(mode){case 0:now=now.addMSecs(1500);break;case 1:g["phase"]="execute";break;case 2:g["grantUntil"]=now.addSecs(3).toString(Qt::ISODateWithMs);break;
            case 3:g["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);break;case 4:g["authorized"]="true";break;case 5:f.reset();break;case 6:now=now.addMSecs(-1);break;}
        QVERIFY(!f.finish(g,now));QVERIFY(!f.finish(center.respond(r,[](const auto&){return true;}),now));
    }
 }
 void phaseCannotReuseSelectionNonce(){
    const auto c=command();ProtocolControlAuthorization center(c,"instance-1",7,[]{return start;});auto r=check(c);int calls=0;
    QVERIFY(center.respond(r,[&](const auto&){++calls;return true;})["authorized"].toBool());
    r["phase"]="execute";QVERIFY(center.respond(r,[&](const auto&){++calls;return true;}).isEmpty());QCOMPARE(calls,1);QVERIFY(center.closed());
 }
 void incompleteOrArchivedContextIsClosed(){
    for(int mode=0;mode<5;++mode){auto c=command();quint64 generation=7;
        switch(mode){case 0:c.archived=true;break;case 1:c.status=ControlStatus::Ready;break;case 2:c.target.protocolControl.reset();break;case 3:generation=0;break;case 4:c.target.protocolControl->ioa++;break;}
        ProtocolControlAuthorization center(c,"instance-1",generation,[]{return start;});QVERIFY(center.closed());
        QVERIFY(center.respond(check(command()),[](const auto&){return true;}).isEmpty());
    }
 }
 void digestMatchesExistingJournalEnvelope(){
    const auto c=command();const auto e=execution(c);
    const QJsonObject old{{"projectId",c.projectId},{"commandId",c.commandId},{"targetKey","node-1/channel-1/1/500"},{"deadline",c.deadlineUtc.toString(Qt::ISODateWithMs)},
      {"command",QJsonObject{{"schemaVersion",1},{"command",controlCommandToJson(c)},{"nodeId","node-1"},{"channelId","channel-1"},{"commonAddress",1},
      {"configRevision","revision-1"},{"bindingId","binding-1"},{"sourceGeneration","3"},{"sessionEpoch","9"},{"channelGeneration","7"},{"ioa",500},{"close",true}}}};
    QCOMPARE(e.digest(),QCryptographicHash::hash(QJsonDocument(old).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256));
    for(int mode=0;mode<5;++mode){auto changed=e;switch(mode){case 0:changed.ioa++;break;case 1:changed.close=false;break;case 2:changed.channelGeneration++;break;case 3:changed.deadline=changed.deadline.addMSecs(1);break;case 4:changed.configRevision="other";break;}QVERIFY(changed.digest()!=e.digest());}
 }
};
QTEST_GUILESS_MAIN(ProtocolAuthorizationTest)
#include "test_protocol_control_authorization.moc"
