#pragma once

#include "powercommscada/identity/Authorization.h"

#include <QDateTime>
#include <QSet>
#include <QString>
#include <QStringView>

namespace powercommscada::identity {

enum class SubjectType
{
    HumanUser,
    System,
};

struct RoleDefinition
{
    QString roleId;
    QString name;
    QSet<QString> permissions;
    bool enabled = true;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
    QSet<QString> delegablePermissions;

    bool operator==(const RoleDefinition &other) const;
};

struct SubjectRoleScopeBinding
{
    QString bindingId;
    SubjectType subjectType = SubjectType::HumanUser;
    QString subjectId;
    QString roleId;
    QString projectId;
    ScopeType scopeType = ScopeType::Project;
    QString scopeId;
    QDateTime validFromUtc;
    QDateTime validUntilUtc;
    bool enabled = true;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
    ScopeMatchPolicy scopeMatchPolicy = ScopeMatchPolicy::ExactV1;

    bool operator==(const SubjectRoleScopeBinding &other) const;
};

struct AuthorizationSnapshot
{
    quint64 authzVersion = 0;
    QVector<RoleBinding> bindings;
};

/// 已授权工程目录的公开读模型；不承载授权本身。
struct AuthorizedProjectSummary
{
    QString projectId;
    QString name;
    QString status;
    QString activeRevisionId;
    quint64 rowVersion = 1;
};

QString subjectTypeName(SubjectType type);
bool parseSubjectType(QStringView value, SubjectType *type);
QString scopeTypeName(ScopeType type);
bool parseScopeType(QStringView value, ScopeType *type);
bool validateRoleDefinition(const RoleDefinition &role, QString *error = nullptr);
bool validateSubjectRoleScopeBinding(const SubjectRoleScopeBinding &binding,
                                     QString *error = nullptr);

}  // namespace powercommscada::identity
