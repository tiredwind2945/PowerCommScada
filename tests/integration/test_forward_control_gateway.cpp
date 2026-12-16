#include "powercommscada/integration/forward/ForwardControlGateway.h"
#include "powercommscada/integration/forward/LocalRuntimeClient.h"
#include "powercommscada/integration/forward/LocalForwardCoordinator.h"
#include "repositories/localcontrolrepository.h"
#include "repositories/forwardcontrolroutestore.h"
#include "repositories/protocolcontrolrepository.h"
#include <powercomm/controlwire/ProtocolRecovery.h>
#include "forwardruntimehost.h"
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <QCryptographicHash>
#include "powercommscada/app/LocalForwardDownlink.h"
#include "powercommscada/app/LocalForwardControlConfig.h"
#include <powercomm/app/runtime/projectruntime.h>
#include <powercomm/iec104/iec104server.h>
#include <powercomm/iec104/iec104client.h>
#include <QTcpServer>

#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSaveFile>
#include <QProcess>
#include <QSslKey>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

using namespace powercommscada::control;
using namespace powercommscada::integration::forward_;
using PowerCommForwarder::Infrastructure::LocalControlRepository;

namespace {
const ControlActor origin{"gateway-role","11111111-1111-4111-8111-111111111111",7};
const ControlActor reviewer{"reviewer","22222222-2222-4222-8222-222222222222",4};
const auto requestPoint=QStringLiteral("gateway-breaker");

bool makeCertificate(const QString &dir,const QString &name){
    QProcess command;
    command.setWorkingDirectory(dir);
    command.start("openssl",{"req","-x509","-newkey","rsa:2048","-nodes","-days","1",
        "-keyout",name+".key","-out",name+".crt","-subj","/CN="+name,"-addext","subjectAltName=DNS:localhost"});
    return command.waitForFinished(10000)&&command.exitStatus()==QProcess::NormalExit&&command.exitCode()==0;
}
QSslCertificate cert(const QString &dir,const QString &name){
    const auto certificates=QSslCertificate::fromPath(dir+"/"+name+".crt",QSsl::Pem);
    return certificates.isEmpty()?QSslCertificate{}:certificates.first();
}
QSslConfiguration tls(const QString &dir,const QString &name,const QList<QSslCertificate> &trust){
    auto cfg=QSslConfiguration::defaultConfiguration();
    QFile key(dir+"/"+name+".key");
    if(!name.isEmpty()&&key.open(QIODevice::ReadOnly)){
        cfg.setPrivateKey(QSslKey(key.readAll(),QSsl::Rsa,QSsl::Pem));
        cfg.setLocalCertificate(cert(dir,name));
    }
    cfg.setCaCertificates(trust);
    cfg.setPeerVerifyMode(QSslSocket::VerifyPeer);
    cfg.setProtocol(QSsl::TlsV1_3OrLater);
    return cfg;
}
QByteArray message(int sequence,const QString &op,const QString &stage){
    const auto payload=QJsonDocument(QJsonObject{{"schemaVersion",1},{"sequence",QString::number(sequence)},
        {"operation",op},{"stage",stage},{"point",requestPoint},{"action","close"},{"value",""}}).toJson(QJsonDocument::Compact);
    QByteArray wire(4,Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),reinterpret_cast<uchar *>(wire.data()));
    return wire+payload;
}
QJsonObject next(QSslSocket &socket,QByteArray &pending){
    QElapsedTimer deadline;deadline.start();
    while(deadline.elapsed()<3000){
        pending+=socket.readAll();
        if(pending.size()>=4){
            const auto count=qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(pending.constData()));
            if(count>2048||count==0)return {};
            if(pending.size()>=4+qsizetype(count)){
                const auto json=QJsonDocument::fromJson(pending.mid(4,count)).object();
                pending.remove(0,4+count);
                return json;
            }
        }
        if(socket.state()==QAbstractSocket::UnconnectedState)break;
        QTest::qWait(5); // Poll framed bytes while the fixture's event loop runs.
    }
    return {};
}
ControlTargetSet published(){
    ControlTarget t;t.targetId="close-1";t.equipmentId="breaker";t.nodeId="node-1";t.pointId="point-1";
    t.targetBindingId="binding-1";t.configRevision="revision-1";t.sourceGeneration="7";t.enabled=true;
    t.action=ControlAction::Close;t.approvalRequired=true;t.executionMode="protocol";
    t.protocolControl=ControlProtocol{"channel-1",1,21,true};
    ControlTargetSet s;s.projectId="local-1";s.revisionId="revision-1";
    s.rowVersion=1;s.revisionRowVersion=1;s.targets={t};return s;
}
}
class TestForwardControlGateway final:public QObject {
    Q_OBJECT
private slots:
    void deniesPlainAndUnregisteredPeersAndBindsApprovedOperations();
    void throughRealForwardExecutor_data();
    void throughRealForwardExecutor();
    void throughProductProcess_data();
    void throughProductProcess();
};
void TestForwardControlGateway::deniesPlainAndUnregisteredPeersAndBindsApprovedOperations(){
    QVERIFY(QSslSocket::supportsSsl());QVERIFY(!QStandardPaths::findExecutable("openssl").isEmpty());
    QTemporaryDir dir;QVERIFY(dir.isValid());
    for(const QString name:{"server","trusted","unregistered"})QVERIFY(makeCertificate(dir.path(),name));
    const auto serverCert=cert(dir.path(),"server"),clientCert=cert(dir.path(),"trusted"),other=cert(dir.path(),"unregistered");
    const auto keyId=clientCert.digest(QCryptographicHash::Sha256).toHex();
    auto hostTls=tls(dir.path(),"server",{clientCert,other});
    LocalControlRepository repo(dir.filePath("control.sqlite"),published());
    QVERIFY(repo.openAndRecover(QDateTime::currentDateTimeUtc()));
    int dispatches=0;
    bool registered=true;
    ControlRuntimeState runtime{"revision-1","7",19,true,true,true,false};
    runtime.supportsProtocol=true;
    ControlService service(repo,[&](const ControlActor &a,QStringView permission,const ControlTarget &,QStringView,const QDateTime &){
        if(permission==u"control.approve")return a.actorId==reviewer.actorId;
        return registered&&a.actorId==origin.actorId&&a.authzVersion==origin.authzVersion;
    },[&](QStringView,const ControlTarget &){return runtime;},
        [&](const ControlCommand &){++dispatches;return ControlDispatchOutcome::Sent;},true,{},ProtocolExecutionPolicy::HumanDiscrete);
    const QVector<ForwardControlRoute> routes{{"gateway-a",requestPoint,ControlAction::Close,
        "local-1","close-1","revision-1","7",true}};
    const auto lookup=[&](QByteArrayView fingerprint)->std::optional<TrustedControlGateway>{
        if(registered&&fingerprint==keyId)return TrustedControlGateway{"local-1",{"gateway-a",origin}};
        return {};
    };
    ForwardControlGateway disabled("local-1",routes,service,repo,lookup);
    QVERIFY(!disabled.listen(hostTls));
    ForwardControlGateway gateway("local-1",routes,service,repo,lookup,true);
    auto weakened=hostTls;weakened.setPeerVerifyMode(QSslSocket::VerifyNone);
    QVERIFY(!gateway.listen(weakened));
    QVERIFY(gateway.listen(hostTls));QVERIFY(gateway.serverPort());
    {
        QTcpSocket plain;
        plain.connectToHost(QHostAddress::LocalHost,gateway.serverPort());
        QTRY_COMPARE(plain.state(),QAbstractSocket::ConnectedState);
        plain.write(message(1,"plain","select"));
        QTRY_COMPARE(plain.state(),QAbstractSocket::UnconnectedState);
        QVERIFY(plain.readAll().isEmpty());
    }
    {
        QSslSocket noCert;
        noCert.setSslConfiguration(tls(dir.path(),{}, {serverCert}));
        QSignalSpy disconnected(&noCert,&QSslSocket::disconnected);
        noCert.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
        QTRY_VERIFY(!disconnected.isEmpty());
        QVERIFY(noCert.readAll().isEmpty());
    }
    {
        QSslSocket otherPeer;
        otherPeer.setSslConfiguration(tls(dir.path(),"unregistered",{serverCert}));
        QSignalSpy disconnected(&otherPeer,&QSslSocket::disconnected);
        otherPeer.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
        QTRY_VERIFY(!disconnected.isEmpty());
        QVERIFY(otherPeer.readAll().isEmpty());
    }
    const auto empty=repo.listCommands(u"local-1");QVERIFY(empty&&empty.value().isEmpty());
    QCOMPARE(dispatches,0);

    QSslSocket client;QByteArray pending;
    client.setSslConfiguration(tls(dir.path(),"trusted",{serverCert}));
    client.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
    QTRY_VERIFY(client.isEncrypted());
    client.write(message(1,"selected-too-early","select"));
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("accepted"));
    client.write(message(2,"selected-too-early","execute"));
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("rejected"));
    QCOMPARE(dispatches,0);

    client.write(message(3,"approved-command","select"));
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("accepted"));
    const auto rows=repo.listCommands(u"local-1");QVERIFY(rows);QCOMPARE(rows.value().size(),2);
    const auto command=rows.value().first();
    QCOMPARE(command.status,ControlStatus::AwaitingApproval);
    QVERIFY(service.approve(command.projectId,command.commandId,command.rowVersion,reviewer,
        QDateTime::currentDateTimeUtc()).succeeded());
    client.write(message(4,"approved-command","execute"));
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("pending"));
    QCOMPARE(dispatches,1);
    QCOMPARE(gateway.deliverReceipt(command.projectId,command.commandId,20,ControlStatus::ProtocolCompleted),
        ForwardControlSession::Decision::NoReply);
    QCOMPARE(gateway.deliverReceipt(command.projectId,command.commandId,19,ControlStatus::ProtocolCompleted),
        ForwardControlSession::Decision::Accepted);
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("protocol-accepted"));
    client.disconnectFromHost();QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);

    QSslSocket reconnected;
    reconnected.setSslConfiguration(tls(dir.path(),"trusted",{serverCert}));
    reconnected.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
    QTRY_VERIFY(reconnected.isEncrypted());
    reconnected.write(message(1,"approved-command","select"));
    QCOMPARE(next(reconnected,pending)["result"].toString(),QStringLiteral("rejected"));
    QCOMPARE(dispatches,1);
    reconnected.write(message(1,"sequence-replay","select"));
    QTRY_COMPARE(reconnected.state(),QAbstractSocket::UnconnectedState);
    QSslSocket later;
    later.setSslConfiguration(tls(dir.path(),"trusted",{serverCert}));
    later.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
    QTRY_VERIFY(later.isEncrypted());
    registered=false; // Already-open transport cannot retain revoked access.
    later.write(message(1,"revoked-command","select"));
    QTRY_COMPARE(later.state(),QAbstractSocket::UnconnectedState);
    QCOMPARE(dispatches,1);
    QCOMPARE(repo.listCommands(u"local-1").value().size(),2);
}

