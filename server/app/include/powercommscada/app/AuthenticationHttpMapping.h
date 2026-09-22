#pragma once

#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/transport/HttpTypes.h"

#include <optional>

namespace powercommscada::app {

struct AuthenticationHttpError
{
    int status = 503;
    QString code;
    QString message;
    bool retryable = false;
};

/// 只映射可公开结果；AuthenticationDiagnostic 永不进入响应。
std::optional<AuthenticationHttpError> mapAuthenticationError(
    identity::AuthenticationOutcome outcome);
transport::HttpResponse authenticationErrorResponse(
    identity::AuthenticationOutcome outcome,
    const transport::HttpRequest &request);

}  // namespace powercommscada::app
