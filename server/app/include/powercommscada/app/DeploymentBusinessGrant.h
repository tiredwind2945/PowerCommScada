#pragma once

#include "powercommscada/identity/SessionService.h"

#include <QByteArrayView>
#include <QString>
#include <optional>

namespace powercommscada::app {

/// Accepts the live built-in administrator IAM binding, or a protected explicit grant.
/// Internal policy primitive only: callers must obtain bytes from a protected
/// deployment-owned path and the session from the identity owner thread. A
/// positive result is not a reusable permit: verify again before committing,
/// with a live instance lease and an atomic audit/storage boundary.
std::optional<QString> authorizeDeploymentBusinessGrant(
    QByteArrayView protectedConfiguration, QStringView expectedInstanceId,
    const identity::CurrentSessionResult &currentSession, const QDateTime &nowUtc, bool localInstance = false);

} // namespace powercommscada::app
