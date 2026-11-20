#include "durableprotocolqueue.h"
#include <powercomm/forwardwire/ProtocolEvents.h>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>
namespace P=PowerComm::ForwardWire::ProtocolEvents;
using PowerCommForwarder::DurableProtocolQueue;
class MaintenanceProtocolQueueTests:public QObject {
    Q_OBJECT
    static QJsonObject event(int sequence) {
        QJsonObject value{{"schemaVersion",1},{"eventId",P::uuid()},{"sourceId",QStringLiteral("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee")},
            {"sourceSequence",QString::number(sequence)},{"projectId","project-1"},{"nodeId","node-1"},{"configRevision","revision-1"},
            {"channelId","channel-1"},{"channelGeneration","1"},{"lostRecords","0"},
            {"occurredTime",QJsonObject{{"seconds","1795000000"},{"nanos",0}}},{"commandId",""},{"requestId",""},
            {"protocol","iec104"},{"kind","channel"},{"phase","running"},{"reasonCode","none"},{"effect","none"},{"evidence","state_observed"}};
        value["incidentId"]=P::incident(value);return value;
    }
    static bool open(DurableProtocolQueue &queue,const QString &path) {
        QSignalSpy ready(&queue,&DurableProtocolQueue::ready);queue.open(path);
        return (ready.size()||ready.wait(3000))&&ready[0][0].toBool();
    }
private slots:
    void acceptedWritesSurviveMaintenanceClose() {
        QTemporaryDir dir;const auto path=dir.filePath("protocol.db");
        {
            DurableProtocolQueue queue;QVERIFY(open(queue,path));
            for(int i=1;i<=32;++i){const auto value=event(i);QVERIFY(P::event(value));QVERIFY(queue.enqueue(value));}
            QVERIFY(queue.closeForMaintenance());QVERIFY(!queue.closeForMaintenance());
        }
        DurableProtocolQueue restored;QVERIFY(open(restored,path));QCOMPARE(restored.status()["count"].toString(),QStringLiteral("32"));
        QSignalSpy page(&restored,&DurableProtocolQueue::pageReady);QVERIFY(restored.requestPage("project-1","node-1","read-original"));
        QTRY_COMPARE(page.size(),1);const auto rows=page[0][0].toJsonArray();QCOMPARE(rows.size(),16);
        for(int i=0;i<rows.size();++i){QVERIFY(P::event(rows[i].toObject()));QCOMPARE(rows[i].toObject()["sourceSequence"].toString(),QString::number(i+1));}
        QVERIFY(restored.closeForMaintenance());
    }
    void failedAcceptedWriteCannotProduceDrainProof() {
        QTemporaryDir dir;const auto path=dir.filePath("protocol.db");DurableProtocolQueue queue;QVERIFY(open(queue,path));
        const auto connection=QStringLiteral("maintenance-failure-injection");
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(path);QVERIFY(db.open());
            QSqlQuery query(db);QVERIFY(query.exec("CREATE TRIGGER deny_write BEFORE INSERT ON protocol_events BEGIN SELECT RAISE(ABORT,'fixture'); END"));db.close();
        }
        QSqlDatabase::removeDatabase(connection);
        QVERIFY(queue.enqueue(event(1)));QVERIFY(!queue.closeForMaintenance());
        DurableProtocolQueue restored;QVERIFY(open(restored,path));QCOMPARE(restored.status()["count"].toString(),QStringLiteral("0"));
    }
};
QTEST_GUILESS_MAIN(MaintenanceProtocolQueueTests)
#include "maintenance_protocol_queue_tests.moc"
