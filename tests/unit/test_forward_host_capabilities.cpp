#include "managedscadatlsclient.h"
#include "managedconfigsnapshot.h"
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/iec104/iec104server.h>
#include <QTcpServer>
#include <QSignalSpy>
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/integration/forward/ForwardTlsSession.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <thread>

using namespace powercommscada;
namespace fw = integration::forward_;

namespace {
bool certificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes",
        "-days", "1", "-keyout", name + ".key", "-out", name + ".crt",
        "-subj", "/CN=" + name, "-addext", "subjectAltName=DNS:localhost"});
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate cert(const QString &directory, const QString &name)
{
    const auto certificates = QSslCertificate::fromPath(directory + "/" + name + ".crt");
    return certificates.isEmpty() ? QSslCertificate{} : certificates.first();
}

QSslConfiguration configuration(const QString &directory, const QString &name,
    const QList<QSslCertificate> &trusted)
{
    auto result = QSslConfiguration::defaultConfiguration();
    result.setProtocol(QSsl::TlsV1_3OrLater);
    result.setLocalCertificate(cert(directory, name));
    QFile file(directory + "/" + name + ".key");
    if (file.open(QIODevice::ReadOnly)) result.setPrivateKey(QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem));
    result.setCaCertificates(trusted);
    result.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return result;
}

QByteArray bytes(const QJsonObject &object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }

