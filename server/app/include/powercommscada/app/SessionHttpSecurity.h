#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QSet>
#include <optional>
#include <utility>

namespace powercommscada::app {

struct AuthenticationHttpPolicy
{
    QSet<QString> allowedOrigins;
    qsizetype maximumLoginBodyBytes = 16 * 1024;
};

/// Shared request security and public response rules for authenticated HTTP APIs.
namespace session_http {

extern const QByteArray kSessionCookieName;
void wipe(QString &value);
void wipe(QByteArray &value);
transport::HttpRequest responseContext(const transport::HttpRequest &request);
void disableCaching(transport::HttpResponse *response);
transport::HttpResponse publicError(const transport::HttpRequest &request,
    int status, QString code, QString message, bool retryable = false);
transport::HttpResponse unavailableResponse(
    const transport::HttpRequest &request, bool busy);
template<typename T>
QFuture<T> ready(T value)
{
    return QtFuture::makeReadyValueFuture(std::move(value));
}


QByteArray csrfToken(QByteArrayView rawSessionToken);
QByteArray setCookie(QByteArrayView name, QByteArrayView value, bool httpOnly);
QByteArray clearCookie(QByteArrayView name, bool httpOnly);
// Authenticated login/me migrates the old version-scoped cookie. Requests do
// not carry cookie Path, so success always canonicalizes the browser jar.
void addAuthenticatedSessionCookie(transport::HttpResponse *response, QByteArrayView rawToken);
void addClearedCookies(transport::HttpResponse *response);
enum class CookieState
{
    Found,
    Missing,
    Invalid,
};

struct CookieResult
{
    CookieState state = CookieState::Missing;
    QByteArray value;
};


CookieResult cookie(const transport::HttpRequest &request, QByteArrayView name);
bool canonicalToken(QByteArrayView token);
bool constantTimeEqual(QByteArrayView left, QByteArrayView right);
bool contentTypeIsJson(const transport::HttpRequest &request);
bool originAllowed(const transport::HttpRequest &request,
                   const AuthenticationHttpPolicy &policy);
// On success the caller owns the token and must wipe it after handing it to
// the current-session check. This validates request security before parsing.
std::optional<transport::HttpResponse> readMutationSession(
    const transport::HttpRequest &request, const AuthenticationHttpPolicy &policy,
    CookieResult &session);

} // namespace session_http
} // namespace powercommscada::app
