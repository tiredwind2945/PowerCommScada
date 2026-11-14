#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include <QTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>
#include <QTemporaryDir>
#include <QProcess>
#include <QStandardPaths>
#include "powercommscada/identity/PermissionCatalog.h"
using namespace powercommscada;
namespace {
identity::audit::AuditEvent makeAuditEvent(){
    identity::audit::AuditEvent e;e.projectId="project-a";e.actorId="user-a";e.action="iam.role.update";e.subjectType="role";
    e.subjectId="role-a";e.outcome="success";e.occurredAtUtc=QDateTime::fromString("2026-10-13T08:00:00.123Z",Qt::ISODateWithMs);
    e.context.requestId="request-1";e.context.sessionId="11111111-1111-4111-8111-111111111111";e.context.sourceId="http.peer:local";
    e.context.reasonCode="ROLE_UPDATED";e.context.taskId="task-1";e.context.configRevision="revision-1";e.context.authzVersion=9007199254740993ULL;
    e.details={{"permissions",QJsonArray{"point.read","alarm.read"}},{"delegablePermissions",QJsonArray{"point.read"}},{"currentRoleName",QStringLiteral("运行查看员")}};return e;
}
}
class TestAuditWriter final:public QObject {
 Q_OBJECT
private slots:
 void maintenanceScopeIsExplicitAndBounded(){
    auto e=makeAuditEvent();e.action="alarm.shelve";e.moduleId="alarm";e.subjectType="alarm";e.details={{"shelvingReason","检修"},{"shelvingScope","rule"}};
    identity::audit::PreparedAuditEvent out;QVERIFY(identity::audit::AuditWriter::prepare(e,&out));QVERIFY(identity::audit::AuditWriter::verify(out));
    e.details["shelvingScope"]="global";QVERIFY(!identity::audit::AuditWriter::prepare(e,&out));
 }
 void sharedDetailsContractCoversCurrentProducers(){
    auto e=makeAuditEvent();identity::audit::PreparedAuditEvent out;
    const QVector<QJsonObject> details={
        {{"scopeMatchPolicy","descendant_read_v1"},{"previousScopeMatchPolicy","exact_v1"},{"changedFields",QJsonArray{"scopeMatchPolicy"}}},
        {{"shelvingScope","occurrence"},{"shelvingReason",QStringLiteral("检修\n恢复")}},
        {{"poolId","engineering"},{"capacity",1},{"inFlight",1},{"requestRoute","/api/v1/engineering/setup"}},
        {{"permissions",QJsonArray::fromStringList(identity::PermissionCatalog::knownPermissions().values())}}
    };
    for(const auto &detail:details){e.details=detail;QVERIFY(identity::audit::AuditWriter::prepare(e,&out));QVERIFY(identity::audit::AuditWriter::verify(out));}
    for(const auto &invalid:QVector<QJsonObject>{
        {{"shelvingReason","   "}},{{"shelvingReason",QString(513,'x')}},{{"shelvingReason",QString("x")+QChar(127)}},
        {{"scopeMatchPolicy","exact_v1\n"}},{{"capacity",true}},{{"capacity",-1}},{{"rowVersion","18446744073709551616"}}}){
        e.details=invalid;QVERIFY(!identity::audit::AuditWriter::prepare(e,&out));
    }
 }
 void nativeProducerPayloadPassesOfflineArchive(){
    const auto python=QStandardPaths::findExecutable("python3");QVERIFY(!python.isEmpty());
    const auto script=QFINDTESTDATA("../contracts/test_audit_archive.py");QVERIFY(!script.isEmpty());
    QTemporaryDir temporary;QVERIFY(temporary.isValid());QJsonArray records;
    const QVector<QJsonObject> variants={
        {{"shelvingScope","rule"},{"shelvingReason",QStringLiteral("检修\n恢复")}},
        {{"scopeMatchPolicy","exact_v1"},{"previousScopeMatchPolicy","descendant_read_v1"}},
        {{"permissions",QJsonArray::fromStringList(identity::PermissionCatalog::knownPermissions().values())}},
        {{"poolId","engineering"},{"inFlight",1},{"capacity",1},{"requestRoute","/api/v1/engineering/setup"}}
    };
    for(const auto &details:variants){
        auto event=makeAuditEvent();event.details=details;identity::audit::PreparedAuditEvent prepared;
        QVERIFY(identity::audit::AuditWriter::prepare(event,&prepared));
        records.append(QJsonObject{{"sequence",QString::number(records.size()+1)},
            {"event",QJsonDocument::fromJson(identity::audit::AuditWriter::canonicalPayload(prepared.stableId,prepared.event)).object()},
            {"payloadSha256",QString::fromLatin1(prepared.payloadSha256)}});
    }
    QFile input(temporary.filePath("records.json"));QVERIFY(input.open(QIODevice::WriteOnly));
    input.write(QJsonDocument(records).toJson(QJsonDocument::Compact));input.close();
    QProcess verifier;verifier.start(python,{"-B","-c",
        "import json,runpy,sys; m=runpy.run_path(sys.argv[1]); a=m['archive']; [a.record_valid(r) for r in json.load(open(sys.argv[2]))]",
        script,input.fileName()});
    QVERIFY(verifier.waitForFinished(30000));QVERIFY2(verifier.exitCode()==0,verifier.readAllStandardError().constData());
 }
 void packageJobAuditKeepsOnlyCorrelatedEvidence(){
    auto e=makeAuditEvent();e.projectId.clear();e.moduleId="project";e.action="package.job.created";
    e.subjectType="package_job";e.subjectId="package-job-1";e.context.taskId=e.subjectId;
    e.details={{"operationId","operation-1"},{"taskState","uploaded"},{"rowVersion","1"},
        {"afterDigest",QString(64,'a')}};
    identity::audit::PreparedAuditEvent prepared;
    QVERIFY(identity::audit::AuditWriter::prepare(e,&prepared,nullptr,"audit-package-1"));
    QVERIFY(identity::audit::AuditWriter::verify(prepared));
    e.details["artifactPath"]="private";
    QVERIFY(!identity::audit::AuditWriter::prepare(e,&prepared));
 }
 void canonicalDigestIsStableAndDetectsMetadataTampering(){
    auto e=makeAuditEvent();identity::audit::PreparedAuditEvent a,b;
    QVERIFY(identity::audit::AuditWriter::prepare(e,&a,nullptr,"audit-1"));
    e.details["permissions"]=QJsonArray{"alarm.read","point.read"};
    QVERIFY(identity::audit::AuditWriter::prepare(e,&b,nullptr,"audit-1"));QCOMPARE(a.payloadSha256,b.payloadSha256);
    QVERIFY(identity::audit::AuditWriter::verify(a));a.event.context.reasonCode="DIFFERENT";QVERIFY(!identity::audit::AuditWriter::verify(a));
 }
 void refusesSecretsTokensPathsAndUnsafeDigestProjections(){
    auto e=makeAuditEvent();identity::audit::PreparedAuditEvent out;
    for(const auto &key:{"password","rawToken","tokenHash","headers","path","derivedKey"}){
        e=makeAuditEvent();e.details[key]="private";QVERIFY(!identity::audit::AuditWriter::prepare(e,&out));
    }
    e=makeAuditEvent();e.context.sessionId=QString(43,'A');QVERIFY(!identity::audit::AuditWriter::prepare(e,&out));
    QVERIFY(identity::audit::AuditWriter::safeProjectionDigest({{"password","guessable-secret"}}).isEmpty());
    QVERIFY(!identity::audit::AuditWriter::safeProjectionDigest({{"enabled",false},{"changedFields",QJsonArray{"enabled"}}}).isEmpty());
 }
 void sharedAuditBackupKeepsContextAndDropsImportedEvidence(){
    identity::audit::PreparedAuditEvent prepared;QVERIFY(identity::audit::AuditWriter::prepare(makeAuditEvent(),&prepared,nullptr,"audit-1"));
    project::IdentityAuditPackageRecord a;a.stableId=prepared.stableId;const auto&e=prepared.event;auto&r=a.record;
    r.auditId="18446744073709551614";r.projectId=e.projectId;r.actorId=e.actorId;r.action=e.action;r.subjectType=e.subjectType;r.subjectId=e.subjectId;
    r.outcome=e.outcome;r.occurredAtUtc=e.occurredAtUtc;r.details=e.details;r.moduleId=e.moduleId;r.auditContext=e.context;r.payloadSha256=prepared.payloadSha256;
    QString error;const auto bytes=project::IdentityAuditPackageCodec::encode(a,&error);QVERIFY2(!bytes.isEmpty(),qPrintable(error));
    std::optional<project::IdentityAuditPackageRecord> restored;
    QVERIFY2(project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored,&error),qPrintable(error));
    QCOMPARE(restored->record.auditContext.authzVersion,quint64(9007199254740993ULL));QCOMPARE(project::IdentityAuditPackageCodec::encode(*restored),bytes);
    auto modified=QJsonDocument::fromJson(bytes).object();auto context=modified["context"].toObject();context["sourceId"]="different-source";modified["context"]=context;
    QVERIFY(!project::IdentityAuditPackageCodec::decode(QJsonDocument(modified).toJson(),project::ProjectPackageImportMode::BackupRestore,&restored));
    QVERIFY(project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::ProjectImport,&restored));QVERIFY(!restored);
 }
};
QTEST_APPLESS_MAIN(TestAuditWriter)
#include "test_audit_writer.moc"
