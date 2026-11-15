#include "powercommscada/app/ProtocolEventAudit.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "infrastructure/durableprotocolqueue.h"
#include "integration/scada/protocoleventcollector.h"
#include "../support/ProtocolEventFixture.h"
#include <QTest>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QFile>
using namespace powercommscada;
namespace P=PowerComm::ForwardWire::ProtocolEvents;
using PowerCommForwarder::DurableProtocolQueue;
class ProtocolEventPipelineTest:public QObject {
    Q_OBJECT
private slots:
    void closedWireAndCanonicalEvidence(){
        auto e=protocolEventFixture();QVERIFY(P::event(e));auto b=protocolBatchFixture({e});QVERIFY(P::batch(b));
        auto otherRevision=e;otherRevision["configRevision"]="revision-next";QVERIFY(P::incident(otherRevision)!=e["incidentId"].toString());
        auto bad=e;bad["errorText"]="secret";QVERIFY(!P::event(bad));bad=e;bad["sourceSequence"]=9007199254740993.0;QVERIFY(!P::event(bad));
        bad=e;bad["kind"]="capture";QVERIFY(!P::event(bad));
        bad=e;bad["incidentId"]=P::uuid();QVERIFY(!P::event(bad));bad=e;bad["kind"]="gap";bad["phase"]="admission_gap";QVERIFY(!P::event(bad));
        auto copy=b;copy["events"]=QJsonArray{e,e};QVERIFY(!P::batch(copy));copy=b;copy["events"]=QJsonArray{e,protocolEventFixture("other-project","node-1",2)};QVERIFY(!P::batch(copy));
        identity::audit::PreparedAuditEvent r;QString error;QVERIFY2(app::prepareProtocolEventAudit(e,&r,&error),qPrintable(error));QVERIFY(identity::audit::AuditWriter::verify(r));
        QCOMPARE(r.stableId,e["eventId"].toString());QCOMPARE(r.event.details["sampledNanos"].toInt(),999999999);QCOMPARE(r.event.context.sourceId,e["incidentId"].toString());
        QCOMPARE(r.event.outcome,QString("success")); // Disconnect is a fact, not a failed mutation.
        if(const auto path=qEnvironmentVariable("POWERCOMM_TEST_PROTOCOL_EVENT");!path.isEmpty()){QFile f(path);QVERIFY(f.open(QIODevice::WriteOnly));f.write(P::bytes(QJsonObject{{"source",e},{"audit",QJsonDocument::fromJson(identity::audit::AuditWriter::canonicalPayload(r.stableId,r.event)).object()}}));}
    }
    void partialCommitAndLostReceiptKeepStableIdentity(){
        auto a=protocolEventFixture(),b=protocolEventFixture("project-a","node-1",2);const auto batch=protocolBatchFixture({a,b});
        QMap<QString,QByteArray> rows;int count=0;bool failSecond=true;
        auto persist=app::createProtocolEventPersister([&]{return app::AuditJournal::ReliableSink([&](const identity::audit::PreparedAuditEvent &r){
            if(++count==2&&failSecond)return app::AuditJournal::Delivery::Retry;
            if(rows.contains(r.stableId)&&rows[r.stableId]!=r.payloadSha256)return app::AuditJournal::Delivery::Conflict;
            rows[r.stableId]=r.payloadSha256;return app::AuditJournal::Delivery::Committed;});});
        QVERIFY(!persist(batch));QCOMPARE(rows.size(),1);failSecond=false;QVERIFY(persist(batch));QCOMPARE(rows.size(),2);QVERIFY(persist(batch));QCOMPARE(rows.size(),2);
        a["phase"]="running";QVERIFY(!persist(protocolBatchFixture({a})));QCOMPARE(rows.size(),2);
        const auto ack=P::acknowledgement(batch);QCOMPARE(ack["status"],QJsonValue("committed"));QCOMPARE(ack["eventIds"].toArray().size(),2);
    }
    void persistsBackupAndExactAcknowledgement(){
        QTemporaryDir dir;auto a=protocolEventFixture();const auto path=dir.filePath("protocol.db"),backup=dir.filePath("backup.db");
        {
            DurableProtocolQueue q;QSignalSpy ready(&q,&DurableProtocolQueue::ready),stored(&q,&DurableProtocolQueue::stored),pages(&q,&DurableProtocolQueue::pageReady),saved(&q,&DurableProtocolQueue::backedUp);
            q.open(path);QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());QVERIFY(q.enqueue(a));QTRY_COMPARE(stored.size(),1);
            QVERIFY(q.backup(backup));QTRY_COMPARE(saved.size(),1);QVERIFY(saved[0][0].toBool());QVERIFY(!q.backup(backup));
            QVERIFY(q.requestPage("project-a","node-1"));QTRY_COMPARE(pages.size(),1);QCOMPARE(pages[0][0].toJsonArray(),QJsonArray{a});
        }
        {
            DurableProtocolQueue q;QSignalSpy ready(&q,&DurableProtocolQueue::ready),pages(&q,&DurableProtocolQueue::pageReady),ack(&q,&DurableProtocolQueue::acknowledged);q.open(backup);QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());
            auto changed=a;changed["phase"]="running";QVERIFY(q.acknowledge({changed}));QTRY_COMPARE(ack.size(),1);QVERIFY(!ack[0][0].toBool());QCOMPARE(q.status()["count"],QJsonValue("1"));
            QVERIFY(q.acknowledge({a}));QTRY_COMPARE(ack.size(),2);QVERIFY(ack[1][0].toBool());QCOMPARE(q.status()["count"],QJsonValue("0"));
        }
    }
    void rejectsUnknownSchemaAndDamagedBackup(){
        QTemporaryDir dir;
        for(int mode=0;mode<2;++mode){const auto path=dir.filePath(QString::number(mode)+".db");
            {DurableProtocolQueue q;QSignalSpy r(&q,&DurableProtocolQueue::ready),s(&q,&DurableProtocolQueue::stored);q.open(path);QTRY_COMPARE(r.size(),1);QVERIFY(q.enqueue(protocolEventFixture()));QTRY_COMPARE(s.size(),1);}
            const auto name=P::uuid();{auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());QSqlQuery sql(db);QVERIFY(sql.exec(mode==0?"PRAGMA user_version=99":"UPDATE protocol_events SET sha256='bad'"));db.close();}QSqlDatabase::removeDatabase(name);
            DurableProtocolQueue q;QSignalSpy r(&q,&DurableProtocolQueue::ready);q.open(path);QTRY_COMPARE(r.size(),1);QVERIFY(!r[0][0].toBool());QVERIFY(!q.status()["ready"].toBool());
        }
    }

    void destructorFlushesBeforeOwnerStateIsDestroyed(){
        QTemporaryDir dir;const auto path=dir.filePath("pending.db");
        {DurableProtocolQueue q;QSignalSpy ready(&q,&DurableProtocolQueue::ready);q.open(path);QTRY_COMPARE(ready.size(),1);for(int i=1;i<=64;++i)QVERIFY(q.enqueue(protocolEventFixture("project-a","node-1",quint64(i))));}
        DurableProtocolQueue reopened;QSignalSpy ready(&reopened,&DurableProtocolQueue::ready);reopened.open(path);QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());QCOMPARE(reopened.status()["count"],QJsonValue("64"));
    }
    void fullQueueNeverEvictsUnacknowledgedEvidence(){
        QTemporaryDir dir;DurableProtocolQueue q;QSignalSpy ready(&q,&DurableProtocolQueue::ready),rejected(&q,&DurableProtocolQueue::writeRejected),pages(&q,&DurableProtocolQueue::pageReady);q.open(dir.filePath("bounded.db"));QTRY_COMPARE(ready.size(),1);
        QJsonObject first;
        for(int start=1;start<=DurableProtocolQueue::MaximumRows;start+=64){
            for(int i=start;i<start+64;++i){auto e=protocolEventFixture("project-a","node-1",quint64(i));if(i==1)first=e;QVERIFY(q.enqueue(e));}
            QTRY_COMPARE(q.status()["pending"].toInt(),0);
        }
        QCOMPARE(q.status()["count"],QJsonValue(QString::number(DurableProtocolQueue::MaximumRows)));QVERIFY(q.enqueue(protocolEventFixture("project-a","node-1",4097)));QTRY_COMPARE(rejected.size(),1);QCOMPARE(q.status()["count"],QJsonValue("4096"));
        QVERIFY(q.requestPage("project-a","node-1","current-page"));QTRY_COMPARE(pages.size(),1);QCOMPARE(pages[0][0].toJsonArray().first().toObject(),first);QCOMPARE(pages[0][1].toString(),QString("current-page"));
    }
    void capturesIntermediatePhasesAndExcludesSuccessfulPointTraffic(){
        using namespace PowerComm::App;QTemporaryDir dir;DurableProtocolQueue q;QSignalSpy ready(&q,&DurableProtocolQueue::ready),pages(&q,&DurableProtocolQueue::pageReady);q.open(dir.filePath("queue.db"));QTRY_COMPARE(ready.size(),1);
        ProjectRuntime runtime;PowerCommForwarder::Scada::ProtocolEventCollector c(&runtime);c.setQueue(&q);c.setContext("project-a","node-1","revision-3");auto manager=runtime.channelManager();
        ChannelStateSnapshot state;state.channelId={"channel-1"};state.generation=1;
        for(auto phase:{ChannelState::Connecting,ChannelState::Running,ChannelState::Disconnected,ChannelState::Running}){state.state=phase;manager->channelStateChanged(state);}
        RequestOutcome outcome;outcome.id={1};outcome.channelId={"channel-1"};outcome.generation=1;outcome.bindingId={"point-binding"};outcome.disposition=RequestDisposition::Succeeded;
        for(int i=0;i<10000;++i)manager->requestCompleted(outcome);
        outcome.bindingId={};outcome.disposition=RequestDisposition::TimedOut;outcome.effect=EffectCertainty::MayHaveApplied;outcome.error={AppErrorCode::Timeout,"/secret/path",{}, {}};manager->requestCompleted(outcome);
        QVERIFY(q.requestPage("project-a","node-1"));QTRY_COMPARE(pages.size(),1);const auto events=pages[0][0].toJsonArray();QCOMPARE(events.size(),6);
        for(const auto &v:events){QVERIFY(P::event(v.toObject()));QVERIFY(!P::bytes(v.toObject()).contains("/secret"));}
        const auto first=events[1].toObject();QCOMPARE(events[2].toObject()["incidentId"],first["incidentId"]);QCOMPARE(events[3].toObject()["phase"],QJsonValue("disconnected"));QCOMPARE(events[4].toObject()["phase"],QJsonValue("running"));QCOMPARE(events.last().toObject()["effect"],QJsonValue("may_have_applied"));
    }
};
QTEST_GUILESS_MAIN(ProtocolEventPipelineTest)
#include "test_protocol_event_pipeline.moc"
