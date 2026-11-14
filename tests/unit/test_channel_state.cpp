#include "powercommscada/app/ForwardChannelStateMonitor.h"
#include <QTest>
using namespace powercommscada::app;
using namespace PowerComm::ForwardWire;
namespace {
QJsonObject batch(quint64 sequence=1,quint64 epoch=7,QString state="running",quint64 generation=1) {
    return {{"requestId","11111111-2222-4333-8444-555555555555"},{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},{"projectId","project"},
        {"nodeId","node"},{"instanceId","instance"},{"sessionEpoch",QString::number(epoch)},
        {"configRevision","revision"},{"sequence",QString::number(sequence)},
        {"sampledTime",QJsonObject{{"seconds","-9223372036854775808"},{"nanos",999999999}}},
        {"channels",QJsonArray{QJsonObject{{"channelId","channel"},{"generation",QString::number(generation)},{"state",state}}}}};
}
}
class ChannelStateTest:public QObject {
    Q_OBJECT
private slots:
    void strictWireBoundsAndOriginalValues() {
        const auto value=batch();QVERIFY(validChannelStateBatch(value));
        const auto evidence=channelEvidence(value,value["channels"].toArray()[0].toObject());QVERIFY(validChannelEvidence(evidence));
        QCOMPARE(evidence["sampledTime"].toObject()["seconds"],QJsonValue("-9223372036854775808"));
        for(const auto &field:{QString("protocolVersion"),QString("sequence"),QString("sessionEpoch"),QString("schemaVersion")}){
            auto invalid=value;invalid[field]=field=="schemaVersion"?QJsonValue(2):QJsonValue(1);QVERIFY(!validChannelStateBatch(invalid));
        }
        auto bad=value;bad["approved"]=true;QVERIFY(!validChannelStateBatch(bad));
        bad=value;bad["projectId"]="project\n";QVERIFY(!validChannelStateBatch(bad));
        bad=value;bad["sequence"]="18446744073709551616";QVERIFY(!validChannelStateBatch(bad));
        bad=value;auto rows=bad["channels"].toArray();rows.append(rows[0]);bad["channels"]=rows;QVERIFY(!validChannelStateBatch(bad));
        QVERIFY(!validChannelStateBatch(batch(1,7,"running",0)));QVERIFY(validChannelStateBatch(batch(1,7,"unavailable",0)));
        QVERIFY(!validChannelStateBatch(batch(1,7,"unavailable",1)));
        QJsonArray maximum;for(int i=0;i<1024;++i)maximum.append(QJsonObject{{"channelId",QString("c-%1").arg(i)},{"generation","1"},{"state","stopped"}});
        bad=value;bad["channels"]=maximum;QVERIFY(validChannelStateBatch(bad));maximum.append(QJsonObject{{"channelId","extra"},{"generation","1"},{"state","running"}});bad["channels"]=maximum;QVERIFY(!validChannelStateBatch(bad));
    }
    void runtimeStatisticsExpireAndCannotLeakIntoAlarmEvidence() {
        auto value=batch();const QJsonObject row{{"channelId","channel"},{"generation","1"},{"state","running"},{"receivedPoints","18446744073709551615"},
            {"submittedRequests","0"},{"completedRequests","0"},{"failedRequests","0"},{"queuedRequests",0},{"lastReceiveTime",QJsonValue::Null},{"lastSubmitTime",QJsonValue::Null},
            {"udp",QJsonObject{{"sentDatagrams","7"},{"rejectedRequests","2"},{"lastSendTime","2026-11-01T00:00:00.000Z"}}}};
        value["runtimeStatistics"]=QJsonArray{row};QVERIFY(validChannelStateBatch(value));
        const auto evidence=channelEvidence(value,value["channels"].toArray()[0].toObject());QVERIFY(validChannelEvidence(evidence));QVERIFY(!evidence.contains("runtimeStatistics"));
        qint64 now=100;ForwardChannelStateMonitor monitor([&]{return now;});QVERIFY(monitor.reset({"node"}));QVERIFY(monitor.begin("node",7));QVERIFY(monitor.accept(value,1000));
        auto read=[&]{return monitor.runtime(u"node",u"project",u"revision");};
        QCOMPARE(read()["status"],QJsonValue("current"));QCOMPARE(read()["validForMillis"],QJsonValue(5000));QCOMPARE(read()["runtimeStatistics"],value["runtimeStatistics"]);
        QCOMPARE(monitor.runtime(u"node",u"project",u"other")["status"],QJsonValue("unknown"));
        now+=5000;QCOMPARE(read()["status"],QJsonValue("stale"));monitor.invalidate("node",7,true);QCOMPARE(read()["reason"],QJsonValue("configuration_changed"));
        QVERIFY(monitor.begin("node",8));QCOMPARE(read()["status"],QJsonValue("unknown"));
        auto bad=row;bad["receivedPoints"]=1;value["runtimeStatistics"]=QJsonArray{bad};QVERIFY(!validChannelStateBatch(value));
        value["runtimeStatistics"]=QJsonArray{row,row};QVERIFY(!validChannelStateBatch(value));
    }
    void networkStatisticsAreClosedBoundedAndStrippedFromAlarmEvidence(){
        auto value=batch();auto row=value["channels"].toArray()[0].toObject();
        for(const auto key:{"receivedPoints","submittedRequests","completedRequests","failedRequests"})row[key]="0";
        row["queuedRequests"]=0;row["lastReceiveTime"]=QJsonValue::Null;row["lastSubmitTime"]=QJsonValue::Null;row["udp"]=QJsonValue::Null;
        QJsonObject network{{"protocol","iec104"},{"role","client"},{"receivedBytes","18446744073709551615"},
            {"sentBytes","0"},{"reconnectCount","0"},{"errorCount","0"},{"timedOutRequests","0"},{"cancelledRequests","0"},
            {"droppedRequests","0"},{"inFlightRequests",1},{"lastErrorCode","protocol_failure"}};
        row["network"]=network;value["runtimeStatistics"]=QJsonArray{row};QVERIFY(validChannelStateBatch(value));QVERIFY(hasNetworkDiagnostics(value["runtimeStatistics"]));
        QVERIFY(!channelEvidence(value,value["channels"].toArray()[0].toObject()).contains("runtimeStatistics"));
        ForwardChannelStateMonitor monitor;QVERIFY(monitor.reset({"node"}));QVERIFY(monitor.begin("node",7));QVERIFY(monitor.accept(value));
        const auto publicRows=monitor.runtime(u"node",u"project",u"revision")["runtimeStatistics"].toArray();QCOMPARE(publicRows.size(),1);QVERIFY(!publicRows[0].toObject().contains("network"));
        for(const auto &change:QList<QPair<QString,QJsonValue>>{{"receivedBytes","18446744073709551616"},{"lastErrorCode","raw/path/token"},{"inFlightRequests",true},{"inFlightRequests",1000001},{"message","secret"}}){
            auto bad=network;bad[change.first]=change.second;row["network"]=bad;value["runtimeStatistics"]=QJsonArray{row};QVERIFY(!validChannelStateBatch(value));
        }
    }
    void monoExpiryAndSessionReplacementNeverInventDisconnect() {
        qint64 now=100;ForwardChannelStateMonitor monitor([&]{return now;});QVERIFY(monitor.reset({"node"}));
        auto read=[&]{return monitor.read(u"node",u"project",u"revision",u"channel");};
        QCOMPARE(read()["status"],QJsonValue("unknown"));QVERIFY(monitor.begin("node",7));QVERIFY(monitor.accept(batch()));
        QCOMPARE(read()["status"],QJsonValue("current"));QCOMPARE(read()["validForMillis"],QJsonValue(6000));
        QVERIFY(monitor.accept(batch(2),1500));QCOMPARE(read()["validForMillis"],QJsonValue(4500));
        QVERIFY(!monitor.accept(batch(3),2000));QVERIFY(monitor.accept(batch(3)));
        now+=5999;QCOMPARE(read()["validForMillis"],QJsonValue(1));now++;QCOMPARE(read()["reason"],QJsonValue("expired"));
        QCOMPARE(read()["evidence"].toObject()["channel"].toObject()["state"],QJsonValue("running"));
        QVERIFY(monitor.accept(batch(4,7,"disconnected")));QCOMPARE(read()["status"],QJsonValue("current"));
        monitor.invalidate("node",6);QCOMPARE(read()["status"],QJsonValue("current"));
        monitor.invalidate("node",7);QCOMPARE(read()["reason"],QJsonValue("session_unavailable"));
        QVERIFY(!monitor.accept(batch(5)));QVERIFY(monitor.begin("node",8));QCOMPARE(read()["status"],QJsonValue("unknown"));
        monitor.invalidate("node",7);QVERIFY(monitor.accept(batch(1,8,"connecting",2)));
        QCOMPARE(read()["evidence"].toObject()["sessionEpoch"],QJsonValue("8"));
        monitor.invalidate("node",8,true);QCOMPARE(read()["reason"],QJsonValue("configuration_changed"));
        QVERIFY(monitor.reset());QCOMPARE(read()["status"],QJsonValue("unknown"));
    }
    void scopeSequenceGenerationAndCapacityAreFailClosed() {
        qint64 now=100;ForwardChannelStateMonitor monitor([&]{return now;},1);QVERIFY(monitor.reset({"node","other"}));QVERIFY(monitor.begin("node",7));
        QVERIFY(monitor.accept(batch(2,7,"stopped",2)));QVERIFY(!monitor.accept(batch(2,7,"running",3)));
        QVERIFY(!monitor.accept(batch(3,7,"running",1)));QVERIFY(monitor.accept(batch(3,7,"unavailable",0)));
        QVERIFY(!monitor.accept(batch(4,7,"running",1)));QVERIFY(monitor.accept(batch(4,7,"running",3)));
        QCOMPARE(monitor.read(u"node",u"project",u"other-revision",u"channel")["status"],QJsonValue("unknown"));
        QCOMPARE(monitor.read(u"node",u"other-project",u"revision",u"channel")["status"],QJsonValue("unknown"));
        auto big=batch(5,7,"running",4);auto rows=big["channels"].toArray();rows.append(QJsonObject{{"channelId","c2"},{"generation","1"},{"state","running"}});big["channels"]=rows;
        QVERIFY(!monitor.accept(big));QCOMPARE(monitor.stats().droppedBatches,quint64(1));QCOMPARE(monitor.stats().entries,0);
        QCOMPARE(monitor.read(u"node",u"project",u"revision",u"channel")["status"],QJsonValue("unknown"));
        QVERIFY(monitor.accept(batch(6,7,"running",4)));QCOMPARE(monitor.stats().entries,1);QVERIFY(monitor.stats().encodedBytes>0);
        now=1;QCOMPARE(monitor.read(u"node",u"project",u"revision",u"channel")["reason"],QJsonValue("expired"));
    }
};
QTEST_APPLESS_MAIN(ChannelStateTest)
#include "test_channel_state.moc"
