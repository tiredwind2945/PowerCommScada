#include "powercommscada/integration/forward/ForwardIec104ControlBridge.h"
#include "repositories/localcontrolrepository.h"
#include "repositories/forwardcontrolroutestore.h"

#include <powercomm/common/pointtype.h>
#include <powercomm/iec104/iec104client.h>
#include <powercomm/iec104/iec104server.h>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace powercommscada::control;
using namespace powercommscada::integration::forward_;
using namespace PowerComm::Iec104;
using PowerCommForwarder::Infrastructure::LocalControlRepository;
using PowerCommForwarder::Infrastructure::ForwardControlRouteStore;

namespace {
const ControlActor requester{"master-role","11111111-1111-4111-8111-111111111111",3};
const ControlActor reviewer{"reviewer","22222222-2222-4222-8222-222222222222",4};

ControlTargetSet targetSet(bool analog){
    ControlTarget t;
    t.targetId="breaker-close";t.equipmentId="breaker";t.nodeId="node-1";t.pointId="state-1";
    t.targetBindingId="binding-1";t.action=ControlAction::Close;t.configRevision="revision-1";t.sourceGeneration="7";
    t.enabled=true;t.approvalRequired=true;t.executionMode="protocol";
    t.protocolControl=ControlProtocol{"channel-1",1,21,true};
    t.feedback=ControlFeedback{"feedback-1","feedback-binding","7",true,5000};
    ControlTargetSet set;set.projectId="local-1";set.revisionId="revision-1";
    set.rowVersion=1;set.revisionRowVersion=1;
    if(analog){
        set.schemaVersion=2;t.targetId="float-setpoint";t.action=ControlAction::Setpoint;
        t.parameterType=ControlParameterType::Decimal;t.minimum="16";t.maximum="30";
        t.operation=ControlOperation{"Test temperature","degC","0.5",{},0};
        t.protocolControl->encoding=ControlEncoding{50,"parameter","","1","0"};
        t.feedback=ControlFeedback{"feedback-1","feedback-binding","7",false,5000,
            ControlPredicate{"range","","0.1","0.1"},true};
    }
    set.targets={t};return set;
}
quint16 reservePort(){
    QTcpServer probe;
    return probe.listen(QHostAddress::LocalHost)?probe.serverPort():0;
}
}
class TestForwardControlLoopback final:public QObject {
    Q_OBJECT
private slots:
    void routeNeedsIndependentApprovalAndDownstreamReceipt_data();
    void routeNeedsIndependentApprovalAndDownstreamReceipt();
};
void TestForwardControlLoopback::routeNeedsIndependentApprovalAndDownstreamReceipt_data(){
    QTest::addColumn<bool>("analog");
    QTest::addColumn<bool>("direct");
    QTest::newRow("single-point")<<false<<false;
#ifdef POWERCOMM_IEC104_EXTERNAL_FLOAT_SETPOINT_V1
    QTest::newRow("float-setpoint")<<true<<false;
#endif
#ifdef POWERCOMM_IEC104_EXTERNAL_DIRECT_V1
    QTest::newRow("direct-single-to-select")<<false<<true;
    QTest::newRow("direct-float-to-select")<<true<<true;
#endif
}
void TestForwardControlLoopback::routeNeedsIndependentApprovalAndDownstreamReceipt(){
    QFETCH(bool,analog);
    QFETCH(bool,direct);
    auto targets=targetSet(analog);
    if(direct)targets.targets[0].approvalRequired=false;
    QTemporaryDir dir;QVERIFY(dir.isValid());
    LocalControlRepository repository(dir.filePath("journal.sqlite"),targets);
    QVERIFY(repository.openAndRecover(QDateTime::currentDateTimeUtc()));
    ForwardControlRouteStore catalog(dir.filePath("routes.sqlite"),"local-1");
    QVERIFY(catalog.open());
    const ForwardControlRouteStore::Entries routes{
        {{"test-master","upstream-breaker",targets.targets[0].action,"local-1",targets.targets[0].targetId,
            "revision-1","7",true,analog?QStringLiteral("degC"):QString{}},1,11,direct}};
    const auto drafted=catalog.saveDraft(routes,targets,0,{},[](QStringView,const auto &,const auto &){return true;});
    QCOMPARE(drafted.status,ForwardControlRouteStore::Status::Ok);
    QVERIFY(catalog.read(targets).published.isEmpty());
    const auto released=catalog.publish(targets,0,drafted.draftSha256,u"test-publisher",
        [](QStringView actor,QStringView,const auto &,const auto &){return actor==u"test-publisher";},
        direct?ForwardControlRouteStore::PublicationPolicy::Local104OnActivation
              :ForwardControlRouteStore::PublicationPolicy::ConfigurationOnly);
    QCOMPARE(released.status,ForwardControlRouteStore::Status::Ok);
    const auto activeRoutes=catalog.read(targets);
    QCOMPARE(activeRoutes.status,ForwardControlRouteStore::Status::Ok);
    QCOMPARE(activeRoutes.published.size(),1);
    QCOMPARE(activeRoutes.published.first().directExecute,direct);
    QVector<ForwardControlRoute> engineRoutes;
    QList<quint32> singleIoas,floatIoas;
    for(const auto &entry:activeRoutes.published){
        engineRoutes.append(entry.route);
        (entry.route.action==ControlAction::Setpoint?floatIoas:singleIoas).append(entry.informationAddress);
    }

    Iec104Server device, gateway;
    Iec104Client master, downstream;
    master.setAutoReconnect(false);downstream.setAutoReconnect(false);
    const auto devicePort=reservePort();QVERIFY(devicePort);
    if(analog){
        device.setPointValue(31,PointType::YC,false,18.0f);
        device.setTypedCommandMapping(21,50,31,13,true,0);
    }else{
        device.setPointValue(31,PointType::YX,false,0);
        device.setCommandMapping(21,PointType::YK,31);
    }
    device.start("127.0.0.1",devicePort);
    QTRY_VERIFY(device.isRunning());
    const auto gatewayPort=reservePort();QVERIFY(gatewayPort);
#ifdef POWERCOMM_IEC104_EXTERNAL_DIRECT_V1
    QVERIFY(gateway.configureExternalControlCommandsWithModes(singleIoas,floatIoas,
        direct?singleIoas:QList<quint32>{},direct?floatIoas:QList<quint32>{},2500));
#elif defined(POWERCOMM_IEC104_EXTERNAL_FLOAT_SETPOINT_V1)
    QVERIFY(gateway.configureExternalControlCommands(singleIoas,floatIoas,2500));
#else
    QVERIFY(gateway.configureExternalSingleCommands(true,singleIoas,2500));
#endif
    gateway.start("127.0.0.1",gatewayPort);
    QTRY_VERIFY(gateway.isRunning());

    bool allowed=true;
    QHash<quint64,QString> authenticatedSessions;
    std::optional<ControlCommand> sent;
    enum class DevicePhase { Idle, Selecting, Executing };
    auto phase=DevicePhase::Idle;
    bool loseExecutionReceipt=false;
    int sends=0;
    ForwardIec104ControlBridge *controlBridge=nullptr;
    std::function<bool()> wireFence;
    ControlRuntimeState runtime{"revision-1","7",19,true,true,true,false};
    runtime.supportsProtocol=true;
    runtime.supportsForwardFloatSetpoint=analog;
    runtime.supportsProtocolFeedback=true;
    runtime.streamId="test-stream";
    powercommscada::realtime::PointState feedback;
    feedback.pointId="feedback-1";feedback.bindingId="feedback-binding";feedback.sourceGeneration=7;
    if(analog)feedback.value=18.0;else feedback.value=false;
    feedback.quality.validity=powercommscada::realtime::Validity::Good;
    feedback.quality.freshness=powercommscada::realtime::Freshness::Fresh;
    const auto stamp=[](const QDateTime &time){
        return powercommscada::realtime::UtcInstant{time.toSecsSinceEpoch(),quint32(time.time().msec())*1000000U};
    };
    feedback.receivedTime=stamp(QDateTime::currentDateTimeUtc().addSecs(-1));
    runtime.observation=feedback;
    float wireValue=0;
    ControlService service(repository,
        [&](const ControlActor &actor,QStringView permission,const ControlTarget &,QStringView,const QDateTime &){
            if(permission==u"control.approve")return actor.actorId==reviewer.actorId;
            if(permission==u"point.read"&&actor.actorId==reviewer.actorId)return true;
            return allowed&&actor.actorId==requester.actorId&&actor.authzVersion==requester.authzVersion;
        },[&](QStringView,const ControlTarget &){return runtime;},
        [&](const ControlCommand &c){
            ++sends;
            if(phase!=DevicePhase::Idle)return ControlDispatchOutcome::NotSent;
            wireFence={};
            for(const auto &handle:authenticatedSessions){
                auto permit=controlBridge->dispatchPermit(handle);
                if(permit&&permit()){wireFence=std::move(permit);break;}
            }
            if(!wireFence)return ControlDispatchOutcome::NotSent;
            bool submitted=false;
            if(analog){
                const auto wire=encodeControlWireValue(*c.target.protocolControl->encoding,*c.target.operation,c.parameter.value);
                if(!wire)return ControlDispatchOutcome::NotSent;
                wireValue=wire->protocolValue.toFloat();
                submitted=downstream.sendTypedCommandGuarded(21,50,wireValue,true,wireFence);
            }else submitted=downstream.sendTypedCommandGuarded(21,45,c.target.protocolControl->close,true,wireFence);
            if(!submitted)return ControlDispatchOutcome::NotSent;
            sent=c;phase=DevicePhase::Selecting;
            return ControlDispatchOutcome::Sent;
        },true,{},direct?ProtocolExecutionPolicy::ForwardLoopbackWithoutApproval
                    :analog?ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint:ProtocolExecutionPolicy::HumanDiscrete);
    ForwardControlAdmission admission(service,
        engineRoutes,
        [&](QStringView handle)->std::optional<ForwardControlPeer>{
            // Test-only trusted context, injected explicitly. A production transport
            // must authenticate the master separately; socket identity is not proof.
            if(!allowed||!authenticatedSessions.values().contains(handle.toString()))return {};
            return ForwardControlPeer{"test-master",requester};
        },true);
    ForwardControlSession coordinator(admission,service,repository);
    using Decision=ForwardControlSession::Decision;

    ForwardIec104ControlBridge bridge(gateway,coordinator,[&](const ServerCommand &request)
        -> std::optional<ForwardIec104ControlBridge::Binding>{
        const auto handle=authenticatedSessions.value(request.sessionId);
        if(handle.isEmpty())return {};
        for(const auto &entry:activeRoutes.published)
            if(entry.informationAddress==request.ioa&&entry.commonAddress==1&&entry.route.upstreamId=="test-master")
                return ForwardIec104ControlBridge::Binding{handle,entry.route.upstreamPointId,entry.directExecute};
        return {};
    });
    controlBridge=&bridge;
    QSignalSpy active(&gateway,&Iec104Server::sessionActiveChanged);
    connect(&downstream,&Iec104Client::commandFinished,this,[&](quint8,quint32 ioa,bool ok,const QString &,bool sequenced){
        if(sequenced||ioa!=21||!sent||phase==DevicePhase::Idle)return;
        if(!ok){phase=DevicePhase::Idle;return;} // Unknown is not a negative execution receipt.
        if(phase==DevicePhase::Selecting){
            phase=DevicePhase::Executing;
            QTimer::singleShot(0,&downstream,[&]{
                QVERIFY(downstream.sendTypedCommandGuarded(21,analog?50:45,analog?wireValue:1.0,false,wireFence));
            });
            return; // A selection confirmation never completes execution.
        }
        phase=DevicePhase::Idle;
        if(loseExecutionReceipt)return;
        QCOMPARE(bridge.deliverReceipt(sent->projectId,sent->commandId,20,ControlStatus::ProtocolCompleted),Decision::NoReply);
        QCOMPARE(bridge.deliverReceipt(sent->projectId,sent->commandId,19,ControlStatus::ProtocolCompleted),Decision::Accepted);
    });
    QSignalSpy masterReplies(&master,&Iec104Client::commandFinished);
    QSignalSpy deviceApplied(&device,&Iec104Server::commandAppliedDetailed);
    QList<CommandStage> deviceStages;
    connect(&device,&Iec104Server::commandReceivedDetailed,this,[&](const ServerCommand &command){
        if(command.ioa==21)deviceStages.append(command.stage);
    });
    QSignalSpy gatewayApplied(&gateway,&Iec104Server::commandAppliedDetailed);
    QSignalSpy analogTelemetry(&downstream,&Iec104Client::ycDataReceived);
    QSignalSpy discreteTelemetry(&downstream,&Iec104Client::yxDataReceived);
    auto &telemetry=analog?analogTelemetry:discreteTelemetry;
    const auto select=[&]{return analog?master.sendSetpointCommand(11,22.5f,true):master.sendRemoteSelect(11,true);};
    const auto execute=[&]{return analog?master.sendSetpointCommand(11,22.5f,false):master.sendRemoteExecute(11,true);};
    master.connectTo("127.0.0.1",gatewayPort);
    downstream.connectTo("127.0.0.1",devicePort);
    QTRY_COMPARE(master.state(),Iec104Client::Connected);
    QTRY_COMPARE(downstream.state(),Iec104Client::Connected);
    QTRY_VERIFY(!active.isEmpty()&&active.last().at(1).toBool());

    QVERIFY(direct?execute():select()); // No trusted context: refuse.
    QTRY_COMPARE(masterReplies.size(),1);
    QVERIFY(!masterReplies.last().at(2).toBool());
    QCOMPARE(sends,0);

    authenticatedSessions.insert(active.last().at(0).toULongLong(),"test-bound-session");
    if(analog){
        QVERIFY(master.sendSetpointCommand(11,31.0f,!direct)); // Outside the published range.
        QTRY_COMPARE(masterReplies.size(),2);
        QVERIFY(!masterReplies.last().at(2).toBool());
        QVERIFY(master.sendSetpointCommand(11,22.25f,!direct)); // Off the published 0.5 step.
        QTRY_COMPARE(masterReplies.size(),3);
        QVERIFY(!masterReplies.last().at(2).toBool());
        QCOMPARE(sends,0);
        // Keep the common sequence's reply indices identical to the discrete row.
        masterReplies.removeLast();masterReplies.removeLast();
    }
    ControlCommand command;
    if(direct){
        QVERIFY(select()); // Opted-in direct mappings reject a Select.
        QTRY_COMPARE(masterReplies.size(),2);
        QVERIFY(!masterReplies.last().at(2).toBool());
        QCOMPARE(sends,0);
        QVERIFY(execute());
        QTRY_COMPARE_WITH_TIMEOUT(masterReplies.size(),3,4000);
        QVERIFY(masterReplies.last().at(2).toBool());
        auto rows=repository.listCommands(u"local-1");QVERIFY(rows);
        QCOMPARE(rows.value().size(),1);
        command=rows.value().first();
    }else{
        QVERIFY(select());
        QTRY_COMPARE(masterReplies.size(),2);
        QVERIFY(masterReplies.last().at(2).toBool());
        QCOMPARE(sends,0);
        auto rows=repository.listCommands(u"local-1");QVERIFY(rows);QCOMPARE(rows.value().size(),1);
        QCOMPARE(rows.value().first().status,ControlStatus::AwaitingApproval);
        QVERIFY(execute()); // No reviewer approval: refuse, don't send.
        QTRY_COMPARE(masterReplies.size(),3);
        QVERIFY(!masterReplies.last().at(2).toBool());
        QCOMPARE(sends,0);

        QVERIFY(select());
        QTRY_COMPARE(masterReplies.size(),4);
        QVERIFY(masterReplies.last().at(2).toBool());
        rows=repository.listCommands(u"local-1");QVERIFY(rows);QCOMPARE(rows.value().size(),2);
        command=rows.value().first();
        QVERIFY(service.approve(command.projectId,command.commandId,command.rowVersion,reviewer,
            QDateTime::currentDateTimeUtc()).succeeded());
        QVERIFY(execute());
        QTRY_COMPARE_WITH_TIMEOUT(masterReplies.size(),5,4000);
        QVERIFY(masterReplies.last().at(2).toBool());
    }
    QCOMPARE(deviceStages,(QList<CommandStage>{CommandStage::Select,CommandStage::Execute}));
    QCOMPARE(sends,1);
    QCOMPARE(deviceApplied.size(),1);
    QCOMPARE(gatewayApplied.size(),0);
    const auto final=repository.findCommand(command.projectId,command.commandId);
    QVERIFY(final&&final.value());
    QCOMPARE(final.value()->reasonCode,QStringLiteral("CONTROL_FEEDBACK_PENDING"));
    QCOMPARE(final.value()->status,ControlStatus::Sent); // Protocol ACK is not readback.
    QVERIFY(final.value()->feedbackEvidence&&final.value()->feedbackEvidence->sample.isEmpty());
    const auto observe=[&](const auto &value,quint64 sequence,bool fresh) {
        const auto now=QDateTime::currentDateTimeUtc();
        feedback.value=value;
        feedback.receivedTime=fresh?stamp(now):final.value()->feedbackEvidence->baselineReceived;
        runtime.observation=feedback;
        powercommscada::realtime::PointPartitionBatch batch;
        batch.identity={"local-1","node-1","fixture","revision-1","test-stream"};
        batch.sessionEpoch=19;batch.updates={{sequence,feedback}};
        return service.observeFeedback(command.projectId,command.commandId,&batch,now);
    };
    const auto publishReadback=[&](bool matches){
        if(analog)device.setPointValue(31,PointType::YC,false,matches?22.5f:20.0f,0,true);
        else device.setPointValue(31,PointType::YX,matches,0,0,true);
    };
    const auto submitReadback=[&](quint64 seq,bool fresh) {
        const auto value=telemetry.last().at(1);
        return analog?observe(double(value.toFloat()),seq,fresh):observe(value.toBool(),seq,fresh);
    };
    QTRY_VERIFY(!telemetry.isEmpty());
    auto count=telemetry.size();
    publishReadback(false);
    QTRY_VERIFY(telemetry.size()>count);
    if(analog)QCOMPARE(telemetry.last().at(1).toFloat(),20.0f);
    else QVERIFY(!telemetry.last().at(1).toBool());
    const auto mismatched=submitReadback(5,true);
    QVERIFY(mismatched.succeeded());
    QCOMPARE(mismatched.command->status,ControlStatus::Sent);

    count=telemetry.size();
    publishReadback(true);
    QTRY_VERIFY(telemetry.size()>count);
    if(analog)QCOMPARE(telemetry.last().at(1).toFloat(),22.5f);
    else QVERIFY(telemetry.last().at(1).toBool());
    const auto stale=submitReadback(6,false);
    QVERIFY(stale.succeeded());
    QCOMPARE(stale.command->status,ControlStatus::Sent); // Matching value with old baseline is not evidence.
    count=telemetry.size();
    publishReadback(true);
    QTRY_VERIFY(telemetry.size()>count);
    const auto verified=submitReadback(7,true);
    QVERIFY2(verified.succeeded(),qPrintable(verified.reasonCode));
    QCOMPARE(verified.command->reasonCode,QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));
    QCOMPARE(verified.command->status,ControlStatus::ProtocolCompleted);
    QVERIFY(verified.command->feedbackEvidence&&!verified.command->feedbackEvidence->sample.isEmpty());

    // The simulated device can act even when its result is lost. The upstream
    // must not receive success, and the durable interlock must hold after reconnect.
    loseExecutionReceipt=true;
    const auto repliesBefore=masterReplies.size();
    QString uncertainId;
    if(!direct){
        QVERIFY(select());
        QTRY_COMPARE(masterReplies.size(),repliesBefore+1);
        QVERIFY(masterReplies.last().at(2).toBool());
        const auto rows=repository.listCommands(u"local-1");QVERIFY(rows);
        const auto uncertain=rows.value().first();
        QVERIFY(service.approve(uncertain.projectId,uncertain.commandId,uncertain.rowVersion,reviewer,
            QDateTime::currentDateTimeUtc()).succeeded());
        uncertainId=uncertain.commandId;
    }
    QVERIFY(execute());
    QTRY_COMPARE(deviceApplied.size(),2);
    if(direct){QVERIFY(sent);uncertainId=sent->commandId;}
    QTRY_COMPARE_WITH_TIMEOUT(master.state(),Iec104Client::Disconnected,5000);
    QTRY_COMPARE(masterReplies.size(),repliesBefore+(direct?1:2));
    QVERIFY(!masterReplies.last().at(2).toBool());
    const auto unknown=repository.findCommand(u"local-1",uncertainId);
    QVERIFY(unknown&&unknown.value());
    QCOMPARE(unknown.value()->status,ControlStatus::ResultUnknown);
    master.connectTo("127.0.0.1",gatewayPort);
    QTRY_COMPARE(master.state(),Iec104Client::Connected);
    QTRY_VERIFY(active.last().at(1).toBool());
    authenticatedSessions.insert(active.last().at(0).toULongLong(),"reconnected-test-session");
    QVERIFY(direct?execute():select());
    QTRY_COMPARE(masterReplies.size(),repliesBefore+(direct?2:3));
    QVERIFY(!masterReplies.last().at(2).toBool());
    QCOMPARE(sends,2);
    QCOMPARE(gatewayApplied.size(),0);
}
QTEST_GUILESS_MAIN(TestForwardControlLoopback)
#include "test_forward_control_loopback.moc"
