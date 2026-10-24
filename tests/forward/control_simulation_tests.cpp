#include "infrastructure/repositories/controlsimulationrepository.h"
#include <QtTest>
#include "integration/scada/controlsimulationguard.h"
#include <QTemporaryDir>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QSqlDatabase>
#include <QSqlQuery>
using PowerCommForwarder::Infrastructure::ControlSimulationRepository;
class ControlSimulationTest:public QObject {
    Q_OBJECT
    QJsonObject request(QString id="command-1") {
        return {{"protocolVersion",1},{"messageType","ControlRequest"},{"projectId","project-1"},{"commandId",id},
            {"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","1"},
            {"grantUntil",QDateTime::currentDateTimeUtc().addSecs(30).toString(Qt::ISODateWithMs)},
            {"command",QJsonObject{{"requestSha256",QString(64,'a')},{"target",QJsonObject{{"targetId","target-1"},{"action","open"}}},{"parameter",QJsonObject{{"type","none"},{"value",""}}}}}};
    }
    void sql(const QString&p,const QString &statement){auto db=QSqlDatabase::addDatabase("QSQLITE","test-control");db.setDatabaseName(p);QVERIFY(db.open());{QSqlQuery q(db);QVERIFY(q.exec(statement));}db.close();db=QSqlDatabase{};QSqlDatabase::removeDatabase("test-control");}
private slots:
    void finalGuardRejectsMalformedApprovalAndExactOutOfRange(){
        auto now=QDateTime::currentDateTimeUtc();
        QJsonObject target{{"targetId","target-1"},{"equipmentId",""},{"nodeId","node-1"},{"pointId","point-1"},{"targetBindingId","binding-1"},
            {"action","setpoint"},{"parameterType","decimal"},{"minimum","9007199254740992"},{"maximum","9007199254740992"},
            {"approvalRequired",false},{"configRevision","revision-1"},{"sourceGeneration","1"},{"enabled",true},{"executionMode","simulation"}};
        QJsonObject c{{"schemaVersion",1},{"projectId","project-1"},{"commandId","command-1"},{"idempotencyKey","key-1"},{"target",target},
            {"parameter",QJsonObject{{"type","decimal"},{"value","9007199254740992"}}},{"actor",QJsonObject{{"actorId","user-1"},{"sessionId","00000000-0000-0000-0000-000000000001"},{"authzVersion","1"}}},
            {"approver",QJsonObject{{"actorId",""},{"sessionId",""},{"authzVersion","0"}}},{"deadline",now.addSecs(30).toString(Qt::ISODateWithMs)},
            {"requestSha256",QString(64,'a')},{"createdAt",now.toString(Qt::ISODateWithMs)},{"updatedAt",now.toString(Qt::ISODateWithMs)},
            {"approvedAt",""},{"executionGeneration","1"},{"rowVersion","1"},{"status","dispatching"},{"reasonCode",""},{"archived",false}};
        QVERIFY(PowerCommForwarder::Scada::validSimulationControlCommand(c));
        auto guarded=c;auto guardedTarget=target;guardedTarget["equipmentId"]="fan";
        QJsonObject condition{{"role","remote"},{"pointId","remote-point"},{"bindingId","remote-binding"},{"sourceGeneration","1"},{"expectedValue",true}};
        guardedTarget["permissives"]=QJsonArray{condition};guarded["target"]=guardedTarget;
        QVERIFY(PowerCommForwarder::Scada::validSimulationControlCommand(guarded));
        condition["expectedValue"]="true";guardedTarget["permissives"]=QJsonArray{condition};guarded["target"]=guardedTarget;
        QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(guarded));
        auto withFeedback=c;auto feedbackTarget=target;feedbackTarget["equipmentId"]="fan";
        feedbackTarget["feedback"]=QJsonObject{{"pointId","feedback"},{"bindingId","feedback-binding"},{"sourceGeneration","1"},{"expectedValue",true},{"timeoutMillis",5000}};
        withFeedback["target"]=feedbackTarget;
        QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(withFeedback));
        withFeedback["feedbackEvidence"]=QJsonObject{{"armedAt",now.toString(Qt::ISODateWithMs)},{"protocolCompletedAt",""},{"deadline",now.addSecs(5).toString(Qt::ISODateWithMs)},{"streamId","stream-1"},{"baselineSeconds",QString::number(now.toSecsSinceEpoch())},{"baselineNanos",0},{"sample",QJsonObject{}}};
        QVERIFY(PowerCommForwarder::Scada::validSimulationControlCommand(withFeedback));
        auto invalidFeedback=feedbackTarget["feedback"].toObject();invalidFeedback["pointId"]="point-1";feedbackTarget["feedback"]=invalidFeedback;withFeedback["target"]=feedbackTarget;
        QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(withFeedback));
        auto automatic=c;automatic["commandId"]="s.vent.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.0";
        automatic["actor"]=QJsonObject{{"actorId","rules"},{"sessionId",""},{"authzVersion","1"},{"subjectType","system"}};
        QVERIFY(PowerCommForwarder::Scada::validSimulationControlCommand(automatic));
        auto impersonated=automatic;auto a=impersonated["actor"].toObject();a.remove("subjectType");impersonated["actor"]=a;
        QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(impersonated));
        auto gated=target;gated["approvalRequired"]=true;automatic["target"]=gated;QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(automatic));

        c["parameter"]=QJsonObject{{"type","decimal"},{"value","9007199254740993"}};QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(c));
        c["parameter"]=QJsonObject{{"type","decimal"},{"value","9007199254740992\n"}};QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(c));
        c["parameter"]=QJsonObject{{"type","decimal"},{"value","9007199254740992"}};target["approvalRequired"]=true;c["target"]=target;
        QVERIFY(!PowerCommForwarder::Scada::validSimulationControlCommand(c));
    }
    void persistsAndReplaysAcrossRestore(){QTemporaryDir d;auto p=d.filePath("control.sqlite");auto r=request();QCOMPARE(ControlSimulationRepository::execute(p,r,[]{return true;})["state"].toString(),"protocol_completed");QVERIFY(QFile::copy(p,d.filePath("backup.sqlite")));QCOMPARE(ControlSimulationRepository::execute(d.filePath("backup.sqlite"),r,[]{return true;})["state"].toString(),"protocol_completed");sql(d.filePath("backup.sqlite"),"CREATE TRIGGER reject_second BEFORE INSERT ON simulation_devices BEGIN SELECT RAISE(ABORT,'no second execution'); END");QCOMPARE(ControlSimulationRepository::execute(d.filePath("backup.sqlite"),r,[]{return true;})["state"].toString(),"protocol_completed");}
    void changedIdentityRejected(){QTemporaryDir d;auto p=d.filePath("control.sqlite");auto r=request();ControlSimulationRepository::execute(p,r,[]{return true;});auto c=r["command"].toObject();c["requestSha256"]=QString(64,'b');r["command"]=c;QCOMPARE(ControlSimulationRepository::execute(p,r,[]{return true;})["reasonCode"].toString(),"CONTROL_COMMAND_CONFLICT");}
    void auditOrDeviceWriteFailureNeverReportsSuccess(){QTemporaryDir d;auto p=d.filePath("control.sqlite");ControlSimulationRepository::execute(p,request(),[]{return true;});sql(p,"CREATE TRIGGER reject_command BEFORE INSERT ON simulation_commands BEGIN SELECT RAISE(ABORT,'storage failure'); END");QCOMPARE(ControlSimulationRepository::execute(p,request("command-2"),[]{return true;})["state"].toString(),"rejected");}
    void revokedBeforeCommitRollsBack(){QTemporaryDir d;int checks=0;QCOMPARE(ControlSimulationRepository::execute(d.filePath("control.sqlite"),request(),[&]{return ++checks==1;})["state"].toString(),"rejected");}
    void expiredGrantAndUnknownSchemaRejected(){QTemporaryDir d;auto p=d.filePath("control.sqlite");auto r=request();r["grantUntil"]=QDateTime::currentDateTimeUtc().addSecs(-1).toString(Qt::ISODateWithMs);QCOMPARE(ControlSimulationRepository::execute(p,r,[]{return true;})["state"].toString(),"rejected");sql(p,"PRAGMA user_version=2");QCOMPARE(ControlSimulationRepository::execute(p,request(),[]{return true;})["reasonCode"].toString(),"CONTROL_STORAGE_VERSION_UNSUPPORTED");}
};
QTEST_GUILESS_MAIN(ControlSimulationTest)
#include "control_simulation_tests.moc"
