#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/PermissionCatalog.h"
#include "powercommscada/identity/WorkspaceAccess.h"

#include <QTest>

using powercommscada::identity::AuthorizationEvaluator;
using powercommscada::identity::PermissionCatalog;
using powercommscada::identity::ResourceContext;
using powercommscada::identity::RoleBinding;
using powercommscada::identity::ScopeType;
using powercommscada::identity::WorkspaceAccess;
using powercommscada::identity::WorkspaceDefinition;
using powercommscada::identity::WorkspaceEntryDecision;

namespace {

const QDateTime kNow = QDateTime::fromString(QStringLiteral("2026-09-21T03:00:00Z"),
                                             Qt::ISODate);

RoleBinding binding(QString roleId, QString projectId, ScopeType scopeType, QString scopeId,
                    QSet<QString> permissions)
{
    RoleBinding result;
    result.subjectId = QStringLiteral("user-1");
    result.roleId = std::move(roleId);
    result.projectId = std::move(projectId);
    result.scopeType = scopeType;
    result.scopeId = std::move(scopeId);
    result.permissions = std::move(permissions);
    return result;
}

ResourceContext stationResource(QString projectId, QString stationId)
{
    ResourceContext resource;
    resource.projectId = std::move(projectId);
    resource.scopeIds.insert(ScopeType::Station, std::move(stationId));
    return resource;
}

QVector<WorkspaceDefinition> standardWorkspaces()
{
    return {
        {QStringLiteral("ops"), QStringLiteral("运行监控"),
         QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
         QStringLiteral("monitor"), 10, true},
        {QStringLiteral("engineering"), QStringLiteral("工程配置"),
         QStringLiteral("workspace.engineering.enter"), QStringLiteral("/engineering"),
         QStringLiteral("settings"), 20, true},
        {QStringLiteral("diagnostics"), QStringLiteral("调试维护"),
         QStringLiteral("workspace.diagnostics.enter"), QStringLiteral("/diagnostics"),
         QStringLiteral("tools"), 30, true},
    };
}

}  // namespace

class TestAuthorization : public QObject
{
    Q_OBJECT

private slots:
    void permissionCatalogContainsRequiredKeys();
    void requiresPermissionAndScopeOnSameBinding();
    void matchesAncestorScopeWithinSameProject();
    void rejectsExpiredDisabledAndUnknownGrants();
    void workspaceChoiceDependsOnDistinctAvailableWorkspaces();
    void filtersDisabledAndOutOfScopeWorkspaces();
};

void TestAuthorization::permissionCatalogContainsRequiredKeys()
{
    QVERIFY(PermissionCatalog::contains(QStringLiteral("workspace.ops.enter")));
    QVERIFY(PermissionCatalog::contains(QStringLiteral("control.request")));
    QVERIFY(PermissionCatalog::contains(QStringLiteral("project.activate")));
    QVERIFY(PermissionCatalog::contains(QStringLiteral("iam.system.manage")));
    QVERIFY(!PermissionCatalog::contains(QStringLiteral("package.grants.super-admin")));
}

void TestAuthorization::requiresPermissionAndScopeOnSameBinding()
{
    const QVector<RoleBinding> bindings = {
        binding(QStringLiteral("controller-a"), QStringLiteral("project-1"), ScopeType::Station,
                QStringLiteral("station-a"), {QStringLiteral("control.request")}),
        binding(QStringLiteral("viewer-b"), QStringLiteral("project-1"), ScopeType::Station,
                QStringLiteral("station-b"), {QStringLiteral("point.read")}),
    };

    AuthorizationEvaluator evaluator;
    QVERIFY(evaluator.allows(QStringLiteral("user-1"), bindings,
                             QStringLiteral("control.request"),
                             stationResource(QStringLiteral("project-1"),
                                             QStringLiteral("station-a")),
                             kNow));
    QVERIFY(!evaluator.allows(QStringLiteral("user-1"), bindings,
                              QStringLiteral("control.request"),
                              stationResource(QStringLiteral("project-1"),
                                              QStringLiteral("station-b")),
                              kNow));
}

void TestAuthorization::matchesAncestorScopeWithinSameProject()
{
    const QVector<RoleBinding> bindings = {
        binding(QStringLiteral("station-viewer"), QStringLiteral("project-1"),
                ScopeType::Station, QStringLiteral("station-a"),
                {QStringLiteral("point.read")}),
    };

    ResourceContext point;
    point.projectId = QStringLiteral("project-1");
    point.scopeIds.insert(ScopeType::Station, QStringLiteral("station-a"));
    point.scopeIds.insert(ScopeType::Equipment, QStringLiteral("equipment-7"));
    point.scopeIds.insert(ScopeType::Point, QStringLiteral("point-9"));

    AuthorizationEvaluator evaluator;
    QVERIFY(evaluator.allows(QStringLiteral("user-1"), bindings,
                             QStringLiteral("point.read"), point, kNow));

    point.projectId = QStringLiteral("project-2");
    QVERIFY(!evaluator.allows(QStringLiteral("user-1"), bindings,
                              QStringLiteral("point.read"), point, kNow));
}

