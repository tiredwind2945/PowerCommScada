#pragma once

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringView>
#include <QVector>

namespace powercommscada::identity {

enum class ScopeType
{
    Project,
    Station,
    Area,
    Equipment,
    Point,
};

enum class ScopeMatchPolicy { ExactV1, DescendantReadV1 };
QString scopeMatchPolicyName(ScopeMatchPolicy policy);
bool parseScopeMatchPolicy(QStringView value, ScopeMatchPolicy *policy);
bool isDescendantReadPermission(QStringView permission);

/// 一条角色绑定同时携带动作集合和数据范围，禁止跨绑定拼接授权。
struct RoleBinding
{
    QString subjectId;
    QString roleId;
    QString projectId;
    ScopeType scopeType = ScopeType::Project;
    QString scopeId;
    QSet<QString> permissions;
    QDateTime validFrom;
    QDateTime validUntil;
    bool enabled = true;
    /// Explicit grant authority; it never authorizes executing these actions.
    QSet<QString> delegablePermissions;
    ScopeMatchPolicy scopeMatchPolicy = ScopeMatchPolicy::ExactV1;
};

/// scopeIds contains exact resource identities only. Ancestors are resolved by
/// the server from the committed trusted graph, never from a request payload.
struct ResourceContext
{
    QString projectId;
    QHash<ScopeType, QString> scopeIds;
    QHash<ScopeType, QSet<QString>> trustedAncestorIds;
    quint64 graphVersion = 0;
    quint64 iamVersion = 0;
};

class AuthorizationEvaluator
{
public:
    bool allows(QStringView subjectId, const QVector<RoleBinding> &bindings,
                QStringView permission, const ResourceContext &resource,
                const QDateTime &nowUtc) const;

    /// Explicitly opted-in runtime read endpoints only; allows() remains exact.
    bool allowsRead(QStringView subjectId, const QVector<RoleBinding> &bindings,
                    QStringView permission, const ResourceContext &resource,
                    const QDateTime &nowUtc) const;

    bool allowsInAnyScope(QStringView subjectId, const QVector<RoleBinding> &bindings,
                          QStringView permission, const QDateTime &nowUtc) const;

private:
    static bool isActive(const RoleBinding &binding, const QDateTime &nowUtc);
    static bool scopeMatches(const RoleBinding &binding, const ResourceContext &resource);
};

}  // namespace powercommscada::identity
