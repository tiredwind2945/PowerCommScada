#include "integration/scada/protocolcontrolexecutor.h"
#include <powercomm/iec104/iec104server.h>
#include <QPromise>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QtTest>
using namespace PowerCommForwarder::Scada;
using namespace PowerComm::App;
namespace {
template<class T>QFuture<T> value(T v){QPromise<T> p;p.start();p.addResult(v);p.finish();return p.future();}
bool sql(const QString &path,const QString &text){const auto name=QUuid::createUuid().toString();bool okay=false;{auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);if(db.open()){QSqlQuery q(db);okay=q.exec(text);}db.close();}QSqlDatabase::removeDatabase(name);return okay;}
}
class ProtocolControlExecutorTest:public QObject {
    Q_OBJECT
    using Phase=ProtocolControlExecutor::Phase;
    struct Fixture {
        QTemporaryDir dir;
        PowerComm::Iec104::Iec104Server server;
        ProjectRuntime runtime;
        bool start(){
            QTcpServer probe;if(!probe.listen(QHostAddress::LocalHost,0))return false;const auto port=probe.serverPort();probe.close();
            server.setPointValue(200,1,false,0);server.setTypedCommandMapping(100,45,200,1,true);
            PowerComm::Iec104::DataUpdate temperature;temperature.ioa=201;temperature.typeId=13;temperature.value=0;temperature.spontaneous=false;
            if(!server.requestPointUpdate(temperature))return false;server.setTypedCommandMapping(101,50,201,13,true);server.start("127.0.0.1",port);
            ProjectModel p;ChannelDefinition c;c.id={"channel-1"};c.name="control";c.role=ChannelRole::Client;c.protocol=ProtocolKind::Iec104;
            Iec104ClientConfig config;config.remoteAddress="127.0.0.1";config.port=port;config.automaticGeneralInterrogation=false;c.config=config;p.channels={c};
            return runtime.load(p,{})&&runtime.start();
        }
        ~Fixture(){runtime.stop();server.stop();}
        QString path()const{return dir.filePath("control.sqlite");}
        ProtocolExecutionRequest request(QString id="cmd-1"){
            ProtocolExecutionRequest r;r.intent={"project-1",id,{},QDateTime::currentDateTimeUtc().addSecs(10),{{"schemaVersion",1},{"action","close"}}};
            r.nodeId="node-1";r.configRevision="revision-1";r.bindingId="binding-1";r.sourceGeneration="1";r.channelId="channel-1";
            r.sessionEpoch=7;r.channelGeneration=runtime.channelManager()->statistics({r.channelId}).value().generation;r.ioa=100;r.close=true;return r;
        }
    };
    ProtocolExecutionGrant grant(const ProtocolExecutionRequest &r,Phase phase,const QByteArray &digest){return {digest,phase,r.sessionEpoch,QDateTime::currentDateTimeUtc().addMSecs(1200)};}
private slots:
    void typedCommandBindsEncodedValueAtBothPhases(){
        Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
        QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);int phases=0;
        ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &r,auto phase,const auto &digest){++phases;return value(grant(r,phase,digest));},[](const auto &,const auto &){return true;},true);
        QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);
        auto r=f.request();r.close=false;r.ioa=101;r.schemaVersion=2;r.typeId=50;r.encodedValue=QByteArray::fromHex("0000b441");
        r.intent.command={{"schemaVersion",2},{"target",QJsonObject{{"protocolControl",QJsonObject{{"typeId",50}}}}},
            {"wireValue",QJsonObject{{"typeId",50},{"engineeringValue","22.5"},{"protocolValue","22.5"},{"encodedHex","0000b441"}}}};
        auto wrong=r;wrong.encodedValue=QByteArray::fromHex("00000000");QVERIFY(!executor.submit(wrong));
        QVERIFY(executor.submit(r));QTRY_COMPARE(done.size(),1);QCOMPARE(done[0][1].toString(),QString("protocol_completed"));
        QCOMPARE(phases,2);QTRY_COMPARE(wire.size(),2);
        for(int i=0;i<2;++i){QCOMPARE(wire[i][0].toUInt(),uint(50));const auto frame=wire[i][3].toByteArray();
            QCOMPARE(frame.mid(15,4),r.encodedValue);QCOMPARE(quint8(frame.back()),quint8(i?0:0x80));}
        QVERIFY(executor.submit(r));QTRY_COMPARE(done.size(),2);QCOMPARE(phases,2);QCOMPARE(wire.size(),2);executor.stop();
    }
    void durableTwoPhaseWireAndDuplicate(){
        Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
        QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);
        int authorization=0,finalChecks=0;bool intentSeen=true;
        ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &r,auto phase,const auto &digest){
            ++authorization; // Verify durable phase exists before the authorization request.
            const auto name=QUuid::createUuid().toString();{auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(f.path());if(!db.open())intentSeen=false;else {QSqlQuery q(db);if(!q.exec("SELECT state FROM protocol_commands")||!q.next()||q.value(0).toInt()!=(phase==Phase::Select?0:2))intentSeen=false;}db.close();}QSqlDatabase::removeDatabase(name);
            return value(grant(r,phase,digest));
        },[&](const auto &,const auto &){++finalChecks;return true;},true);
        QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);QVERIFY(executor.healthy());const auto r=f.request();QVERIFY(executor.submit(r));QVERIFY(!executor.submit(f.request("busy")));
        QTRY_COMPARE(done.size(),1);QCOMPARE(done[0][1].toString(),QString("protocol_completed"));QVERIFY(done[0][3].toBool());
        QCOMPARE(authorization,2);QCOMPARE(finalChecks,2);QVERIFY(intentSeen);QTRY_COMPARE(wire.size(),2);
        QVERIFY(executor.submit(r));QTRY_COMPARE(done.size(),2);QCOMPARE(done[1][1].toString(),QString("protocol_completed"));QCOMPARE(authorization,2);QCOMPARE(wire.size(),2);
        executor.stop();
    }
    void revokeExecutionAndRejectWrongGrant(){
        for(const auto kind:{"revoke","digest","epoch","phase"}){
            Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
            QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);
            ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &r,auto phase,const auto &digest){auto g=grant(r,phase,digest);
                if(phase==Phase::Execute){if(QString(kind)=="digest")g.digest="wrong";if(QString(kind)=="epoch")++g.sessionEpoch;if(QString(kind)=="phase")g.phase=Phase::Select;}return value(g);
            },[&](const auto &,const auto &g){return QString(kind)!="revoke"||g.phase==Phase::Select;},true);
            QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
            QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);QVERIFY(executor.submit(f.request()));QTRY_COMPARE(done.size(),1);
            QCOMPARE(done[0][1].toString(),QString("result_unknown"));QVERIFY(done[0][3].toBool());QCOMPARE(wire.size(),1);executor.stop();
        }
    }
    void auditFailureNeverBecomesWireSuccess(){
        Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
        QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);
        bool injected=false;
        ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &r,auto phase,const auto &digest){
            if(phase==Phase::Execute)injected=sql(f.path(),"CREATE TRIGGER fail_final BEFORE INSERT ON protocol_audit WHEN NEW.state=3 BEGIN SELECT RAISE(ABORT,'audit unavailable'); END");return value(grant(r,phase,digest));
        },[](const auto &,const auto &){return true;},true);
        QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);QVERIFY(executor.submit(f.request()));QTRY_COMPARE(done.size(),1);
        QVERIFY(injected);QCOMPARE(wire.size(),2);QCOMPARE(done[0][1].toString(),QString("result_unknown"));QVERIFY(!done[0][3].toBool());QVERIFY(!executor.healthy());QVERIFY(!executor.submit(f.request("new")));executor.stop();
        PowerCommForwarder::Infrastructure::ProtocolControlRepository recovered(f.path());QVERIFY(recovered.initializeAndRecover());
        QCOMPARE(recovered.find(u"project-1",u"cmd-1").record->state,PowerCommForwarder::Infrastructure::ProtocolControlState::ResultUnknown);
    }
    void authorizationTimeoutAndStopNeverContinue(){
        Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
        QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);QPromise<ProtocolExecutionGrant> promise;promise.start();
        ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &,auto,const auto &){return promise.future();},[](const auto &,const auto &){return true;},true);
        QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);QVERIFY(executor.submit(f.request()));QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,4000);
        QCOMPARE(done[0][1].toString(),QString("rejected"));QCOMPARE(wire.size(),0);promise.addResult({});promise.finish();QTest::qWait(100);QCOMPARE(wire.size(),0);executor.stop();
    }
    void stopDuringExecutionAuthorizationAndRestart(){
        Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
        QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);
        QPromise<ProtocolExecutionGrant> promise;promise.start();int phases=0;ProtocolExecutionGrant late;
        ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &r,auto phase,const auto &digest){
            ++phases;if(phase==Phase::Execute){late=grant(r,phase,digest);return promise.future();}return value(grant(r,phase,digest));
        },[](const auto &,const auto &){return true;},true);
        QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);const auto r=f.request();QVERIFY(executor.submit(r));QTRY_COMPARE(phases,2);QCOMPARE(wire.size(),1);
        executor.stop();QCOMPARE(done.size(),1);QCOMPARE(done[0][1].toString(),QString("result_unknown"));
        promise.addResult(late);promise.finish();QTest::qWait(100);QCOMPARE(wire.size(),1);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),2);QVERIFY(executor.submit(r));QTRY_COMPARE(done.size(),2);
        QCOMPARE(done[1][1].toString(),QString("result_unknown"));QVERIFY(done[1][3].toBool());QCOMPARE(phases,2);QCOMPARE(wire.size(),1);executor.stop();
    }
    void executeIntentAuditFailureStopsBeforeSecondPhase(){
        Fixture f;QVERIFY(f.start());QTRY_COMPARE(f.runtime.channelManager()->state({"channel-1"}),ChannelState::Running);
        QSignalSpy wire(&f.server,&PowerComm::Iec104::Iec104Server::commandReceived);int phases=0;bool injected=false;
        ProtocolControlExecutor executor(&f.runtime,f.path(),[&](const auto &r,auto phase,const auto &digest){
            ++phases;injected=sql(f.path(),"CREATE TRIGGER fail_intent BEFORE INSERT ON protocol_audit WHEN NEW.state=2 BEGIN SELECT RAISE(ABORT,'audit unavailable'); END");return value(grant(r,phase,digest));
        },[](const auto &,const auto &){return true;},true);
        QSignalSpy ready(&executor,&ProtocolControlExecutor::ready),done(&executor,&ProtocolControlExecutor::finished);
        QVERIFY(executor.start());QTRY_COMPARE(ready.size(),1);QVERIFY(executor.submit(f.request()));QTRY_COMPARE(done.size(),1);
        QVERIFY(injected);QCOMPARE(phases,1);QCOMPARE(wire.size(),1);QCOMPARE(done[0][1].toString(),QString("result_unknown"));QVERIFY(!done[0][3].toBool());executor.stop();
    }
    void disabledByDefault(){Fixture f;ProtocolControlExecutor executor(&f.runtime,f.path(),{},{});QVERIFY(!executor.start());QVERIFY(!executor.healthy());}
};
QTEST_GUILESS_MAIN(ProtocolControlExecutorTest)
#include "protocol_control_executor_tests.moc"
