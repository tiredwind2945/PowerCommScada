#include "powercommscada/app/IdentityAdministrationHttpApi.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QTest>
#include <atomic>
using namespace powercommscada;
namespace {
struct State { std::atomic<int> calls{0}; identity::AdministrationOutcome outcome=identity::AdministrationOutcome::Success; identity::AdministrationRequest request; };
class Backend final:public identity::IIdentityBackend {
public:
    explicit Backend(std::shared_ptr<State> state):s(std::move(state)){}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override {return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest) override {return {};}
    identity::LogoutResult logout(identity::LogoutRequest) override {return {};}
    identity::AdministrationResult administer(identity::AdministrationRequest r) override {
        ++s->calls;s->request=r;identity::AdministrationResult result;result.outcome=s->outcome;
        identity::UserAccount user;user.userId="target";user.username="operator";user.rowVersion=9007199254740993ULL;result.users.append(user);return result;
    }
private:std::shared_ptr<State>s;
};
transport::HttpResponse finish(QFuture<transport::HttpResponse> response) {response.waitForFinished();return response.result();}
transport::HttpRequest request(bool mutation=false) {
    transport::HttpRequest r;r.method=mutation?"POST":"GET";r.path="/api/v1/iam/administration";
    r.query=mutation?"":"schemaVersion=1&projectId=project-1&section=users";
    const auto raw=QString(43,QLatin1Char('A'));r.headers.insert("cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+raw);
    r.headers.insert("origin","http://127.0.0.1:8080");r.headers.insert("content-type","application/json");
    r.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(raw.toLatin1())));
    if(mutation)r.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"operation","updateUser"},{"expectedRowVersion","1"},{"user",QJsonObject{{"userId","target"},{"displayName","值班员"},{"enabled",false}}}}).toJson();
    return r;
}
}
class IdentityAdministrationHttpTest:public QObject {
    Q_OBJECT
private slots:
    void maintenanceOperationsAndAuditFiltersStayTyped(){
        auto state=std::make_shared<State>();identity::BoundedAuthenticationWorker worker([state](QString*){return std::make_unique<Backend>(state);});QVERIFY(worker.start());
        app::AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("http://127.0.0.1:8080");app::IdentityAdministrationHttpApi api(worker,policy);
        auto r=request();r.query="schemaVersion=1&projectId=project-1&section=sessions&userId=target";
        QCOMPARE(finish(api.read(r)).status,200);QCOMPARE(state->request.operation,identity::AdministrationOperation::ListSessions);QCOMPARE(state->request.targetUserId,QString("target"));
        r.query="schemaVersion=1&projectId=project-1&section=sessions";QCOMPARE(finish(api.read(r)).status,400);
        r.query="schemaVersion=1&projectId=project-1&section=memberCandidate&username=operator";QCOMPARE(finish(api.read(r)).status,200);QCOMPARE(state->request.lookupUsername,QString("operator"));
        r.query+="&after=other";QCOMPARE(finish(api.read(r)).status,400);
        r=request();r.requestId="server-request";r.query="schemaVersion=1&projectId=project-1&section=audit&requestId=filter-request&moduleId=equipment&relatedUserId=target";
        QCOMPARE(finish(api.read(r)).status,200);QCOMPARE(state->request.auditContext.requestId,QString("server-request"));QCOMPARE(state->request.auditRequestId,QString("filter-request"));QCOMPARE(state->request.auditModuleId,QString("equipment"));
        r=request();r.query="schemaVersion=1&projectId=project-1&section=audit&auditScope=instance";
        QCOMPARE(finish(api.read(r)).status,200);QCOMPARE(state->request.auditScope,QString("instance"));
        r.query="schemaVersion=1&projectId=project-1&section=audit&category=performance&level=warning";
        QCOMPARE(finish(api.read(r)).status,200);QCOMPARE(state->request.auditCategory,QString("performance"));QCOMPARE(state->request.auditLevel,QString("warning"));
        r.query="schemaVersion=1&projectId=project-1&section=audit&category=unknown";QCOMPARE(finish(api.read(r)).status,400);
        r.query="schemaVersion=1&projectId=project-1&section=audit&category=";QCOMPARE(finish(api.read(r)).status,400);
        r.query="schemaVersion=1&projectId=project-1&section=audit&level=debug";QCOMPARE(finish(api.read(r)).status,400);
        r.query="schemaVersion=1&projectId=project-1&section=users&category=performance";QCOMPARE(finish(api.read(r)).status,400);
        r.query="schemaVersion=1&projectId=project-1&section=users&auditScope=instance";QCOMPARE(finish(api.read(r)).status,400);
        r.query="schemaVersion=1&projectId=project-1&section=audit&auditScope=all";QCOMPARE(finish(api.read(r)).status,400);
        r=request(true);QJsonObject body{{"schemaVersion",1},{"projectId","project-1"},{"operation","resetPassword"},{"targetUserId","target"},{"expectedRowVersion","9007199254740993"},{"password","a station temporary passphrase"}};
        r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,200);QCOMPARE(state->request.operation,identity::AdministrationOperation::ResetPassword);QCOMPARE(state->request.expectedRowVersion,quint64(9007199254740993ULL));
        body["user"]=QJsonObject{{"userId","target"}};r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);body.remove("user");
        body["auditContext"]=QJsonObject{{"sourceId","approved"}};r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);body.remove("auditContext");
        body["operation"]="revokeSession";body.remove("password");r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);
        body["sessionId"]="session-id";r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,200);QCOMPARE(state->request.sessionId,QString("session-id"));
        QVERIFY(worker.stop());
    }
    void strictBoundaryAndSecretFreeResponse(){
        auto state=std::make_shared<State>();identity::BoundedAuthenticationWorker worker([state](QString*){return std::make_unique<Backend>(state);});QVERIFY(worker.start());
        app::AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("http://127.0.0.1:8080");app::IdentityAdministrationHttpApi api(worker,policy);
        auto r=request();auto response=finish(api.read(r));QCOMPARE(response.status,200);QCOMPARE(state->calls.load(),1);
        auto json=QJsonDocument::fromJson(response.body).object();QCOMPARE(json["schemaVersion"].toInt(),1);QCOMPARE(json["users"].toArray()[0].toObject()["rowVersion"].toString(),QString("9007199254740993"));QVERIFY(!response.body.contains("passwordHash"));
        QVERIFY(state->request.nowUtc.isValid());QVERIFY(state->request.nowUtc.timeSpec()==Qt::UTC);
        r.query+="&projectId=other";QCOMPARE(finish(api.read(r)).status,400);QCOMPARE(state->calls.load(),1);
        r=request();r.query+="&fromUtc=2026-10-13T00%3A00%3A00Z";QCOMPARE(finish(api.read(r)).status,400);
        r=request();r.headers.remove("cookie");QCOMPARE(finish(api.read(r)).status,401);
        r=request(true);r.headers["origin"]="http://untrusted";QCOMPARE(finish(api.mutate(r)).status,403);
        r=request(true);r.headers["x-csrf-token"]="bad";QCOMPARE(finish(api.mutate(r)).status,403);
        r=request(true);auto body=QJsonDocument::fromJson(r.body).object();body["approved"]=true;r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);
        r=request(true);body=QJsonDocument::fromJson(r.body).object();body["expectedRowVersion"]=1;r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);
        QCOMPARE(state->calls.load(),1);r=request(true);QCOMPARE(finish(api.mutate(r)).status,200);QCOMPARE(state->calls.load(),2);QVERIFY(!state->request.user.enabled);QCOMPARE(state->request.expectedRowVersion,quint64(1));
        QVERIFY(worker.stop());
    }
    void scopePolicyIsTypedAndOptional(){
        auto state=std::make_shared<State>();identity::BoundedAuthenticationWorker worker([state](QString*){return std::make_unique<Backend>(state);});QVERIFY(worker.start());
        app::AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("http://127.0.0.1:8080");app::IdentityAdministrationHttpApi api(worker,policy);
        auto r=request(true);QJsonObject binding{{"bindingId","binding"},{"subjectType","human_user"},{"subjectId","target"},{"roleId","role"},{"scopeType","area"},{"scopeId","area"},{"validFrom",""},{"validUntil",""},{"enabled",true}};
        QJsonObject body{{"schemaVersion",1},{"projectId","project-1"},{"operation","createBinding"},{"binding",binding}};
        r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,200);QCOMPARE(state->request.binding.scopeMatchPolicy,identity::ScopeMatchPolicy::ExactV1);
        binding["scopeMatchPolicy"]="descendant_read_v1";body["binding"]=binding;r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,200);QCOMPARE(state->request.binding.scopeMatchPolicy,identity::ScopeMatchPolicy::DescendantReadV1);
        binding["scopeMatchPolicy"]=true;body["binding"]=binding;r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);
        binding["scopeMatchPolicy"]="descendant_write_v1";body["binding"]=binding;r.body=QJsonDocument(body).toJson();QCOMPARE(finish(api.mutate(r)).status,400);QVERIFY(worker.stop());
    }
    void outcomeAndRevocation(){
        auto state=std::make_shared<State>();identity::BoundedAuthenticationWorker worker([state](QString*){return std::make_unique<Backend>(state);});QVERIFY(worker.start());app::IdentityAdministrationHttpApi api(worker,{});
        const auto r=request();state->outcome=identity::AdministrationOutcome::Forbidden;QCOMPARE(finish(api.read(r)).status,403);
        state->outcome=identity::AdministrationOutcome::Conflict;QCOMPARE(finish(api.read(r)).status,409);
        state->outcome=identity::AdministrationOutcome::InvalidSession;const auto revoked=finish(api.read(r));QCOMPARE(revoked.status,401);QVERIFY(revoked.body.contains("AUTH_SESSION_INVALID"));QVERIFY(worker.stop());QCOMPARE(finish(api.read(r)).status,503);
    }
};
QTEST_GUILESS_MAIN(IdentityAdministrationHttpTest)
#include "test_identity_administration_http_api.moc"
