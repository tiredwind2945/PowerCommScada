#include "durableobservationqueue.h"
#include "managedobservationsender.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QtTest>
#include <cstdio>
using PowerCommForwarder::DurableObservationQueue;
namespace R=PowerComm::ForwardWire::Recovery;
namespace {
QJsonObject context(){return {{"projectId","project-1"},{"nodeId","node-1"},{"configRevision","revision-1"},{"captureId","capture-1"},{"monotonicEpoch","epoch-1"}};}
QJsonObject point(){return {{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence","1"},
    {"value",QJsonObject{{"kind","uint64"},{"value","18446744073709551615"}}},
    {"quality",QJsonObject{{"validity","suspect"},{"freshness","fresh"},{"test",true},{"substituted",false},{"raw",QJsonObject{{"protocol","iec104"},{"bits","255"}}}}},
    {"sourceTime",QJsonObject{{"seconds","1720000000"},{"nanos",123000000},{"precision","millisecond"},{"trust","untrusted"}}},
    {"receivedTime",QJsonObject{{"seconds","1720000001"},{"nanos",456000000}}}};}
bool open(DurableObservationQueue &q,const QString &path){QSignalSpy s(&q,&DurableObservationQueue::ready);q.open(path);return (s.size()||s.wait(3000))&&s[0][0].toBool();}
QString begin(DurableObservationQueue &q,int version=1){QSignalSpy s(&q,&DurableObservationQueue::captureStarted);if(!q.beginCapture(context(),version)||(!s.size()&&!s.wait(3000)))return {};return s[0][0].toString();}
QJsonObject proof(quint64 store=9,quint64 mono=100000000){return {{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds","1720000001"},{"nanos",0}}},{"previousSequence","0"},{"previousMonotonicNanos","0"},{"nodeState","running"},{"sources",QJsonArray{QJsonObject{{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"lastRawSequence","0"},{"lastStoreSequence",QString::number(store)},{"lastMonotonicNanos",QString::number(mono)},{"validity","valid"}}}},{"channels",QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","1"},{"state","running"}}}}};}
QJsonArray page(DurableObservationQueue &q,const QString &id){QSignalSpy s(&q,&DurableObservationQueue::pageReady);q.requestPage("request-1",id);if(!s.size()&&!s.wait(3000))return {};return s[0][1].toJsonObject()["records"].toArray();}
}
class DurableObservationTests:public QObject{
    Q_OBJECT
private slots:
    void durableIdentityTypesAndReceipt();
    void capacityAndInvalidInputCloseCaptureWithGap();
    void processKillCreatesInterruptionGap();
    void stoppedBackupRestorePreservesCompleteEvidence();
    void validationRejectsLossyValuesAndClockForms();
    void cursorFencesExactlyTheAcceptedPrefix();
    void senderDeletesOnlyOnExactDurableReceipt();
    void v2ClockFenceLinksCursorAndAckedOrigins();
    void v2ClockStallExplicitGapAndSenderVersion();
    void v2BacklogSuspendsForV1PeerWithoutDiscardOrDeadlineFailure();
    void schema1DatabaseMigratesWithoutRelabeling();
};
void DurableObservationTests::durableIdentityTypesAndReceipt(){
    QTemporaryDir dir;QString stream;{
        DurableObservationQueue q;QVERIFY(open(q,dir.filePath("observations.db")));stream=begin(q);QVERIFY(!stream.isEmpty());
        QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,123456789));QTRY_COMPARE(stored.size(),1);
        const auto rows=page(q,stream);QCOMPARE(rows.size(),2);QCOMPARE(rows[0].toObject()["reason"].toString(),QString("captureStarted"));
        QCOMPARE(rows[1].toObject()["point"].toObject(),point());QCOMPARE(rows[1].toObject()["monotonicNanos"].toString(),QString("123456789"));
        QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,3,"checkpoint-1");QTRY_COMPARE(ack.size(),1);QVERIFY(page(q,stream).isEmpty());
    }
    DurableObservationQueue q;QVERIFY(open(q,dir.filePath("observations.db")));const auto rows=page(q,stream);QCOMPARE(rows.size(),1);QCOMPARE(rows[0].toObject()["reason"].toString(),QString("captureStopped"));
}
void DurableObservationTests::capacityAndInvalidInputCloseCaptureWithGap(){
    QTemporaryDir dir;DurableObservationQueue q({1,1024*1024,256});QVERIFY(open(q,dir.filePath("limited.db")));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);QVERIFY(q.observe(point(),2,101));QTRY_COMPARE(stored.size(),2);
    auto rows=page(q,stream);QCOMPARE(rows.size(),3);QCOMPARE(rows.last().toObject()["reason"].toString(),QString("capacityExceeded"));QVERIFY(!q.status()["captureActive"].toBool());
    const auto next=begin(q);QVERIFY(!next.isEmpty());QVERIFY(q.observe(point(),2,200));QTRY_VERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::processKillCreatesInterruptionGap(){
    QTemporaryDir dir;const auto path=dir.filePath("crash.db");QProcess child;child.setProgram(QCoreApplication::applicationFilePath());child.setArguments({"--crash-writer",path});child.start();QVERIFY(child.waitForStarted(3000));
    QByteArray output;for(int i=0;i<30&&!output.contains('\n');++i){child.waitForReadyRead(100);output+=child.readAllStandardOutput();}const auto stream=QString::fromUtf8(output.trimmed());QVERIFY2(!stream.isEmpty(),child.readAllStandardError());
    child.kill();QVERIFY(child.waitForFinished(3000));DurableObservationQueue q;QVERIFY(open(q,path));const auto rows=page(q,stream);QCOMPARE(rows.size(),3);
    QCOMPARE(rows[1].toObject()["point"].toObject(),point());QCOMPARE(rows[2].toObject()["reason"].toString(),QString("processInterrupted"));QCOMPARE(rows[2].toObject()["sequence"].toString(),QString("3"));QVERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::stoppedBackupRestorePreservesCompleteEvidence(){
    QTemporaryDir original,restored;QString stream;
    {
        DurableObservationQueue q;QVERIFY(open(q,original.filePath("observations.db")));stream=begin(q);QVERIFY(!stream.isEmpty());
        QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,123456789));QTRY_COMPARE(stored.size(),1);
    }
    // Deployment backup stops the service and copies every data file. Restore
    // to a different directory to ensure no original SQLite sidecar is used.
    const auto files=QDir(original.path()).entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot);QVERIFY(files.contains("observations.db"));
    for(const auto &file:files){QVERIFY(QFile::copy(original.filePath(file),restored.filePath(file)));QFile source(original.filePath(file)),copy(restored.filePath(file));QVERIFY(source.open(QIODevice::ReadOnly));QVERIFY(copy.open(QIODevice::ReadOnly));QCOMPARE(copy.readAll(),source.readAll());}
    {
        DurableObservationQueue q;QVERIFY(open(q,restored.filePath("observations.db")));const auto rows=page(q,stream);QCOMPARE(rows.size(),3);
        QCOMPARE(rows[0].toObject()["reason"].toString(),QString("captureStarted"));QCOMPARE(rows[1].toObject()["point"].toObject(),point());
        QCOMPARE(rows[1].toObject()["storeSequence"].toString(),QString("9"));QCOMPARE(rows[1].toObject()["monotonicNanos"].toString(),QString("123456789"));
        QCOMPARE(rows[2].toObject()["reason"].toString(),QString("captureStopped"));QCOMPARE(rows[2].toObject()["sequence"].toString(),QString("3"));QVERIFY(!q.status()["captureActive"].toBool());
        QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,4,"restored-checkpoint");QTRY_COMPARE(ack.size(),1);QVERIFY(page(q,stream).isEmpty());
    }
    DurableObservationQueue q;QVERIFY(open(q,restored.filePath("observations.db")));QVERIFY(page(q,stream).isEmpty());const auto next=begin(q);QVERIFY(!next.isEmpty());QVERIFY(next!=stream);
}
void DurableObservationTests::validationRejectsLossyValuesAndClockForms(){
    auto p=point();QVERIFY(R::point(p));auto v=p["value"].toObject();v["value"]=18446744073709551615.;p["value"]=v;QVERIFY(!R::point(p));
    p=point();v=p["sourceTime"].toObject();v["nanos"]=123;p["sourceTime"]=v;QVERIFY(!R::point(p));
    p=point();p["sourceGeneration"]="01";QVERIFY(!R::point(p));
}
void DurableObservationTests::cursorFencesExactlyTheAcceptedPrefix(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("fence.db")));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QSignalSpy cursors(&q,&DurableObservationQueue::cursorReady);QVERIFY(q.observe(point(),9,100));QVERIFY(q.requestCursor("fence-1",9,100));QVERIFY(q.observe(point(),10,200));QTRY_COMPARE(cursors.size(),1);
    const auto frozen=cursors[0][1].toJsonObject();QCOMPARE(frozen["streamId"].toString(),stream);QCOMPARE(frozen["nextSequence"].toString(),QString("3"));QCOMPARE(frozen["lastStoreSequence"].toString(),QString("9"));QCOMPARE(frozen["monotonicNanos"].toString(),QString("100"));
    QCOMPARE(page(q,stream).size(),3);q.invalidate();QVERIFY(q.requestCursor("invalid-fence",10,200));QTRY_COMPARE(cursors.size(),2);QVERIFY(cursors[1][1].toJsonObject().contains("errorCode"));
}
void DurableObservationTests::senderDeletesOnlyOnExactDurableReceipt(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("sender.db")));const auto stream=begin(q);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,100));QTRY_COMPARE(stored.size(),1);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities.insert("recoveryObservationsV1");
    QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),1);QVERIFY(R::batch(sent[0]));auto ack=R::receipt(sent[0],"checkpoint-1",3);auto invalid=ack;invalid["level"]="received";QVERIFY(!sender.acknowledge(invalid));invalid=ack;invalid["sessionEpoch"]="8";QVERIFY(!sender.acknowledge(invalid));QCOMPARE(page(q,stream).size(),2);
    QVERIFY(sender.acknowledge(ack));QTRY_VERIFY(page(q,stream).isEmpty());QVERIFY(!sender.acknowledge(ack));
}
void DurableObservationTests::v2ClockFenceLinksCursorAndAckedOrigins(){QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("v2.db")));const auto stream=begin(q,2);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),9,200000000));QTRY_COMPARE(stored.size(),2);auto rows=page(q,stream);QCOMPARE(rows.size(),3);auto f=rows[2].toObject();QVERIFY(R::record(f));QCOMPARE(f["schemaVersion"],QJsonValue(2));QCOMPARE(f["fence"].toObject()["sources"].toArray()[0].toObject()["lastRawSequence"],QJsonValue("2"));
 QSignalSpy cursors(&q,&DurableObservationQueue::cursorReady);QVERIFY(q.requestCursor("v2-frozen",9,250000000,proof()));QTRY_COMPARE(cursors.size(),1);const auto cursor=cursors[0][1].toJsonObject();QCOMPARE(cursor["nextSequence"],QJsonValue("5"));QCOMPARE(cursor["monotonicNanos"],QJsonValue("250000000"));rows=page(q,stream);QCOMPARE(rows[3].toObject()["fence"].toObject()["previousSequence"],QJsonValue("3"));
 QSignalSpy acknowledged(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,5,"checkpoint-2");QTRY_COMPARE(acknowledged.size(),1);QVERIFY(page(q,stream).isEmpty());QVERIFY(q.fence(proof(),9,300000000));QTRY_COMPARE(stored.size(),4);rows=page(q,stream);QCOMPARE(rows.size(),1);QCOMPARE(rows[0].toObject()["fence"].toObject()["previousSequence"],QJsonValue("4"));QCOMPARE(rows[0].toObject()["fence"].toObject()["sources"].toArray()[0].toObject()["lastRawSequence"],QJsonValue("2"));
}
void DurableObservationTests::v2ClockStallExplicitGapAndSenderVersion(){QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("v2-gap.db")));const auto stream=begin(q,2);QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),9,200000000));QTRY_COMPARE(stored.size(),2);
 PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={"recoveryObservationsV1","recoveryObservationsV2"};QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView b){sent.append(QJsonDocument::fromJson(b.toByteArray()).object());return true;});QTRY_COMPARE(sent.size(),1);QCOMPARE(sent[0]["schemaVersion"],QJsonValue(2));auto wrong=R::receipt(sent[0],"checkpoint-2",4);wrong["schemaVersion"]=1;QVERIFY(!sender.acknowledge(wrong));sender.suspend();
 QVERIFY(q.observe(point(),10,1200000001));QTRY_VERIFY(!q.status()["captureActive"].toBool());const auto rows=page(q,stream);QCOMPARE(rows.size(),4);QCOMPARE(rows.last().toObject()["kind"],QJsonValue("gap"));QCOMPARE(rows.last().toObject()["reason"],QJsonValue("sourceDiscontinuity"));QCOMPARE(rows.last().toObject()["schemaVersion"],QJsonValue(2));
}
void DurableObservationTests::v2BacklogSuspendsForV1PeerWithoutDiscardOrDeadlineFailure(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("unsupported-peer.db")));
    const auto stream=begin(q,2);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored),deleted(&q,&DurableObservationQueue::acknowledged);
    QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),9,200000000));QTRY_COMPARE(stored.size(),2);
    q.invalidate();QTRY_COMPARE(stored.size(),3);QVERIFY(!q.status()["captureActive"].toBool());
    const auto original=page(q,stream);QCOMPARE(original.size(),4);
    const auto originalBytes=QJsonDocument(original).toJson(QJsonDocument::Compact);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;
    welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={"recoveryObservationsV1"};
    QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender v1(&q,welcome,"project-1",[&](QByteArrayView b){sent.append(QJsonDocument::fromJson(b.toByteArray()).object());return true;});
    QSignalSpy suspended(&v1,&PowerCommForwarder::Scada::ManagedObservationSender::transportSuspended),failed(&v1,&PowerCommForwarder::Scada::ManagedObservationSender::failed);
    QTRY_COMPARE(suspended.size(),1);QCOMPARE(suspended[0][0].toString(),QString("RECOVERY_OBSERVATIONS_V2_NOT_NEGOTIATED"));
    QCOMPARE(sent.size(),0);QCOMPARE(failed.size(),0);QCOMPARE(deleted.size(),0);
    // Wait beyond the sender's normal ACK deadline: this is a retained pause,
    // not a deferred failure that would reopen the TLS reconnect loop.
    QTest::qWait(10100);QCOMPARE(failed.size(),0);QCOMPARE(sent.size(),0);
    QCOMPARE(QJsonDocument(page(q,stream)).toJson(QJsonDocument::Compact),originalBytes);
    welcome.negotiatedCapabilities.insert("recoveryObservationsV2");welcome.sessionEpoch=8;
    PowerCommForwarder::Scada::ManagedObservationSender v2(&q,welcome,"project-1",[&](QByteArrayView b){sent.append(QJsonDocument::fromJson(b.toByteArray()).object());return true;});
    QSignalSpy v2Failed(&v2,&PowerCommForwarder::Scada::ManagedObservationSender::failed);
    QTRY_COMPARE(sent.size(),1);QVERIFY(R::batch(sent[0]));QCOMPARE(sent[0]["schemaVersion"],QJsonValue(2));
    QCOMPARE(QJsonDocument(sent[0]["records"].toArray()).toJson(QJsonDocument::Compact),originalBytes);
    const auto receipt=R::receipt(sent[0],"checkpoint-v2",5);
    QVERIFY(!v1.acknowledge(receipt));QCOMPARE(deleted.size(),0);
    auto wrong=receipt;wrong["sessionEpoch"]="7";QVERIFY(!v2.acknowledge(wrong));
    QCOMPARE(QJsonDocument(page(q,stream)).toJson(QJsonDocument::Compact),originalBytes);
    QVERIFY(v2.acknowledge(receipt));QTRY_COMPARE(deleted.size(),1);QVERIFY(page(q,stream).isEmpty());QCOMPARE(v2Failed.size(),0);
}
void DurableObservationTests::schema1DatabaseMigratesWithoutRelabeling(){QTemporaryDir dir;const auto path=dir.filePath("old.db");const auto name=QUuid::createUuid().toString();{auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());QSqlQuery q(db);QVERIFY(q.exec("CREATE TABLE recovery_observation_streams(stream_id TEXT PRIMARY KEY,context_bytes BLOB NOT NULL,next_sequence INTEGER NOT NULL,ack_next_sequence INTEGER NOT NULL DEFAULT 1,checkpoint_id TEXT,last_store_sequence TEXT NOT NULL,last_monotonic_nanos TEXT NOT NULL,unclean INTEGER NOT NULL)"));QVERIFY(q.exec("CREATE TABLE recovery_observations(stream_id TEXT NOT NULL REFERENCES recovery_observation_streams(stream_id),sequence INTEGER NOT NULL,record_bytes BLOB NOT NULL,record_sha256 TEXT NOT NULL,payload_bytes INTEGER NOT NULL,PRIMARY KEY(stream_id,sequence))"));QVERIFY(q.exec("PRAGMA user_version=1"));QJsonObject record{{"schemaVersion",1},{"streamId","old-stream"},{"sequence","1"},{"context",context()},{"kind","gap"},{"storeSequence","0"},{"monotonicNanos","0"},{"point",QJsonValue::Null},{"reason","captureStarted"}};const auto bytes=R::encode(record);q.prepare("INSERT INTO recovery_observation_streams VALUES('old-stream',?,2,1,NULL,'0','0',1)");q.addBindValue(R::encode(context()));QVERIFY(q.exec());q.prepare("INSERT INTO recovery_observations VALUES('old-stream',1,?,?,?)");q.addBindValue(bytes);q.addBindValue(R::digest(record));q.addBindValue(bytes.size());QVERIFY(q.exec());q.finish();db.close();}QSqlDatabase::removeDatabase(name);DurableObservationQueue q;QVERIFY(open(q,path));const auto rows=page(q,"old-stream");QCOMPARE(rows.size(),2);QCOMPARE(rows[0].toObject()["schemaVersion"],QJsonValue(1));QCOMPARE(rows[1].toObject()["schemaVersion"],QJsonValue(1));QCOMPARE(rows[1].toObject()["reason"],QJsonValue("processInterrupted"));QVERIFY(!rows[1].toObject().contains("fence"));QVERIFY(!begin(q,2).isEmpty());}
int main(int argc,char **argv){QCoreApplication app(argc,argv);if(app.arguments().size()==3&&app.arguments()[1]=="--crash-writer"){
    DurableObservationQueue q;QObject::connect(&q,&DurableObservationQueue::ready,&app,[&](bool ok){if(!ok){app.exit(2);return;}q.beginCapture(context());});
    QObject::connect(&q,&DurableObservationQueue::captureStarted,&app,[&](const QString &){q.observe(point(),9,123456789);});
    QObject::connect(&q,&DurableObservationQueue::stored,&app,[&](const QString &id,quint64 n){if(n==2){std::printf("%s\n",id.toUtf8().constData());std::fflush(stdout);}});
    q.open(app.arguments()[2]);QTimer::singleShot(15000,&app,[&]{app.exit(3);});return app.exec();}
    DurableObservationTests tests;return QTest::qExec(&tests,argc,argv);}
#include "durable_observation_queue_tests.moc"
