#include "powercommscada/app/AuthenticationHttpApi.h"
#include <QJsonArray>

#include <QJsonDocument>
#include <QTest>

#include <memory>

using namespace powercommscada;

namespace {

struct BackendState
{
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::WorkspaceAccessResult workspaceAccess;
    identity::IssuedSession issued;
    QString sourceKey;
    bool loggedIn = false;
    bool allowUserLookup = true;
};

identity::WorkspaceDefinition workspace()
{
    return {QStringLiteral("ops"), QStringLiteral("运行监控"),
            QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
            QStringLiteral("monitor"), 10, true};
}

class FakeIdentityBackend final : public identity::IIdentityBackend
{
public:
    explicit FakeIdentityBackend(std::shared_ptr<BackendState> state)
        : m_state(std::move(state))
    {
    }

    identity::AuthenticationResult authenticate(
        identity::AuthenticationRequest request) override
    {
        m_state->sourceKey = request.sourceKey;
        if (request.username != QStringLiteral("test-operator")
            || request.password != QStringLiteral("unit-test-password")) {
            return {identity::AuthenticationOutcome::InvalidCredentials,
                    identity::AuthenticationDiagnostic::CredentialsRejected,
                    std::nullopt};
        }
        const auto issued = identity::SessionTokenService{}.issue(
            m_state->user, request.nowUtc);
        if (!issued)
            return {};
        m_state->issued = *issued;
        m_state->loggedIn = true;
        identity::AuthenticationSuccess success;
        success.user = m_state->user;
        success.authorization = m_state->authorization;
        success.issuedSession = *issued;
        success.workspaceAccess = m_state->workspaceAccess;
        success.validatedReturnPath = request.returnPath;
        return {identity::AuthenticationOutcome::Success,
                identity::AuthenticationDiagnostic::None,
                std::move(success)};
    }

    identity::CurrentSessionResult currentSession(
        identity::CurrentSessionRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken) {
            return {identity::CurrentSessionOutcome::InvalidSession,
                    identity::CurrentSessionDiagnostic::SessionNotFound,
                    std::nullopt};
        }
        m_state->issued.record.lastActivityAtUtc = request.nowUtc;
        m_state->issued.record.idleExpiresAtUtc = std::min(
            request.nowUtc.addSecs(30 * 60),
            m_state->issued.record.absoluteExpiresAtUtc);
        ++m_state->issued.record.rowVersion;
        identity::CurrentSessionSuccess success;
        success.session = m_state->issued.record;
        success.user = m_state->user;
        success.authorization = m_state->authorization;
        success.workspaceAccess = m_state->workspaceAccess;
        return {identity::CurrentSessionOutcome::Success,
                identity::CurrentSessionDiagnostic::None,
                std::move(success)};
    }

    identity::LogoutResult logout(identity::LogoutRequest request) override
    {
        if (request.rawToken == m_state->issued.rawToken)
            m_state->loggedIn = false;
        return {identity::LogoutOutcome::Success,
                identity::LogoutDiagnostic::None};
    }

