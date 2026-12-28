#include "powercommscada/app/ForwardConnectionJournal.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include <QTest>
#include <QSemaphore>
#include <QThread>
using namespace powercommscada;
using Journal=app::ForwardConnectionJournal;
using Observation=app::ForwardNodeConnectionObservation;
class TestJournal:public QObject {
 Q_OBJECT
private slots:
 void orderedWorkerAndBackupRoundtrip() {
    QVector<identity::audit::AuditEvent> written;
    auto *caller=QThread::currentThread();bool workerOwned=false;
    Journal journal([&] {workerOwned=QThread::currentThread()!=caller;return [&](const auto &e){written.push_back(e);return true;};});
    const auto now=QDateTime::currentDateTimeUtc();
    QVERIFY(journal.observe("project","revision","node",{Observation::Status::Connected,7,now}));
    QVERIFY(journal.observe("project","revision","node",{Observation::Status::Disconnected,7,now.addMSecs(1),integration::forward_::ForwardSessionCloseReason::ConfigurationChanged}));
    journal.stop();QVERIFY(workerOwned);QCOMPARE(written.size(),4);
    QCOMPARE(written[0].details["phase"].toString(),QString("started"));
    QCOMPARE(written[1].context.requestId,QString("epoch:7"));
    QCOMPARE(written[2].context.reasonCode,QString("configuration_changed"));
    QCOMPARE(written[3].details["phase"].toString(),QString("stopped"));
    QCOMPARE(journal.stats().committed,quint64(4));QCOMPARE(journal.stats().pending,quint64(0));
    quint64 sequence=0;
    for(const auto &e:written){
        identity::audit::PreparedAuditEvent prepared;QVERIFY(identity::audit::AuditWriter::prepare(e,&prepared));
        project::IdentityAuditPackageRecord record;record.stableId=prepared.stableId;
        record.record={QString::number(++sequence),e.projectId,e.actorId,e.action,e.subjectType,e.subjectId,e.outcome,e.occurredAtUtc,e.details,e.moduleId,e.context,prepared.payloadSha256,prepared.stableId};
        const auto bytes=project::IdentityAuditPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
        std::optional<project::IdentityAuditPackageRecord> restored;
        QVERIFY(project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
        QCOMPARE(restored->record.auditContext.sourceId,journal.generation());
        QCOMPARE(restored->record.details,e.details);QCOMPARE(restored->record.payloadSha256,prepared.payloadSha256);
        QVERIFY(project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    }
    Journal restarted([]{return [](const auto &){return true;};});QVERIFY(restarted.generation()!=journal.generation());restarted.stop();
 }
 void boundedOverflowIsVisibleAndNotCoalesced(){
    QSemaphore entered,release;quint64 written=0;int lost=-1;
    Journal journal([&]{return [&](const auto &e){if(written++==0){entered.release();release.acquire();}if(e.details["phase"]=="stopped")lost=e.details["count"].toInt();return true;};});
    QVERIFY(entered.tryAcquire(1,5000));
    const Observation connected{Observation::Status::Connected,1,QDateTime::currentDateTimeUtc()};
    for(int i=1;i<Journal::MaximumPending;++i)QVERIFY(journal.observe("p","r","n",connected));
    QVERIFY(!journal.observe("p","r","n",connected));QCOMPARE(journal.stats().pending,quint64(Journal::MaximumPending));
    release.release();journal.stop();QCOMPARE(written,quint64(Journal::MaximumPending+1));QCOMPARE(lost,1);
    QCOMPARE(journal.stats().rejected,quint64(1));QCOMPARE(journal.stats().failed,quint64(0));
 }
 void failureLatchesAndNeverRetriesUnknownCommit(){
    QSemaphore entered,release;int writes=0;
    Journal journal([&]{return [&](const auto &){++writes;entered.release();release.acquire();return false;};});
    QVERIFY(entered.tryAcquire(1,5000));
    QVERIFY(journal.observe("p","r","n",{Observation::Status::Connected,1,QDateTime::currentDateTimeUtc()}));
    release.release();QTRY_VERIFY(journal.stats().stopped);
    QVERIFY(!journal.observe("p","r","n",{Observation::Status::Connected,2,QDateTime::currentDateTimeUtc()}));
    journal.stop();QCOMPARE(writes,1);QCOMPARE(journal.stats().failed,quint64(2));QCOMPARE(journal.stats().rejected,quint64(1));
 }
 void preparedMemoryRecoversWithoutReorderingOrChangingIdentity(){
    using Record = identity::audit::PreparedAuditEvent;
    QVector<Record> attempts;
    QSet<QString> written;
    int connections=0;
    Journal journal(Journal::ReplayableMemory{[&]()->Journal::ReliableSink {
        if (++connections==1) return {}; // Initial connection unavailable.
        return [&](const Record &record) {
            attempts.push_back(record);
            written.insert(record.stableId);
            // The first connection that reached the table lost its receipt.
            return attempts.size()==1 ? Journal::Delivery::Retry : Journal::Delivery::Committed;
        };
    }});
    const auto now=QDateTime::currentDateTimeUtc();
    QVERIFY(journal.observe("project","revision","node",{Observation::Status::Connected,1,now}));
    QVERIFY(journal.observe("project","revision","node",{Observation::Status::Disconnected,1,now.addMSecs(1)}));
    QTRY_COMPARE(journal.stats().committed,quint64(3));
    const auto ready=journal.stats();
    QVERIFY(!ready.durable && ready.healthy() && !ready.deliveryBlocked);
    QCOMPARE(ready.pending,quint64(0));
    QCOMPARE(ready.retries,quint64(2));
    journal.stop();
    QCOMPARE(connections,3);
    QCOMPARE(written.size(),4);
    QCOMPARE(attempts.size(),5);
    for (const auto &attempt:attempts) QVERIFY(identity::audit::AuditWriter::verify(attempt));
    QCOMPARE(attempts[0].stableId,attempts[1].stableId);
    QCOMPARE(attempts[0].payloadSha256,attempts[1].payloadSha256);
    QCOMPARE(attempts[0].event.occurredAtUtc,attempts[1].event.occurredAtUtc);
    QStringList phases;
    for (const auto &attempt:attempts) phases.append(attempt.event.details["phase"].toString());
    QCOMPARE(phases,QStringList({"started","started","connected","disconnected","stopped"}));
 }
 void preparedMemoryFailsClosedOnConflictOrRetryExhaustion(){
    for (const auto outcome : {Journal::Delivery::Conflict,Journal::Delivery::Retry}) {
        int attempts=0;
        Journal journal(Journal::ReplayableMemory{[&]()->Journal::ReliableSink {
            return [&](const auto &) { ++attempts; return outcome; };
        }});
        QTRY_VERIFY(journal.stats().stopped);
        journal.stop();
        const auto stats=journal.stats();
        const bool conflict=outcome==Journal::Delivery::Conflict;
        QCOMPARE(attempts,conflict?1:3);
        QCOMPARE(stats.retries,quint64(attempts-1));
        QCOMPARE(stats.conflicts,quint64(conflict));
        QCOMPARE(stats.failed,quint64(1));
        QCOMPARE(stats.committed,quint64(0));
        QVERIFY(!stats.healthy() && stats.deliveryBlocked);
        QVERIFY(!journal.observe("project","revision","node",
            {Observation::Status::Connected,2,QDateTime::currentDateTimeUtc()}));
        QCOMPARE(journal.stats().rejected,quint64(1));
    }
 }
 void invalidInputAndFactoryFailure(){
    Journal journal([]()->Journal::Sink{throw 1;});QTRY_VERIFY(journal.stats().stopped);
    QVERIFY(!journal.observe("p","r","n",{}));QCOMPARE(journal.stats().failed,quint64(1));journal.stop();
 }
};
QTEST_GUILESS_MAIN(TestJournal)
#include "test_forward_connection_journal.moc"
