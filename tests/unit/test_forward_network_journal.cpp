#include "powercommscada/app/ForwardNetworkJournal.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include <powercomm/forwardwire/ChannelState.h>
#include <QTest>
#include <QSemaphore>
#include <thread>
#include <algorithm>
using namespace powercommscada;
using Event=identity::audit::AuditEvent;
namespace {
QJsonObject sample(quint64 sequence=1,quint64 epoch=7,quint64 generation=1,QString state="running",quint64 received=100){
    QJsonObject channel{{"channelId","channel"},{"generation",QString::number(generation)},{"state",state}};
    auto row=channel;row["receivedPoints"]=QString::number(received);row["submittedRequests"]="0";row["completedRequests"]="0";row["failedRequests"]="0";
    row["queuedRequests"]=0;row["lastReceiveTime"]=QJsonValue::Null;row["lastSubmitTime"]=QJsonValue::Null;row["udp"]=QJsonValue::Null;
    row["network"]=QJsonObject{{"protocol","iec104"},{"role","client"},{"receivedBytes",QString::number(received)},
        {"sentBytes","0"},{"reconnectCount","0"},{"errorCount","0"},{"timedOutRequests","0"},{"cancelledRequests","0"},
        {"droppedRequests","0"},{"inFlightRequests",0},{"lastErrorCode","none"}};
    return {{"requestId","11111111-2222-4333-8444-555555555555"},{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},
        {"projectId","project"},{"nodeId","node"},{"instanceId","instance"},{"sessionEpoch",QString::number(epoch)},
        {"configRevision","revision"},{"sequence",QString::number(sequence)},
        {"sampledTime",QJsonObject{{"seconds","-9223372036854775808"},{"nanos",999999999}}},{"channels",QJsonArray{channel}},{"runtimeStatistics",QJsonArray{row}}};
}
void networkCounter(QJsonObject &batch,const QString &key,const QString &value){auto rows=batch["runtimeStatistics"].toArray();auto r=rows[0].toObject();auto n=r["network"].toObject();n[key]=value;r["network"]=n;rows[0]=r;batch["runtimeStatistics"]=rows;}
}
class TestForwardNetworkJournal:public QObject{
    Q_OBJECT
private slots:
    void changesExpiryAndSourceTimeAreFactsNotDisconnectInference(){
        qint64 now=100;QVector<Event> events;bool safe=true;app::ForwardNetworkObservations observed([&](Event e){safe&=identity::audit::validateAuditEvent(e);events.push_back(e);return true;},[&]{return now;});
        QVERIFY(observed.observe(sample(),1000));QCOMPARE(events.size(),1);QCOMPARE(events[0].details["sampledSeconds"],QJsonValue("-9223372036854775808"));
        QVERIFY(!observed.observe(sample(),0));now+=4999;observed.expire();QCOMPARE(events.size(),1);now++;observed.expire();
        QCOMPARE(events.size(),2);QCOMPARE(events.last().action,QString("network.channel.unavailable"));QCOMPARE(events.last().details["toState"],QJsonValue("unknown"));
        QVERIFY(!events.last().details.contains("receivedBytes"));observed.expire();QCOMPARE(events.size(),2);
        QVERIFY(observed.observe(sample(2),0));QCOMPARE(events.last().context.reasonCode,QString("sample_baseline"));
        now+=2000;QVERIFY(observed.observe(sample(3,7,1,"disconnected"),0));QCOMPARE(events.last().action,QString("network.channel.problem"));
        observed.invalidate(u"node",6,u"configuration_changed");const auto count=events.size();
        observed.invalidate(u"node",7,u"configuration_changed");QCOMPARE(events.size(),count+2);QCOMPARE(events.last().details["toState"],QJsonValue("unknown"));
        QCOMPARE(events[events.size()-2].context.reasonCode,QString("sample_window_partial"));QCOMPARE(events[events.size()-2].details["windowDurationMs"],QJsonValue(2000));QVERIFY(safe);
    }
    void windowsKeepUint64AndNeverCrossCounterOrGenerationReset(){
        qint64 now=0;QVector<Event> events;app::ForwardNetworkObservations observed([&](Event e){events.push_back(e);return true;},[&]{return now;});
        const quint64 start=18446744073709550000ULL;QVERIFY(observed.observe(sample(1,7,1,"running",start),0));
        for(int i=1;i<=30;++i){now=i*2000;auto b=sample(i+1,7,1,"running",start+i);networkCounter(b,"timedOutRequests","2");QVERIFY(observed.observe(b,0));}
        QCOMPARE(events.size(),2);const auto window=events.last();QCOMPARE(window.action,QString("network.channel.window.warning"));
        QCOMPARE(window.details["receivedBytes"],QJsonValue("30"));QCOMPARE(window.details["windowDurationMs"],QJsonValue(60000));QCOMPARE(window.details["counterBasis"],QJsonValue("delta"));
        now+=2000;QVERIFY(observed.observe(sample(32,7,1,"running",1),0));QCOMPARE(events.last().action,QString("network.channel.counter_reset"));
        now+=2000;QVERIFY(observed.observe(sample(33,7,2,"running",0),0));QCOMPARE(events.last().context.reasonCode,QString("sample_baseline"));
        QVERIFY(!observed.observe(sample(34,7,1),0));
        auto revision=sample(34,7,1,"running",0);revision["configRevision"]="new-revision";QVERIFY(observed.observe(revision,0));
        QCOMPARE(events.last().context.configRevision,QString("new-revision"));QCOMPARE(events.last().details["counterBasis"],QJsonValue("cumulative"));
        QVERIFY(!observed.observe(sample(35,6),0));
        for(const auto &e:events)QVERIFY(identity::audit::validateAuditEvent(e));
    }
    void wirePrivacyAndTelemetryFallbackAreExplicit(){
        auto b=sample();QVERIFY(PowerComm::ForwardWire::validChannelStateBatch(b));auto rows=b["runtimeStatistics"].toArray();auto r=rows[0].toObject();auto n=r["network"].toObject();
        n["lastErrorCode"]="secret/path/token";r["network"]=n;rows[0]=r;b["runtimeStatistics"]=rows;QVERIFY(!PowerComm::ForwardWire::validChannelStateBatch(b));
        qint64 now=0;QVector<Event> events;app::ForwardNetworkObservations observed([&](Event e){events.push_back(e);return true;},[&]{return now;});
        QVERIFY(!observed.observe(b,0));QVERIFY(events.isEmpty());QVERIFY(observed.observe(sample(),0));
        b=sample(2);b.remove("runtimeStatistics");now=2000;QVERIFY(observed.observe(b,0));QCOMPARE(events.last().details["telemetryCoverage"],QJsonValue("state"));QVERIFY(!events.last().details.contains("receivedBytes"));
        QVERIFY(!observed.observe(sample(3),2000));
    }
    void rejectedRecordsBecomeGapEvidenceAndScopesStayBounded(){
        bool accept=false;QVector<Event> events;app::ForwardNetworkObservations observed([&](Event e){if(!accept)return false;events.push_back(e);return true;},[]{return 0;});
        QVERIFY(!observed.observe(sample(),0));QCOMPARE(observed.stats().recordRejected,quint64(1));accept=true;observed.expire();
        QCOMPARE(events.size(),1);QCOMPARE(events[0].action,QString("network.observation.gap"));QCOMPARE(events[0].details["lostRecords"],QJsonValue("1"));
        for(int i=1;i<128;++i){auto b=sample();b["nodeId"]=QString("node-%1").arg(i);QVERIFY(observed.observe(b,0));}
        auto extra=sample();extra["nodeId"]="extra";QVERIFY(!observed.observe(extra,0));QCOMPARE(observed.stats().capacityRejected,quint64(1));QCOMPARE(observed.stats().scopes,qsizetype(128));
    }
    void blockedSinkCannotBlockIngressAdmission(){
        QSemaphore entered,release;bool first=true;QVector<Event> stored;
        app::AuditJournal journal([&]()->app::AuditJournal::Sink{return [&](const Event &e){if(first){first=false;entered.release();release.acquire();}stored.push_back(e);return true;};});
        const bool started=entered.tryAcquire(1,3000);if(!started)release.release();QVERIFY(started);
        app::ForwardNetworkObservations observed([&](Event e){return journal.append(std::move(e));},[]{return 0;});QSemaphore completed;
        std::thread task([&]{for(int i=0;i<1100;++i){auto b=sample(i+1,7,1,i%2?"running":"disconnected");observed.observe(b,0);}completed.release();});
        const bool finished=completed.tryAcquire(1,5000);release.release();task.join();QVERIFY(finished);
        QVERIFY(observed.stats().recordRejected>0);QTRY_COMPARE_WITH_TIMEOUT(journal.stats().pending,quint64(0),5000);
        observed.expire();journal.stop();QVERIFY(std::any_of(stored.begin(),stored.end(),[](const Event &e){return e.action==u"network.observation.gap";}));
    }
    void channelCapacityNeverEvictsAnUnrelatedScope(){
        app::ForwardNetworkObservations observed([](Event e){return identity::audit::validateAuditEvent(e);},[]{return 0;});
        for(int i=0;i<4;++i){auto b=sample();b.remove("runtimeStatistics");b["nodeId"]=QString("node-%1").arg(i);QJsonArray channels;
            for(int c=0;c<1024;++c)channels.append(QJsonObject{{"channelId",QString("channel-%1").arg(c)},{"generation","1"},{"state","running"}});
            b["channels"]=channels;QVERIFY(observed.observe(b,0));}
        auto b=sample();b["nodeId"]="extra";QVERIFY(!observed.observe(b,0));QCOMPARE(observed.stats().channels,qsizetype(4096));QCOMPARE(observed.stats().scopes,qsizetype(4));
    }
};
QTEST_GUILESS_MAIN(TestForwardNetworkJournal)
#include "test_forward_network_journal.moc"