    identity::UserLookupResult lookupUser(
        identity::UserLookupRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken)
            return {identity::UserLookupOutcome::InvalidSession, std::nullopt};
        if (!m_state->allowUserLookup)
            return {identity::UserLookupOutcome::Forbidden, std::nullopt};
        if (request.projectId != QStringLiteral("project-1")
            || request.userId != m_state->user.userId)
            return {identity::UserLookupOutcome::NotFound, std::nullopt};
        return {identity::UserLookupOutcome::Success, m_state->user};
    }

    identity::UserDirectoryResult listUsers(
        identity::UserDirectoryRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken)
            return {identity::UserLookupOutcome::InvalidSession, {}, {}};
        if (!m_state->allowUserLookup)
            return {identity::UserLookupOutcome::Forbidden, {}, {}};
        if (request.projectId != QStringLiteral("project-1"))
            return {identity::UserLookupOutcome::Forbidden, {}, {}};
        if (!request.afterUserId.isEmpty())
            return {identity::UserLookupOutcome::Success, {}, {}};
        return {identity::UserLookupOutcome::Success,
                {m_state->user}, {}};
    }

    identity::ProjectDirectoryResult listProjects(
        identity::ProjectDirectoryRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken)
            return {identity::ProjectDirectoryOutcome::InvalidSession, {}, {}};
        if (!m_state->allowUserLookup)
            return {identity::ProjectDirectoryOutcome::Forbidden, {}, {}};
        if (!request.afterProjectId.isEmpty())
            return {identity::ProjectDirectoryOutcome::Success, {}, {}};
        identity::AuthorizedProjectSummary project;
        project.projectId = QStringLiteral("project-1");
        project.name = QStringLiteral("测试工程");
        project.status = QStringLiteral("pending_activation");
        return {identity::ProjectDirectoryOutcome::Success, {project}, {}};
    }

private:
    std::shared_ptr<BackendState> m_state;
};

std::shared_ptr<BackendState> state()
{
    auto result = std::make_shared<BackendState>();
    result->user.userId = QStringLiteral("user-001");
    result->user.username = QStringLiteral("epacs");
    result->user.normalizedUsername = QStringLiteral("epacs");
    result->user.displayName = QStringLiteral("系统管理员");
    result->user.authzVersion = 7;
    result->user.rowVersion = 1;
    result->user.createdAtUtc = QDateTime::currentDateTimeUtc().addDays(-1);
    result->user.updatedAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    result->authorization.authzVersion = 7;
    result->workspaceAccess.decision =
        identity::WorkspaceEntryDecision::EnterSingle;
    result->workspaceAccess.availableWorkspaces = {workspace()};
    return result;
}

transport::HttpRequest request(QString method, QString path)
{
    transport::HttpRequest result;
    result.method = std::move(method);
    result.path = std::move(path);
    result.requestId = QStringLiteral("request-001");
    result.peerAddress = QStringLiteral("127.0.0.1");
    result.headers.insert(QStringLiteral("origin"),
                          QStringLiteral("https://scada.example.com"));
    return result;
}

QVector<QByteArray> responseHeaders(const transport::HttpResponse &response,
                                    QByteArrayView name)
{
    QVector<QByteArray> values;
    for (const auto &header : response.headers) {
        if (header.first.compare(QByteArray(name.data(), name.size()),
                                 Qt::CaseInsensitive) == 0) {
            values.push_back(header.second);
        }
    }
    return values;
}

QByteArray cookiePair(const QByteArray &setCookie)
{
    return setCookie.first(setCookie.indexOf(';'));
}

QByteArray cookieValue(const QVector<QByteArray> &setCookies,
                       QByteArrayView name)
{
    const QByteArray prefix = QByteArray(name.data(), name.size()) + '=';
    for (const QByteArray &header : setCookies) {
        const QByteArray pair = cookiePair(header);
        if (pair.startsWith(prefix))
            return pair.mid(prefix.size());
    }
    return {};
}

transport::HttpResponse waitFor(QFuture<transport::HttpResponse> future)
{
    future.waitForFinished();
    return future.result();
}

}  // namespace

class TestAuthenticationHttpApi : public QObject
{
    Q_OBJECT

private slots:
    void rejectsUntrustedOriginAndMalformedLogin();
    void completesCookieSessionAndCsrfProtectedLogout();
    void userLookupRequiresSessionAndExactQuery();
};

