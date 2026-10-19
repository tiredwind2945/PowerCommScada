#include "powercommscada/app/ControlForwardBridge.h"
#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/control/ControlService.h"
#include "powercommscada/persistence/mysql/MySqlControlRepository.h"
#include "managedconfigservice.h"
#include "managedscadatlsclient.h"
#include "managedpointsource.h"
#include <powercomm/iec104/iec104server.h>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <future>
#include <atomic>
using namespace powercommscada;
using namespace control;
using namespace PowerComm::App;
namespace Scada=PowerCommForwarder::Scada;
namespace {
bool makeTestCertificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {
        QStringLiteral("req"), QStringLiteral("-x509"),
        QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
        QStringLiteral("-nodes"), QStringLiteral("-days"), QStringLiteral("1"),
        QStringLiteral("-keyout"), name + QStringLiteral(".key"),
        QStringLiteral("-out"), name + QStringLiteral(".crt"),
        QStringLiteral("-subj"), QStringLiteral("/CN=") + name,
        QStringLiteral("-addext"), QStringLiteral("subjectAltName=DNS:localhost"),
    });
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate testCertificate(const QString &directory, const QString &name)
{
    const auto certificates = QSslCertificate::fromPath(
        directory + u"/" + name + u".crt", QSsl::Pem);
    return certificates.isEmpty() ? QSslCertificate{} : certificates.first();
}

QSslKey testKey(const QString &directory, const QString &name)
{
    QFile file(directory + u"/" + name + u".key");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem);
}

QSslConfiguration testTlsConfiguration(const QString &directory,
                                       const QString &name,
                                       const QString &trusted)
{
    auto config = QSslConfiguration::defaultConfiguration();
    config.setProtocol(QSsl::TlsV1_3OrLater);
    config.setLocalCertificate(testCertificate(directory, name));
    config.setPrivateKey(testKey(directory, name));
    config.setCaCertificates({testCertificate(directory, trusted)});
    config.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return config;
}

