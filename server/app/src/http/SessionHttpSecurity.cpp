#include "powercommscada/app/SessionHttpSecurity.h"

#include <QCryptographicHash>
#include <QJsonObject>

namespace powercommscada::app::session_http {

// Only the one-script private LAN preview opts into an HTTP session cookie.
// Normal deployments retain the Secure cookie prefix and attributes.
const bool kInsecureLanHttpPreview =
    qEnvironmentVariable("POWERCOMMSCADA_INSECURE_LAN_HTTP") == QStringLiteral("1");
const QByteArray kSessionCookieName = kInsecureLanHttpPreview
    ? QByteArrayLiteral("PowerCommSCADA-Session")
    : QByteArrayLiteral("__Secure-PowerCommSCADA-Session");
const QByteArray kCookieAttributes = kInsecureLanHttpPreview
    ? QByteArrayLiteral("; Path=/api; SameSite=Strict")
    : QByteArrayLiteral("; Path=/api; Secure; SameSite=Strict");
namespace {
const QByteArray kLegacyCookieAttributes = kInsecureLanHttpPreview
    ? QByteArrayLiteral("; Path=/api/v1; SameSite=Strict")
    : QByteArrayLiteral("; Path=/api/v1; Secure; SameSite=Strict");
QByteArray legacyClearCookie()
{
    return kSessionCookieName + '=' + kLegacyCookieAttributes
        + QByteArrayLiteral("; HttpOnly; Max-Age=0; Expires=Thu, 01 Jan 1970 00:00:00 GMT");
}
}

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

void wipe(QByteArray &value)
{
    volatile char *bytes = value.data();
    for (qsizetype index = 0; index < value.size(); ++index)
        bytes[index] = 0;
    value.clear();
}

transport::HttpRequest responseContext(const transport::HttpRequest &request)
{
    transport::HttpRequest result;
    result.method = request.method;
    result.path = request.path;
    result.requestId = request.requestId;
    return result;
}

void disableCaching(transport::HttpResponse *response)
{
    response->headers.push_back(
        {QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
    response->headers.push_back(
        {QByteArrayLiteral("Pragma"), QByteArrayLiteral("no-cache")});
}

transport::HttpResponse publicError(const transport::HttpRequest &request,
                                    int status, QString code,
                                    QString message, bool retryable)
{
    QJsonObject payload = transport::makeErrorPayload(
        code, message, request.requestId, request.path);
    if (retryable)
        payload.insert(QStringLiteral("retryable"), true);
    auto response = transport::HttpResponse::json(payload, status);
    disableCaching(&response);
    return response;
}

transport::HttpResponse unavailableResponse(
    const transport::HttpRequest &request, bool busy)
{
    return publicError(
        request, 503,
        busy ? QStringLiteral("AUTH_BUSY")
             : QStringLiteral("AUTH_UNAVAILABLE"),
        busy ? QStringLiteral("认证服务繁忙，请稍后重试")
             : QStringLiteral("认证服务暂不可用"),
        true);
}

QByteArray csrfToken(QByteArrayView rawSessionToken)
{
    QByteArray input = QByteArrayLiteral("PowerCommSCADA-CSRF-v1\0");
    input.append(rawSessionToken.data(), rawSessionToken.size());
    QByteArray digest = QCryptographicHash::hash(input,
                                                 QCryptographicHash::Sha256);
    QByteArray token = digest.toBase64(
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    wipe(input);
    wipe(digest);
    return token;
}

std::optional<transport::HttpResponse> readMutationSession(
    const transport::HttpRequest &request, const AuthenticationHttpPolicy &policy,
    CookieResult &session)
{
    if (!originAllowed(request, policy))
        return publicError(request, 403, QStringLiteral("AUTH_ORIGIN_REJECTED"),
                           QStringLiteral("请求来源不受信任"));

    session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(request, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                                    QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return response;
    }

    auto csrfHeader = request.headers.value(QStringLiteral("x-csrf-token")).toLatin1();
    auto expected = csrfToken(session.value);
    const bool accepted = canonicalToken(csrfHeader) && constantTimeEqual(expected, csrfHeader);
    wipe(expected);
    wipe(csrfHeader);
    if (accepted)
        return std::nullopt;

    wipe(session.value);
    return publicError(request, 403, QStringLiteral("AUTH_CSRF_REJECTED"),
                       QStringLiteral("请求安全校验失败"));
}

QByteArray setCookie(QByteArrayView name, QByteArrayView value, bool httpOnly)
{
    QByteArray result(name.data(), name.size());
    result.append('=');
    result.append(value.data(), value.size());
    result.append(kCookieAttributes);
    if (httpOnly)
        result.append(QByteArrayLiteral("; HttpOnly"));
    return result;
}

QByteArray clearCookie(QByteArrayView name, bool httpOnly)
{
    QByteArray result = setCookie(name, QByteArrayView{}, httpOnly);
    result.append(QByteArrayLiteral(
        "; Max-Age=0; Expires=Thu, 01 Jan 1970 00:00:00 GMT"));
    return result;
}

void addAuthenticatedSessionCookie(transport::HttpResponse *response, QByteArrayView rawToken)
{
    // Put the active cookie first for existing clients that extract the first
    // same-name header. Different Paths remain distinct browser-jar entries.
    // Browsers cap persistent-cookie lifetime (typically 400 days); refresh it
    // whenever the authenticated session is returned. Remove at release.
    response->headers.push_back({QByteArrayLiteral("Set-Cookie"),setCookie(kSessionCookieName,rawToken,true) + QByteArrayLiteral("; Max-Age=34560000")});
    response->headers.push_back({QByteArrayLiteral("Set-Cookie"),legacyClearCookie()});
}

void addClearedCookies(transport::HttpResponse *response)
{
    response->headers.push_back(
        {QByteArrayLiteral("Set-Cookie"),
         clearCookie(kSessionCookieName, true)});
    response->headers.push_back({QByteArrayLiteral("Set-Cookie"),legacyClearCookie()});
}

CookieResult cookie(const transport::HttpRequest &request, QByteArrayView name)
{
    const QByteArray header = request.headers.value(
        QStringLiteral("cookie")).toLatin1();
    if (header.isEmpty())
        return {};
    CookieResult result;
    const QList<QByteArray> parts = header.split(';');
    for (QByteArray part : parts) {
        part = part.trimmed();
        const qsizetype separator = part.indexOf('=');
        if (separator <= 0)
            continue;
        if (QByteArrayView(part).first(separator) != name)
            continue;
        if (result.state == CookieState::Found)
            return {CookieState::Invalid, {}};
        result.state = CookieState::Found;
        result.value = part.mid(separator + 1);
    }
    return result;
}

bool canonicalToken(QByteArrayView token)
{
    if (token.size() != 43)
        return false;
    QByteArray decoded = QByteArray::fromBase64(
        QByteArray(token.data(), token.size()),
        QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    const bool result = decoded.size() == 32
        && decoded.toBase64(QByteArray::Base64UrlEncoding
                            | QByteArray::OmitTrailingEquals)
               == token;
    wipe(decoded);
    return result;
}

bool constantTimeEqual(QByteArrayView left, QByteArrayView right)
{
    const qsizetype maximum = std::max(left.size(), right.size());
    unsigned char difference = static_cast<unsigned char>(left.size()
                                                           ^ right.size());
    for (qsizetype index = 0; index < maximum; ++index) {
        const unsigned char leftByte = index < left.size()
            ? static_cast<unsigned char>(left[index]) : 0;
        const unsigned char rightByte = index < right.size()
            ? static_cast<unsigned char>(right[index]) : 0;
        difference |= static_cast<unsigned char>(leftByte ^ rightByte);
    }
    return difference == 0;
}

bool contentTypeIsJson(const transport::HttpRequest &request)
{
    const QString value = request.headers.value(
        QStringLiteral("content-type")).trimmed().toLower();
    return value == QStringLiteral("application/json")
           || value.startsWith(QStringLiteral("application/json;"));
}

bool originAllowed(
    const transport::HttpRequest &request,
    const AuthenticationHttpPolicy &policy)
{
    const QString origin = request.headers.value(
        QStringLiteral("origin")).trimmed();
    return !origin.isEmpty() && !origin.contains(u',')
           && policy.allowedOrigins.contains(origin);
}

} // namespace powercommscada::app::session_http
