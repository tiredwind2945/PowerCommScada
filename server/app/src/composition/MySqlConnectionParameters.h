#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::app {

// Resolves parameters in the calling worker. The caller opens its own repository.
struct MySqlConnectionParameters {
    enum class Status { Ready, Unconfigured, SecretUnavailable };

    MySqlConnectionParameters(const AppConfig::IdentitySettings &settings, const ISecretProvider *secrets)
        : config{settings.mysql.host, settings.mysql.port, settings.mysql.databaseName,
                 settings.mysql.username, settings.mysql.connectOptions}
    {
        if (!settings.enabled || !secrets) return;
        if (!settings.mysql.allowEmptyPassword) {
            const auto resolved = secrets->resolve(settings.mysql.passwordSecretRef);
            if (!resolved.succeeded()) {
                status = Status::SecretUnavailable;
                return;
            }
            password = QString::fromUtf8(resolved.value->bytes());
        }
        status = Status::Ready;
    }

    ~MySqlConnectionParameters()
    {
        password.fill(QChar{});
        password.clear();
    }

    Q_DISABLE_COPY_MOVE(MySqlConnectionParameters)

    explicit operator bool() const { return status == Status::Ready; }

    persistence::mysql::MySqlProbeConfig config;
    QString password;
    Status status = Status::Unconfigured;
};

}  // namespace powercommscada::app
