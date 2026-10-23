#include "powercommscada/identity/Authorization.h"

#include "powercommscada/identity/PermissionCatalog.h"

namespace powercommscada::identity {

QString scopeMatchPolicyName(ScopeMatchPolicy policy)
{
    switch (policy) {
    case ScopeMatchPolicy::ExactV1: return QStringLiteral("exact_v1");
    case ScopeMatchPolicy::DescendantReadV1: return QStringLiteral("descendant_read_v1");
    }
    return {};
}

bool parseScopeMatchPolicy(QStringView value, ScopeMatchPolicy *policy)
{
    if (!policy) return false;
    if (value == u"exact_v1") { *policy = ScopeMatchPolicy::ExactV1; return true; }
    if (value == u"descendant_read_v1") { *policy = ScopeMatchPolicy::DescendantReadV1; return true; }
    return false;
}

bool isDescendantReadPermission(QStringView permission)
{
    return permission == u"equipment.read" || permission == u"point.read"
        || permission == u"history.read" || permission == u"alarm.read"
        || permission == u"diagnostics.read" || permission == u"workspace.ops.enter"
        || permission == u"workspace.diagnostics.enter";
}

bool AuthorizationEvaluator::allows(QStringView subjectId,
                                    const QVector<RoleBinding> &bindings,
                                    QStringView permission,
                                    const ResourceContext &resource,
                                    const QDateTime &nowUtc) const
{
    if (subjectId.isEmpty() || resource.projectId.isEmpty()
        || !PermissionCatalog::contains(permission)) {
        return false;
    }

    for (const RoleBinding &binding : bindings) {
        if (binding.subjectId != subjectId || !isActive(binding, nowUtc)
            || !binding.permissions.contains(permission.toString())) {
            continue;
        }

        // 动作和范围必须由正在检查的同一条绑定同时满足。
        if (scopeMatches(binding, resource))
            return true;
    }
    return false;
}

bool AuthorizationEvaluator::allowsRead(QStringView subjectId,
    const QVector<RoleBinding> &bindings, QStringView permission,
    const ResourceContext &resource, const QDateTime &nowUtc) const
{
    if (allows(subjectId, bindings, permission, resource, nowUtc)) return true;
    if (subjectId.isEmpty() || !resource.graphVersion || !resource.iamVersion
        || !isDescendantReadPermission(permission) || resource.projectId.isEmpty()) return false;
    for (const auto &binding : bindings) {
        if (binding.scopeMatchPolicy != ScopeMatchPolicy::DescendantReadV1
            || binding.subjectId != subjectId || !isActive(binding, nowUtc)
            || binding.projectId != resource.projectId || binding.scopeId.isEmpty()
            || !binding.permissions.contains(permission.toString())) continue;
        if ((binding.scopeType == ScopeType::Station || binding.scopeType == ScopeType::Area
             || binding.scopeType == ScopeType::Equipment)
            && resource.trustedAncestorIds.value(binding.scopeType).contains(binding.scopeId)) return true;
    }
    return false;
}

bool AuthorizationEvaluator::allowsInAnyScope(QStringView subjectId,
                                               const QVector<RoleBinding> &bindings,
                                               QStringView permission,
                                               const QDateTime &nowUtc) const
{
    if (subjectId.isEmpty() || !PermissionCatalog::contains(permission))
        return false;

    for (const RoleBinding &binding : bindings) {
        if (binding.subjectId != subjectId || !isActive(binding, nowUtc)
            || !binding.permissions.contains(permission.toString())) {
            continue;
        }

        ResourceContext boundScope;
        boundScope.projectId = binding.projectId;
        boundScope.scopeIds.insert(binding.scopeType, binding.scopeId);
        if (scopeMatches(binding, boundScope))
            return true;
    }
    return false;
}

bool AuthorizationEvaluator::isActive(const RoleBinding &binding, const QDateTime &nowUtc)
{
    if (!binding.enabled || binding.roleId.isEmpty() || !nowUtc.isValid()
        || scopeMatchPolicyName(binding.scopeMatchPolicy).isEmpty())
        return false;

    // 有效区间采用 [validFrom, validUntil)，空端点表示不设该侧期限。
    if (binding.validFrom.isValid() && nowUtc < binding.validFrom)
        return false;
    if (binding.validUntil.isValid() && nowUtc >= binding.validUntil)
        return false;
    return true;
}

bool AuthorizationEvaluator::scopeMatches(const RoleBinding &binding,
                                           const ResourceContext &resource)
{
    if (binding.projectId.isEmpty() || binding.projectId != resource.projectId
        || binding.scopeId.isEmpty()) {
        return false;
    }

    if (binding.scopeType == ScopeType::Project)
        return binding.scopeId == resource.projectId;

    return resource.scopeIds.value(binding.scopeType) == binding.scopeId;
}

}  // namespace powercommscada::identity
