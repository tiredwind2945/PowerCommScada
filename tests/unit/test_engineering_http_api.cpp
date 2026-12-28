#include "powercommscada/project/PointNameRecognition.h"
#include "../support/central_engineering_input.h"
#include "powercommscada/project/EngineeringReview.h"
#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/app/EngineeringHttpApi.h"
#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include "powercommscada/project/ForwardConfigurationImport.h"
#include "powercommscada/identity/Session.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QFile>
#include <QMutexLocker>
#include <QTest>
#include <QElapsedTimer>
#include <QThread>
#include <QSemaphore>
#include <QtEndian>
#include <atomic>
#include <algorithm>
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
    QMap<QString,EngineeringInspectionTask> inspections;
    QMap<QString,EngineeringStagingTask> stagingTasks;
    EngineeringSnapshot snapshot;QMap<QString,EngineeringOperationRecord> operations;
    QString activeRevisionOnRecheck;
    std::optional<ForwardBackupInventory> backup;
    std::atomic<int> factories{0},writes{0},snapshotReads{0},inputReads{0},pageReads{0},authReads{0};bool revokeOnRead=false,revokeBeforeCommit=false,revokeOnSecondAuthorization=false,wrongThread=false,generationBlocked=false;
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
        if(++s->authReads==2&&s->revokeOnSecondAuthorization)s->authorization.bindings.clear();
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
    persistence::DbResult<EngineeringSnapshot> snapshot(QStringView,QStringView)override{QMutexLocker lock(&s->mutex);++s->snapshotReads;auto result=s->snapshot;if(s->revokeOnRead)s->authorization.bindings.clear();return okay(result);}
    persistence::DbResult<EngineeringInputState> inputState(QStringView,QStringView revision)override{
        QMutexLocker lock(&s->mutex);++s->inputReads;
        EngineeringInputState result=s->snapshot;
        if(revision.isEmpty()&&!s->activeRevisionOnRecheck.isEmpty())result.project.activeRevisionId=s->activeRevisionOnRecheck;
        result.channelCount=s->snapshot.channels.size();result.pointCount=s->snapshot.points.size();result.screenCount=s->snapshot.screens.size();
        if(s->revokeOnRead)s->authorization.bindings.clear();return okay(result);
    }
    persistence::DbResult<ForwardBackupInventory> forwardBackupInventory(QStringView,QStringView,const ForwardConfigurationCaptureControl &control)override {
        if(!control.check()||!s->backup)return failure<ForwardBackupInventory>(persistence::DbErrorCode::PermissionDenied);return okay(*s->backup);
    }
    persistence::DbResult<EngineeringWriteResult> importForwardConfiguration(const EngineeringInputState &target,const ForwardBackupInventory &source,QByteArrayView digest,const QHash<QString,QString> &nodes,const EngineeringWriteContext &context)override {
        ForwardBackupInventory prepared;
        if(forwardImportRequestSha256(target,digest,nodes)!=context.requestSha256||!prepareForwardConfigurationImport(source,target.project,target.revision,target.setup.rowVersion+1,nodes,&prepared))return failure<EngineeringWriteResult>(persistence::DbErrorCode::InvalidData);
        return commit("forwardImport",context);
    }
    persistence::DbResult<PublishedConfigurationPage> publishedPage(QStringView,QStringView,const PublishedConfigurationQuery &q)override{
        QMutexLocker lock(&s->mutex);++s->pageReads;
        PublishedConfigurationPage page;page.project=s->snapshot.project;page.revision=s->snapshot.revision;
        page.channels=s->snapshot.channels;page.directory=s->snapshot.directory;page.pointCount=s->snapshot.points.size();
        for(const auto &p:s->snapshot.points){
            if(p.pointId<=q.afterPointId)continue;
            if(!q.channelId.isEmpty()&&std::none_of(p.iec104Inputs.cbegin(),p.iec104Inputs.cend(),[&](const auto &input){return input.channelId==q.channelId;}))continue;
            if(!q.text.isEmpty()&&!p.name.contains(q.text,Qt::CaseInsensitive)&&!p.pointId.contains(q.text,Qt::CaseInsensitive))continue;
            if(page.points.size()==q.limit){page.nextAfterPointId=page.points.last().pointId;break;}
            page.points.append(p);
        }
        if(s->revokeOnRead)s->authorization.bindings.clear();return okay(page);
    }
    persistence::DbResult<std::optional<EngineeringStagingTask>> staging(QStringView,QStringView id)override{QMutexLocker lock(&s->mutex);auto t=s->stagingTasks.contains(id.toString())?std::optional{s->stagingTasks[id.toString()]}:std::nullopt;if(s->revokeOnRead)s->authorization.bindings.clear();return okay(t);}
    persistence::DbResult<EngineeringStagingTask> startStaging(QStringView p,QStringView inspection,const EngineeringWriteContext &c)override{
        if(!c.authorize())return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);
        EngineeringStagingTask t;t.projectId=p.toString();t.revisionId="draft-1";t.taskId=c.operationId;t.inspectionId=inspection.toString();t.actorUserId=c.actorUserId;t.setupRowVersion=t.revisionRowVersion=1;t.inputSha256=QString(64,'a');t.createdAt=t.updatedAt=QDateTime::currentDateTimeUtc();for(const auto *k:{"added","modified","unchanged","conflict","source_removed"})t.counts[k]=0;
        QMutexLocker lock(&s->mutex);s->stagingTasks[t.taskId]=t;return okay(t);
    }
    persistence::DbResult<EngineeringStagingTask> stepStaging(QStringView,QStringView id,quint64 expected,QStringView action,const EngineeringWriteContext &c)override{
        if(!c.authorize())return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);QMutexLocker lock(&s->mutex);auto t=s->stagingTasks[id.toString()];if(t.rowVersion!=expected)return failure<EngineeringStagingTask>(persistence::DbErrorCode::Conflict);++t.rowVersion;t.state=action==u"purge"?"purged":action==u"cancel"?"cancelled":"completed";s->stagingTasks[t.taskId]=t;return okay(t);
    }
    persistence::DbResult<EngineeringStagingTask> prepareStaging(QStringView,QStringView id,quint64 v,const EngineeringWriteContext &c)override{
        if(!c.authorize())return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);QMutexLocker lock(&s->mutex);auto t=s->stagingTasks[id.toString()];if(t.actorUserId!=c.actorUserId)return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);if(t.rowVersion!=v||t.reviewPlan.isEmpty())return failure<EngineeringStagingTask>(persistence::DbErrorCode::Conflict);
        t.preparation={{"schemaVersion",1},{"state","completed"},{"planTaskRowVersion",QString::number(t.rowVersion)},{"planContentSha256",t.reviewPlan["contentSha256"]},{"sourceSha256",t.reviewPlan["contentSha256"]},{"preparedSha256",QString(64,'c')},{"afterRow",0},{"pointCount",0},{"startedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};++t.rowVersion;t.updatedAt=QDateTime::currentDateTimeUtc();s->stagingTasks[id.toString()]=t;return okay(t);
    }
    persistence::DbResult<EngineeringStagingTask> commitStaging(QStringView,QStringView id,quint64 v,const EngineeringWriteContext &c)override{
        if(!c.authorize())return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);QMutexLocker lock(&s->mutex);auto t=s->stagingTasks[id.toString()];if(t.actorUserId!=c.actorUserId)return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);if(t.rowVersion!=v||t.verification.isEmpty()||!t.commit.isEmpty())return failure<EngineeringStagingTask>(persistence::DbErrorCode::Conflict);
        ++t.rowVersion;t.updatedAt=QDateTime::currentDateTimeUtc();t.commit={{"schemaVersion",1},{"taskRowVersion",QString::number(t.rowVersion)},{"setupRowVersion",QString::number(t.setupRowVersion+1)},{"revisionRowVersion",QString::number(t.revisionRowVersion+1)},{"preparedSha256",t.preparation["preparedSha256"]},{"committedAt",t.updatedAt.toString(Qt::ISODateWithMs)}};s->stagingTasks[id.toString()]=t;return okay(t);
    }
    persistence::DbResult<EngineeringStagingTask> verifyStaging(QStringView,QStringView id,quint64 v,const EngineeringWriteContext &c)override{
        if(!c.authorize())return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);QMutexLocker lock(&s->mutex);auto t=s->stagingTasks[id.toString()];if(t.actorUserId!=c.actorUserId)return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);if(t.rowVersion!=v||t.preparation.value("state")!="completed")return failure<EngineeringStagingTask>(persistence::DbErrorCode::Conflict);
        ++t.rowVersion;t.updatedAt=QDateTime::currentDateTimeUtc();t.verification={{"schemaVersion",1},{"verifiedTaskRowVersion",QString::number(t.rowVersion)},{"planTaskRowVersion",t.preparation["planTaskRowVersion"]},{"rowCount",t.rowCount},{"pointCount",t.preparation["pointCount"]},{"draftCommitted",false},{"verifiedAt",t.updatedAt.toString(Qt::ISODateWithMs)},{"sourceSha256",t.preparation["sourceSha256"]},{"preparedSha256",t.preparation["preparedSha256"]},{"structureSha256",QString(64,'d')},{"assignmentsSha256",QString(64,'e')}};s->stagingTasks[id.toString()]=t;if(s->revokeOnRead)s->authorization.bindings.clear();return okay(t);
    }
    persistence::DbResult<QJsonArray> stagingOwners(QStringView,QStringView id,quint64 expected)override{QMutexLocker lock(&s->mutex);if(s->stagingTasks[id.toString()].rowVersion!=expected)return failure<QJsonArray>(persistence::DbErrorCode::Conflict);return okay(QJsonArray{});}
    persistence::DbResult<EngineeringStagingTask> decideStaging(QStringView p,QStringView id,quint64 v,QStringView,QStringView,QStringView,const EngineeringWriteContext &c)override{
        {QMutexLocker lock(&s->mutex);if(s->stagingTasks[id.toString()].actorUserId!=c.actorUserId)return failure<EngineeringStagingTask>(persistence::DbErrorCode::PermissionDenied);}
        auto result=stepStaging(p,id,v,u"decision",c);if(result){auto task=result.value();task.reviewPlan={};QMutexLocker lock(&s->mutex);s->stagingTasks[id.toString()]=task;return okay(task);}return result;
    }
    persistence::DbResult<EngineeringStagingTask> reviewStaging(QStringView p,QStringView id,quint64 v,const EngineeringWriteContext &c)override{
        auto result=decideStaging(p,id,v,{},{},{},c);if(result){auto task=result.value();EngineeringReviewContext context;context.projectId=p.toString();context.directory.projectId=p.toString();EngineeringReviewBuilder builder(context);task.reviewPlan=builder.finish(task.rowVersion,QDateTime::currentDateTimeUtc());QMutexLocker lock(&s->mutex);s->stagingTasks[id.toString()]=task;return okay(task);}return result;
    }
    persistence::DbResult<EngineeringStagingPage> stagingPage(QStringView,QStringView id,const EngineeringStagingPageQuery &q)override{QMutexLocker lock(&s->mutex);auto t=s->stagingTasks[id.toString()];if(t.rowVersion!=q.expectedVersion)return failure<EngineeringStagingPage>(persistence::DbErrorCode::Conflict);EngineeringStagingPage page;page.task=t;if(s->revokeOnRead)s->authorization.bindings.clear();return okay(page);}
    persistence::DbResult<std::optional<EngineeringInspectionTask>> inspection(QStringView,QStringView id)override {QMutexLocker lock(&s->mutex);auto result=s->inspections.contains(id.toString())?std::optional{s->inspections[id.toString()]}:std::nullopt;if(s->revokeOnRead)s->authorization.bindings.clear();return okay(result);}
    persistence::DbResult<EngineeringInspectionTask> startInspection(const EngineeringInputState &input,const EngineeringWriteContext &c)override {
        if(!c.authorize())return failure<EngineeringInspectionTask>(persistence::DbErrorCode::PermissionDenied);
        auto task=createEngineeringInspection(input,c.operationId,c.actorUserId);if(!task)return failure<EngineeringInspectionTask>(persistence::DbErrorCode::InvalidData);
        QMutexLocker lock(&s->mutex);s->inspections[task->taskId]=*task;return okay(*task);
    }
    persistence::DbResult<EngineeringInspectionTask> stepInspection(QStringView,QStringView id,quint64 expected,bool cancel,const EngineeringWriteContext &c)override {
        if(!c.authorize())return failure<EngineeringInspectionTask>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&s->mutex);auto t=s->inspections.value(id.toString());if(t.actorUserId!=c.actorUserId)return failure<EngineeringInspectionTask>(persistence::DbErrorCode::PermissionDenied);
        if(t.rowVersion!=expected)return failure<EngineeringInspectionTask>(persistence::DbErrorCode::Conflict);
        if(cancel){t.state="cancelled";++t.rowVersion;}else{auto next=advanceEngineeringInspection(t,s->snapshot);if(!next)return failure<EngineeringInspectionTask>(persistence::DbErrorCode::Conflict);t=*next;}
        s->inspections[t.taskId]=t;return okay(t);
    }
    persistence::DbResult<EngineeringWriteResult> initialize(QStringView,QStringView,quint64,QStringView,QStringView,const EngineeringWriteContext &c,const QJsonObject &stationInfo={})override{if(!stationInfo.isEmpty()){auto input=QJsonDocument::fromJson(s->snapshot.setup.setupJson).object();input["stationInfo"]=stationInfo;s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);}return commit("initialize",c);}
    persistence::DbResult<EngineeringWriteResult> save(const EngineeringInputState &,quint64,const QByteArray &data,const EngineeringWriteContext &c)override{auto result=commit("save",c);if(result){QMutexLocker lock(&s->mutex);s->snapshot.setup.setupJson=data;}return result;}
    persistence::DbResult<EngineeringWriteResult> generate(const EngineeringSnapshot &,const EngineeringPlan &,const EngineeringWriteContext &c)override{if(s->generationBlocked)return persistence::DbResult<EngineeringWriteResult>::failure({persistence::DbErrorCode::Conflict,"private reason","ENGINEERING_REVIEW_GENERATION_NOT_IMPLEMENTED",false});return commit("generate",c);}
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

