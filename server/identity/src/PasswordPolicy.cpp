#include "powercommscada/identity/PasswordPolicy.h"
#include <QSet>

namespace powercommscada::identity {
bool PasswordPolicy::valid() const
{
    return minimumCharacters >= 15 && minimumCharacters <= 128
        && maximumCharacters >= minimumCharacters && maximumCharacters <= 1024;
}

bool PasswordPolicy::accepts(QStringView password, QStringView username) const
{
    if (!valid() || password.contains(QChar::Null)) return false;
    const auto characters = password.toString().toUcs4();
    if (characters.size() < minimumCharacters || characters.size() > maximumCharacters
        || password.toString().toUtf8().size() > 4096) return false;
    const QString normalized = password.toString().normalized(QString::NormalizationForm_KC).trimmed().toCaseFolded();
    static const QSet<QString> blocked = {
        QStringLiteral("passwordpassword"), QStringLiteral("password123456789"),
        QStringLiteral("123456789012345"), QStringLiteral("1234567890123456"),
        QStringLiteral("qwertyuiopasdfgh"), QStringLiteral("letmeinletmein123"),
        QStringLiteral("administrator123"), QStringLiteral("admin123admin123"),
        QStringLiteral("powercommscada123"), QStringLiteral("changemechangeme"),
        QStringLiteral("welcome123456789"), QStringLiteral("temporarypassword")};
    if (normalized.isEmpty() || blocked.contains(normalized)) return false;
    bool oneCharacter = true;
    for (const auto character : characters) if (character != characters.first()) { oneCharacter = false; break; }
    if (oneCharacter) return false;
    const QString account = username.toString().normalized(QString::NormalizationForm_KC).trimmed().toCaseFolded();
    if (!account.isEmpty() && (normalized == account || normalized == account + u"123456789"
        || normalized == account + u"password")) return false;
    // Spaces, Unicode and long passphrases are accepted; no arbitrary character-class rules.
    return true;
}
} // namespace powercommscada::identity
