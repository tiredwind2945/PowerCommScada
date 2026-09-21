#include "powercommscada/persistence/mysql/MySqlDialect.h"

namespace powercommscada::persistence::mysql {

QString MySqlDialect::id() const
{
    return QStringLiteral("mysql8");
}

QString MySqlDialect::placeholder(qsizetype oneBasedIndex) const
{
    return oneBasedIndex > 0 ? QStringLiteral("?") : QString();
}

QString MySqlDialect::quoteWhitelistedIdentifier(QStringView identifier) const
{
    if (identifier.isEmpty())
        return {};

    QString escaped = identifier.toString();
    escaped.replace(QLatin1Char('`'), QStringLiteral("``"));
    return QLatin1Char('`') + escaped + QLatin1Char('`');
}

}  // namespace powercommscada::persistence::mysql
