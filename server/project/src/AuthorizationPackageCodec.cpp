#include "powercommscada/project/AuthorizationPackageCodec.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

namespace powercommscada::project {
namespace {

bool fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

QString utcText(const QDateTime &value)
{
    return value.isValid() ? value.toUTC().toString(Qt::ISODateWithMs) : QString();
}

bool parseUtc(const QJsonValue &value, bool optional, QDateTime *output)
{
    if (!output || !value.isString())
        return false;
    if (value.toString().isEmpty()) {
        if (!optional)
            return false;
        *output = {};
        return true;
    }
    const QDateTime parsed = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    if (!parsed.isValid())
        return false;
    *output = parsed.toUTC();
    return true;
}

bool parseUInt64(const QJsonValue &value, quint64 *output)
{
    if (!output || !value.isString())
        return false;
    bool ok = false;
    const quint64 result = value.toString().toULongLong(&ok);
    if (!ok)
        return false;
    *output = result;
    return true;
}

QString subjectRewriteType(identity::SubjectType type)
{
    return type == identity::SubjectType::HumanUser
               ? QStringLiteral("user")
               : QStringLiteral("systemSubject");
}

}  // namespace

PackageParticipantDescriptor AuthorizationPackageCodec::descriptor()
{
    return PackageParticipantDescriptor{
        QStringLiteral("identity.authorization"),
        QStringLiteral("identity"),
        SchemaVersion,
        {QStringLiteral("identity.accounts"), QStringLiteral("project.metadata")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup},
    };
}

QByteArray AuthorizationPackageCodec::encode(const AuthorizationPackageRecord &record,
                                             QString *error)
{
    QSet<QString> roleIds;
    QJsonArray roles;
    for (const identity::RoleDefinition &role : record.roles) {
        QString validation;
        if (!identity::validateRoleDefinition(role, &validation)) {
            fail(QStringLiteral("授权包角色校验失败：%1").arg(validation), error);
            return {};
        }
        if (!role.createdAtUtc.isValid() || !role.updatedAtUtc.isValid()
            || roleIds.contains(role.roleId)) {
            fail(QStringLiteral("授权包角色缺少持久化时间或 roleId 重复"), error);
            return {};
        }
        roleIds.insert(role.roleId);

        QStringList permissions = role.permissions.values();
        std::sort(permissions.begin(), permissions.end());
        QJsonArray permissionArray;
        for (const QString &permission : permissions)
            permissionArray.append(permission);
        roles.append(QJsonObject{
            {QStringLiteral("roleId"), role.roleId},
            {QStringLiteral("name"), role.name},
            {QStringLiteral("permissions"), permissionArray},
            {QStringLiteral("enabled"), role.enabled},
            {QStringLiteral("rowVersion"), QString::number(role.rowVersion)},
            {QStringLiteral("createdAt"), utcText(role.createdAtUtc)},
            {QStringLiteral("updatedAt"), utcText(role.updatedAtUtc)},
        });
    }

    QSet<QString> bindingIds;
    QJsonArray bindings;
    for (const identity::SubjectRoleScopeBinding &binding : record.bindings) {
        QString validation;
        if (!identity::validateSubjectRoleScopeBinding(binding, &validation)) {
            fail(QStringLiteral("授权包绑定校验失败：%1").arg(validation), error);
            return {};
        }
        if (!binding.createdAtUtc.isValid() || !binding.updatedAtUtc.isValid()
            || bindingIds.contains(binding.bindingId)
            || !roleIds.contains(binding.roleId)) {
            fail(QStringLiteral("授权包绑定缺少时间、ID 重复或引用未知角色"), error);
            return {};
        }
        bindingIds.insert(binding.bindingId);
        bindings.append(QJsonObject{
            {QStringLiteral("bindingId"), binding.bindingId},
            {QStringLiteral("subjectType"), identity::subjectTypeName(binding.subjectType)},
            {QStringLiteral("subjectId"), binding.subjectId},
            {QStringLiteral("roleId"), binding.roleId},
            {QStringLiteral("projectId"), binding.projectId},
            {QStringLiteral("scopeType"), identity::scopeTypeName(binding.scopeType)},
            {QStringLiteral("scopeId"), binding.scopeId},
            {QStringLiteral("validFrom"), utcText(binding.validFromUtc)},
            {QStringLiteral("validUntil"), utcText(binding.validUntilUtc)},
            {QStringLiteral("enabled"), binding.enabled},
            {QStringLiteral("rowVersion"), QString::number(binding.rowVersion)},
            {QStringLiteral("createdAt"), utcText(binding.createdAtUtc)},
            {QStringLiteral("updatedAt"), utcText(binding.updatedAtUtc)},
        });
    }

    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("identityAuthorization")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("roles"), roles},
        {QStringLiteral("bindings"), bindings},
    }).toJson(QJsonDocument::Compact);
}

