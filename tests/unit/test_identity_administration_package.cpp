#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <QTest>
#include <QJsonDocument>
#include <QJsonArray>

using namespace powercommscada;
namespace {
const QDateTime now = QDateTime::fromString(QStringLiteral("2026-10-13T03:00:00.123Z"), Qt::ISODateWithMs);
identity::SystemSubject system() {
    identity::SystemSubject s; s.systemId="system-a"; s.projectId="project-a"; s.displayName=QStringLiteral("上级调度");
    s.nodeId="node-a"; s.channelId="channel-a"; s.peerIdentity=QString(64, 'a');
    s.trustMode="certificate_fingerprint"; s.enabled=true; s.authzVersion=7; s.rowVersion=5;
    s.createdAtUtc=now.addDays(-2); s.updatedAtUtc=now; return s;
}
project::IdentityAuditPackageRecord audit() {
    project::IdentityAuditPackageRecord a; a.stableId="audit-immutable-uuid"; auto &r=a.record;
    r.auditId="18446744073709551614"; r.projectId="project-a"; r.actorId="user-a"; r.action="iam.system.update";
    r.subjectType="system"; r.subjectId="system-a"; r.outcome="success"; r.occurredAtUtc=now;
    r.details={{"enabled",false},{"rowVersion","5"},{"trustMode","unverified"},
        {"permissions",QJsonArray{QStringLiteral("point.read")}},
        {"previousPermissions",QJsonArray{QStringLiteral("point.read"),QStringLiteral("alarm.ack")}}}; return a;
}
}
class TestIdentityAdministrationPackage : public QObject {
    Q_OBJECT
private slots:
    void backupPreservesSystemTrustAndLargeAuditSequence();
    void importDisablesSystemAndDropsAudit();
    void cloneRewritesEverySystemReference();
    void membershipsRetainUnboundAccountsAndRejectMissingRewrites();
    void rejectsSecretsAndMalformedFields();
    void systemBindingsRequireExplicitReferenceRewrite();
    void participantCoverageIsExplicit();
};
void TestIdentityAdministrationPackage::backupPreservesSystemTrustAndLargeAuditSequence() {
    QString error; const auto source=system(); const auto payload=project::SystemSubjectPackageCodec::encode(source,&error);
    QVERIFY2(!payload.isEmpty(),qPrintable(error)); identity::SystemSubject restored;
    QVERIFY2(project::SystemSubjectPackageCodec::decode(payload,project::SystemSubjectPackageImportMode::SameIdentityDomainBackupRestore,{},&restored,&error),qPrintable(error));
    QCOMPARE(project::SystemSubjectPackageCodec::encode(restored),payload);
    QVERIFY(restored.enabled); QCOMPARE(restored.peerIdentity,source.peerIdentity); QCOMPARE(restored.authzVersion,quint64(7));
    const auto a=audit(); const auto auditBytes=project::IdentityAuditPackageCodec::encode(a,&error);
    QVERIFY2(!auditBytes.isEmpty(),qPrintable(error)); std::optional<project::IdentityAuditPackageRecord> b;
    QVERIFY2(project::IdentityAuditPackageCodec::decode(auditBytes,project::ProjectPackageImportMode::BackupRestore,&b,&error),qPrintable(error));
    QVERIFY(b); QCOMPARE(b->record.auditId,QStringLiteral("18446744073709551614")); QCOMPARE(b->stableId,a.stableId);
    QCOMPARE(project::IdentityAuditPackageCodec::encode(*b),auditBytes);
}
void TestIdentityAdministrationPackage::importDisablesSystemAndDropsAudit() {
    const auto bytes=project::SystemSubjectPackageCodec::encode(system()); identity::SystemSubject s;
    QVERIFY(project::SystemSubjectPackageCodec::decode(bytes,project::SystemSubjectPackageImportMode::ProjectImport,{},&s));
    QVERIFY(!s.enabled); QCOMPARE(s.trustMode,QStringLiteral("unverified")); QVERIFY(s.peerIdentity.isEmpty());
    QCOMPARE(s.authzVersion,quint64(1)); QCOMPARE(s.rowVersion,quint64(1));
    std::optional<project::IdentityAuditPackageRecord> a=audit();
    QVERIFY(project::IdentityAuditPackageCodec::decode(project::IdentityAuditPackageCodec::encode(*a),project::ProjectPackageImportMode::ProjectImport,&a));
    QVERIFY(!a);
}
void TestIdentityAdministrationPackage::cloneRewritesEverySystemReference() {
    project::ReferenceRewriteMap rewrites;
    for (const auto &kind : {"systemSubject","project","node","channel"}) {
        const QString source=QString(kind==QString("systemSubject")?"system":kind)+"-a";
        QVERIFY(rewrites.add(QString(kind),source,source+"-clone"));
    }
    identity::SystemSubject s; QString error;
    QVERIFY2(project::SystemSubjectPackageCodec::decode(project::SystemSubjectPackageCodec::encode(system()),project::SystemSubjectPackageImportMode::Clone,rewrites,&s,&error),qPrintable(error));
    QCOMPARE(s.systemId,QStringLiteral("system-a-clone")); QCOMPARE(s.projectId,QStringLiteral("project-a-clone"));
    QCOMPARE(s.nodeId,QStringLiteral("node-a-clone")); QCOMPARE(s.channelId,QStringLiteral("channel-a-clone")); QVERIFY(!s.enabled);
    project::ReferenceRewriteMap missing;
    QVERIFY(!project::SystemSubjectPackageCodec::decode(project::SystemSubjectPackageCodec::encode(system()),project::SystemSubjectPackageImportMode::Clone,missing,&s,&error));
}
void TestIdentityAdministrationPackage::membershipsRetainUnboundAccountsAndRejectMissingRewrites() {
    project::IdentityDirectoryPackageRecord source{"project-a",{"user-bound","user-unbound"},{"role-without-bindings"}};
    const auto bytes=project::IdentityDirectoryPackageCodec::encode(source); QVERIFY(!bytes.isEmpty());
    project::IdentityDirectoryPackageRecord restored; QVERIFY(project::IdentityDirectoryPackageCodec::decode(bytes,false,{},&restored));
    QCOMPARE(restored.userIds,source.userIds); QCOMPARE(restored.roleIds,source.roleIds);
    QVERIFY(!project::IdentityDirectoryPackageCodec::decode(bytes,true,{},&restored));
    project::ReferenceRewriteMap maps; QVERIFY(maps.add(u"project",u"project-a",u"project-b"));
    QVERIFY(maps.add(u"user",u"user-bound",u"user-bound-b")); QVERIFY(maps.add(u"user",u"user-unbound",u"user-unbound-b"));
    QVERIFY(maps.add(u"role",u"role-without-bindings",u"role-b"));
    QVERIFY(project::IdentityDirectoryPackageCodec::decode(bytes,true,maps,&restored));
    QCOMPARE(restored.projectId,QStringLiteral("project-b")); QCOMPARE(restored.userIds.size(),2);
    source.userIds.push_back("user-unbound"); QVERIFY(project::IdentityDirectoryPackageCodec::encode(source).isEmpty());
}
void TestIdentityAdministrationPackage::rejectsSecretsAndMalformedFields() {
    auto secret=audit(); secret.record.details.insert("token","private"); QVERIFY(project::IdentityAuditPackageCodec::encode(secret).isEmpty());
    secret=audit(); secret.record.details.insert("path","/private/server/key.pem"); QVERIFY(project::IdentityAuditPackageCodec::encode(secret).isEmpty());
    secret=audit(); secret.record.details.insert("permissions",QJsonArray{QStringLiteral("unknown.superuser")});
    QVERIFY(project::IdentityAuditPackageCodec::encode(secret).isEmpty());
    auto o=QJsonDocument::fromJson(project::SystemSubjectPackageCodec::encode(system())).object(); o["enabled"]="true";
    identity::SystemSubject out; QString error;
    QVERIFY(!project::SystemSubjectPackageCodec::decode(QJsonDocument(o).toJson(),project::SystemSubjectPackageImportMode::ProjectImport,{},&out,&error));
    o["enabled"]=true; o["schemaVersion"]=42;
    QVERIFY(!project::SystemSubjectPackageCodec::decode(QJsonDocument(o).toJson(),project::SystemSubjectPackageImportMode::ProjectImport,{},&out,&error));
    auto a=QJsonDocument::fromJson(project::IdentityAuditPackageCodec::encode(audit())).object(); a["auditSequence"]="0001";
    std::optional<project::IdentityAuditPackageRecord> result;
    QVERIFY(!project::IdentityAuditPackageCodec::decode(QJsonDocument(a).toJson(),project::ProjectPackageImportMode::BackupRestore,&result));
}
void TestIdentityAdministrationPackage::systemBindingsRequireExplicitReferenceRewrite() {
    identity::RoleDefinition role{"role-a",QStringLiteral("调度授权"),{"point.read"},true,1,now,now};
    identity::SubjectRoleScopeBinding binding{"binding-a",identity::SubjectType::System,"system-a","role-a","project-a",identity::ScopeType::Project,"project-a",{}, {},true,1,now,now};
    const auto bytes=project::AuthorizationPackageCodec::encode({{role},{binding}}); QVERIFY(!bytes.isEmpty());
    project::ReferenceRewriteMap maps; QVERIFY(maps.add(u"role",u"role-a",u"role-b"));
    QVERIFY(maps.add(u"roleBinding",u"binding-a",u"binding-b")); QVERIFY(maps.add(u"project",u"project-a",u"project-b"));
    project::AuthorizationPackageRecord restored;
    QVERIFY(!project::AuthorizationPackageCodec::decode(bytes,project::AuthorizationPackageImportMode::CrossDomainImport,maps,&restored));
    QVERIFY(maps.add(u"systemSubject",u"system-a",u"system-b"));
    QVERIFY(project::AuthorizationPackageCodec::decode(bytes,project::AuthorizationPackageImportMode::CrossDomainImport,maps,&restored));
    QCOMPARE(restored.bindings.front().subjectId,QStringLiteral("system-b")); QVERIFY(!restored.bindings.front().enabled);
}
void TestIdentityAdministrationPackage::participantCoverageIsExplicit() {
    project::PackageParticipantRegistry registry;
    for (const auto &d : {project::IdentityAuditPackageCodec::descriptor(),project::IdentityDirectoryPackageCodec::descriptor(),
        project::SystemSubjectPackageCodec::descriptor(),project::AuthorizationPackageCodec::descriptor(),
        project::IdentityPackageCodec::descriptor(),project::ProjectPackageCodec::descriptor()}) QVERIFY(registry.add(d));
    QVector<project::PackageParticipantDescriptor> list; QVERIFY(registry.resolveOrder(project::PackageCoverage::FullProject,&list));
    QCOMPARE(list.size(),5); QVERIFY(registry.resolveOrder(project::PackageCoverage::FullBackup,&list)); QCOMPARE(list.size(),6);
    QVERIFY(!project::IdentityAuditPackageCodec::descriptor().coverage.contains(project::PackageCoverage::FullProject));
}
QTEST_APPLESS_MAIN(TestIdentityAdministrationPackage)
#include "test_identity_administration_package.moc"