// One embedded, unindexed triangle. No external model, image or equipment source.
QJsonObject siteModel(const QString &station="north",const QString &device="north-meter")
{
    QByteArray header=R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"buffers":[{"byteLength":36}],
        "bufferViews":[{"buffer":0,"byteLength":36}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]})";
    while(header.size()%4)header.append(' ');
    QByteArray bytes("glTF");
    const auto append=[&](quint32 value){
        value=qToLittleEndian(value);
        bytes.append(reinterpret_cast<const char *>(&value),sizeof(value));
    };
    append(2);append(28+header.size()+36);append(header.size());bytes+="JSON";bytes+=header;
    append(36);bytes.append("BIN\0",4);
    for(int i=0;i<9;++i)append(i==3||i==7?0x3f800000:0);
    return {{"schemaVersion",1},{"stationId",station},{"name","站内模型"},
        {"glbBase64",QString::fromLatin1(bytes.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},
        {"calibration",QJsonObject{{"origin",QJsonArray{0,0,0}},{"axis",QJsonArray{1,0,0}},
            {"east",0},{"north",0},{"height",0},{"distance",5},{"bearing",90}}},
        {"anchors",QJsonArray{QJsonObject{{"equipmentId",device},{"point",QJsonArray{0,1,0}}}}}};
}

