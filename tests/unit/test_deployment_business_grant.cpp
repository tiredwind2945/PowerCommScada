#include "powercommscada/app/DeploymentBusinessGrant.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada;
namespace {
const auto now = QDateTime::fromString(QStringLiteral("2026-10-29T01:00:00.000Z"), Qt::ISODateWithMs);
identity::CurrentSessionResult session() {
    identity::UserAccount user{QStringLiteral("user-1"), QStringLiteral("engineer"),
        QStringLiteral("engineer"), QStringLiteral("Engineer"), true, false, 7, 1,
        now.addDays(-1), now.addSecs(-10)};
    const auto issued = identity::SessionTokenService{}.issue(user, now);
    Q_ASSERT(issued);
    identity::CurrentSessionSuccess success;
    success.user = user; success.session = issued->record; success.authorization.authzVersion = 7;
    identity::CurrentSessionResult result;
    result.outcome = identity::CurrentSessionOutcome::Success;
    result.evaluatedAtUtc = now; result.success = success;
    return result;
}
QJsonObject grant() {
    return {{"grantId", "grant-1"}, {"instanceId", "instance-1"}, {"subjectId", "user-1"},
        {"permission", "deployment.manage"}, {"authzVersion", "7"},
        {"validFrom", "2026-10-29T00:00:00.000Z"}, {"validUntil", "2026-10-29T02:00:00.000Z"}, {"enabled", true}};
}
QByteArray encode(const QJsonArray &grants) {
    return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"instanceId", "instance-1"}, {"grants", grants}}).toJson(QJsonDocument::Compact);
}
}

class TestDeploymentBusinessGrant : public QObject {
    Q_OBJECT
private slots:
    void requiresCurrentSessionAndExactInstanceGrant();
    void builtInAdministratorUsesLiveIamPermission();
    void rejectsMalformedOrAmbiguousConfiguration();
};

void TestDeploymentBusinessGrant::requiresCurrentSessionAndExactInstanceGrant() {
    const auto data = encode({grant()});
    auto current = session();
    QCOMPARE(app::authorizeDeploymentBusinessGrant(data, u"instance-1", current, now).value_or(QString()), QString("grant-1"));
    QVERIFY(!app::authorizeDeploymentBusinessGrant(data, u"instance-2", current, now));
    auto disabled = grant(); disabled["enabled"] = false;
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({disabled}), u"instance-1", current, now));
    auto other = grant(); other["subjectId"] = "user-2";
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({other}), u"instance-1", current, now));
    auto wrongVersion = grant(); wrongVersion["authzVersion"] = "8";
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({wrongVersion}), u"instance-1", current, now));
    current.success->authorization.authzVersion = 8;
    QVERIFY(!app::authorizeDeploymentBusinessGrant(data, u"instance-1", current, now));
    current = session(); current.success->session.revokedAtUtc = now;
    QVERIFY(!app::authorizeDeploymentBusinessGrant(data, u"instance-1", current, now));
    current = session(); current.evaluatedAtUtc = now.addSecs(-3);
    QVERIFY(!app::authorizeDeploymentBusinessGrant(data, u"instance-1", current, now));
    current = session();
    QVERIFY(!app::authorizeDeploymentBusinessGrant(data, u"instance-1", current, now.addSecs(3600)));
}

void TestDeploymentBusinessGrant::rejectsMalformedOrAmbiguousConfiguration() {
    auto current = session();
    auto unknownAction = grant(); unknownAction["permission"] = "project.edit";
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({unknownAction}), u"instance-1", current, now));
    auto duplicate = grant(); duplicate["subjectId"] = "other";
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({grant(), duplicate}), u"instance-1", current, now));
    auto unknownField = grant(); unknownField["extra"] = true;
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({unknownField}), u"instance-1", current, now));
    auto noncanonical = grant(); noncanonical["authzVersion"] = "07";
    QVERIFY(!app::authorizeDeploymentBusinessGrant(encode({noncanonical}), u"instance-1", current, now));
    QVERIFY(!app::authorizeDeploymentBusinessGrant("{", u"instance-1", current, now));
}

void TestDeploymentBusinessGrant::builtInAdministratorUsesLiveIamPermission() {
    auto current = session();
    current.success->user.userId = "builtin-admin";
    current.success->session.userId = "builtin-admin";
    identity::RoleBinding binding;
    binding.subjectId = "builtin-admin"; binding.roleId = "builtin-administrator";
    binding.projectId = "default-project"; binding.scopeId = "default-project";
    binding.permissions.insert("deployment.manage");
    current.success->authorization.bindings = {binding};
    const auto authorized = current;
    QVERIFY(app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current.success->authorization.bindings[0].enabled = false;
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current = authorized; current.success->authorization.bindings[0].permissions.clear();
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current = authorized; current.success->authorization.bindings[0].validUntil = now;
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current = authorized; current.success->authorization.bindings[0].scopeType = identity::ScopeType::Station;
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current = authorized; current.success->session.revokedAtUtc = now;
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current = authorized; current.evaluatedAtUtc = now.addSecs(-3);
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
    current = session(); current.success->user.username = "admin";
    current.success->authorization.bindings = {binding};
    QVERIFY(!app::authorizeDeploymentBusinessGrant({}, u"instance-1", current, now));
}

QTEST_MAIN(TestDeploymentBusinessGrant)
#include "test_deployment_business_grant.moc"
