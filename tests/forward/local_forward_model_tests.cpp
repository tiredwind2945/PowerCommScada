#include "powercommscada/integration/forward/LocalForwardRuntimeModel.h"
#include "powercommscada/integration/forward/LocalRuntimeClient.h"
#include "powercommscada/integration/forward/LocalForwardCoordinator.h"
#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include "powercommscada/app/LocalForwardWorker.h"
#include "infrastructure/repositories/LocalForwardConfigStore.h"
#include "application/LocalForwardConfigBackup.h"
#include "api/localruntimeservice.h"
#include "api/localpointjournal.h"
#include "forwardruntimehost.h"
#include <powercomm/iec104/iec104client.h>
#include <powercomm/iec104/iec104server.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QFile>
#include <QUuid>
#include <QSignalSpy>
#include <QElapsedTimer>
#include <QLocalServer>
#include <QSemaphore>
#include <QThread>
#include <QProcess>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <algorithm>
#include <array>
#include <memory>
#include <vector>

using powercommscada::integration::forward_::buildLocalForwardRuntimeModel;

namespace {
QJsonObject request(PowerComm::ForwardWire::LocalRuntimeConnection &connection, QSignalSpy &responses, QJsonObject body) {
    body["schemaVersion"] = 1; body["instanceId"] = "platform"; body["requestId"] = "request-1";
    responses.clear(); if (!connection.send(body)) return {};
    QElapsedTimer timer; timer.start();
    while (responses.isEmpty() && timer.elapsed() < 5000) QTest::qWait(5);
    return responses.isEmpty() ? QJsonObject{} : responses.takeFirst()[0].toJsonObject();
}
QJsonObject config() {
    return {{"schemaVersion",1},
        {"channels",QJsonArray{QJsonObject{{"id","c1"},{"name","采集"},{"enabled",true},{"protocol","iec104"},
            {"address","127.0.0.1"},{"port",2404},{"commonAddress",1},{"timeZone","UTC"}}}},
        {"points",QJsonArray{QJsonObject{{"id","p1"},{"channelId","c1"},{"name","点一"},{"type","single_point"},
            {"address",1},{"typeId",30},{"enabled",true}}}},
        {"destinations",QJsonArray{QJsonObject{{"id","d1"},{"name","上级"},{"enabled",true},{"protocol","iec104Server"},
            {"address","127.0.0.1"},{"port",2405},{"commonAddress",1},{"timeZone","UTC"}}}},
        {"mappings",QJsonArray{QJsonObject{{"id","m1"},{"pointId","p1"},{"destinationId","d1"},
            {"enabled",true},{"address",10},{"typeId",30}}}}};
}
}

class LocalForwardModelTests final : public QObject {
    Q_OBJECT
private slots:
#ifdef POWERCOMM_APP_IEC104_TYPED_MONITORING_V1
    void typedIec104OutputsPreserveValuesAndQuality() {
        using namespace PowerComm::Iec104;
        QTcpServer a,b;
        QVERIFY(a.listen(QHostAddress::LocalHost,0));QVERIFY(b.listen(QHostAddress::LocalHost,0));
        const auto sourcePort=a.serverPort(),outputPort=b.serverPort();a.close();b.close();
        auto configured=config();
        auto channel=configured["channels"].toArray().first().toObject();channel["port"]=sourcePort;
        auto target=configured["destinations"].toArray().first().toObject();target["port"]=outputPort;target["independentSessions"]=true;
        configured["channels"]=QJsonArray{channel};configured["destinations"]=QJsonArray{target};
        QJsonArray points,mappings;
        const QList<int> types{3,31,11,35,15,37};
        for(int i=0;i<types.size();++i) {
            const auto id=QString("typed-%1").arg(i);
            points.append(QJsonObject{{"id",id},{"channelId","c1"},{"name",id},{"type",i<2?"double_point":i<4?"analog":"counter"},
                {"address",i+1},{"typeId",types[i]}});
            mappings.append(QJsonObject{{"id",QString("map-%1").arg(i)},{"pointId",id},{"destinationId","d1"},
                {"address",i+101},{"typeId",types[i]}});
        }
        configured["points"]=points;configured["mappings"]=mappings;
        auto wrong=mappings[0].toObject();wrong["typeId"]=31;mappings[0]=wrong;configured["mappings"]=mappings;
        QCOMPARE(buildLocalForwardRuntimeModel(configured).error,QStringLiteral("MODEL_FORWARD_OUTPUT_SOURCE_TIME_REQUIRED"));
        wrong["typeId"]=3;mappings[0]=wrong;configured["mappings"]=mappings;
        const auto model=buildLocalForwardRuntimeModel(configured);QVERIFY2(model.ok(),qPrintable(model.error));
        Iec104Server device;device.start("127.0.0.1",sourcePort);QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),5000);
        PowerCommForwarder::ForwardRuntimeHost host;
        const auto loaded=host.load(model.model);QVERIFY2(loaded,qPrintable(loaded.error().message));
        const auto started=host.start();QVERIFY2(started,qPrintable(started.error().message));
        QTRY_COMPARE_WITH_TIMEOUT(device.clientCount(),1,7000);
        Iec104Client receiver;receiver.setAutoReconnect(false);receiver.connectTo("127.0.0.1",outputPort);
        QTRY_VERIFY_WITH_TIMEOUT(receiver.isConnected(),7000);
        QHash<quint32,PointSample> observed;
        connect(&receiver,&Iec104Client::pointSampleReceived,this,[&](const PointSample &sample) {
            if (sample.causeOfTransmission==3) observed[sample.ioa]=sample;
        });
        const QList<qint64> values{0,3,-32768,32767,-2147483648LL,2147483647LL};
        for(int i=0;i<types.size();++i) {
            DataUpdate update;update.ioa=i+1;update.typeId=types[i];update.value=QVariant::fromValue(values[i]);
            update.quality=i<2?0x10:i<4?0x01:0x67;
            update.timestamp.kind=TimestampKind::Cp56Time2a;update.timestamp.date=QDate(2026,11,4);update.timestamp.time=QTime(5,6,7,123);
            QVERIFY(device.requestPointUpdate(update));
        }
        QTRY_COMPARE_WITH_TIMEOUT(observed.size(),6,10000);
        for(int i=0;i<types.size();++i) {
            const auto sample=observed.value(i+101);
            QCOMPARE(int(sample.typeId),types[i]);QCOMPARE(sample.ioa,quint32(i+101));
            const auto value=i<2?qint64(sample.doublePoint):i<4?qint64(sample.measurement):sample.value.toLongLong();
            QCOMPARE(value,values[i]);QCOMPARE(int(sample.quality),i<2?0x10:i<4?0x01:0x67);
            if(types[i]>=30){QCOMPARE(sample.timestamp.date,QDate(2026,11,4));QCOMPARE(sample.timestamp.time,QTime(5,6,7,123));}
        }
        // A separate raw read-only counter interrogation must return a snapshot,
        // not reset it or mix counters into general interrogation.
        QTcpSocket poll;poll.connectToHost(QHostAddress::LocalHost,outputPort);QTRY_COMPARE(poll.state(),QAbstractSocket::ConnectedState);
        poll.write(QByteArray::fromHex("680407000000"));QTRY_VERIFY(poll.bytesAvailable()>=6);
        QCOMPARE(poll.read(6),QByteArray::fromHex("68040b000000"));
        poll.write(QByteArray::fromHex("680e0000000065010600010000000005"));
        QByteArray bytes;QHash<int,QPair<int,quint8>> totals;bool completed=false;quint16 nextResponseSequence=0;
        QElapsedTimer clock;clock.start();
        while(!completed&&clock.elapsed()<5000) {
            QTest::qWait(10);bytes+=poll.readAll();
            while(bytes.size()>=2&&bytes.size()>=2+quint8(bytes[1])) {
                const int length=2+quint8(bytes[1]);const auto frame=bytes.left(length);bytes.remove(0,length);
                if(quint8(frame[2])&1)continue;
                auto ack=QByteArray::fromHex("680401000000");
                const quint16 sequence=(quint16(quint8(frame[3]))<<8|quint8(frame[2]))+2;
                nextResponseSequence=sequence;
                ack[4]=char(sequence);ack[5]=char(sequence>>8);poll.write(ack);
                const int ti=quint8(frame[6]),cot=quint8(frame[8])&63;
                if(ti==101&&cot==10)completed=true;
                if(cot==37&&(ti==15||ti==37)){QVERIFY(frame.size()>=20);totals[quint8(frame[12])]={ti,quint8(frame[19])};}
            }
        }
        QVERIFY(completed);QCOMPARE(totals.size(),2);QCOMPARE(totals.value(105).first,15);
        QCOMPARE(totals.value(106).first,37);QCOMPARE(totals.value(105).second,quint8(0x67));
        QCOMPARE(totals.value(106).second,quint8(0x67));
        auto readOnlyViolation=QByteArray::fromHex("680e0200000065010600010000000085");
        readOnlyViolation[4]=char(nextResponseSequence);readOnlyViolation[5]=char(nextResponseSequence>>8);
        poll.write(readOnlyViolation);
        QTRY_VERIFY_WITH_TIMEOUT(poll.bytesAvailable()>=16,5000);
        const auto rejection=poll.readAll();
        QVERIFY(rejection.contains(QByteArray::fromHex("65014700010000000085")));
        observed.clear();
        DataUpdate changed;changed.ioa=5;changed.typeId=15;changed.value=QVariant::fromValue(values[4]);
        changed.quality=0xe8;QVERIFY(device.requestPointUpdate(changed));
        QTRY_VERIFY_WITH_TIMEOUT(observed.contains(105),5000);
        QCOMPARE(observed.value(105).value.toLongLong(),values[4]);
        QCOMPARE(observed.value(105).quality,quint8(0xe8));
        poll.disconnectFromHost();receiver.disconnect();host.stop();device.stop();
    }
