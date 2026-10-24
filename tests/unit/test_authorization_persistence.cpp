#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QTest>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>

using powercommscada::identity::RoleDefinition;
using powercommscada::identity::ScopeType;
using powercommscada::identity::SubjectRoleScopeBinding;
using powercommscada::identity::SubjectType;
using powercommscada::identity::validateRoleDefinition;
using powercommscada::identity::validateSubjectRoleScopeBinding;
using powercommscada::project::AuthorizationPackageCodec;
using powercommscada::project::AuthorizationPackageImportMode;
using powercommscada::project::AuthorizationPackageRecord;
using powercommscada::project::IdentityPackageCodec;
using powercommscada::project::PackageCoverage;
using powercommscada::project::PackageParticipantDescriptor;
using powercommscada::project::PackageParticipantRegistry;
using powercommscada::project::ProjectPackageCodec;
using powercommscada::project::ReferenceRewriteMap;

namespace {

const QDateTime kCreated = QDateTime::fromString(
    QStringLiteral("2026-09-22T08:00:00.000Z"), Qt::ISODateWithMs);

RoleDefinition role()
{
    return RoleDefinition{
        QStringLiteral("role-operator"),
        QStringLiteral("运行操作员"),
        {QStringLiteral("workspace.ops.enter"), QStringLiteral("point.read"),
         QStringLiteral("alarm.ack")},
        true,
        4,
        kCreated,
        kCreated.addSecs(20),
    };
}

SubjectRoleScopeBinding binding()
{
    return SubjectRoleScopeBinding{
        QStringLiteral("binding-001"),
        SubjectType::HumanUser,
        QStringLiteral("user-001"),
        QStringLiteral("role-operator"),
        QStringLiteral("project-001"),
        ScopeType::Station,
        QStringLiteral("station-001"),
        kCreated,
        kCreated.addDays(30),
        true,
        2,
        kCreated,
        kCreated.addSecs(30),
    };
}

}  // namespace

class TestAuthorizationPersistence : public QObject
{
    Q_OBJECT

private slots:
    void rejectsUnknownPermissionsAndInvalidProjectScope();
    void packageRoundTripsSameIdentityDomain();
    void crossDomainRewriteDisablesBindings();
    void explicitDelegationRoundTripsWithoutGainingExecution();
    void legacyRestoreRetainsOnlyOriginalDelegationAuthority();
    void inheritedPolicyIsVersionedAndCloneDisablesIt();
};

void TestAuthorizationPersistence::rejectsUnknownPermissionsAndInvalidProjectScope()
{
    RoleDefinition invalidRole = role();
    invalidRole.permissions.insert(QStringLiteral("unknown.superuser"));
    QString error;
    QVERIFY(!validateRoleDefinition(invalidRole, &error));
    QVERIFY(error.contains(QStringLiteral("未知权限")));

    SubjectRoleScopeBinding invalidBinding = binding();
    invalidBinding.scopeType = ScopeType::Project;
    invalidBinding.scopeId = QStringLiteral("another-project");
    QVERIFY(!validateSubjectRoleScopeBinding(invalidBinding, &error));
    QVERIFY(error.contains(QStringLiteral("scopeId")));

    invalidBinding = binding();
    invalidBinding.validUntilUtc = invalidBinding.validFromUtc;
    QVERIFY(!validateSubjectRoleScopeBinding(invalidBinding, &error));
    QVERIFY(error.contains(QStringLiteral("有效期")));
}

