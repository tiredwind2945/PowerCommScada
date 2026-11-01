#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/app/EngineeringHttpApi.h"
#include "powercommscada/identity/Session.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QTest>
#include <QThread>
#include <atomic>
using powercommscada::business::auxiliary::planAuxiliaryStructure;
using namespace powercommscada;
using namespace project;
namespace {
template<class T>persistence::DbResult<T> okay(T value){return persistence::DbResult<T>::success(std::move(value));}
template<class T>persistence::DbResult<T> failure(persistence::DbErrorCode code){return persistence::DbResult<T>::failure({code,QStringLiteral("private SQL /internal/path"),"PRIVATE",false});}
QStringList permissions(){return {"project.read","project.edit","project.import","project.structure.edit","channel.edit","point.edit","point.read","equipment.read","equipment.edit","screen.edit","project.export"};}
identity::RoleBinding binding(QStringList actions,identity::ScopeType scope=identity::ScopeType::Project) {
    identity::RoleBinding b;b.subjectId="user-1";b.roleId="role-1";b.projectId="project-1";b.scopeType=scope;b.scopeId=scope==identity::ScopeType::Project?"project-1":"point-1";
    for(const auto &permission:actions)b.permissions.insert(permission);return b;
}
struct State {
    QMutex mutex;identity::UserAccount user;identity::AuthorizationSnapshot authorization;identity::IssuedSession session;
    EngineeringSnapshot snapshot;QMap<QString,EngineeringOperationRecord> operations;
    std::atomic<int> factories{0},writes{0};bool revokeOnRead=false,revokeBeforeCommit=false,wrongThread=false;
    QThread *mainThread=QThread::currentThread();
};
std::shared_ptr<State> initial() {
    auto s=std::make_shared<State>();const auto now=QDateTime::currentDateTimeUtc();s->user.userId="user-1";s->user.username="engineer";s->user.normalizedUsername="engineer";s->user.displayName="Engineer";s->user.authzVersion=2;s->user.createdAtUtc=now;s->user.updatedAtUtc=now;
    s->authorization.authzVersion=2;s->authorization.bindings={binding(permissions())};s->session=*identity::SessionTokenService{}.issue(s->user,now);
    auto &snapshot=s->snapshot;snapshot.project.projectId="project-1";snapshot.project.name="Station";snapshot.revision.projectId="project-1";snapshot.revision.revisionId="draft-1";snapshot.revision.revisionNumber=1;
    const QByteArray csv="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,category\np1,Temperature,analog,100,13,degC,env,environment\n";
    QJsonObject f{{"fileId","file-1"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
    QJsonObject source{{"channelId","channel-1"},{"name","Collection"},{"vendor","Vendor"},{"protocolId","iec104"},{"nodeId","node-1"},
        {"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},{"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName","Station"},{"files",QJsonArray{f}}};
    auto input=emptyEngineeringSetup(u"project-1",u"auxiliary");input["sources"]=QJsonArray{source};snapshot.setup={"project-1","draft-1",1,QJsonDocument(input).toJson(QJsonDocument::Compact)};return s;
}
class AuthBackend:public identity::IIdentityBackend {
    std::shared_ptr<State> s;
public:
    explicit AuthBackend(std::shared_ptr<State> state):s(std::move(state)){}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}
    identity::LogoutResult logout(identity::LogoutRequest)override{return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request)override{
        QMutexLocker lock(&s->mutex);if(request.rawToken!=s->session.rawToken)return {identity::CurrentSessionOutcome::InvalidSession,identity::CurrentSessionDiagnostic::SessionNotFound,std::nullopt};
        identity::CurrentSessionSuccess success;success.user=s->user;success.session=s->session.record;success.authorization=s->authorization;
        return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,std::move(success),request.nowUtc};}
};
class Backend:public IEngineeringSetupRepository {
    std::shared_ptr<State> s;QThread *thread;
    persistence::DbResult<EngineeringWriteResult> commit(QString action,const EngineeringWriteContext &c) {
        if(s->revokeBeforeCommit){QMutexLocker lock(&s->mutex);s->authorization.bindings.clear();}
        if(!c.authorize||!c.authorize())return failure<EngineeringWriteResult>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&s->mutex);++s->writes;++s->snapshot.setup.rowVersion;++s->snapshot.revision.rowVersion;
        EngineeringOperationRecord r{"project-1","draft-1",c.operationId,c.actorUserId,action,c.requestSha256,s->snapshot.setup.rowVersion,s->snapshot.revision.rowVersion,QDateTime::currentDateTimeUtc()};s->operations.insert(r.operationId,r);return okay(EngineeringWriteResult{r,false});
    }
public:
    explicit Backend(std::shared_ptr<State> state):s(std::move(state)),thread(QThread::currentThread()){++s->factories;if(thread==s->mainThread)s->wrongThread=true;}
    ~Backend()override{if(thread!=QThread::currentThread())s->wrongThread=true;}
    persistence::DbResult<EngineeringSnapshot> snapshot(QStringView,QStringView)override{QMutexLocker lock(&s->mutex);auto result=s->snapshot;if(s->revokeOnRead)s->authorization.bindings.clear();return okay(result);}
    persistence::DbResult<EngineeringWriteResult> initialize(QStringView,QStringView,quint64,QStringView,QStringView,const EngineeringWriteContext &c)override{return commit("initialize",c);}
    persistence::DbResult<EngineeringWriteResult> save(const EngineeringSnapshot &,quint64,const QByteArray &data,const EngineeringWriteContext &c)override{auto result=commit("save",c);if(result){QMutexLocker lock(&s->mutex);s->snapshot.setup.setupJson=data;}return result;}
    persistence::DbResult<EngineeringWriteResult> generate(const EngineeringSnapshot &,const EngineeringPlan &,const EngineeringWriteContext &c)override{return commit("generate",c);}
    persistence::DbResult<std::optional<EngineeringOperationRecord>> operation(QStringView,QStringView id)override{QMutexLocker lock(&s->mutex);return okay(s->operations.contains(id.toString())?std::optional{s->operations.value(id.toString())}:std::nullopt);}
};
struct Harness {
    std::shared_ptr<State> s=initial();identity::BoundedAuthenticationWorker auth{[state=s](QString*){return std::make_unique<AuthBackend>(state);}};
    app::EngineeringHttpApi api;
    Harness(integration::cad::DwgConverter converter={},integration::cad::PdfReader reader={},QString fixedBusiness={}):api(auth,{{"https://scada.example"}},[state=s]{return std::make_unique<Backend>(state);},[](QStringView){return QStringList{"node-1"};},std::move(converter),std::move(reader),std::move(fixedBusiness)){if(!auth.start())qFatal("authentication worker failed");}
    ~Harness(){api.stop();auth.stop();}
    transport::HttpRequest request(QString action="setup",bool post=false) {
        transport::HttpRequest r;r.method=post?"POST":"GET";r.path="/api/v1/engineering/"+action;r.query="projectId=project-1";
        if(!post)r.query+="&revisionId=draft-1";
        r.headers.insert("cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+s->session.rawToken);
        r.headers.insert("origin","https://scada.example");r.headers.insert("content-type","application/json");r.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(s->session.rawToken.toLatin1())));return r;
    }
    QJsonObject base(){return {{"schemaVersion","1"},{"projectId","project-1"},{"revisionId","draft-1"},{"expectedRevisionRowVersion","1"},{"expectedSetupRowVersion","1"}};}
    transport::HttpRequest planRequest(){auto r=request("plan",true);r.body=QJsonDocument(base()).toJson(QJsonDocument::Compact);return r;}
    transport::HttpRequest generateRequest(const QJsonObject &plan){auto r=request("generate",true);auto body=base();body["operationId"]="generate-1";for(const auto &key:{"planSha256","planToken","planCreatedAtUtc"})body[key]=plan.value(key);r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);return r;}
};
transport::HttpResponse wait(QFuture<transport::HttpResponse> f){f.waitForFinished();return f.result();}
QJsonObject json(const transport::HttpResponse &r){return QJsonDocument::fromJson(r.body).object();}
}
class EngineeringHttpApiTest:public QObject {
    Q_OBJECT
private slots:
    void legacySaveRetainsStateDefaults() {
        Harness h;
        auto stored=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();
        const QJsonObject defaults{{"schemaVersion",1},{"rules",QJsonArray{QJsonObject{{"category","fault"},{"enabled",false},{"falseText",QStringLiteral("正常")},{"trueText",QStringLiteral("故障")}}}}};
        stored["stateDefaults"]=defaults;h.s->snapshot.setup.setupJson=QJsonDocument(stored).toJson(QJsonDocument::Compact);
        auto legacy=engineeringEditableSetup(stored);legacy.remove("stateDefaults");
        auto save=h.request("setup",true);auto body=h.base();body["operationId"]="save-legacy-defaults";body["setup"]=legacy;save.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(save)).status,200);
        QCOMPARE(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object().value("stateDefaults"),QJsonValue(defaults));
    }
    void fixedBusinessRejectsOtherEngineeringWrites() {
        Harness h({}, {}, "forward");
        auto initialize=h.request("initialize",true);
        auto init=QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"revisionId","draft-1"},{"operationId","init-1"},{"expectedProjectRowVersion","1"},{"name","Station"},{"scheme","auxiliary"}};
        initialize.body=QJsonDocument(init).toJson(QJsonDocument::Compact);
        auto result=wait(h.api.initialize(initialize));QCOMPARE(result.status,409);QCOMPARE(json(result)["code"].toString(),QString("ENGINEERING_BUSINESS_CONFLICT"));QCOMPARE(h.s->writes.load(),0);
        // An existing input of a different business remains readable but cannot
        // be saved or used to generate a new configuration.
        QCOMPARE(wait(h.api.setup(h.request())).status,200);
        QCOMPARE(wait(h.api.plan(h.planRequest())).status,409);
        auto input=engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object());
        auto save=h.request("setup",true);auto body=h.base();body["operationId"]="save-1";body["setup"]=input;save.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(save)).status,409);QCOMPARE(h.s->writes.load(),0);
        // A client cannot rewrite a matching setup's scheme in the same save.
        auto stored=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();stored["scheme"]="forward";h.s->snapshot.setup.setupJson=QJsonDocument(stored).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(save)).status,409);QCOMPARE(h.s->writes.load(),0);
        init["scheme"]="forward";initialize.body=QJsonDocument(init).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.initialize(initialize)).status,200);QCOMPARE(h.s->writes.load(),1);
    }
    void runtimeCandidateCheckSkipsPdfAndCannotAuthorizeStructureGeneration(){
        int pdfCalls=0;Harness h({},[&](QByteArrayView,const std::function<bool()> &){++pdfCalls;return integration::cad::PdfReadResult{};});
        auto input=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);const auto structure=planAuxiliaryStructure(h.s->snapshot,{});QVERIFY(structure.ready);input["generated"]=structure.projection.generated;
        h.s->snapshot.directory={"project-1","draft-1",1,equipment::encodeEquipmentDirectory(structure.projection.directory)};h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        auto request=h.planRequest();auto body=h.base();body["stage"]="runtime";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        const auto response=wait(h.api.plan(request));QCOMPARE(response.status,200);const auto plan=json(response);QVERIFY(!plan["ready"].toBool());QCOMPARE(plan["generationKind"].toString(),QString("auxiliary_runtime"));QCOMPARE(pdfCalls,0);QVERIFY(!plan["auxiliaryAnalysis"].toObject()["records"].toArray().isEmpty());
        QCOMPARE(wait(h.api.generate(h.generateRequest(plan))).status,409);QCOMPARE(h.s->writes.load(),0);
    }
    void pdfChunksRequireCurrentSameGrantAndBecomeOriginalOnlyOnSave() {
        Harness h({},[](QByteArrayView,const std::function<bool()> &){return integration::cad::PdfReadResult{};});
        const QByteArray raw="%PDF-1.7\nprivate drawing bytes\n%%EOF\n";
        const auto sha=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
        auto request=h.request("pdf-upload",true);
        request.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"uploadId","upload-1"},{"fileId","pdf-1"},{"sha256",sha},{"totalBytes",raw.size()},{"offset",0},{"contentBase64",QString::fromLatin1(raw.toBase64())}}).toJson(QJsonDocument::Compact);
        auto bad=request;bad.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.uploadPdf(bad)).status,403);
        bad=request;bad.headers["origin"]="https://attacker.example";QCOMPARE(wait(h.api.uploadPdf(bad)).status,403);
        {QMutexLocker lock(&h.s->mutex);auto all=permissions();all.removeAll("project.import");h.s->authorization.bindings={binding(all),binding({"project.import"})};}
        QCOMPARE(wait(h.api.uploadPdf(request)).status,403);
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding(permissions())};}
        auto response=wait(h.api.uploadPdf(request));QCOMPARE(response.status,200);QVERIFY(json(response)["complete"].toBool());
        QCOMPARE(h.s->factories.load(),0);QCOMPARE(h.s->writes.load(),0);
        auto input=engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object());
        input["drawings"]=QJsonArray{QJsonObject{{"fileId","pdf-1"},{"name","plan.pdf"},{"format","pdf"},{"sha256",sha},{"uploadId","upload-1"},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}}};
        auto save=h.request("setup",true);auto body=h.base();body["operationId"]="save-pdf-1";body["setup"]=input;save.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        response=wait(h.api.save(save));QCOMPARE(response.status,200);QCOMPARE(h.s->writes.load(),1);
        const auto stored=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["drawings"].toArray()[0].toObject();
        QVERIFY(!stored.contains("uploadId"));QCOMPARE(QByteArray::fromBase64(stored["contentBase64"].toString().toLatin1()),raw);
        QVERIFY(h.s->snapshot.project.activeRevisionId.isEmpty());
        Harness absent;auto disabled=absent.request("pdf-upload",true);disabled.body=request.body;QCOMPARE(wait(absent.api.uploadPdf(disabled)).status,503);
    }
    void publishedConfigurationReadsActualObjectsWithoutWriting() {
        Harness h;
        auto &s=h.s->snapshot;
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);
        s.channels=plan.projection.channels;s.points=plan.projection.points;
        s.directory.projectId="project-1";s.directory.revisionId="draft-1";s.directory.rowVersion=1;
        s.directory.directoryJson=equipment::encodeEquipmentDirectory(plan.projection.directory);
        s.directory.sha256=QCryptographicHash::hash(s.directory.directoryJson,QCryptographicHash::Sha256);
        s.project.activeRevisionId="draft-1";s.revision.status=ProjectRevisionStatus::Published;
        auto request=h.request("published");request.headers.remove("x-csrf-token");request.headers.remove("origin");
        const auto response=wait(h.api.published(request));QCOMPARE(response.status,200);
        const auto body=json(response);QCOMPARE(body["revisionId"].toString(),QString("draft-1"));
        QCOMPARE(body["channels"].toArray().size(),1);QCOMPARE(body["points"].toArray().size(),1);
        QCOMPARE(body["channels"].toArray()[0].toObject()["iec104Client"].toObject()["remoteAddress"].toString(),QString("192.0.2.10"));
        QCOMPARE(body["nodeActualStatus"].toString(),QString("not_verified"));QVERIFY(body["directory"].isObject());
        QVERIFY(!response.body.contains("contentBase64"));QVERIFY(!response.body.contains("points.csv"));
        QCOMPARE(h.s->writes.load(),0);QVERIFY(!h.s->wrongThread);
        s.project.activeRevisionId="another-version";QCOMPARE(wait(h.api.published(request)).status,409);
        s.project.activeRevisionId="draft-1";s.revision.status=ProjectRevisionStatus::Draft;
        QCOMPARE(wait(h.api.published(request)).status,409);QCOMPARE(h.s->writes.load(),0);
    }
    void publishedConfigurationChecksSameGrantScopeAndRevocation() {
        Harness h;h.s->snapshot.project.activeRevisionId="draft-1";h.s->snapshot.revision.status=ProjectRevisionStatus::Published;
        {QMutexLocker lock(&h.s->mutex);auto all=permissions();all.removeAll("channel.edit");h.s->authorization.bindings={binding(all),binding({"channel.edit"})};}
        QCOMPARE(wait(h.api.published(h.request())).status,403);QCOMPARE(h.s->factories.load(),0);
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding(permissions(),identity::ScopeType::Point)};}
        QCOMPARE(wait(h.api.published(h.request())).status,403);QCOMPARE(h.s->factories.load(),0);
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding({"project.read","project.edit","channel.edit","point.edit","point.read","equipment.read"})};}
        QCOMPARE(wait(h.api.published(h.request())).status,200);
        h.s->revokeOnRead=true;const auto response=wait(h.api.published(h.request()));
        QCOMPARE(response.status,403);QVERIFY(!response.body.contains("channels"));QVERIFY(!response.body.contains("Station"));QCOMPARE(h.s->writes.load(),0);
    }
    void publishedConfigurationRejectsInvalidRequestsAndCapacity() {
        Harness h;auto request=h.request("published");request.query+="&revisionId=draft-1";
        QCOMPARE(wait(h.api.published(request)).status,400);QCOMPARE(h.s->factories.load(),0);
        request=h.request("published");request.body="{}";QCOMPARE(wait(h.api.published(request)).status,400);
        request=h.request("published");request.headers.remove("cookie");QCOMPARE(wait(h.api.published(request)).status,401);
        h.s->snapshot.project.activeRevisionId="draft-1";h.s->snapshot.revision.status=ProjectRevisionStatus::Published;
        h.s->snapshot.channels=QList<Channel>(257);const auto response=wait(h.api.published(h.request()));
        QCOMPARE(response.status,422);QCOMPARE(json(response)["code"].toString(),QString("ENGINEERING_PUBLISHED_LIMIT"));QCOMPARE(h.s->writes.load(),0);
    }
    void publishedConfigurationRejectsOversizedSerializedResponse() {
        Harness h;auto &s=h.s->snapshot;const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);
        s.channels=plan.projection.channels;s.project.activeRevisionId="draft-1";s.revision.status=ProjectRevisionStatus::Published;
        for(int i=0;i<2000;++i){
            auto point=plan.projection.points.first();point.pointId=QStringLiteral("point-%1").arg(i);point.name=QString(200,'x');
            const auto input=point.iec104Inputs.first();point.iec104Inputs.clear();
            for(int j=0;j<16;++j){auto binding=input;binding.bindingId=QStringLiteral("binding-%1-%2-").arg(i).arg(j)+QString(40,'x');binding.ioa=i*16+j;point.iec104Inputs.append(binding);}
            s.points.append(point);
        }
        const auto response=wait(h.api.published(h.request()));QCOMPARE(response.status,422);
        QCOMPARE(json(response)["code"].toString(),QString("ENGINEERING_PUBLISHED_LIMIT"));
        QVERIFY(response.body.size()<4096);QCOMPARE(h.s->writes.load(),0);
    }
    void cadConversionIsAuthorizedBoundedAndDoesNotWrite() {
        int calls=0;bool authorized=false;Harness h([&](QByteArrayView input,const std::function<bool()> &authorize){++calls;authorized=authorize();return integration::cad::DwgConversionResult{"0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n",{},200};});
        QByteArray raw("AC1032");raw.append(QByteArray(128,'\0'));
        auto r=h.request("cad-convert",true);QJsonObject body{{"schemaVersion","1"},{"projectId","project-1"},{"sourceSha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},{"contentBase64",QString::fromLatin1(raw.toBase64())}};
        auto encode=[&]{r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);};encode();
        auto response=wait(h.api.convertCad(r));QCOMPARE(response.status,200);QCOMPARE(json(response)["sourceSha256"],body["sourceSha256"]);QCOMPARE(json(response)["format"].toString(),QString("dxf"));QCOMPARE(calls,1);QVERIFY(authorized);QCOMPARE(h.s->factories.load(),0);QCOMPARE(h.s->writes.load(),0);
        auto invalid=r;invalid.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.convertCad(invalid)).status,403);
        body["sourceSha256"]=QString(64,'0');encode();QCOMPARE(wait(h.api.convertCad(r)).status,422);QCOMPARE(calls,1);
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding({"project.read","project.edit"}),binding(permissions(),identity::ScopeType::Point)};}
        QCOMPARE(wait(h.api.convertCad(r)).status,403);QCOMPARE(calls,1);
        Harness absent;auto other=absent.request("cad-convert",true);body["sourceSha256"]=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());other.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(absent.api.convertCad(other)).status,503);
    }
    void conversionResultIsSuppressedAfterRevocation() {
        std::shared_ptr<State> state;Harness h([&](QByteArrayView,const std::function<bool()> &){QMutexLocker lock(&state->mutex);state->authorization.bindings.clear();return integration::cad::DwgConversionResult{"private drawing geometry",{},200};});state=h.s;
        QByteArray raw("AC1032");raw.append(QByteArray(128,'\0'));auto r=h.request("cad-convert",true);
        r.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"sourceSha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},{"contentBase64",QString::fromLatin1(raw.toBase64())}}).toJson(QJsonDocument::Compact);
        const auto response=wait(h.api.convertCad(r));QCOMPARE(response.status,403);QVERIFY(!response.body.contains("contentBase64"));QCOMPARE(h.s->writes.load(),0);
    }
    void sessionOriginCsrfAndDuplicateParametersFailBeforeBackend() {
        Harness h;auto r=h.planRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.plan(r)).status,401);
        r=h.planRequest();r.headers["origin"]="https://attacker.example";QCOMPARE(wait(h.api.plan(r)).status,403);
        r=h.planRequest();r.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.plan(r)).status,403);
        r=h.planRequest();r.query+="&projectId=project-1";QCOMPARE(wait(h.api.plan(r)).status,400);QCOMPARE(h.s->factories.load(),0);
    }
    void actionsCannotBeCombinedAcrossBindingsOrPointScope() {
        Harness h;{QMutexLocker lock(&h.s->mutex);auto all=permissions();all.removeAll("point.edit");h.s->authorization.bindings={binding(all),binding({"point.edit"})};}
        QCOMPARE(wait(h.api.plan(h.planRequest())).status,403);QCOMPARE(h.s->factories.load(),0);
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding(permissions(),identity::ScopeType::Point)};}
        QCOMPARE(wait(h.api.plan(h.planRequest())).status,403);QCOMPARE(h.s->factories.load(),0);
    }
    void realPlanHasNoSideEffectsAndCannotBeForgedOrUsedAcrossSessions() {
        Harness h;const auto response=wait(h.api.plan(h.planRequest()));QCOMPARE(response.status,200);const auto plan=json(response);QVERIFY(plan["ready"].toBool());QCOMPARE(h.s->writes.load(),0);QVERIFY(!h.s->wrongThread);
        auto forged=plan;forged["planToken"]=QString(64,'0');QCOMPARE(wait(h.api.generate(h.generateRequest(forged))).status,409);QCOMPARE(h.s->writes.load(),0);
        auto stale=plan;stale["planCreatedAtUtc"]=QDateTime::currentDateTimeUtc().addSecs(-121).toString(Qt::ISODateWithMs);QCOMPARE(wait(h.api.generate(h.generateRequest(stale))).status,409);
        {QMutexLocker lock(&h.s->mutex);h.s->session=*identity::SessionTokenService{}.issue(h.s->user,QDateTime::currentDateTimeUtc());}
        QCOMPARE(wait(h.api.generate(h.generateRequest(plan))).status,409);QCOMPARE(h.s->writes.load(),0);
    }
    void commitsRequireFreshAuthorizationAndReceiptsAreQueryable() {
        Harness h;const auto plan=json(wait(h.api.plan(h.planRequest())));auto request=h.generateRequest(plan);
        const auto committed=wait(h.api.generate(request));QCOMPARE(committed.status,200);QCOMPARE(h.s->writes.load(),1);
        QCOMPARE(json(committed)["revisionRowVersion"].toString(),QString("2"));QVERIFY(!json(committed)["activeRevisionChanged"].toBool());
        QCOMPARE(wait(h.api.generate(request)).status,200);QCOMPARE(h.s->writes.load(),1);
        auto lookup=h.request("operation");lookup.query="projectId=project-1&operationId=generate-1";QCOMPARE(wait(h.api.operation(lookup)).status,200);
        Harness revoked;const auto another=json(wait(revoked.api.plan(revoked.planRequest())));revoked.s->revokeBeforeCommit=true;
        QCOMPARE(wait(revoked.api.generate(revoked.generateRequest(another))).status,403);QCOMPARE(revoked.s->writes.load(),0);
    }
    void revocationDuringReadsSuppressesAllProtectedResults() {
        Harness h;h.s->revokeOnRead=true;const auto response=wait(h.api.setup(h.request()));QCOMPARE(response.status,403);
        QVERIFY(!response.body.contains("Station"));QVERIFY(!response.body.contains("points.csv"));QVERIFY(!response.body.contains("contentBase64"));
    }
    void summariesHideSourceBytesAndDownloadsNeedExportOnSameGrant() {
        Harness h;const auto summary=wait(h.api.setup(h.request()));QCOMPARE(summary.status,200);QVERIFY(!summary.body.contains("contentBase64"));
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding({"project.read","project.edit"}),binding({"project.export"})};}
        auto download=h.request("file");download.query+="&fileId=file-1";QCOMPARE(wait(h.api.file(download)).status,403);
        {QMutexLocker lock(&h.s->mutex);h.s->authorization.bindings={binding(permissions())};}
        const auto file=wait(h.api.file(download));QCOMPARE(file.status,200);QVERIFY(file.body.startsWith("sourcePointId,"));
    }
};
QTEST_GUILESS_MAIN(EngineeringHttpApiTest)
#include "test_engineering_http_api.moc"