void TestAuthorization::rejectsExpiredDisabledAndUnknownGrants()
{
    RoleBinding expired = binding(QStringLiteral("expired"), QStringLiteral("project-1"),
                                  ScopeType::Project, QStringLiteral("project-1"),
                                  {QStringLiteral("project.read")});
    expired.validUntil = kNow;

    RoleBinding disabled = binding(QStringLiteral("disabled"), QStringLiteral("project-1"),
                                   ScopeType::Project, QStringLiteral("project-1"),
                                   {QStringLiteral("project.read")});
    disabled.enabled = false;

    RoleBinding unknown = binding(QStringLiteral("unknown"), QStringLiteral("project-1"),
                                  ScopeType::Project, QStringLiteral("project-1"),
                                  {QStringLiteral("unregistered.action")});

    ResourceContext project;
    project.projectId = QStringLiteral("project-1");

    AuthorizationEvaluator evaluator;
    const QVector<RoleBinding> bindings = {expired, disabled, unknown};
    QVERIFY(!evaluator.allows(QStringLiteral("user-1"), bindings,
                              QStringLiteral("project.read"), project, kNow));
    QVERIFY(!evaluator.allows(QStringLiteral("user-1"), bindings,
                              QStringLiteral("unregistered.action"), project, kNow));
}

void TestAuthorization::workspaceChoiceDependsOnDistinctAvailableWorkspaces()
{
    WorkspaceAccess access;
    const QVector<WorkspaceDefinition> workspaces = standardWorkspaces();

    const auto none = access.evaluate(QStringLiteral("user-1"), {}, workspaces, kNow);
    QCOMPARE(none.decision, WorkspaceEntryDecision::NoAccess);
    QVERIFY(none.availableWorkspaces.isEmpty());

    const QVector<RoleBinding> sameWorkspaceRoles = {
        binding(QStringLiteral("ops-reader"), QStringLiteral("project-1"), ScopeType::Project,
                QStringLiteral("project-1"), {QStringLiteral("workspace.ops.enter")}),
        binding(QStringLiteral("ops-operator"), QStringLiteral("project-1"), ScopeType::Project,
                QStringLiteral("project-1"),
                {QStringLiteral("workspace.ops.enter"), QStringLiteral("alarm.ack")}),
    };
    const auto single =
        access.evaluate(QStringLiteral("user-1"), sameWorkspaceRoles, workspaces, kNow);
    QCOMPARE(single.decision, WorkspaceEntryDecision::EnterSingle);
    QCOMPARE(single.availableWorkspaces.size(), 1);
    QCOMPARE(single.availableWorkspaces.front().id, QStringLiteral("ops"));

    QVector<RoleBinding> multipleWorkspaceRoles = sameWorkspaceRoles;
    multipleWorkspaceRoles.push_back(
        binding(QStringLiteral("engineer"), QStringLiteral("project-1"), ScopeType::Project,
                QStringLiteral("project-1"),
                {QStringLiteral("workspace.engineering.enter")}));
    const auto multiple =
        access.evaluate(QStringLiteral("user-1"), multipleWorkspaceRoles, workspaces, kNow);
    QCOMPARE(multiple.decision, WorkspaceEntryDecision::Choose);
    QCOMPARE(multiple.availableWorkspaces.size(), 2);
    QCOMPARE(multiple.availableWorkspaces.at(0).id, QStringLiteral("ops"));
    QCOMPARE(multiple.availableWorkspaces.at(1).id, QStringLiteral("engineering"));
}

void TestAuthorization::filtersDisabledAndOutOfScopeWorkspaces()
{
    QVector<WorkspaceDefinition> workspaces = standardWorkspaces();
    workspaces[0].enabled = false;
    workspaces.push_back(workspaces[1]);  // 重复注册不能生成两张卡片。

    const QVector<RoleBinding> bindings = {
        binding(QStringLiteral("all-entries"), QStringLiteral("project-1"), ScopeType::Project,
                QStringLiteral("project-1"),
                {QStringLiteral("workspace.ops.enter"),
                 QStringLiteral("workspace.engineering.enter")}),
        binding(QStringLiteral("invalid-scope"), QString(), ScopeType::Project, QString(),
                {QStringLiteral("workspace.diagnostics.enter")}),
    };

    WorkspaceAccess access;
    const auto result = access.evaluate(QStringLiteral("user-1"), bindings, workspaces, kNow);
    QCOMPARE(result.decision, WorkspaceEntryDecision::EnterSingle);
    QCOMPARE(result.availableWorkspaces.size(), 1);
    QCOMPARE(result.availableWorkspaces.front().id, QStringLiteral("engineering"));
}

QTEST_APPLESS_MAIN(TestAuthorization)

#include "test_authorization.moc"