void TestAuthorizationPersistence::packageRoundTripsSameIdentityDomain()
{
    const AuthorizationPackageRecord source{{role()}, {binding()}};
    QString error;
    const QByteArray payload = AuthorizationPackageCodec::encode(source, &error);
    QVERIFY2(!payload.isEmpty(), qPrintable(error));

    AuthorizationPackageRecord restored;
    QVERIFY2(AuthorizationPackageCodec::decode(
                 payload, AuthorizationPackageImportMode::SameIdentityDomainRestore,
                 {}, &restored, &error),
             qPrintable(error));
    QCOMPARE(restored.roles.size(), 1);
    QCOMPARE(restored.bindings.size(), 1);
    QVERIFY(restored.roles.front() == source.roles.front());
    QVERIFY(restored.bindings.front() == source.bindings.front());

    const auto descriptor = AuthorizationPackageCodec::descriptor();
    QCOMPARE(descriptor.participantId, QStringLiteral("identity.authorization"));
    QVERIFY(descriptor.dependencies.contains(QStringLiteral("identity.accounts")));
    QVERIFY(descriptor.dependencies.contains(QStringLiteral("project.metadata")));
    QVERIFY(descriptor.coverage.contains(PackageCoverage::FullProject));
    QVERIFY(!descriptor.coverage.contains(PackageCoverage::SanitizedTemplate));

    PackageParticipantRegistry registry;
    QVERIFY(registry.add(descriptor));
    QVERIFY(registry.add(IdentityPackageCodec::descriptor()));
    QVERIFY(registry.add(powercommscada::project::SystemSubjectPackageCodec::descriptor()));
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY2(registry.resolveOrder(PackageCoverage::FullProject, &ordered, &error),
             qPrintable(error));
    QCOMPARE(ordered.back().participantId, QStringLiteral("identity.authorization"));
}

void TestAuthorizationPersistence::crossDomainRewriteDisablesBindings()
{
    const AuthorizationPackageRecord source{{role()}, {binding()}};
    const QByteArray payload = AuthorizationPackageCodec::encode(source);
    QVERIFY(!payload.isEmpty());

    ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(QStringLiteral("role"), QStringLiteral("role-operator"),
                         QStringLiteral("role-target")));
    QVERIFY(rewrites.add(QStringLiteral("roleBinding"), QStringLiteral("binding-001"),
                         QStringLiteral("binding-target")));
    QVERIFY(rewrites.add(QStringLiteral("user"), QStringLiteral("user-001"),
                         QStringLiteral("user-target")));
    QVERIFY(rewrites.add(QStringLiteral("project"), QStringLiteral("project-001"),
                         QStringLiteral("project-target")));
    QVERIFY(rewrites.add(QStringLiteral("station"), QStringLiteral("station-001"),
                         QStringLiteral("station-target")));

    QString error;
    AuthorizationPackageRecord imported;
    QVERIFY2(AuthorizationPackageCodec::decode(
                 payload, AuthorizationPackageImportMode::CrossDomainImport,
                 rewrites, &imported, &error),
             qPrintable(error));
    QCOMPARE(imported.roles.front().roleId, QStringLiteral("role-target"));
    QCOMPARE(imported.roles.front().rowVersion, quint64{1});
    QCOMPARE(imported.bindings.front().bindingId, QStringLiteral("binding-target"));
    QCOMPARE(imported.bindings.front().subjectId, QStringLiteral("user-target"));
    QCOMPARE(imported.bindings.front().roleId, QStringLiteral("role-target"));
    QCOMPARE(imported.bindings.front().projectId, QStringLiteral("project-target"));
    QCOMPARE(imported.bindings.front().scopeId, QStringLiteral("station-target"));
    QVERIFY(!imported.bindings.front().enabled);
    QCOMPARE(imported.bindings.front().rowVersion, quint64{1});

    ReferenceRewriteMap incomplete;
    AuthorizationPackageRecord rejected;
    QVERIFY(!AuthorizationPackageCodec::decode(
        payload, AuthorizationPackageImportMode::Clone, incomplete,
        &rejected, &error));
    QVERIFY(error.contains(QStringLiteral("引用重写")));
}