void TestForwardControlGateway::throughRealForwardExecutor_data(){
    QTest::addColumn<bool>("analog");
    QTest::newRow("TI45")<<false;
    QTest::newRow("TI50")<<true;
}
void TestForwardControlGateway::throughRealForwardExecutor(){
    QFETCH(bool,analog);
    using namespace PowerComm::App;
    using PowerComm::Iec104::Iec104Server;
    using powercommscada::app::LocalForwardDownlink;
    QTemporaryDir dir;QVERIFY(dir.isValid());
    for(const QString name:{"server","trusted"})QVERIFY(makeCertificate(dir.path(),name));
    const auto serverCert=cert(dir.path(),"server"),clientCert=cert(dir.path(),"trusted");
    const auto keyId=clientCert.digest(QCryptographicHash::Sha256).toHex();

    QTcpServer reserved;QVERIFY(reserved.listen(QHostAddress::LocalHost,0));
    const auto devicePort=reserved.serverPort();reserved.close();
    Iec104Server device;
    device.setPointValue(30,PointType::YX,false,0);
    if(analog){
        device.setPointValue(31,PointType::YC,false,18.0f);
        device.setTypedCommandMapping(21,50,31,13,true,0);
    }else device.setTypedCommandMapping(21,45,30,1,true,0);
    device.start("127.0.0.1",devicePort);
    QTRY_VERIFY(device.isRunning());
    QSignalSpy hardware(&device,&Iec104Server::commandAppliedDetailed);
    QSignalSpy phases(&device,&Iec104Server::commandReceivedDetailed);

    ProjectModel model;
    ChannelDefinition c;c.id={"channel-1"};c.name="loopback device";
    Iec104ClientConfig cfg;cfg.remoteAddress="127.0.0.1";cfg.port=devicePort;c.config=cfg;model.channels={c};
    model.points.push_back({{"point-1"},"primary","",PointKind::Status,ValueType::Boolean,{}});
    model.bindings.push_back({{"binding-1"},{"point-1"},c.id,BindingMode::DataInput,Iec104Address{30,1},true});
    if(analog){
        model.points.push_back({{"feedback-1"},"readback","",PointKind::Measurement,ValueType::Real,"degC"});
        model.bindings.push_back({{"feedback-binding"},{"feedback-1"},c.id,BindingMode::DataInput,Iec104Address{31,13},true});
    }
    const auto modelBytes=ProjectModelJsonCodec::encode(model);QVERIFY(modelBytes);
    const auto acquisitionDigest=QCryptographicHash::hash(modelBytes.value(),QCryptographicHash::Sha256).toHex();
    PowerCommForwarder::ForwardRuntimeHost forward(false);
    const auto loaded=forward.load(modelBytes.value());QVERIFY(loaded);
    auto &runtime=forward.runtime();
    auto targets=published();
    if(analog){
        targets.schemaVersion=2;auto &t=targets.targets[0];t.action=ControlAction::Setpoint;
        t.parameterType=ControlParameterType::Decimal;t.minimum="16";t.maximum="30";
        t.operation=ControlOperation{"setpoint","degC","0.5",{},0};
        t.protocolControl->close=false;t.protocolControl->encoding=ControlEncoding{50,"parameter","","1","0"};
        t.feedback=ControlFeedback{"feedback-1","feedback-binding","7",false,5000,
            ControlPredicate{"range","","0.1","0.1"},true};
    }
    LocalControlRepository repo(dir.filePath("control.sqlite"),targets);
    QVERIFY(repo.openAndRecover(QDateTime::currentDateTimeUtc()));
    LocalForwardDownlink *downlink=nullptr;
    bool registered=true;
    ControlService service(repo,[&](const ControlActor &a,QStringView permission,const ControlTarget &,QStringView,const QDateTime &){
        if(permission==u"control.approve")return a.actorId==reviewer.actorId;
        if(permission==u"point.read"&&a.actorId==reviewer.actorId)return true;
        return registered&&a.actorId==origin.actorId&&a.authzVersion==origin.authzVersion;
    },[&](QStringView project,const ControlTarget &target){return downlink->runtimeState(project,target);},
        [&](const ControlCommand &c){return downlink->enqueue(c);},true,{},ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint);
    using Store=PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
    Store routeStore(dir.filePath("routes.sqlite"),"local-1");QVERIFY(routeStore.open());
    const Store::Entries entries{{{"gateway-a",requestPoint,targets.targets[0].action,
        "local-1","close-1","revision-1","7",true,analog?QStringLiteral("degC"):QString{}},1,11}};
    const auto mayDraft=[](QStringView,const auto &,const auto &){return true;};
    const auto mayPublish=[](QStringView actor,QStringView,const auto &,const auto &){return actor==u"reviewer";};
    const auto publish=[&](qint64 generation){
        const auto draft=routeStore.saveDraft(entries,targets,generation,{},mayDraft);
        return routeStore.publish(targets,generation,draft.draftSha256,u"reviewer",mayPublish);
    };
    const auto publishedRoutes=publish(0);QCOMPARE(publishedRoutes.status,Store::Status::Ok);
    const QVector<ForwardControlRoute> routes{publishedRoutes.published.first().route};
    const auto lookup=[&](QByteArrayView fingerprint)->std::optional<TrustedControlGateway>{
        if(registered&&fingerprint==keyId)return TrustedControlGateway{"local-1",{"gateway-a",origin}};
        return {};
    };
    ForwardControlGateway gateway("local-1",routes,service,repo,lookup,true);
    bool switchOnExecute=false;
    int checks=0;
    auto owner=std::make_unique<LocalForwardDownlink>(runtime,repo,service,dir.filePath("node.sqlite"),
        [&](const ControlCommand &command)->std::optional<LocalForwardDownlink::LiveContext>{
            const auto state=downlink->runtimeState(command.projectId,command.target);
            if(!state)return {};
            if(switchOnExecute&&++checks==5&&publish(1).status!=Store::Status::Ok)return {};
            const auto active=routeStore.read(targets);
            if(active.status!=Store::Status::Ok||active.published.isEmpty())return {};
            return LocalForwardDownlink::LiveContext{"revision-1","7",state->streamId,acquisitionDigest,
                quint64(active.generation),19};
        },[&](const ControlCommand &c,ControlStatus status){
            gateway.deliverReceipt(c.projectId,c.commandId,c.executionGeneration,status);
        },true);
    downlink=owner.get();
    QVERIFY(downlink->start(u"local-1",u"revision-1",u"7",19));
    QVERIFY(forward.start());
    QTRY_VERIFY(downlink->runtimeState(u"local-1",targets.targets[0]).has_value());
    QVERIFY(gateway.listen(tls(dir.path(),"server",{clientCert})));

    QSslSocket client;QByteArray pending;
    client.setSslConfiguration(tls(dir.path(),"trusted",{serverCert}));
    client.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
    QTRY_VERIFY(client.isEncrypted());
    const auto send=[&](int seq,const char *id,const char *stage){
        if(!analog)client.write(message(seq,id,stage));
        else{
            auto frame=message(seq,id,stage);auto j=QJsonDocument::fromJson(frame.mid(4)).object();
            j["action"]="setpoint";j["value"]="22.5";
            const auto body=QJsonDocument(j).toJson(QJsonDocument::Compact);
            frame.resize(4);
            qToBigEndian<quint32>(quint32(body.size()),reinterpret_cast<uchar *>(frame.data()));
            client.write(frame+body);
        }
        return next(client,pending)["result"].toString();
    };
    QCOMPARE(send(1,"no-approval","select"),QStringLiteral("accepted"));
    QCOMPARE(send(2,"no-approval","execute"),QStringLiteral("rejected"));
    QCOMPARE(phases.size(),0);
    QCOMPARE(send(3,"approved","select"),QStringLiteral("accepted"));
    auto rows=repo.listCommands(u"local-1");QVERIFY(rows&&rows.value().size()==2);
    const auto approval=rows.value().first();
    QVERIFY(service.approve(approval.projectId,approval.commandId,approval.rowVersion,reviewer,
        QDateTime::currentDateTimeUtc()).succeeded());
    QCOMPARE(send(4,"approved","execute"),QStringLiteral("pending"));
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("protocol-accepted"));
    QTRY_COMPARE(hardware.size(),1);
    QCOMPARE(phases.size(),2);
    if(analog)device.setPointValue(31,PointType::YC,false,22.5f,0,true);
    const auto result=[&]{auto command=repo.findCommand(approval.projectId,approval.commandId);
        return command&&command.value()?command.value()->status:ControlStatus::Rejected;};
    QTRY_COMPARE(result(),ControlStatus::ProtocolCompleted);
    if(analog){
        const auto control=repo.findCommand(approval.projectId,approval.commandId);
        QCOMPARE(control.value()->reasonCode,QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));
        QVERIFY(!control.value()->feedbackEvidence->sample.isEmpty());
    }
    if(!analog){
        switchOnExecute=true;
        QCOMPARE(send(5,"generation-switch","select"),QStringLiteral("accepted"));
        rows=repo.listCommands(u"local-1");QVERIFY(rows&&rows.value().size()==3);
        const auto nextCommand=rows.value().first();
        QVERIFY(service.approve(nextCommand.projectId,nextCommand.commandId,nextCommand.rowVersion,reviewer,
            QDateTime::currentDateTimeUtc()).succeeded());
        QCOMPARE(send(6,"generation-switch","execute"),QStringLiteral("pending"));
        const auto uncertain=[&]{
            const auto stored=repo.findCommand(nextCommand.projectId,nextCommand.commandId);
            return stored&&stored.value()&&stored.value()->status==ControlStatus::ResultUnknown;
        };
        QTRY_VERIFY(uncertain());
        QCOMPARE(routeStore.read(targets).generation,2);
        QCOMPARE(phases.size(),3); // second request reached Select, never Execute.
        QCOMPARE(hardware.size(),1);
        client.disconnectFromHost();
        QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);
        QSslSocket reconnect;
        reconnect.setSslConfiguration(tls(dir.path(),"trusted",{serverCert}));
        reconnect.connectToHostEncrypted("127.0.0.1",gateway.serverPort(),"localhost");
        QTRY_VERIFY(reconnect.isEncrypted());
        reconnect.write(message(1,"no-retry","select"));
        QCOMPARE(next(reconnect,pending)["result"].toString(),QStringLiteral("rejected"));
        QCOMPARE(hardware.size(),1);
    }
    downlink->stop();
}
void TestForwardControlGateway::throughProductProcess_data(){
    QTest::addColumn<bool>("analog");
    QTest::addColumn<bool>("plain");
    QTest::addColumn<bool>("standard");
    QTest::addColumn<bool>("upstreamDirect");
    QTest::addColumn<bool>("downstreamDirect");
    QTest::newRow("TLS-TI45")<<false<<false<<false<<false<<false;
    QTest::newRow("TLS-TI50")<<true<<false<<false<<false<<false;
#if defined(SCADA_TEST_NATIVE_104) && defined(POWERCOMM_APP_IEC104_SERVER_SETUP_V1)
    QTest::newRow("plain-TI45")<<false<<true<<false<<false<<false;
    QTest::newRow("plain-TI50")<<true<<true<<false<<false<<false;
    QTest::newRow("standard-TI45")<<false<<true<<true<<false<<false;
    QTest::newRow("standard-TI50")<<true<<true<<true<<false<<false;
#if defined(POWERCOMM_IEC104_EXTERNAL_DIRECT_V1) && defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
    QTest::newRow("standard-direct-SBO-TI45")<<false<<true<<true<<true<<false;
    QTest::newRow("standard-direct-SBO-TI50")<<true<<true<<true<<true<<false;
    QTest::newRow("standard-SBO-direct-TI45")<<false<<true<<true<<false<<true;
    QTest::newRow("standard-SBO-direct-TI50")<<true<<true<<true<<false<<true;
    QTest::newRow("standard-direct-direct-TI45")<<false<<true<<true<<true<<true;
    QTest::newRow("standard-direct-direct-TI50")<<true<<true<<true<<true<<true;
#endif
#endif
}
void TestForwardControlGateway::throughProductProcess(){
#ifndef Q_OS_UNIX
    QSKIP("The control runtime requires a verified private Unix directory");
#else
    QFETCH(bool,analog);
    QFETCH(bool,plain);
    QFETCH(bool,standard);
    QFETCH(bool,upstreamDirect);
    QFETCH(bool,downstreamDirect);
    using namespace PowerComm::App;
    QTemporaryDir dir;QVERIFY(dir.isValid());
    if(!plain)for(const QString name:{"server","requester","reviewer"})QVERIFY(makeCertificate(dir.path(),name));
    const auto server=cert(dir.path(),"server"), requester=cert(dir.path(),"requester"),
        approver=cert(dir.path(),"reviewer");
    const auto write=[&](const QString &name,const QByteArray &bytes){
        QSaveFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly)&&file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            &&file.write(bytes)==bytes.size()&&file.commit();
    };
    if(!plain){
        QFile key(dir.filePath("server.key"));QVERIFY(key.open(QIODevice::ReadOnly));
        QVERIFY(write("control-server-key.pem",key.readAll()));
        QVERIFY(write("control-server.pem",server.toPem()));
        QVERIFY(write("control-ca.pem",requester.toPem()+approver.toPem()));
    }

    QTcpServer reserved;QVERIFY(reserved.listen(QHostAddress::LocalHost,0));
    QTcpServer second;QVERIFY(second.listen(QHostAddress::LocalHost,0));
    const auto devicePort=reserved.serverPort(),gatewayPort=second.serverPort();
    reserved.close();second.close();
    PowerComm::Iec104::Iec104Server device;
    device.setPointValue(30,PointType::YX,false,0);
    if(analog){
        if(standard)device.setPointValue(32,PointType::YC,false,18.0f);
        device.setPointValue(31,PointType::YC,false,18.0f);
        device.setTypedCommandMapping(21,50,31,13,true,0);
    }else device.setTypedCommandMapping(21,45,30,1,true,0);
    int directAccepted=0;
    bool dropDirectReceipt=false;