void TestAuthenticationHttpApi::rejectsUntrustedOriginAndMalformedLogin()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    app::AuthenticationHttpApi api(worker, policy);

    auto untrusted = request(QStringLiteral("POST"),
                             QStringLiteral("/api/v1/auth/login"));
    untrusted.headers.remove(QStringLiteral("origin"));
    QCOMPARE(waitFor(api.login(untrusted)).status, 403);

    auto malformed = request(QStringLiteral("POST"),
                             QStringLiteral("/api/v1/auth/login"));
    malformed.headers.insert(QStringLiteral("content-type"),
                             QStringLiteral("application/json"));
    malformed.body = QByteArrayLiteral(
        R"({"schemaVersion":"1","username":"epacs","password":"x","unexpected":true})");
    const auto malformedResponse = waitFor(api.login(malformed));
    QCOMPARE(malformedResponse.status, 400);
    QCOMPARE(QJsonDocument::fromJson(malformedResponse.body).object()
                 .value(QStringLiteral("code")).toString(),
             QStringLiteral("AUTH_REQUEST_INVALID"));
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::userLookupRequiresSessionAndExactQuery()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    app::AuthenticationHttpApi api(worker, {});
    auto lookup = request(QStringLiteral("GET"),
                          QStringLiteral("/api/v1/iam/users"));
    lookup.query = QStringLiteral("projectId=project-1&userId=user-001");
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 401);

    lookup.query = QStringLiteral("projectId=project-1&userId=user-001&admin=true");
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 400);
    lookup.query = QStringLiteral("projectId=project-1&userId=user-001");
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued.has_value());
    backendState->issued = *issued;
    lookup.headers.insert(QStringLiteral("cookie"),
                          QString::fromLatin1(
                              app::AuthenticationHttpApi::sessionCookieName()
                              + '=' + issued->rawToken.toLatin1()));
    auto allowed = waitFor(api.lookupUser(lookup));
    QCOMPARE(allowed.status, 200);
    const auto payload = QJsonDocument::fromJson(allowed.body).object();
    QCOMPARE(payload.value(QStringLiteral("projectId")).toString(),
             QStringLiteral("project-1"));
    QCOMPARE(payload.value(QStringLiteral("user")).toObject()
                 .value(QStringLiteral("userId")).toString(),
             QStringLiteral("user-001"));
    QVERIFY(!allowed.body.contains("derivedKey"));
    QVERIFY(!allowed.body.contains(issued->rawToken.toLatin1()));

    auto directory = lookup;
    directory.query = QStringLiteral("projectId=project-1&limit=1");
    auto listed = waitFor(api.listUsers(directory));
    QCOMPARE(listed.status, 200);
    const auto listedPayload = QJsonDocument::fromJson(listed.body).object();
    QCOMPARE(listedPayload.value(QStringLiteral("users")).toArray().size(), 1);
    QVERIFY(listedPayload.value(QStringLiteral("nextAfterUserId")).isNull());
    QVERIFY(!listed.body.contains("derivedKey"));
    directory.query = QStringLiteral("projectId=project-1&limit=101");
    QCOMPARE(waitFor(api.listUsers(directory)).status, 400);
    directory.query = QStringLiteral("projectId=project-1&projectId=project-1");
    QCOMPARE(waitFor(api.listUsers(directory)).status, 400);
    directory.query = QStringLiteral("projectId=project-1");

    auto projects = request(QStringLiteral("GET"),
                            QStringLiteral("/api/v1/projects"));
    QCOMPARE(waitFor(api.listProjects(projects)).status, 401);
    projects.headers = lookup.headers;
    QCOMPARE(waitFor(api.listProjects(projects)).status, 200);
    projects.query = QStringLiteral("limit=101");
    QCOMPARE(waitFor(api.listProjects(projects)).status, 400);
    projects.query = QStringLiteral("limit=1&limit=2");
    QCOMPARE(waitFor(api.listProjects(projects)).status, 400);
    projects.query.clear();

    backendState->allowUserLookup = false;
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 403);
    QCOMPARE(waitFor(api.listUsers(directory)).status, 403);
    QCOMPARE(waitFor(api.listProjects(projects)).status, 403);
    backendState->allowUserLookup = true;
    lookup.query = QStringLiteral("projectId=other-project&userId=user-001");
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 404);
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::completesCookieSessionAndCsrfProtectedLogout()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    app::AuthenticationHttpApi api(worker, policy);

    auto login = request(QStringLiteral("POST"),
                         QStringLiteral("/api/v1/auth/login"));
    login.headers.insert(QStringLiteral("content-type"),
                         QStringLiteral("application/json; charset=utf-8"));
    login.body = QByteArrayLiteral(
        R"({"schemaVersion":"1","username":"test-operator","password":"unit-test-password","returnPath":"/ops"})");
    const auto loginResponse = waitFor(api.login(login));
    QCOMPARE(loginResponse.status, 200);
    QCOMPARE(backendState->sourceKey, QStringLiteral("ip:127.0.0.1"));
    const QJsonObject loginJson =
        QJsonDocument::fromJson(loginResponse.body).object();
    QCOMPARE(loginJson.value(QStringLiteral("schemaVersion")).toString(),
             QStringLiteral("1"));
    QVERIFY(!loginResponse.body.contains(backendState->issued.rawToken.toLatin1()));

    const auto setCookies = responseHeaders(
        loginResponse, QByteArrayLiteral("Set-Cookie"));
    QCOMPARE(setCookies.size(), 1);
    const QByteArray sessionToken = cookieValue(
        setCookies, app::AuthenticationHttpApi::sessionCookieName());
    const QByteArray csrfToken = loginJson.value(
        QStringLiteral("csrfToken")).toString().toLatin1();
    QCOMPARE(sessionToken.size(), 43);
    QCOMPARE(csrfToken.size(), 43);
    QVERIFY(setCookies[0].contains("Secure"));
    QVERIFY(setCookies[0].contains("SameSite=Strict"));
    QVERIFY(setCookies[0].contains("HttpOnly"));

    auto current = request(QStringLiteral("GET"),
                           QStringLiteral("/api/v1/auth/me"));
    current.headers.remove(QStringLiteral("origin"));
    current.headers.insert(
        QStringLiteral("cookie"),
        QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()
                            + '=' + sessionToken));
    const auto currentResponse = waitFor(api.currentSession(current));
    QCOMPARE(currentResponse.status, 200);
    QCOMPARE(QJsonDocument::fromJson(currentResponse.body).object()
                 .value(QStringLiteral("authzVersion")).toString(),
             QStringLiteral("7"));

    auto logout = request(QStringLiteral("POST"),
                          QStringLiteral("/api/v1/auth/logout"));
    logout.headers.insert(
        QStringLiteral("cookie"),
        QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()
                            + '=' + sessionToken));
    logout.headers.insert(QStringLiteral("x-csrf-token"),
                          QString::fromLatin1(QByteArray(43, 'a')));
    QCOMPARE(waitFor(api.logout(logout)).status, 403);

    logout.headers.insert(QStringLiteral("x-csrf-token"),
                          QString::fromLatin1(csrfToken));
    const auto logoutResponse = waitFor(api.logout(logout));
    QCOMPARE(logoutResponse.status, 200);
    QVERIFY(QJsonDocument::fromJson(logoutResponse.body).object()
                .value(QStringLiteral("loggedOut")).toBool());
    const auto cleared = responseHeaders(
        logoutResponse, QByteArrayLiteral("Set-Cookie"));
    QCOMPARE(cleared.size(), 1);
    QVERIFY(cleared[0].contains("Max-Age=0"));

    auto repeatedLogout = request(QStringLiteral("POST"),
                                  QStringLiteral("/api/v1/auth/logout"));
    QCOMPARE(waitFor(api.logout(repeatedLogout)).status, 200);

    const auto afterLogout = waitFor(api.currentSession(current));
    QCOMPARE(afterLogout.status, 401);
    QCOMPARE(QJsonDocument::fromJson(afterLogout.body).object()
                 .value(QStringLiteral("code")).toString(),
             QStringLiteral("AUTH_SESSION_INVALID"));
    QVERIFY(worker.stop());
}

QTEST_APPLESS_MAIN(TestAuthenticationHttpApi)

#include "test_authentication_http_api.moc"
