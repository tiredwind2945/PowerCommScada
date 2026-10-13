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
};

/// 待访问资源及其祖先范围。访问设备时可同时给出所属站点/区域，供上级范围匹配。
struct ResourceContext
{
    QString projectId;
    QHash<ScopeType, QString> scopeIds;
};

class AuthorizationEvaluator
{
public:
    bool allows(QStringView subjectId, const QVector<RoleBinding> &bindings,
                QStringView permission, const ResourceContext &resource,
                const QDateTime &nowUtc) const;

    bool allowsInAnyScope(QStringView subjectId, const QVector<RoleBinding> &bindings,
                          QStringView permission, const QDateTime &nowUtc) const;

private:
    static bool isActive(const RoleBinding &binding, const QDateTime &nowUtc);
    static bool scopeMatches(const RoleBinding &binding, const ResourceContext &resource);
};

}  // namespace powercommscada::identity
