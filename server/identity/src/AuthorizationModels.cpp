#include "powercommscada/identity/AuthorizationModels.h"

#include "powercommscada/identity/PermissionCatalog.h"

#include <QRegularExpression>

#include <utility>

namespace powercommscada::identity {
namespace {

bool fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

bool stableId(QStringView value, qsizetype maximumLength = 64)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]*$"));
    return !value.isEmpty() && value.size() <= maximumLength
           && pattern.match(value).hasMatch();
}

bool validOptionalUtc(const QDateTime &value)
{
    return !value.isValid() || value.timeSpec() == Qt::UTC;
}

}  // namespace

bool RoleDefinition::operator==(const RoleDefinition &other) const
{
    return roleId == other.roleId && name == other.name
           && permissions == other.permissions && enabled == other.enabled
           && rowVersion == other.rowVersion && createdAtUtc == other.createdAtUtc
           && updatedAtUtc == other.updatedAtUtc && delegablePermissions == other.delegablePermissions;
}

bool SubjectRoleScopeBinding::operator==(
    const SubjectRoleScopeBinding &other) const
{
    return bindingId == other.bindingId && subjectType == other.subjectType
           && subjectId == other.subjectId && roleId == other.roleId
           && projectId == other.projectId && scopeType == other.scopeType
           && scopeId == other.scopeId && validFromUtc == other.validFromUtc
           && validUntilUtc == other.validUntilUtc && enabled == other.enabled
           && rowVersion == other.rowVersion && createdAtUtc == other.createdAtUtc
           && updatedAtUtc == other.updatedAtUtc && scopeMatchPolicy == other.scopeMatchPolicy;
}

QString subjectTypeName(SubjectType type)
{
    switch (type) {
    case SubjectType::HumanUser:
        return QStringLiteral("human_user");
    case SubjectType::System:
        return QStringLiteral("system");
    }
    return {};
}

bool parseSubjectType(QStringView value, SubjectType *type)
{
    if (!type)
        return false;
    if (value == QStringLiteral("human_user")) {
        *type = SubjectType::HumanUser;
        return true;
    }
    if (value == QStringLiteral("system")) {
        *type = SubjectType::System;
        return true;
    }
    return false;
}

QString scopeTypeName(ScopeType type)
{
    switch (type) {
    case ScopeType::Project:
        return QStringLiteral("project");
    case ScopeType::Station:
        return QStringLiteral("station");
    case ScopeType::Area:
        return QStringLiteral("area");
    case ScopeType::Equipment:
        return QStringLiteral("equipment");
    case ScopeType::Point:
        return QStringLiteral("point");
    }
    return {};
}

bool parseScopeType(QStringView value, ScopeType *type)
{
    if (!type)
        return false;
    if (value == QStringLiteral("project")) {
        *type = ScopeType::Project;
        return true;
    }
    if (value == QStringLiteral("station")) {
        *type = ScopeType::Station;
        return true;
    }
    if (value == QStringLiteral("area")) {
        *type = ScopeType::Area;
        return true;
    }
    if (value == QStringLiteral("equipment")) {
        *type = ScopeType::Equipment;
        return true;
    }
    if (value == QStringLiteral("point")) {
        *type = ScopeType::Point;
        return true;
    }
    return false;
}

bool validateRoleDefinition(const RoleDefinition &role, QString *error)
{
    if (!stableId(role.roleId))
        return fail(QStringLiteral("roleId 必须是 1～64 位稳定 ASCII 标识"), error);
    const QString name = role.name.trimmed();
    if (name.isEmpty() || name.size() > 128)
        return fail(QStringLiteral("角色名称必须是 1～128 个非空字符"), error);
    for (const auto character : name)
        if (character.category() == QChar::Other_Control || character.category() == QChar::Other_Format || character.category() == QChar::Other_Surrogate)
            return fail(QStringLiteral("角色名称不能包含控制字符"),error);
    if (role.permissions.isEmpty())
        return fail(QStringLiteral("角色至少需要一个已登记权限"), error);
    for (const QString &permission : role.permissions) {
        if (!PermissionCatalog::contains(permission))
            return fail(QStringLiteral("角色包含未知权限：%1").arg(permission), error);
    }
    for (const QString &permission : role.delegablePermissions)
        if (!PermissionCatalog::contains(permission))
            return fail(QStringLiteral("角色包含未知可委派权限：%1").arg(permission), error);
    if (role.rowVersion == 0)
        return fail(QStringLiteral("角色 rowVersion 必须大于零"), error);
    const bool hasCreated = role.createdAtUtc.isValid();
    const bool hasUpdated = role.updatedAtUtc.isValid();
    if (hasCreated != hasUpdated || !validOptionalUtc(role.createdAtUtc)
        || !validOptionalUtc(role.updatedAtUtc)
        || (hasCreated && role.updatedAtUtc < role.createdAtUtc)) {
        return fail(QStringLiteral("角色时间必须成对、为 UTC 且顺序有效"), error);
    }
    return true;
}

bool validateSubjectRoleScopeBinding(const SubjectRoleScopeBinding &binding,
                                     QString *error)
{
    if (!stableId(binding.bindingId))
        return fail(QStringLiteral("bindingId 必须是 1～64 位稳定 ASCII 标识"), error);
    if (!stableId(binding.subjectId) || !stableId(binding.roleId)
        || !stableId(binding.projectId)) {
        return fail(QStringLiteral("绑定的 subjectId、roleId 和 projectId 必须是稳定标识"),
                    error);
    }
    if (!stableId(binding.scopeId, 128))
        return fail(QStringLiteral("scopeId 必须是 1～128 位稳定 ASCII 标识"), error);
    if (scopeMatchPolicyName(binding.scopeMatchPolicy).isEmpty()
        || (binding.scopeMatchPolicy == ScopeMatchPolicy::DescendantReadV1
            && binding.scopeType != ScopeType::Station && binding.scopeType != ScopeType::Area
            && binding.scopeType != ScopeType::Equipment))
        return fail(QStringLiteral("祖先只读策略仅适用站点、区域或设备范围"), error);
    if (binding.scopeType == ScopeType::Project
        && binding.scopeId != binding.projectId) {
        return fail(QStringLiteral("工程范围绑定的 scopeId 必须等于 projectId"), error);
    }
    if (!validOptionalUtc(binding.validFromUtc)
        || !validOptionalUtc(binding.validUntilUtc)
        || (binding.validFromUtc.isValid() && binding.validUntilUtc.isValid()
            && binding.validUntilUtc <= binding.validFromUtc)) {
        return fail(QStringLiteral("绑定有效期必须为 UTC 且结束时间晚于开始时间"), error);
    }
    if (binding.rowVersion == 0)
        return fail(QStringLiteral("绑定 rowVersion 必须大于零"), error);
    const bool hasCreated = binding.createdAtUtc.isValid();
    const bool hasUpdated = binding.updatedAtUtc.isValid();
    if (hasCreated != hasUpdated || !validOptionalUtc(binding.createdAtUtc)
        || !validOptionalUtc(binding.updatedAtUtc)
        || (hasCreated && binding.updatedAtUtc < binding.createdAtUtc)) {
        return fail(QStringLiteral("绑定记录时间必须成对、为 UTC 且顺序有效"), error);
    }
    return true;
}

}  // namespace powercommscada::identity
