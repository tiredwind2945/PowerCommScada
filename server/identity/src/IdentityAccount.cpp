#include "powercommscada/identity/IdentityAccount.h"

#include <QRegularExpression>

namespace powercommscada::identity {
namespace {

bool fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

bool containsControlCharacter(QStringView value)
{
    for (const QChar character : value) {
        if (character.category() == QChar::Other_Control
            || character.category() == QChar::Other_Format
            || character.category() == QChar::Other_Surrogate) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool UserAccount::operator==(const UserAccount &other) const
{
    return userId == other.userId && username == other.username
           && normalizedUsername == other.normalizedUsername
           && displayName == other.displayName && enabled == other.enabled
           && passwordChangeRequired == other.passwordChangeRequired
           && authzVersion == other.authzVersion && rowVersion == other.rowVersion
           && createdAtUtc == other.createdAtUtc && updatedAtUtc == other.updatedAtUtc;
}

QString normalizeUsername(QStringView username)
{
    return username.toString().trimmed().normalized(QString::NormalizationForm_KC)
        .toCaseFolded();
}

bool validateUserAccount(const UserAccount &user, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(user.userId).hasMatch())
        return fail(QStringLiteral("userId 必须是 1～64 位稳定 ASCII 标识"), error);

    const QString username = user.username.trimmed();
    const QString normalized = normalizeUsername(username);
    if (username.isEmpty() || username.size() > 128 || normalized.isEmpty()
        || normalized.size() > 128 || containsControlCharacter(username)) {
        return fail(QStringLiteral("用户名必须是 1～128 个非控制字符"), error);
    }
    if (user.normalizedUsername != normalized)
        return fail(QStringLiteral("normalizedUsername 与用户名规范化结果不一致"), error);

    const QString displayName = user.displayName.trimmed();
    if (displayName.isEmpty() || displayName.size() > 256
        || containsControlCharacter(displayName)) {
        return fail(QStringLiteral("显示名称必须是 1～256 个非控制字符"), error);
    }
    if (user.authzVersion == 0 || user.rowVersion == 0)
        return fail(QStringLiteral("authzVersion 和 rowVersion 必须大于零"), error);

    const bool hasCreatedAt = user.createdAtUtc.isValid();
    const bool hasUpdatedAt = user.updatedAtUtc.isValid();
    if (hasCreatedAt != hasUpdatedAt)
        return fail(QStringLiteral("账号创建和更新时间必须同时存在或同时为空"), error);
    if (hasCreatedAt
        && (user.createdAtUtc.timeSpec() != Qt::UTC
            || user.updatedAtUtc.timeSpec() != Qt::UTC
            || user.updatedAtUtc < user.createdAtUtc)) {
        return fail(QStringLiteral("账号时间必须为 UTC 且更新时间不早于创建时间"), error);
    }
    return true;
}

bool validateLoginIdentityRecord(const LoginIdentityRecord &record, QString *error)
{
    if (!validateUserAccount(record.user, error))
        return false;
    if (!PasswordHasher().supports(record.password))
        return fail(QStringLiteral("密码摘要记录的算法、版本或参数不受支持"), error);
    return true;
}

}  // namespace powercommscada::identity