QByteArray preparePayload(QByteArray model)
{
    const QByteArray digest = QCryptographicHash::hash(
        model, QCryptographicHash::Sha256).toHex();
    return QJsonDocument(QJsonObject{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("PrepareConfig")},
        {QStringLiteral("projectId"), QStringLiteral("project-a")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("sessionEpoch"), QStringLiteral("7")},
        {QStringLiteral("publicationId"), QStringLiteral("publication-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-4")},
        {QStringLiteral("expectedActualRevision"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("initiatedBy"), QStringLiteral("user-1")},
        {QStringLiteral("changeScope"), QStringLiteral("fullNodeRuntime")},
        {QStringLiteral("requiredCapabilities"), QJsonArray{}},
        {QStringLiteral("modelSchemaVersion"), 6},
        {QStringLiteral("modelBytes"), model.size()},
        {QStringLiteral("modelSha256"), QString::fromLatin1(digest)},
        {QStringLiteral("projectModelBase64"), QString::fromLatin1(model.toBase64())},
    }).toJson(QJsonDocument::Compact);
}

}
// Called only by the disposable MySQL fixture, with seeded users and sessions.
void verifyProtocolControlLoop(const persistence::mysql::MySqlProbeConfig &database,const ControlTargetSet &targets,const std::function<bool()> &reset,const std::function<bool()> &revokeApprover){
    QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(makeTestCertificate(directory.path(),"localhost"));QVERIFY(makeTestCertificate(directory.path(),"client"));
    QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));const auto port=probe.serverPort();probe.close();
    const auto target=targets.targets.first();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(100,1,true,0);device.setTypedCommandMapping(500,45,100,1,true);device.start("127.0.0.1",port);
    QSignalSpy frames(&device,&PowerComm::Iec104::Iec104Server::commandReceived);
    ProjectModel model;ChannelDefinition channel;channel.id={"input-1"};channel.name="loop input";channel.role=ChannelRole::Client;
    Iec104ClientConfig config;config.remoteAddress="127.0.0.1";config.port=port;channel.config=config;model.channels={channel};
    PointDefinition point;point.id={target.pointId};point.name="position";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};
    PointBinding binding;binding.id={target.targetBindingId};binding.pointId=point.id;binding.channelId=channel.id;binding.address=Iec104Address{100,1};model.bindings={binding};
    const auto bytes=ProjectModelJsonCodec::encode(model);QVERIFY(bytes);
    auto payload=QJsonDocument::fromJson(preparePayload(bytes.value())).object();payload["projectId"]=targets.projectId;payload["configRevision"]=targets.revisionId;
    Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(QJsonDocument(payload).toJson(QJsonDocument::Compact),&prepared));
    const auto snapshot=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(snapshot).save(prepared));Scada::ManagedConfigService node(5000,snapshot);
    QSignalSpy restored(&node,&Scada::ManagedConfigService::restored);QVERIFY(node.restore(u"node-1"));QTRY_COMPARE(restored.size(),1);QVERIFY(restored[0][0].toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!node.pointSource()->latest().isEmpty(),5000);
    app::ForwardIngress ingress;QVERIFY(ingress.setSupportedOptionalCapabilities({"controlContextV1","controlProtocolV1"}));
    app::AppConfig::ForwardIngressSettings settings;settings.enabled=true;settings.port=0;
    settings.serverCertificatePath=directory.filePath("localhost.crt");settings.serverPrivateKeyPath=directory.filePath("localhost.key");settings.caCertificatePath=directory.filePath("client.crt");
    settings.registrations={{QCryptographicHash::hash(testCertificate(directory.path(),"client").toDer(),QCryptographicHash::Sha256).toHex(),"node-1","machine-1",{targets.projectId}}};
    QString error;QVERIFY2(ingress.start(settings,{{targets.projectId,targets.revisionId}},&error,[&](auto,auto,auto,QString*){
        return std::optional<QHash<QString,integration::forward_::TrustedSnapshotBinding>>{{{target.pointId,{target.targetBindingId,"input-1","iec104","singlePoint"}}}};
    }),qPrintable(error));
    for(int mode=0;mode<3;++mode){
        QVERIFY(reset());
        Scada::ManagedScadaTlsClient client;const auto journal=directory.filePath(QString("protocol-%1.sqlite").arg(mode));QVERIFY(client.setProtocolControlJournal(journal));
        Scada::ForwardHello hello;hello.nodeId="node-1";hello.instanceId="instance-1";hello.machineIdentityId="machine-1";hello.mode=Scada::ForwardMode::Managed;
        hello.appliedConfigRevision=targets.revisionId;hello.maxBatchBytes=4096;hello.supportedValueKinds={"singlePoint"};hello.sourceProtocols={"iec104"};
        hello.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","controlContextV1","controlProtocolV1"};
        QVERIFY(client.connectToScada("127.0.0.1",ingress.listeningPort(),"localhost",testTlsConfiguration(directory.path(),"client","localhost"),hello,&node));
        QTRY_VERIFY(client.protocolControlReady());QTRY_VERIFY(app::readControlRuntime(&ingress,targets.projectId,target).has_value());
        QTRY_VERIFY(app::readControlRuntime(&ingress,targets.projectId,target)->current);
        const auto session=ingress.activeSession(u"node-1");QVERIFY(session);const auto epoch=session->welcome()->sessionEpoch;
        bool revoked=true;int executeChallenges=0;
        auto connection=QObject::connect(session,&integration::forward_::ForwardTlsSession::protocolControlAuthorizationRequested,&ingress,[&](const auto &check){
            if(check["phase"]!=QJsonValue("execute"))return;++executeChallenges;
            if(mode==2)revoked=revokeApprover();if(mode==1)session->revoke();
        });
        const auto priorFrames=frames.size();const auto id=QString("wire-command-%1").arg(mode);
        struct Outcome{QString error;ControlStatus status=ControlStatus::Ready;bool replay=false;};
        auto future=std::async(std::launch::async,[&,id]{
            Outcome out;app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.allowEmptyPassword=true;
            settings.mysql.host=database.host;settings.mysql.port=database.port;settings.mysql.databaseName=database.databaseName;settings.mysql.username=database.username;
            auto backend=app::createMySqlControlHttpBackendFactory(settings,std::make_shared<app::EnvironmentSecretProvider>())();
            if(!backend){out.error="BACKEND_UNAVAILABLE";return out;}
            QJsonObject receipt;
            ControlService center(backend->repository(),[&](const auto&a,auto permission,const auto&t,auto project,const auto&now){return backend->authorize(a,permission,t,project,now);},
                [&](auto project,const auto&t){return app::readControlRuntime(&ingress,project,t);},
                [&](const ControlCommand &c){receipt=app::dispatchControl(&ingress,c,[&]{return center.dispatchAuthorizationBlockReason(c,QDateTime::currentDateTimeUtc()).isEmpty();});
                    return receipt.value("notSent").toBool()?ControlDispatchOutcome::NotSent:receipt.isEmpty()||receipt.value("state")==QJsonValue("result_unknown")?ControlDispatchOutcome::ResultUnknown:ControlDispatchOutcome::Sent;
                },true,{},ProtocolExecutionPolicy::HumanDiscrete);
            const auto now=QDateTime::currentDateTimeUtc();ControlActor actor{"operator-1","11111111-1111-4111-8111-111111111111",1},approver{"operator-2","22222222-2222-4222-8222-222222222222",1};
            ControlRequest request{targets.projectId,id,id,target.targetId,{},targets.revisionId,target.sourceGeneration,now.addSecs(30)};
            auto created=center.request(request,actor,now);if(!created.succeeded()){out.error=created.reasonCode;return out;}
            auto approved=center.approve(targets.projectId,id,created.command->rowVersion,approver,now);if(!approved.succeeded()){out.error=approved.reasonCode;return out;}
            auto sent=center.dispatch(targets.projectId,id,approved.command->rowVersion,now);if(!sent.succeeded()){out.error=sent.reasonCode;return out;}
            if(sent.command->status==ControlStatus::Sent){ControlStatus state; if(!parseControlStatus(receipt.value("state").toString(),&state)){out.error="BAD_RECEIPT";return out;}
                sent=center.receipt(targets.projectId,id,epoch,state,receipt.value("reasonCode").toString(),QDateTime::currentDateTimeUtc());}
            if(!sent.succeeded()){out.error=sent.reasonCode;return out;}out.status=sent.command->status;
            auto replay=center.request(request,actor,now);out.replay=replay.succeeded()&&replay.command->rowVersion==sent.command->rowVersion;return out;
        });
        QTRY_VERIFY_WITH_TIMEOUT(future.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,20000);
        const auto outcome=future.get();QVERIFY2(outcome.error.isEmpty(),qPrintable(outcome.error));QVERIFY(outcome.replay);QVERIFY(revoked);
        QCOMPARE(outcome.status,mode==0?ControlStatus::ProtocolCompleted:ControlStatus::ResultUnknown);QCOMPARE(executeChallenges,1);
        QCOMPARE(frames.size()-priorFrames,mode==0?2:1);
        for(qsizetype i=priorFrames;i<frames.size();++i){
            QCOMPARE(frames[i][0].toUInt(),uint(45));QCOMPARE(frames[i][1].toUInt(),uint(500));
            const auto frame=frames[i][3].toByteArray();QVERIFY(frame.size()>=16);
            QCOMPARE((quint8(frame.back())&0x80)!=0,i==priorFrames);
        }
        QObject::disconnect(connection);client.disconnectFromScada();QTRY_VERIFY(!ingress.activeSession(u"node-1"));
        PowerCommForwarder::Infrastructure::ProtocolControlRepository log(journal);QVERIFY(log.initializeAndRecover());const auto stored=log.find(targets.projectId,id);QVERIFY(stored.record);
        QCOMPARE(stored.record->state,mode==0?PowerCommForwarder::Infrastructure::ProtocolControlState::ProtocolCompleted:PowerCommForwarder::Infrastructure::ProtocolControlState::ResultUnknown);

    }
    ingress.stop();
}