#endif
    void fiveIndependent104OutputsAndDeniedPeer() {
        std::array<QTcpServer,7> probes;for(auto &probe:probes)QVERIFY(probe.listen(QHostAddress::LocalHost,0));
        std::array<quint16,7> ports{};for(size_t i=0;i<probes.size();++i){ports[i]=probes[i].serverPort();probes[i].close();}
        PowerComm::Iec104::Iec104Server device;device.setPointValue(1,1,true,0);device.start("127.0.0.1",ports[0]);QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),5000);
        auto input=config();auto channels=input["channels"].toArray();auto channel=channels[0].toObject();channel["port"]=ports[0];channels[0]=channel;input["channels"]=channels;
        auto points=input["points"].toArray();auto point=points[0].toObject();point["typeId"]=1;points[0]=point;input["points"]=points;
        QJsonArray destinations,mappings;for(int i=0;i<6;++i){destinations.append(QJsonObject{{"id",QString("d%1").arg(i)},{"name",QString("target %1").arg(i)},{"enabled",true},{"protocol","iec104Server"},{"address","127.0.0.1"},{"port",ports[i+1]},{"commonAddress",1},{"timeZone","UTC"},{"allowedClientAddresses",QJsonArray{i==5?"127.0.0.2":"127.0.0.1"}}});mappings.append(QJsonObject{{"id",QString("m%1").arg(i)},{"pointId","p1"},{"destinationId",QString("d%1").arg(i)},{"enabled",true},{"address",1},{"typeId",1}});}input["destinations"]=destinations;input["mappings"]=mappings;
        const auto built=buildLocalForwardRuntimeModel(input);QVERIFY2(built.ok(),qPrintable(built.error));PowerCommForwarder::ForwardRuntimeHost host;const auto loaded=host.load(built.model);QVERIFY2(loaded,qPrintable(loaded.error().message));const auto started=host.start();QVERIFY2(started,qPrintable(started.error().message));QTRY_VERIFY_WITH_TIMEOUT(host.runtime().pointStore()->value({"p1"}).has_value(),7000);
        std::vector<std::unique_ptr<PowerComm::Iec104::Iec104Client>> receivers;std::vector<std::unique_ptr<QSignalSpy>> updates;
        for(int i=0;i<5;++i){receivers.push_back(std::make_unique<PowerComm::Iec104::Iec104Client>());auto &receiver=*receivers.back();receiver.setAutoReconnect(false);updates.push_back(std::make_unique<QSignalSpy>(&receiver,&PowerComm::Iec104::Iec104Client::yxDataReceived));receiver.connectTo("127.0.0.1",ports[i+1]);QTRY_VERIFY_WITH_TIMEOUT(receiver.isConnected(),7000);receiver.sendGeneralInterrogation();QTRY_VERIFY_WITH_TIMEOUT(!updates.back()->isEmpty(),7000);QCOMPARE(updates.back()->last()[0].toUInt(),1u);QCOMPARE(updates.back()->last()[1].toBool(),true);}
        QTcpSocket denied;QSignalSpy disconnected(&denied,&QTcpSocket::disconnected);denied.connectToHost(QHostAddress::LocalHost,ports[6]);QTRY_VERIFY_WITH_TIMEOUT(!disconnected.isEmpty(),7000);QVERIFY(!denied.bytesAvailable());
        for(auto &receiver:receivers)receiver->disconnect();host.stop();device.stop();
    }
    void allowedClientsPersistAndReachRuntimeModel() {
        auto input=config();auto targets=input["destinations"].toArray();auto target=targets[0].toObject();target["allowedClientAddresses"]=QJsonArray{"127.0.0.1"};targets[0]=target;input["destinations"]=targets;
        QTemporaryDir storage;QVERIFY(storage.isValid());QString error;PowerCommForwarder::LocalForwardConfigStore store(storage.path());QVERIFY2(store.open(&error),qPrintable(error));
        const auto saved=store.replace(input,0);QVERIFY2(saved.ok(),qPrintable(saved.error));const auto built=buildLocalForwardRuntimeModel(store.read().snapshot.configuration);QVERIFY2(built.ok(),qPrintable(built.error));
        QCOMPARE(QJsonDocument::fromJson(built.model).object()["schemaVersion"],QJsonValue(7));PowerCommForwarder::ForwardRuntimeHost host;const auto loaded=host.load(built.model,{},true);QVERIFY2(loaded,qPrintable(loaded.error().message));
        bool found=false;for(const auto &channel:host.runtime().project().channels)if(const auto *server=std::get_if<PowerComm::App::Iec104ServerConfig>(&channel.config)){QCOMPARE(server->allowedClientAddresses,QStringList{"127.0.0.1"});found=true;}QVERIFY(found);
    }
    void activationAcceptsResponseAfterNormalStatusTimeout() {
        for (const bool stopping : {false,true}) {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("delayed.sock");
        QSemaphore ready; bool listening=false;
        auto server=std::unique_ptr<QThread>(QThread::create([&] {
            QLocalServer listener; listening=listener.listen(path); ready.release();
            if (!listening || !listener.waitForNewConnection(10000)) return;
            std::unique_ptr<QLocalSocket> socket(listener.nextPendingConnection());
            PowerComm::ForwardWire::LocalRuntimeFrameReader reader;
            QJsonObject message; QElapsedTimer timer; timer.start();
            while (message.isEmpty() && timer.elapsed()<10000) {
                if (!socket->bytesAvailable() && !socket->waitForReadyRead(10000)) return;
                const auto bytes=socket->readAll(); qsizetype pos=0;
                while (pos<bytes.size()) {
                    qsizetype used=0; const auto state=reader.feed(QByteArrayView(bytes).sliced(pos),&used); pos+=used;
                    if (!used || state==PowerComm::ForwardWire::LocalRuntimeFrameReader::Status::Invalid) return;
                    if (state==PowerComm::ForwardWire::LocalRuntimeFrameReader::Status::Ready) { message=reader.take(); break; }
                }
            }
            const QString command=stopping ? "stop" : "activate";
            if (message.value("type")!=command) return;
            QThread::msleep(5500);
            const auto response=PowerComm::ForwardWire::LocalRuntimeFrame::encode({{"schemaVersion",1},{"type","result"},
                {"requestId",message.value("requestId")},{"instanceId","runtime"},{"command",command},{"ok",true},
                {"code","OK"},{"state",stopping?"stopped":"running"},{"generation","1"},{"configSha256",QString(64,'a')},{"error",""}});
            if (socket->write(response)==response.size()) socket->waitForBytesWritten(5000);
        }));
        server->start(); ready.acquire();
        if (!listening) { server->wait(); QSKIP("local socket unavailable"); }
        powercommscada::integration::forward_::LocalRuntimeClient client(path); QString error;
        const auto connected=client.connectToRuntime(&error);
        const auto result=connected ? (stopping?client.stop():client.activate(1,QByteArray(64,'a'))) : powercommscada::integration::forward_::LocalRuntimeClient::Result{};
        server->wait(); QVERIFY2(connected,qPrintable(error)); QVERIFY2(result.ok,qPrintable(result.code)); QCOMPARE(result.state,stopping?QString("stopped"):QString("running"));
        }
    }
    void boundedPointJournalReportsOverflowAndEpochReset() {
        PowerCommForwarder::LocalPointJournal journal; const auto epoch=journal.epoch();
        QVERIFY(journal.read(epoch,0).ok);
        for (int i=0;i<4097;++i) journal.append("p1",QJsonObject{{"value",bool(i%2)}});
        QCOMPARE(journal.dropped(),quint64(1)); QCOMPARE(journal.nextSequence(),quint64(4098));
        QVERIFY(!journal.read(epoch,0).ok);
        const auto first=journal.read(epoch,1); QVERIFY(first.ok); QCOMPARE(first.events.size(),256);
        QCOMPARE(first.events[0].toObject()["sequence"],QJsonValue("2"));
        QCOMPARE(first.events[255].toObject()["sequence"],QJsonValue("257"));
        QCOMPARE(journal.read(epoch,4097).events.size(),0);
        journal.reset(); QVERIFY(journal.epoch()!=epoch); QCOMPARE(journal.nextSequence(),quint64(1));
        QVERIFY(!journal.read(epoch,4097).ok); QVERIFY(journal.read(journal.epoch(),0).ok);
        QCOMPARE(journal.dropped(),quint64(1));
    }
    void parsesPointTablesWithoutPersistingOrSilentlyAcceptingInvalidRows() {
        using namespace powercommscada::integration::forward_;
        LocalForwardPointImportRequest input;
        input.configuration=config(); input.configuration["points"]=QJsonArray{};
        input.configuration["mappings"]=QJsonArray{}; input.channelId="c1"; input.format="csv";
        input.columns={{"id",0},{"name",1},{"address",2},{"typeId",3},{"unit",4}};
        input.content=QStringLiteral("标识,名称,地址,类型,单位\np1,开关,1,1,\np2,电压,1,13,V\n").toUtf8();
        auto result=importLocalForwardPoints(input); QVERIFY2(result.ok(),qPrintable(result.message));
        QCOMPARE(result.count,2); const auto points=result.configuration["points"].toArray();
        QCOMPARE(points.size(),2); QCOMPARE(points[1].toObject()["type"],QJsonValue("analog"));
        QCOMPARE(points[0].toObject()["sourceOrder"],QJsonValue(1));
        QCOMPARE(points[1].toObject()["sourceOrder"],QJsonValue(2));
        input.content=QByteArrayLiteral("id,name,address,type,unit\np1,first,1,1,\np2,second,1,1,\n");
        result=importLocalForwardPoints(input); QVERIFY(!result.ok()); QCOMPARE(result.row,3);
        input.content=QByteArrayLiteral("id,name,address,type,unit\np1,first,1,1\n");
        result=importLocalForwardPoints(input); QVERIFY(!result.ok()); QCOMPARE(result.row,2);
        input.content=QByteArray(2*1024*1024+1,'x');
        QCOMPARE(importLocalForwardPoints(input).code,QString("IMPORT_LIMIT"));
        QFile xlsx(QStringLiteral(LOCAL_POINT_FIXTURES "/automatic-two-sheets.xlsx")); QVERIFY(xlsx.open(QIODevice::ReadOnly));
        input.content=xlsx.readAll(); input.format="xlsx"; input.sheetName=QStringLiteral("遥信");
        input.columns={{"address",0},{"name",1}}; input.generateIds=true; input.defaultTypeId=1;
        result=importLocalForwardPoints(input); QVERIFY2(result.ok(),qPrintable(result.message)); QCOMPARE(result.count,2);
        const auto imported=result.configuration["points"].toArray();
        QCOMPARE(imported[0].toObject()["typeId"],QJsonValue(1));
        QCOMPARE(importLocalForwardPoints(input).configuration,result.configuration);
    }
    void reimportUsesSavedSourceAndManualMerge() {
        using namespace powercommscada::integration::forward_;
        LocalForwardPointImportRequest request;request.reimport=true;request.channelId="c1";request.configuration=config();
        request.configuration["points"]=QJsonArray{};request.configuration["destinations"]=QJsonArray{};request.configuration["mappings"]=QJsonArray{};
        const auto file=[](const QByteArray &bytes){return QJsonObject{{"fileId","file-1"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(bytes.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};};
        request.file=file("pointId,name,typeId,ioa,unit\nA,Voltage,13,1,V\n");
        auto result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.code+":"+result.message+":"+QString::fromUtf8(QJsonDocument(result.reimportReport).toJson())));
        const auto original=result.configuration;const QJsonValue pointId=original["points"].toArray()[0].toObject().value("id");
        QTemporaryDir directory;QString error;PowerCommForwarder::LocalForwardConfigStore store(directory.path());QVERIFY(store.open(&error));QVERIFY(store.replace(original,0).ok());
        request.configuration=store.read().snapshot.configuration;
        request.file=file("pointId,name,typeId,ioa,unit\nA,Source renamed,13,1,V\n");
        result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.code+":"+result.message+":"+QString::fromUtf8(QJsonDocument(result.reimportReport).toJson())));
        QCOMPARE(result.configuration["points"].toArray()[0].toObject()["id"],pointId);QCOMPARE(result.configuration["points"].toArray()[0].toObject()["name"],QJsonValue("Source renamed"));
        auto points=request.configuration["points"].toArray();auto point=points[0].toObject();point["name"]="Manual";point["unit"]="kV";points[0]=point;request.configuration["points"]=points;
        result=importLocalForwardPoints(request);QVERIFY(!result.ok());const auto issues=result.reimportReport["issues"].toArray();QVERIFY(!issues.isEmpty());
        for(const auto &value:issues){const auto issue=value.toObject();if(!issue["resolutionKey"].toString().isEmpty())request.resolutions[issue["resolutionKey"].toString()]="keep_manual";}
        result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.code+":"+result.message+":"+QString::fromUtf8(QJsonDocument(result.reimportReport).toJson())));
        QCOMPARE(result.configuration["points"].toArray()[0].toObject()["name"],QJsonValue("Manual"));QCOMPARE(result.configuration["points"].toArray()[0].toObject()["unit"],QJsonValue("kV"));
        auto channels=original["channels"].toArray();auto channel=channels[0].toObject();channel.remove("pointTable");channels[0]=channel;request.configuration=original;request.configuration["channels"]=channels;request.resolutions={};request.file=file("pointId,name,typeId,ioa,unit\nA,Voltage,13,1,V\n");
        result=importLocalForwardPoints(request);QCOMPARE(result.code,QString("SOURCE_BASELINE_REQUIRED"));const auto key=result.reimportReport["issues"].toArray()[0].toObject()["resolutionKey"].toString();QVERIFY(!key.isEmpty());request.resolutions[key]="keep_manual";
        result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.message));QCOMPARE(result.configuration["points"].toArray()[0].toObject()["id"],pointId);
    }
    void automaticReimportRequiresBoundIdentityReview() {
        using namespace powercommscada::integration::forward_;
        LocalForwardPointImportRequest request;request.reimport=true;request.channelId="c1";request.configuration=config();request.configuration["points"]=QJsonArray{};request.configuration["destinations"]=QJsonArray{};request.configuration["mappings"]=QJsonArray{};
        const auto file=[](const QByteArray &bytes){return QJsonObject{{"fileId","auto-file"},{"autoRecognize",true},{"name","auto.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(bytes.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};};
        request.file=file("name,typeId,ioa\nOld,1,1\nOther,1,2\n");auto result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.message+":"+QString::fromUtf8(QJsonDocument(result.reimportReport).toJson())));request.configuration=result.configuration;
        request.file=file("name,typeId,ioa\nNew,1,1\nOther,1,2\n");result=importLocalForwardPoints(request);QVERIFY(!result.ok());const auto reviews=result.reimportReport["identityReviews"].toArray();QCOMPARE(reviews.size(),1);const auto key=reviews[0].toObject()["resolutionKey"].toString();QVERIFY(key.startsWith("auto-identity."));request.resolutions[key]="use_source";
        result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.message+":"+QString::fromUtf8(QJsonDocument(result.reimportReport).toJson())));QCOMPARE(result.configuration["points"].toArray().size(),2);
        request.file=file("name,typeId,ioa\nOther,1,2\nNew,1,1\n");result=importLocalForwardPoints(request);QVERIFY(!result.ok());bool rejected=false;for(const auto &entry:result.reimportReport["issues"].toArray())rejected|=entry.toObject()["code"]=="AUTO_IDENTITY_SOURCE_CHANGED";QVERIFY(rejected);
        auto channels=request.configuration["channels"].toArray();auto channel=channels[0].toObject();auto table=channel["pointTable"].toObject();auto broken=table["file"].toObject();broken["sha256"]=QString(64,'a');table["file"]=broken;channel["pointTable"]=table;channels[0]=channel;request.configuration["channels"]=channels;QCOMPARE(importLocalForwardPoints(request).code,QString("SOURCE_BASELINE_INVALID"));
    }
    void removedSourceRetainsReferencesWithoutInventingSourceOrder() {
        using namespace powercommscada::integration::forward_;
        LocalForwardPointImportRequest request;request.reimport=true;request.channelId="c1";request.configuration=config();request.configuration["points"]=QJsonArray{};request.configuration["destinations"]=QJsonArray{};request.configuration["mappings"]=QJsonArray{};
        const auto file=[](const QByteArray &bytes){return QJsonObject{{"fileId","explicit"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(bytes.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};};
        request.file=file("pointId,name,typeId,ioa\nA,First,1,1\nB,Second,1,2\n");auto result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.message));request.configuration=result.configuration;QString retainedId;
        for(const auto &entry:result.configuration["points"].toArray())if(entry.toObject()["name"]=="First")retainedId=entry.toObject()["id"].toString();
        request.configuration["destinations"]=config()["destinations"];auto mapping=config()["mappings"].toArray()[0].toObject();mapping["pointId"]=retainedId;request.configuration["mappings"]=QJsonArray{mapping};
        request.file=file("pointId,name,typeId,ioa\nB,Second,1,2\nC,Third,1,3\n");result=importLocalForwardPoints(request);QVERIFY(!result.ok());bool reviewed=false;
        for(const auto &entry:result.reimportReport["issues"].toArray()){const auto issue=entry.toObject();if(issue["code"]=="SOURCE_REMOVED"){request.resolutions[issue["resolutionKey"].toString()]="retain";reviewed=true;}}QVERIFY(reviewed);
        result=importLocalForwardPoints(request);QVERIFY2(result.ok(),qPrintable(result.message+":"+QString::fromUtf8(QJsonDocument(result.reimportReport).toJson())));QCOMPARE(result.count,3);QCOMPARE(result.configuration["mappings"],request.configuration["mappings"]);
        for(const auto &entry:result.configuration["points"].toArray())if(entry.toObject()["id"]==retainedId)QVERIFY(!entry.toObject().contains("sourceOrder"));
    }
    void localDraftDiscoveryAndDiscardAreBoundToReceipt() {
        QTemporaryDir directory;QString error;using Store=PowerCommForwarder::LocalForwardConfigStore;Store store(directory.path());QVERIFY(store.open(&error));
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);const auto saved=store.saveDraft(id,config(),0);QVERIFY(saved.ok());
        const auto listed=store.listDrafts();QVERIFY(listed.ok());QCOMPARE(listed.drafts.size(),1);QVERIFY(listed.drafts[0].candidate.configuration.isEmpty());
        QVERIFY(!store.discardDraft(id,1,saved.draft.candidate.sha256).ok());QVERIFY(!store.discardDraft(id,0,QByteArray(64,'a')).ok());QVERIFY(store.readDraft(id).ok());
        QVERIFY(store.discardDraft(id,0,saved.draft.candidate.sha256).ok());QCOMPARE(store.readDraft(id).error,QString("DRAFT_NOT_FOUND"));
        const auto second=QUuid::createUuid().toString(QUuid::WithoutBraces);QVERIFY(store.saveDraft(second,config(),0).ok());QVERIFY(store.claimDraft(second).ok());QVERIFY(!store.discardDraft(second,0,saved.draft.candidate.sha256).ok());QCOMPARE(store.readDraft(second).draft.state,QString("publishing"));
    }
    void automaticallyParsesOriginalPointTableWithoutPersistingFiles() {
        using namespace powercommscada::integration::forward_;
        LocalForwardPointImportRequest input;input.configuration=config();input.configuration["points"]=QJsonArray{};
        input.configuration["destinations"]=QJsonArray{};input.configuration["mappings"]=QJsonArray{};
        input.channelId="c1";input.autoRecognize=true;input.format="csv";
        input.content=QByteArrayLiteral("name,typeId,ioa\nSwitch,1,1\nVoltage,13,2\n");
        auto parsed=importLocalForwardPoints(input);QVERIFY2(parsed.ok(),qPrintable(parsed.code+":"+parsed.message));
        QCOMPARE(parsed.count,2);const auto first=parsed.configuration["points"].toArray();
        QCOMPARE(first.size(),2);QCOMPARE(importLocalForwardPoints(input).configuration,parsed.configuration);
        for(const auto &value:first){const auto point=value.toObject();QVERIFY(point["id"].toString().startsWith("point-"));QVERIFY(!point.contains("contentBase64"));}
        QHash<QString,int> order;for(const auto &value:first){const auto point=value.toObject();order.insert(point["name"].toString(),point["sourceOrder"].toInt());}
        QCOMPARE(order.value("Switch"),1);QCOMPARE(order.value("Voltage"),2);
        input.content=QByteArrayLiteral("name,typeId,ioa\nZ,1,99\nA,13,2\nM,1,1\n");
        parsed=importLocalForwardPoints(input);QVERIFY2(parsed.ok(),qPrintable(parsed.message));
        QHash<QString,int> scrambled;for(const auto &value:parsed.configuration["points"].toArray()){const auto point=value.toObject();scrambled.insert(point["name"].toString(),point["sourceOrder"].toInt());}
        QCOMPARE(scrambled.value("Z"),1);QCOMPARE(scrambled.value("A"),2);QCOMPARE(scrambled.value("M"),3);
        QFile workbook(QStringLiteral(LOCAL_POINT_FIXTURES "/automatic-two-sheets.xlsx"));QVERIFY(workbook.open(QIODevice::ReadOnly));
        input.content=workbook.readAll();input.format="xlsx";
        parsed=importLocalForwardPoints(input);QVERIFY2(parsed.ok(),qPrintable(parsed.code+":"+parsed.message));
        QCOMPARE(parsed.count,4);
        QHash<QString,QSet<int>> sheetOrders;QHash<QString,int> sheetIndices;
        for(const auto &value:parsed.configuration["points"].toArray()) {const auto point=value.toObject();const auto sheet=point["sourceSheet"].toString();sheetOrders[sheet].insert(point["sourceOrder"].toInt());sheetIndices.insert(sheet,point["sourceSheetOrder"].toInt());}
        QCOMPARE(sheetOrders.size(),2);QCOMPARE(sheetOrders.value(QStringLiteral("遥信")),(QSet<int>{1,2}));QCOMPARE(sheetOrders.value(QStringLiteral("遥测")),(QSet<int>{1,2}));QVERIFY(sheetIndices.value(QStringLiteral("遥信"))!=sheetIndices.value(QStringLiteral("遥测")));
        QVERIFY(PowerCommForwarder::LocalForwardConfigStore::validate(parsed.configuration).ok());
        input.columns={{"name",0}};QVERIFY(!importLocalForwardPoints(input).ok());
        input.columns={};input.format="csv";input.content=QByteArrayLiteral("name,typeId\nFirst,1\nSecond,1\nThird,1\n");
        input.ioaStart=100;input.dataEndRow=3;
        parsed=importLocalForwardPoints(input);QVERIFY2(parsed.ok(),qPrintable(parsed.code+":"+parsed.message));
        QCOMPARE(parsed.count,2);
        const auto limited=parsed.configuration["points"].toArray();
        QSet<int> addresses;for(const auto &value:limited)addresses.insert(value.toObject()["address"].toInt());
        QCOMPARE(addresses,(QSet<int>{100,101}));
        input.dataEndRow=1;QVERIFY(!importLocalForwardPoints(input).ok());
        input.dataEndRow=0;input.ioaStart=0;QVERIFY(!importLocalForwardPoints(input).ok());
    }
    void sourceOrderIsPreservedAndValidated() {
        auto input=config();auto points=input["points"].toArray();auto first=points[0].toObject();first["sourceOrder"]=2;first["sourceSheet"]="yx";first["sourceSheetOrder"]=1;points[0]=first;
        auto second=first;second["id"]="p2";second["name"]="second";second["address"]=2;second["sourceOrder"]=1;points.append(second);input["points"]=points;
        QTemporaryDir dir;QVERIFY(dir.isValid());QString error;PowerCommForwarder::LocalForwardConfigStore store(dir.path());QVERIFY2(store.open(&error),qPrintable(error));
        const auto saved=store.replace(input,0);QVERIFY2(saved.ok(),qPrintable(saved.error));const auto read=store.read();QVERIFY(read.ok());
        const auto stored=read.snapshot.configuration["points"].toArray();QCOMPARE(stored[0].toObject()["sourceOrder"],QJsonValue(2));QCOMPARE(stored[1].toObject()["sourceOrder"],QJsonValue(1));
        QVERIFY(buildLocalForwardRuntimeModel(read.snapshot.configuration).ok());
        second["sourceOrder"]=2;points[1]=second;input["points"]=points;QVERIFY(!PowerCommForwarder::LocalForwardConfigStore::validate(input).ok());
        second["sourceOrder"]=0;points[1]=second;input["points"]=points;QVERIFY(!PowerCommForwarder::LocalForwardConfigStore::validate(input).ok());
    }
    void buildsModelAcceptedByRuntime() {
        const auto built = buildLocalForwardRuntimeModel(config()); QVERIFY2(built.ok(), qPrintable(built.error));
        const auto model = QJsonDocument::fromJson(built.model).object();
        QCOMPARE(model.value("channelFailurePolicy").toInt(), 1);
        QCOMPARE(model.value("channels").toArray().size(),2);
        QCOMPARE(model.value("bindings").toArray().size(),2);
        PowerCommForwarder::ForwardRuntimeHost host;
        const auto loaded = host.load(built.model, {}, true);
        QVERIFY2(loaded, qPrintable(loaded.error().message));
    }
    void reconnectIntervalDefaultsToTwentySecondsAndHonorsExplicitValue() {
        for (const int interval : {-1, 1300}) {
            auto input=config(); auto channels=input["channels"].toArray(); auto source=channels[0].toObject();
            if (interval>=0) source["reconnectIntervalMs"]=interval;
            channels[0]=source; input["channels"]=channels;
            const auto built=buildLocalForwardRuntimeModel(input); QVERIFY2(built.ok(),qPrintable(built.error));
            PowerCommForwarder::ForwardRuntimeHost host; const auto loaded=host.load(built.model,{},true);
            QVERIFY2(loaded,qPrintable(loaded.error().message));
            const auto &model=host.runtime().project();
            auto it=std::find_if(model.channels.cbegin(),model.channels.cend(),[](const auto &c){return c.id.value=="c1";});
            QVERIFY(it!=model.channels.cend());
            const auto *client=std::get_if<PowerComm::App::Iec104ClientConfig>(&it->config);
            QVERIFY(client); QVERIFY(client->autoReconnect); QCOMPARE(client->reconnectIntervalMs,interval<0?20000:interval);
        }
    }
    void rejectsUnsupportedAndMismatchedTypes() {
        auto input = config(); auto points = input.value("points").toArray(); auto point = points[0].toObject();
        point["scale"] = 2; points[0] = point; input["points"] = points;
        QVERIFY(!buildLocalForwardRuntimeModel(input).ok());
        input = config(); points = input.value("points").toArray(); point = points[0].toObject();
        point["typeId"] = 36; points[0] = point; input["points"] = points;
        QVERIFY(!buildLocalForwardRuntimeModel(input).ok());
        input = config(); auto channels = input.value("channels").toArray(); auto channel = channels[0].toObject();
        channel["protocol"] = "modbus-tcp"; channels[0] = channel; input["channels"] = channels;
        QVERIFY(!buildLocalForwardRuntimeModel(input).ok());
        input = config(); auto mappings = input.value("mappings").toArray(); auto mapping = mappings[0].toObject();
        mapping["type"] = "ignored"; mappings[0] = mapping; input["mappings"] = mappings;
        QVERIFY(!buildLocalForwardRuntimeModel(input).ok());
    }
    void supportsModbusAndUdpTargetsWithoutDiscardingFields() {
        for (const auto &protocol : {QString("modbusTcpServer"),QString("udpSender")}) {
            auto input = config(); auto destinations = input["destinations"].toArray(); auto destination = destinations[0].toObject();
            destination["protocol"] = protocol; destination["qualityLossPolicy"] = "allowWithDiagnostic";
            destination.remove("commonAddress"); destination.remove("timeZone"); destinations[0] = destination; input["destinations"] = destinations;
            auto mappings = input["mappings"].toArray(); auto mapping = mappings[0].toObject(); mapping.remove("typeId");
            if (protocol == "modbusTcpServer") { mapping["table"] = "discreteInput"; mapping["valueEncoding"] = "boolean"; }
            else { mapping.remove("address"); mapping["key"] = "point-a"; }
            mappings[0] = mapping; input["mappings"] = mappings;
            const auto built = buildLocalForwardRuntimeModel(input); QVERIFY2(built.ok(),qPrintable(built.error));
            PowerCommForwarder::ForwardRuntimeHost host; const auto loaded = host.load(built.model, {}, true);
            QVERIFY2(loaded,qPrintable(loaded.error().message));
            if (protocol == "modbusTcpServer") mapping["wordOrder"] = "unknown";
            else mapping["monitorIndex"] = 1;
            mappings[0] = mapping; input["mappings"] = mappings;
            QVERIFY(!buildLocalForwardRuntimeModel(input).ok());
        }
    }
    void buildsFiftyThousandPointModel() {
        auto input = config(); input["destinations"] = QJsonArray{}; input["mappings"] = QJsonArray{};
        QJsonArray points;
        for (int i=0;i<50000;++i) points.append(QJsonObject{{"id",QString("p%1").arg(i,5,10,QLatin1Char('0'))},
            {"channelId","c1"},{"name",QString("点%1").arg(i)},{"type","single_point"},{"address",i+1},{"typeId",1}});
        input["points"] = points; QElapsedTimer timer; timer.start();
        const auto built = buildLocalForwardRuntimeModel(input); QVERIFY2(built.ok(),qPrintable(built.error));
        qInfo("50000-point runtime model: bytes=%lld build=%lldms",built.model.size(),timer.elapsed());
        const auto parsed = QJsonDocument::fromJson(built.model).object();
        QCOMPARE(parsed.value("bindings").toArray().size(),50000);
    }
    void buildsFiftyThousandMappedPoints() {
        auto input = config(); QJsonArray points, mappings;
        for (int i=0;i<50000;++i) {
            const auto id=QString("p%1").arg(i,5,10,QLatin1Char('0'));
            points.append(QJsonObject{{"id",id},{"channelId","c1"},{"name",id},
                {"type","single_point"},{"address",i+1},{"typeId",1}});
            mappings.append(QJsonObject{{"id",QString("m%1").arg(i,5,10,QLatin1Char('0'))},
                {"pointId",id},{"destinationId","d1"},{"enabled",true},{"address",i+1},{"typeId",1}});
        }
        input["points"]=points; input["mappings"]=mappings;
        QElapsedTimer timer; timer.start();
        const auto built=buildLocalForwardRuntimeModel(input);
        QVERIFY2(built.ok(),qPrintable(built.error));
        qInfo("50000 points and mappings: bytes=%lld build=%lldms",built.model.size(),timer.elapsed());
        QCOMPARE(QJsonDocument::fromJson(built.model).object().value("bindings").toArray().size(),100000);
    }
    void localRuntimeAcceptsOnlyValidatedPreparedModel() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QString error;
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        PowerCommForwarder::LocalRuntimeService service;
        if (!service.listen(dir.filePath("runtime.sock"),&error)) QSKIP(qPrintable(QString("local socket unavailable: ")+error));
        auto *socket = new QLocalSocket; socket->connectToServer(dir.filePath("runtime.sock"));
        QTRY_COMPARE_WITH_TIMEOUT(socket->state(),QLocalSocket::ConnectedState,3000);
        PowerComm::ForwardWire::LocalRuntimeConnection connection(socket);
        QSignalSpy responses(&connection,&PowerComm::ForwardWire::LocalRuntimeConnection::message);
        auto result = request(connection,responses,{{"type","status"}});
        QCOMPARE(result.value("state"),QJsonValue("stopped")); QCOMPARE(result.value("generation"),QJsonValue("0"));
        QTcpServer sourceProbe, targetProbe;
        QVERIFY(sourceProbe.listen(QHostAddress::LocalHost,0)); QVERIFY(targetProbe.listen(QHostAddress::LocalHost,0));
        const auto sourcePort = sourceProbe.serverPort(), targetPort = targetProbe.serverPort();
        sourceProbe.close();targetProbe.close();
        PowerComm::Iec104::Iec104Server device;
        device.setPointValue(1,1,true,0);
        device.start("127.0.0.1",sourcePort);
        QTRY_VERIFY(device.isRunning());
        auto testConfig = config(); auto channels = testConfig["channels"].toArray(); auto channel = channels[0].toObject();
        channel["port"] = sourcePort; channels[0] = channel; testConfig["channels"] = channels;
        auto configuredPoints=testConfig["points"].toArray();auto configuredPoint=configuredPoints[0].toObject();
        configuredPoint["typeId"]=1;configuredPoints[0]=configuredPoint;testConfig["points"]=configuredPoints;
        auto destinations = testConfig["destinations"].toArray(); auto destination = destinations[0].toObject();
        destination["port"] = targetPort; destinations[0] = destination; testConfig["destinations"] = destinations;
        const auto built = buildLocalForwardRuntimeModel(testConfig); QVERIFY2(built.ok(),qPrintable(built.error));
        const auto hash = QCryptographicHash::hash(built.model,QCryptographicHash::Sha256).toHex();
        const auto configHash = QByteArray(64,'a');
        result = request(connection,responses,{{"type","prepareBegin"},{"transferId","transfer-1"},{"generation","1"},
            {"configSha256",QString::fromLatin1(configHash)},{"modelSha256",QString::fromLatin1(hash)},{"totalBytes",built.model.size()}});
        QVERIFY(result.value("ok").toBool());
        result = request(connection,responses,{{"type","prepareChunk"},{"transferId","transfer-1"},{"offset",0},
            {"data",QString::fromLatin1(built.model.toBase64())}});
        QVERIFY(result.value("ok").toBool());
        result = request(connection,responses,{{"type","prepareEnd"},{"transferId","transfer-1"}}); QVERIFY(result.value("ok").toBool());
        result = request(connection,responses,{{"type","activate"},{"generation","1"},{"configSha256",QString(64,'b')}});
        QVERIFY(!result.value("ok").toBool()); QCOMPARE(result.value("code"),QJsonValue("ACTIVATION_CONFLICT"));
        result = request(connection,responses,{{"type","activate"},{"generation","1"},{"configSha256",QString::fromLatin1(configHash)}});
        QVERIFY2(result.value("ok").toBool(),qPrintable(QString::fromUtf8(QJsonDocument(result).toJson())));
        QCOMPARE(result.value("generation"),QJsonValue("1"));
        const auto binding=QStringLiteral("local-input-")+QString::fromLatin1(
            QCryptographicHash::hash("p1",QCryptographicHash::Sha256).toHex().left(40));
        QJsonObject proof{{"type","controlPreflight"},{"generation","1"},{"configSha256",QString::fromLatin1(configHash)},
            {"channelId","c1"},{"pointId","p1"},{"bindingId",binding},{"commonAddress",1}};
        auto wrong=proof;wrong["generation"]="2";
        QCOMPARE(request(connection,responses,wrong)["code"],QJsonValue("CONTROL_REVISION_CHANGED"));
        QTRY_COMPARE_WITH_TIMEOUT(request(connection,responses,proof)["code"],QJsonValue("CONTROL_CONTEXT_VERIFIED"),7000);
        const auto status=request(connection,responses,proof)["controlContext"].toObject();
        QCOMPARE(status["executionSupported"],QJsonValue(false));
        QCOMPARE(status["bindingId"],QJsonValue(binding));
        QVERIFY(!status["channelGeneration"].toString().isEmpty());
        QCOMPARE(status["observationGeneration"],status["channelGeneration"]);
        wrong=proof;wrong["bindingId"]="wrong";
        QCOMPARE(request(connection,responses,wrong)["code"],QJsonValue("CONTROL_BINDING_CHANGED"));
        connection.close();
        // The public blocking client belongs to a different thread from the
        // server. This exercises its correlation and shape checks on the wire.
        using Client=powercommscada::integration::forward_::LocalRuntimeClient;
        Client::Result observed,mismatch,stopped;
        auto owner=std::unique_ptr<QThread>(QThread::create([&]{
            Client client(dir.filePath("runtime.sock"));QString socketError;
            if(!client.connectToRuntime(&socketError))return;
            observed=client.readControlPreflight(1,configHash,u"c1",u"p1",binding,1);
            mismatch=client.readControlPreflight(2,configHash,u"c1",u"p1",binding,1);
            stopped=client.stop();
        }));
        owner->start();
        QElapsedTimer completed;completed.start();
        while(!owner->isFinished()&&completed.elapsed()<5000)QTest::qWait(5);
        if(!owner->isFinished())service.shutdown();
        owner->wait();
        QVERIFY2(observed.ok,qPrintable(observed.code));
        QCOMPARE(observed.controlContext["executionSupported"],QJsonValue(false));
        QCOMPARE(observed.controlContext["channelGeneration"],observed.controlContext["observationGeneration"]);
        QVERIFY(!mismatch.ok&&!mismatch.unknown);
        QCOMPARE(mismatch.code,QStringLiteral("CONTROL_REVISION_CHANGED"));
        QVERIFY2(stopped.ok,qPrintable(stopped.code));
        service.shutdown();
    }
    void forwardProcessKeepsConfigurationEphemeralWithPersistentSoeCursor() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto path = dir.filePath("runtime.sock");
        for (int attempt = 0; attempt < 2; ++attempt) {
            QProcess process; process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path});
            QVERIFY(process.waitForStarted(5000));
            auto *socket = new QLocalSocket; QElapsedTimer timer; timer.start();
            while (socket->state() != QLocalSocket::ConnectedState && timer.elapsed() < 5000 && process.state() != QProcess::NotRunning) {
                socket->abort(); socket->connectToServer(path); socket->waitForConnected(50); QTest::qWait(20);
            }
            if (process.state() == QProcess::NotRunning && socket->state() != QLocalSocket::ConnectedState) {
                delete socket;
                QSKIP(qPrintable(QString("local process socket unavailable: ")+QString::fromUtf8(process.readAllStandardError())));
            }
            QCOMPARE(socket->state(),QLocalSocket::ConnectedState);
            PowerComm::ForwardWire::LocalRuntimeConnection connection(socket);
            QSignalSpy responses(&connection,&PowerComm::ForwardWire::LocalRuntimeConnection::message);
            const auto status = request(connection,responses,{{"type","status"}});
            QVERIFY(status.value("ok").toBool()); QCOMPARE(status.value("generation"),QJsonValue("0"));
            if (attempt == 0) {
                auto idle = config(); auto channels = idle["channels"].toArray(); auto channel = channels[0].toObject();
                channel["enabled"] = false; channels[0] = channel; idle["channels"] = channels;
                auto destinations = idle["destinations"].toArray(); auto destination = destinations[0].toObject();
                destination["enabled"] = false; destinations[0] = destination; idle["destinations"] = destinations;
                const auto model = buildLocalForwardRuntimeModel(idle); QVERIFY2(model.ok(),qPrintable(model.error));
                const auto modelHash = QCryptographicHash::hash(model.model,QCryptographicHash::Sha256).toHex();
                const QString configHash(64,'a');
                auto reply = request(connection,responses,{{"type","prepareBegin"},{"transferId","empty"},{"generation","1"},
                    {"configSha256",configHash},{"modelSha256",QString::fromLatin1(modelHash)},{"totalBytes",model.model.size()}});
                QVERIFY(reply.value("ok").toBool());
                reply = request(connection,responses,{{"type","prepareChunk"},{"transferId","empty"},{"offset",0},{"data",QString::fromLatin1(model.model.toBase64())}});
                QVERIFY(reply.value("ok").toBool());
                reply = request(connection,responses,{{"type","prepareEnd"},{"transferId","empty"}}); QVERIFY(reply.value("ok").toBool());
                reply = request(connection,responses,{{"type","activate"},{"generation","1"},{"configSha256",configHash}});
                QVERIFY(reply.value("ok").toBool()); QCOMPARE(reply.value("generation"),QJsonValue("1"));
            }
            connection.close(); process.kill(); QVERIFY(process.waitForFinished(5000));
        }
        const auto files = QDir(dir.path()).entryList(QDir::Files|QDir::System|QDir::NoDotAndDotDot);
        QVERIFY(files.contains("runtime.sock.soe.sqlite"));
        for (const auto &name : files)
            QVERIFY2(name=="runtime.sock.soe.sqlite" || (!name.endsWith(".db") && !name.endsWith(".sqlite")),qPrintable(name));
    }
    void platformClientCommunicatesWithSeparateRuntimeProcess() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto path = dir.filePath("runtime.sock"); QProcess process;
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path) || process.state() == QProcess::NotRunning,5000);
        if (process.state() == QProcess::NotRunning)
            QSKIP(qPrintable(QString("local process socket unavailable: ")+QString::fromUtf8(process.readAllStandardError())));
        powercommscada::integration::forward_::LocalRuntimeClient client(path); QString error;
        QVERIFY2(client.connectToRuntime(&error),qPrintable(error));
        auto result = client.status(); QVERIFY(result.ok); QCOMPARE(result.generation,0);
        QVERIFY(!result.soeEpoch.isEmpty()); QCOMPARE(result.soeFirst,quint64(1)); QCOMPARE(result.soeNext,quint64(1));
        const auto emptyEvents=client.readSoe(result.soeEpoch,0); QVERIFY(emptyEvents.ok); QVERIFY(emptyEvents.points.isEmpty());
        QCOMPARE(client.readSoe("old-epoch",0).code,QString("RESYNC_REQUIRED"));
        result=client.readPoints({"p1"}); QVERIFY(result.ok); QCOMPARE(result.points.size(),1);
        QCOMPARE(result.points[0].toObject()["current"],QJsonValue(QJsonValue::Null));
        QVERIFY(!client.readPoints({"p1","p1"}).ok);
        auto idle = config(); auto channels = idle["channels"].toArray(); auto channel = channels[0].toObject();
        channel["enabled"] = false; channels[0] = channel; idle["channels"] = channels;
        auto destinations = idle["destinations"].toArray(); auto destination = destinations[0].toObject();
        destination["enabled"] = false; destinations[0] = destination; idle["destinations"] = destinations;
        const auto model = buildLocalForwardRuntimeModel(idle); QVERIFY2(model.ok(),qPrintable(model.error));
        const QByteArray hash(64,'a'); result = client.prepare(1,hash,model.model); QVERIFY2(result.ok,qPrintable(result.code));
        result = client.activate(1,hash); QVERIFY2(result.ok,qPrintable(result.code)); QCOMPARE(result.generation,1);
        process.kill(); QVERIFY(process.waitForFinished(5000));
        result = client.status(); QVERIFY(!result.ok); QVERIFY(result.unknown);
    }
    void interruptedDraftNeverRedispatches() {
        using Coordinator=powercommscada::integration::forward_::LocalForwardCoordinator;
        QTemporaryDir dir; QString error; PowerCommForwarder::LocalForwardConfigStore store(dir.path());
        QVERIFY(store.open(&error)); const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(store.saveDraft(id,config(),0).ok()); QVERIFY(store.claimDraft(id).ok());
        Coordinator coordinator(store,dir.filePath("absent.sock"));
        const auto result=coordinator.publishDraft(id);
        QCOMPARE(result.status,Coordinator::Status::Unknown); QCOMPARE(result.code,QString("PUBLICATION_UNKNOWN"));
        QCOMPARE(store.read().snapshot.generation,0);
    }
    void coordinatorCommitsAndReconcilesSeparateRuntime() {
        using Coordinator = powercommscada::integration::forward_::LocalForwardCoordinator;
        QTemporaryDir dir, data; QVERIFY(dir.isValid()); QVERIFY(data.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        QTcpServer source, target; if (!source.listen(QHostAddress::LocalHost,0)) QSKIP("loopback unavailable");
        QVERIFY(target.listen(QHostAddress::LocalHost,0)); const auto targetPort = target.serverPort(); target.close();
        const auto path = dir.filePath("runtime.sock"); QProcess process;
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path) || process.state() == QProcess::NotRunning,5000);
        if (process.state() == QProcess::NotRunning) QSKIP(qPrintable(QString::fromUtf8(process.readAllStandardError())));
        QString error; PowerCommForwarder::LocalForwardConfigStore store(data.path()); QVERIFY2(store.open(&error),qPrintable(error));
        Coordinator coordinator(store,path); auto result = coordinator.reconcile(); QCOMPARE(result.status,Coordinator::Status::Ok);
        auto input = config(); auto channels = input["channels"].toArray(); auto channel = channels[0].toObject();
        channel["port"] = source.serverPort(); channels[0] = channel; input["channels"] = channels;
        auto destinations = input["destinations"].toArray(); auto destination = destinations[0].toObject();
        destination["port"] = targetPort; destinations[0] = destination; input["destinations"] = destinations;
        const auto draftId=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(store.saveDraft(draftId,input,0).ok());
        QCOMPARE(coordinator.inspect().saved.generation,0);
        result = coordinator.publishDraft(draftId); QVERIFY2(result.status == Coordinator::Status::Ok,qPrintable(result.code));
        QVERIFY(result.configurationSaved); QCOMPARE(result.saved.generation,1);
        QCOMPARE(store.readDraft(draftId).draft.publishedGeneration,1);
        const auto repeated=coordinator.publishDraft(draftId);
        QCOMPARE(repeated.saved.generation,1); QCOMPARE(repeated.status,Coordinator::Status::Ok);
        result = coordinator.saveAndApply(input,1); QCOMPARE(result.status,Coordinator::Status::Ok);
        QCOMPARE(result.code,QString("UNCHANGED")); QCOMPARE(store.read().snapshot.generation,1);
        channel["name"] = "changed"; channels[0] = channel; input["channels"] = channels;
        result = coordinator.saveAndApply(input,1); QVERIFY2(result.status == Coordinator::Status::Ok,qPrintable(result.code));
        QCOMPARE(result.saved.generation,2);
        const QString name = QUuid::createUuid().toString(); auto injector = QSqlDatabase::addDatabase("QSQLITE",name);
        injector.setDatabaseName(data.filePath("forward-config.sqlite")); QVERIFY(injector.open());
        { QSqlQuery q(injector); QVERIFY(q.exec("CREATE TRIGGER fail_update BEFORE INSERT ON points BEGIN SELECT RAISE(FAIL,'injected'); END")); }
        channel["name"] = "failure"; channels[0] = channel; input["channels"] = channels;
        result = coordinator.saveAndApply(input,2); QCOMPARE(result.status,Coordinator::Status::StorageError);
        QCOMPARE(store.read().snapshot.generation,2); QCOMPARE(result.saved.generation,2);
        injector.close(); injector = {}; QSqlDatabase::removeDatabase(name);
        process.kill(); QVERIFY(process.waitForFinished(5000));
        result = coordinator.reconcile(); QCOMPARE(result.status,Coordinator::Status::Unknown);
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QElapsedTimer deadline; deadline.start();
        do { QTest::qWait(50); result = coordinator.reconcile(); }
        while (result.status == Coordinator::Status::Unknown && deadline.elapsed() < 5000);
        QVERIFY2(result.status == Coordinator::Status::Ok,qPrintable(result.code));
        QCOMPARE(result.saved.generation,2); process.kill(); QVERIFY(process.waitForFinished(5000));
    }
    void coordinatorRestartsForwardAndReacquiresFromDevice() {
        using Coordinator = powercommscada::integration::forward_::LocalForwardCoordinator;
        QTemporaryDir dir, data; QVERIFY(dir.isValid()); QVERIFY(data.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        QTcpServer sourceProbe, targetProbe, silentSource; if (!sourceProbe.listen(QHostAddress::LocalHost,0)) QSKIP("loopback unavailable");
        QVERIFY(targetProbe.listen(QHostAddress::LocalHost,0)); const auto sourcePort=sourceProbe.serverPort(), targetPort=targetProbe.serverPort();
        QVERIFY(silentSource.listen(QHostAddress::LocalHost,0));
        sourceProbe.close(); targetProbe.close();
        PowerComm::Iec104::Iec104Server device; device.setPointValue(1,1,false,0); device.start("127.0.0.1",sourcePort);
        QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),5000);
        const auto path=dir.filePath("runtime.sock"); QProcess process;
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path) || process.state() == QProcess::NotRunning,5000);
        if (process.state() == QProcess::NotRunning) QSKIP(qPrintable(QString::fromUtf8(process.readAllStandardError())));
        QString error; PowerCommForwarder::LocalForwardConfigStore store(data.path()); QVERIFY2(store.open(&error),qPrintable(error));
        Coordinator coordinator(store,path); auto input=config(); auto channels=input["channels"].toArray(); auto channel=channels[0].toObject();
        channel["port"]=sourcePort; channels[0]=channel;
        auto silent=channel; silent["id"]="c2"; silent["port"]=silentSource.serverPort(); channels.append(silent); input["channels"]=channels;
        auto points=input["points"].toArray(); auto point=points[0].toObject(); point["typeId"]=1; points[0]=point;
        auto missing=point; missing["id"]="p2"; missing["channelId"]="c2"; points.append(missing); input["points"]=points;
        auto destinations=input["destinations"].toArray(); auto destination=destinations[0].toObject(); destination["port"]=targetPort;
        destinations[0]=destination; input["destinations"]=destinations;
        auto mappings=input["mappings"].toArray(); auto mapping=mappings[0].toObject(); mapping["typeId"]=1; mappings[0]=mapping; input["mappings"]=mappings;
        auto result=coordinator.saveAndApply(input,0); QVERIFY2(result.status==Coordinator::Status::Ok,qPrintable(result.code));
        PowerComm::Iec104::Iec104Client receiver; receiver.setAutoReconnect(true); receiver.setReconnectIntervalMs(100);
        QSignalSpy updates(&receiver,&PowerComm::Iec104::Iec104Client::yxDataReceived);
        receiver.connectTo("127.0.0.1",targetPort); QTRY_VERIFY_WITH_TIMEOUT(receiver.isConnected(),7000);
        receiver.sendGeneralInterrogation(); QTRY_VERIFY_WITH_TIMEOUT(!updates.isEmpty(),7000);
        QCOMPARE(updates.last()[0].toUInt(),10u); QCOMPARE(updates.last()[1].toBool(),false);
        auto read=coordinator.readPoints(result.saved,{"p1","p2"});
        QVERIFY2(read.status.status==Coordinator::Status::Ok,qPrintable(read.status.code));
        QCOMPARE(read.points[0].toObject()["current"].toObject()["value"],QJsonValue(false));
        QCOMPARE(read.points[1].toObject()["current"],QJsonValue(QJsonValue::Null));
        const auto streamEpoch=read.streamEpoch; const auto cursor=read.nextSequence-1;
        updates.clear(); device.setPointValue(1,1,true,0,0,true);
        QTRY_VERIFY_WITH_TIMEOUT(!updates.isEmpty(),7000); QCOMPARE(updates.last()[1].toBool(),true);
        device.setPointValue(1,1,false,0,0,true); QTRY_VERIFY_WITH_TIMEOUT(updates.size()>=2,7000);
        device.setPointValue(1,1,true,0,0,true); QTRY_VERIFY_WITH_TIMEOUT(updates.size()>=3,7000);
        const auto changes=coordinator.readChanges(result.saved,streamEpoch,cursor);
        QVERIFY2(changes.status.status==Coordinator::Status::Ok,qPrintable(changes.status.code));
        QCOMPARE(changes.points.size(),3);
        QCOMPARE(changes.points[0].toObject()["current"].toObject()["value"],QJsonValue(true));
        QCOMPARE(changes.points[1].toObject()["current"].toObject()["value"],QJsonValue(false));
        QCOMPARE(changes.points[2].toObject()["current"].toObject()["value"],QJsonValue(true));
        read=coordinator.readPoints(result.saved,{"p1"});
        QVERIFY(read.status.status==Coordinator::Status::Ok);
        QCOMPARE(read.points[0].toObject()["current"].toObject()["value"],QJsonValue(true));
        process.kill(); QVERIFY(process.waitForFinished(5000)); QTRY_VERIFY_WITH_TIMEOUT(!receiver.isConnected(),5000);
        read=coordinator.readPoints(result.saved,{"p1"}); QVERIFY(read.points.isEmpty());
        result=coordinator.reconcile(); QCOMPARE(result.status,Coordinator::Status::Unknown);
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QElapsedTimer deadline; deadline.start();
        do { QTest::qWait(50); result=coordinator.reconcile(); }
        while (result.status==Coordinator::Status::Unknown && deadline.elapsed()<5000);
        QVERIFY2(result.status==Coordinator::Status::Ok,qPrintable(result.code)); QCOMPARE(result.saved.generation,1);
        QTRY_VERIFY_WITH_TIMEOUT(receiver.isConnected(),7000); updates.clear();
        receiver.sendGeneralInterrogation(); QTRY_VERIFY_WITH_TIMEOUT(!updates.isEmpty(),7000);
        QCOMPARE(updates.last()[0].toUInt(),10u); QCOMPARE(updates.last()[1].toBool(),true);
        receiver.disconnect(); process.kill(); QVERIFY(process.waitForFinished(5000)); device.stop();
    }
    void occupiedPortReportsSavedButNotRunning() {
        using Coordinator = powercommscada::integration::forward_::LocalForwardCoordinator;
        QTemporaryDir dir, data; QVERIFY(dir.isValid()); QVERIFY(data.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        QTcpServer source, occupied; if (!source.listen(QHostAddress::LocalHost,0)) QSKIP("loopback unavailable");
        QVERIFY(occupied.listen(QHostAddress::LocalHost,0));
        const auto path=dir.filePath("runtime.sock"); QProcess process;
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path) || process.state() == QProcess::NotRunning,5000);
        if (process.state() == QProcess::NotRunning) QSKIP(qPrintable(QString::fromUtf8(process.readAllStandardError())));
        QString error; PowerCommForwarder::LocalForwardConfigStore store(data.path()); QVERIFY2(store.open(&error),qPrintable(error));
        Coordinator coordinator(store,path); auto input=config(); auto channels=input["channels"].toArray(); auto channel=channels[0].toObject();
        channel["port"]=source.serverPort(); channels[0]=channel; input["channels"]=channels;
        auto destinations=input["destinations"].toArray(); auto destination=destinations[0].toObject();
        destination["port"]=occupied.serverPort(); destinations[0]=destination; input["destinations"]=destinations;
        const auto saved=coordinator.saveAndApply(input,0); QVERIFY(saved.configurationSaved); QCOMPARE(saved.saved.generation,1);
        Coordinator::Result observed; QElapsedTimer deadline; deadline.start();
        do { QTest::qWait(20); observed=coordinator.inspect(); }
        while (observed.code != "SAVED_NOT_RUNNING" && deadline.elapsed()<5000);
        QCOMPARE(observed.status,Coordinator::Status::RuntimeError); QCOMPARE(observed.code,QString("SAVED_NOT_RUNNING"));
        QVERIFY(!observed.detail.isEmpty()); QCOMPARE(store.read().snapshot.generation,1);
        process.kill(); QVERIFY(process.waitForFinished(5000));
    }
    void workerOwnsSqliteAndRestoresBackup() {
        using Worker = powercommscada::app::LocalForwardWorker;
        using Status = powercommscada::integration::forward_::LocalForwardCoordinator::Status;
        QTemporaryDir dir, data; QVERIFY(dir.isValid()); QVERIFY(data.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto path=dir.filePath("runtime.sock"); QProcess process;
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path) || process.state() == QProcess::NotRunning,5000);
        if (process.state() == QProcess::NotRunning) QSKIP(qPrintable(QString::fromUtf8(process.readAllStandardError())));
        QString error; Worker worker(data.path(),path); QVERIFY2(worker.start(&error),qPrintable(error));
        powercommscada::integration::forward_::LocalForwardPointImportRequest parse;
        parse.configuration=config(); parse.configuration["points"]=QJsonArray{}; parse.configuration["mappings"]=QJsonArray{};
        parse.channelId="c1"; parse.format="csv"; parse.columns={{"id",0},{"name",1},{"address",2},{"typeId",3}};
        parse.content="id,name,address,type\np1,one,1,1\n";
        const auto imported=worker.parsePointTable(parse).result(); QCOMPARE(imported.status,Status::Ok);
        QCOMPARE(imported.snapshot.configuration["points"].toArray().size(),1);
        QCOMPARE(worker.read().result().snapshot.generation,0);
        auto input=config(); auto channels=input["channels"].toArray(); auto channel=channels[0].toObject();
        channel["enabled"]=false; channels[0]=channel; input["channels"]=channels;
        auto destinations=input["destinations"].toArray(); auto destination=destinations[0].toObject();
        destination["enabled"]=false; destinations[0]=destination; input["destinations"]=destinations;
        auto saved=worker.saveAndApply(input,0).result(); QVERIFY2(saved.status==Status::Ok,qPrintable(saved.code)); QCOMPARE(saved.snapshot.generation,1);
        const auto backup=worker.exportBackup().result(); QVERIFY2(backup.status==Status::Ok,qPrintable(backup.code)); QVERIFY(!backup.archive.isEmpty());
        const auto preview=worker.previewBackup(backup.archive).result(); QCOMPARE(preview.status,Status::Ok);
        QCOMPARE(preview.snapshot.configuration,saved.snapshot.configuration);
        channel["name"]="changed"; channels[0]=channel; input["channels"]=channels;
        saved=worker.saveAndApply(input,1).result(); QVERIFY2(saved.status==Status::Ok,qPrintable(saved.code)); QCOMPARE(saved.snapshot.generation,2);
        saved=worker.restore(backup.archive,2).result(); QVERIFY2(saved.status==Status::Ok,qPrintable(saved.code));
        QCOMPARE(saved.snapshot.generation,3); QCOMPARE(saved.snapshot.configuration,preview.snapshot.configuration);
        process.kill(); QVERIFY(process.waitForFinished(5000));
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QElapsedTimer deadline; deadline.start();
        Worker::Reply observed;
        do { QTest::qWait(250); observed=worker.inspect().result(); }
        while ((observed.status!=Status::Ok || observed.snapshot.generation!=3) && deadline.elapsed()<10000);
        QVERIFY2(observed.status==Status::Ok,qPrintable(observed.code)); QCOMPARE(observed.snapshot.generation,3);
        worker.stop(); process.kill(); QVERIFY(process.waitForFinished(5000));
        QCOMPARE(QDir(data.path()).entryList(QDir::Files|QDir::NoDotAndDotDot),QStringList{"forward-config.sqlite"});
    }
    void workerCatalogPagesUsePinnedConfiguration() {
        using Worker=powercommscada::app::LocalForwardWorker;
        using Status=powercommscada::integration::forward_::LocalForwardCoordinator::Status;
        QTemporaryDir data; QVERIFY(data.isValid()); QByteArray digest;
        {
            QString error; PowerCommForwarder::LocalForwardConfigStore store(data.path()); QVERIFY2(store.open(&error),qPrintable(error));
            auto input=config(); QJsonArray points;
            for (int i=249;i>=0;--i) points.append(QJsonObject{{"id",QString("p%1").arg(i,3,10,QChar('0'))},{"channelId","c1"},{"name",i%2?"Switch":"Voltage"},{"type",i%2?"single_point":"analog"}});
            input["points"]=points;input["mappings"]=QJsonArray{QJsonObject{{"id","m1"},{"pointId","p001"},{"destinationId","d1"}},QJsonObject{{"id","m2"},{"pointId","p003"},{"destinationId","d1"},{"enabled",false}}};
            const auto saved=store.replace(input,0);QVERIFY2(saved.ok(),qPrintable(saved.error));digest=saved.snapshot.sha256;
        }
        QString error;Worker worker(data.path(),data.filePath("missing.sock"));QVERIFY2(worker.start(&error),qPrintable(error));
        const auto directory=worker.readDirectory().result();QCOMPARE(directory.status,Status::Ok);
        QCOMPARE(directory.snapshot.generation,1);QCOMPARE(directory.snapshot.sha256,digest);
        QCOMPARE(directory.snapshot.configuration["pointCounts"].toObject()["c1"].toInt(),250);
        QCOMPARE(directory.snapshot.configuration["mappingCounts"].toObject()["d1"].toInt(),2);
        QVERIFY(!directory.snapshot.configuration.contains("points"));QVERIFY(!directory.snapshot.configuration.contains("mappings"));
        QJsonObject query{{"generation","1"},{"sha256",QString::fromLatin1(digest)},{"limit",100}};
        const auto selected=worker.readSelection(query).result();QCOMPARE(selected.status,Status::Ok);
        QCOMPARE(selected.snapshot.configuration["mappings"].toArray().size(),2);
        QCOMPARE(selected.snapshot.configuration["points"].toArray().size(),2);
        QCOMPARE(worker.readSelection({{"generation","0"},{"sha256",QString::fromLatin1(digest)}}).result().status,Status::Conflict);
        auto first=worker.readCatalog(query).result();QCOMPARE(first.status,Status::Ok);
        QCOMPARE(first.catalog["count"].toInt(),250);QCOMPARE(first.catalog["points"].toArray().size(),100);
        QCOMPARE(first.catalog["cursors"].toArray(),QJsonArray({"","p099","p199"}));
        QCOMPARE(first.catalog["nextAfterPointId"].toString(),QString("p099"));
        query["limit"]=50;query["pageNumber"]="3";auto numbered=worker.readCatalog(query).result();
        QCOMPARE(numbered.catalog["count"].toInt(),250);QCOMPARE(numbered.catalog["pageNumber"].toInt(),3);
        QCOMPARE(numbered.catalog["afterPointId"].toString(),QString("p099"));QCOMPARE(numbered.catalog["nextAfterPointId"].toString(),QString("p149"));
        query["pageNumber"]="last";numbered=worker.readCatalog(query).result();QCOMPARE(numbered.catalog["pageNumber"].toInt(),5);
        QCOMPARE(numbered.catalog["afterPointId"].toString(),QString("p199"));QVERIFY(numbered.catalog["nextAfterPointId"].isNull());
        query["pageNumber"]="99";numbered=worker.readCatalog(query).result();QCOMPARE(numbered.catalog["pageNumber"].toInt(),5);QCOMPARE(numbered.catalog["points"].toArray().size(),50);
        query["limit"]=20;query["pageNumber"]="last";numbered=worker.readCatalog(query).result();QCOMPARE(numbered.catalog["pageNumber"].toInt(),13);
        QCOMPARE(numbered.catalog["afterPointId"].toString(),QString("p239"));QCOMPARE(numbered.catalog["points"].toArray().size(),10);
        query["q"]="no matching name";numbered=worker.readCatalog(query).result();QCOMPARE(numbered.catalog["pageNumber"].toInt(),1);QCOMPARE(numbered.catalog["count"].toInt(),0);QVERIFY(numbered.catalog["points"].toArray().isEmpty());
        query.remove("q");
        query.remove("pageNumber");query["limit"]=100;
        query["after"]="p199";auto last=worker.readCatalog(query).result();QCOMPARE(last.catalog["points"].toArray().size(),50);QVERIFY(last.catalog["nextAfterPointId"].isNull());
        query["after"]="";query["kind"]="signal";query["q"]="switch";auto filtered=worker.readCatalog(query).result();
        QCOMPARE(filtered.catalog["count"].toInt(),125);QCOMPARE(filtered.catalog["points"].toArray()[0].toObject()["id"].toString(),QString("p001"));
        query["destinationId"]="d1";auto mapped=worker.readCatalog(query).result();QCOMPARE(mapped.catalog["count"].toInt(),1);QCOMPARE(mapped.catalog["points"].toArray()[0].toObject()["id"].toString(),QString("p001"));
        query.remove("destinationId");query.remove("q");query.remove("kind");query["pointType"]="analog";auto exactType=worker.readCatalog(query).result();QCOMPARE(exactType.catalog["count"].toInt(),125);
        query.remove("pointType");query["kind"]="signal";query["q"]="p023";query["searchFields"]="nameId";auto searched=worker.readCatalog(query).result();QCOMPARE(searched.catalog["count"].toInt(),1);
        query["generation"]="0";QCOMPARE(worker.readCatalog(query).result().status,Status::Conflict);
        worker.stop();
    }
    void numberedChannelCatalogPreservesSheetOrderAndCursorStillUsesIds() {
        using Worker=powercommscada::app::LocalForwardWorker;using Status=powercommscada::integration::forward_::LocalForwardCoordinator::Status;
        QTemporaryDir data;QVERIFY(data.isValid());QByteArray digest;
        {QString error;PowerCommForwarder::LocalForwardConfigStore store(data.path());QVERIFY2(store.open(&error),qPrintable(error));auto input=config();
         QJsonArray points;for(int i=0;i<3;++i)points.append(QJsonObject{{"id",QString("p%1").arg(i)},{"channelId","c1"},{"name","point"},{"type","single_point"},{"sourceSheet","yx"},{"sourceSheetOrder",1},{"sourceOrder",3-i}});
         input["points"]=points;input["mappings"]=QJsonArray{};const auto saved=store.replace(input,0);QVERIFY2(saved.ok(),qPrintable(saved.error));digest=saved.snapshot.sha256;}
        QString error;Worker worker(data.path(),data.filePath("missing.sock"));QVERIFY2(worker.start(&error),qPrintable(error));
        QJsonObject query{{"generation","1"},{"sha256",QString::fromLatin1(digest)},{"limit",2},{"channelId","c1"},{"pageNumber","1"}};
        const auto first=worker.readCatalog(query).result();QCOMPARE(first.status,Status::Ok);QCOMPARE(first.catalog["points"].toArray()[0].toObject()["id"],QJsonValue("p2"));QCOMPARE(first.catalog["points"].toArray()[1].toObject()["id"],QJsonValue("p1"));
        query["pageNumber"]="2";const auto second=worker.readCatalog(query).result();QCOMPARE(second.catalog["points"].toArray()[0].toObject()["id"],QJsonValue("p0"));
        query.remove("pageNumber");query["after"]="p0";const auto cursor=worker.readCatalog(query).result();QCOMPARE(cursor.catalog["points"].toArray()[0].toObject()["id"],QJsonValue("p1"));
        query["order"]="source";query["after"]="";const auto ordered=worker.readCatalog(query).result();QCOMPARE(ordered.catalog["points"].toArray()[0].toObject()["id"],QJsonValue("p2"));QCOMPARE(ordered.catalog["nextAfterPointId"],QJsonValue("p1"));
        query["after"]="p1";const auto next=worker.readCatalog(query).result();QCOMPARE(next.catalog["points"].toArray()[0].toObject()["id"],QJsonValue("p0"));
        query["after"]="unknown";QCOMPARE(worker.readCatalog(query).result().status,Status::Conflict);worker.stop();
    }
    void largeCatalogDoesNotReadFullConfiguration() {
        using Worker=powercommscada::app::LocalForwardWorker;
        using Status=powercommscada::integration::forward_::LocalForwardCoordinator::Status;
        QTemporaryDir data;QVERIFY(data.isValid());QByteArray digest;
        {
            QString error;PowerCommForwarder::LocalForwardConfigStore store(data.path());QVERIFY2(store.open(&error),qPrintable(error));
            auto input=config();QJsonArray points;
            for(int i=0;i<168744;++i) points.append(QJsonObject{{"id",QString("p%1").arg(i,6,10,QChar('0'))},{"channelId","c1"},{"name","point"},{"type","single_point"}});
            input["points"]=points;input["mappings"]=QJsonArray{QJsonObject{{"id","m1"},{"pointId","p000000"},{"destinationId","d1"}},QJsonObject{{"id","m2"},{"pointId","p000001"},{"destinationId","d1"}}};const auto saved=store.replace(input,0);
            QVERIFY2(saved.ok(),qPrintable(saved.error));digest=saved.snapshot.sha256;
        }
        QString error;Worker worker(data.path(),data.filePath("missing.sock"));QVERIFY2(worker.start(&error),qPrintable(error));
        QElapsedTimer timer;timer.start();const auto directory=worker.readDirectory().result();const auto directoryMs=timer.elapsed();
        QCOMPARE(directory.status,Status::Ok);QCOMPARE(directory.snapshot.configuration["pointCounts"].toObject()["c1"].toInt(),168744);
        QVERIFY(!directory.snapshot.configuration.contains("points"));
        timer.restart();const auto selection=worker.readSelection({{"generation","1"},{"sha256",QString::fromLatin1(digest)}}).result();const auto selectionMs=timer.elapsed();
        QCOMPARE(selection.status,Status::Ok);QCOMPARE(selection.snapshot.configuration["points"].toArray().size(),2);
        QCOMPARE(selection.snapshot.configuration["mappings"].toArray().size(),2);
        timer.restart();const auto page=worker.readCatalog({{"generation","1"},{"sha256",QString::fromLatin1(digest)},{"limit",100}}).result();const auto pageMs=timer.elapsed();
        timer.restart();const auto maintenance=worker.readCatalog({{"generation","1"},{"sha256",QString::fromLatin1(digest)},{"limit",50},{"pageNumber","1"},{"channelId","c1"},{"searchFields","nameId"}}).result();const auto maintenanceMs=timer.elapsed();
        timer.restart();const auto full=worker.read().result();const auto fullMs=timer.elapsed();
        QCOMPARE(page.status,Status::Ok);QCOMPARE(full.status,Status::Ok);QCOMPARE(page.catalog["count"].toInt(),168744);
        QCOMPARE(page.catalog["points"].toArray().size(),100);QCOMPARE(page.catalog["cursors"].toArray().size(),1688);
        QCOMPARE(maintenance.status,Status::Ok);QCOMPARE(maintenance.catalog["points"].toArray().size(),50);QCOMPARE(maintenance.catalog["count"].toInt(),168744);
        qInfo("168744 points: directory=%lld ms, 2-mapping selection=%lld ms, catalog=%lld ms, maintenance=%lld ms, full read=%lld ms",static_cast<long long>(directoryMs),static_cast<long long>(selectionMs),static_cast<long long>(pageMs),static_cast<long long>(maintenanceMs),static_cast<long long>(fullMs));
        worker.stop();
    }
    void workerRejectsSharedDirectoryWithoutChangingItsPermissions() {
        using Worker = powercommscada::app::LocalForwardWorker;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto shared=QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner
            |QFileDevice::ReadGroup|QFileDevice::ExeGroup;
        QVERIFY(QFile::setPermissions(dir.path(),shared));
        Worker worker(dir.path(),dir.filePath("runtime.sock")); QString error;
        QVERIFY(!worker.start(&error)); QVERIFY(!error.isEmpty());
        QCOMPARE(QFileInfo(dir.path()).permissions() & shared,shared);
        QVERIFY(!QFileInfo::exists(dir.filePath("forward-config.sqlite")));
    }
    void platformRestartKeepsMatchingForwardRuntime() {
        using Worker = powercommscada::app::LocalForwardWorker;
        using Status = powercommscada::integration::forward_::LocalForwardCoordinator::Status;
        QTemporaryDir dir, data; QVERIFY(dir.isValid()); QVERIFY(data.isValid());
        QTcpServer source; if (!source.listen(QHostAddress::LocalHost,0)) QSKIP("loopback unavailable");
        const auto path=dir.filePath("runtime.sock"); QProcess process;
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",path}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path) || process.state()==QProcess::NotRunning,5000);
        if (process.state()==QProcess::NotRunning) QSKIP(qPrintable(QString::fromUtf8(process.readAllStandardError())));
        QString error; Worker first(data.path(),path); QVERIFY2(first.start(&error),qPrintable(error));
        auto input=config(); auto channels=input["channels"].toArray(); auto channel=channels[0].toObject();
        channel["port"]=source.serverPort(); channels[0]=channel; input["channels"]=channels;
        input["destinations"]=QJsonArray{}; input["mappings"]=QJsonArray{};
        const auto saved=first.saveAndApply(input,0).result(); QVERIFY2(saved.status==Status::Ok,qPrintable(saved.code));
        QTRY_VERIFY_WITH_TIMEOUT(source.hasPendingConnections(),5000);
        std::unique_ptr<QTcpSocket> connection(source.nextPendingConnection()); QVERIFY(connection);
        first.stop();
        Worker restarted(data.path(),path); QVERIFY2(restarted.start(&error),qPrintable(error));
        const auto reconciled=restarted.reconcile().result(); QVERIFY2(reconciled.status==Status::Ok,qPrintable(reconciled.code));
        QCOMPARE(reconciled.snapshot.generation,1);
        QTest::qWait(300); QCOMPARE(connection->state(),QAbstractSocket::ConnectedState); QVERIFY(!source.hasPendingConnections());
        restarted.stop(); process.kill(); QVERIFY(process.waitForFinished(5000));
    }
    void localSoeJournalEnforcesAgeCountAndByteLimits() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto file=dir.filePath("soe.sqlite");
        std::atomic<qint64> now{1700000000000};
        PowerCommForwarder::LocalSoeJournal::Limits limits;
        limits.records=3; limits.payloadBytes=700; limits.retentionMs=1000;
        const auto clock=[&now] { return now.load(); };
        QString epoch;
        {
            PowerCommForwarder::LocalSoeJournal journal(limits,clock);
            QVERIFY(journal.open(file)); epoch=journal.status().epoch;
            for (int n=0;n<4;++n) {
                journal.append("p1",{{"eventId",QString::number(n)}});
                QTRY_COMPARE(journal.status().next,quint64(n+2));
            }
            QCOMPARE(journal.status().first,quint64(2));
            QCOMPARE(journal.status().retained(),quint64(3));
            journal.append("p1",{{"eventId","large1"},{"padding",QString(390,u'x')}});
            QTRY_COMPARE(journal.status().next,quint64(6));
            journal.append("p1",{{"eventId","large2"},{"padding",QString(390,u'x')}});
            QTRY_COMPARE(journal.status().next,quint64(7));
            QCOMPARE(journal.status().first,quint64(6)); // byte cap before count cap
            journal.append("p1",{{"eventId","oversize"},{"padding",QString(8500,u'x')}});
            QTRY_COMPARE(journal.status().rejected,quint64(1));
            journal.close();
        }
        PowerCommForwarder::LocalSoeJournal restored(limits,clock);
        QVERIFY(restored.open(file));
        QCOMPARE(restored.status().epoch,epoch);
        QCOMPARE(restored.status().first,quint64(6));
        QCOMPARE(restored.status().rejected,quint64(1));
        QVERIFY(!restored.status().pastUncleanShutdown);
        PowerCommForwarder::LocalSoeJournal::Page page;
        restored.read(epoch,0,[&](auto answer){page=std::move(answer);});
        QTRY_COMPARE(page.code,QString("RESYNC_REQUIRED"));
        page={}; restored.read(epoch,5,[&](auto answer){page=std::move(answer);});
        QTRY_COMPARE(page.code,QString("OK"));
        QCOMPARE(page.events.size(),1);
        QCOMPARE(page.events[0].toObject()["current"].toObject()["eventId"],QJsonValue("large2"));
        QCOMPARE(page.events[0].toObject()["sequence"],QJsonValue("6"));
        now+=1001;
        page={}; restored.read(epoch,5,[&](auto answer){page=std::move(answer);});
        QTRY_COMPARE(page.code,QString("RESYNC_REQUIRED"));
        QCOMPARE(page.status.first,quint64(7));
        QCOMPARE(page.status.dropped,quint64(6));
        QVERIFY(QFileInfo(file).size()<=PowerCommForwarder::LocalSoeJournal::DatabaseBytes);
    }
    void localSoeJournalRejectsStalePageAndDifferentHistory() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto file=dir.filePath("soe.sqlite");
        std::atomic<qint64> now{1700000000000};
        PowerCommForwarder::LocalSoeJournal::Limits limits;
        limits.records=3;
        const auto clock=[&now] { return now.load(); };
        QString epoch;
        {
            PowerCommForwarder::LocalSoeJournal journal(limits,clock);
            QVERIFY(journal.open(file)); epoch=journal.status().epoch;
            const auto start=now.load();
            for (int n=0;n<3;++n) {
                now=start+n*10;
                journal.append("p",{{"name",QString::number(n)}});
                QTRY_COMPARE(journal.status().next,quint64(n+2));
            }
            PowerCommForwarder::LocalSoeJournal::Page page;
            journal.read(epoch,0,[&](auto answer){page=std::move(answer);});
            QTRY_COMPARE(page.code,QString("OK"));
            QCOMPARE(page.status.oldestRetainedMs,start);
            QCOMPARE(page.status.newestRetainedMs,start+20);
            // A reader has handled only the first item of a prior page.
            for (int n=3;n<5;++n) {
                now=start+n*10;
                journal.append("p",{{"name",QString::number(n)}});
                QTRY_COMPARE(journal.status().next,quint64(n+2));
            }
            page={}; journal.read(epoch,1,[&](auto answer){page=std::move(answer);});
            QTRY_COMPARE(page.code,QString("RESYNC_REQUIRED"));
            QVERIFY(page.events.isEmpty());
            QCOMPARE(page.status.oldestRetainedMs,start+20);
            QCOMPARE(page.status.newestRetainedMs,start+40);
        }
        QVERIFY(QFile::remove(file));
        PowerCommForwarder::LocalSoeJournal fresh(limits,clock);
        QVERIFY(fresh.open(file));
        QVERIFY(fresh.status().epoch!=epoch);
        QCOMPARE(fresh.status().oldestRetainedMs,0);
        PowerCommForwarder::LocalSoeJournal::Page page;
        fresh.read(epoch,0,[&](auto answer){page=std::move(answer);});
        QTRY_COMPARE(page.code,QString("RESYNC_REQUIRED"));
    }
    void localSoeJournalWriteFullKeepsCommittedPrefix() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto file=dir.filePath("soe.sqlite");
        PowerCommForwarder::LocalSoeJournal::Limits limits;
        limits.databasePages=7; // Real SQLite page exhaustion without filling the host disk.
        const auto clock=[] { return qint64(1700000000000); };
        quint64 committed=0;
        QString epoch;
        {
            PowerCommForwarder::LocalSoeJournal journal(limits,clock);
            QVERIFY(journal.open(file)); epoch=journal.status().epoch;
            for (int n=0;n<10 && journal.status().ready;++n) {
                const auto before=journal.status().next;
                journal.append("p",{{"marker",QString::number(n)},{"padding",QString(6600,u'x')}});
                QTRY_VERIFY(journal.status().next>before || !journal.status().ready);
            }
            QVERIFY(!journal.status().ready);
            QCOMPARE(journal.status().rejected,quint64(1));
            committed=journal.status().retained();
            QVERIFY(committed>0);
            PowerCommForwarder::LocalSoeJournal::Page page;
            journal.read(epoch,0,[&](auto answer){page=std::move(answer);});
            QCOMPARE(page.code,QString("SOE_STORAGE_UNAVAILABLE"));
            QVERIFY(page.events.isEmpty());
        }
        limits.databasePages=16;
        PowerCommForwarder::LocalSoeJournal recovered(limits,clock);
        QVERIFY(recovered.open(file));
        QCOMPARE(recovered.status().epoch,epoch);
        QVERIFY(recovered.status().pastUncleanShutdown);
        QCOMPARE(recovered.status().retained(),committed);
        PowerCommForwarder::LocalSoeJournal::Page page;
        recovered.read(epoch,0,[&](auto answer){page=std::move(answer);});
        QTRY_COMPARE(page.code,QString("OK"));
        QCOMPARE(quint64(page.events.size()),committed);
        for (qsizetype n=0;n<page.events.size();++n)
            QCOMPARE(page.events[n].toObject()["current"].toObject()["marker"],QJsonValue(QString::number(n)));
    }
    void localSoeJournalRefusesUnsafeFile() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QFile other(dir.filePath("unrelated")); QVERIFY(other.open(QIODevice::WriteOnly));
        QCOMPARE(other.write("untouched"),qint64(9)); other.close();
