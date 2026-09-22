#include "powercommscada/project/IdentityPackageCodec.h"

#include "powercommscada/identity/PasswordHasher.h"

#include <QJsonDocument>
#include <QJsonObject>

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

bool parseUInt64(const QJsonValue &value, quint64 *output)
{
    if (!output || !value.isString())
        return false;
    bool ok = false;
    const quint64 parsed = value.toString().toULongLong(&ok);
    if (!ok)
        return false;
    *output = parsed;
    return true;
}

bool parseCanonicalBase64(const QJsonValue &value, QByteArray *output)
{
    if (!output || !value.isString())
        return false;
    const QByteArray encoded = value.toString().toLatin1();
    const QByteArray decoded = QByteArray::fromBase64(encoded);
    if (decoded.toBase64() != encoded)
        return false;
    *output = decoded;
    return true;
}

}  // namespace

PackageParticipantDescriptor IdentityPackageCodec::descriptor()
{
    return PackageParticipantDescriptor{
        QStringLiteral("identity.accounts"),
        QStringLiteral("identity"),
        SchemaVersion,
        {},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup,
         PackageCoverage::SanitizedTemplate},
    };
}

QByteArray IdentityPackageCodec::encode(const IdentityPackageRecord &source,
                                        IdentityPackageExportMode mode,
                                        QString *error)
{
    identity::UserAccount user = source.user;
    QString validation;
    if (!identity::validateUserAccount(user, &validation)) {
        fail(QStringLiteral("身份导出记录校验失败：%1").arg(validation), error);
        return {};
    }
    if (!user.createdAtUtc.isValid() || !user.updatedAtUtc.isValid()) {
        fail(QStringLiteral("身份导出记录缺少持久化时间"), error);
        return {};
    }

    const bool includePassword = mode == IdentityPackageExportMode::EncryptedSensitive;
    if (includePassword
        && (!source.password.has_value()
            || !identity::PasswordHasher().supports(*source.password))) {
        fail(QStringLiteral("机密身份导出缺少受支持的密码摘要"), error);
        return {};
    }
    if (!includePassword) {
        user.enabled = false;
        user.passwordChangeRequired = true;
    }

    QJsonObject object{
        {QStringLiteral("recordType"), QStringLiteral("identityAccount")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("userId"), user.userId},
        {QStringLiteral("username"), user.username},
        {QStringLiteral("usernameNormalized"), user.normalizedUsername},
        {QStringLiteral("displayName"), user.displayName},
        {QStringLiteral("enabled"), user.enabled},
        {QStringLiteral("passwordChangeRequired"), user.passwordChangeRequired},
        {QStringLiteral("authzVersion"), QString::number(user.authzVersion)},
        {QStringLiteral("rowVersion"), QString::number(user.rowVersion)},
        {QStringLiteral("createdAt"), utcText(user.createdAtUtc)},
        {QStringLiteral("updatedAt"), utcText(user.updatedAtUtc)},
        {QStringLiteral("credentialIncluded"), includePassword},
    };

    if (includePassword) {
        const identity::StoredPasswordHash &password = *source.password;
        object.insert(QStringLiteral("credential"), QJsonObject{
            {QStringLiteral("algorithm"), password.algorithm},
            {QStringLiteral("formatVersion"), password.formatVersion},
            {QStringLiteral("iterations"), password.iterations},
            {QStringLiteral("salt"), QString::fromLatin1(password.salt.toBase64())},
            {QStringLiteral("derivedKey"),
             QString::fromLatin1(password.derivedKey.toBase64())},
            {QStringLiteral("pepperRef"), password.pepperRef},
        });
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool IdentityPackageCodec::decode(QByteArrayView payload,
                                  IdentityPackageImportMode mode,
                                  const ReferenceRewriteMap &rewrites,
                                  IdentityPackageRecord *record, QString *error)
{
    if (!record)
        return fail(QStringLiteral("身份包解码输出不能为空"), error);

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("身份记录不是有效 JSON 对象"), error);

    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("recordType")).toString()
            != QStringLiteral("identityAccount")
        || object.value(QStringLiteral("schemaVersion")).toInt() != SchemaVersion) {
        return fail(QStringLiteral("身份记录类型或 schemaVersion 不受支持"), error);
    }

    IdentityPackageRecord decoded;
    decoded.user.userId = object.value(QStringLiteral("userId")).toString();
    decoded.user.username = object.value(QStringLiteral("username")).toString();
    decoded.user.normalizedUsername =
        object.value(QStringLiteral("usernameNormalized")).toString();
    decoded.user.displayName = object.value(QStringLiteral("displayName")).toString();
    decoded.user.enabled = object.value(QStringLiteral("enabled")).toBool();
    decoded.user.passwordChangeRequired =
        object.value(QStringLiteral("passwordChangeRequired")).toBool();
    if (!parseUInt64(object.value(QStringLiteral("authzVersion")),
                     &decoded.user.authzVersion)
        || !parseUInt64(object.value(QStringLiteral("rowVersion")),
                        &decoded.user.rowVersion)) {
        return fail(QStringLiteral("身份记录版本字段无效"), error);
    }
    decoded.user.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    decoded.user.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (decoded.user.createdAtUtc.isValid())
        decoded.user.createdAtUtc = decoded.user.createdAtUtc.toUTC();
    if (decoded.user.updatedAtUtc.isValid())
        decoded.user.updatedAtUtc = decoded.user.updatedAtUtc.toUTC();

    const bool credentialIncluded =
        object.value(QStringLiteral("credentialIncluded")).toBool(false);
    if (credentialIncluded) {
        const QJsonObject credential = object.value(QStringLiteral("credential")).toObject();
        identity::StoredPasswordHash password;
        password.algorithm = credential.value(QStringLiteral("algorithm")).toString();
        password.formatVersion = credential.value(QStringLiteral("formatVersion")).toInt();
        password.iterations = credential.value(QStringLiteral("iterations")).toInt();
        password.pepperRef = credential.value(QStringLiteral("pepperRef")).toString();
        if (!parseCanonicalBase64(credential.value(QStringLiteral("salt")), &password.salt)
            || !parseCanonicalBase64(credential.value(QStringLiteral("derivedKey")),
                                     &password.derivedKey)
            || !identity::PasswordHasher().supports(password)) {
            return fail(QStringLiteral("身份记录密码摘要无效或不受支持"), error);
        }
        decoded.password = std::move(password);
    }

    if (mode == IdentityPackageImportMode::SameIdentityDomainRestore) {
        if (!decoded.password.has_value())
            return fail(QStringLiteral("同身份域恢复不能缺少密码摘要"), error);
    } else {
        const QString targetUserId =
            rewrites.rewrite(QStringLiteral("user"), decoded.user.userId);
        if (targetUserId.isEmpty())
            return fail(QStringLiteral("跨域或克隆身份缺少 userId 引用重写"), error);
        decoded.user.userId = targetUserId;
        decoded.user.enabled = false;
        decoded.user.passwordChangeRequired = true;
        decoded.user.authzVersion = 1;
        decoded.user.rowVersion = 1;
    }

    QString validation;
    if (!identity::validateUserAccount(decoded.user, &validation))
        return fail(QStringLiteral("身份记录校验失败：%1").arg(validation), error);

    *record = std::move(decoded);
    return true;
}

}  // namespace powercommscada::project
