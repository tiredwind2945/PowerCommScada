#include "powercommscada/identity/audit/AuditRetention.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include <QJsonDocument>
#include <QTest>
#include <QUuid>
using namespace powercommscada;
using namespace identity::audit;
namespace {
AuditRetentionPolicy policy(){return {true,{{"operation",180},{"event",180},{"security",365},{"performance",7},{"network",30},{"system",30}},100,0};}
StoredAuditEvent row(QString action="network.channel.disconnected"){
    AuditEvent e;e.actorId="system";e.action=action;e.subjectType="channel";e.subjectId="channel-a";e.moduleId="runtime";
    e.projectId="project-a";e.outcome="success";e.occurredAtUtc=QDateTime::fromString("2025-01-01T00:00:00.000Z",Qt::ISODateWithMs);
    StoredAuditEvent r;r.sequence=9007199254740993ULL;AuditWriter::prepare(e,&r.record,nullptr,"original-a");return r;
}
AuditRetentionArchive archive(){auto r=row();return {QUuid::createUuid().toString(QUuid::WithoutBraces),QByteArray(64,'a'),
    QDateTime::fromString("2026-11-14T01:00:00.000Z",Qt::ISODateWithMs),policy(),0,r.sequence,false,{r}};}
}
class TestAuditRetention:public QObject{
    Q_OBJECT
private slots:
    void policiesAreClosedAndStrict(){
        auto p=policy();AuditRetentionPolicy out;auto o=AuditRetention::encodePolicy(p);QVERIFY(AuditRetention::decodePolicy(o,&out));
        for(const auto &change:QList<QPair<QString,QJsonValue>>{{"extra",1},{"cleanupEnabled",1},{"batchLimit",true},{"batchLimit",1001},{"minimumArchiveFreeBytes",-1}}){
            auto bad=o;bad[change.first]=change.second;QVERIFY(!AuditRetention::decodePolicy(bad,&out));
        }
        auto days=o["categoryDays"].toObject();days["network"]=1.5;o["categoryDays"]=days;QVERIFY(!AuditRetention::decodePolicy(o,&out));
    }
    void longestCategoryAndInfiniteRetentionWin(){
        auto p=policy();const auto now=row().record.event.occurredAtUtc;
        QVERIFY(!AuditRetention::eligible(row(),p,now.addDays(30)));QVERIFY(AuditRetention::eligible(row(),p,now.addDays(30).addMSecs(1)));
        // identity.* belongs to both operation and security, so 365 days wins.
        auto r=row("identity.login");QVERIFY(!AuditRetention::eligible(r,p,now.addDays(200)));QVERIFY(AuditRetention::eligible(r,p,now.addDays(366)));
        p.categoryDays["operation"]=0;QVERIFY(!AuditRetention::eligible(r,p,now.addDays(1000)));
        r=row();r.legacyUnverified=true;QVERIFY(!AuditRetention::eligible(r,p,now.addDays(1000)));
        r=row();r.record.payloadSha256[0]='0';QVERIFY(!AuditRetention::eligible(r,p,now.addDays(1000)));
        QVERIFY(!AuditRetention::eligible(row("audit.retention.record"),p,now.addDays(1000)));
    }
    void archiveRoundtripAndCorruption(){
        auto a=archive();const auto bytes=AuditRetention::encode(a);QVERIFY(!bytes.isEmpty());AuditRetentionArchive out;
        QVERIFY(AuditRetention::decode(bytes,&out));QCOMPARE(out.records[0].sequence,quint64(9007199254740993ULL));QCOMPARE(AuditRetention::encode(out),bytes);
        QVERIFY(!AuditRetention::decode(bytes+'\n',&out));
        auto o=QJsonDocument::fromJson(bytes).object();o["unknown"]=1;QVERIFY(!AuditRetention::decode(QJsonDocument(o).toJson(QJsonDocument::Compact),&out));
        a.records.push_back(a.records[0]);QVERIFY(AuditRetention::encode(a).isEmpty());
        a=archive();a.scannedThrough--;QVERIFY(AuditRetention::encode(a).isEmpty());
        a=archive();a.policy.categoryDays["network"]=0;QVERIFY(AuditRetention::encode(a).isEmpty());
    }
    void permanentReceiptBindsOriginalAndSurvivesBackup(){
        auto a=archive();const auto original=a.records[0];auto r=AuditRetention::receipt(original,QByteArray(64,'b'),a.policy,"operator-a",a.capturedAtUtc);
        QVERIFY(AuditWriter::verify(r));StoredAuditEvent stored{original.sequence+1,r,false};quint64 prior=0;
        QVERIFY(AuditRetention::matchesReceipt(stored,original.record,&prior));QCOMPARE(prior,original.sequence);
        auto changed=original.record;changed.event.context.reasonCode="DIFFERENT";QVERIFY(AuditWriter::prepare(changed.event,&changed,nullptr,changed.stableId));
        QVERIFY(!AuditRetention::matchesReceipt(stored,changed));QVERIFY(!AuditRetention::eligible(stored,a.policy,a.capturedAtUtc.addDays(1000)));
        project::IdentityAuditPackageRecord record;record.stableId=r.stableId;const auto &e=r.event;
        record.record.auditId=QString::number(stored.sequence);record.record.projectId=e.projectId;record.record.actorId=e.actorId;
        record.record.action=e.action;record.record.subjectType=e.subjectType;record.record.subjectId=e.subjectId;record.record.outcome=e.outcome;
        record.record.occurredAtUtc=e.occurredAtUtc;record.record.details=e.details;record.record.moduleId=e.moduleId;
        record.record.auditContext=e.context;record.record.payloadSha256=r.payloadSha256;
        const auto bytes=project::IdentityAuditPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());std::optional<project::IdentityAuditPackageRecord> restored;
        QVERIFY(project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));
        QCOMPARE(project::IdentityAuditPackageCodec::encode(*restored),bytes);
        QVERIFY(project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::ProjectImport,&restored));QVERIFY(!restored);
    }
};
QTEST_APPLESS_MAIN(TestAuditRetention)
#include "test_audit_retention.moc"
