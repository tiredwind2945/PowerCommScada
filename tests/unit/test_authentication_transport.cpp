#include "powercommscada/app/AuthenticationHttpMapping.h"
#include "powercommscada/app/TrustedRequestSource.h"

#include <QJsonDocument>
#include <QTest>

using namespace powercommscada;

namespace {

transport::HttpRequest request()
{
    transport::HttpRequest result;
    result.method = QStringLiteral("POST");
    result.path = QStringLiteral("/api/v1/auth/login");
    result.requestId = QStringLiteral("request-001");
    result.peerAddress = QStringLiteral("127.0.0.1");
    return result;
}

}  // namespace

class TestAuthenticationTransport : public QObject
{
    Q_OBJECT

private slots:
    void mapsOnlyStablePublicAuthenticationErrors();
    void directModeIgnoresUntrustedForwardingHeaders();
    void proxyModeRequiresExactTrustedPeerAndSingleAddress();
};

void TestAuthenticationTransport::mapsOnlyStablePublicAuthenticationErrors()
{
    struct Expected
    {
        identity::AuthenticationOutcome outcome;
        int status;
        QString code;
        bool retryable;
    };
    const QVector<Expected> expected{
        {identity::AuthenticationOutcome::InvalidRequest, 400,
         QStringLiteral("AUTH_REQUEST_INVALID"), false},
        {identity::AuthenticationOutcome::InvalidCredentials, 401,
         QStringLiteral("AUTH_CREDENTIALS_INVALID"), false},
        {identity::AuthenticationOutcome::PasswordChangeRequired, 403,
         QStringLiteral("AUTH_PASSWORD_CHANGE_REQUIRED"), false},
        {identity::AuthenticationOutcome::RateLimited, 429,
         QStringLiteral("AUTH_RATE_LIMITED"), true},
        {identity::AuthenticationOutcome::ServiceBusy, 503,
         QStringLiteral("AUTH_BUSY"), true},
        {identity::AuthenticationOutcome::ServiceUnavailable, 503,
         QStringLiteral("AUTH_UNAVAILABLE"), true},
    };

    const transport::HttpRequest httpRequest = request();
    for (const Expected &item : expected) {
        const auto mapping = app::mapAuthenticationError(item.outcome);
        QVERIFY(mapping.has_value());
        QCOMPARE(mapping->status, item.status);
        QCOMPARE(mapping->code, item.code);
        QCOMPARE(mapping->retryable, item.retryable);

        const transport::HttpResponse response =
            app::authenticationErrorResponse(item.outcome, httpRequest);
        QCOMPARE(response.status, item.status);
        const QJsonObject payload = QJsonDocument::fromJson(response.body).object();
        QCOMPARE(payload.value(QStringLiteral("code")).toString(), item.code);
        QCOMPARE(payload.value(QStringLiteral("requestId")).toString(),
                 httpRequest.requestId);
        QVERIFY(!payload.contains(QStringLiteral("diagnostic")));
        QCOMPARE(payload.value(QStringLiteral("retryable")).toBool(false),
                 item.retryable);
    }
    QVERIFY(!app::mapAuthenticationError(
                 identity::AuthenticationOutcome::Success)
                 .has_value());
}

void TestAuthenticationTransport::directModeIgnoresUntrustedForwardingHeaders()
{
    app::TrustedRequestSource source;
    transport::HttpRequest httpRequest = request();
    httpRequest.headers.insert(QStringLiteral("x-forwarded-for"),
                               QStringLiteral("203.0.113.99"));

    const app::TrustedSourceResult result = source.resolve(httpRequest);
    QVERIFY(result.succeeded());
    QCOMPARE(result.sourceKey, QStringLiteral("ip:127.0.0.1"));

    httpRequest.peerAddress = QStringLiteral("not-an-ip");
    QCOMPARE(source.resolve(httpRequest).error,
             app::TrustedSourceError::PeerAddressInvalid);
}

void TestAuthenticationTransport::proxyModeRequiresExactTrustedPeerAndSingleAddress()
{
    app::TrustedSourcePolicy policy;
    policy.mode = app::TrustedSourceMode::TrustedProxySingleHop;
    policy.trustedProxyAddresses = {QStringLiteral("127.0.0.1")};
    app::TrustedRequestSource source(policy);

    transport::HttpRequest httpRequest = request();
    httpRequest.headers.insert(QStringLiteral("x-forwarded-for"),
                               QStringLiteral("203.0.113.25"));
    const auto accepted = source.resolve(httpRequest);
    QVERIFY(accepted.succeeded());
    QCOMPARE(accepted.sourceKey, QStringLiteral("ip:203.0.113.25"));

    httpRequest.peerAddress = QStringLiteral("127.0.0.2");
    QCOMPARE(source.resolve(httpRequest).error,
             app::TrustedSourceError::UntrustedProxy);

    httpRequest.peerAddress = QStringLiteral("127.0.0.1");
    httpRequest.headers.insert(QStringLiteral("x-forwarded-for"),
                               QStringLiteral("203.0.113.25, 198.51.100.8"));
    QCOMPARE(source.resolve(httpRequest).error,
             app::TrustedSourceError::ForwardedAddressAmbiguous);

    policy.trustedProxyAddresses = {QStringLiteral("proxy.example")};
    app::TrustedRequestSource invalidPolicy(policy);
    QCOMPARE(invalidPolicy.resolve(request()).error,
             app::TrustedSourceError::PolicyInvalid);
}

QTEST_APPLESS_MAIN(TestAuthenticationTransport)

#include "test_authentication_transport.moc"