void TestAuthorizationPersistence::explicitDelegationRoundTripsWithoutGainingExecution()
{
    auto sourceRole=role();sourceRole.permissions={QStringLiteral("iam.role.manage"),QStringLiteral("workspace.engineering.enter")};
    sourceRole.delegablePermissions={QStringLiteral("point.read"),QStringLiteral("alarm.read")};
    const auto bytes=AuthorizationPackageCodec::encode({{sourceRole},{binding()}});QVERIFY(!bytes.isEmpty());
    AuthorizationPackageRecord restored;QVERIFY(AuthorizationPackageCodec::decode(bytes,AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored));
    QCOMPARE(restored.roles.front().delegablePermissions,sourceRole.delegablePermissions);
    QVERIFY(!restored.roles.front().permissions.contains(QStringLiteral("point.read")));
    sourceRole.delegablePermissions.clear();const auto empty=AuthorizationPackageCodec::encode({{sourceRole},{binding()}});
    QVERIFY(AuthorizationPackageCodec::decode(empty,AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored));
    QVERIFY(restored.roles.front().delegablePermissions.isEmpty());
}
void TestAuthorizationPersistence::legacyRestoreRetainsOnlyOriginalDelegationAuthority()
{
    for(const bool manager:{false,true}) {
        auto sourceRole=role();if(manager)sourceRole.permissions.insert(QStringLiteral("iam.role.manage"));
        auto object=QJsonDocument::fromJson(AuthorizationPackageCodec::encode({{sourceRole},{binding()}})).object();object["schemaVersion"]=1;
        auto roles=object["roles"].toArray();auto oldRole=roles[0].toObject();oldRole.remove("delegablePermissions");roles[0]=oldRole;object["roles"]=roles;
        auto bindings=object["bindings"].toArray();auto oldBinding=bindings[0].toObject();oldBinding.remove("scopeMatchPolicy");bindings[0]=oldBinding;object["bindings"]=bindings;
        AuthorizationPackageRecord restored;QVERIFY(AuthorizationPackageCodec::decode(QJsonDocument(object).toJson(),AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored));
        if(manager){QVERIFY(restored.roles.front().permissions.contains(QStringLiteral("iam.role.read")));QCOMPARE(restored.roles.front().delegablePermissions,restored.roles.front().permissions);}
        else QVERIFY(restored.roles.front().delegablePermissions.isEmpty());
    }
}

void TestAuthorizationPersistence::inheritedPolicyIsVersionedAndCloneDisablesIt()
{
    auto scoped=binding(); scoped.scopeMatchPolicy=powercommscada::identity::ScopeMatchPolicy::DescendantReadV1;
    auto bytes=AuthorizationPackageCodec::encode({{role()},{scoped}}); QVERIFY(!bytes.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(bytes).object()["schemaVersion"].toInt(),3);
    QVERIFY(AuthorizationPackageCodec::encodeLegacyV2({{role()},{scoped}}).isEmpty());
    const auto legacyBytes=AuthorizationPackageCodec::encodeLegacyV2({{role()},{binding()}});QVERIFY(!legacyBytes.isEmpty());QCOMPARE(QJsonDocument::fromJson(legacyBytes).object()["schemaVersion"].toInt(),2);
    AuthorizationPackageRecord restored; QString error;
    QVERIFY2(AuthorizationPackageCodec::decode(bytes,AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored,&error),qPrintable(error));
    QCOMPARE(restored.bindings[0].scopeMatchPolicy,powercommscada::identity::ScopeMatchPolicy::DescendantReadV1);
    auto object=QJsonDocument::fromJson(bytes).object();auto bindings=object["bindings"].toArray();auto item=bindings[0].toObject();
    item.remove("scopeMatchPolicy");bindings[0]=item;object["bindings"]=bindings;
    QVERIFY(!AuthorizationPackageCodec::decode(QJsonDocument(object).toJson(),AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored));
    object["schemaVersion"]=2;
    QVERIFY(AuthorizationPackageCodec::decode(QJsonDocument(object).toJson(),AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored));
    QCOMPARE(restored.bindings[0].scopeMatchPolicy,powercommscada::identity::ScopeMatchPolicy::ExactV1);
    object["schemaVersion"]=3;item["scopeMatchPolicy"]="descendant_write_v1";bindings[0]=item;object["bindings"]=bindings;
    QVERIFY(!AuthorizationPackageCodec::decode(QJsonDocument(object).toJson(),AuthorizationPackageImportMode::SameIdentityDomainRestore,{},&restored));
    ReferenceRewriteMap rewrites;
    for(const auto &pair:QVector<QPair<QString,QPair<QString,QString>>>{{"role",{"role-operator","role-target"}},{"roleBinding",{"binding-001","binding-target"}},{"user",{"user-001","user-target"}},{"project",{"project-001","project-target"}},{"station",{"station-001","station-target"}}}) QVERIFY(rewrites.add(pair.first,pair.second.first,pair.second.second));
    QVERIFY(AuthorizationPackageCodec::decode(bytes,AuthorizationPackageImportMode::Clone,rewrites,&restored));
    QVERIFY(!restored.bindings[0].enabled); QCOMPARE(restored.bindings[0].scopeMatchPolicy,powercommscada::identity::ScopeMatchPolicy::ExactV1);
}

QTEST_APPLESS_MAIN(TestAuthorizationPersistence)

#include "test_authorization_persistence.moc"
