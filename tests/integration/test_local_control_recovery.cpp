#include "repositories/localcontrolrepository.h"
#include "powercommscada/control/ControlService.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace PowerCommForwarder::Infrastructure;
using namespace powercommscada::control;
using powercommscada::persistence::DbErrorCode;

namespace {
const auto now=QDateTime::fromString(QStringLiteral("2026-10-13T01:00:00.000Z"),Qt::ISODateWithMs);
const ControlActor actor{"operator-1","11111111-1111-4111-8111-111111111111",3};
const auto allow=[] {return true;};
ControlTargetSet configuration(QString project="project-1"){
    ControlTargetSet t;
    t.projectId=project;t.revisionId="revision-1";t.rowVersion=1;t.revisionRowVersion=1;
    for(const QString n:{"a","z"}){
        ControlTarget value;value.targetId="target-"+n;value.equipmentId="device-"+n;
        value.nodeId="node-1";value.pointId="point-"+n;value.targetBindingId="binding-"+n;
        value.configRevision=t.revisionId;value.sourceGeneration="7";value.enabled=true;value.approvalRequired=false;
        t.targets.append(value);
    }
    return t;
}
ControlRequest request(QString id,QString key,QString target="target-z"){
    return {"project-1",id,key,target,{},"revision-1","7",now.addSecs(120)};
}
ControlService service(LocalControlRepository &repository,int &dispatches){
    const ControlRuntimeState runtime{"revision-1","7",9,true,true,true,true};
    return ControlService(repository,[](const ControlActor &,QStringView,const ControlTarget &,QStringView,const QDateTime &){return true;},
        [runtime](QStringView,const ControlTarget &){return runtime;},
        [&dispatches](const ControlCommand &){++dispatches;return ControlDispatchOutcome::Sent;},true,[]{return now;});
}
QByteArray checksum(QByteArrayView bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
}

class TestLocalControlRecovery final:public QObject{
    Q_OBJECT
private slots:
    void previewAndImportKeepHistoricalRowsInert();
    void archiveReadDoesNotCreateOrReconcileJournal();
    void rejectsCorruptionWrongProjectAndMissingAuthorization();
    void conflictsAndRevokedAuthorizationRollBackWholeMerge();
};
void TestLocalControlRecovery::archiveReadDoesNotCreateOrReconcileJournal(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    const auto filename=dir.filePath("journal.sqlite");
    {
        LocalControlRepository absent(filename,configuration());
        QVERIFY(!absent.openForArchiveRead());QVERIFY(!QFile::exists(filename));
        QVERIFY(!QFile::exists(filename+".owner.lock"));
    }
    LocalControlRepository writer(filename,configuration());
    QVERIFY(writer.openAndRecover(now));
    int sent=0;auto control=service(writer,sent);
    const auto ready=control.request(request("pending","waiting","target-a"),actor,now);
    QVERIFY(ready.succeeded());
    const auto readFile=[&](){QFile file(filename);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};};
    const auto contents=readFile();QVERIFY(!contents.isEmpty());
    {
        LocalControlRepository reader(filename,configuration());
        QVERIFY(reader.openForArchiveRead());
        const auto old=reader.findCommand(u"project-1",u"pending");
        QVERIFY(old&&old.value());QCOMPARE(old.value()->status,ControlStatus::Ready);
        const auto archive=reader.exportRecoveryArchive(u"operator-1",allow);
        QVERIFY(archive);
        const auto preview=reader.previewRecoveryArchive(archive.value(),allow);
        QVERIFY(preview);QCOMPARE(preview.value().commands,1U);
        const auto denied=reader.mergeRecoveryArchive(archive.value(),preview.value().sha256,u"restorer",now.addSecs(1),allow);
        QVERIFY(!denied);QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);
        const auto noRecovery=reader.reconcileInterrupted(now.addSecs(1));
        QVERIFY(!noRecovery);QCOMPARE(noRecovery.error().code,DbErrorCode::PermissionDenied);
        const auto noWrite=reader.createCommand(*ready.command,16,allow);
        QVERIFY(!noWrite);QCOMPARE(noWrite.error().code,DbErrorCode::PermissionDenied);
        const auto noTransition=reader.transitionCommand(*ready.command,ready.command->rowVersion,allow);
        QVERIFY(!noTransition);QCOMPARE(noTransition.error().code,DbErrorCode::PermissionDenied);
    }
    QCOMPARE(readFile(),contents);
    const auto stillReady=writer.findCommand(u"project-1",u"pending");
    QVERIFY(stillReady&&stillReady.value());QCOMPARE(stillReady.value()->status,ControlStatus::Ready);
}
void TestLocalControlRecovery::previewAndImportKeepHistoricalRowsInert(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    const auto restoredPath=dir.filePath("restored.sqlite");
    LocalControlRepository source(dir.filePath("source.sqlite"),configuration());
    QVERIFY(source.openAndRecover(now));
    int sourceDispatches=0;
    auto owner=service(source,sourceDispatches);
    const auto ready=owner.request(request("a-unsent","key-a","target-a"),actor,now);
    QVERIFY2(ready.succeeded(),qPrintable(ready.reasonCode));
    const auto selected=owner.request(request("z-sent","key-z"),actor,now);
    QVERIFY(selected.succeeded());
    const auto sent=owner.dispatch(u"project-1",u"z-sent",selected.command->rowVersion,now.addSecs(1));
    QVERIFY(sent.succeeded());QCOMPARE(sent.command->status,ControlStatus::Sent);
    const auto archive=source.exportRecoveryArchive(u"publisher",allow);QVERIFY(archive);
    {
        LocalControlRepository dest(restoredPath,configuration());
        QVERIFY(dest.openAndRecover(now.addSecs(2)));
        const auto preview=dest.previewRecoveryArchive(archive.value(),allow);
        QVERIFY(preview);QCOMPARE(preview.value().commands,2U);QCOMPARE(preview.value().unknownInterlocks,1U);
        QVERIFY(dest.listCommands(u"project-1").value().isEmpty());
        const auto merged=dest.mergeRecoveryArchive(archive.value(),preview.value().sha256,u"restorer",now.addSecs(3),allow);
        QVERIFY2(merged,qPrintable(merged?"":merged.error().diagnosticCode));QCOMPARE(merged.value(),2U);
        const auto unsent=dest.findCommand(u"project-1",u"a-unsent").value();
        const auto uncertain=dest.findCommand(u"project-1",u"z-sent").value();
        QVERIFY(unsent&&unsent->archived&&unsent->status==ControlStatus::Expired);
        QVERIFY(uncertain&&uncertain->archived&&uncertain->status==ControlStatus::ResultUnknown);
        QCOMPARE(uncertain->rowVersion,sent.command->rowVersion+1);
        int attempts=0;auto control=service(dest,attempts);
        QVERIFY(!control.dispatch(u"project-1",u"z-sent",uncertain->rowVersion,now.addSecs(4)).succeeded());
        QCOMPARE(control.request(request("new-z","another-z"),actor,now.addSecs(4)).reasonCode,QStringLiteral("CONTROL_TARGET_BUSY"));
        QCOMPARE(attempts,0);
        const auto replay=dest.mergeRecoveryArchive(archive.value(),preview.value().sha256,u"restorer",now.addSecs(5),allow);
        QVERIFY(replay);QCOMPARE(replay.value(),0U);
    }
    LocalControlRepository reopened(restoredPath,configuration());
    QVERIFY(reopened.openAndRecover(now.addSecs(6)));
    const auto again=reopened.findCommand(u"project-1",u"z-sent").value();
    QVERIFY(again&&again->archived&&again->status==ControlStatus::ResultUnknown);
    const auto roundtrip=reopened.exportRecoveryArchive(u"publisher",allow);QVERIFY(roundtrip);
    const auto review=reopened.previewRecoveryArchive(roundtrip.value(),allow);
    QVERIFY(review);QCOMPARE(review.value().unknownInterlocks,1U);
    LocalControlRepository third(dir.filePath("third.sqlite"),configuration());
    QVERIFY(third.openAndRecover(now.addSecs(7)));
    const auto rerestored=third.mergeRecoveryArchive(roundtrip.value(),review.value().sha256,u"restorer",now.addSecs(8),allow);
    QVERIFY(rerestored);QCOMPARE(rerestored.value(),2U);
    const auto inherited=third.findCommand(u"project-1",u"z-sent").value();
    QVERIFY(inherited&&inherited->archived&&inherited->status==ControlStatus::ResultUnknown);
    QCOMPARE(inherited->rowVersion,again->rowVersion); // No second archival edge.

}
void TestLocalControlRecovery::rejectsCorruptionWrongProjectAndMissingAuthorization(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    LocalControlRepository source(dir.filePath("source.sqlite"),configuration());
    QVERIFY(source.openAndRecover(now));
    int attempts=0;auto owner=service(source,attempts);
    QVERIFY(owner.request(request("command","token"),actor,now).succeeded());
    const auto archive=source.exportRecoveryArchive(u"publisher",allow);QVERIFY(archive);
    QVERIFY(!source.exportRecoveryArchive(u"publisher",{}));
    QVERIFY(!source.previewRecoveryArchive(archive.value(),{}));
    auto damaged=archive.value();damaged[damaged.indexOf("operator-1")]='x';
    QVERIFY(!source.previewRecoveryArchive(damaged,allow));
    QVERIFY(!source.mergeRecoveryArchive(archive.value(),checksum(damaged),u"restorer",now.addSecs(1),allow));
    LocalControlRepository other(dir.filePath("other.sqlite"),configuration("project-2"));
    QVERIFY(other.openAndRecover(now));
    QVERIFY(!other.previewRecoveryArchive(archive.value(),allow));
    QVERIFY(!other.mergeRecoveryArchive(archive.value(),checksum(archive.value()),u"restorer",now.addSecs(1),allow));
}
void TestLocalControlRecovery::conflictsAndRevokedAuthorizationRollBackWholeMerge(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    LocalControlRepository source(dir.filePath("source.sqlite"),configuration());
    QVERIFY(source.openAndRecover(now));
    int attempts=0;auto owner=service(source,attempts);
    QVERIFY(owner.request(request("a-first","key-a","target-a"),actor,now).succeeded());
    QVERIFY(owner.request(request("z-conflict","remote-key"),actor,now).succeeded());
    const auto archive=source.exportRecoveryArchive(u"publisher",allow);QVERIFY(archive);
    const auto digest=checksum(archive.value());
    const auto filename=dir.filePath("dest.sqlite");
    {
        LocalControlRepository dest(filename,configuration());
        QVERIFY(dest.openAndRecover(now));
        int checked=0;
        const auto revoked=dest.mergeRecoveryArchive(archive.value(),digest,u"restorer",now.addSecs(2),
            [&]{return ++checked==1;});
        QVERIFY(!revoked);QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(dest.listCommands(u"project-1").value().isEmpty());
        auto local=service(dest,attempts);
        QVERIFY(local.request(request("z-conflict","local-key"),actor,now).succeeded());
        const auto busy=dest.mergeRecoveryArchive(archive.value(),digest,u"restorer",now.addSecs(2),allow);
        QVERIFY(!busy);QCOMPARE(busy.error().diagnosticCode,QStringLiteral("LOCAL_CONTROL_JOURNAL_BUSY"));
    }
    LocalControlRepository reopened(filename,configuration());
    QVERIFY(reopened.openAndRecover(now.addSecs(3))); // Existing unsent command expires.
    const auto conflicted=reopened.mergeRecoveryArchive(archive.value(),digest,u"restorer",now.addSecs(4),allow);
    QVERIFY(!conflicted);QCOMPARE(conflicted.error().diagnosticCode,QStringLiteral("LOCAL_CONTROL_ARCHIVE_CONFLICT"));
    const auto history=reopened.listCommands(u"project-1");QVERIFY(history);QCOMPARE(history.value().size(),1);
    QCOMPARE(history.value().first().idempotencyKey,QStringLiteral("local-key"));
    QCOMPARE(attempts,0);
}

QTEST_GUILESS_MAIN(TestLocalControlRecovery)
#include "test_local_control_recovery.moc"
