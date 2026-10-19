#include "infrastructure/repositories/protocolcontrolrepository.h"
#include <QtTest>
#include <QTemporaryDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QProcess>
#include <cstdlib>
using namespace PowerCommForwarder::Infrastructure;
class ProtocolControlRepositoryTest:public QObject {
    Q_OBJECT
    ProtocolControlIntent intent(QString id="cmd-1") {return {"project-1",id,"node-1/channel-1/ca-1/ioa-100",QDateTime::currentDateTimeUtc().addSecs(30),{{"schemaVersion",1},{"close",true}}};}
    bool sql(const QString &path,const QString &statement){
        const auto name=QUuid::createUuid().toString();bool okay=false;
        {auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);if(db.open()){QSqlQuery q(db);okay=q.exec(statement);}db.close();}
        QSqlDatabase::removeDatabase(name);return okay;
    }
private slots:
    void phasesRequireDurableUniqueIntent(){
        QTemporaryDir dir;ProtocolControlRepository repo(dir.filePath("journal.sqlite"));QVERIFY(repo.initializeAndRecover());
        const auto i=intent();auto selectedIntent=repo.beginSelect(i);QVERIFY(selectedIntent.dispatchAllowed);QCOMPARE(selectedIntent.record->version,1ULL);
        QVERIFY(!repo.beginSelect(i).dispatchAllowed);auto changed=i;changed.command["close"]=false;QCOMPARE(repo.beginSelect(changed).outcome,ProtocolJournalOutcome::Conflict);
        QCOMPARE(repo.beginSelect(intent("cmd-2")).outcome,ProtocolJournalOutcome::Conflict);
        QVERIFY(!repo.beginExecute(i.projectId,i.commandId,1).dispatchAllowed);
        auto selected=repo.selected(i.projectId,i.commandId,1,42);QCOMPARE(selected.outcome,ProtocolJournalOutcome::Applied);QVERIFY(!selected.dispatchAllowed);
        QCOMPARE(repo.selected(i.projectId,i.commandId,1,42).outcome,ProtocolJournalOutcome::Conflict);
        auto execute=repo.beginExecute(i.projectId,i.commandId,2);QVERIFY(execute.dispatchAllowed);QCOMPARE(execute.record->selectionRequestId,42ULL);
        QVERIFY(!repo.beginExecute(i.projectId,i.commandId,2).dispatchAllowed);
        QCOMPARE(repo.finish(i.projectId,i.commandId,3,ProtocolControlState::Rejected,"negative").outcome,ProtocolJournalOutcome::Invalid);
        auto done=repo.finish(i.projectId,i.commandId,3,ProtocolControlState::ProtocolCompleted,"confirmed");QCOMPARE(done.outcome,ProtocolJournalOutcome::Applied);QVERIFY(!done.dispatchAllowed);
        QVERIFY(!repo.beginSelect(i).dispatchAllowed);QVERIFY(repo.beginSelect(intent("cmd-2")).dispatchAllowed);
    }
    void auditFailureRollsBackBeforeDispatch(){
        QTemporaryDir dir;auto path=dir.filePath("journal.sqlite");ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());
        QVERIFY(sql(path,"CREATE TRIGGER fail_audit BEFORE INSERT ON protocol_audit BEGIN SELECT RAISE(ABORT,'audit failure'); END"));
        auto i=intent();QVERIFY(!repo.beginSelect(i).dispatchAllowed);QVERIFY(!repo.find(i.projectId,i.commandId).record);
        QVERIFY(sql(path,"DROP TRIGGER fail_audit"));QVERIFY(repo.beginSelect(i).dispatchAllowed);QCOMPARE(repo.selected(i.projectId,i.commandId,1,7).outcome,ProtocolJournalOutcome::Applied);
        QVERIFY(sql(path,"CREATE TRIGGER fail_audit BEFORE INSERT ON protocol_audit BEGIN SELECT RAISE(ABORT,'audit failure'); END"));
        QVERIFY(!repo.beginExecute(i.projectId,i.commandId,2).dispatchAllowed);auto old=repo.find(i.projectId,i.commandId);QCOMPARE(old.record->state,ProtocolControlState::Selected);QCOMPARE(old.record->version,2ULL);
        QVERIFY(!repo.expire(i.deadline.addSecs(1)));QCOMPARE(repo.find(i.projectId,i.commandId).record->state,ProtocolControlState::Selected);
    }
    void restartAndBackupNeverRestoreDispatch(){
        QTemporaryDir dir;auto path=dir.filePath("journal.sqlite"),backup=dir.filePath("backup.sqlite");auto i=intent();
        {ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());QVERIFY(repo.beginSelect(i).dispatchAllowed);QCOMPARE(repo.selected(i.projectId,i.commandId,1,7).outcome,ProtocolJournalOutcome::Applied);QVERIFY(repo.beginExecute(i.projectId,i.commandId,2).dispatchAllowed);
            ProtocolControlRepository competing(path);QVERIFY(!competing.initializeAndRecover());
            QVERIFY(repo.backup(backup));QVERIFY(!repo.backup(backup));}
        for(const auto &file:{path,backup}){ProtocolControlRepository recovered(file);QVERIFY(recovered.initializeAndRecover());auto row=recovered.find(i.projectId,i.commandId);QCOMPARE(row.record->state,ProtocolControlState::ResultUnknown);QCOMPARE(row.record->reason,QString("CONTROL_RESTART_UNKNOWN"));QCOMPARE(row.record->selectionRequestId,7ULL);QCOMPARE(row.record->intent.command,i.command);
            QVERIFY(!recovered.beginSelect(i).dispatchAllowed);QCOMPARE(recovered.beginSelect(intent("other")).outcome,ProtocolJournalOutcome::Conflict);}
    }
    void completedBackupRoundTripRetainsTerminalAndAudit(){
        QTemporaryDir dir;auto path=dir.filePath("journal.sqlite"),backup=dir.filePath("backup.sqlite");auto i=intent();
        {ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());QVERIFY(repo.beginSelect(i).dispatchAllowed);
            QCOMPARE(repo.selected(i.projectId,i.commandId,1,99).outcome,ProtocolJournalOutcome::Applied);
            QVERIFY(repo.beginExecute(i.projectId,i.commandId,2).dispatchAllowed);
            QCOMPARE(repo.finish(i.projectId,i.commandId,3,ProtocolControlState::ProtocolCompleted,"confirmed").outcome,ProtocolJournalOutcome::Applied);
            QVERIFY(repo.backup(backup));}
        ProtocolControlRepository restored(backup);QVERIFY(restored.initializeAndRecover());auto row=restored.find(i.projectId,i.commandId);
        QCOMPARE(row.record->state,ProtocolControlState::ProtocolCompleted);QCOMPARE(row.record->version,4ULL);QCOMPARE(row.record->selectionRequestId,99ULL);
        QVERIFY(!restored.beginSelect(i).dispatchAllowed);
        QVERIFY(sql(backup,"CREATE TRIGGER assert_audit BEFORE INSERT ON protocol_commands WHEN (SELECT COUNT(*) FROM protocol_audit)!=4 BEGIN SELECT RAISE(ABORT,'missing audit'); END"));
        QVERIFY(restored.beginSelect(intent("cmd-2")).dispatchAllowed);
    }
    void crashedProcessDoesNotRegainDispatch(){
        QTemporaryDir dir;const auto path=dir.filePath("journal.sqlite");
        QProcess child;child.start(QCoreApplication::applicationFilePath(),{"--crash-intent",path});
        QVERIFY(child.waitForFinished(10000));QCOMPARE(child.exitCode(),17);
        ProtocolControlRepository recovered(path);QVERIFY(recovered.initializeAndRecover());
        auto row=recovered.find(u"project-1",u"crashed");QVERIFY(row.record);
        QCOMPARE(row.record->state,ProtocolControlState::ResultUnknown);
        QVERIFY(!recovered.beginSelect(row.record->intent).dispatchAllowed);
        QCOMPARE(recovered.beginSelect(intent("retry")).outcome,ProtocolJournalOutcome::Conflict);
    }
    void expiryAndCorruptionFailClosed(){
        QTemporaryDir dir;auto path=dir.filePath("journal.sqlite");ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());auto i=intent();QVERIFY(repo.beginSelect(i).dispatchAllowed);
        QVERIFY(repo.expire(i.deadline.addSecs(1)));QCOMPARE(repo.find(i.projectId,i.commandId).record->state,ProtocolControlState::ResultUnknown);QVERIFY(!repo.beginSelect(i).dispatchAllowed);
        QVERIFY(sql(path,"UPDATE protocol_commands SET payload='{}'"));QCOMPARE(repo.find(i.projectId,i.commandId).outcome,ProtocolJournalOutcome::Unavailable);QVERIFY(!repo.beginSelect(i).dispatchAllowed);
    }
    void migrationsRejectUnknownOrForeignDatabase(){
        QTemporaryDir dir;
        for(const auto &statement:{"PRAGMA user_version=2","CREATE TABLE foreign_data(id INTEGER)","CREATE TABLE sqlitexforeign(id INTEGER)"}){auto path=dir.filePath(QUuid::createUuid().toString()+".sqlite");QVERIFY(sql(path,statement));ProtocolControlRepository repo(path);QVERIFY(!repo.initializeAndRecover());QVERIFY(!repo.beginSelect(intent()).dispatchAllowed);}
    }
};
int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    if(app.arguments().size()==3&&app.arguments()[1]=="--crash-intent"){
        ProtocolControlRepository repo(app.arguments()[2]);if(!repo.initializeAndRecover())return 2;
        ProtocolControlIntent i{"project-1","crashed","node-1/channel-1/ca-1/ioa-100",QDateTime::currentDateTimeUtc().addSecs(30),{{"schemaVersion",1}}};
        if(!repo.beginSelect(i).dispatchAllowed||repo.selected(i.projectId,i.commandId,1,71).outcome!=ProtocolJournalOutcome::Applied||!repo.beginExecute(i.projectId,i.commandId,2).dispatchAllowed)return 3;
        std::_Exit(17); // No destructor, no orderly close, stale owner lock remains.
    }
    ProtocolControlRepositoryTest test;return QTest::qExec(&test,argc,argv);
}
#include "protocol_control_repository_tests.moc"