QByteArray frame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()), reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray takeFrame(QSslSocket *socket, QByteArray *buffer)
{
    for (int attempt = 0; attempt < 500; ++attempt) {
        *buffer += socket->readAll();
        if (buffer->size() >= 4) {
            const quint32 size = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer->constData()));
            if (buffer->size() >= qsizetype(size) + 4) {
                const auto payload = buffer->mid(4, size);
                buffer->remove(0, size + 4);
                return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}

QByteArray hello(bool declaresAnchor = true)
{
    QJsonArray capabilities{"pointSnapshotCursor", "pointUpdateBatch", "eventBatch",
        "capabilityNegotiationV1", "controlSimulationV1", "iec61850DataV1", "iec61850ResourcesV1"};
    if (declaresAnchor) capabilities.append("alarmRecoveryAnchorV1");
    return bytes({{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "ForwardHello"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"},
        {"machineIdentityId", "machine-1"}, {"mode", "managed"},
        {"appliedConfigRevision", "revision-3"}, {"capabilities", capabilities},
        {"maxBatchBytes", 4096}, {"supportedValueKinds", QJsonArray{"doublePoint"}},
        {"sourceProtocols", QJsonArray{"iec104"}}});
}

app::AppConfig::ForwardIngressSettings settings(const QString &directory)
{
    app::AppConfig::ForwardIngressSettings result;
    result.enabled = true;
    result.port = 0;
    result.serverCertificatePath = directory + "/localhost.crt";
    result.serverPrivateKeyPath = directory + "/localhost.key";
    result.caCertificatePath = directory + "/client.crt";
    app::AppConfig::ForwardIngressSettings::Registration registration;
    registration.certificateSha256 = QCryptographicHash::hash(
        cert(directory, "client").toDer(), QCryptographicHash::Sha256).toHex();
    registration.nodeId = "node-1";
    registration.machineIdentityId = "machine-1";
    registration.projectIds = {QStringLiteral("project-a")};
    result.registrations = {registration};
    return result;
}

app::ForwardIngress::PublishedBindingsLoader bindingsLoader()
{
    return [](QStringView, QStringView, QStringView, QString *)
        -> std::optional<QHash<QString, fw::TrustedSnapshotBinding>> {
        return QHash<QString, fw::TrustedSnapshotBinding>{
            {"point-1", {"binding-1", "channel-1", "iec104", "doublePoint"}}};
    };
}

struct SnapshotFrames {
    QList<QByteArray> payloads;
    QByteArray digest;
};

SnapshotFrames snapshotFrames()
{
    const auto envelope = [](QString type) {
        return QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", 1}, {"messageType", type},
            {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"},
            {"configRevision", "revision-3"}, {"streamId", "point-stream-1"},
            {"snapshotId", "snapshot-1"}};
    };
    auto begin = envelope("BeginPointSnapshot");
    begin.insert("pointCount", 1);
    begin.insert("chunkCount", 1);
    begin.insert("nextSequence", "5");
    auto chunk = envelope("PointSnapshotChunk");
    chunk.insert("chunkIndex", 0);
    chunk.insert("points", QJsonArray{QJsonObject{{"pointId", "point-1"},
        {"bindingId", "binding-1"}, {"channelId", "channel-1"}, {"sourceGeneration", "1"},
        {"value", QJsonObject{{"kind", "doublePoint"}, {"value", "on"}}},
        {"quality", QJsonObject{{"validity", "good"}, {"freshness", "fresh"},
            {"test", false}, {"substituted", false}, {"raw", QJsonValue::Null}}},
        {"sourceTime", QJsonValue::Null},
        {"receivedTime", QJsonObject{{"seconds", "101"}, {"nanos", 0}}}}});
    const auto chunkBytes = bytes(chunk);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char length[8];
    qToBigEndian<quint64>(quint64(chunkBytes.size()), reinterpret_cast<uchar *>(length));
    hash.addData(QByteArrayView(length, 8));
    hash.addData(QByteArrayView(chunkBytes));
    const auto digest = hash.result();
    auto cursor = envelope("PointSnapshotCursor");
    cursor.insert("nextSequence", "5");
    cursor.insert("sourceGenerations", QJsonArray{QJsonObject{
        {"bindingId", "binding-1"}, {"generation", "1"}}});
    auto end = envelope("EndPointSnapshot");
    end.insert("pointCount", 1);
    end.insert("chunkCount", 1);
    end.insert("nextSequence", "5");
    end.insert("chunksSha256", QString::fromLatin1(digest.toHex()));
    return {{bytes(begin), chunkBytes, bytes(cursor), bytes(end)}, digest};
}

fw::AlarmRecoveryAnchor anchor(quint64 epoch, const QByteArray &digest)
{
    fw::AlarmRecoveryAnchor result;
    result.anchorId = "anchor-1";
    result.identity = {"project-a", "node-1", "instance-1", "revision-3", "point-stream-1"};
    result.sessionEpoch = epoch;
    result.snapshotId = "snapshot-1";
    result.pointNextSequence = 5;
    result.chunksSha256 = digest;
    result.eventStreamId = "event-stream-1";
    result.eventReplayFrom = 1;
    result.eventNextSequence = 1;
    result.captureId = "capture-1";
    return result;
}
} // namespace

class TestForwardHostCapabilities final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void actualForwardChannelStateFlowsThroughAuthenticatedIngress();
    void channelObservationsAreNegotiatedScopedAndInvalidated_data();
    void channelObservationsAreNegotiatedScopedAndInvalidated();
    void tlsSessionUsesExplicitHostCapabilities_data();
    void tlsSessionUsesExplicitHostCapabilities();
    void ingressOnlyNegotiatesAnchorsWithAnInstalledPersister_data();
    void ingressOnlyNegotiatesAnchorsWithAnInstalledPersister();
    void ingressRejectsUnnegotiatedAnchorBeforeCallingPersister();
    void ingressPreservesLocalCloseReasons();
    void ingressReplacementKeepsNewConnectionEvidence();
    void ingressSupportCanOnlyChangeWhileStopped();
    void ingressRejectsCrossThreadSupportChanges();
private:
    QTemporaryDir m_directory;
};

void TestForwardHostCapabilities::initTestCase()
{
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS runtime and OpenSSL certificate tool are required");
    QVERIFY(m_directory.isValid());
    QVERIFY(certificate(m_directory.path(), "localhost"));
    QVERIFY(certificate(m_directory.path(), "client"));
}



