#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include <powercomm/app/powercommapp.h>
#include <powercomm/iec104/iec104server.h>
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QMutex>
#include <QMutexLocker>
#include <QScopeGuard>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSslCertificate>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <atomic>
using namespace powercommscada;
using namespace integration::forward_;
using namespace persistence::mysql;
#include "forward_process_fixture.h"
class EventDeliveryTest final:public QObject {
    Q_OBJECT
private slots:
    void durableEventsAcrossTlsLossAndProcessRestart();
};
void EventDeliveryTest::durableEventsAcrossTlsLossAndProcessRestart() {
    const QString database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_events_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("Disposable event acceptance database required");
    MySqlProbeConfig db;db.host="127.0.0.1";
    db.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    db.databaseName=database;db.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions options;options.connection=db;options.actor="event-acceptance";options.backupConfirmed=true;
    const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(migrated,migrated ? "" : qPrintable(migrated.error().diagnosticCode));
    auto projectRepo=MySqlProjectRepository::connect(db,{});QVERIFY(projectRepo);
    project::Project project;project.projectId="project-a";project.name="event acceptance";
    project.status=project::ProjectStatus::PendingActivation;QVERIFY(projectRepo.value()->create(project));
    auto reader=MySqlEventInboxRepository::connect(db,{});QVERIFY(reader);
    QTemporaryDir files;QVERIFY(files.isValid());
    QVERIFY(certificate(files.path(),"localhost"));QVERIFY(certificate(files.path(),"client"));
    QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));auto devicePort=probe.serverPort();probe.close();
    QVERIFY(probe.listen(QHostAddress::LocalHost,0));auto ingressPort=probe.serverPort();probe.close();
    PowerComm::Iec104::Iec104Server device;device.start("127.0.0.1",devicePort,1);
    QTRY_VERIFY(device.isRunning());
    app::AppConfig::ForwardIngressSettings settings;settings.enabled=true;settings.port=ingressPort;
    settings.serverCertificatePath=files.filePath("localhost.crt");settings.serverPrivateKeyPath=files.filePath("localhost.key");
    settings.caCertificatePath=files.filePath("client.crt");
    app::AppConfig::ForwardIngressSettings::Registration registration;
    registration.certificateSha256=QCryptographicHash::hash(QSslCertificate::fromPath(files.filePath("client.crt")).first().toDer(),QCryptographicHash::Sha256).toHex();
    registration.nodeId="node-1";registration.machineIdentityId="machine-1";registration.projectIds={QStringLiteral("project-a")};
    settings.registrations={registration};
    QHash<QString,TrustedSnapshotBinding> bindings;
    for(int i=1;i<=200;++i) bindings.insert(QStringLiteral("point-%1").arg(i),{QStringLiteral("binding-%1").arg(i),QStringLiteral("input")});
    auto loader=[bindings](QStringView,QStringView,QStringView,QString*) -> std::optional<QHash<QString,TrustedSnapshotBinding>> {return bindings;};
    std::atomic_bool failBefore{false},loseReceipt{true};std::atomic_int attempts{0};
    QMutex streamMutex;QString stream;
    // Destroy the thread-pool owner before the references captured by its tasks.
    QVector<app::ForwardNodeConnectionObservation> connections;
    app::ForwardIngress ingress;
    QVERIFY(ingress.setConnectionObserver([&](const QString &projectId,const QString &,
        const QString &node,const app::ForwardNodeConnectionObservation &snapshot) {
        if (projectId=="project-a" && node=="node-1") connections.append(snapshot);
    }));
    ingress.setEventPersister([&](const QByteArray &payload)->std::optional<event::EventReceipt>{
        ++attempts;
        EventBatch decoded;if(!EventBatchCodec::decode(payload,&decoded))return std::nullopt;
        for(const auto &e:decoded.events) {
            if(!e.pointId || !e.bindingId || !bindings.contains(*e.pointId)
                || bindings.value(*e.pointId).bindingId!=*e.bindingId || e.channelId!="input") return std::nullopt;
        }
        {QMutexLocker lock(&streamMutex);stream=decoded.streamId;}
        if(failBefore) return std::nullopt;
        auto repo=MySqlEventInboxRepository::connect(db,{});if(!repo)return std::nullopt;
        const auto receipt=repo.value()->persist({decoded.projectId,decoded.nodeId,decoded.streamId,
            QJsonDocument::fromJson(payload).object().value("events").toArray()});
        if(!receipt || loseReceipt.exchange(false)) return std::nullopt;
        return receipt.value();
    });
    QString error;QVERIFY2(ingress.start(settings,{},&error,loader),qPrintable(error));
    QProcess forward;
    const auto stopForward=qScopeGuard([&] {
        if(forward.state()==QProcess::NotRunning)return;
        forward.terminate();
        if(!forward.waitForFinished(5000)) {
            forward.kill();
            if(!forward.waitForFinished(5000))qWarning()<<"Forward cleanup did not finish";
        }
    });
    const QStringList arguments{"--managed-snapshot",files.filePath("applied.json"),"--managed-node-id","node-1","--managed-authority-id","scada-test",
        "--managed-machine-id","machine-1","--scada-host","127.0.0.1","--scada-port",QString::number(ingressPort),
        "--scada-peer-name","localhost","--scada-client-cert",files.filePath("client.crt"),
        "--scada-client-key",files.filePath("client.key"),"--scada-ca",files.filePath("localhost.crt"),"--allow-first-activation"};
    forward.start(QStringLiteral(FORWARDER_TEST_EXECUTABLE),arguments);QVERIFY(forward.waitForStarted());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"),5000);
    auto session=ingress.activeSession(u"node-1");const auto welcome=*session->welcome();
    qInfo()<<"Initial negotiated capabilities"<<welcome.negotiatedCapabilities;
    QVERIFY(!welcome.negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1")));
    const auto model=runtimeModel(devicePort,30,200);
    PrepareForwardConfig request;request.context={"project-a","node-1",welcome.instanceId,welcome.sessionEpoch,
        "publication-1","revision-1",QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex()};
    request.initiatedBy="user-1";request.requiredCapabilities={QStringLiteral("configFirstApply")};request.projectModelJson=model;
    QVector<ForwardConfigResult> replies;
    connect(session,&ForwardTlsSession::configResultReceived,&ingress,[&](const ForwardConfigResult &r){replies.append(r);});
    QVERIFY(session->sendPrepare(request));QTRY_COMPARE(replies.size(),1);
    QVERIFY(session->sendActivate(request.context));QTRY_COMPARE_WITH_TIMEOUT(replies.size(),2,10000);
    QCOMPARE(replies.last().phase,ForwardConfigPhase::Applied);
    ingress.stop();QVERIFY(ingress.start(settings,{{"project-a","revision-1"}},&error,loader));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"),10000);
    QVERIFY(!ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities
        .contains(QStringLiteral("alarmRecoveryAnchorV1")));
    QTRY_VERIFY(device.clientCount()>0);
    QHash<quint64,bool> sourceResults;
    const auto sourceConnection=connect(&device,&PowerComm::Iec104::Iec104Server::pointUpdateFinished,&ingress,
        [&](quint64 id,const PowerComm::Error &error){sourceResults.insert(id,!error);});
    const auto disconnectSource=qScopeGuard([&] {disconnect(sourceConnection);});
    auto emitRound=[&](int offset) {
        for(int i=1;i<=200;++i) {
            PowerComm::Iec104::DataUpdate u;u.ioa=1000+i;u.typeId=30;u.value=bool((i+offset)%2);
            u.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;
            u.timestamp.date=QDate(2026,9,26);u.timestamp.time=QTime(12,0,0,offset);
            QElapsedTimer deadline;deadline.start();bool accepted=false;
            while(!accepted && deadline.elapsed()<3000) {
                const auto id=device.requestPointUpdate(u);QVERIFY(id!=0);
                QElapsedTimer completion;completion.start();
                while(!sourceResults.contains(id) && completion.elapsed()<1000)QTest::qWait(1);
                QVERIFY(sourceResults.contains(id));accepted=sourceResults.take(id);
                if(!accepted)QTest::qWait(10);
            }
            QVERIFY(accepted);
        }
    };
    auto stored=[&] {
        QString id;{QMutexLocker lock(&streamMutex);id=stream;}
        if(id.isEmpty())return 0;
        int count=0;quint64 after=0;
        for(;;){auto page=reader.value()->read(u"project-a",u"node-1",id,after,100);
            if(!page)return -1;count+=page.value().size();if(page.value().isEmpty())return count;
            after=page.value().last().toObject().value("sequence").toString().toULongLong();}
    };
    auto queueEvidence=[&]() -> std::optional<QJsonObject> {
        const QString observerName=QStringLiteral("event-delivery-sqlite-observer");
        const auto removeObserver=qScopeGuard([&] {QSqlDatabase::removeDatabase(observerName);});
        auto observer=QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),observerName);
        observer.setDatabaseName(files.filePath("events.db"));
        observer.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if(!observer.open())return std::nullopt;
        QSqlQuery query(observer);
        query.prepare(QStringLiteral("SELECT (SELECT COUNT(*) FROM events),stream_id,"
            "next_sequence,ack_next_sequence,checkpoint_id FROM streams WHERE project_id=? AND node_id=?"));
        query.addBindValue(QStringLiteral("project-a"));query.addBindValue(QStringLiteral("node-1"));
        if(!query.exec() || !query.next())return std::nullopt;
        return QJsonObject{{"queued",query.value(0).toInt()},{"streamId",query.value(1).toString()},
            {"nextSequence",query.value(2).toString()},{"ackNextSequence",query.value(3).toString()},
            {"hasCheckpoint",!query.value(4).isNull() && !query.value(4).toString().isEmpty()}};
    };
    QString phase=QStringLiteral("first round");
    const auto finalEvidence=qScopeGuard([&] {
        qInfo()<<"Event delivery final evidence: phase"<<phase<<"stored"<<stored()
            <<"persistenceAttempts"<<attempts.load()
            <<"rejectedAlarmAnchors"<<ingress.rejectedAlarmAnchors()
            <<"failedAlarmAnchors"<<ingress.failedAlarmAnchors()
            <<"pendingAlarmAnchors"<<ingress.pendingAlarmAnchors();
        const auto active=ingress.activeSession(u"node-1");
        if(active && active->welcome())
            qInfo()<<"Final negotiated capabilities"<<active->welcome()->negotiatedCapabilities;
        // The completed path explicitly stops ingress before this scope exits.
        else if(phase==QStringLiteral("completed"))qInfo()<<"Final Forward session stopped after completion";
        else qInfo()<<"Final Forward session unavailable";
        const auto queue=queueEvidence();
        if(queue)qInfo()<<"SQLite final evidence"<<*queue;
        else qInfo()<<"SQLite final evidence unavailable";
    });
    emitRound(1);
    QTRY_COMPARE_WITH_TIMEOUT(stored(),200,20000);
    QVERIFY(attempts.load()>1); // Lost committed receipt caused stable-ID retry, not duplicates.
    phase=QStringLiteral("process restart");
    failBefore=true;emitRound(2);QTest::qWait(300);QCOMPARE(stored(),200);
    // Kill while SCADA cannot persist. Forward's WAL must retain the entire second round.
    forward.kill();QVERIFY(forward.waitForFinished(5000));
    failBefore=false;forward.start(QStringLiteral(FORWARDER_TEST_EXECUTABLE),arguments);QVERIFY(forward.waitForStarted());
    QTRY_COMPARE_WITH_TIMEOUT(stored(),400,20000);
    QVERIFY(ingress.activeSession(u"node-1"));
    QVERIFY(!ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities
        .contains(QStringLiteral("alarmRecoveryAnchorV1")));
    phase=QStringLiteral("offline snapshot recovery");
    QTRY_COMPARE_WITH_TIMEOUT(queueEvidence()->value("queued").toInt(),0,5000);
    ingress.stop();
    const auto offlineAt=QDateTime::currentDateTimeUtc();
    emitRound(3);
    QTRY_COMPARE_WITH_TIMEOUT(queueEvidence()->value("queued").toInt(),200,5000);
    QCOMPARE(stored(),400);
    const auto resumeNotBefore=QDateTime::currentDateTimeUtc();
    QVERIFY(ingress.start(settings,{{"project-a","revision-1"}},&error,loader));
    QTRY_COMPARE_WITH_TIMEOUT(stored(),600,20000);
    QVERIFY(ingress.activeSession(u"node-1"));
    QVERIFY(!ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities
        .contains(QStringLiteral("alarmRecoveryAnchorV1")));
    QCOMPARE(ingress.rejectedAlarmAnchors(),quint64(0));
    QCOMPARE(ingress.failedAlarmAnchors(),quint64(0));
    QString id;{QMutexLocker lock(&streamMutex);id=stream;}
    QSet<QString> eventIds,observations;QHash<QString,int> pointCounts;QHash<quint32,int> roundCounts;
    QVector<history::EventHistorySample> diagnosticSamples;
    quint64 expectedSequence=1,after=0;
    const auto expectedSeconds=QDateTime(QDate(2026,9,26),QTime(12,0,0),QTimeZone::UTC).toSecsSinceEpoch();
    for(;;) {
        const auto page=reader.value()->read(u"project-a",u"node-1",id,after,100);QVERIFY(page);
        if(page.value().isEmpty())break;
        for(const auto &item:page.value()) {
            ForwardEvent event;QVERIFY(EventBatchCodec::decodeEvent(item.toObject(),&event));
            QCOMPARE(event.sequence,expectedSequence++);
            QVERIFY(!eventIds.contains(event.eventId));eventIds.insert(event.eventId);
            QVERIFY(event.pointId && event.bindingId && event.value && event.sourceTime);
            QVERIFY(bindings.contains(*event.pointId));
            QCOMPARE(*event.bindingId,bindings.value(*event.pointId).bindingId);
            QCOMPARE(event.channelId,QStringLiteral("input"));
            QCOMPARE(event.effectiveConfigRevision,QStringLiteral("revision-1"));
            if (*event.pointId=="point-1") diagnosticSamples.push_back({{"project-a","node-1",id},item.toObject()});
            QCOMPARE(event.kind,ForwardEventKind::PointTransition);
            QCOMPARE(event.origin,EventOrigin::Live);
            QVERIFY(event.sourceGeneration>0);
            QCOMPARE(event.sourceTime->instant.seconds,expectedSeconds);
            QCOMPARE(event.sourceTime->precision,TimePrecision::Millisecond);
            QVERIFY(event.sourceTime->trusted);
            const quint32 nanos=event.sourceTime->instant.nanos;
            QVERIFY(nanos>=1000000 && nanos<=3000000 && nanos%1000000==0);
            QVERIFY(event.receivedTime.seconds!=event.sourceTime->instant.seconds
                || event.receivedTime.nanos!=nanos);
            const QString observation=QStringLiteral("%1:%2").arg(*event.pointId).arg(nanos);
            QVERIFY(!observations.contains(observation));observations.insert(observation);
            ++pointCounts[*event.pointId];++roundCounts[nanos];
            bool pointNumberValid=false;const int pointNumber=event.pointId->mid(6).toInt(&pointNumberValid);
            QVERIFY(pointNumberValid && pointNumber>=1 && pointNumber<=200);
            QVERIFY(std::holds_alternative<bool>(*event.value));
            QCOMPARE(std::get<bool>(*event.value),bool((pointNumber+int(nanos/1000000))%2));
            QCOMPARE(event.quality.validity,Validity::Good);
            QCOMPARE(event.quality.freshness,Freshness::Fresh);
            QVERIFY(event.quality.raw);QCOMPARE(event.quality.raw->protocol,QStringLiteral("iec104"));
            after=event.sequence;
        }
    }
    QCOMPARE(expectedSequence,quint64(601));QCOMPARE(eventIds.size(),600);QCOMPARE(observations.size(),600);
    QCOMPARE(pointCounts.size(),200);QCOMPARE(roundCounts.size(),3);
    for(int point=1;point<=200;++point)QCOMPARE(pointCounts.value(QStringLiteral("point-%1").arg(point)),3);
    for(quint32 nanos:{1000000u,2000000u,3000000u})QCOMPARE(roundCounts.value(nanos),200);
    QCOMPARE(diagnosticSamples.size(),3);
    auto history=MySqlEventHistorySampleRepository::connect(db,{});QVERIFY(history);
    QVERIFY(history.value()->appendBatch(diagnosticSamples));
    const auto audit=history.value()->query(u"project-a",u"point-1",
        {offlineAt.toSecsSinceEpoch()-30,0},{QDateTime::currentDateTimeUtc().toSecsSinceEpoch()+1,0},10);
    QVERIFY(audit);QCOMPARE(audit.value().size(),3);
    const auto backfill=audit.value().last();
    QVERIFY(backfill.centerIngestedAt);
    const auto received=backfill.event["receivedTime"].toObject();
    const auto receivedMs=received["seconds"].toString().toLongLong()*1000+received["nanos"].toInt()/1000000;
    QVERIFY(receivedMs>=offlineAt.toMSecsSinceEpoch());
    QVERIFY(receivedMs<resumeNotBefore.toMSecsSinceEpoch());
    QVERIFY(backfill.centerIngestedAt->seconds*1000+backfill.centerIngestedAt->nanos/1000000>=resumeNotBefore.toMSecsSinceEpoch());
    QVERIFY(connections.size()>=2);
    qInfo()<<"Managed SOE ingress evidence: 200 offline events returned; one selected point's stored timestamps verified";
    phase=QStringLiteral("durable receipt drain");
    auto queued=[&] {const auto state=queueEvidence();return state ? state->value("queued").toInt() : -1;};
    QTRY_COMPARE_WITH_TIMEOUT(queued(),0,5000);
    forward.terminate();QVERIFY(forward.waitForFinished(5000));QCOMPARE(forward.exitCode(),0);
    const auto queue=queueEvidence();QVERIFY(queue);
    QCOMPARE(queue->value("queued"),QJsonValue(0));QCOMPARE(queue->value("streamId"),QJsonValue(id));
    QCOMPARE(queue->value("nextSequence"),QJsonValue("601"));
    QCOMPARE(queue->value("ackNextSequence"),QJsonValue("601"));
    QCOMPARE(queue->value("hasCheckpoint"),QJsonValue(true));
    ingress.stop();device.stop();
    phase=QStringLiteral("completed");
}
QTEST_GUILESS_MAIN(EventDeliveryTest)
#include "test_forward_event_delivery.moc"