#ifndef Q_OS_WIN
        QVERIFY(QFile::link(other.fileName(),dir.filePath("unsafe.sqlite")));
        PowerCommForwarder::LocalSoeJournal journal;
        QVERIFY(!journal.open(dir.filePath("unsafe.sqlite")));
        QVERIFY(!journal.status().ready);
        QVERIFY(other.open(QIODevice::ReadOnly)); QCOMPARE(other.readAll(),QByteArray("untouched"));
#endif
    }
    void localSoeBufferRecoversCommittedProtocolEvent() {
        using Coordinator=powercommscada::integration::forward_::LocalForwardCoordinator;
        QTemporaryDir dir,data; QVERIFY(dir.isValid()); QVERIFY(data.isValid());
        QTcpServer probe; if (!probe.listen(QHostAddress::LocalHost,0)) QSKIP("loopback unavailable");
        const auto port=probe.serverPort(); probe.close();
        PowerComm::Iec104::Iec104Server device; QSignalSpy opened(&device,&PowerComm::Iec104::Iec104Server::sessionOpened);
        device.start("127.0.0.1",port); QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),5000);
        QProcess process; const auto socket=dir.filePath("runtime.sock");
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",socket}); QVERIFY(process.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(socket)||process.state()==QProcess::NotRunning,5000);
        if (process.state()==QProcess::NotRunning) QSKIP(qPrintable(QString::fromUtf8(process.readAllStandardError())));
        QString error; PowerCommForwarder::LocalForwardConfigStore store(data.path()); QVERIFY2(store.open(&error),qPrintable(error));
        Coordinator coordinator(store,socket); auto input=config();
        auto channels=input["channels"].toArray(); auto channel=channels[0].toObject(); channel["port"]=port; channels[0]=channel; input["channels"]=channels;
        input["destinations"]=QJsonArray{}; input["mappings"]=QJsonArray{};
        const auto saved=coordinator.saveAndApply(input,0); QVERIFY2(saved.status==Coordinator::Status::Ok,qPrintable(saved.code));
        QTRY_VERIFY_WITH_TIMEOUT(!opened.isEmpty(),5000); QTest::qWait(150);
        PowerComm::Iec104::DataUpdate update; update.ioa=1; update.typeId=30; update.value=true;
        const auto now=QDateTime::currentDateTimeUtc(); update.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;
        update.timestamp.date=now.date(); update.timestamp.time=now.time(); update.spontaneous=true;
        QVERIFY(device.requestPointUpdate(update)); Coordinator::Result status; QElapsedTimer timer; timer.start();
        do { QTest::qWait(20); status=coordinator.inspect(); } while (status.soeRetained<1 && timer.elapsed()<7000);
        QCOMPARE(status.soeRetained,quint64(1)); QCOMPARE(status.soeRejected,quint64(0));
        const auto events=coordinator.readSoe(status.saved,status.soeEpoch,status.soeFirst-1);
        QVERIFY2(events.status.status==Coordinator::Status::Ok,qPrintable(events.status.code)); QCOMPARE(events.points.size(),1);
        QCOMPARE(events.points[0].toObject()["id"],QJsonValue("p1"));
        QCOMPARE(events.points[0].toObject()["current"].toObject()["eventKind"],QJsonValue("pointTransition"));
        process.kill(); QVERIFY(process.waitForFinished(5000));
        process.start(QStringLiteral(FORWARDER_EXECUTABLE),{"--local-runtime-socket",socket}); QVERIFY(process.waitForStarted(5000));
        timer.restart(); do { QTest::qWait(50); status=coordinator.reconcile(); } while (status.status!=Coordinator::Status::Ok && timer.elapsed()<5000);
        QCOMPARE(status.status,Coordinator::Status::Ok);
        status=coordinator.inspect(); QCOMPARE(status.soeRetained,quint64(1));
        QCOMPARE(status.soeEpoch,events.streamEpoch);
        const auto reread=coordinator.readSoe(status.saved,status.soeEpoch,0);
        QCOMPARE(reread.status.status,Coordinator::Status::Ok); QCOMPARE(reread.points,events.points);
        const auto next=coordinator.readSoe(status.saved,status.soeEpoch,1);
        QCOMPARE(next.status.status,Coordinator::Status::Ok); QVERIFY(next.points.isEmpty());
        process.kill(); QVERIFY(process.waitForFinished(5000)); device.stop();
    }
    void simulatedDeviceAndReceiverExchangeValues() {
        QTcpServer sourceProbe, targetProbe;
        if (!sourceProbe.listen(QHostAddress::LocalHost,0)) QSKIP("loopback listener unavailable in this environment");
        if (!targetProbe.listen(QHostAddress::LocalHost,0)) QSKIP("second loopback listener unavailable in this environment");
        const auto sourcePort = sourceProbe.serverPort(), targetPort = targetProbe.serverPort();
        sourceProbe.close(); targetProbe.close();
        PowerComm::Iec104::Iec104Server device;
        device.setPointValue(1,1,false,0); device.start("127.0.0.1",sourcePort);
        QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),5000);
        auto input = config(); auto channels = input["channels"].toArray(); auto channel = channels[0].toObject();
        channel["port"] = sourcePort; channels[0] = channel; input["channels"] = channels;
        auto points = input["points"].toArray(); auto point = points[0].toObject();
        point["typeId"] = 1; points[0] = point; input["points"] = points;
        auto targets = input["destinations"].toArray(); auto target = targets[0].toObject();
        target["port"] = targetPort; targets[0] = target; input["destinations"] = targets;
        auto mappings = input["mappings"].toArray(); auto mapping = mappings[0].toObject();
        mapping["typeId"] = 1; mappings[0] = mapping; input["mappings"] = mappings;
        QTemporaryDir storage; QVERIFY(storage.isValid()); QString error;
        PowerCommForwarder::LocalForwardConfigStore store(storage.path());
        QVERIFY2(store.open(&error), qPrintable(error));
        const auto saved = store.replace(input,0); QVERIFY2(saved.ok(), qPrintable(saved.error));
        const auto archive = PowerCommForwarder::LocalForwardConfigBackup::write(saved.snapshot);
        QVERIFY2(archive.ok(), qPrintable(archive.error));
        const auto restored = PowerCommForwarder::LocalForwardConfigBackup::read(archive.archive);
        QVERIFY2(restored.ok(), qPrintable(restored.error)); QCOMPARE(restored.configuration,saved.snapshot.configuration);
        const auto built = buildLocalForwardRuntimeModel(store.read().snapshot.configuration); QVERIFY2(built.ok(), qPrintable(built.error));
        PowerCommForwarder::ForwardRuntimeHost host;
        const auto loaded = host.load(built.model); QVERIFY2(loaded,qPrintable(loaded.error().message));
        const auto started = host.start(); QVERIFY2(started,qPrintable(started.error().message));
        QTRY_VERIFY_WITH_TIMEOUT(host.runtime().pointStore()->value({"p1"}).has_value(),7000);
        PowerComm::Iec104::Iec104Client receiver; receiver.setAutoReconnect(false);
        QSignalSpy updates(&receiver,&PowerComm::Iec104::Iec104Client::yxDataReceived);
        receiver.connectTo("127.0.0.1",targetPort); QTRY_VERIFY_WITH_TIMEOUT(receiver.isConnected(),7000);
        receiver.sendGeneralInterrogation(); QTRY_VERIFY_WITH_TIMEOUT(!updates.isEmpty(),7000);
        QCOMPARE(updates.last()[0].toUInt(),10u); QCOMPARE(updates.last()[1].toBool(),false);
        updates.clear(); device.setPointValue(1,1,true,0,0,true);
        QTRY_VERIFY_WITH_TIMEOUT(!updates.isEmpty(),7000);
        QCOMPARE(updates.last()[0].toUInt(),10u); QCOMPARE(updates.last()[1].toBool(),true);
        receiver.disconnect(); host.stop(); device.stop();
    }
};
QTEST_GUILESS_MAIN(LocalForwardModelTests)
#include "local_forward_model_tests.moc"
