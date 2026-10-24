#include "powercommscada/app/ObservationRecoveryHttpApi.h"
#include "powercommscada/identity/Session.h"
#include <QTest>
using namespace powercommscada;
namespace {
struct State {identity::UserAccount user;identity::IssuedSession session;identity::AuthorizationSnapshot authorization;bool revoked=false;};
class Auth final:public identity::IIdentityBackend {public:explicit Auth(std::shared_ptr<State> s):state(std::move(s)){}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}
    identity::LogoutResult logout(identity::LogoutRequest)override{return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest r)override{if(state->revoked||r.rawToken!=state->session.rawToken)return {identity::CurrentSessionOutcome::InvalidSession,identity::CurrentSessionDiagnostic::SessionNotFound,std::nullopt};return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,identity::CurrentSessionSuccess{state->session.record,state->user,state->authorization},r.nowUtc};}
    std::shared_ptr<State> state;
};
identity::RoleBinding grant(QSet<QString> permissions,identity::ScopeType scope=identity::ScopeType::Project){identity::RoleBinding b;b.subjectId="user-1";b.roleId="role-1";b.projectId="project-1";b.scopeType=scope;b.scopeId=scope==identity::ScopeType::Project?"project-1":"point-1";b.permissions=std::move(permissions);return b;}
struct Harness {std::shared_ptr<State> s=std::make_shared<State>();identity::BoundedAuthenticationWorker auth{[s=s](QString*){return std::make_unique<Auth>(s);}};app::ObservationRecoveryHttpApi api{auth,{{"https://scada.example"}},{},{},{}};
    Harness(){const auto now=QDateTime::currentDateTimeUtc();s->user.userId="user-1";s->user.username="operator";s->user.normalizedUsername="operator";s->user.displayName="operator";s->user.authzVersion=2;s->user.rowVersion=1;s->user.createdAtUtc=now.addDays(-1);s->user.updatedAtUtc=now;s->authorization.authzVersion=2;s->session=*identity::SessionTokenService{}.issue(s->user,now);if(!auth.start())qFatal("auth failed");}
    ~Harness(){api.stop();auth.stop();}
    transport::HttpRequest request(){transport::HttpRequest r;r.method="POST";r.path="/api/v1/alarms/observation-recovery/prepare";r.headers.insert("origin","https://scada.example");r.headers.insert("content-type","application/json");r.headers.insert("cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+s->session.rawToken);r.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(s->session.rawToken.toLatin1())));r.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"nodeId","node-1"},{"operationId","operation-1"},{"startBoundaryId","start-1"},{"endBoundaryId","end-1"}}).toJson(QJsonDocument::Compact);return r;}
};
int status(QFuture<transport::HttpResponse> r){r.waitForFinished();return r.result().status;}
}
class RecoveryHttpTests:public QObject {Q_OBJECT
private slots:void exactCombinedProjectGrantAndSession();void originCsrfAndStrictInput();};
void RecoveryHttpTests::exactCombinedProjectGrantAndSession(){Harness h;h.s->authorization.bindings={grant({"alarm.read"}),grant({"alarm.recovery.install"})};QCOMPARE(status(h.api.prepare(h.request())),403);h.s->authorization.bindings={grant({"alarm.read","alarm.recovery.install"},identity::ScopeType::Point)};QCOMPARE(status(h.api.prepare(h.request())),403);h.s->authorization.bindings={grant({"alarm.read","alarm.recovery.install"})};QCOMPARE(status(h.api.prepare(h.request())),403);h.s->authorization.bindings={grant({"alarm.read","alarm.recovery.install","workspace.ops.enter"})};QCOMPARE(status(h.api.prepare(h.request())),503);h.s->revoked=true;QCOMPARE(status(h.api.prepare(h.request())),401);}
void RecoveryHttpTests::originCsrfAndStrictInput(){Harness h;h.s->authorization.bindings={grant({"alarm.read","alarm.recovery.install","workspace.ops.enter"})};auto r=h.request();r.headers["origin"]="https://attacker.example";QCOMPARE(status(h.api.prepare(r)),403);r=h.request();r.headers.remove("x-csrf-token");QCOMPARE(status(h.api.prepare(r)),403);r=h.request();auto body=QJsonDocument::fromJson(r.body).object();body["approved"]=true;r.body=QJsonDocument(body).toJson();QCOMPARE(status(h.api.prepare(r)),400);r=h.request();r.method="GET";r.body.clear();r.query="projectId=project-1&nodeId=node-1&projectId=project-1";QCOMPARE(status(h.api.boundaries(r)),400);h.api.stop();h.api.resume();QCOMPARE(status(h.api.prepare(h.request())),503);}
QTEST_GUILESS_MAIN(RecoveryHttpTests)
#include "test_observation_recovery_http.moc"