#ifdef POWERCOMM_IEC104_EXTERNAL_DIRECT_V1
    if(downstreamDirect){
        const QList<quint32> none{},one{21};
        const auto single=analog?none:one, floating=analog?one:none;
        QVERIFY(device.configureExternalControlCommandsWithModes(single,floating,single,floating));
        connect(&device,&PowerComm::Iec104::Iec104Server::externalSingleCommandRequested,this,[&](quint64 token,const auto &request){
            QCOMPARE(request.stage,PowerComm::Iec104::CommandStage::Execute);
            QVERIFY(request.directExecute);
            QCOMPARE(request.ioa,21u);
            QCOMPARE(request.typeId,quint8(analog?50:45));
            ++directAccepted;
            if(!dropDirectReceipt)QVERIFY(device.completeExternalSingleCommand(token,true));
        });
    }
#endif
    device.start("127.0.0.1",devicePort);
    QTRY_VERIFY(device.isRunning());
    QSignalSpy hardware(&device,&PowerComm::Iec104::Iec104Server::commandAppliedDetailed);
    QSignalSpy phases(&device,&PowerComm::Iec104::Iec104Server::commandReceivedDetailed);

    ProjectModel model;
    ChannelDefinition ch;ch.id={"channel-1"};ch.name="loopback";
    Iec104ClientConfig cfg;cfg.remoteAddress="127.0.0.1";cfg.port=devicePort;
    ch.config=cfg;model.channels={ch};
    model.points.push_back({{"point-1"},"status","",PointKind::Status,ValueType::Boolean,{}});
    model.bindings.push_back({{"binding-1"},{"point-1"},ch.id,BindingMode::DataInput,Iec104Address{30,1},true});
    if(analog){
        model.points.push_back({{"feedback-1"},"readback","",PointKind::Measurement,ValueType::Real,"degC"});
        model.bindings.push_back({{"feedback-binding"},{"feedback-1"},ch.id,BindingMode::DataInput,Iec104Address{31,13},true});
    }
    if(plain){
        ChannelDefinition upstream;
        upstream.id={"upstream-1"};upstream.name="plain upstream";
        upstream.role=ChannelRole::Server;
        Iec104ServerConfig config;config.listenAddress="127.0.0.1";config.port=gatewayPort;
        upstream.config=config;model.channels.append(upstream);
        model.points.push_back({{"monitor-1"},"forwarded","",PointKind::Status,ValueType::Boolean,{}});
        model.bindings.push_back({{"out-1"},{"monitor-1"},upstream.id,BindingMode::DataOutput,Iec104Address{101,1},true});
        model.mappingGroups.push_back({{"group-1"},"monitoring",true});
        MappingRule mapping;mapping.id={"mapping-1"};mapping.sourcePointId={"point-1"};
        mapping.targetPointId={"monitor-1"};mapping.groupId={"group-1"};
        model.mappings.append(mapping);
        ForwardRule rule;rule.id={"forward-1"};rule.sourceChannelId=ch.id;rule.targetChannelId=upstream.id;
        rule.mappingGroupId={"group-1"};model.forwardRules.append(rule);
    }
    const auto bytes=ProjectModelJsonCodec::encode(model);QVERIFY(bytes);
    const auto socket=dir.filePath("runtime.sock");
    QStringList args{"--forward-local-control-runtime",socket};
    if(standard){
        QTcpServer webPort;QVERIFY(webPort.listen(QHostAddress::LocalHost,0));
        const auto port=QString::number(webPort.serverPort());webPort.close();
        args={"--instance","--business","forward","--data-dir",dir.path(),"--port",port,"--origin","http://127.0.0.1:"+port};
        QProcess init;init.setProcessChannelMode(QProcess::MergedChannels);
        auto initArgs=args;initArgs<<"--initialize-instance"<<"--initialize-only";
        init.start(QStringLiteral(SCADA_TEST_SERVER),initArgs);
        const bool initialized=init.waitForFinished(12000)&&init.exitStatus()==QProcess::NormalExit&&init.exitCode()==0;
        QVERIFY2(initialized,qPrintable(QString::number(init.exitCode())+" "+init.errorString()+" "+QString::fromUtf8(init.readAll())));
    }
    auto sha=QCryptographicHash::hash(bytes.value(),QCryptographicHash::Sha256).toHex();
    QString generation="7";
    QJsonObject acquisition;
    if(standard){
        QJsonArray points{QJsonObject{{"id","point-1"},{"channelId","channel-1"},{"name","status"},{"type","single_point"},
            {"address",30},{"typeId",1},{"enabled",true}}};
        if(analog){
            points.append(QJsonObject{{"id","feedback-1"},{"channelId","channel-1"},{"name","feedback"},
                {"type","analog"},{"address",31},{"typeId",13},{"unit","degC"},{"enabled",true}});
            points.append(QJsonObject{{"id","analog-1"},{"channelId","channel-1"},{"name","setpoint reference"},
                {"type","analog"},{"address",32},{"typeId",13},{"unit","degC"},{"enabled",true}});
        }
        QJsonArray dataMappings{QJsonObject{{"id","mapping-1"},{"pointId","point-1"},{"destinationId","upstream-1"},
            {"enabled",true},{"address",101},{"typeId",1}}};
        if(analog)dataMappings.append(QJsonObject{{"id","mapping-feedback"},{"pointId","feedback-1"},
            {"destinationId","upstream-1"},{"enabled",true},{"address",102},{"typeId",13}});
        const QJsonObject configuration{{"schemaVersion",1},{"points",points},
            {"channels",QJsonArray{QJsonObject{{"id","channel-1"},{"name","loopback"},{"enabled",true},{"protocol","iec104"},
                {"address","127.0.0.1"},{"port",devicePort},{"commonAddress",1},{"timeZone","UTC"}}}},
            {"destinations",QJsonArray{QJsonObject{{"id","upstream-1"},{"name","upstream"},{"enabled",true},{"protocol","iec104Server"},
                {"address","127.0.0.1"},{"port",gatewayPort},{"commonAddress",1},{"timeZone","UTC"}}}},
            {"mappings",dataMappings}};
        PowerCommForwarder::LocalForwardConfigStore config(dir.path());
        QString error;QVERIFY2(config.open(&error),qPrintable(error));
        const auto saved=config.replace(configuration,0);
        QVERIFY2(saved.ok(),qPrintable(saved.error));
        generation=QString::number(saved.snapshot.generation);
        sha=saved.snapshot.sha256;
        acquisition=saved.snapshot.configuration;
    }
    auto targets=published();targets.projectId="local-project";auto &target=targets.targets[0];target.nodeId="local-node";target.approvalRequired=!plain;
    if(analog){
        targets.schemaVersion=2;target.action=ControlAction::Setpoint;target.parameterType=ControlParameterType::Decimal;
        target.minimum="16";target.maximum="30";target.operation=ControlOperation{"setpoint","degC","0.5",{},0};
        target.protocolControl->close=false;target.protocolControl->encoding=ControlEncoding{50,"parameter","","1","0"};
        target.feedback=ControlFeedback{"feedback-1","feedback-binding","7",false,5000,
            ControlPredicate{"range","","0.1","0.1"},true};
    }
    const auto shaText=QString::fromLatin1(sha);
    const auto encode=[](const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);};
    using Config=powercommscada::app::LocalForwardControlConfig;
    using Action=Config::Action;
    Config administration(dir.path());
    const auto configure=[&](Action action,const QJsonObject &input={}){
        return administration.run(action,input,generation.toLongLong(),sha,acquisition,"reviewer",[]{return true;});
    };
    QString targetId=target.targetId;
    if(standard){
        // Produce exactly the catalogue the acquisition UI would save, not a hand-built manifest.
        const auto before=configure(Action::TargetRead);
        QCOMPARE(before.status,200);
        QJsonObject row{{"targetId",""},{"channelId","channel-1"},{"pointId",analog?"analog-1":"point-1"},
            {"equipmentId","breaker"},{"action",analog?"setpoint":"close"},{"ioa",21}};
        if(analog){
            row["minimum"]="16";row["maximum"]="30";row["step"]="0.5";row["feedbackPointId"]="feedback-1";
            row["tolerance"]="0.1";
        }
        const auto saved=configure(Action::TargetBatch,{{"operations",QJsonArray{
            QJsonObject{{"action","channelMode"},{"channelMode",QJsonObject{{"channelId","channel-1"},
                {"mode",downstreamDirect?"direct":"selectBeforeExecute"}}}},
            QJsonObject{{"action","save"},{"target",row}}}},
            {"acquisitionSha256",before.body["acquisitionSha256"]},{"expectedCatalogSha256",before.body["catalogSha256"]}});
        QCOMPARE(saved.status,200);
        const auto option=configure(Action::Read).body["targets"].toArray().first().toObject();
        targetId=option["targetId"].toString();QVERIFY(!targetId.isEmpty());
        QFile catalog(dir.filePath("control-target-catalog.json"));QVERIFY(catalog.open(QIODevice::ReadOnly));
        const auto envelope=QJsonDocument::fromJson(catalog.readAll()).object();
        QVERIFY(decodeControlTargetSet(encode(envelope["targets"].toObject()),&targets));
        QCOMPARE(targets.targets.first().targetId,targetId);
        QCOMPARE(targets.targets.first().protocolControl->selectBeforeExecute,!downstreamDirect);
    }else{
        const QJsonObject catalog{{"schemaVersion",1},{"forwardGeneration",generation},
            {"forwardSha256",shaText},{"targets",QJsonDocument::fromJson(encodeControlTargetSet(targets)).object()}};
        QVERIFY(write("control-target-catalog.json",encode(catalog)));
    }
    using Store=PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
    Store store(dir.filePath("control-routes.sqlite"),targets.projectId);
    if(!standard)QVERIFY(store.open());
    const Store::Entries entries{{{"gateway-a",requestPoint,targets.targets.first().action,"local-project",targetId,
        targets.revisionId,generation,true,analog?QStringLiteral("degC"):QString{}},1,11}};
    const auto publish=[&](qint64 generation,bool enabled=true,bool activationIntent=false){
        auto rows=entries;if(!enabled)rows[0].route.enabled=false;
        rows[0].directExecute=upstreamDirect&&activationIntent;
        if(standard){
            const auto expected=QString::number(generation);
            QJsonObject stage{{"routes",Store::encodeRows(rows)},{"expectedGeneration",expected},{"draftSha256",""}};
            if(activationIntent)stage["channelModes"]=QJsonObject{{"1",upstreamDirect?"direct":"selectBeforeExecute"}};
            const auto draft=configure(Action::Stage,stage);
            if(draft.status!=200)return Store::Status::Invalid;
            QJsonObject input{{"expectedGeneration",expected},{"draftSha256",draft.body["draftSha256"]}};
            if(activationIntent)input["activationPolicy"]="local104OnActivation";
            return configure(Action::Publish,input).status==200?Store::Status::Ok:Store::Status::Invalid;
        }
        const auto draft=store.saveDraft(rows,targets,generation,{},[](auto &&...){return true;});
        return store.publish(targets,generation,draft.draftSha256,u"reviewer",[](auto &&...){return true;}).status;
    };
    // The ordinary upgrade path already has an enabled, matching legacy publication.
    // It must remain configuration-only until explicitly re-published under the new policy.
    QCOMPARE(publish(0,!plain||standard),Store::Status::Ok);
    if(standard){
        const auto before=configure(Action::TargetRead).body;
        const QJsonObject operation{{"action","channelMode"},{"channelMode",QJsonObject{
            {"channelId","channel-1"},{"mode",downstreamDirect?"selectBeforeExecute":"direct"}}}};
        const auto blocked=configure(Action::TargetBatch,{{"acquisitionSha256",before["acquisitionSha256"]},
            {"expectedCatalogSha256",before["catalogSha256"]},{"operations",QJsonArray{operation}}});
        QCOMPARE(blocked.status,409);
        QCOMPARE(blocked.code,QString("CONTROL_TARGETS_REFERENCED"));
        QCOMPARE(configure(Action::TargetRead).body,before);
    }
    const int enabledGeneration=plain?2:1;
    QJsonObject enrollment{{"schemaVersion",1},{"mode","isolated-loopback"},{"port",int(gatewayPort)},
        {"forwardGeneration",generation},{"forwardSha256",shaText},{"routeGeneration",QString::number(enabledGeneration)},{"peer","gateway-a"},
        {"requester",QJsonObject{{"id","gateway-role"},{"sha256",QString::fromLatin1(requester.digest(QCryptographicHash::Sha256).toHex())}}},
        {"reviewer",QJsonObject{{"id","reviewer"},{"sha256",QString::fromLatin1(approver.digest(QCryptographicHash::Sha256).toHex())}}}};

    if(plain){
        enrollment.remove("port");enrollment.remove("requester");enrollment.remove("reviewer");
        enrollment["mode"]="plain104-loopback";enrollment["upstreamChannel"]="upstream-1";
    }
    struct RuntimeProcess : QProcess {
        ~RuntimeProcess(){if(state()!=NotRunning){terminate();if(!waitForFinished(4000)){kill();waitForFinished(1000);}}}
    } process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    const auto startProcess=[&]{
        process.start(QStringLiteral(SCADA_TEST_SERVER),args);
        return process.waitForStarted();
    };
    const auto stopProcess=[&]{process.terminate();return process.waitForFinished(6000)&&process.exitCode()==0;};
    const auto openPort=[&]{
        QTcpSocket probe;probe.connectToHost(QHostAddress::LocalHost,gatewayPort);
        return probe.waitForConnected(50);
    };
    QVERIFY(startProcess());QTRY_VERIFY(QFileInfo::exists(socket));
    auto runtime=std::make_unique<LocalRuntimeClient>(socket);
    const auto activate=[&]{return runtime->prepare(7,sha,bytes.value()).ok&&runtime->activate(7,sha).ok;};
    if(standard){
        QTRY_VERIFY_WITH_TIMEOUT(openPort(),8000);
    }else{
        QString error;QVERIFY2(runtime->connectToRuntime(&error),qPrintable(error));
        QVERIFY(activate());QTRY_COMPARE(runtime->status().state,QStringLiteral("running"));
    }
    if(!plain){
        QTcpSocket absent;absent.connectToHost(QHostAddress::LocalHost,gatewayPort);
        QVERIFY(!absent.waitForConnected(300));
    }else{
        using PowerComm::Iec104::Iec104Client;
        Iec104Client monitor;monitor.setAutoReconnect(false);
        QSignalSpy denied(&monitor,&Iec104Client::commandFinished);
        monitor.connectTo("127.0.0.1",gatewayPort);
        QTRY_COMPARE(monitor.state(),Iec104Client::Connected);
        QVERIFY(analog?monitor.sendSetpointCommand(11,22.5f,true):monitor.sendRemoteSelect(11,true));
        QTRY_COMPARE(denied.size(),1);
        QVERIFY(!denied.last().at(2).toBool());
        QCOMPARE(phases.size(),0);
        monitor.disconnect();
    }
    QVERIFY(!QFileInfo::exists(dir.filePath("control-journal.sqlite")));
    if(standard)QVERIFY(stopProcess());else QVERIFY(runtime->stop().ok);
    if(plain)QCOMPARE(publish(1,true,standard),Store::Status::Ok);
    if(!standard)QVERIFY(write("control-ingress.json",encode(enrollment)));
    if(standard){
        QVERIFY(!QFileInfo::exists(dir.filePath("control-ingress.json")));
        QVERIFY(startProcess());
        QTRY_VERIFY_WITH_TIMEOUT(openPort(),8000);
        QTRY_VERIFY(QFileInfo::exists(dir.filePath("control-journal.sqlite")));
    }else{
        QVERIFY(activate());
        QTRY_COMPARE(runtime->status().state,QStringLiteral("running"));
        QTRY_VERIFY(runtime->readControlPreflight(7,sha,u"channel-1",u"point-1",u"binding-1",1).ok);
        // The discrete anchor may arrive before the independent float readback.
        if(analog)QTRY_VERIFY(runtime->readControlPreflight(7,sha,u"channel-1",u"feedback-1",u"feedback-binding",1).ok);
    }

    if(plain){
        using PowerComm::Iec104::Iec104Client;
        Iec104Client client;
        client.setAutoReconnect(false);
        QSignalSpy replies(&client,&Iec104Client::commandFinished);
        QSignalSpy telemetry(&client,&Iec104Client::yxDataReceived);
        QSignalSpy analogTelemetry(&client,&Iec104Client::ycDataReceived);
        const auto observed=[](const QSignalSpy &samples,qsizetype from,quint32 ioa,const QVariant &value) {
            for(qsizetype index=from;index<samples.size();++index){
                const auto &sample=samples.at(index);
                if(sample.at(0).toUInt()==ioa&&sample.at(1)==value&&sample.at(2).toUInt()==0)return true;
            }
            return false;
        };
        client.connectTo("127.0.0.1",gatewayPort);
        QTRY_COMPARE(client.state(),Iec104Client::Connected);
        device.setPointValue(30,PointType::YX,true,0,0,true);
        QTRY_VERIFY(!telemetry.isEmpty()); // Same port still sends monitoring data.
        const auto select=[&](quint32 address,float value=22.5f){
            return analog?client.sendSetpointCommand(address,value,true):client.sendRemoteSelect(address,true);
        };
        const auto execute=[&]{
            return analog?client.sendSetpointCommand(11,22.5f,false):client.sendRemoteExecute(11,true);
        };
        QTest::qWait(50);
        QVERIFY(upstreamDirect?select(11):execute()); // The other mode must not reach the device.
        QTRY_COMPARE(replies.size(),1);
        QVERIFY(!replies.last().at(2).toBool());
        QCOMPARE(phases.size(),0);
        replies.clear();
        QVERIFY(select(12)); // IOA outside published points.
        QTRY_COMPARE(replies.size(),1);
        QVERIFY(!replies.last().at(2).toBool());
        if(analog){
            QVERIFY(upstreamDirect?client.sendSetpointCommand(11,31.0f,false):select(11,31.0f)); // Out of range.
            QTRY_COMPARE(replies.size(),2);
            QVERIFY(!replies.last().at(2).toBool());
            replies.removeLast();
        }
        LocalControlRepository reader(dir.filePath("control-journal.sqlite"),targets);
        QVERIFY(reader.openForArchiveRead());
        if(!upstreamDirect){
            QVERIFY(select(11));
            QTRY_COMPARE(replies.size(),2);
            QVERIFY(replies.last().at(2).toBool());
            QCOMPARE(phases.size(),0); // Select alone never writes to the device.
            const auto staged=reader.listCommands(u"local-project");
            QVERIFY(staged&&staged.value().size()==1);
            QCOMPARE(staged.value().first().status,ControlStatus::Ready);
        }
        QVERIFY(execute());
        QTRY_COMPARE(replies.size(),upstreamDirect?2:3);
        QVERIFY(replies.last().at(2).toBool());
        if(downstreamDirect){
            QTRY_COMPARE(directAccepted,1);
            QCOMPARE(hardware.size(),0); // External fake device never fabricates feedback.
            QCOMPARE(phases.size(),1);
            QCOMPARE(phases.first().first().value<PowerComm::Iec104::ServerCommand>().stage,PowerComm::Iec104::CommandStage::Execute);
        }else{
            QTRY_COMPARE(hardware.size(),1);
            QCOMPARE(phases.size(),2);
        }
        const auto commands=reader.listCommands(u"local-project");
        QVERIFY(commands&&commands.value().size()==1);
        const auto command=commands.value().first();
        QVERIFY(command.approver.actorId.isEmpty());
        const auto read=[&]{return reader.findCommand(u"local-project",command.commandId);};
        if(standard&&downstreamDirect){
            // The simulated device acknowledged without emitting any actuator/readback event.
            // Publish samples independently from the IEC104 Execute path and observe on the very
            // same master session. Distinct telemetry IOAs must not be confused with command IOA 11.
            const auto repliesAfterAck=replies.size();
            if(analog){
                QCOMPARE(command.status,ControlStatus::Sent);
                QCOMPARE(command.reasonCode,QStringLiteral("CONTROL_FEEDBACK_PENDING"));
                QVERIFY(command.feedbackEvidence&&command.feedbackEvidence->sample.isEmpty());
                const auto beforeMismatch=analogTelemetry.size();
                device.setPointValue(31,PointType::YC,false,20.0f,0,true);
                QTRY_VERIFY(observed(analogTelemetry,beforeMismatch,102,QVariant(20.0f)));
                QVERIFY(read()&&read().value());
                QCOMPARE(read().value()->status,ControlStatus::Sent);
                const auto beforeMatch=analogTelemetry.size();
                device.setPointValue(31,PointType::YC,false,22.5f,0,true);
                QTRY_VERIFY(observed(analogTelemetry,beforeMatch,102,QVariant(22.5f)));
            }else{
                const auto beforeMismatch=telemetry.size();
                device.setPointValue(30,PointType::YX,false,0,0,true);
                QTRY_VERIFY(observed(telemetry,beforeMismatch,101,QVariant(false)));
                const auto beforeMatch=telemetry.size();
                device.setPointValue(30,PointType::YX,true,0,0,true);
                QTRY_VERIFY(observed(telemetry,beforeMatch,101,QVariant(true)));
            }
            QCOMPARE(client.state(),Iec104Client::Connected);
            QCOMPARE(replies.size(),repliesAfterAck); // Data updates are not extra command confirmations.
            QCOMPARE(directAccepted,1);
        }else if(analog)device.setPointValue(31,PointType::YC,false,22.5f,0,true);
        QTRY_VERIFY(read()&&read().value()&&read().value()->status==ControlStatus::ProtocolCompleted);
        if(analog)QCOMPARE(read().value()->reasonCode,QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));
        QString unknownId;
        if(upstreamDirect&&downstreamDirect&&!analog){
            dropDirectReceipt=true;
            QVERIFY(execute());
            QTRY_COMPARE(directAccepted,2);
            QTRY_COMPARE_WITH_TIMEOUT(client.state(),Iec104Client::Disconnected,8000);
            const auto after=reader.listCommands(u"local-project");QVERIFY(after&&after.value().size()==2);
            const auto unknown=after.value().first();
            QCOMPARE(unknown.status,ControlStatus::ResultUnknown);
            unknownId=unknown.commandId;
            client.connectTo("127.0.0.1",gatewayPort);
            QTRY_COMPARE(client.state(),Iec104Client::Connected);
            const auto previous=replies.size();
            QVERIFY(execute());
            QTRY_COMPARE(replies.size(),previous+1);
            QVERIFY(!replies.last().at(2).toBool());
            QCOMPARE(directAccepted,2);
        }
        if(upstreamDirect||downstreamDirect){
            QVERIFY(stopProcess());
            using namespace PowerCommForwarder::Infrastructure;
            ProtocolControlRepository protocolJournal(dir.filePath("control-node.sqlite"));
            QVERIFY(protocolJournal.initializeAndRecover());
            const auto record=protocolJournal.find(u"local-project",command.commandId);
            QVERIFY(record.record);
            QCOMPARE(record.record->state,ProtocolControlState::ProtocolCompleted);
            QCOMPARE(record.record->selectionRequestId==0,downstreamDirect);
            QVERIFY(PowerComm::ControlWire::validJournalRecord(protocolControlRecordToJson(*record.record)));
            if(!unknownId.isEmpty()){
                const auto unknown=protocolJournal.find(u"local-project",unknownId);
                QVERIFY(unknown.record);
                QCOMPARE(unknown.record->state,ProtocolControlState::ResultUnknown);
                QVERIFY(PowerComm::ControlWire::validJournalRecord(protocolControlRecordToJson(*unknown.record)));
            }
            return;
        }
        QVERIFY(select(11));
        QTRY_COMPARE(replies.size(),4);
        QVERIFY(replies.last().at(2).toBool());
        QCOMPARE(publish(enabledGeneration),Store::Status::Ok);
        QVERIFY(execute());
        QTRY_COMPARE(replies.size(),5);
        QVERIFY(!replies.last().at(2).toBool());
        QCOMPARE(hardware.size(),1);
        QCOMPARE(phases.size(),2);
        if(standard)QVERIFY(stopProcess());else QVERIFY(runtime->stop().ok);
        return;
    }

    QSslSocket client, review;
    client.setSslConfiguration(tls(dir.path(),"requester",{server}));
    review.setSslConfiguration(tls(dir.path(),"reviewer",{server}));
    client.connectToHostEncrypted("127.0.0.1",gatewayPort,"localhost");
    review.connectToHostEncrypted("127.0.0.1",gatewayPort,"localhost");
    QTRY_VERIFY2(client.isEncrypted()&&review.isEncrypted(),process.readAll().constData());
    QByteArray pending,reviewPending;
    const auto send=[&](QSslSocket &socket,const QJsonObject &body,QByteArray &buffer){
        const auto payload=encode(body);
        QByteArray header(4,Qt::Uninitialized);
        qToBigEndian<quint32>(quint32(payload.size()),reinterpret_cast<uchar *>(header.data()));
        socket.write(header+payload);
        return next(socket,buffer);
    };
    const auto request=[&](int seq,const char *op,const char *stage){
        return send(client,{{"schemaVersion",1},{"sequence",QString::number(seq)},{"operation",op},
            {"stage",stage},{"point",requestPoint},{"action",analog?"setpoint":"close"},{"value",analog?"22.5":""}},pending)["result"].toString();
    };
    QCOMPARE(request(1,"no-review","select"),QStringLiteral("accepted"));
    QCOMPARE(request(2,"no-review","execute"),QStringLiteral("rejected"));
    QCOMPARE(phases.size(),0);
    QCOMPARE(request(3,"approved","select"),QStringLiteral("accepted"));
    const auto list=send(review,{{"schemaVersion",1},{"sequence","1"},{"stage","review"}},reviewPending);
    QCOMPARE(list["result"].toString(),QStringLiteral("ok"));
    const auto rows=list["pending"].toArray();
    QCOMPARE(rows.size(),1);
    const auto row=rows.first().toObject();
    QCOMPARE(row["targetId"].toString(),QStringLiteral("close-1"));
    QCOMPARE(row["value"].toString(),analog?QStringLiteral("22.5"):QString{});
    const auto approve=send(review,{{"schemaVersion",1},{"sequence","2"},{"stage","approve"},
        {"commandId",row["commandId"]},{"rowVersion",row["rowVersion"]}},reviewPending);
    QCOMPARE(approve["result"].toString(),QStringLiteral("approved"));
    QCOMPARE(request(4,"approved","execute"),QStringLiteral("pending"));
    QCOMPARE(next(client,pending)["result"].toString(),QStringLiteral("protocol-accepted"));
    QTRY_COMPARE(hardware.size(),1);
    QCOMPARE(phases.size(),2);
    if(analog)device.setPointValue(31,PointType::YC,false,22.5f,0,true);
    LocalControlRepository reader(dir.filePath("control-journal.sqlite"),targets);
    QVERIFY(reader.openForArchiveRead());
    const auto reason=[&]{
        const auto command=reader.findCommand(u"local-project",row["commandId"].toString());
        return command&&command.value()?command.value()->reasonCode:QString{};
    };
    if(analog)QTRY_COMPARE(reason(),QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));
    QCOMPARE(publish(1),Store::Status::Ok);
    QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);
    QCOMPARE(hardware.size(),1);
    QVERIFY(runtime->stop().ok);
    QTRY_COMPARE(review.state(),QAbstractSocket::UnconnectedState);
    QTcpSocket closed;closed.connectToHost(QHostAddress::LocalHost,gatewayPort);
    QVERIFY(!closed.waitForConnected(300));
#endif
}
QTEST_GUILESS_MAIN(TestForwardControlGateway)
#include "test_forward_control_gateway.moc"