void TestForwardHostCapabilities::actualForwardChannelStateFlowsThroughAuthenticatedIngress(){
    namespace source=PowerCommForwarder::Scada;using namespace PowerComm::App;
    QTcpServer portProbe;QVERIFY(portProbe.listen(QHostAddress::LocalHost,0));const auto port=portProbe.serverPort();portProbe.close();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(200,1,false,0);device.start("127.0.0.1",port);
    ProjectModel model;ChannelDefinition channel;channel.id={"channel-1"};channel.name="input";
    Iec104ClientConfig config;config.remoteAddress="127.0.0.1";config.port=port;config.autoReconnect=false;config.automaticGeneralInterrogation=false;channel.config=config;model.channels={channel};
    PointDefinition point;point.id={"point-1"};point.name="source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};
    PointBinding binding;binding.id={"binding-1"};binding.pointId=point.id;binding.channelId=channel.id;binding.address=Iec104Address{200,1};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);
    source::PrepareConfig prepared;prepared.context={"project-a","node-1","instance-1",7,"publication-1","revision-3",QCryptographicHash::hash(encoded.value(),QCryptographicHash::Sha256).toHex()};prepared.projectModelJson=encoded.value();
    const auto path=m_directory.filePath("channel-applied.json");QVERIFY(source::ManagedConfigSnapshotStore(path).save(prepared));
    source::ManagedConfigService service(5000,path);QSignalSpy restored(&service,&source::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1"));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,5000);QVERIFY(restored[0][0].toBool());
    QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state(channel.id),ChannelState::Running,5000);
    app::ForwardIngress ingress;int channelCallbacks=0;
    ingress.setChannelObserver([&](const QString &project,const QString &revision,const QString &node){QCOMPARE(project,QString("project-a"));QCOMPARE(revision,QString("revision-3"));QCOMPARE(node,QString("node-1"));++channelCallbacks;});
    QVERIFY(ingress.setSupportedOptionalCapabilities({"channelStateV1"}));QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,
        [](QStringView,QStringView,QStringView,QString*)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>>{return QHash<QString,fw::TrustedSnapshotBinding>{{"point-1",{"binding-1","channel-1","iec104","singlePoint"}}};}),qPrintable(error));
    source::ManagedScadaTlsClient client;source::ForwardHello h;h.nodeId="node-1";h.instanceId="instance-1";h.machineIdentityId="machine-1";h.mode=source::ForwardMode::Managed;
    h.appliedConfigRevision="revision-3";h.capabilities={"capabilityNegotiationV1","channelStateV1"};h.maxBatchBytes=4096;
    QVERIFY(client.connectToScada("127.0.0.1",ingress.listeningPort(),"localhost",configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}),h,&service));
    const auto read=[&]{return ingress.channelState(u"node-1",u"project-a",u"revision-3",u"channel-1");};
    const auto reported=[&]{return read()["evidence"].toObject()["channel"].toObject();};
    QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),5000);QCOMPARE(reported()["state"],QJsonValue("running"));
    const auto firstGeneration=reported()["generation"].toString().toULongLong();QVERIFY(firstGeneration);
    device.stop();QTRY_COMPARE_WITH_TIMEOUT(reported()["state"],QJsonValue("disconnected"),5000);
    QVERIFY(service.runtime().channelManager()->stop(channel.id));QTRY_COMPARE_WITH_TIMEOUT(reported()["state"],QJsonValue("stopped"),5000);
    device.start("127.0.0.1",port);QVERIFY(service.runtime().channelManager()->start(channel.id));QTRY_COMPARE_WITH_TIMEOUT(reported()["state"],QJsonValue("running"),5000);
    QVERIFY(reported()["generation"].toString().toULongLong()>firstGeneration);QVERIFY(ingress.channelStateStats().entries==1);QVERIFY(channelCallbacks>=4);
    client.disconnectFromScada();QTRY_COMPARE_WITH_TIMEOUT(read()["reason"],QJsonValue("session_unavailable"),3000);
    QVERIFY(service.runtime().stop());device.stop();ingress.stop();QCOMPARE(read()["status"],QJsonValue("unknown"));
}
void TestForwardHostCapabilities::channelObservationsAreNegotiatedScopedAndInvalidated_data(){
    QTest::addColumn<int>("mode");
    const QStringList names{"valid-and-config-query","unnegotiated","wrong-project","wrong-revision","wrong-node","wrong-epoch","unpublished-channel","extra-field","duplicate-sequence","regressed-generation","regressed-after-unavailable","wrong-instance","numeric-sequence","host-budget-no-negotiation","incomplete-channel-set","expired-probe-discarded","unknown-probe-discarded"};
    for(int i=0;i<names.size();++i)QTest::newRow(qPrintable(names[i]))<<i;
}
void TestForwardHostCapabilities::channelObservationsAreNegotiatedScopedAndInvalidated(){
    QFETCH(int,mode);app::ForwardIngress ingress;
    if(mode!=1)QVERIFY(ingress.setSupportedOptionalCapabilities({"channelStateV1"}));
    QString error;auto loader=bindingsLoader();
    if(mode==13||mode==14)loader=[mode](QStringView,QStringView,QStringView,QString*)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>>{
        QHash<QString,fw::TrustedSnapshotBinding> result;const int count=mode==13?1025:2;
        for(int i=0;i<count;++i)result.insert(QString("point-%1").arg(i),{QString("binding-%1").arg(i),QString("channel-%1").arg(i),"iec104","doublePoint"});return result;
    };
    QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,loader),qPrintable(error));
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("channelStateV1");caps.append("configStateQuery");h["capabilities"]=caps;
    client.write(frame(bytes(h)));QByteArray received;QVERIFY(!takeFrame(&client,&received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"),5000);auto session=ingress.activeSession(u"node-1");const auto epoch=session->welcome()->sessionEpoch;
    if(mode==13)QVERIFY(!session->welcome()->negotiatedCapabilities.contains("channelStateV1"));
    const auto read=[&]{return ingress.channelState(u"node-1",u"project-a",u"revision-3",u"channel-1");};
    QCOMPARE(read()["status"],QJsonValue("unknown"));
    auto nextProbe=[&]{const auto o=QJsonDocument::fromJson(takeFrame(&client,&received)).object();return PowerComm::ForwardWire::validChannelStateRequest(o)?o["requestId"].toString():QString{};};
    const auto initialProbe=(mode==1||mode==13)?QString("11111111-2222-4333-8444-555555555555"):nextProbe();QVERIFY(!initialProbe.isEmpty());
    QJsonObject b{{"requestId",initialProbe},{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},{"projectId","project-a"},{"nodeId","node-1"},
        {"instanceId","instance-1"},{"sessionEpoch",QString::number(epoch)},{"configRevision","revision-3"},{"sequence","1"},
        {"sampledTime",QJsonObject{{"seconds","100"},{"nanos",123}}},
        {"channels",QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","2"},{"state","running"}}}}};
    if(mode>=8&&mode<=10){client.write(frame(bytes(b)));QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),2000);b["requestId"]=nextProbe();}
    if(mode==2)b["projectId"]="other";if(mode==3)b["configRevision"]="other";if(mode==4)b["nodeId"]="other";if(mode==5)b["sessionEpoch"]=QString::number(epoch+1);
    if(mode==6){auto rows=b["channels"].toArray();auto row=rows[0].toObject();row["channelId"]="not-published";rows[0]=row;b["channels"]=rows;}
    if(mode==7)b["approved"]=true;if(mode==11)b["instanceId"]="old-instance";if(mode==12)b["sequence"]=1;
    if(mode==9||mode==10){
        auto rows=b["channels"].toArray();auto row=rows[0].toObject();row["generation"]="1";rows[0]=row;b["channels"]=rows;b["sequence"]="2";
        if(mode==10){auto unavailable=b;auto zero=row;zero["generation"]="0";zero["state"]="unavailable";unavailable["channels"]=QJsonArray{zero};
            client.write(frame(bytes(unavailable)));QTRY_COMPARE_WITH_TIMEOUT(read()["evidence"].toObject()["channel"].toObject()["state"],QJsonValue("unavailable"),2000);b["sequence"]="3";b["requestId"]=nextProbe();}
    }
    if(mode==15||mode==16){
        if(mode==15)QTest::qWait(2200);else b["requestId"]="aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
        client.write(frame(bytes(b)));QTest::qWait(50);QVERIFY(ingress.activeSession(u"node-1"));QCOMPARE(read()["status"],QJsonValue("unknown"));
        b["requestId"]=mode==15?nextProbe():initialProbe;b["sequence"]="2";client.write(frame(bytes(b)));
        QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),2000);
        if(mode==15)QVERIFY(ingress.channelStateStats().probeTimeouts>0);ingress.stop();return;
    }
    client.write(frame(bytes(b)));
    if(mode){QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"),3000);QVERIFY(read()["status"]!=QJsonValue("current"));ingress.stop();return;}
    QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),2000);QCOMPARE(read()["evidence"].toObject()["sampledTime"].toObject()["nanos"],QJsonValue(123));
    QVERIFY(ingress.channelState(u"node-1",u"project-a",u"other",u"channel-1")["status"]==QJsonValue("unknown"));
    fw::ConfigStateQuery query;query.requestId="query-channel";query.projectId="project-a";query.nodeId="node-1";query.instanceId="instance-1";query.sessionEpoch=epoch;
    QVERIFY(session->queryConfigState(query));QCOMPARE(read()["reason"],QJsonValue("configuration_changed"));
    b["sequence"]="2";client.write(frame(bytes(b)));QTest::qWait(50);QCOMPARE(read()["reason"],QJsonValue("configuration_changed"));
    client.abort();QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"),3000);QCOMPARE(read()["status"],QJsonValue("stale"));
    ingress.stop();QCOMPARE(read()["status"],QJsonValue("unknown"));
}
void TestForwardHostCapabilities::tlsSessionUsesExplicitHostCapabilities_data()
{
    QTest::addColumn<QStringList>("supported");
    QTest::addColumn<QStringList>("expected");
    QTest::newRow("default-host-supports-no-optionals")
        << QStringList{} << QStringList{"capabilityNegotiationV1"};
    QTest::newRow("host-enables-only-simulation")
        << QStringList{"controlSimulationV1"}
        << QStringList{"capabilityNegotiationV1", "controlSimulationV1"};
    QTest::newRow("host-enables-iec61850")
        << QStringList{"iec61850DataV1", "iec61850ResourcesV1"}
        << QStringList{"capabilityNegotiationV1", "iec61850DataV1", "iec61850ResourcesV1"};
    QTest::newRow("host-explicitly-enables-all-extensions")
        << QStringList{"alarmRecoveryAnchorV1", "controlSimulationV1", "iec61850DataV1", "iec61850ResourcesV1"}
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1", "controlSimulationV1",
            "iec61850DataV1", "iec61850ResourcesV1"};
}

