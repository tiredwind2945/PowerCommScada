#include "powercommscada/app/AuthenticationHttpMapping.h"

namespace powercommscada::app {

std::optional<AuthenticationHttpError> mapAuthenticationError(
    identity::AuthenticationOutcome outcome)
{
    switch (outcome) {
    case identity::AuthenticationOutcome::Success:
        return std::nullopt;
    case identity::AuthenticationOutcome::InvalidRequest:
        return AuthenticationHttpError{
            400, QStringLiteral("AUTH_REQUEST_INVALID"),
            QStringLiteral("登录请求无效"), false};
    case identity::AuthenticationOutcome::InvalidCredentials:
        return AuthenticationHttpError{
            401, QStringLiteral("AUTH_CREDENTIALS_INVALID"),
            QStringLiteral("用户名或密码无效"), false};
    case identity::AuthenticationOutcome::RateLimited:
        return AuthenticationHttpError{
            429, QStringLiteral("AUTH_RATE_LIMITED"),
            QStringLiteral("登录尝试过多，请稍后再试"), true};
    case identity::AuthenticationOutcome::PasswordChangeRequired:
        return AuthenticationHttpError{
            403, QStringLiteral("AUTH_PASSWORD_CHANGE_REQUIRED"),
            QStringLiteral("必须先完成密码更新"), false};
    case identity::AuthenticationOutcome::ServiceBusy:
        return AuthenticationHttpError{
            503, QStringLiteral("AUTH_BUSY"),
            QStringLiteral("认证服务繁忙，请稍后重试"), true};
    case identity::AuthenticationOutcome::ServiceUnavailable:
        return AuthenticationHttpError{
            503, QStringLiteral("AUTH_UNAVAILABLE"),
            QStringLiteral("认证服务暂不可用"), true};
    }
    return AuthenticationHttpError{
        503, QStringLiteral("AUTH_UNAVAILABLE"),
        QStringLiteral("认证服务暂不可用"), true};
}

transport::HttpResponse authenticationErrorResponse(
    identity::AuthenticationOutcome outcome,
    const transport::HttpRequest &request)
{
    const auto mapping = mapAuthenticationError(outcome);
    if (!mapping.has_value()) {
        return transport::HttpResponse::json(
            transport::makeErrorPayload(
                QStringLiteral("INTERNAL_ERROR"),
                QStringLiteral("服务内部错误"), request.requestId, request.path),
            500);
    }

    QJsonObject payload = transport::makeErrorPayload(
        mapping->code, mapping->message, request.requestId, request.path);
    if (mapping->retryable)
        payload.insert(QStringLiteral("retryable"), true);
    return transport::HttpResponse::json(payload, mapping->status);
}

}  // namespace powercommscada::app
