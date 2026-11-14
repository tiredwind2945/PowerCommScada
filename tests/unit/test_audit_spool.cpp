#include "powercommscada/app/AuditJournal.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include <QTest>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSemaphore>
#include <QProcess>
#include <QThread>
#include <QElapsedTimer>
#include <cstdlib>
#include <atomic>
using namespace powercommscada;
using Spool=app::AuditSpool;
using Journal=app::AuditJournal;
using Record=identity::audit::PreparedAuditEvent;
namespace {
Record record(QString id={}) {
    identity::audit::AuditEvent e;e.actorId="anonymous";e.moduleId="security.authentication";e.action="identity.login.rejected";
    e.subjectType="session";e.subjectId="login";e.outcome="denied";e.occurredAtUtc=QDateTime::currentDateTimeUtc();
    Record r;identity::audit::AuditWriter::prepare(e,&r,nullptr,id);return r;
}
Spool::Options options(const QTemporaryDir &dir,quint64 capacity=64*1024*1024){return {dir.path(),"test-instance","runtime",capacity};}
}
class TestAuditSpool:public QObject {
 Q_OBJECT
private slots:
 void initTestCase(){
#ifndef Q_OS_LINUX
    QSKIP("Durable audit spool is explicitly Linux-only");
#endif
 }
 void abruptProcessExitRecoversOnlyDurableRecords(){
    QTemporaryDir dir;QProcess child;auto environment=QProcessEnvironment::systemEnvironment();
    environment.insert("POWERCOMM_AUDIT_CRASH_DIRECTORY",dir.path());child.setProcessEnvironment(environment);
    child.start(QCoreApplication::applicationFilePath(),{});QVERIFY(child.waitForFinished(10000));QCOMPARE(child.exitCode(),0);
    {Spool spool(options(dir));QVERIFY(spool.open());QCOMPARE(spool.entries().size(),size_t(2));}
    Journal recovered([]()->Journal::ReliableSink{return [](const Record &){return Journal::Delivery::Committed;};},options(dir));
    QTRY_VERIFY(recovered.stats().committed>=3);recovered.stop();QCOMPARE(recovered.stats().committed,quint64(4));
 }
 void canonicalDecodeRejectsUnknownOrAlteredRecord(){
    const auto r=record();auto bytes=identity::audit::AuditWriter::canonicalPayload(r.stableId,r.event);Record decoded;
    QVERIFY(identity::audit::AuditWriter::decodeCanonical(bytes,r.payloadSha256,&decoded));QCOMPARE(decoded.stableId,r.stableId);
    auto j=QJsonDocument::fromJson(bytes).object();j["extra"]="injected";
    QVERIFY(!identity::audit::AuditWriter::decodeCanonical(QJsonDocument(j).toJson(QJsonDocument::Compact),r.payloadSha256,&decoded));
    QVERIFY(!identity::audit::AuditWriter::decodeCanonical(bytes+" ",r.payloadSha256,&decoded));
    QVERIFY(!identity::audit::AuditWriter::decodeCanonical(bytes,QByteArray(64,'0'),&decoded));
 }
 void restartKeepsIdentityOrderAndDigest(){
    QTemporaryDir dir;const auto a=record(),b=record();
    {Spool s(options(dir));QVERIFY(s.open());QCOMPARE(s.put(a),Spool::PutResult::Stored);QCOMPARE(s.put(b),Spool::PutResult::Stored);
     Spool competing(options(dir));QVERIFY(!competing.open());QVERIFY(s.bytes()>0);}
    {Spool s(options(dir));QVERIFY(s.open());QCOMPARE(s.entries().size(),size_t(2));QCOMPARE(s.entries()[0].record.stableId,a.stableId);
     QCOMPARE(s.entries()[1].record.payloadSha256,b.payloadSha256);QVERIFY(s.acknowledge());QCOMPARE(s.entries().front().order,quint64(2));}
    {Spool s(options(dir));QVERIFY(s.open());QCOMPARE(s.entries().front().record.stableId,b.stableId);QVERIFY(s.acknowledge());QCOMPARE(s.bytes(),quint64(0));}
    auto wrong=options(dir);wrong.instanceId="other-instance";Spool s(wrong);QVERIFY(!s.open());
 }
 void offlineBackupRoundtripKeepsNativeCanonicalBytes(){
    QTemporaryDir source,parent;const auto r=record();
    {Spool spool(options(source));QVERIFY(spool.open());QCOMPARE(spool.put(r),Spool::PutResult::Stored);}
    const auto script=QFINDTESTDATA("../../tools/ops/audit_spool.py");QVERIFY(!script.isEmpty());
    QProcess copy;const auto destination=parent.path()+"/backup";
    copy.start("python3",{"-B",script,"copy",source.path(),"--instance","test-instance","--journal","runtime","--destination",destination});
    QVERIFY(copy.waitForFinished(10000));QVERIFY2(copy.exitCode()==0,copy.readAllStandardError().constData());
    const auto report=QJsonDocument::fromJson(copy.readAllStandardOutput()).object();QCOMPARE(report["recordCount"].toInt(),1);
    auto backup=options(parent);backup.directory=destination;Spool restored(backup);QVERIFY(restored.open());
    QCOMPARE(restored.entries().front().record.stableId,r.stableId);QCOMPARE(restored.entries().front().record.payloadSha256,r.payloadSha256);
    QProcess locked;locked.start("python3",{"-B",script,"verify",destination,"--instance","test-instance","--journal","runtime"});
    QVERIFY(locked.waitForFinished(10000));QVERIFY(locked.exitCode()!=0);
 }
 void corruptedAndUnfinishedFilesAreRetained(){
    QTemporaryDir dir;{Spool s(options(dir));QVERIFY(s.open());QCOMPARE(s.put(record()),Spool::PutResult::Stored);}
    const auto name=dir.path()+"/00000000000000000001.json";QFile file(name);QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate));
    file.write("{truncated");file.close();
    {Spool s(options(dir));QVERIFY(!s.open());}QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),QByteArray("{truncated"));file.close();
    QTemporaryDir orphan;QFile f(orphan.path()+"/.pending-interrupted.tmp");QVERIFY(f.open(QIODevice::WriteOnly));f.close();
    Spool s(options(orphan));QVERIFY(!s.open());QVERIFY(f.exists());
 }
 void unsafePermissionsLinksAndCapacity(){
    QTemporaryDir dir;QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner|QFile::ReadOther));
    {Spool s(options(dir));QVERIFY(!s.open());}QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
    {Spool s(options(dir,65536));QVERIFY(s.open());int count=0;while(s.put(record())==Spool::PutResult::Stored){++count;QVERIFY(count<1000);}
     QVERIFY(count>0);QVERIFY(s.bytes()<=65536);QCOMPARE(s.entries().size(),size_t(count));}
    QTemporaryDir link;QVERIFY(QFile::link(dir.path()+"/identity.json",link.path()+"/identity.json"));Spool symlink(options(link));QVERIFY(!symlink.open());
 }
 void outageRestartAndUnknownCommitDoNotDuplicate(){
    QTemporaryDir dir;const auto r=record();
    {Journal journal([]()->Journal::ReliableSink{return {};},options(dir));QVERIFY(journal.append(r.event));
     QTRY_VERIFY(journal.stats().durablePending>=2);QTRY_VERIFY(journal.stats().retries>0);
     QVERIFY(journal.stats().deliveryBlocked);journal.stop();QCOMPARE(journal.stats().failed,quint64(0));QCOMPARE(journal.stats().durablePending,quint64(3));}
    QSet<QString> committed;QHash<QString,QByteArray> digests;bool unknown=true;std::atomic_int attempts=0;
    Journal restarted([&]()->Journal::ReliableSink {return [&](const Record &p){
        ++attempts;
        if(digests.contains(p.stableId)&&digests[p.stableId]!=p.payloadSha256)return Journal::Delivery::Conflict;
        committed.insert(p.stableId);digests.insert(p.stableId,p.payloadSha256);
        if(unknown){unknown=false;return Journal::Delivery::Retry;}return Journal::Delivery::Committed;
    };},options(dir));
    QTRY_VERIFY(restarted.stats().committed>=4);restarted.stop();
    QCOMPARE(restarted.stats().committed,quint64(5));QCOMPARE(committed.size(),5);QCOMPARE(attempts.load(),6);
    QCOMPARE(restarted.stats().durablePending,quint64(0));QCOMPARE(restarted.stats().failed,quint64(0));
 }
 void conflictStopsAndPreservesOriginal(){
    QTemporaryDir dir;Journal journal([]()->Journal::ReliableSink{return [](const Record &){return Journal::Delivery::Conflict;};},options(dir));
    QTRY_VERIFY(journal.stats().stopped);QCOMPARE(journal.stats().conflicts,quint64(1));QVERIFY(journal.stats().durablePending>=1);
    QVERIFY(!journal.append(record().event));journal.stop();
    Spool s(options(dir));QVERIFY(s.open());QCOMPARE(s.entries().size(),size_t(journal.stats().durablePending));
 }
 void diskFullBackpressureAndShutdownLossAreVisible(){
    QTemporaryDir dir;Journal journal([]()->Journal::ReliableSink{return {};},options(dir,65536));
    int accepted=0;for(int i=0;i<1500;++i)if(journal.append(record().event))++accepted;
    QVERIFY(accepted>0);QTRY_VERIFY(journal.stats().spoolFull);QVERIFY(journal.stats().rejected>0);
    QVERIFY(journal.stats().spoolBytes<=65536);journal.stop();
    QVERIFY(journal.stats().failed>0);QCOMPARE(journal.stats().pending,journal.stats().durablePending);
    QCOMPARE(journal.stats().pending+journal.stats().failed,quint64(accepted+2)); // started and stopped markers
 }
 void fileWriteFailureStopsWithoutFallback(){
    QTemporaryDir dir;QSemaphore entered,release;
    Journal journal([&]()->Journal::ReliableSink{return [&](const Record &){entered.release();release.acquire();return Journal::Delivery::Retry;};},options(dir));
    QVERIFY(entered.tryAcquire(1,5000));QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::ExeOwner));
    QVERIFY(journal.append(record().event));release.release();QTRY_VERIFY(journal.stats().stopped);
    QVERIFY(journal.stats().storageError);QCOMPARE(journal.stats().failed,quint64(1));QCOMPARE(journal.stats().durablePending,quint64(1));
    journal.stop();QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
 }
};
int main(int argc,char **argv){
    QCoreApplication application(argc,argv);
    const auto crashDirectory=qEnvironmentVariable("POWERCOMM_AUDIT_CRASH_DIRECTORY");
    if(!crashDirectory.isEmpty()){
        Journal journal([]()->Journal::ReliableSink{return {};},{crashDirectory,"test-instance","runtime",64*1024*1024});
        if(!journal.append(record().event))std::_Exit(2);
        QElapsedTimer elapsed;elapsed.start();while(journal.stats().durablePending<2&&elapsed.elapsed()<5000)QThread::msleep(10);
        std::_Exit(journal.stats().durablePending==2?0:3);
    }
    TestAuditSpool tests;return QTest::qExec(&tests,argc,argv);
}
#include "test_audit_spool.moc"