void TestForwardHostCapabilities::tlsSessionUsesExplicitHostCapabilities()
{
    QFETCH(QStringList, supported);
    QFETCH(QStringList, expected);
    const auto clientCertificate = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(clientCertificate.toDer(), QCryptographicHash::Sha256).toHex();
    transport::QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), "localhost", {clientCertificate})));
    QPointer<fw::ForwardTlsSession> session;
    connect(&server, &transport::QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new fw::ForwardTlsSession(connection,
            [fingerprint, supported](QByteArrayView candidate) -> std::optional<fw::TrustedForwardPeer> {
                if (candidate != fingerprint) return std::nullopt;
                fw::TrustedForwardPeer peer;
                peer.registration = {"node-1", "machine-1", true, true, {QStringLiteral("project-a")}};
                peer.supportedOptionalCapabilities = QSet<QString>(supported.begin(), supported.end());
                return peer;
            }, 7, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);
    QCOMPARE(session->welcome()->negotiatedCapabilities,
        QSet<QString>(expected.begin(), expected.end()));
    session->revoke();
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
}

void TestForwardHostCapabilities::ingressOnlyNegotiatesAnchorsWithAnInstalledPersister_data()
{
    QTest::addColumn<bool>("installPersister");
    QTest::addColumn<bool>("explicitlyRequestAnchor");
    QTest::newRow("no-persister-no-anchor") << false << false;
    QTest::newRow("host-setting-cannot-pretend-to-install-a-persister") << false << true;
    QTest::newRow("installed-persister-enables-anchor") << true << false;
    QTest::newRow("installed-and-explicit") << true << true;
}

