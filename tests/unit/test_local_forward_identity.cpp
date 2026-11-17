#include "powercommscada/identity/LocalForwardIdentityBackend.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include <QJsonDocument>
#include <QtTest>

using namespace powercommscada::identity;

class LocalForwardIdentityTests final : public QObject {
    Q_OBJECT
private slots:
    void loginSessionLogoutAndRestart() {
        auto backend=createLocalForwardIdentityBackend(); const auto now=QDateTime::currentDateTimeUtc();
        AuthenticationRequest invalid{"admin","wrong","127.0.0.1",{},now,{}};
        QCOMPARE(backend->authenticate(invalid).outcome,AuthenticationOutcome::InvalidCredentials);
        AuthenticationRequest request{"admin","admin123","127.0.0.1",{},now,{}};
        const auto authenticated=backend->authenticate(request); QVERIFY(authenticated.succeeded());
        QCOMPARE(authenticated.success->user.username,QString("admin"));
        QCOMPARE(authenticated.success->workspaceAccess.availableWorkspaces.size(),3);
        const auto token=authenticated.success->issuedSession.rawToken; QVERIFY(!token.isEmpty());
        const auto current=backend->currentSession({token,now,true}); QVERIFY(current.succeeded());
        QCOMPARE(current.success->authorization.bindings[0].projectId,QString("local-project"));
        QCOMPARE(backend->changePassword({}).outcome,PasswordChangeOutcome::ServiceUnavailable);
        auto restarted=createLocalForwardIdentityBackend();
        QCOMPARE(restarted->currentSession({token,now,true}).outcome,CurrentSessionOutcome::InvalidSession);
        QVERIFY(backend->logout({token,now,{}}).succeeded());
        QCOMPARE(backend->currentSession({token,now,true}).outcome,CurrentSessionOutcome::InvalidSession);
    }
    void onlyFixedAccountAndRateLimit() {
        auto backend=createLocalForwardIdentityBackend(); const auto now=QDateTime::currentDateTimeUtc();
        AuthenticationRequest request{"user","admin123","127.0.0.1",{},now,{}};
        QCOMPARE(backend->authenticate(request).outcome,AuthenticationOutcome::InvalidCredentials);
        request.username="admin"; request.password="wrong";
        for (int i=0;i<5;++i) QCOMPARE(backend->authenticate(request).outcome,AuthenticationOutcome::InvalidCredentials);
        request.password="admin123"; QCOMPARE(backend->authenticate(request).outcome,AuthenticationOutcome::RateLimited);
    }
    void httpLoginCsrfAndLogoutUseMemoryIdentity() {
        using namespace powercommscada;
        identity::BoundedAuthenticationWorker worker([](QString *) { return identity::createLocalForwardIdentityBackend(); });
        QString error; QVERIFY2(worker.start(&error),qPrintable(error));
        app::AuthenticationHttpPolicy policy; policy.allowedOrigins.insert("https://local.example");
        app::AuthenticationHttpApi api(worker,policy);
        transport::HttpRequest login; login.method="POST"; login.path="/api/v1/auth/login"; login.peerAddress="127.0.0.1";
        login.headers.insert("origin","https://local.example"); login.headers.insert("content-type","application/json");
        login.body=R"({"schemaVersion":"1","username":"admin","password":"admin123"})";
        const auto response=api.login(login).result(); QCOMPARE(response.status,200);
        const auto body=QJsonDocument::fromJson(response.body).object(); const auto csrf=body.value("csrfToken").toString(); QVERIFY(!csrf.isEmpty());
        QByteArray cookie; for (const auto &header : response.headers)
            if (header.first.toLower()=="set-cookie") {cookie=header.second.split(';').first(); break;}
        QVERIFY(!cookie.isEmpty());
        transport::HttpRequest current; current.method="GET"; current.path="/api/v1/auth/me"; current.peerAddress="127.0.0.1";
        current.headers.insert("cookie",QString::fromLatin1(cookie)); QCOMPARE(api.currentSession(current).result().status,200);
        transport::HttpRequest logout; logout.method="POST"; logout.path="/api/v1/auth/logout"; logout.peerAddress="127.0.0.1";
        logout.headers.insert("cookie",QString::fromLatin1(cookie)); logout.headers.insert("origin","https://local.example");
        QCOMPARE(api.logout(logout).result().status,403);
        logout.headers.insert("x-csrf-token",csrf); QCOMPARE(api.logout(logout).result().status,200);
        QCOMPARE(api.currentSession(current).result().status,401); QVERIFY(worker.stop(&error));
    }
};
QTEST_GUILESS_MAIN(LocalForwardIdentityTests)
#include "test_local_forward_identity.moc"