struct SiteHarness : Harness {
    explicit SiteHarness(QString business="auxiliary"):Harness({}, {}, std::move(business)){
        equipment::EquipmentDirectory directory;
        directory.projectId="project-1";
        for(const QString &id:QStringList{"north","south"}){
            directory.stations.append({id,id,{},{}});
            equipment::Equipment meter;
            meter.stationId=id;meter.equipmentId=id+"-meter";meter.name=id;meter.category="general";
            directory.equipment.append(meter);
        }
        const auto data=equipment::encodeEquipmentDirectory(directory);
        s->snapshot.directory={"project-1","draft-1",1,data,QCryptographicHash::hash(data,QCryptographicHash::Sha256)};
    }
    transport::HttpRequest read(const QString &station="north",const QString &kind="draft"){
        auto r=request();
        r.path="/api/v1/auxiliary/site-models/"+kind;
        r.query+="&stationId="+station;
        return r;
    }
    transport::HttpRequest put(const QJsonValue &model,const QString &operation="save-site",
                               const QString &station="north"){
        auto r=request("setup",true);
        r.method="PUT";r.path="/api/v1/auxiliary/site-models/draft";
        auto body=base();
        body["operationId"]=operation;body["stationId"]=station;body["model"]=model;
        body["expectedRevisionRowVersion"]=QString::number(s->snapshot.revision.rowVersion);
        body["expectedSetupRowVersion"]=QString::number(s->snapshot.setup.rowVersion);
        r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        return r;
    }
    void publish(){
        s->snapshot.project.status=ProjectStatus::Active;
        s->snapshot.project.activeRevisionId=s->snapshot.revision.revisionId;
        s->snapshot.revision.status=ProjectRevisionStatus::Published;
    }
};
}
class EngineeringHttpApiTest:public QObject {
    Q_OBJECT
private slots:
    void auxiliarySiteRequiresOneProjectBindingAndCurrentAuthorization(){
        SiteHarness h;
        const QStringList read{"equipment.read","project.edit","point.edit"};
        const QStringList edit{"equipment.edit","project.structure.edit"};
        const auto put=h.put(siteModel());
        auto local=binding(read+edit,identity::ScopeType::Station);local.scopeId="north";
        h.s->authorization.bindings={local};
        QCOMPARE(wait(h.api.siteDraft(h.read())).status,403);
        QCOMPARE(wait(h.api.siteSave(put)).status,403);
        h.s->authorization.bindings={binding(read),binding(edit)};
        QCOMPARE(wait(h.api.siteDraft(h.read())).status,200);
        QCOMPARE(wait(h.api.siteSave(put)).status,403);
        h.s->authorization.bindings={binding(read+edit)};
        auto unsafe=put;unsafe.headers.remove("x-csrf-token");
        QCOMPARE(wait(h.api.siteSave(unsafe)).status,403);
        unsafe=put;unsafe.headers["origin"]="https://elsewhere.example";
        QCOMPARE(wait(h.api.siteSave(unsafe)).status,403);
        h.s->revokeBeforeCommit=true;
        QCOMPARE(wait(h.api.siteSave(put)).status,403);
        QCOMPARE(h.s->writes.load(),0);
        h.s->revokeBeforeCommit=false;
        h.s->authorization.bindings={binding(read+edit)};
        QCOMPARE(wait(h.api.siteSave(put)).status,200);
        h.s->revokeOnRead=true;
        const auto revoked=wait(h.api.siteDraft(h.read()));
        QCOMPARE(revoked.status,403);
        QVERIFY(!revoked.body.contains("glbBase64"));
        SiteHarness central("central");
        QCOMPARE(wait(central.api.siteDraft(central.read())).status,403);
        QCOMPARE(wait(central.api.siteSave(central.put(siteModel()))).status,403);
        QCOMPARE(central.s->factories.load(),0);
    }
    void auxiliarySiteChunkedTransferAndScopedReads(){
        SiteHarness h;
        auto site=siteModel();
        QByteArray raw=QByteArray::fromBase64(site.take("glbBase64").toString().toLatin1());
        const auto path=qEnvironmentVariable("POWERCOMMSCADA_TEST_SITE_GLB");
        if(!path.isEmpty()){
            QFile file(path);QVERIFY(file.open(QIODevice::ReadOnly));
            raw=file.readAll();QCOMPARE(raw.size(),100*1024*1024);
        }
        const auto sha=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
        auto upload=h.read("north","upload");upload.method="POST";
        QJsonObject part{{"schemaVersion","1"},{"projectId","project-1"},{"uploadId","site-upload"},
            {"fileId",sha},{"sha256",sha},{"totalBytes",raw.size()}};
        for(qsizetype offset=0;offset<raw.size();offset+=1024*1024){
            const auto piece=raw.mid(offset,1024*1024);
            part["offset"]=offset;part["contentBase64"]=QString::fromLatin1(piece.toBase64());
            upload.body=QJsonDocument(part).toJson(QJsonDocument::Compact);
            if(!offset){
                auto unsafe=upload;unsafe.headers.remove("x-csrf-token");
                QCOMPARE(wait(h.api.siteUpload(unsafe)).status,403);
                const auto permissions=h.s->authorization.bindings;
                h.s->authorization.bindings={binding({"equipment.read","project.edit","point.edit"})};
                QCOMPARE(wait(h.api.siteUpload(upload)).status,403);
                h.s->authorization.bindings=permissions;
                QCOMPARE(wait(h.api.siteUpload(upload)).status,200);
                auto elsewhere=upload;elsewhere.query.replace("north","south");
                QCOMPARE(wait(h.api.siteUpload(elsewhere)).status,403);
            }
            const auto reply=wait(h.api.siteUpload(upload));
            QCOMPARE(reply.status,200);
            QCOMPARE(json(reply)["nextOffset"].toInteger(),offset+piece.size());
            QCOMPARE(json(reply)["complete"].toBool(),offset+piece.size()==raw.size());
        }
        site["bytes"]=raw.size();site["sha256"]=sha;site["uploadId"]="site-upload";
        auto wrong=site;wrong["bytes"]=raw.size()+1;
        QCOMPARE(wait(h.api.siteSave(h.put(wrong,"wrong"))).status,400);
        const auto save=h.put(site);
        QCOMPARE(wait(h.api.siteSave(save)).status,200);
        QVERIFY(json(wait(h.api.siteSave(save)))["replayed"].toBool());
        QVERIFY(!h.s->snapshot.setup.setupJson.contains("uploadId"));
        auto read=h.read();read.query+="&view=manifest";
        const auto response=wait(h.api.siteDraft(read));
        QCOMPARE(response.status,200);QVERIFY(response.body.size()<4096);
        site.remove("uploadId");QCOMPARE(json(response)["model"].toObject(),site);
        auto get=h.read();get.query+="&sha256="+sha;
        QCOMPARE(wait(h.api.siteDraft(get)).status,400);
        auto stale=get;stale.query+="&setupRowVersion=1";
        QCOMPARE(wait(h.api.siteDraft(stale)).status,409);
        get.query+="&setupRowVersion=2";
        auto different=get;different.query.replace("north","south");
        QCOMPARE(wait(h.api.siteDraft(different)).status,404);
        auto other=siteModel("south","south-meter");other.remove("glbBase64");other["sha256"]=sha;other["bytes"]=raw.size();
        QCOMPARE(wait(h.api.siteSave(h.put(other,"other","south"))).status,400);
        if(path.isEmpty()){
            site["zones"]=QJsonArray{QJsonObject{{"name","分区"},{"id","zone"},{"bytes",raw.size()},{"sha256",sha},
                {"far",QJsonObject{{"bytes",raw.size()},{"sha256",sha}}}}};
            QCOMPARE(wait(h.api.siteSave(h.put(site,"reuse"))).status,200);
            QCOMPARE(wait(h.api.siteDraft(get)).status,409);
            get.query.replace("setupRowVersion=2","setupRowVersion=3");
            QCOMPARE(json(wait(h.api.siteDraft(read)))["model"].toObject(),site);
        }
        QCOMPARE(wait(h.api.siteDraft(h.read())).status,409);
        h.publish();get.path="/api/v1/auxiliary/site-models/published";
        h.s->authorization.bindings={binding({"equipment.read","point.read"})};
        const auto binary=wait(h.api.sitePublished(get));
        QCOMPARE(binary.status,200);QCOMPARE(binary.contentType,"model/gltf-binary");
        QCOMPARE(binary.body,raw);
        h.s->revokeOnRead=true;
        const auto revoked=wait(h.api.sitePublished(get));
        QCOMPARE(revoked.status,403);QVERIFY(!revoked.body.startsWith("glTF"));
    }
    void auxiliarySiteRejectsCrossStationAndStaleDraft(){
        SiteHarness h;
        const auto before=h.s->snapshot.setup.setupJson;
        QCOMPARE(wait(h.api.siteDraft(h.read("missing"))).status,409);
        QCOMPARE(wait(h.api.siteSave(h.put(siteModel("south","south-meter")))).status,400);
        QCOMPARE(wait(h.api.siteSave(h.put(siteModel("north","south-meter")))).status,400);
        QCOMPARE(wait(h.api.siteSave(h.put(siteModel("north","unknown")))).status,400);
        auto bad=siteModel();bad["sha256"]=QString(64,u'0');
        QCOMPARE(wait(h.api.siteSave(h.put(bad))).status,400);
        for(const auto *key:{"expectedRevisionRowVersion","expectedSetupRowVersion"}){
            auto request=h.put(siteModel());
            auto body=QJsonDocument::fromJson(request.body).object();
            body[key]="2";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
            QCOMPARE(wait(h.api.siteSave(request)).status,409);
        }
        h.s->snapshot.project.activeRevisionId="another-revision";
        QCOMPARE(wait(h.api.siteDraft(h.read())).status,409);
        QCOMPARE(wait(h.api.siteSave(h.put(siteModel()))).status,409);
        h.publish();
        QCOMPARE(wait(h.api.siteDraft(h.read())).status,409);
        QCOMPARE(wait(h.api.siteSave(h.put(siteModel()))).status,409);
        QCOMPARE(h.s->writes.load(),0);
        QCOMPARE(h.s->snapshot.setup.setupJson,before);
    }
    void auxiliarySitePublishedRequiresActiveRevisionAtReadAndReturn(){
        SiteHarness h;
        const auto site=siteModel();
        QCOMPARE(wait(h.api.siteSave(h.put(site))).status,200);
        const auto request=h.read("north","published");
        h.s->authorization.bindings={binding({"equipment.read"}),binding({"point.read"})};
        QCOMPARE(wait(h.api.sitePublished(request)).status,403);
        h.s->authorization.bindings={binding({"equipment.read","point.read"})};
        QCOMPARE(wait(h.api.sitePublished(request)).status,409);
        h.publish();
        h.s->snapshot.project.status=ProjectStatus::Disabled;
        QCOMPARE(wait(h.api.sitePublished(request)).status,409);
        h.publish();
        h.s->snapshot.project.activeRevisionId="new-revision";
        QCOMPARE(wait(h.api.sitePublished(request)).status,409);
        h.publish();
        const auto active=wait(h.api.sitePublished(request));
        QCOMPARE(active.status,200);
        QCOMPARE(json(active)["model"].toObject(),site);
        h.s->activeRevisionOnRecheck="new-revision";
        const auto stale=wait(h.api.sitePublished(request));
        QCOMPARE(stale.status,409);QVERIFY(!stale.body.contains("glbBase64"));
        h.s->activeRevisionOnRecheck.clear();
        h.s->revokeOnRead=true;
        const auto revoked=wait(h.api.sitePublished(request));
        QCOMPARE(revoked.status,403);QVERIFY(!revoked.body.contains("glbBase64"));
    }
    void auxiliarySiteRoundTripPreservesOtherStationsAndOrdinarySetupIsolation(){
        SiteHarness h;
        const auto north=siteModel(),south=siteModel("south","south-meter");
        const auto before=engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object());
        QVERIFY(json(wait(h.api.siteDraft(h.read())))["model"].isNull());
        const auto save=h.put(north);
        const auto saved=wait(h.api.siteSave(save));
        QCOMPARE(saved.status,200);QVERIFY(!saved.body.contains("glbBase64"));
        QCOMPARE(json(saved)["action"].toString(),QString("save"));
        QCOMPARE(json(saved)["revisionRowVersion"].toString(),QString("2"));
        QCOMPARE(json(saved)["setupRowVersion"].toString(),QString("2"));
        QVERIFY(json(wait(h.api.siteSave(save)))["replayed"].toBool());
        QCOMPARE(wait(h.api.siteSave(h.put(QJsonValue::Null))).status,409);
        QCOMPARE(h.s->writes.load(),1);
        auto operation=h.request();
        operation.path="/api/v1/auxiliary/site-models/operation";
        operation.query="projectId=project-1&operationId=save-site";
        QCOMPARE(wait(h.api.siteOperation(operation)).status,200);
        h.s->operations["save-site"].actorUserId="other";
        QCOMPARE(wait(h.api.siteOperation(operation)).status,403);
        QCOMPARE(wait(h.api.siteSave(h.put(south,"save-south","south"))).status,200);
        const auto general=wait(h.api.setup(h.request()));
        QCOMPARE(general.status,200);
        QVERIFY(!general.body.contains("auxiliarySites")&&!general.body.contains("glbBase64"));
        QCOMPARE(engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()),before);
        auto saveSetup=h.request("setup",true);
        auto body=h.base(),editable=before;
        body["operationId"]="ordinary-save";body["expectedRevisionRowVersion"]="3";body["expectedSetupRowVersion"]="3";
        editable["auxiliarySites"]=QJsonObject{{"schemaVersion",1},{"models",QJsonArray{}}};
        body["setup"]=editable;saveSetup.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(saveSetup)).status,400);
        editable.remove("auxiliarySites");editable["historyRetentionDays"]=100;
        body["setup"]=editable;saveSetup.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(saveSetup)).status,200);
        QCOMPARE(json(wait(h.api.siteDraft(h.read())))["model"].toObject(),north);
        QCOMPARE(json(wait(h.api.siteDraft(h.read("south"))))["model"].toObject(),south);
        QCOMPARE(wait(h.api.siteSave(h.put(QJsonValue::Null,"remove-north"))).status,200);
        QVERIFY(json(wait(h.api.siteDraft(h.read())))["model"].isNull());
        QCOMPARE(json(wait(h.api.siteDraft(h.read("south"))))["model"].toObject(),south);
        QCOMPARE(wait(h.api.siteSave(h.put(QJsonValue::Null,"remove-south","south"))).status,200);
        QVERIFY(!h.s->snapshot.setup.setupJson.contains("auxiliarySites"));
    }
    void historyRetentionPeriodUsesEngineeringSaveAndAuthorization() {
        Harness h;auto setup=engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object());
        auto request=h.request("setup",true);auto body=h.base();body["operationId"]="history-period";
        for(const auto value:{QJsonValue(0),QJsonValue(36501),QJsonValue(1.5),QJsonValue("365")}){
            setup["historyRetentionDays"]=value;body["setup"]=setup;request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
            QCOMPARE(wait(h.api.save(request)).status,400);QCOMPARE(h.s->writes.load(),0);
        }
        setup["historyRetentionDays"]=365;body["setup"]=setup;request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto missingCsrf=request;missingCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.save(missingCsrf)).status,403);QCOMPARE(h.s->writes.load(),0);
        QCOMPARE(wait(h.api.save(request)).status,200);QCOMPARE(h.s->writes.load(),1);
        QCOMPARE(json(wait(h.api.setup(h.request())))["setup"].toObject()["historyRetentionDays"],QJsonValue(365));
        QCOMPARE(wait(h.api.save(request)).status,200);QCOMPARE(h.s->writes.load(),1);
    }
    void stationInitializationValidatesAndPersistsOnlyThreeFields() {
        Harness h;auto request=h.request("initialize",true);
        QJsonObject station{{"name","Station"},{"voltageLevel","110"},{"city","Hangzhou"}};
        QJsonObject body{{"schemaVersion","1"},{"projectId","project-1"},{"revisionId","draft-1"},{"operationId","station-init"},{"expectedProjectRowVersion","1"},{"name","Station"},{"scheme","auxiliary"},{"stationInfo",station}};
        auto bad=station;bad["city"]="";body["stationInfo"]=bad;request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.initialize(request)).status,400);QCOMPARE(h.s->writes.load(),0);
        bad=station;bad["address"]="unwanted";body["stationInfo"]=bad;request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.initialize(request)).status,400);QCOMPARE(h.s->writes.load(),0);
        body["stationInfo"]=station;request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.initialize(request)).status,200);QCOMPARE(h.s->writes.load(),1);
        QCOMPARE(wait(h.api.initialize(request)).status,200);QCOMPARE(h.s->writes.load(),1);
        QCOMPARE(json(wait(h.api.setup(h.request())))["setup"].toObject()["stationInfo"].toObject(),station);
    }
    void locationStageRequiresAuxiliaryStationAndExistingEngineeringGrant() {
        Harness h({}, {}, "auxiliary");auto request=h.planRequest();auto body=h.base();body["stage"]="locations";
        request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.plan(request)).status,400);
        body["stationId"]="unknown-station";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto response=wait(h.api.plan(request));QCOMPARE(response.status,200);auto report=json(response);
        QCOMPARE(report["generationKind"].toString(),QString("auxiliary_locations"));QVERIFY(!report["ready"].toBool());QCOMPARE(h.s->writes.load(),0);
        auto generate=h.generateRequest(report);auto generateBody=QJsonDocument::fromJson(generate.body).object();generateBody["stage"]="locations";generateBody["stationId"]="unknown-station";generate.body=QJsonDocument(generateBody).toJson(QJsonDocument::Compact);
        QVERIFY(wait(h.api.generate(generate)).status>=400);QCOMPARE(h.s->writes.load(),0);
        body["detail"]="automatic";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.plan(request)).status,400);body.remove("detail");
        for(const auto &selection:QJsonArray{QJsonArray{},QJsonArray{QJsonObject{{"fileId","pdf-1"},{"page",0}}},QJsonArray{QJsonObject{{"fileId","pdf-1"},{"page",1.5}}},QJsonArray{QJsonObject{{"fileId","pdf-1"},{"page",1}},QJsonObject{{"fileId","pdf-1"},{"page",1}}}}){
            body["locationPages"]=selection;request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.plan(request)).status,400);
        }
        body["locationPages"]=QJsonArray{QJsonObject{{"fileId","pdf-1"},{"page",1}}};request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.plan(request)).status,200);body.remove("locationPages");
        request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        h.s->authorization.bindings={binding({"project.read","point.read","equipment.read"})};QCOMPARE(wait(h.api.plan(request)).status,403);
        QCOMPARE(h.s->writes.load(),0);
        Harness central({}, {}, "central");auto foreign=central.planRequest();foreign.body=request.body;QVERIFY(wait(central.api.plan(foreign)).status>=400);QCOMPARE(central.s->writes.load(),0);
    }

 void auxiliaryEngineeringDoesNotDependOnGraphicalEditPermission(){
    Harness h({}, {}, "auxiliary");
    for(auto &grant:h.s->authorization.bindings)grant.permissions.remove("screen.edit");
    const auto response=wait(h.api.plan(h.planRequest()));QCOMPARE(response.status,200);
    QVERIFY(json(response)["ready"].toBool());
    QCOMPARE(json(response)["screenCount"].toInt(),0);
    const auto plan=json(response);
    QCOMPARE(wait(h.api.generate(h.generateRequest(plan))).status,200);
    QCOMPARE(h.s->writes.load(),1);
    Harness central({}, {}, "central");
    for(auto &grant:central.s->authorization.bindings)grant.permissions.remove("screen.edit");
    QCOMPARE(wait(central.api.plan(central.planRequest())).status,403);
 }
 void forwardBackupEndpointsEnforceScopeAndBindImport(){
    Harness h({}, {}, "forward");const auto now=QDateTime::currentDateTimeUtc();
    h.s->authorization.bindings={binding(permissions()+QStringList{"forwarding.read","forwarding.edit"})};
    auto &target=h.s->snapshot;target.project.createdAtUtc=target.project.updatedAtUtc=now;target.revision.createdAtUtc=target.revision.updatedAtUtc=now;
    target.setup.setupJson=QJsonDocument(emptyEngineeringSetup(u"project-1",u"forward")).toJson(QJsonDocument::Compact);
    ForwardBackupInventory source;source.project=target.project;source.revision=target.revision;source.setup=target.setup;
    Channel channel;channel.projectId="project-1";channel.revisionId="draft-1";channel.channelId="channel-1";channel.nodeId="node-1";channel.protocolId="iec104";channel.createdAtUtc=channel.updatedAtUtc=now;source.channels.append(channel);
    LogicalPoint point;point.projectId="project-1";point.revisionId="draft-1";point.pointId="point-1";point.name="point";point.iec104Inputs.append({"binding-1","channel-1",1,1,true});point.createdAtUtc=point.updatedAtUtc=now;source.points.append(point);
    h.s->backup=source;QList<identity::audit::AuditEvent> events;
    app::EngineeringHttpApi api(h.auth,{{"https://scada.example"}},[&]{return std::make_unique<Backend>(h.s);},[](QStringView){return QStringList{"node-1"};},{},{},"forward",[&](auto event){events.append(std::move(event));return true;});
    auto exported=wait(api.forwardBackup(h.request("forward-backup")));QCOMPARE(exported.status,200);QCOMPARE(exported.contentType,QByteArray("application/zip"));QCOMPARE(events.size(),1);
    auto preview=h.request("forward-backup/preview",true);QJsonObject body{{"schemaVersion","1"},{"projectId","project-1"},{"revisionId","draft-1"},{"zipBase64",QString::fromLatin1(exported.body.toBase64())}};
    preview.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
    auto deniedRequest=preview;deniedRequest.headers.remove("x-csrf-token");QCOMPARE(wait(api.forwardBackupPreview(deniedRequest)).status,403);
    const auto shown=wait(api.forwardBackupPreview(preview));QCOMPARE(shown.status,200);const auto data=json(shown);QCOMPARE(data["channelCount"].toInt(),1);QCOMPARE(data["pointCount"].toInt(),1);QCOMPARE(data["sourceNodes"].toArray().first().toString(),QString("node-1"));
    auto ungenerated=source;ungenerated.channels.clear();ungenerated.points.clear();auto ungeneratedSetup=QJsonDocument::fromJson(initial()->snapshot.setup.setupJson).object();ungeneratedSetup["scheme"]="forward";
    auto ungeneratedSources=ungeneratedSetup["sources"].toArray();auto ungeneratedSource=ungeneratedSources.first().toObject();ungeneratedSource["nodeId"]="";ungeneratedSources[0]=ungeneratedSource;ungeneratedSetup["sources"]=ungeneratedSources;
    ungenerated.setup.setupJson=QJsonDocument(ungeneratedSetup).toJson(QJsonDocument::Compact);h.s->backup=ungenerated;const auto ungeneratedZip=wait(api.forwardBackup(h.request("forward-backup")));QCOMPARE(ungeneratedZip.status,200);
    auto unresolvedBody=body;unresolvedBody["zipBase64"]=QString::fromLatin1(ungeneratedZip.body.toBase64());auto unresolvedRequest=preview;unresolvedRequest.body=QJsonDocument(unresolvedBody).toJson(QJsonDocument::Compact);
    const auto unresolvedResponse=wait(api.forwardBackupPreview(unresolvedRequest));QCOMPARE(unresolvedResponse.status,200);const auto unresolved=json(unresolvedResponse);const auto unresolvedKey=forwardImportUnresolvedNodeKey(u"channel-1");
    QVERIFY(unresolved["sourceNodes"].toArray().contains(unresolvedKey));QVERIFY(unresolved["sourceNodeLabels"].toObject()[unresolvedKey].toString().contains("Collection"));h.s->backup=source;
    auto corrupt=body;corrupt["zipBase64"]=QString::fromLatin1(QByteArray("bad").toBase64());preview.body=QJsonDocument(corrupt).toJson(QJsonDocument::Compact);QCOMPARE(wait(api.forwardBackupPreview(preview)).status,422);
    body["operationId"]="import-1";body["expectedProjectRowVersion"]=data["projectRowVersion"];body["expectedRevisionRowVersion"]=data["revisionRowVersion"];body["expectedSetupRowVersion"]=data["setupRowVersion"];body["zipSha256"]=data["zipSha256"];body["nodeMap"]=QJsonObject{{"node-1","other"}};
    auto import=h.request("forward-backup/import",true);import.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(api.forwardBackupImport(import)).status,400);QCOMPARE(h.s->writes.load(),0);
    body["nodeMap"]=QJsonObject{{"node-1","node-1"}};import.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto committed=wait(api.forwardBackupImport(import));QCOMPARE(committed.status,200);QCOMPARE(json(committed)["action"].toString(),QString("forwardImport"));QCOMPARE(h.s->writes.load(),1);
    auto lookup=h.request("operation");lookup.query="projectId=project-1&operationId=import-1";QCOMPARE(wait(api.operation(lookup)).status,200);
    h.s->authorization.bindings={binding(permissions())};QCOMPARE(wait(api.forwardBackup(h.request("forward-backup"))).status,403);QCOMPARE(wait(api.operation(lookup)).status,403);
    api.stop();
 }
 void terminalRepositoryIsUnavailableWithoutAnImplementation(){
    auto state=initial();Backend backend(state);EngineeringWriteContext context;
    const EngineeringGenerationBinding binding{"project-1","draft-1","generate-1","user-1","session-1",QByteArray(64,'a'),QByteArray(32,'e'),1,1};
    const auto registration=backend.registerGeneration(binding,QByteArray("proof"),context);
    const auto lookup=backend.generationOperation(binding,context);
    const auto seal=backend.sealGeneration(binding,QByteArray("proof"),context);
    QVERIFY(!registration);QVERIFY(!lookup);QVERIFY(!seal);
    QCOMPARE(registration.error().code,persistence::DbErrorCode::Unavailable);
    QCOMPARE(lookup.error().diagnosticCode,QStringLiteral("ENGINEERING_TERMINAL_UNAVAILABLE"));
    QCOMPARE(seal.error().code,persistence::DbErrorCode::Unavailable);
    QCOMPARE(state->writes.load(),0);
 }
 void rejectedQueueRecordsSafeRequestAndCapacity(){
    Harness h;QSemaphore entered,release;QVector<identity::audit::AuditEvent> events;
    app::EngineeringHttpApi api(h.auth,{{"https://scada.example"}},[&]{
        entered.release();release.tryAcquire(1,5000);return std::make_unique<Backend>(h.s);
    },{}, {}, {}, {},[&](identity::audit::AuditEvent event){events.push_back(std::move(event));return true;});
    auto first=api.setup(h.request());QVERIFY(entered.tryAcquire(1,5000));
    auto request=h.request();request.requestId="busy-request";request.peerAddress="192.0.2.1";
    auto rejected=wait(api.setup(request));release.release();
    QCOMPARE(rejected.status,503);QCOMPARE(events.size(),1);
    QCOMPARE(events[0].context.requestId,QString("busy-request"));
    QCOMPARE(events[0].context.reasonCode,QString("TASK_POOL_CAPACITY"));
    QCOMPARE(events[0].details["capacity"].toInt(),1);QCOMPARE(events[0].details["inFlight"].toInt(),1);
    QVERIFY(events[0].projectId.isEmpty());QVERIFY(!events[0].context.sourceId.contains("192.0.2.1"));
    QCOMPARE(wait(first).status,200);api.stop();
 }

    void publishedPagesHaveAnIndependentBoundedSlot() {
        Harness h;
        h.s->snapshot.project.activeRevisionId="draft-1";
        h.s->snapshot.revision.status=ProjectRevisionStatus::Published;
        QSemaphore entered, release;
        QVector<identity::audit::AuditEvent> events;
        app::EngineeringHttpApi api(h.auth,{{"https://scada.example"}},[&]{
            entered.release();
            release.tryAcquire(1,5000);
            return std::make_unique<Backend>(h.s);
        },{}, {}, {}, {},[&](identity::audit::AuditEvent event){
            events.push_back(std::move(event));
            return true;
        });

        const auto pageRequest=h.request("published/page");
        auto setup=api.setup(h.request());
        QVERIFY(entered.tryAcquire(1,5000));
        auto page=api.publishedPage(pageRequest);
        QVERIFY(entered.tryAcquire(1,5000));
        QCOMPARE(api.inFlight(),2);
        QCOMPARE(wait(api.publishedPage(pageRequest)).status,503);
        QCOMPARE(wait(api.setup(h.request())).status,503);
        QCOMPARE(api.rejectedCount(),2u);
        QCOMPARE(events.size(),2);
        QCOMPARE(events[0].details["poolId"].toString(),QString("engineering-published-page"));
        QCOMPARE(events[1].details["poolId"].toString(),QString("engineering"));
        for(const auto &event:events){
            QCOMPARE(event.context.reasonCode,QString("TASK_POOL_CAPACITY"));
            QCOMPARE(event.details["capacity"].toInt(),1);
            QCOMPARE(event.details["inFlight"].toInt(),1);
        }

        release.release(2);
        QCOMPARE(wait(page).status,200);
        QCOMPARE(wait(setup).status,200);
        QCOMPARE(api.inFlight(),0);
        api.stop();
        QCOMPARE(wait(api.publishedPage(pageRequest)).status,503);
        QCOMPARE(events.last().context.reasonCode,QString("TASK_POOL_STOPPING"));
        api.resume();
        release.release();
        QCOMPARE(wait(api.publishedPage(pageRequest)).status,200);
        QCOMPARE(h.s->pageReads.load(),2);
        QCOMPARE(h.s->writes.load(),0);
        QVERIFY(!h.s->wrongThread);
    }

    void stateDefaultsPagesAreBoundedFilteredVersionedAndReadOnly() {
        Harness h({}, {}, "forward");auto input=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();input["scheme"]="forward";
        auto sources=input["sources"].toArray();auto source=sources.first().toObject();auto file=source["files"].toArray().first().toObject();
        QByteArray csv="sourcePointId,name,type,ioa,typeId\n";
        for(int i=1;i<=10000;++i)csv+=QString("p%1,装置%1%_!故障,single_point,%1,1\n").arg(i).toUtf8();
        file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());source["files"]=QJsonArray{file};input["sources"]=QJsonArray{source};
        h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        const auto generated=planEngineeringSetup(h.s->snapshot,{"node-1"});QVERIFY2(generated.ready,qPrintable(QString::fromUtf8(QJsonDocument(generated.report).toJson())));
        h.s->snapshot.points=generated.projection.points;h.s->snapshot.channels=generated.projection.channels;h.s->snapshot.screens=generated.projection.screens;
        h.s->snapshot.directory={"project-1","draft-1",1,equipment::encodeEquipmentDirectory(generated.projection.directory)};
        input["generated"]=generated.projection.generated;h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        for(auto &point:h.s->snapshot.points)point.stateSemantics.reset();
        h.s->snapshot.points[0].stateSemantics=SinglePointStateSemantics{QStringLiteral("人工0"),QStringLiteral("人工1")};
        auto request=h.request("state-defaults/page",true);auto body=h.base();body["page"]=1;body["limit"]=50;body["channelId"]="";body["category"]="";body["text"]="";body["expectedPreviewSha256"]="";
        auto send=[&]{request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);return wait(h.api.stateDefaultsPage(request));};
        auto response=send();QCOMPARE(response.status,200);auto result=json(response);QCOMPARE(result["totalCount"],9999);QCOMPARE(result["totalPages"],200);QCOMPARE(result["rows"].toArray().size(),50);QCOMPARE(result["pageNumber"],1);
        QVERIFY(!response.body.contains("contentBase64"));QVERIFY(!response.body.contains("planToken"));const auto digest=result["previewSha256"];
        body["expectedPreviewSha256"]=digest;body["page"]="last";response=send();QCOMPARE(response.status,200);result=json(response);QCOMPARE(result["pageNumber"],200);QCOMPARE(result["rows"].toArray().size(),49);
        body["page"]=37;response=send();QCOMPARE(response.status,200);QCOMPARE(json(response)["pageNumber"],37);
        body["page"]=1;body["category"]="alarm";response=send();QCOMPARE(response.status,200);QCOMPARE(json(response)["totalCount"],0);QCOMPARE(json(response)["totalPages"],1);
        body["category"]="fault";body["channelId"]="channel-1";body["text"]=h.s->snapshot.points[1].name;response=send();QCOMPARE(response.status,200);QCOMPARE(json(response)["totalCount"],1);
        body["text"]="%_!";body["limit"]=100;response=send();QCOMPARE(response.status,200);QCOMPARE(json(response)["totalCount"],9999);QCOMPARE(json(response)["rows"].toArray().size(),100);
        body["expectedPreviewSha256"]=QString(64,'0');QCOMPARE(send().status,409);body["expectedPreviewSha256"]=digest;
        body["expectedRevisionRowVersion"]="2";QCOMPARE(send().status,409);body["expectedRevisionRowVersion"]="1";
        body["limit"]=101;QCOMPARE(send().status,400);body["limit"]=50;body["channelId"]="other-channel";QCOMPARE(send().status,400);
        QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshot.revision.rowVersion,quint64(1));
    }
    void stateDefaultsPagePreservesCsrfSameGrantAndFinalRevocation() {
        Harness h;auto request=h.request("state-defaults/page",true);auto body=h.base();body["page"]=1;body["limit"]=50;body["channelId"]="";body["category"]="";body["text"]="";body["expectedPreviewSha256"]="";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto noCsrf=request;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.stateDefaultsPage(noCsrf)).status,403);
        auto permissionsWithoutPoint=permissions();permissionsWithoutPoint.removeAll("point.edit");h.s->authorization.bindings={binding(permissionsWithoutPoint),binding({"point.edit"})};QCOMPARE(wait(h.api.stateDefaultsPage(request)).status,403);
        h.s->authorization.bindings={binding(permissions())};h.s->revokeOnRead=true;const auto response=wait(h.api.stateDefaultsPage(request));QCOMPARE(response.status,403);QVERIFY(!response.body.contains("rows"));QCOMPARE(h.s->writes.load(),0);
    }
    void auxiliaryStructurePreviewIncludesActualUncheckedPointsWithoutWrites(){
        Harness h({}, {}, "auxiliary");const auto collection=planEngineeringSetup(h.s->snapshot,{"node-1"});QVERIFY(collection.ready);
        auto input=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        const auto structure=planAuxiliaryStructure(h.s->snapshot,{});QVERIFY(structure.ready);input["generated"]=structure.projection.generated;h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);h.s->snapshot.directory={"project-1","draft-1",1,equipment::encodeEquipmentDirectory(structure.projection.directory)};h.s->snapshot.screens=structure.projection.screens;h.s->snapshot.channels=collection.projection.channels;
        auto point=collection.projection.points.first();point.name=QStringLiteral("开关故障");point.type=LogicalPointType::SinglePoint;point.unit="";point.iec104Inputs[0].typeId=1;point.stateSemantics.reset();h.s->snapshot.points={point};
        auto request=h.request("state-defaults/page",true);auto body=h.base();body["page"]=1;body["limit"]=50;body["channelId"]="channel-1";body["category"]="fault";body["text"]=QStringLiteral("开关故障");body["expectedPreviewSha256"]="";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto response=wait(h.api.stateDefaultsPage(request));QCOMPARE(response.status,200);QCOMPARE(json(response)["totalCount"],1);QCOMPARE(json(response)["rows"].toArray()[0].toObject()["candidate"].toObject()["stateDefaultCandidate"].toObject()["trueText"],QStringLiteral("故障"));
        h.s->snapshot.points[0].stateSemantics=SinglePointStateSemantics{QStringLiteral("人工0"),QStringLiteral("人工1")};response=wait(h.api.stateDefaultsPage(request));QCOMPARE(response.status,200);QCOMPARE(json(response)["totalCount"],0);QCOMPARE(h.s->writes.load(),0);
    }
    void auxiliaryPointFileCheckUsesSharedAcquisitionParserWithoutWriting() {
        Harness h({}, {}, "auxiliary");auto request=h.request("check-point-file",true);
        QFile input(QFINDTESTDATA("../fixtures/pointtables/automatic-two-sheets.xlsx"));QVERIFY(input.open(QIODevice::ReadOnly));const auto raw=input.readAll();
        auto file=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["sources"].toArray().first().toObject()["files"].toArray().first().toObject();
        file["name"]="multi.xlsx";file["format"]="xlsx";file["contentBase64"]=QString::fromLatin1(raw.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());file["sheetName"]="";file["autoRecognize"]=true;
        auto send=[&]{request.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"channelId","channel-1"},{"file",file}}).toJson(QJsonDocument::Compact);return wait(h.api.checkPointFile(request));};
        auto response=send();QCOMPARE(response.status,200);QVERIFY2(json(response)["valid"].toBool(),qPrintable(QString::fromUtf8(response.body)));QCOMPARE(json(response)["files"].toArray().size(),2);QVERIFY(json(response)["warnings"].isArray());QCOMPARE(json(response)["warnings"].toArray().first().toObject()["code"],"SHEET_SKIPPED");QCOMPARE(json(response)["generationEligible"],false);
        file["autoRecognize"]=false;response=send();QCOMPARE(response.status,200);QVERIFY(!json(response)["valid"].toBool());QCOMPARE(json(response)["issues"].toArray().first().toObject()["code"],"SHEET_REQUIRED");
        QCOMPARE(h.s->factories.load(),0);QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshotReads.load(),0);
    }
    void acquisitionFileChecksMatchLocalImporterAcrossBusinesses_data() {
        QTest::addColumn<QJsonObject>("file");QTest::addColumn<bool>("valid");
        auto add=[](const char *name,const QByteArray &raw,QString format,bool valid,QJsonObject options={}) {
            QJsonObject file{{"fileId","test-file"},{"name","table."+format},{"format",format},
                {"contentBase64",QString::fromLatin1(raw.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},
                {"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}},{"autoRecognize",true},{"ioaStart",1}};
            for(auto i=options.begin();i!=options.end();++i)file[i.key()]=i.value();
            QTest::newRow(name)<<file<<valid;
        };
        add("csv", "name,typeId,unit\nSwitch,1,\nVoltage,13,V\n", "csv",true);
        add("point-number-gap",QStringLiteral("点号,sourcePointId,name,typeId\n7,p7,First,1\n9,p9,Second,1\n").toUtf8(),"csv",false);
        add("ordinal-gap-manual-address",QStringLiteral("序号,sourcePointId,name,ioa,typeId\n7,p7,First,107,1\n9,p9,Second,109,1\n").toUtf8(),"csv",false,{{"autoRecognize",false}});
        add("fixed-point-number",QStringLiteral("点号,sourcePointId,name,ioa,typeId\n7,p7,First,107,1\n8,p8,Second,109,1\n").toUtf8(),"csv",true);
        add("zero-based-point-number",QStringLiteral("序号,点号,sourcePointId,name,typeId\n0,0,p0,First,1\n1,1,p1,Second,1\n").toUtf8(),"csv",true);
        add("zero-based-gap",QStringLiteral("点号,sourcePointId,name,typeId\n0,p0,First,1\n2,p2,Second,1\n").toUtf8(),"csv",false);
        const QJsonObject review{{"sheetName",""},{"ruleVersion",pointNameRuleVersion()},{"units",QJsonArray{QJsonObject{{"signalId","temperature"},{"unit","℃"}}}},{"address",QJsonObject{{"mode","column"},{"column",0},{"offset",16385}}}};
        add("batch-reviewed",QStringLiteral("RTU地址,描述,typeId\n0,气室1:温度,13\n3,气室2:温度,13\n").toUtf8(),"csv",true,{{"sheetReviews",QJsonArray{review}}});
        add("batch-review-duplicate-address",QStringLiteral("RTU地址,描述,typeId\n0,气室1:温度,13\n0,气室2:温度,13\n").toUtf8(),"csv",false,{{"sheetReviews",QJsonArray{review}}});
        add("tsv", "name\ttypeId\nSwitch\t1\n", "tsv",true);
        add("txt", "name,typeId\nSwitch,1\n", "txt",true);
        add("manual-mapping", "key,label,address,ti\np1,Switch,41,1\n", "csv",true,
            {{"autoRecognize",false},{"mapping",QJsonObject{{"sourcePointId",0},{"name",1},{"ioa",2},{"typeId",3}}}});
        add("range", "ignored,ignored\nname,typeId\nFirst,1\nSecond,1\nInvalid,no\n", "csv",true,{{"headerRow",2},{"dataEndRow",4},{"ioaStart",100}});
        add("duplicate-address", "sourcePointId,name,ioa,typeId\np1,First,1,1\np2,Second,1,1\n", "csv",false);
        add("invalid-tail", "name,typeId\nFirst,1\nSecond,invalid\n", "csv",false);
        add("broken-workbook", "not an XLSX workbook", "xlsx",false);
        for(const auto &[fixture,valid]:QList<QPair<QString,bool>>{
                {"automatic-two-sheets.xlsx",true},{"device-channel-format.xlsx",true},
                {"basic-point-number-headers.xlsx",false},{"basic-point-number-continuous.xlsx",true},{"basic-point-number-zero.xlsx",true},
                {"basic-no-ordinal-headers.xlsx",true},{"basic-name-only.xlsx",true},
                {"device-channel-unsupported-formula.xlsx",false},
                {"automatic-multisheet-10000.xlsx",true},{"automatic-multisheet-10001.xlsx",false}}){
            QFile input(QFINDTESTDATA(qPrintable("../fixtures/pointtables/"+fixture)));QVERIFY(input.open(QIODevice::ReadOnly));
            add(qPrintable(fixture),input.readAll(),"xlsx",valid);
        }
        const auto yuren=qEnvironmentVariable("POWERCOMM_YUREN_SAMPLE_XLSX");
        if(!yuren.isEmpty()){QFile input(yuren);QVERIFY(input.open(QIODevice::ReadOnly));add("real-yuren",input.readAll(),"xlsx",false);}
    }
    void acquisitionFileChecksMatchLocalImporterAcrossBusinesses() {
        QFETCH(QJsonObject,file);QFETCH(bool,valid);
        integration::forward_::LocalForwardPointImportRequest local;
        local.file=file;local.channelId="channel-1";local.configuration={{"schemaVersion",1},
            {"channels",QJsonArray{QJsonObject{{"id",local.channelId},{"protocol","iec104"}}}},
            {"points",QJsonArray{}},{"destinations",QJsonArray{}},{"mappings",QJsonArray{}}};
        const auto imported=integration::forward_::importLocalForwardPoints(local);
        QVERIFY2(imported.ok()==valid,qPrintable(imported.code+":"+imported.message));
        QVERIFY(!imported.check.isEmpty());
        for(const QString business:{"forward","auxiliary","central"}) {
            Harness h({}, {},business);auto request=h.request("check-point-file",true);
            request.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"channelId",local.channelId},{"file",file}}).toJson(QJsonDocument::Compact);
            const auto response=wait(h.api.checkPointFile(request));QCOMPARE(response.status,200);
            auto report=json(response);QCOMPARE(report.take("projectId"),QJsonValue("project-1"));QCOMPARE(report,imported.check);
            QCOMPARE(h.s->factories.load(),0);QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshotReads.load(),0);
            // A valid file uses the same row rules when generating an actual
            // collection project; business layout is not part of file checking.
            auto setup=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();setup["scheme"]=business;
            auto sources=setup["sources"].toArray();auto source=sources[0].toObject();source["files"]=QJsonArray{file};sources[0]=source;setup["sources"]=sources;
            h.s->snapshot.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);
            const auto plan=planEngineeringSetup(h.s->snapshot,{"node-1"},EngineeringPlanDetail::Generation);
            QVERIFY2(plan.ready==valid,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
            if(valid)QCOMPARE(plan.projection.points.size(),imported.count);
        }
    }
    void centralCanCheckPointFileWithoutWritingTheDraft() {
        Harness h({}, {}, "central");auto r=h.request("check-point-file",true);
        const auto file=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["sources"].toArray().first().toObject()["files"].toArray().first();
        r.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"channelId","channel-1"},{"file",file}}).toJson(QJsonDocument::Compact);
        const auto response=wait(h.api.checkPointFile(r));QCOMPARE(response.status,200);QVERIFY(json(response)["valid"].toBool());
        QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshotReads.load(),0);
    }
    void centralPointFileCheckLimitsTotalRowsAcrossAutomaticSheets() {
        Harness h({}, {}, "central");auto request=h.request("check-point-file",true);
        auto file=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["sources"].toArray().first().toObject()["files"].toArray().first().toObject();
        file["name"]="multi.xlsx";file["format"]="xlsx";file["sheetName"]="";file["autoRecognize"]=true;file["ioaStart"]=1;
        for(const int count:{10000,10001}) {
            QFile input(QFINDTESTDATA(count==10000?"../fixtures/pointtables/automatic-multisheet-10000.xlsx":"../fixtures/pointtables/automatic-multisheet-10001.xlsx"));
            QVERIFY(input.open(QIODevice::ReadOnly));const auto raw=input.readAll();
            file["contentBase64"]=QString::fromLatin1(raw.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
            request.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"channelId","channel-1"},{"file",file}}).toJson(QJsonDocument::Compact);
            QElapsedTimer timer;timer.start();
            const auto response=wait(h.api.checkPointFile(request));QCOMPARE(response.status,200);
            qInfo().nospace()<<"pointFileRows="<<count<<" elapsedMs="<<timer.elapsed()<<" responseSha="<<QCryptographicHash::hash(response.body,QCryptographicHash::Sha256).toHex();
            const auto result=json(response);QVERIFY2(result["valid"].toBool()==(count==10000),qPrintable(QString::fromUtf8(response.body)));
            if(count==10001){bool rowLimit=false;for(const auto &v:result["issues"].toArray())rowLimit|=v.toObject()["code"]=="ROW_LIMIT_EXCEEDED";QVERIFY(rowLimit);}
        }
        QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshotReads.load(),0);QCOMPARE(h.s->inputReads.load(),0);
    }
    void pointFileCheckUsesFullParserWithoutSavingOrReadingTheDraft() {
        Harness h;auto r=h.request("check-point-file",true);
        auto file=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["sources"].toArray().first().toObject()["files"].toArray().first().toObject();
        file["ioaStart"]=1;file["autoRecognize"]=true;
        auto send=[&]{r.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"channelId","channel-1"},{"file",file}}).toJson(QJsonDocument::Compact);return wait(h.api.checkPointFile(r));};
        auto response=send();QCOMPARE(response.status,200);QVERIFY(json(response)["valid"].toBool());
        QCOMPARE(json(response)["generationEligible"],false);QCOMPARE(json(response)["sha256"],file["sha256"]);
        QVERIFY(!json(response).contains("planToken"));QVERIFY(!json(response).contains("candidates"));
        QByteArray late="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,category\n";
        for(int i=1;i<=30;++i)late+=QString("p%1,Point%1,%2,%1,13,degC,env,environment\n").arg(i).arg(i<25?"analog":"invalid").toUtf8();
        file["contentBase64"]=QString::fromLatin1(late.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(late,QCryptographicHash::Sha256).toHex());
        response=send();QCOMPARE(response.status,200);QVERIFY(!json(response)["valid"].toBool());
        QVERIFY(json(response)["issueCount"].toInt()>0);bool tail=false;for(const auto &v:json(response)["issues"].toArray())tail|=v.toObject()["row"].toInt()>=26;QVERIFY(tail);
        const auto invalid=QByteArray("not an XLSX workbook");file["format"]="xlsx";file["name"]="broken.xlsx";file["contentBase64"]=QString::fromLatin1(invalid.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(invalid,QCryptographicHash::Sha256).toHex());
        response=send();QCOMPARE(response.status,200);QVERIFY(!json(response)["valid"].toBool());
        QByteArray large="sourcePointId,name,type,ioa,typeId\n";for(int i=1;i<=10001;++i)large+=QString("p%1,Point%1,single_point,%1,1\n").arg(i).toUtf8();
        file["format"]="csv";file["name"]="large.csv";file["contentBase64"]=QString::fromLatin1(large.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(large,QCryptographicHash::Sha256).toHex());
        response=send();QCOMPARE(response.status,200);QVERIFY(!json(response)["valid"].toBool());bool rowLimit=false;for(const auto &v:json(response)["issues"].toArray())rowLimit|=v.toObject()["code"]=="ROW_LIMIT_EXCEEDED";QVERIFY(rowLimit);
        file["sha256"]=QString(64,'0');QCOMPARE(send().status,422);
        QCOMPARE(h.s->factories.load(),0);QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshotReads.load(),0);QCOMPARE(h.s->inputReads.load(),0);
    }
    void pointFileCheckRequiresSameGrantCsrfAndFinalAuthorization() {
        Harness h;auto r=h.request("check-point-file",true);
        const auto file=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["sources"].toArray().first().toObject()["files"].toArray().first();
        r.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"channelId","channel-1"},{"file",file}}).toJson(QJsonDocument::Compact);
        auto noCsrf=r;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.checkPointFile(noCsrf)).status,403);
        h.s->authorization.bindings={binding({"project.read","project.edit"}),binding({"project.import","project.structure.edit","channel.edit","point.edit","point.read","equipment.read","equipment.edit","screen.edit"})};
        QCOMPARE(wait(h.api.checkPointFile(r)).status,403);
        h.s->authorization.bindings={binding(permissions())};h.s->authReads=0;h.s->revokeOnSecondAuthorization=true;
        const auto response=wait(h.api.checkPointFile(r));QCOMPARE(response.status,403);QVERIFY(!json(response).contains("fileId"));QCOMPARE(h.s->writes.load(),0);
    }
    void stagingRoutesEnforceOwnerCasPagingAndFinalAuthorization() {
        Harness h;auto request=h.request("staging/start",true);request.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"inspectionId","inspect-1"},{"taskId","stage-1"}}).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.startStaging(request)).status,200);
        auto step=h.request("staging/step",true);step.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"taskId","stage-1"},{"expectedTaskRowVersion","1"}}).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.stepStaging(step)).status,200);QCOMPARE(wait(h.api.stepStaging(step)).status,409);
        auto read=h.request("staging");read.query="projectId=project-1&taskId=stage-1";QCOMPARE(wait(h.api.staging(read)).status,200);
        h.s->stagingTasks["stage-1"].actorUserId="another-user";QCOMPARE(wait(h.api.staging(read)).status,403);h.s->stagingTasks["stage-1"].actorUserId="user-1";
        auto page=h.request("staging/page");page.query="projectId=project-1&taskId=stage-1&expectedTaskRowVersion=2&limit=50";QCOMPARE(wait(h.api.stagingPage(page)).status,200);
        for(const auto &extra:{"&afterRow=2147483648","&limit=101","&text=x&text=y"}){auto bad=page;bad.query+=extra;QCOMPARE(wait(h.api.stagingPage(bad)).status,400);}
        auto actions=permissions();actions.removeAll("project.import");h.s->authorization.bindings={binding(actions),binding({"project.import"})};QCOMPARE(wait(h.api.stagingPage(page)).status,403);
        h.s->authorization.bindings={binding(permissions())};h.s->revokeOnRead=true;const auto revoked=wait(h.api.stagingPage(page));QCOMPARE(revoked.status,403);QVERIFY(!revoked.body.contains("counts"));
    }

    void reviewRoutesRequireSameBindingOwnerCsrfAndCurrentTaskVersion() {
        Harness h;auto start=h.request("staging/start",true);start.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"inspectionId","inspect-1"},{"taskId","stage-1"}}).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.startStaging(start)).status,200);h.s->stagingTasks["stage-1"].state="completed";
        auto owners=h.request("staging/owners");owners.query="projectId=project-1&taskId=stage-1&expectedTaskRowVersion=1";QCOMPARE(wait(h.api.stagingOwners(owners)).status,200);auto badQuery=owners;badQuery.query+="&limit=100";QCOMPARE(wait(h.api.stagingOwners(badQuery)).status,400);
        QJsonObject body{{"schemaVersion","1"},{"projectId","project-1"},{"taskId","stage-1"},{"expectedTaskRowVersion","1"},{"pointId","point-1"},{"choice","keep_current"},{"ownerEquipmentId",""}};
        auto decision=h.request("staging/decision",true);decision.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto noCsrf=decision;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.decideStaging(noCsrf)).status,403);
        auto bad=decision;auto injected=body;injected["approved"]=true;bad.body=QJsonDocument(injected).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.decideStaging(bad)).status,400);
        h.s->stagingTasks["stage-1"].actorUserId="another";QCOMPARE(wait(h.api.decideStaging(decision)).status,403);QCOMPARE(wait(h.api.stagingOwners(owners)).status,403);h.s->stagingTasks["stage-1"].actorUserId="user-1";
        auto actions=permissions();actions.removeAll("project.import");h.s->authorization.bindings={binding(actions),binding({"project.import"})};QCOMPARE(wait(h.api.decideStaging(decision)).status,403);h.s->authorization.bindings={binding(permissions())};
        QCOMPARE(wait(h.api.decideStaging(decision)).status,200);QCOMPARE(wait(h.api.decideStaging(decision)).status,409);QCOMPARE(wait(h.api.stagingOwners(owners)).status,409);
        body.remove("pointId");body.remove("choice");body.remove("ownerEquipmentId");body["expectedTaskRowVersion"]="2";auto review=h.request("staging/review",true);review.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto result=wait(h.api.reviewStaging(review));QCOMPARE(result.status,200);QCOMPARE(json(result)["task"].toObject()["reviewPlan"].toObject()["generationEligible"],QJsonValue(false));QCOMPARE(wait(h.api.reviewStaging(review)).status,409);
        body["expectedTaskRowVersion"]="3";auto prepare=h.request("staging/prepare",true);prepare.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto insecure=prepare;insecure.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.prepareStaging(insecure)).status,403);
        actions=permissions();actions.removeAll("equipment.edit");h.s->authorization.bindings={binding(actions),binding({"equipment.edit"})};QCOMPARE(wait(h.api.prepareStaging(prepare)).status,403);h.s->authorization.bindings={binding(permissions())};h.s->stagingTasks["stage-1"].actorUserId="other";QCOMPARE(wait(h.api.prepareStaging(prepare)).status,403);h.s->stagingTasks["stage-1"].actorUserId="user-1";
        result=wait(h.api.prepareStaging(prepare));QCOMPARE(result.status,200);QCOMPARE(json(result)["task"].toObject()["preparation"].toObject()["state"],QJsonValue("completed"));QCOMPARE(wait(h.api.prepareStaging(prepare)).status,409);
        body["expectedTaskRowVersion"]="4";auto verify=h.request("staging/verify",true);verify.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto noVerifyCsrf=verify;noVerifyCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.verifyStaging(noVerifyCsrf)).status,403);
        auto badVerify=verify;auto injectedVerify=body;injectedVerify["draftCommitted"]=true;badVerify.body=QJsonDocument(injectedVerify).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.verifyStaging(badVerify)).status,400);
        actions=permissions();actions.removeAll("equipment.edit");h.s->authorization.bindings={binding(actions),binding({"equipment.edit"})};QCOMPARE(wait(h.api.verifyStaging(verify)).status,403);h.s->authorization.bindings={binding(permissions())};h.s->stagingTasks["stage-1"].actorUserId="other";QCOMPARE(wait(h.api.verifyStaging(verify)).status,403);h.s->stagingTasks["stage-1"].actorUserId="user-1";
        result=wait(h.api.verifyStaging(verify));QCOMPARE(result.status,200);QCOMPARE(json(result)["task"].toObject()["verification"].toObject()["draftCommitted"],QJsonValue(false));QCOMPARE(wait(h.api.verifyStaging(verify)).status,409);
        body["expectedTaskRowVersion"]="5";verify.body=QJsonDocument(body).toJson(QJsonDocument::Compact);h.s->revokeOnRead=true;result=wait(h.api.verifyStaging(verify));QCOMPARE(result.status,403);QVERIFY(!result.body.contains("structureSha256"));h.s->authorization.bindings={binding(permissions())};
        h.s->revokeOnRead=false;body["expectedTaskRowVersion"]=QString::number(h.s->stagingTasks["stage-1"].rowVersion);auto commit=h.request("staging/commit",true);commit.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto missingCsrf=commit;missingCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.commitStaging(missingCsrf)).status,403);
        actions=permissions();actions.removeAll("equipment.edit");h.s->authorization.bindings={binding(actions),binding({"equipment.edit"})};QCOMPARE(wait(h.api.commitStaging(commit)).status,403);h.s->authorization.bindings={binding(permissions())};
        auto injectedCommit=commit;auto badCommit=body;badCommit["approved"]=true;injectedCommit.body=QJsonDocument(badCommit).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.commitStaging(injectedCommit)).status,400);
        h.s->stagingTasks["stage-1"].actorUserId="other";QCOMPARE(wait(h.api.commitStaging(commit)).status,403);h.s->stagingTasks["stage-1"].actorUserId="user-1";
        result=wait(h.api.commitStaging(commit));QCOMPARE(result.status,200);QVERIFY(!json(result)["task"].toObject()["commit"].toObject().isEmpty());QCOMPARE(wait(h.api.commitStaging(commit)).status,409);
        h.s->revokeOnRead=true;auto read=h.request("staging");read.query="projectId=project-1&taskId=stage-1";result=wait(h.api.staging(read));QCOMPARE(result.status,403);QVERIFY(!result.body.contains("reviewPlan"));
    }

    void inspectionHttpBindsTaskOwnerVersionsAndCurrentAuthorization_data() {
        QTest::addColumn<QString>("business");QTest::newRow("central")<<QString("central");QTest::newRow("forward")<<QString("forward");
    }
    void inspectionHttpBindsTaskOwnerVersionsAndCurrentAuthorization() {
        QFETCH(QString,business);Harness h({}, {}, business);auto input=test::centralEngineeringInput(u"project-1",1);input["scheme"]=business;h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        auto request=h.request("inspection/start",true);auto body=h.base();body["taskId"]="inspect-1";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto started=wait(h.api.startInspection(request));QCOMPARE(started.status,200);QCOMPARE(json(started)["task"].toObject()["totalFiles"].toInt(),80);
        auto step=h.request("inspection/step",true);step.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"taskId","inspect-1"},{"expectedTaskRowVersion","1"}}).toJson(QJsonDocument::Compact);
        auto advanced=wait(h.api.stepInspection(step));QCOMPARE(advanced.status,200);QCOMPARE(json(advanced)["task"].toObject()["reports"].toArray().size(),1);
        QCOMPARE(wait(h.api.stepInspection(step)).status,409);
        auto read=h.request("inspection");read.query="projectId=project-1&taskId=inspect-1";QCOMPARE(wait(h.api.inspection(read)).status,200);
        h.s->inspections["inspect-1"].actorUserId="other-user";QCOMPARE(wait(h.api.inspection(read)).status,403);h.s->inspections["inspect-1"].actorUserId="user-1";
        auto actions=permissions();actions.removeAll("project.import");h.s->authorization.bindings={binding(actions),binding({"project.import"})};QCOMPARE(wait(h.api.inspection(read)).status,403);
        h.s->authorization.bindings={binding(permissions())};h.s->revokeOnRead=true;auto revoked=wait(h.api.inspection(read));QCOMPARE(revoked.status,403);QVERIFY(!revoked.body.contains("reports"));
        QCOMPARE(h.s->writes.load(),0);QCOMPARE(h.s->snapshotReads.load(),0);
    }
    void centralInputsUseDedicatedReadSaveAndFilePath() {
        Harness h;auto input=test::centralEngineeringInput(u"project-1");
        h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        // Invalid model payloads must not be read by input-only operations.
        h.s->snapshot.points.resize(200000);h.s->snapshot.channels.resize(80);
        auto read=wait(h.api.setup(h.request()));QCOMPARE(read.status,200);
        QCOMPARE(json(read)["pointCount"].toInt(),200000);QCOMPARE(json(read)["channelCount"].toInt(),80);
        QCOMPARE(json(read)["setup"].toObject()["sources"].toArray().size(),80);QVERIFY(!read.body.contains("contentBase64"));
        auto save=h.request("setup",true);auto body=h.base();body["operationId"]="central-save";
        auto editable=json(read)["setup"].toObject();editable.remove("generatedTemplateVersion");
        body["setup"]=editable;save.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto saved=wait(h.api.save(save));QCOMPARE(saved.status,200);QCOMPARE(h.s->writes.load(),1);
        QCOMPARE(wait(h.api.save(save)).status,200);QCOMPARE(h.s->writes.load(),1);
        QCOMPARE(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["sources"],input["sources"]);
        auto download=h.request("file");download.query+="&fileId=file-79";
        auto file=wait(h.api.file(download));QCOMPARE(file.status,200);QCOMPARE(file.body.count('\n'),1251);
        QCOMPARE(h.s->snapshotReads.load(),0);QCOMPARE(h.s->inputReads.load(),3);
        body["operationId"]="stale-central-save";save.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(save)).status,409);QCOMPARE(h.s->writes.load(),1);
        h.s->revokeOnRead=true;QCOMPARE(wait(h.api.setup(h.request())).status,403);
        QCOMPARE(h.s->snapshotReads.load(),0);
    }

    void publishedPagesAreBoundedAndVersionPinned() {
        Harness h;auto &s=h.s->snapshot;s.project.activeRevisionId="draft-1";s.revision.status=ProjectRevisionStatus::Published;
        for(int i=0;i<2051;++i){LogicalPoint p;p.projectId="project-1";p.revisionId="draft-1";p.pointId=QString("p-%1").arg(i,6,10,QChar('0'));p.name="Signal";s.points.append(p);}
        auto request=h.request();request.query+="&limit=100";
        auto first=wait(h.api.publishedPage(request));QCOMPARE(first.status,200);
        QCOMPARE(json(first)["pointCount"].toInt(),2051);QCOMPARE(json(first)["points"].toArray().size(),100);
        QCOMPARE(json(first)["nextAfterPointId"].toString(),QString("p-000099"));
        QCOMPARE(h.s->snapshotReads.load(),0);QCOMPARE(h.s->pageReads.load(),1);
        request.query+="&afterPointId=p-000099&expectedRevisionRowVersion=1";
        auto second=wait(h.api.publishedPage(request));QCOMPARE(second.status,200);
        QCOMPARE(json(second)["points"].toArray().first().toObject()["pointId"].toString(),QString("p-000100"));
        s.revision.rowVersion=2;QCOMPARE(wait(h.api.publishedPage(request)).status,409);
        s.project.activeRevisionId="new-revision";QCOMPARE(wait(h.api.publishedPage(h.request())).status,409);
        s.project.activeRevisionId="draft-1";s.revision.status=ProjectRevisionStatus::Draft;
        QCOMPARE(wait(h.api.publishedPage(h.request())).status,409);QCOMPARE(h.s->writes.load(),0);
    }
    void publishedPageValidatesQueryAndRechecksSameBindingAuthorization() {
        Harness h;h.s->snapshot.project.activeRevisionId="draft-1";h.s->snapshot.revision.status=ProjectRevisionStatus::Published;
        for(const auto &query:{"&limit=0","&limit=101","&limit=01","&afterPointId=p-1","&text=%00","&text=a&text=b","&approved=true","&expectedRevisionRowVersion=01"}){
            auto r=h.request();r.query+=query;QCOMPARE(wait(h.api.publishedPage(r)).status,400);
        }
        QCOMPARE(h.s->factories.load(),0);
        auto all=permissions();all.removeAll("point.read");h.s->authorization.bindings={binding(all),binding({"point.read"})};
        QCOMPARE(wait(h.api.publishedPage(h.request())).status,403);QCOMPARE(h.s->factories.load(),0);
        h.s->authorization.bindings={binding(permissions())};
        auto r=h.request();r.query+="&text=%E9%81%A5%E6%B5%8B%25_";
        auto response=wait(h.api.publishedPage(r));QCOMPARE(response.status,200);
        QCOMPARE(json(response)["filter"].toObject()["text"].toString(),QStringLiteral("遥测%_"));
        h.s->revokeOnRead=true;response=wait(h.api.publishedPage(h.request()));QCOMPARE(response.status,403);
        QVERIFY(!response.body.contains("pointCount"));QCOMPARE(h.s->writes.load(),0);
    }
    void forwardingBusinessCannotEnableHistory() {
        Harness h;
        auto setup=engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object());
        setup["scheme"]="forward";setup["historyRecordingEnabled"]=true;
        auto request=h.request("setup",true);auto body=h.base();body["operationId"]="forward-history";body["setup"]=setup;
        request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(request)).status,200);
        // A forwarding save always stores an explicit false, even if a client
        // sends true; the runtime gate also refuses forward revisions.
        QCOMPARE(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["historyRecordingEnabled"],QJsonValue(false));
        auto omitted=setup;omitted.remove("historyRecordingEnabled");
        auto second=h.request("setup",true);body["operationId"]="forward-history-omit";body["setup"]=omitted;
        body["expectedRevisionRowVersion"]="2";body["expectedSetupRowVersion"]="2";
        second.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(second)).status,200);
        QCOMPARE(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["historyRecordingEnabled"],QJsonValue(false));
    }
    void historySwitchRequiresCurrentEngineeringAuthorization() {
        Harness h;
        auto setup=engineeringEditableSetup(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object());
        setup["historyRecordingEnabled"]=false;
        auto request=h.request("setup",true);auto body=h.base();body["operationId"]="history-off";body["setup"]=setup;
        request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto noCsrf=request;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.save(noCsrf)).status,403);
        h.s->authorization.bindings={binding({"project.read"})};QCOMPARE(wait(h.api.save(request)).status,403);
        QCOMPARE(h.s->writes.load(),0);
        h.s->authorization.bindings={binding(permissions())};
        const auto response=wait(h.api.save(request));QCOMPARE(response.status,200);
        QCOMPARE(QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object()["historyRecordingEnabled"],QJsonValue(false));
        QVERIFY(h.s->snapshot.project.activeRevisionId.isEmpty());
        QCOMPARE(wait(h.api.save(request)).status,200);QCOMPARE(h.s->writes.load(),1);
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
    void centralRejectsNewCadButPreservesExistingDrawing() {
        int calls=0;Harness h([&](QByteArrayView,const std::function<bool()> &){++calls;return integration::cad::DwgConversionResult{};},{},"central");
        auto stored=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();stored["scheme"]="central";
        h.s->snapshot.setup.setupJson=QJsonDocument(stored).toJson(QJsonDocument::Compact);
        QCOMPARE(json(wait(h.api.setup(h.request())))["cadConversionEnabled"],QJsonValue(false));
        auto conversion=h.request("cad-convert",true);conversion.body="{}";QCOMPARE(wait(h.api.convertCad(conversion)).status,409);QCOMPARE(calls,0);
        auto unauthorized=conversion;unauthorized.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.convertCad(unauthorized)).status,403);
        QByteArray raw("AC1032");raw.append(QByteArray(128,'\0'));
        QJsonObject drawing{{"fileId","cad-1"},{"name","plan.dwg"},{"format","dwg"},{"contentBase64",QString::fromLatin1(raw.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
        auto input=engineeringEditableSetup(stored);input["drawings"]=QJsonArray{drawing};
        auto r=h.request("setup",true);auto body=h.base();body["operationId"]="cad-new";body["setup"]=input;r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto result=wait(h.api.save(r));QCOMPARE(result.status,409);QCOMPARE(json(result)["code"].toString(),QString("ENGINEERING_CAD_UNSUPPORTED"));QCOMPARE(h.s->writes.load(),0);
        stored["drawings"]=QJsonArray{drawing};h.s->snapshot.setup.setupJson=QJsonDocument(stored).toJson(QJsonDocument::Compact);
        body["operationId"]="cad-existing";r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.save(r)).status,200);QCOMPARE(h.s->writes.load(),1);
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
    void sequenceGapBlocksGenerationUntilTheSourceIsFixed() {
        for(const QString business:{"forward","auxiliary","central"}) {
            Harness h({}, {},business);auto input=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();input["scheme"]=business;
            auto sources=input["sources"].toArray();auto source=sources[0].toObject();auto file=source["files"].toArray().first().toObject();
            auto replace=[&](int second){
                const auto raw=QStringLiteral("点号,sourcePointId,name,typeId\n7,p7,First,1\n%1,p8,Second,1\n").arg(second).toUtf8();
                file["contentBase64"]=QString::fromLatin1(raw.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
                file["mapping"]=QJsonObject{};file["defaults"]=QJsonObject{};file["autoRecognize"]=true;file["ioaStart"]=1;
                source["files"]=QJsonArray{file};sources[0]=source;input["sources"]=sources;h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
            };
            replace(9);const auto response=wait(h.api.plan(h.planRequest()));QCOMPARE(response.status,200);const auto blocked=json(response);QVERIFY(!blocked["ready"].toBool());
            bool gap=false;for(const auto &v:blocked["issues"].toArray())gap|=v.toObject()["code"]=="POINT_NUMBER_SEQUENCE_GAP";QVERIFY(gap);
            const auto generated=wait(h.api.generate(h.generateRequest(blocked)));QCOMPARE(generated.status,422);QCOMPARE(json(generated)["code"],"ENGINEERING_NOT_READY");QCOMPARE(h.s->writes.load(),0);
            replace(8);const auto fixed=json(wait(h.api.plan(h.planRequest())));QVERIFY2(fixed["ready"].toBool(),qPrintable(QString::fromUtf8(QJsonDocument(fixed).toJson())));QCOMPARE(h.s->writes.load(),0);
        }
    }
    void realPlanHasNoSideEffectsAndCannotBeForgedOrUsedAcrossSessions() {
        Harness h;const auto response=wait(h.api.plan(h.planRequest()));QCOMPARE(response.status,200);const auto plan=json(response);QVERIFY(plan["ready"].toBool());QCOMPARE(h.s->writes.load(),0);QVERIFY(!h.s->wrongThread);
        auto forged=plan;forged["planToken"]=QString(64,'0');QCOMPARE(wait(h.api.generate(h.generateRequest(forged))).status,409);QCOMPARE(h.s->writes.load(),0);
        auto stale=plan;stale["planCreatedAtUtc"]=QDateTime::currentDateTimeUtc().addSecs(-121).toString(Qt::ISODateWithMs);QCOMPARE(wait(h.api.generate(h.generateRequest(stale))).status,409);
        {QMutexLocker lock(&h.s->mutex);h.s->session=*identity::SessionTokenService{}.issue(h.s->user,QDateTime::currentDateTimeUtc());}
        QCOMPARE(wait(h.api.generate(h.generateRequest(plan))).status,409);QCOMPARE(h.s->writes.load(),0);
    }
    void automaticAddressSamplesRequireEverySequentialFile() {
        QJsonArray files{QJsonObject{{"fileId","f1"},{"ioaStart",1}},QJsonObject{{"fileId","f2"}}};
        QJsonObject source{{"channelId","c1"},{"files",files}};QJsonObject setup{{"sources",QJsonArray{source}}};
        const QJsonObject sample{{"plannedIoa",1},{"resultIoa",1}};
        QJsonObject evidence{{"channelId","c1"},{"fileId","f1"},{"sampleRows",QJsonArray{sample}}};QJsonObject report{{"files",QJsonArray{evidence}}};
        QVERIFY(app::completeEngineeringAddressSamples(setup,report));
        report["files"]=QJsonArray{};QVERIFY(!app::completeEngineeringAddressSamples(setup,report));
        evidence["channelId"]="wrong";report["files"]=QJsonArray{evidence};QVERIFY(!app::completeEngineeringAddressSamples(setup,report));
        evidence["channelId"]="c1";evidence["sampleRows"]=QJsonArray{};report["files"]=QJsonArray{evidence};QVERIFY(!app::completeEngineeringAddressSamples(setup,report));
        evidence["sampleRows"]=QJsonArray{QJsonObject{{"plannedIoa",1}}};report["files"]=QJsonArray{evidence};QVERIFY(!app::completeEngineeringAddressSamples(setup,report));
        evidence["sampleRows"]=QJsonArray{sample,QJsonObject{{"plannedIoa",1},{"resultIoa",1.5}}};report["files"]=QJsonArray{evidence};QVERIFY(!app::completeEngineeringAddressSamples(setup,report));
    }
    void automaticPlanKeepsEvidenceAndTokenForExistingGeneration() {
        Harness h;auto setup=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();setup["scheme"]="forward";
        auto sources=setup["sources"].toArray();auto source=sources[0].toObject();auto files=source["files"].toArray();auto file=files[0].toObject();file["ioaStart"]=1;files[0]=file;source["files"]=files;sources[0]=source;setup["sources"]=sources;h.s->snapshot.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);
        const auto full=json(wait(h.api.plan(h.planRequest())));QVERIFY(full["ready"].toBool());
        auto request=h.planRequest();auto body=h.base();body["detail"]="automatic";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);const auto response=wait(h.api.plan(request));QCOMPARE(response.status,200);const auto automatic=json(response);
        QVERIFY(automatic["ready"].toBool());QCOMPARE(automatic["planDetail"].toString(),QString("automatic"));QVERIFY(automatic["candidates"].toArray().isEmpty());QCOMPARE(automatic["files"],full["files"]);QCOMPARE(automatic["warnings"],full["warnings"]);QCOMPARE(automatic["identityReviews"],full["identityReviews"]);QCOMPARE(automatic["planSha256"],full["planSha256"]);QVERIFY(!automatic["files"].toArray()[0].toObject()["sampleRows"].toArray()[0].toObject()["resultIoa"].isUndefined());
        QCOMPARE(wait(h.api.generate(h.generateRequest(automatic))).status,200);QCOMPARE(h.s->writes.load(),1);
        Harness invalid;setup=QJsonDocument::fromJson(invalid.s->snapshot.setup.setupJson).object();setup["sources"]=QJsonArray{};invalid.s->snapshot.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);request=invalid.planRequest();request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto blocked=json(wait(invalid.api.plan(request)));QCOMPARE(blocked["planDetail"].toString(),QString("full"));QVERIFY(!blocked["ready"].toBool());QVERIFY(!blocked["issues"].toArray().isEmpty());QCOMPARE(invalid.s->writes.load(),0);
        body["detail"]="invalid";request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(invalid.api.plan(request)).status,400);
    }
    void stagedWorkflowExplainsGenerationBoundaryWithoutClaimingVersionMismatch() {
        Harness h;const auto plan=json(wait(h.api.plan(h.planRequest())));h.s->generationBlocked=true;const auto result=wait(h.api.generate(h.generateRequest(plan)));QCOMPARE(result.status,409);QCOMPARE(json(result)["code"].toString(),QString("ENGINEERING_REVIEW_GENERATION_NOT_IMPLEMENTED"));QVERIFY(QString::fromUtf8(result.body).contains("通过候选提交工程草稿"));QVERIFY(!result.body.contains("private reason"));QCOMPARE(h.s->writes.load(),0);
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
    void cachedSetupStillUsesCurrentRevisionContentAndAuthorization() {
        Harness h;const auto plan=planEngineeringSetup(h.s->snapshot,{"node-1"});QVERIFY(plan.ready);
        auto input=QJsonDocument::fromJson(h.s->snapshot.setup.setupJson).object();input["generated"]=plan.projection.generated;
        h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        // Generation stamps the version that the successful commit will create.
        ++h.s->snapshot.revision.rowVersion;
        auto response=wait(h.api.setup(h.request()));QCOMPARE(response.status,200);auto body=json(response);
        QCOMPARE(body["generationCurrent"],QJsonValue(true));QCOMPARE(body["generationInputCurrent"],QJsonValue(true));
        QCOMPARE(body["setup"].toObject(),engineeringSetupSummary(h.s->snapshot.setup));
        ++h.s->snapshot.revision.rowVersion;
        response=wait(h.api.setup(h.request()));QCOMPARE(response.status,200);body=json(response);
        QCOMPARE(body["generationCurrent"],QJsonValue(false));QCOMPARE(body["generationInputCurrent"],QJsonValue(true));
        auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["remoteAddress"]="192.0.2.222";sources[0]=source;input["sources"]=sources;
        h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        response=wait(h.api.setup(h.request()));QCOMPARE(response.status,200);body=json(response);
        QCOMPARE(body["generationInputCurrent"],QJsonValue(false));QCOMPARE(body["generationCurrent"],QJsonValue(false));
        h.s->revokeOnRead=true;response=wait(h.api.setup(h.request()));QCOMPARE(response.status,403);QVERIFY(!response.body.contains("points.csv"));
        h.s->revokeOnRead=false;h.s->authorization.bindings={binding(permissions())};
        auto files=source["files"].toArray();auto file=files[0].toObject();file["sha256"]=QString(64,'0');files[0]=file;source["files"]=files;sources[0]=source;input["sources"]=sources;
        h.s->snapshot.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        response=wait(h.api.setup(h.request()));QCOMPARE(response.status,503);QVERIFY(!response.body.contains("points.csv"));
    }
};
QTEST_GUILESS_MAIN(EngineeringHttpApiTest)
#include "test_engineering_http_api.moc"