void TestForwardHostCapabilities::ingressOnlyNegotiatesAnchorsWithAnInstalledPersister()
{
    QFETCH(bool, installPersister);
    QFETCH(bool, explicitlyRequestAnchor);
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    if (explicitlyRequestAnchor) QVERIFY(ingress.setSupportedOptionalCapabilities({"alarmRecoveryAnchorV1"}));
    if (installPersister) QVERIFY(ingress.setAlarmAnchorPersister(
        [&](const auto &, const auto &) { ++writes; return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    const auto welcome = *ingress.activeSession(u"node-1")->welcome();
    QCOMPARE(welcome.negotiatedCapabilities.contains("alarmRecoveryAnchorV1"), installPersister);
    QVERIFY(!welcome.negotiatedCapabilities.contains("controlSimulationV1"));
    QVERIFY(!welcome.negotiatedCapabilities.contains("iec61850DataV1"));
    QVERIFY(!welcome.negotiatedCapabilities.contains("iec61850ResourcesV1"));
    const auto snapshot = snapshotFrames();
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    const auto pointAck = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(pointAck.value("messageType"), QJsonValue("DataAck"));
    QCOMPARE(pointAck.value("nextSequence"), QJsonValue("5"));
    client.write(frame(bytes(fw::AlarmRecoveryAnchorCodec::json(anchor(welcome.sessionEpoch, snapshot.digest)))));
    if (installPersister) {
        const auto acknowledgement = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
        QCOMPARE(acknowledgement.value("messageType"), QJsonValue("AlarmRecoveryAnchorAck"));
        QCOMPARE(acknowledgement.value("status"), QJsonValue("locallyPersisted"));
        QCOMPARE(writes.load(), 1);
        QVERIFY(ingress.activeSession(u"node-1"));
    } else {
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
        QCOMPARE(writes.load(), 0);
    }
    ingress.stop();
}

void TestForwardHostCapabilities::ingressRejectsUnnegotiatedAnchorBeforeCallingPersister()
{
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    QVERIFY(ingress.setAlarmAnchorPersister([&](const auto &, const auto &) { ++writes; return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Unknown);
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello(false)));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Connected);
    const auto welcome = *ingress.activeSession(u"node-1")->welcome();
    QVERIFY(!welcome.negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    const auto snapshot = snapshotFrames();
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    client.write(frame(bytes(fw::AlarmRecoveryAnchorCodec::json(anchor(welcome.sessionEpoch, snapshot.digest)))));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
    QCOMPARE(writes.load(), 0);
    QVERIFY(!ingress.activeSession(u"node-1"));
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Disconnected);
    QCOMPARE(ingress.nodeConnection(u"node-1").sessionEpoch, welcome.sessionEpoch);
    QCOMPARE(ingress.nodeConnection(u"node-1").disconnectReason, fw::ForwardSessionCloseReason::ProtocolRejected);
    ingress.stop();
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Unknown);
}

void TestForwardHostCapabilities::ingressPreservesLocalCloseReasons()
{
    using Reason = fw::ForwardSessionCloseReason;
    app::ForwardIngress ingress;
    QVector<app::ForwardNodeConnectionObservation> observed;
    QVERIFY(ingress.setConnectionObserver([&](const QString &project,const QString &revision,const QString &node,const app::ForwardNodeConnectionObservation &o) {
        QCOMPARE(project,QString("project-a"));QCOMPARE(revision,QString("revision-3"));QCOMPARE(node,QString("node-1"));observed.push_back(o);
    }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QVERIFY(!ingress.setConnectionObserver({}));
    quint64 lastEpoch = 0;
    for (const auto reason : {Reason::TransportDisconnected, Reason::ConfigurationChanged,
             Reason::CenterProcessingFailed, Reason::CenterRevoked, Reason::ServiceStopped}) {
        QSslSocket client;
        client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
        client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
        client.write(frame(hello(false)));
        QByteArray received;
        QVERIFY(!takeFrame(&client, &received).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
        auto session = ingress.activeSession(u"node-1");
        const auto epoch = session->welcome()->sessionEpoch;
        QVERIFY(epoch > lastEpoch);
        lastEpoch = epoch;
        QVERIFY(!ingress.nodeConnection(u"node-1").json().contains("disconnectReason"));
        Reason captured = Reason::None;
        connect(session, &fw::ForwardTlsSession::closed, this, [session, &captured] {
            captured = session->closeReason();
            session->revoke();
            QCOMPARE(session->closeReason(), captured);
        });
        if (reason == Reason::TransportDisconnected) client.abort();
        else if (reason == Reason::ServiceStopped) ingress.stop();
        else session->revoke(reason);
        QTRY_COMPARE_WITH_TIMEOUT(captured, reason, 5000);
        QVERIFY(observed.size()>=2);
        QCOMPARE(observed[observed.size()-2].status,app::ForwardNodeConnectionObservation::Status::Connected);
        QCOMPARE(observed.back().status,app::ForwardNodeConnectionObservation::Status::Disconnected);
        QCOMPARE(observed.back().disconnectReason,reason);
        QCOMPARE(observed.back().sessionEpoch,epoch);
        if (reason == Reason::ServiceStopped)
            QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Unknown);
        else {
            QCOMPARE(ingress.nodeConnection(u"node-1").sessionEpoch, epoch);
            QCOMPARE(ingress.nodeConnection(u"node-1").disconnectReason, reason);
        }
    }
}

void TestForwardHostCapabilities::ingressReplacementKeepsNewConnectionEvidence()
{
    app::ForwardIngress ingress;
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QSslSocket first, second;
    for (auto *client : {&first, &second})
        client->setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    first.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(first.isEncrypted(), 5000);
    first.write(frame(hello(false)));
    QByteArray received;
    QVERIFY(!takeFrame(&first, &received).isEmpty());
    auto previous = ingress.activeSession(u"node-1");
    QVERIFY(previous);
    const auto oldEpoch = previous->welcome()->sessionEpoch;
    fw::ForwardSessionCloseReason reason = fw::ForwardSessionCloseReason::None;
    connect(previous, &fw::ForwardTlsSession::closed, this, [previous, &reason] {
        reason = previous->closeReason();
    });
    second.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(second.isEncrypted(), 5000);
    second.write(frame(hello(false)));
    received.clear();
    QVERIFY(!takeFrame(&second, &received).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(reason, fw::ForwardSessionCloseReason::SessionReplaced, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(first.state(), QAbstractSocket::UnconnectedState, 5000);
    const auto current = ingress.nodeConnection(u"node-1");
    QVERIFY(current.sessionEpoch > oldEpoch);
    QCOMPARE(current.status, app::ForwardNodeConnectionObservation::Status::Connected);
    QVERIFY(!current.json().contains("disconnectReason"));
    ingress.stop();
}

void TestForwardHostCapabilities::ingressSupportCanOnlyChangeWhileStopped()
{
    app::ForwardIngress ingress;
    QVERIFY(!ingress.setSupportedOptionalCapabilities({"unknownOptionalV1"}));
    QVERIFY(ingress.setSupportedOptionalCapabilities({"controlSimulationV1"}));
    QVERIFY(ingress.setAlarmAnchorPersister([](const auto &, const auto &) { return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {}, &error), qPrintable(error));
    QVERIFY(!ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(!ingress.setAlarmAnchorPersister({}));
    ingress.stop();
    QVERIFY(ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(ingress.setAlarmAnchorPersister({}));
    QVERIFY2(ingress.start(settings(m_directory.path()), {}, &error), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    QCOMPARE(ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities,
        QSet<QString>{"capabilityNegotiationV1"});
    ingress.stop();
}

void TestForwardHostCapabilities::ingressRejectsCrossThreadSupportChanges()
{
    app::ForwardIngress ingress;
    bool optionalAccepted = true;
    bool persisterAccepted = true;
    std::thread other([&] {
        optionalAccepted = ingress.setSupportedOptionalCapabilities({"controlSimulationV1"});
        persisterAccepted = ingress.setAlarmAnchorPersister([](const auto &, const auto &) { return true; });
    });
    other.join();
    QVERIFY(!optionalAccepted);
    QVERIFY(!persisterAccepted);
    QVERIFY(ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(ingress.setAlarmAnchorPersister({}));
}

QTEST_GUILESS_MAIN(TestForwardHostCapabilities)
#include "test_forward_host_capabilities.moc"
