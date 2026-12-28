#pragma once

#include "powercommscada/persistence/DbContracts.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <functional>
#include <optional>
#include <utility>

namespace powercommscada::persistence::mysql {

inline bool isIdentityConnectionLost(const QSqlError &error)
{
    const int native = error.nativeErrorCode().toInt();
    return error.type() == QSqlError::ConnectionError
        || native == 2006 || native == 2013 || native == 4031;
}

class MySqlIdentityConnectionRecovery
{
public:
    using PasswordResolver = std::function<std::optional<QString>()>;

    DbResult<void> enable(QSqlDatabase &database, PasswordResolver resolver)
    {
        const auto initialized = initialize(database);
        if (initialized)
            m_resolvePassword = std::move(resolver);
        return initialized;
    }

    DbResult<void> prepare(QSqlDatabase &database) const
    {
        if (!m_resolvePassword)
            return DbResult<void>::success();

        // Probe before the operation, while no transaction is in progress.
        if (database.isOpen()) {
            QSqlQuery probe(database);
            if (probe.exec(QStringLiteral("SELECT 1")))
                return DbResult<void>::success();
            if (!isIdentityConnectionLost(probe.lastError()))
                return unavailable(QStringLiteral("MYSQL_IAM_PROBE_FAILED"));
        }

        return reconnect(database);
    }

    // Only for standalone, non-locking SELECTs outside transactions. Use the
    // actual statement as the liveness probe. No cursor survives a reconnect,
    // and callers must still reject a fetch error after a successful exec().
    template<class ErrorMapper>
    DbResult<QSqlQuery> select(QSqlDatabase &database, const QString &statement,
                               const QVariant &parameter, ErrorMapper mapError) const
    {
        using Result = DbResult<QSqlQuery>;
        Q_ASSERT(statement.startsWith(QStringLiteral("SELECT ")));
        for (int attempt = 0; ; ++attempt) {
            if (database.isOpen()) {
                QSqlQuery query(database);
                if (query.prepare(statement)) {
                    query.addBindValue(parameter);
                    if (query.exec())
                        return Result::success(std::move(query));
                }
                const auto error = query.lastError();
                if (attempt || !m_resolvePassword || !isIdentityConnectionLost(error))
                    return Result::failure(mapError(error));
            } else if (attempt || !m_resolvePassword) {
                return Result::failure(unavailable(QStringLiteral("MYSQL_IAM_CONNECTION_CLOSED")).error());
            }
            const auto opened = reconnect(database);
            if (!opened)
                return Result::failure(opened.error());
        }
    }

private:
    DbResult<void> reconnect(QSqlDatabase &database) const
    {
        database.close();
        auto password = m_resolvePassword();
        if (!password)
            return unavailable(QStringLiteral("MYSQL_IAM_PASSWORD_UNAVAILABLE"));

        const bool opened = database.open(database.userName(), *password);
        password->fill(QChar{});
        if (!opened)
            return unavailable(QStringLiteral("MYSQL_IAM_RECONNECT_FAILED"));

        const auto initialized = initialize(database);
        if (!initialized)
            database.close();
        return initialized;
    }

    static DbResult<void> initialize(QSqlDatabase &database)
    {
        QSqlQuery setup(database);
        if (!setup.exec(QStringLiteral("SET SESSION time_zone = '+00:00', SESSION wait_timeout = 31536000")))
            return unavailable(QStringLiteral("MYSQL_IAM_SESSION_SETUP_FAILED"));
        return DbResult<void>::success();
    }

    static DbResult<void> unavailable(QString diagnostic)
    {
        return DbResult<void>::failure({DbErrorCode::Unavailable,
            QStringLiteral("MySQL 身份连接不可用"), std::move(diagnostic), true});
    }

    PasswordResolver m_resolvePassword;
};

}  // namespace powercommscada::persistence::mysql
