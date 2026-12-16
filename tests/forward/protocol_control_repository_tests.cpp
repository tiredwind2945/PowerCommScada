#include "infrastructure/repositories/protocolcontrolrepository.h"
#include <QtTest>
#include <QTemporaryDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QProcess>
#include <cstdlib>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <powercomm/controlwire/ProtocolRecovery.h>
using namespace PowerCommForwarder::Infrastructure;
class ProtocolControlRepositoryTest:public QObject {
    Q_OBJECT
    ProtocolControlIntent intent(QString id="cmd-1") {return {"project-1",id,"node-1/channel-1/ca-1/ioa-100",QDateTime::currentDateTimeUtc().addSecs(30),{{"schemaVersion",1},{"close",true}},"[\"iec104\",\"127.0.0.1\",2404,1,100]","[\"equipment\",\"project-1\",\"fan-1\"]"};}
    bool sql(const QString &path,const QString &statement){
        const auto name=QUuid::createUuid().toString();bool okay=false;
        {auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);if(db.open()){QSqlQuery q(db);okay=q.exec(statement);}db.close();}
        QSqlDatabase::removeDatabase(name);return okay;
    }
private slots:
    void phasesRequireDurableUniqueIntent(){
        QTemporaryDir dir;ProtocolControlRepository repo(dir.filePath("journal.sqlite"));QVERIFY(repo.initializeAndRecover());
        const auto i=intent();auto selectedIntent=repo.beginSelect(i);QCOMPARE(selectedIntent.outcome,ProtocolJournalOutcome::Applied);QVERIFY(selectedIntent.dispatchAllowed);QCOMPARE(selectedIntent.record->version,1ULL);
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
    void directIntentIsDurableAndNeverReplayedAfterRestart(){
        QTemporaryDir dir;const auto path=dir.filePath("direct.sqlite");
        auto direct=intent();direct.projectId="local-project";
        direct.command=QJsonObject{{"command",QJsonObject{{"projectId","local-project"},
            {"target",QJsonObject{{"nodeId","local-node"},{"approvalRequired",false},
                {"protocolControl",QJsonObject{{"selectBeforeExecute",false}}}}}}}};
        {
            ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());
            QCOMPARE(repo.beginSelect(direct).outcome,ProtocolJournalOutcome::Invalid);
            QCOMPARE(repo.beginDirectExecute(intent()).outcome,ProtocolJournalOutcome::Invalid);
            QVERIFY(sql(path,"CREATE TRIGGER reject_direct_audit BEFORE INSERT ON protocol_audit BEGIN SELECT RAISE(ABORT,'audit'); END"));
            QVERIFY(!repo.beginDirectExecute(direct).dispatchAllowed);
            QVERIFY(!repo.find(direct.projectId,direct.commandId).record);
            QVERIFY(sql(path,"DROP TRIGGER reject_direct_audit"));
            const auto recorded=repo.beginDirectExecute(direct);QVERIFY(recorded.dispatchAllowed);
            QCOMPARE(recorded.record->state,ProtocolControlState::ExecuteIntent);
            QCOMPARE(recorded.record->selectionRequestId,0ULL);
            QVERIFY(!repo.beginDirectExecute(direct).dispatchAllowed);
            QVERIFY(!repo.selected(direct.projectId,direct.commandId,1,7).dispatchAllowed);
        }
        ProtocolControlRepository recovered(path);QVERIFY(recovered.initializeAndRecover());
        const auto old=recovered.find(direct.projectId,direct.commandId);QVERIFY(old.record);
        QCOMPARE(old.record->state,ProtocolControlState::ResultUnknown);
        QCOMPARE(old.record->selectionRequestId,0ULL);
        QVERIFY(!recovered.beginDirectExecute(direct).dispatchAllowed);
        direct.commandId="another";
        QCOMPARE(recovered.beginDirectExecute(direct).outcome,ProtocolJournalOutcome::Conflict);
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
        for(const auto &statement:{"PRAGMA user_version=3","CREATE TABLE foreign_data(id INTEGER)","CREATE TABLE sqlitexforeign(id INTEGER)"}){auto path=dir.filePath(QUuid::createUuid().toString()+".sqlite");QVERIFY(sql(path,statement));ProtocolControlRepository repo(path);QVERIFY(!repo.initializeAndRecover());QVERIFY(!repo.beginSelect(intent()).dispatchAllowed);}
    }
    void physicalEndpointAndEquipmentLocksCrossTargets(){
        QTemporaryDir dir;ProtocolControlRepository repo(dir.filePath("journal.sqlite"));QVERIFY(repo.initializeAndRecover());
        auto first=intent();QVERIFY(repo.beginSelect(first).dispatchAllowed);
        auto crossProject=intent("cross-project");crossProject.projectId="other-project";crossProject.targetKey="other-node/other-channel/1/100";crossProject.equipmentKey="other-equipment";
        QCOMPARE(repo.beginSelect(crossProject).outcome,ProtocolJournalOutcome::Conflict);
        auto sameEquipment=intent("same-equipment");sameEquipment.endpointKey="other-endpoint";sameEquipment.targetKey="another-address";
        QCOMPARE(repo.beginSelect(sameEquipment).outcome,ProtocolJournalOutcome::Conflict);
        auto unrelated=sameEquipment;unrelated.commandId="unrelated";unrelated.equipmentKey="unrelated-equipment";QVERIFY(repo.beginSelect(unrelated).dispatchAllowed);
    }
    void releaseIsAuditedCasAndNeverChangesUnknownResult(){
        using namespace PowerComm::ControlWire;
        QTemporaryDir dir;const auto path=dir.filePath("journal.sqlite");ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());
        auto i=intent();i.deadline=QDateTime::currentDateTimeUtc().addMSecs(100);QVERIFY(repo.beginSelect(i).dispatchAllowed);
        QVERIFY(repo.expire(i.deadline.addMSecs(1)));QTest::qWait(120);
        auto original=*repo.find(i.projectId,i.commandId).record;const auto snapshot=protocolControlRecordToJson(original);const auto snapshotSha=journalRecordDigest(snapshot);
        const auto release=[&](quint64 version,QByteArray sha,QString releaseId="release-1",quint64 review=1){return repo.release(i.projectId,i.commandId,version,std::move(sha),releaseId,review,QString(64,'a'),QDateTime::currentDateTimeUtc().addMSecs(1500),[]{return true;});};
        QCOMPARE(release(original.version+1,snapshotSha).outcome,ProtocolJournalOutcome::Conflict);
        QCOMPARE(release(original.version,QByteArray(64,'b')).outcome,ProtocolJournalOutcome::Conflict);
        QVERIFY(sql(path,"CREATE TRIGGER fail_release BEFORE INSERT ON protocol_release_audit BEGIN SELECT RAISE(ABORT,'audit failure'); END"));
        QCOMPARE(release(original.version,snapshotSha).outcome,ProtocolJournalOutcome::Unavailable);
        QCOMPARE(repo.find(i.projectId,i.commandId).record->version,original.version);QVERIFY(!repo.find(i.projectId,i.commandId).record->released);
        QVERIFY(sql(path,"DROP TRIGGER fail_release"));
        const auto refused=repo.release(i.projectId,i.commandId,original.version,snapshotSha,"release-1",1,QString(64,'a'),QDateTime::currentDateTimeUtc().addMSecs(1000),[]{return false;});
        QCOMPARE(refused.outcome,ProtocolJournalOutcome::Invalid);
        const auto released=release(original.version,snapshotSha);QCOMPARE(released.outcome,ProtocolJournalOutcome::Applied);QVERIFY(!released.dispatchAllowed);QVERIFY(released.record->released);
        QCOMPARE(released.record->state,ProtocolControlState::ResultUnknown);QCOMPARE(released.record->reason,original.reason);
        QCOMPARE(released.record->originalPayload,original.originalPayload);QCOMPARE(released.record->originalPayloadSha256,original.originalPayloadSha256);
        const auto repeated=release(original.version,snapshotSha,"release-1",2);QCOMPARE(repeated.outcome,ProtocolJournalOutcome::Existing);QCOMPARE(repeated.record->version,original.version+1);QCOMPARE(repeated.record->releaseReviewVersion,1ULL);
        QCOMPARE(release(original.version,snapshotSha,"different-release").outcome,ProtocolJournalOutcome::Conflict);
        QVERIFY(!repo.beginSelect(i).dispatchAllowed);QVERIFY(repo.beginSelect(intent("after-release")).dispatchAllowed);
        const auto before=protocolControlRecordToJson(*repo.find(i.projectId,i.commandId).record);
        for(int n=0;n<3;++n)QCOMPARE(protocolControlRecordToJson(*repo.find(i.projectId,i.commandId).record),before);
        QVERIFY(repo.backup(dir.filePath("released.sqlite")));ProtocolControlRepository restored(dir.filePath("released.sqlite"));QVERIFY(restored.initializeAndRecover());
        QCOMPARE(protocolControlRecordToJson(*restored.find(i.projectId,i.commandId).record),before);
    }
    void v1MigrationPreservesBytesAndQuarantinesUnmappedUnknown(){
        QTemporaryDir dir;const auto path=dir.filePath("legacy.sqlite");auto i=intent();
        using namespace PowerComm::ControlWire;
        QJsonObject target{{"targetId","target"},{"equipmentId","fan-1"},{"nodeId","node-1"},{"pointId","point-1"},{"targetBindingId","binding-1"},
            {"configRevision","revision-1"},{"sourceGeneration","1"},{"enabled",true},{"executionMode","protocol"},
            {"protocolControl",QJsonObject{{"schemaVersion",1},{"kind","iec104Single"},{"channelId","channel-1"},{"commonAddress",1},{"ioa",100},{"close",true},{"selectBeforeExecute",true}}}};
        QJsonObject command{{"schemaVersion",1},{"projectId",i.projectId},{"commandId",i.commandId},{"idempotencyKey","key-1"},{"target",target},
            {"parameter",QJsonObject{{"type","none"},{"value",""}}},{"actor",QJsonObject{{"actorId","operator"}}},
            {"deadline",i.deadline.toUTC().toString(Qt::ISODateWithMs)},{"executionGeneration","7"},{"status","dispatching"},{"archived",false}};
        QJsonObject identity;for(const auto key:{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline"})identity[key]=command[key];
        command["requestSha256"]=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
        Execution execution{i.projectId,i.commandId,"node-1","channel-1","revision-1","binding-1","1",7,3,1,100,true,i.deadline,command};
        i.targetKey=execution.targetKey();i.command=execution.routedCommand();
        const auto payload=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId",i.projectId},{"commandId",i.commandId},{"targetKey",i.targetKey},{"deadline",i.deadline.toUTC().toString(Qt::ISODateWithMs)},{"command",i.command}}).toJson(QJsonDocument::Compact);
        QVERIFY(sql(path,"CREATE TABLE protocol_commands(project_id TEXT NOT NULL,command_id TEXT NOT NULL,target_key TEXT NOT NULL,deadline TEXT NOT NULL,payload BLOB NOT NULL,digest BLOB NOT NULL,state INTEGER NOT NULL,version INTEGER NOT NULL,selection_id TEXT NOT NULL,reason TEXT NOT NULL,PRIMARY KEY(project_id,command_id))"));
        QVERIFY(sql(path,"CREATE UNIQUE INDEX protocol_target_lock ON protocol_commands(project_id,target_key) WHERE state IN(0,1,2,5)"));
        QVERIFY(sql(path,"CREATE TABLE protocol_audit(project_id TEXT NOT NULL,command_id TEXT NOT NULL,version INTEGER NOT NULL,state INTEGER NOT NULL,reason TEXT NOT NULL,recorded_at TEXT NOT NULL,PRIMARY KEY(project_id,command_id,version))"));
        QVERIFY(sql(path,"PRAGMA user_version=1"));
        const auto inserted=QString("INSERT INTO protocol_commands VALUES('project-1','cmd-1','%1','%2',X'%3',X'%4',2,3,'7','')").arg(i.targetKey,i.deadline.toUTC().toString(Qt::ISODateWithMs),QString::fromLatin1(payload.toHex()),QString::fromLatin1(QCryptographicHash::hash(payload,QCryptographicHash::Sha256).toHex()));
        QVERIFY(sql(path,inserted));
        {ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover());
            const auto old=repo.find(i.projectId,i.commandId);QVERIFY(old.record);QCOMPARE(old.record->originalPayload,payload);QVERIFY(old.record->legacyUnmapped);QCOMPARE(old.record->state,ProtocolControlState::ResultUnknown);
            auto different=intent("other");different.projectId="different-project";different.endpointKey="different-endpoint";different.equipmentKey="different-equipment";
            QCOMPARE(repo.beginSelect(different).outcome,ProtocolJournalOutcome::Conflict);QVERIFY(!repo.journalId().isEmpty());}
        const QJsonObject mapping{{"projectId",i.projectId},{"configRevision","revision-1"},{"channels",QJsonObject{{"channel-1",QJsonObject{{"canonicalIp","127.0.0.1"},{"port",2404},{"commonAddress",1}}}}}};
        {auto wrong=mapping;wrong["configRevision"]="different-revision";ProtocolControlRepository repo(path);QVERIFY(repo.initializeAndRecover(wrong));QVERIFY(repo.find(i.projectId,i.commandId).record->legacyUnmapped);}
        ProtocolControlRepository mapped(path);QVERIFY(mapped.initializeAndRecover(mapping));const auto old=mapped.find(i.projectId,i.commandId);QVERIFY(old.record);QVERIFY(!old.record->legacyUnmapped);
        QCOMPARE(old.record->originalPayload,payload);QCOMPARE(old.record->state,ProtocolControlState::ResultUnknown);QCOMPARE(old.record->endpointKey,protocolEndpointKey("127.0.0.1",2404,1,100));
        auto unrelated=intent("unrelated");unrelated.endpointKey="another-endpoint";unrelated.equipmentKey="another-equipment";unrelated.targetKey="another-key";QVERIFY(mapped.beginSelect(unrelated).dispatchAllowed);
    }
    void recoveryWireBindsCurrentSessionAndFreshAuthorization(){
        using namespace PowerComm::ControlWire;
        QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlJournalQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"projectId","project-1"},{"commandId","cmd-1"},{"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","7"},{"requestSha256",QString(64,'a')}};
        QVERIFY(validJournalQuery(query));auto result=journalResult(query,true);QVERIFY(journalResultMatchesRequest(result,query));result["sessionEpoch"]="8";QVERIFY(!journalResultMatchesRequest(result,query));
        auto request=query;request["messageType"]="ProtocolControlReleaseRequest";request["releaseId"]="release-1";request["reviewVersion"]="1";request["expectedJournalVersion"]="2";request["expectedJournalSha256"]=QString(64,'b');request["releaseSha256"]=QString(64,'c');request["deadline"]=QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs);
        QVERIFY(validReleaseRequest(request));const auto check=releaseAuthorizationCheck(request);QVERIFY(validReleaseAuthorizationCheck(check));
        auto grant=check;grant["messageType"]="ProtocolControlReleaseAuthorizationResult";grant["authorized"]=true;grant["grantUntil"]=QDateTime::currentDateTimeUtc().addMSecs(1200).toString(Qt::ISODateWithMs);
        QVERIFY(releaseAuthorizationGranted(grant,check,QDateTime::currentDateTimeUtc()));auto wrong=grant;wrong["releaseSha256"]=QString(64,'d');QVERIFY(!releaseAuthorizationGranted(wrong,check,QDateTime::currentDateTimeUtc()));
        QVERIFY(!releaseAuthorizationGranted(grant,check,QDateTime::currentDateTimeUtc().addSecs(2)));grant["grantUntil"]=QDateTime::currentDateTimeUtc().addSecs(10).toString(Qt::ISODateWithMs);QVERIFY(!releaseAuthorizationGranted(grant,check,QDateTime::currentDateTimeUtc()));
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