bool AuthorizationPackageCodec::decode(QByteArrayView payload,
                                       AuthorizationPackageImportMode mode,
                                       const ReferenceRewriteMap &rewrites,
                                       AuthorizationPackageRecord *record,
                                       QString *error)
{
    if (!record)
        return fail(QStringLiteral("授权包解码输出不能为空"), error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("授权记录不是有效 JSON 对象"), error);

    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("recordType")).toString()
            != QStringLiteral("identityAuthorization")
        || object.value(QStringLiteral("schemaVersion")).toInt() != SchemaVersion
        || !object.value(QStringLiteral("roles")).isArray()
        || !object.value(QStringLiteral("bindings")).isArray()) {
        return fail(QStringLiteral("授权记录类型、版本或集合无效"), error);
    }

    const bool rewrite = mode != AuthorizationPackageImportMode::SameIdentityDomainRestore;
    AuthorizationPackageRecord decoded;
    QSet<QString> sourceRoleIds;
    QSet<QString> targetRoleIds;
    for (const QJsonValue &value : object.value(QStringLiteral("roles")).toArray()) {
        if (!value.isObject())
            return fail(QStringLiteral("授权包角色项必须是对象"), error);
        const QJsonObject roleObject = value.toObject();
        identity::RoleDefinition role;
        const QString sourceRoleId = roleObject.value(QStringLiteral("roleId")).toString();
        role.roleId = sourceRoleId;
        role.name = roleObject.value(QStringLiteral("name")).toString();
        role.enabled = roleObject.value(QStringLiteral("enabled")).toBool();
        if (!parseUInt64(roleObject.value(QStringLiteral("rowVersion")), &role.rowVersion)
            || !roleObject.value(QStringLiteral("permissions")).isArray()) {
            return fail(QStringLiteral("授权包角色版本或权限集合无效"), error);
        }
        for (const QJsonValue &permission
             : roleObject.value(QStringLiteral("permissions")).toArray()) {
            if (!permission.isString())
                return fail(QStringLiteral("授权包权限键必须是字符串"), error);
            role.permissions.insert(permission.toString());
        }
        if (!parseUtc(roleObject.value(QStringLiteral("createdAt")), false,
                      &role.createdAtUtc)
            || !parseUtc(roleObject.value(QStringLiteral("updatedAt")), false,
                         &role.updatedAtUtc)) {
            return fail(QStringLiteral("授权包角色时间无效"), error);
        }
        if (sourceRoleIds.contains(sourceRoleId))
            return fail(QStringLiteral("授权包包含重复 roleId"), error);
        sourceRoleIds.insert(sourceRoleId);

        if (rewrite) {
            role.roleId = rewrites.rewrite(QStringLiteral("role"), sourceRoleId);
            if (role.roleId.isEmpty())
                return fail(QStringLiteral("跨域授权缺少 roleId 引用重写"), error);
            role.rowVersion = 1;
        }
        QString validation;
        if (!identity::validateRoleDefinition(role, &validation))
            return fail(QStringLiteral("授权包角色校验失败：%1").arg(validation), error);
        if (targetRoleIds.contains(role.roleId))
            return fail(QStringLiteral("授权包多个角色映射到同一目标"), error);
        targetRoleIds.insert(role.roleId);
        decoded.roles.push_back(std::move(role));
    }

    QSet<QString> bindingIds;
    for (const QJsonValue &value : object.value(QStringLiteral("bindings")).toArray()) {
        if (!value.isObject())
            return fail(QStringLiteral("授权包绑定项必须是对象"), error);
        const QJsonObject bindingObject = value.toObject();
        identity::SubjectRoleScopeBinding binding;
        const QString sourceBindingId =
            bindingObject.value(QStringLiteral("bindingId")).toString();
        const QString sourceSubjectId =
            bindingObject.value(QStringLiteral("subjectId")).toString();
        const QString sourceRoleId =
            bindingObject.value(QStringLiteral("roleId")).toString();
        const QString sourceProjectId =
            bindingObject.value(QStringLiteral("projectId")).toString();
        const QString sourceScopeId =
            bindingObject.value(QStringLiteral("scopeId")).toString();
        binding.bindingId = sourceBindingId;
        if (!identity::parseSubjectType(
                bindingObject.value(QStringLiteral("subjectType")).toString(),
                &binding.subjectType)
            || !identity::parseScopeType(
                bindingObject.value(QStringLiteral("scopeType")).toString(),
                &binding.scopeType)) {
            return fail(QStringLiteral("授权包主体或范围类型无效"), error);
        }
        binding.subjectId = sourceSubjectId;
        binding.roleId = sourceRoleId;
        binding.projectId = sourceProjectId;
        binding.scopeId = sourceScopeId;
        if (!parseUtc(bindingObject.value(QStringLiteral("validFrom")), true,
                      &binding.validFromUtc)
            || !parseUtc(bindingObject.value(QStringLiteral("validUntil")), true,
                         &binding.validUntilUtc)) {
            return fail(QStringLiteral("授权包绑定有效期无效"), error);
        }
        binding.enabled = bindingObject.value(QStringLiteral("enabled")).toBool();
        if (!parseUInt64(bindingObject.value(QStringLiteral("rowVersion")),
                         &binding.rowVersion)) {
            return fail(QStringLiteral("授权包绑定版本无效"), error);
        }
        if (!parseUtc(bindingObject.value(QStringLiteral("createdAt")), false,
                      &binding.createdAtUtc)
            || !parseUtc(bindingObject.value(QStringLiteral("updatedAt")), false,
                         &binding.updatedAtUtc)) {
            return fail(QStringLiteral("授权包绑定记录时间无效"), error);
        }

        if (bindingIds.contains(sourceBindingId))
            return fail(QStringLiteral("授权包包含重复 bindingId"), error);
        bindingIds.insert(sourceBindingId);
        if (!sourceRoleIds.contains(sourceRoleId))
            return fail(QStringLiteral("授权包绑定引用未知角色"), error);

        if (rewrite) {
            binding.bindingId = rewrites.rewrite(QStringLiteral("roleBinding"),
                                                 sourceBindingId);
            binding.subjectId = rewrites.rewrite(
                subjectRewriteType(binding.subjectType), sourceSubjectId);
            binding.roleId = rewrites.rewrite(QStringLiteral("role"), sourceRoleId);
            binding.projectId = rewrites.rewrite(QStringLiteral("project"),
                                                 sourceProjectId);
            if (binding.bindingId.isEmpty() || binding.subjectId.isEmpty()
                || binding.roleId.isEmpty() || binding.projectId.isEmpty()) {
                return fail(QStringLiteral("跨域授权缺少绑定、主体、角色或工程引用重写"),
                            error);
            }
            if (binding.scopeType == identity::ScopeType::Project) {
                binding.scopeId = binding.projectId;
            } else {
                binding.scopeId = rewrites.rewrite(
                    identity::scopeTypeName(binding.scopeType), sourceScopeId);
                if (binding.scopeId.isEmpty())
                    return fail(QStringLiteral("跨域授权缺少范围对象引用重写"), error);
            }
            binding.enabled = false;
            binding.rowVersion = 1;
        }

        QString validation;
        if (!identity::validateSubjectRoleScopeBinding(binding, &validation))
            return fail(QStringLiteral("授权包绑定校验失败：%1").arg(validation), error);
        decoded.bindings.push_back(std::move(binding));
    }

    *record = std::move(decoded);
    return true;
}

}  // namespace powercommscada::project
