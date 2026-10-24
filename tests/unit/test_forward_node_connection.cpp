#include "powercommscada/app/ForwardNodeConnectionMonitor.h"
#include <QTest>
using namespace powercommscada::app;
class ForwardNodeConnectionTest : public QObject {
    Q_OBJECT
private slots:
    void reasonBelongsOnlyToCurrentDisconnectedSession() {
        using Reason = powercommscada::integration::forward_::ForwardSessionCloseReason;
        ForwardNodeConnectionMonitor monitor;
        const auto now = QDateTime::currentDateTimeUtc();
        QVERIFY(monitor.reset({"node"}));
        QVERIFY(monitor.observe("node",1,true,now,Reason::ProtocolRejected));
        QVERIFY(!monitor.read(u"node").json().contains("disconnectReason"));
        QVERIFY(monitor.observe("node",1,false,now,Reason::ConfigurationChanged));
        QCOMPARE(monitor.read(u"node").json()["disconnectReason"].toString(),QString("configuration_changed"));
        QVERIFY(!monitor.observe("node",1,false,now,Reason::TransportDisconnected));
        QCOMPARE(monitor.read(u"node").disconnectReason,Reason::ConfigurationChanged);
        QVERIFY(monitor.observe("node",2,true,now));
        QVERIFY(!monitor.observe("node",1,false,now,Reason::SessionReplaced));
        QVERIFY(!monitor.read(u"node").json().contains("disconnectReason"));
        QVERIFY(monitor.observe("node",2,false,now,Reason::CenterProcessingFailed));
        QCOMPARE(monitor.read(u"node").json()["disconnectReason"].toString(),QString("center_processing_failed"));
        QVERIFY(monitor.reset({"node"}));
        QVERIFY(!monitor.read(u"node").json().contains("disconnectReason"));
    }
    void onlyAdmittedCurrentSessionsChangeEvidence() {
        ForwardNodeConnectionMonitor monitor;
        const auto now=QDateTime::fromMSecsSinceEpoch(100123,Qt::UTC);
        QVERIFY(monitor.reset({"node"}));
        QCOMPARE(monitor.read(u"node").json()["status"].toString(),QString("unknown"));
        QVERIFY(!monitor.observe("node",1,false,now));
        QVERIFY(!monitor.observe("unregistered",1,true,now));
        QVERIFY(!monitor.observe("node",0,true,now));
        QVERIFY(monitor.observe("node",1,true,now));
        QCOMPARE(monitor.read(u"node").json()["status"].toString(),QString("connected"));
        QVERIFY(!monitor.observe("node",1,true,now.addSecs(1)));
        QVERIFY(monitor.observe("node",2,true,now.addSecs(2)));
        QVERIFY(!monitor.observe("node",1,false,now.addSecs(3)));
        QCOMPARE(monitor.read(u"node").sessionEpoch,quint64(2));
        QVERIFY(monitor.observe("node",2,false,now.addSecs(4)));
        QVERIFY(!monitor.observe("node",2,false,now.addSecs(5)));
        QVERIFY(!monitor.observe("node",2,true,now.addSecs(6)));
        QCOMPARE(monitor.read(u"node").json()["status"].toString(),QString("disconnected"));
        QCOMPARE(monitor.read(u"node").json()["observedTime"].toObject()["nanos"].toInt(),123000000);
        QVERIFY(monitor.reset({"node"}));
        QVERIFY(monitor.read(u"node").json()["observedTime"].isNull());
        QVERIFY(!monitor.observe("node",2,false,now));
        QVERIFY(monitor.reset());
        QCOMPARE(monitor.read(u"node").json()["sessionEpoch"].toString(),QString("0"));
    }
    void boundedAndInvalidObservationsFailClosed() {
        ForwardNodeConnectionMonitor monitor;
        QSet<QString> nodes;for(int n=0;n<=ForwardNodeConnectionMonitor::MaximumNodes;++n)nodes.insert(QString::number(n));
        QVERIFY(!monitor.reset(nodes));
        QVERIFY(!monitor.reset({QString{}}));
        QVERIFY(monitor.reset({"n"}));
        QVERIFY(!monitor.observe("n",1,true,{}));
        QCOMPARE(monitor.read(u"n").status,ForwardNodeConnectionObservation::Status::Unknown);
    }
};
QTEST_GUILESS_MAIN(ForwardNodeConnectionTest)
#include "test_forward_node_connection.moc"
