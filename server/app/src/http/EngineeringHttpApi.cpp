#include "powercommscada/project/PointFilePreview.h"
#include "PointMaintenanceOrderPrivate.h"
#include "SiteModelTransferPrivate.h"
#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/app/EngineeringHttpApi.h"
#include "powercommscada/app/EngineeringMySqlOptions.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/project/ForwardConfigurationZip.h"
#include "powercommscada/project/ForwardConfigurationImport.h"
#include <QBuffer>
#include <QFile>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QElapsedTimer>
#include <QMessageAuthenticationCode>
#include <QMutexLocker>
#include <QPromise>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <limits>
#include <algorithm>

namespace powercommscada::app {
using namespace session_http;
using namespace project;
namespace {
Q_LOGGING_CATEGORY(engineeringLog,"scada.engineering")
bool validSession(const identity::CurrentSessionResult &s) {
    return s.succeeded()&&s.evaluatedAtUtc.isValid()&&s.evaluatedAtUtc.timeSpec()==Qt::UTC
        &&s.success->authorization.authzVersion==s.success->user.authzVersion&&s.success->user.authzVersion>0
        &&identity::SessionTokenService{}.evaluate(s.success->session,s.success->user,s.evaluatedAtUtc)==identity::SessionState::Active;
}
bool allowedEngineering(const identity::CurrentSessionResult &s,const QString &projectId,bool change,bool download,bool published=false,bool forwardRead=false,bool forwardWrite=false,bool graphicalScreens=true,bool auxiliaryBackup=false,bool controlImport=false) {
    if(!validSession(s))return false;
    QStringList permissions{"project.read","project.edit"};
    if(change)permissions.append({"project.import","project.structure.edit","channel.edit","point.edit","point.read","equipment.read","equipment.edit"});
    if(controlImport)permissions.append({"workspace.engineering.enter","control.edit"});
    if(change&&graphicalScreens)permissions.append("screen.edit");
    if(download)permissions.append("project.export");
    if(forwardRead)permissions.append("forwarding.read");
    if(forwardWrite)permissions.append("forwarding.edit");
    if (auxiliaryBackup && (forwardRead || forwardWrite)) {
        permissions.append({"workspace.engineering.enter","point.read","equipment.read","screen.view","alarm.read","control.read","control.edit","rule.edit"});
        if (forwardWrite) permissions.append("screen.edit");
    }
    if(published)permissions.append({"channel.edit","point.edit","point.read","equipment.read"});
    identity::ResourceContext resource;resource.projectId=projectId;
    for(const auto &binding:s.success->authorization.bindings){bool matches=true;
        for(const auto &permission:permissions)matches&=identity::AuthorizationEvaluator{}.allows(s.success->user.userId,{binding},permission,resource,s.evaluatedAtUtc);
        if(matches)return true;}
    return false;
}
transport::HttpResponse denied(const transport::HttpRequest &context){return publicError(context,403,"ENGINEERING_ACCESS_DENIED",QStringLiteral("当前无权执行此工程操作"));}
transport::HttpResponse storage(const transport::HttpRequest &context,const persistence::DbError &error) {
    const auto diagnostic=QRegularExpression("\\A[A-Z0-9_:]{1,64}\\z").match(error.diagnosticCode).hasMatch()?error.diagnosticCode:QStringLiteral("UNAVAILABLE");
    qCWarning(engineeringLog).noquote()<<"operation failed diagnostic="<<diagnostic;
    using persistence::DbErrorCode;
    if(error.diagnosticCode=="ENGINEERING_INSPECTION_BUDGET")return publicError(context,422,"ENGINEERING_INSPECTION_BUDGET",QStringLiteral("检查任务已达每工程32个保留预算，请先进行维护"));
    if(error.diagnosticCode=="ENGINEERING_REVIEW_GENERATION_NOT_IMPLEMENTED")return publicError(context,409,"ENGINEERING_REVIEW_GENERATION_NOT_IMPLEMENTED",QStringLiteral("当前修订已使用候选审阅，请完成准备与核验后通过候选提交工程草稿；大容量提交单独验收"));
    switch(error.code){
    case DbErrorCode::NotFound:return publicError(context,404,"ENGINEERING_NOT_FOUND",QStringLiteral("工程、草稿或操作不存在"));
    case DbErrorCode::Conflict:return publicError(context,409,"ENGINEERING_VERSION_CONFLICT",QStringLiteral("工程、草稿或操作记录已变化，请重新核对"));
    case DbErrorCode::InvalidData:return publicError(context,422,"ENGINEERING_INVALID",QStringLiteral("工程输入、引用或预算不符合要求，请检查详细配置"));
    case DbErrorCode::PermissionDenied:return denied(context);
    case DbErrorCode::CommitResultUnknown:return publicError(context,503,"ENGINEERING_RESULT_UNKNOWN",QStringLiteral("提交结果未知，请按原操作 ID 查证"));
    default:return unavailableResponse(context,error.code==DbErrorCode::CapacityExceeded);}
}
bool fields(const QJsonObject &o,const QSet<QString> &required) {
    if(o.size()!=required.size())return false;for(auto i=o.begin();i!=o.end();++i)if(!required.contains(i.key()))return false;return true;
}
bool version(const QJsonValue &v,quint64 *out,bool zero=false) {
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if(!v.isString()||!pattern.match(v.toString()).hasMatch())return false;bool ok=false;*out=v.toString().toULongLong(&ok);
    return ok&&(zero||*out>0)&&*out<std::numeric_limits<quint64>::max();
}
bool hash(const QJsonValue &v) {static const QRegularExpression p(QStringLiteral("\\A[a-f0-9]{64}\\z"));return v.isString()&&p.match(v.toString()).hasMatch();}
QJsonObject receipt(const EngineeringOperationRecord &r,bool replayed) {
    return {{"schemaVersion","1"},{"projectId",r.projectId},{"revisionId",r.revisionId},{"operationId",r.operationId},
        {"action",r.action},{"setupRowVersion",QString::number(r.setupRowVersion)},{"revisionRowVersion",QString::number(r.revisionRowVersion)},
        {"requestSha256",QString::fromLatin1(r.requestSha256)},{"replayed",replayed},{"activeRevisionChanged",false}};
}
QJsonObject findFile(const QJsonObject &setup,const QString &id) {
    for(const auto &v:setup.value("sources").toArray())for(const auto &f:v.toObject().value("files").toArray())if(f.toObject().value("fileId")==id)return f.toObject();
    for(const auto &f:setup.value("drawings").toArray())if(f.toObject().value("fileId")==id)return f.toObject();return {};
}
bool materialize(QJsonObject *input,const QJsonObject &previous,const std::function<QByteArray(const QJsonObject &)> &uploaded={}, const std::function<QByteArray(const QJsonObject &)> &sclUpload={}) {
    auto editableKeys=QSet<QString>{"schemaVersion","projectId","scheme","sources","drawings","resolutions"};if(input&&input->contains("auxiliaryDraft"))editableKeys.insert("auxiliaryDraft");if(input&&input->contains("stateDefaults"))editableKeys.insert("stateDefaults");
    if(input&&input->contains("stationInfo"))editableKeys.insert("stationInfo");
    if(input&&input->contains("historyRecordingEnabled"))editableKeys.insert("historyRecordingEnabled");
    if(input&&input->contains("historyRetentionDays"))editableKeys.insert("historyRetentionDays");
    if(input&&input->contains("historyAutoCleanupEnabled"))editableKeys.insert("historyAutoCleanupEnabled");
    if(input&&input->contains("sclOriginals"))editableKeys.insert("sclOriginals");
    if(!input||!fields(*input,editableKeys)||!input->value("sources").isArray()||!input->value("drawings").isArray())return false;
    if(input->contains("sclOriginals")) {
        auto originals=input->value("sclOriginals").toObject();
        if(!input->value("sclOriginals").isObject()||originals.size()>100)return false;
        qint64 total=0;
        for(auto it=originals.begin();it!=originals.end();++it) {
            auto o=it.value().toObject();
            if(o["sha256"]!=it.key() || o.contains("packed") || o["bytes"].toInteger(-1)<=0)return false;
            total+=o["bytes"].toInteger();
            if(total>MaximumStationSclBytes)return false;
            if(o.contains("uploadId")) {
                if(!sclUpload)return false;
                const auto raw=sclUpload(o);
                if(raw.isEmpty() || raw.size()!=o["bytes"].toInteger())return false;
                o["packed"]=QString::fromLatin1(qCompress(raw,6).toBase64());
                o.remove("uploadId");
            } else {
                const auto prior=previous["sclOriginals"].toObject().value(it.key()).toObject();
                if(prior.isEmpty()||o["bytes"]!=prior["bytes"])return false;
                o["packed"]=prior["packed"];
            }
            it.value()=o;
        }
        (*input)["sclOriginals"]=originals;
    }
    // The forwarding business is realtime only: a stored true is normalized to
    // false instead of enabling history.
    if(input->value("scheme").toString()==u"forward")
        input->insert("historyRecordingEnabled",false);
    else if(input->value("scheme").toString()==u"auxiliary" && !input->contains("historyRecordingEnabled")
        && previous.value("historyRecordingEnabled").isBool())
        input->insert("historyRecordingEnabled",previous.value("historyRecordingEnabled"));
    auto resolve=[&](QJsonObject file) {
        file.remove("size");
        if(file.contains("uploadId")){
            if(file.value("format")!="pdf"||file.contains("contentBase64")||!uploaded)return QJsonObject{};
            const auto bytes=uploaded(file);if(bytes.isEmpty())return QJsonObject{};
            file.insert("contentBase64",QString::fromLatin1(bytes.toBase64()));file.remove("uploadId");
        }
        if(!file.contains("contentBase64")){const auto existing=findFile(previous,file.value("fileId").toString());
            if(existing.isEmpty()||existing.value("sha256")!=file.value("sha256"))return QJsonObject{};
            file.insert("contentBase64",existing.value("contentBase64"));}
        return file;
    };
    auto sources=input->value("sources").toArray(),drawings=input->value("drawings").toArray();
    for(int i=0;i<sources.size();++i){if(!sources[i].isObject())return false;auto s=sources[i].toObject();if(!s.value("files").isArray())return false;auto files=s.value("files").toArray();
        for(int n=0;n<files.size();++n){if(!files[n].isObject())return false;auto f=resolve(files[n].toObject());if(f.isEmpty())return false;files[n]=f;}s["files"]=files;sources[i]=s;}
    for(int i=0;i<drawings.size();++i){if(!drawings[i].isObject())return false;auto f=resolve(drawings[i].toObject());if(f.isEmpty())return false;drawings[i]=f;}
    input->insert("sources",sources);input->insert("drawings",drawings);input->insert("generated",previous.value("generated").toObject());return true;
}
constexpr qint64 PlanValidityMs = 120000;
QByteArray planToken(const QByteArray &key,const QJsonObject &scope,const QByteArray &digest,
                     const identity::CurrentSessionResult &session,const QString &issuedAt) {
    const QJsonObject binding{{"projectId",scope.value("projectId")},{"revisionId",scope.value("revisionId")},
        {"planSha256",QString::fromLatin1(digest)},{"issuedAt",issuedAt},{"sessionId",session.success->session.sessionId},
        {"actorId",session.success->user.userId},{"authzVersion",QString::number(session.success->user.authzVersion)}};
    return QMessageAuthenticationCode::hash(QJsonDocument(binding).toJson(QJsonDocument::Compact),key,QCryptographicHash::Sha256).toHex();
}
}

bool completeEngineeringAddressSamples(const QJsonObject &data,const QJsonObject &report) {
    bool complete=true;
    for(const auto &sourceValue:data.value("sources").toArray()){
        const auto source=sourceValue.toObject();
        for(const auto &fileValue:source.value("files").toArray()){
            const auto file=fileValue.toObject();if(!file.contains("ioaStart"))continue;
            bool found=false;
            for(const auto &evidenceValue:report.value("files").toArray()){
                const auto evidence=evidenceValue.toObject();
                if(evidence.value("fileId")!=file.value("fileId")||evidence.value("channelId")!=source.value("channelId"))continue;
                found=true;const auto samples=evidence.value("sampleRows");
                if(!samples.isArray()||samples.toArray().isEmpty()){complete=false;continue;}
                for(const auto &rowValue:samples.toArray()){
                    const auto row=rowValue.toObject();
                    for(const auto *key:{"plannedIoa","resultIoa"}){
                        const auto v=row.value(key);if(!v.isDouble()||v.toDouble()!=v.toInt())complete=false;
                    }
                }
            }
            if(!found)complete=false;
        }
    }
    return complete;
}

EngineeringBackendFactory createMySqlEngineeringBackendFactory(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets) {
    return [settings=std::move(settings),secrets=std::move(secrets)]()->std::unique_ptr<IEngineeringSetupRepository>{
        if(!settings.enabled||!secrets)return {};QString password;
        if(!settings.mysql.allowEmptyPassword){auto value=secrets->resolve(settings.mysql.passwordSecretRef);if(!value.succeeded()||!value.value||value.value->isEmpty())return {};const auto bytes=value.value->bytes();password=QString::fromUtf8(bytes.data(),bytes.size());}
        struct Wipe{QString &s;~Wipe(){wipe(s);}}wipePassword{password};
        persistence::mysql::MySqlProbeConfig config;config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;config.username=settings.mysql.username;config.connectOptions=engineeringMySqlConnectOptions(settings.mysql);
        auto connected=persistence::mysql::MySqlEngineeringSetupRepository::connect(config,password);return connected?connected.takeValue():nullptr;
    };
}
EngineeringHttpApi::EngineeringHttpApi(identity::BoundedAuthenticationWorker &auth,AuthenticationHttpPolicy policy,EngineeringBackendFactory backend,NodesForProject nodes,integration::cad::DwgConverter dwgConverter,integration::cad::PdfReader pdfReader,QString fixedBusiness,identity::audit::AuditEventRecorder auditRecorder)
    :m_auth(auth),m_policy(std::move(policy)),m_auditRecorder(std::move(auditRecorder)),m_backend(std::move(backend)),m_nodes(std::move(nodes)),m_dwgConverter(std::move(dwgConverter)),m_pdfReader(std::move(pdfReader)),m_fixedBusiness(std::move(fixedBusiness)) {
    m_pool.setMaxThreadCount(int(MaximumInFlight));for(int i=0;i<8;++i){const auto random=QRandomGenerator::system()->generate();for(int j=0;j<4;++j)m_planKey.append(char((random>>(j*8))&255));}
}
EngineeringHttpApi::~EngineeringHttpApi(){stop();wipe(m_planKey);}
void EngineeringHttpApi::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;}
void EngineeringHttpApi::stop(){{QMutexLocker lock(&m_mutex);m_stopping=true;}m_pool.waitForDone();m_siteUploads.clear();m_pdfUploads.clear();m_sclUploads.clear();}
qsizetype EngineeringHttpApi::inFlight()const{QMutexLocker lock(&m_mutex);return m_generalInFlight+m_publishedPageInFlight;}
quint64 EngineeringHttpApi::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
QFuture<transport::HttpResponse> EngineeringHttpApi::setup(const transport::HttpRequest &r){return handle(r,Mode::Setup);}
QFuture<transport::HttpResponse> EngineeringHttpApi::publicationImpact(const transport::HttpRequest &r){return handle(r,Mode::PublicationImpact);}
QFuture<transport::HttpResponse> EngineeringHttpApi::publishedPage(const transport::HttpRequest &r){return handle(r,Mode::PublishedPage);}
QFuture<transport::HttpResponse> EngineeringHttpApi::initialize(const transport::HttpRequest &r){return handle(r,Mode::Initialize);}
QFuture<transport::HttpResponse> EngineeringHttpApi::siteDraft(const transport::HttpRequest &r){return handle(r,Mode::SiteDraft);}
QFuture<transport::HttpResponse> EngineeringHttpApi::sitePublished(const transport::HttpRequest &r){return handle(r,Mode::SitePublished);}
QFuture<transport::HttpResponse> EngineeringHttpApi::siteUpload(const transport::HttpRequest &r){return handle(r,Mode::SiteUpload);}
QFuture<transport::HttpResponse> EngineeringHttpApi::siteSave(const transport::HttpRequest &r){return handle(r,Mode::SiteSave);}
QFuture<transport::HttpResponse> EngineeringHttpApi::siteOperation(const transport::HttpRequest &r){return handle(r,Mode::SiteOperation);}
QFuture<transport::HttpResponse> EngineeringHttpApi::save(const transport::HttpRequest &r){return handle(r,Mode::Save);}
QFuture<transport::HttpResponse> EngineeringHttpApi::stateDefaultsPage(const transport::HttpRequest &r){return handle(r,Mode::StateDefaultsPage);}
QFuture<transport::HttpResponse> EngineeringHttpApi::plan(const transport::HttpRequest &r){return handle(r,Mode::Plan);}
QFuture<transport::HttpResponse> EngineeringHttpApi::checkPointFile(const transport::HttpRequest &r){return handle(r,Mode::CheckPointFile);}
QFuture<transport::HttpResponse> EngineeringHttpApi::generate(const transport::HttpRequest &r){return handle(r,Mode::Generate);}
QFuture<transport::HttpResponse> EngineeringHttpApi::operation(const transport::HttpRequest &r){return handle(r,Mode::Operation);}
QFuture<transport::HttpResponse> EngineeringHttpApi::file(const transport::HttpRequest &r){return handle(r,Mode::File);}
QFuture<transport::HttpResponse> EngineeringHttpApi::uploadScl(const transport::HttpRequest &r){return handle(r,Mode::UploadScl);}
QFuture<transport::HttpResponse> EngineeringHttpApi::inspectScl(const transport::HttpRequest &r){return handle(r,Mode::InspectScl);}
QFuture<transport::HttpResponse> EngineeringHttpApi::uploadPdf(const transport::HttpRequest &r){return handle(r,Mode::UploadPdf);}
QFuture<transport::HttpResponse> EngineeringHttpApi::forwardBackup(const transport::HttpRequest &r, bool auxiliary){return handle(r,Mode::ForwardBackup, auxiliary);}
QFuture<transport::HttpResponse> EngineeringHttpApi::forwardBackupPreview(const transport::HttpRequest &r, bool auxiliary){return handle(r,Mode::ForwardBackupPreview, auxiliary);}
QFuture<transport::HttpResponse> EngineeringHttpApi::forwardBackupImport(const transport::HttpRequest &r, bool auxiliary){return handle(r,Mode::ForwardBackupImport, auxiliary);}
QFuture<transport::HttpResponse> EngineeringHttpApi::convertCad(const transport::HttpRequest &r){return handle(r,Mode::ConvertCad);}

QFuture<transport::HttpResponse> EngineeringHttpApi::staging(const transport::HttpRequest &r){return handle(r,Mode::Staging);}
QFuture<transport::HttpResponse> EngineeringHttpApi::startStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingStart);}
QFuture<transport::HttpResponse> EngineeringHttpApi::stepStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingStep);}
QFuture<transport::HttpResponse> EngineeringHttpApi::cancelStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingCancel);}
QFuture<transport::HttpResponse> EngineeringHttpApi::purgeStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingPurge);}
QFuture<transport::HttpResponse> EngineeringHttpApi::stagingPage(const transport::HttpRequest &r){return handle(r,Mode::StagingPage);}
QFuture<transport::HttpResponse> EngineeringHttpApi::decideStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingDecision);}
QFuture<transport::HttpResponse> EngineeringHttpApi::commitStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingCommit);}
QFuture<transport::HttpResponse> EngineeringHttpApi::verifyStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingVerify);}
QFuture<transport::HttpResponse> EngineeringHttpApi::prepareStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingPrepare);}
QFuture<transport::HttpResponse> EngineeringHttpApi::reviewStaging(const transport::HttpRequest &r){return handle(r,Mode::StagingReview);}
QFuture<transport::HttpResponse> EngineeringHttpApi::stagingOwners(const transport::HttpRequest &r){return handle(r,Mode::StagingOwners);}
QFuture<transport::HttpResponse> EngineeringHttpApi::inspection(const transport::HttpRequest &r){return handle(r,Mode::Inspection);}
QFuture<transport::HttpResponse> EngineeringHttpApi::startInspection(const transport::HttpRequest &r){return handle(r,Mode::InspectionStart);}
QFuture<transport::HttpResponse> EngineeringHttpApi::stepInspection(const transport::HttpRequest &r){return handle(r,Mode::InspectionStep);}
QFuture<transport::HttpResponse> EngineeringHttpApi::cancelInspection(const transport::HttpRequest &r){return handle(r,Mode::InspectionCancel);}

QFuture<transport::HttpResponse> EngineeringHttpApi::handle(const transport::HttpRequest &request,Mode mode,bool auxiliaryBackup) {
    const bool stagingMode=mode==Mode::Staging||mode==Mode::StagingStart||mode==Mode::StagingStep||mode==Mode::StagingCancel||mode==Mode::StagingPurge||mode==Mode::StagingPage||mode==Mode::StagingDecision||mode==Mode::StagingReview||mode==Mode::StagingOwners||mode==Mode::StagingPrepare||mode==Mode::StagingVerify||mode==Mode::StagingCommit;
    const bool inspecting=stagingMode||mode==Mode::Inspection||mode==Mode::InspectionStart||mode==Mode::InspectionStep||mode==Mode::InspectionCancel;
    const bool site=mode==Mode::SiteUpload||mode==Mode::SiteDraft||mode==Mode::SitePublished||mode==Mode::SiteSave||mode==Mode::SiteOperation;
    if(site&&m_fixedBusiness!="auxiliary")return ready(denied(responseContext(request)));
    if(mode==Mode::SiteUpload&&request.body.size()>2*1024*1024)
        return ready(publicError(responseContext(request),413,"SITE_CHUNK_TOO_LARGE",QStringLiteral("每个模型分块最多 1 MiB")));
    if(site&&request.body.size()>17*1024*1024)
        return ready(publicError(responseContext(request),413,"SITE_TOO_LARGE",QStringLiteral("现场模型请求超过 17 MiB")));
    const bool write=mode==Mode::SiteUpload||mode==Mode::SiteSave||(inspecting&&mode!=Mode::Inspection&&mode!=Mode::Staging&&mode!=Mode::StagingPage&&mode!=Mode::StagingOwners)||mode==Mode::Initialize||mode==Mode::Save||mode==Mode::Plan||mode==Mode::StateDefaultsPage||mode==Mode::CheckPointFile||mode==Mode::Generate||mode==Mode::ConvertCad||mode==Mode::UploadScl||mode==Mode::InspectScl||mode==Mode::UploadPdf||mode==Mode::ForwardBackupPreview||mode==Mode::ForwardBackupImport;
    QElapsedTimer requestElapsed;requestElapsed.start();
    const auto context=responseContext(request);
    if(write&&!originAllowed(request,m_policy))return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found||!canonicalToken(raw.value)){wipe(raw.value);auto r=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&r);return ready(r);}
    if(write){auto supplied=request.headers.value("x-csrf-token").toLatin1(),expected=csrfToken(raw.value);const bool valid=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
        if(!valid){wipe(raw.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    QMap<QString,QString> query;const bool paged=mode==Mode::PublishedPage||mode==Mode::StagingPage||mode==Mode::StagingOwners;
    bool validQuery=request.query.size()<=(paged?2048:512);
    const QSet<QString> requiredQuery=mode==Mode::SiteUpload?QSet<QString>{"projectId","revisionId","stationId"}:write?QSet<QString>{"projectId"}:(mode==Mode::Inspection||stagingMode)?QSet<QString>{"projectId","taskId"}:(mode==Mode::Operation||mode==Mode::SiteOperation)?QSet<QString>{"projectId","operationId"}:site?QSet<QString>{"projectId","revisionId","stationId"}:mode==Mode::File?QSet<QString>{"projectId","revisionId","fileId"}:QSet<QString>{"projectId","revisionId"};
    auto allowedQuery=requiredQuery;
    if(mode==Mode::SiteDraft||mode==Mode::SitePublished)allowedQuery.unite({"view","sha256","setupRowVersion"});
    if(mode==Mode::StagingPage)allowedQuery.unite({"limit","afterRow","status","text","expectedTaskRowVersion"});
    else if(mode==Mode::StagingOwners)allowedQuery.insert("expectedTaskRowVersion");
    else if(paged)allowedQuery.unite({"limit","afterPointId","channelId","equipmentId","text","expectedRevisionRowVersion","page","kind"});
    for(const auto &item:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){
        bool valid=equipment::isEquipmentIdentifier(item.second);
        if(paged&&item.first=="text"){
            valid=!item.second.isEmpty()&&item.second.size()<=128;
            for(const auto c:item.second)valid&=!c.isNull()&&c.unicode()>=32;
        }else if(mode==Mode::PublishedPage&&item.first=="page"){
            quint64 value=0;valid=item.second=="last"||(version(item.second,&value)&&value<=quint64(std::numeric_limits<int>::max()));
        }else if(mode==Mode::PublishedPage&&item.first=="kind"){
            valid=item.second=="signal"||item.second=="measurement"||item.second=="other";
        }else if(paged&&(item.first=="limit"||item.first=="expectedRevisionRowVersion"||item.first=="expectedTaskRowVersion"||item.first=="afterRow")){
            quint64 value=0;valid=version(item.second,&value)&&(item.first!="limit"||value<=100)&&(item.first!="afterRow"||value<=200000);
        }
        if(query.contains(item.first)||!allowedQuery.contains(item.first)||!valid){validQuery=false;break;}
        query.insert(item.first,item.second);
    }
    for(const auto &key:requiredQuery)validQuery&=query.contains(key);
    if(mode==Mode::SiteDraft||mode==Mode::SitePublished){
        quint64 setupVersion=0;
        if(query.contains("sha256")||query.contains("setupRowVersion"))
            validQuery&=!query.contains("view")&&hash(query.value("sha256"))&&version(query.value("setupRowVersion"),&setupVersion);
        else if(query.contains("view"))validQuery&=query.value("view")=="manifest";
    }
    if((mode==Mode::StagingPage||mode==Mode::StagingOwners)&&!query.contains("expectedTaskRowVersion"))validQuery=false;
    if(paged&&query.contains("afterPointId")&&!query.contains("expectedRevisionRowVersion"))validQuery=false;
    if(mode==Mode::PublishedPage&&((query.contains("page")&&query.contains("afterPointId"))||(query.contains("kind")&&!query.contains("page"))))validQuery=false;
    if(!validQuery||(write?(!contentTypeIsJson(request)||request.body.isEmpty()||request.body.size()>(inspecting?4096:mode==Mode::CheckPointFile?MaximumEngineeringFileBytes*4/3+16384:mode==Mode::InspectScl?4096:(mode==Mode::UploadPdf||mode==Mode::UploadScl)?2*1024*1024:MaximumBodyBytes)):!request.body.isEmpty())){
        wipe(raw.value);return ready(publicError(context,400,"ENGINEERING_REQUEST_INVALID",QStringLiteral("工程请求参数或容量无效")));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    // Keep admission and submission atomic with respect to stop() draining the pool.
    QMutexLocker admission(&m_mutex);
    const bool stopping=m_stopping;
    const qsizetype occupied=inFlightFor(mode);
    if(stopping || occupied>=MaximumInFlightPerClass){
        ++m_rejected;
        admission.unlock();
        wipe(raw.value);
        if(m_auditRecorder){
            identity::audit::AuditEvent event;event.actorId="anonymous";event.moduleId="engineering";
            event.action="task.queue.rejected";event.subjectType="audit";event.subjectId="engineering";
            event.outcome="failed";event.occurredAtUtc=QDateTime::currentDateTimeUtc();
            event.context.requestId=context.requestId;event.context.reasonCode=stopping?"TASK_POOL_STOPPING":"TASK_POOL_CAPACITY";
            event.context.sourceId="peer:"+QString::fromLatin1(QCryptographicHash::hash(request.peerAddress.toUtf8(),QCryptographicHash::Sha256).toHex());
            event.details={{"poolId",mode==Mode::PublishedPage?"engineering-published-page":"engineering"},
                {"capacity",int(MaximumInFlightPerClass)},{"inFlight",int(occupied)},
                {"requestMethod",write?"POST":"GET"},{"requestRoute",request.path.isEmpty()?QStringLiteral("/api/v1/engineering"):request.path},
                {"rejectionReason",stopping?"stopping":"capacity"},{"elapsedMs",int(qMin<qint64>(requestElapsed.elapsed(),1000000))}};
            try{m_auditRecorder(std::move(event));}catch(...){}
        }
        return ready(unavailableResponse(context,!stopping));
    }
    QString token=QString::fromLatin1(raw.value);wipe(raw.value);
    const auto sourceId=QStringLiteral("http.peer:")+QString::fromLatin1(QCryptographicHash::hash(request.peerAddress.toUtf8(),QCryptographicHash::Sha256).toHex());
    ++inFlightFor(mode);
    m_pool.start(QRunnable::create([this,promise,context,query,bodyBytes=request.body,sourceId,mode,site,write,inspecting,stagingMode,auxiliaryBackup,token=std::move(token),receivedAt=QDateTime::currentDateTimeUtc(),deadline=QDeadlineTimer(240000)]()mutable{
        struct End{EngineeringHttpApi *self;QString &token;Mode mode;bool active=true;
            void release(){if(active){QMutexLocker lock(&self->m_mutex);--self->inFlightFor(mode);active=false;}}
            ~End(){wipe(token);release();}}end{this,token,mode};
        auto current=[&](){ {QMutexLocker lock(&m_mutex);if(m_stopping||deadline.hasExpired())return identity::CurrentSessionResult{};}
            auto submitted=m_auth.submit(identity::CurrentSessionRequest{token,{},false});if(!submitted.accepted())return identity::CurrentSessionResult{};
            while(!submitted.result.isFinished()&&!deadline.hasExpired())QThread::msleep(2);
            return submitted.result.isFinished()?submitted.result.result():identity::CurrentSessionResult{};};
        const auto fixedBusiness = m_fixedBusiness;
        bool controlImport=false;
        const auto allowed=[&](const identity::CurrentSessionResult &session,const QString &projectId,bool change,bool download,bool published=false,bool forwardRead=false,bool forwardWrite=false) {
            if(site){
                if(!validSession(session))return false;
                QStringList permissions{"equipment.read"};
                if(mode==Mode::SitePublished)permissions.append("point.read");
                else permissions.append({"project.edit","point.edit"});
                if(mode==Mode::SiteUpload||mode==Mode::SiteSave||mode==Mode::SiteOperation)permissions.append({"equipment.edit","project.structure.edit"});
                identity::ResourceContext resource;resource.projectId=projectId;
                for(const auto &binding:session.success->authorization.bindings){
                    bool match=true;
                    for(const auto &permission:permissions)
                        match&=identity::AuthorizationEvaluator{}.allows(session.success->user.userId,{binding},permission,resource,session.evaluatedAtUtc);
                    if(match)return true;
                }
                return false;
            }
            return allowedEngineering(session,projectId,change,download,published,forwardRead,forwardWrite,fixedBusiness.isEmpty()||fixedBusiness=="central",fixedBusiness=="auxiliary",controlImport);
        };
        auto execute=[&]()->transport::HttpResponse{
            const auto projectId=query.value("projectId");const bool change=write||mode==Mode::Operation||inspecting,download=mode==Mode::File||mode==Mode::ForwardBackup;
            const bool backupRead=mode==Mode::ForwardBackup,backupWrite=mode==Mode::ForwardBackupPreview||mode==Mode::ForwardBackupImport;
            auto authorization=current();
            if(!validSession(authorization)){if(authorization.outcome==identity::CurrentSessionOutcome::InvalidSession){auto r=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&r);return r;}return unavailableResponse(context,false);}
            const auto impactAllowed=[&](const identity::CurrentSessionResult &session){
                if(!validSession(session))return false;
                identity::ResourceContext resource;resource.projectId=projectId;
                return identity::AuthorizationEvaluator{}.allows(session.success->user.userId,session.success->authorization.bindings,
                    QStringLiteral("project.publish"),resource,session.evaluatedAtUtc);
            };
            if(mode==Mode::PublicationImpact?!impactAllowed(authorization):
                !allowed(authorization,projectId,change,download,mode==Mode::PublishedPage,backupRead,backupWrite))return denied(context);
            auto invalid=[&](QString message=QStringLiteral("工程请求字段或版本无效")){return publicError(context,400,"ENGINEERING_REQUEST_INVALID",message);};
            if(mode==Mode::ForwardBackup||mode==Mode::ForwardBackupPreview||mode==Mode::ForwardBackupImport){
                if (fixedBusiness != (auxiliaryBackup ? "auxiliary" : "forward"))
                    return publicError(context,409,"ENGINEERING_BUSINESS_CONFLICT",QStringLiteral("备份类型与当前业务不一致"));
                const qsizetype archiveLimit = (auxiliaryBackup ? 140 : 64) * 1024 * 1024;
                auto backend=m_backend?m_backend():nullptr;if(!backend)return unavailableResponse(context,false);
                const auto actor=authorization.success->user.userId;
                QElapsedTimer checked;checked.start();bool authorized=true;
                auto recheck=[&](bool force=false){
                    if(force||checked.elapsed()>=250){const auto latest=current();
                        authorized=allowed(latest,projectId,backupWrite,backupRead,false,backupRead,backupWrite)
                            &&latest.success->user.userId==actor;checked.restart();}
                    return authorized&&!deadline.hasExpired();
                };
                ForwardConfigurationCaptureControl control;control.deadline=deadline;control.auxiliary=auxiliaryBackup;
                control.authorize=[&](QString *){return recheck();};
                QString error;
                if(mode==Mode::ForwardBackup){
                    const auto revisionId=query.value("revisionId");
                    auto loaded=backend->forwardBackupInventory(projectId,revisionId,control);if(!loaded)return storage(context,loaded.error());
                    const auto &inventory=loaded.value();
                    if(inventory.revision.status!=ProjectRevisionStatus::Draft
                        &&!(inventory.revision.status==ProjectRevisionStatus::Published&&inventory.project.activeRevisionId==revisionId))
                        return publicError(context,409,"FORWARD_BACKUP_REVISION_INVALID",QStringLiteral("请选择已保存草稿或当前发布配置"));
                    QTemporaryDir directory;if(!directory.isValid())return unavailableResponse(context,false);
                    ForwardConfigurationCaptureMetadata metadata;
                    metadata.packageId=QStringLiteral("backup-")+QUuid::createUuid().toString(QUuid::WithoutBraces);
                    metadata.producerVersion="1";metadata.sourceDeploymentId="local";metadata.sourceIdentityDomainId="local";
                    metadata.authzVersion=QString::number(authorization.success->user.authzVersion);metadata.snapshotTimeUtc=QDateTime::currentDateTimeUtc();
                    const auto path=directory.filePath("configuration.zip");
                    if(!writeForwardConfigurationZip(path,inventory,metadata,control,&error))return unavailableResponse(context,false);
                    QFile zip(path);if(!zip.open(QIODevice::ReadOnly))return unavailableResponse(context,false);
                    if(zip.size()>archiveLimit)return publicError(context,422,"BACKUP_SIZE_LIMIT",QStringLiteral("备份超过单文件传输上限"));
                    transport::HttpResponse response;response.contentType="application/zip";response.body=zip.readAll();
                    if(response.body.size()!=zip.size()||!recheck(true))return denied(context);
                    identity::audit::AuditEvent event;event.projectId=projectId;event.actorId=actor;event.action=auxiliaryBackup?"project.auxiliaryBackup.export":"project.forwardBackup.export";
                    event.subjectType="project";event.subjectId=projectId;event.outcome="success";event.moduleId="engineering";
                    event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context.requestId=context.requestId;
                    event.context.sourceId=sourceId;event.context.sessionId=authorization.success->session.sessionId;
                    event.context.authzVersion=authorization.success->user.authzVersion;event.context.configRevision=revisionId;
                    if(!m_auditRecorder||!identity::audit::validateAuditEvent(event)||!m_auditRecorder(std::move(event)))return unavailableResponse(context,false);
                    response.headers.push_back({"Content-Disposition",auxiliaryBackup?"attachment; filename=\"auxiliary-project.zip\"":"attachment; filename=\"forward-configuration.zip\""});return response;
                }
                const auto document=QJsonDocument::fromJson(bodyBytes);if(!document.isObject())return invalid();const auto body=document.object();
                QSet<QString> required{"schemaVersion","projectId","revisionId","zipBase64"};
                if(mode==Mode::ForwardBackupImport)required.unite({"operationId","expectedProjectRowVersion","expectedRevisionRowVersion","expectedSetupRowVersion","zipSha256","nodeMap"});
                const auto revisionId=body.value("revisionId").toString();
                const bool projectOnly=auxiliaryBackup&&body.value("revisionId").isString()&&revisionId.isEmpty();
                if(!fields(body,required)||body.value("schemaVersion")!="1"||body.value("projectId")!=projectId
                    ||(!projectOnly&&!equipment::isEquipmentIdentifier(revisionId))||!body.value("zipBase64").isString())return invalid();
                const auto encoded=body.value("zipBase64").toString().toLatin1();
                if(encoded.isEmpty()||encoded.size()>((archiveLimit+2)/3)*4)return invalid(QStringLiteral("压缩包超过允许大小"));
                const auto bytes=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
                if(bytes.isEmpty()||bytes.size()>archiveLimit||bytes.toBase64()!=encoded)return invalid(QStringLiteral("压缩包内容无效"));
                const auto digest=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
                QBuffer input;input.setData(bytes);input.open(QIODevice::ReadOnly);ForwardBackupInventory source;QDateTime backupTime;
                if(!readForwardConfigurationZip(input,control,&source,&error,&backupTime))
                    return publicError(context,422,"FORWARD_BACKUP_INVALID",QStringLiteral("压缩包损坏、缺少内容或版本不兼容"));
                auto loaded=backend->inputState(projectId,revisionId);if(!loaded)return storage(context,loaded.error());auto target=loaded.value();
                if(mode==Mode::ForwardBackupPreview){
                    QJsonObject targetSetup;
                    const bool targetValid=decodeEngineeringSetup(target.setup.setupJson,&targetSetup);
                    if(targetSetup.value("historyRecordingEnabled")==QJsonValue(false))targetSetup.remove("historyRecordingEnabled");
                    if (auxiliaryBackup && (projectOnly
                        ? target.project.status!=ProjectStatus::PendingActivation||!target.project.activeRevisionId.isEmpty()
                        : (target.setup.rowVersion && (!targetValid || targetSetup["scheme"]!="auxiliary")) || target.project.status==ProjectStatus::Disabled
                            || (target.revision.status!=ProjectRevisionStatus::Draft && target.project.activeRevisionId!=revisionId)))
                        return publicError(context,409,"AUXILIARY_RESTORE_TARGET_INVALID",QStringLiteral("当前工程版本已变化，请重新读取后还原"));
                    if(!auxiliaryBackup && (target.revision.status!=ProjectRevisionStatus::Draft||!target.project.activeRevisionId.isEmpty()
                        ||target.channelCount||target.pointCount||target.screenCount||!targetValid
                        ||targetSetup!=emptyEngineeringSetup(projectId,u"forward")))
                        return publicError(context,409,"FORWARD_IMPORT_TARGET_NOT_EMPTY",QStringLiteral("只能导入尚未发布的空白工程草稿"));
                    auto nodes=auxiliaryConfigurationNodes(source);QHash<QString,QString> channelNodes;QJsonObject nodeLabels;auto addNode=[&](QString node){if(!node.isEmpty()&&node!="unassigned")nodes.insert(node);};
                    for(const auto &channel:source.channels){addNode(channel.nodeId);channelNodes.insert(channel.channelId,channel.nodeId);}
                    QJsonObject setup;if(!decodeEngineeringSetup(source.setup.setupJson,&setup))return unavailableResponse(context,false);
                    for(const auto &entry:setup.value("sources").toArray()){const auto item=entry.toObject();addNode(item.value("nodeId").toString());
                        const auto prior=channelNodes.value(item.value("channelId").toString());
                        if(item.value("nodeId").toString().isEmpty()&&(prior.isEmpty()||prior=="unassigned")&&!item.value("files").toArray().isEmpty()){
                            const auto key=forwardImportUnresolvedNodeKey(item.value("channelId").toString());if(key.isEmpty())return unavailableResponse(context,false);
                            nodes.insert(key);nodeLabels.insert(key,QStringLiteral("未指定节点的通道：")+item.value("name").toString());}
                        for(const auto &file:item.value("files").toArray())addNode(file.toObject().value("defaults").toObject().value("nodeId").toString());}
                    const auto generated=setup.value("generated").toObject().value("channels").toObject();
                    for(auto i=generated.begin();i!=generated.end();++i)addNode(i.value().toObject().value("nodeId").toString());
                    QJsonArray destinations;if(source.forwarding){ForwardingConfiguration config;if(!decodeForwardingConfiguration(source.forwarding->configurationJson,&config))return unavailableResponse(context,false);
                        for(const auto &d:config.destinations){addNode(d.nodeId);destinations.append(QJsonObject{{"id",d.destinationId},{"name",d.name},{"nodeId",d.nodeId}});}}
                    auto sourceNodes=nodes.values();sourceNodes.sort();auto targetNodes=m_nodes?m_nodes(projectId):QStringList{};targetNodes.removeDuplicates();targetNodes.sort();
                    QJsonArray sourceArray,targetArray;for(const auto &n:sourceNodes)sourceArray.append(n);for(const auto &n:targetNodes)if(equipment::isEquipmentIdentifier(n)&&n!="unassigned")targetArray.append(n);
                    if(!recheck(true))return denied(context);
                    return transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"revisionId",revisionId},{"sourceProject",source.project.name},{"sourceProjectId",source.project.projectId},
                        {"backupTimeUtc",backupTime.toString(Qt::ISODateWithMs)},{"channelCount",int(source.channels.size())},{"pointCount",int(source.points.size())},
                        {"screenCount",source.auxiliary?int(source.auxiliary->screens.size()):0},{"alarmCount",source.auxiliary?int(source.auxiliary->alarms.size()):0},
                        {"controlCount",source.auxiliary && source.auxiliary->controls?int(source.auxiliary->controls->targets.size()):0},
                        {"destinations",destinations},{"sourceNodes",sourceArray},{"sourceNodeLabels",nodeLabels},{"targetNodes",targetArray},{"zipSha256",QString::fromLatin1(digest)},
                        {"projectRowVersion",QString::number(target.project.rowVersion)},{"revisionRowVersion",QString::number(target.revision.rowVersion)},{"setupRowVersion",QString::number(target.setup.rowVersion)}});
                }
                quint64 projectVersion=0,revisionVersion=0,setupVersion=0;const auto operationId=body.value("operationId").toString();
                if(!equipment::isEquipmentIdentifier(operationId)||!version(body["expectedProjectRowVersion"],&projectVersion)
                    ||!version(body["expectedRevisionRowVersion"],&revisionVersion,projectOnly)||!version(body["expectedSetupRowVersion"],&setupVersion,auxiliaryBackup)
                    ||(projectOnly&&(revisionVersion!=0||setupVersion!=0))
                    ||!hash(body["zipSha256"])||body["zipSha256"].toString().toLatin1()!=digest||!body["nodeMap"].isObject())return invalid();
                const auto registered=m_nodes?m_nodes(projectId):QStringList{};QHash<QString,QString> nodeMap;const auto map=body["nodeMap"].toObject();
                for(auto it=map.begin();it!=map.end();++it){const auto node=it.value().toString();
                    if(!equipment::isEquipmentIdentifier(it.key())||!it.value().isString()||!registered.contains(node)||node=="unassigned")return invalid(QStringLiteral("目标节点无效或不属于当前工程"));nodeMap.insert(it.key(),node);}
                target.project.rowVersion=projectVersion;target.revision.rowVersion=revisionVersion;target.setup.rowVersion=setupVersion;
                EngineeringWriteContext c;c.operationId=operationId;c.actorUserId=actor;c.requestSha256=forwardImportRequestSha256(target,digest,nodeMap,auxiliaryBackup);
                if(c.requestSha256.isEmpty())return invalid();
                c.auditContext.requestId=context.requestId;c.auditContext.sourceId=sourceId;c.auditContext.sessionId=authorization.success->session.sessionId;c.auditContext.authzVersion=authorization.success->user.authzVersion;
                c.authorize=[&]{if(!recheck(true))return false;const auto latest=m_nodes?m_nodes(projectId):QStringList{};for(const auto &n:nodeMap)if(!latest.contains(n))return false;return true;};
                auto result=backend->importForwardConfiguration(target,source,digest,nodeMap,c);if(!result)return storage(context,result.error());
                const auto &r=result.value().operation;
                if(!validateEngineeringOperationRecord(r)||r.projectId!=projectId||r.revisionId!=(auxiliaryBackup?operationId:revisionId)||r.operationId!=operationId||r.actorUserId!=actor||r.action!=(auxiliaryBackup?"initialize":"forwardImport")||r.requestSha256!=c.requestSha256)return unavailableResponse(context,false);
                return transport::HttpResponse::json(receipt(r,result.value().replayed));
            }
            const auto uploadOwner=QString::fromLatin1(QCryptographicHash::hash((projectId+":"+authorization.success->session.sessionId+":"+authorization.success->user.userId+":"+QString::number(authorization.success->user.authzVersion)).toUtf8(),QCryptographicHash::Sha256).toHex());
            const auto siteOwner=[&](const QString &revision,const QString &station){
                // Identifiers can contain colons. Separate those components unambiguously.
                return uploadOwner+"/"+revision+"/"+station;
            };
            if(mode==Mode::SiteUpload){
                const auto part=QJsonDocument::fromJson(bodyBytes).object();
                if(part.value("projectId")!=projectId||part.value("fileId")!=part.value("sha256"))return invalid();
                const auto result=m_siteUploads.append(siteOwner(query.value("revisionId"),query.value("stationId")),part);
                if(result.status!=200){
                    auto code=result.code;
                    code.replace("PDF_UPLOAD","SITE_UPLOAD").replace("GLB_UPLOAD","SITE_UPLOAD");
                    return publicError(context,result.status,code,result.status==429
                        ?QStringLiteral("模型临时上传空间已满，请稍后重试"):QStringLiteral("模型分块或上传会话无效，请重新上传"));
                }
                return transport::HttpResponse::json(result.body);
            }
            if(mode==Mode::UploadScl || mode==Mode::InspectScl) {
                const auto body=QJsonDocument::fromJson(bodyBytes).object();
                if(body["projectId"]!=projectId || body["schemaVersion"]!="1")return invalid();
                if(mode==Mode::UploadScl) {
                    const auto result=m_sclUploads.append(uploadOwner,body);
                    if(!allowed(current(),projectId,true,false))return denied(context);
                    if(result.status!=200)return publicError(context,result.status,QString(result.code).replace("PDF_","SCL_"),QStringLiteral("SCL 分块内容、偏移或摘要无法核验"));
                    return transport::HttpResponse::json(result.body);
                }
                if(!fields(body,{"schemaVersion","projectId","uploadId","fileId","sha256","ied","accessPoint","offset","report","revisionId"})
                    ||(body["uploadId"].toString().isEmpty()?!equipment::isEquipmentIdentifier(body["revisionId"].toString()):!equipment::isEquipmentIdentifier(body["uploadId"].toString()))||!equipment::isEquipmentIdentifier(body["fileId"].toString())
                    ||!hash(body["sha256"])||!body["ied"].isString()||!body["accessPoint"].isString()||!body["report"].isString()
                    ||body["offset"].toInteger(-1)<0||body["offset"].toInteger()>100000)return invalid();
                QByteArray bytes;
                if(body["uploadId"].toString().isEmpty()) {
                    auto backend=m_backend?m_backend():nullptr;if(!backend)return unavailableResponse(context,false);
                    const auto state=backend->inputState(projectId,body["revisionId"].toString());
                    if(!state)return storage(context,state.error());
                    const auto original=QJsonDocument::fromJson(state.value().setup.setupJson).object()["sclOriginals"].toObject().value(body["sha256"].toString()).toObject();
                    if(original.isEmpty()||original["fileId"]!=body["fileId"])return invalid();
                    bytes=unpackStationScl(original);
                } else {
                    const auto raw=m_sclUploads.resolve(uploadOwner,body["uploadId"].toString(),body["fileId"].toString(),body["sha256"].toString());
                    if(raw.status!=200)return publicError(context,raw.status,"SCL_UPLOAD_UNAVAILABLE",QStringLiteral("请重新选择原始 SCL 文件"));
                    bytes=raw.bytes;
                }
                const auto cat=inspectStationScl(bytes,body["ied"].toString(),body["accessPoint"].toString());
                if(!cat.error.isEmpty())return publicError(context,422,"SCL_CATALOG_INVALID",cat.error);
                const int offset=body["offset"].toInt();const auto report=body["report"].toString();
                QJsonObject reply{{"schemaVersion","1"},{"projectId",projectId},{"sha256",body["sha256"]},{"ied",body["ied"]},{"accessPoint",body["accessPoint"]},{"offset",offset}};
                QJsonArray page;int total=0;
                if(body["ied"].toString().isEmpty()) {
                    for(const auto &v:cat.devices){if(total>=offset&&page.size()<100)page.append(v);++total;}
                    reply["devices"]=page;
                } else {
                    reply["reports"]=cat.reports;
                    for(const auto &v:cat.points) {
                        if(!report.isEmpty()&&!v.toObject()["reports"].toArray().contains(report))continue;
                        if(total>=offset&&page.size()<100)page.append(v);
                        ++total;
                    }
                    reply["points"]=page;
                }
                reply["total"]=total;
                if(!allowed(current(),projectId,true,false))return denied(context);
                return transport::HttpResponse::json(reply);
            }
            if(mode==Mode::UploadPdf){
                if(!m_pdfReader)return publicError(context,503,"PDF_READER_UNAVAILABLE",QStringLiteral("PDF导入服务尚未启用"));
                const auto parsed=QJsonDocument::fromJson(bodyBytes);if(!parsed.isObject()||parsed.object().value("projectId")!=projectId)return invalid();
                const auto result=m_pdfUploads.append(uploadOwner,parsed.object());
                if(!allowed(current(),projectId,true,false))return denied(context);
                if(result.status!=200)return publicError(context,result.status,result.code,QStringLiteral("PDF分块上传未完成，内容、顺序、容量或当前授权无法核验"));
                return transport::HttpResponse::json(result.body);
            }
            if(mode==Mode::CheckPointFile){
                if(!fixedBusiness.isEmpty()&&fixedBusiness!="forward"&&fixedBusiness!="central"&&fixedBusiness!="auxiliary")return publicError(context,409,"ENGINEERING_BUSINESS_CONFLICT",QStringLiteral("当前业务不支持此点表检查"));
                const auto parsed=QJsonDocument::fromJson(bodyBytes);auto value=parsed.object();
                const auto preview=value.take("preview");
                if(!parsed.isObject()||!fields(value,{"schemaVersion","projectId","channelId","file"})
                    ||value["schemaVersion"]!="1"||value["projectId"]!=projectId
                    ||!equipment::isEquipmentIdentifier(value["channelId"].toString())||!value["file"].isObject())return invalid();
                const auto file=value["file"].toObject();QString validation;
                if(!preview.isUndefined()){
                    auto page=engineeringPointFilePreview(file,value["channelId"].toString(),preview.toObject(),&validation);
                    if(!allowed(current(),projectId,true,false))return denied(context);
                    if(page.isEmpty())return publicError(context,422,"ENGINEERING_POINT_FILE_INVALID",validation);
                    page["projectId"]=projectId;
                    return transport::HttpResponse::json(page);
                }
                const auto plan=planEngineeringPointFile(file,value["channelId"].toString(),&validation);
                if(!validation.isEmpty())return publicError(context,422,"ENGINEERING_POINT_FILE_INVALID",validation);
                auto report=engineeringPointFileCheck(plan,file,value["channelId"].toString());
                report["projectId"]=projectId;
                return transport::HttpResponse::json(report);
            }
            if(mode==Mode::ConvertCad){
                if(fixedBusiness=="central")return publicError(context,409,"ENGINEERING_CAD_UNSUPPORTED",QStringLiteral("集控业务不支持 CAD 导入"));
                if(bodyBytes.size()>integration::cad::MaximumDwgBytes*4/3+4096)return publicError(context,422,"CAD_INPUT_INVALID",QStringLiteral("DWG 原件不能超过 2 MiB"));
                const auto parsed=QJsonDocument::fromJson(bodyBytes);const auto value=parsed.object();
                if(!parsed.isObject()||!fields(value,{"schemaVersion","projectId","sourceSha256","contentBase64"})
                    ||value.value("schemaVersion")!="1"||value.value("projectId")!=projectId||!hash(value.value("sourceSha256"))||!value.value("contentBase64").isString())return invalid();
                const auto encoded=value.value("contentBase64").toString().toLatin1();
                const auto input=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
                if(input.toBase64()!=encoded||!integration::cad::supportedDwgHeader(input)
                    ||QCryptographicHash::hash(input,QCryptographicHash::Sha256).toHex()!=value.value("sourceSha256").toString().toLatin1())
                    return publicError(context,422,"CAD_INPUT_INVALID",QStringLiteral("DWG 内容、版本或摘要无效；请使用 2000～2018 格式原图"));
                if(!m_dwgConverter)return publicError(context,503,"CAD_CONVERTER_UNAVAILABLE",QStringLiteral("服务器尚未启用 DWG 转换，请联系管理员或先导出 ASCII DXF"));
                const auto converted=m_dwgConverter(input,[&]{return allowed(current(),projectId,true,false);});
                if(converted.status!=200){
                    const auto message=converted.status==403?QStringLiteral("工程授权已变化"):converted.status==429?QStringLiteral("DWG 转换正在处理其他文件，请稍后重试"):
                        converted.status==504?QStringLiteral("DWG 转换超时，请先裁剪图纸后重试"):converted.status==503?QStringLiteral("DWG 转换工具不可用，请联系管理员"):
                        converted.code=="CAD_OUTPUT_LIMIT"?QStringLiteral("转换后的 DXF 超过 8 MiB，请先裁剪图纸"):QStringLiteral("DWG 转换失败，请检查文件是否损坏或加密，并在 CAD 中另存后重试");
                    return publicError(context,converted.status,converted.code,message);
                }
                if(converted.dxf.isEmpty()||converted.dxf.size()>integration::cad::MaximumConvertedDxfBytes)return unavailableResponse(context,false);
                return transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"sourceSha256",value.value("sourceSha256")},
                    {"format","dxf"},{"sha256",QString::fromLatin1(QCryptographicHash::hash(converted.dxf,QCryptographicHash::Sha256).toHex())},{"contentBase64",QString::fromLatin1(converted.dxf.toBase64())}});
            }
            if(stagingMode){
                if(!fixedBusiness.isEmpty()&&fixedBusiness!="central"&&fixedBusiness!="forward")return publicError(context,409,"ENGINEERING_BUSINESS_CONFLICT",QStringLiteral("当前业务不支持候选暂存"));
                auto backend=m_backend?m_backend():nullptr;if(!backend)return unavailableResponse(context,false);
                QJsonObject body;QString taskId=query.value("taskId");quint64 expected=0;
                if(write){const auto doc=QJsonDocument::fromJson(bodyBytes);body=doc.object();QSet<QString> keys=mode==Mode::StagingStart?QSet<QString>{"schemaVersion","projectId","inspectionId","taskId"}:QSet<QString>{"schemaVersion","projectId","taskId","expectedTaskRowVersion"};if(mode==Mode::StagingDecision)keys.unite({"pointId","choice","ownerEquipmentId"});taskId=body["taskId"].toString();
                    if(!doc.isObject()||!fields(body,keys)||body["schemaVersion"]!="1"||body["projectId"]!=projectId||!equipment::isEquipmentIdentifier(taskId))return invalid();
                    if(mode==Mode::StagingDecision&&(!equipment::isEquipmentIdentifier(body["pointId"].toString())||!QStringList{"auto","keep_current","use_source","delete"}.contains(body["choice"].toString())||!body["ownerEquipmentId"].isString()||(!body["ownerEquipmentId"].toString().isEmpty()&&!equipment::isEquipmentIdentifier(body["ownerEquipmentId"].toString()))))return invalid();
                    if(mode==Mode::StagingStart){if(!equipment::isEquipmentIdentifier(body["inspectionId"].toString()))return invalid();}else if(!version(body["expectedTaskRowVersion"],&expected))return invalid();
                }
                auto response=[&](const EngineeringStagingTask &task){if(task.actorUserId!=authorization.success->user.userId)return denied(context);if(task.projectId!=projectId||task.taskId!=taskId||EngineeringStagingPackageCodec::encode(task).isEmpty())return unavailableResponse(context,false);return transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"task",engineeringStagingJson(task)}});};
                if(!write){auto found=backend->staging(projectId,taskId);if(!found)return storage(context,found.error());if(!found.value())return publicError(context,404,"ENGINEERING_STAGING_MISSING",QStringLiteral("候选任务不存在"));if(found.value()->actorUserId!=authorization.success->user.userId)return denied(context);
                    if(mode==Mode::Staging)return response(*found.value());
                    if(mode==Mode::StagingOwners){const auto version=query.value("expectedTaskRowVersion").toULongLong();if(found.value()->rowVersion!=version)return publicError(context,409,"ENGINEERING_REVIEW_CONFLICT",QStringLiteral("任务版本已变化"));auto owners=backend->stagingOwners(projectId,taskId,version);if(!owners)return storage(context,owners.error());return transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"task",engineeringStagingJson(*found.value())},{"owners",owners.value()}});}
                    EngineeringStagingPageQuery filter;filter.expectedVersion=query.value("expectedTaskRowVersion").toULongLong();filter.afterRow=query.value("afterRow").toInt();filter.limit=query.value("limit",QStringLiteral("50")).toInt();filter.status=query.value("status");filter.text=query.value("text");
                    auto page=backend->stagingPage(projectId,taskId,filter);if(!page)return storage(context,page.error());if(page.value().task.actorUserId!=authorization.success->user.userId)return denied(context);
                    return transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"task",engineeringStagingJson(page.value().task)},{"rows",page.value().rows},{"total",page.value().total},{"nextAfterRow",page.value().nextAfterRow?QJsonValue(page.value().nextAfterRow):QJsonValue(QJsonValue::Null)}});
                }
                EngineeringWriteContext c;c.operationId=taskId;c.actorUserId=authorization.success->user.userId;c.requestSha256=engineeringDigest(body);c.auditContext.requestId=context.requestId;c.auditContext.sourceId=sourceId;c.auditContext.sessionId=authorization.success->session.sessionId;c.auditContext.authzVersion=authorization.success->user.authzVersion;
                c.authorize=[&]{const auto latest=current();return allowed(latest,projectId,true,false)&&latest.success->user.userId==c.actorUserId;};
                if(mode==Mode::StagingStart){auto result=backend->startStaging(projectId,body["inspectionId"].toString(),c);return result?response(result.value()):storage(context,result.error());}
                if(mode==Mode::StagingDecision){auto result=backend->decideStaging(projectId,taskId,expected,body["pointId"].toString(),body["choice"].toString(),body["ownerEquipmentId"].toString(),c);return result?response(result.value()):storage(context,result.error());}
                if(mode==Mode::StagingCommit){auto result=backend->commitStaging(projectId,taskId,expected,c);return result?response(result.value()):storage(context,result.error());}
                if(mode==Mode::StagingVerify){auto result=backend->verifyStaging(projectId,taskId,expected,c);return result?response(result.value()):storage(context,result.error());}
                if(mode==Mode::StagingPrepare){auto result=backend->prepareStaging(projectId,taskId,expected,c);return result?response(result.value()):storage(context,result.error());}
                if(mode==Mode::StagingReview){auto result=backend->reviewStaging(projectId,taskId,expected,c);return result?response(result.value()):storage(context,result.error());}
                const auto action=mode==Mode::StagingCancel?u"cancel":mode==Mode::StagingPurge?u"purge":u"step";
                auto result=backend->stepStaging(projectId,taskId,expected,action,c);return result?response(result.value()):storage(context,result.error());
            }
            if(inspecting){
                if(!fixedBusiness.isEmpty()&&fixedBusiness!="central"&&fixedBusiness!="forward")return publicError(context,409,"ENGINEERING_BUSINESS_CONFLICT",QStringLiteral("当前业务不支持分批检查资料"));
                auto backend=m_backend?m_backend():nullptr;if(!backend)return unavailableResponse(context,false);
                QJsonObject body;QString taskId=query.value("taskId");quint64 expectedTask=0,expectedSetup=0,expectedRevision=0;
                if(write){const auto doc=QJsonDocument::fromJson(bodyBytes);body=doc.object();
                    const QSet<QString> keys=mode==Mode::InspectionStart?QSet<QString>{"schemaVersion","projectId","revisionId","taskId","expectedSetupRowVersion","expectedRevisionRowVersion"}:QSet<QString>{"schemaVersion","projectId","taskId","expectedTaskRowVersion"};
                    taskId=body["taskId"].toString();
                    if(!doc.isObject()||!fields(body,keys)||body["schemaVersion"]!="1"||body["projectId"]!=projectId||!equipment::isEquipmentIdentifier(taskId))return invalid();
                    if(mode==Mode::InspectionStart){if(!equipment::isEquipmentIdentifier(body["revisionId"].toString())||!version(body["expectedSetupRowVersion"],&expectedSetup)||!version(body["expectedRevisionRowVersion"],&expectedRevision))return invalid();}
                    else if(!version(body["expectedTaskRowVersion"],&expectedTask))return invalid();
                }
                auto response=[&](const EngineeringInspectionTask &task){
                    if(task.projectId!=projectId||task.taskId!=taskId||EngineeringInspectionPackageCodec::encode(task).isEmpty())return unavailableResponse(context,false);
                    if(task.actorUserId!=authorization.success->user.userId)return denied(context);
                    return transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"task",engineeringInspectionJson(task)}});
                };
                if(!write){auto found=backend->inspection(projectId,taskId);if(!found)return storage(context,found.error());if(!found.value())return publicError(context,404,"ENGINEERING_INSPECTION_MISSING",QStringLiteral("检查任务尚不存在"));return response(*found.value());}
                EngineeringWriteContext c;c.operationId=taskId;c.actorUserId=authorization.success->user.userId;c.requestSha256=engineeringDigest(body);
                c.auditContext.requestId=context.requestId;c.auditContext.sourceId=sourceId;c.auditContext.sessionId=authorization.success->session.sessionId;c.auditContext.authzVersion=authorization.success->user.authzVersion;
                c.authorize=[&]{const auto latest=current();return allowed(latest,projectId,true,false)&&latest.success->user.userId==c.actorUserId;};
                if(mode==Mode::InspectionStart){
                    auto input=backend->inputState(projectId,body["revisionId"].toString());if(!input)return storage(context,input.error());
                    if(input.value().setup.rowVersion!=expectedSetup||input.value().revision.rowVersion!=expectedRevision)return publicError(context,409,"ENGINEERING_VERSION_CONFLICT",QStringLiteral("资料版本已变化，请重新读取"));
                    auto result=backend->startInspection(input.value(),c);return result?response(result.value()):storage(context,result.error());
                }
                auto result=backend->stepInspection(projectId,taskId,expectedTask,mode==Mode::InspectionCancel,c);
                return result?response(result.value()):storage(context,result.error());
            }
            QJsonObject body;QString revisionId=query.value("revisionId"),operationId;quint64 expectedRevision=0,expectedSetup=0,expectedProject=0;
            if(write){QJsonParseError error;const auto parsed=QJsonDocument::fromJson(bodyBytes,&error);
                if(error.error!=QJsonParseError::NoError||!parsed.isObject())return invalid();body=parsed.object();
                QSet<QString> required{"schemaVersion","projectId","revisionId"};
                if(mode==Mode::Initialize)required.unite({"operationId","expectedProjectRowVersion","name","scheme"});
                if(mode==Mode::Initialize&&body.contains("stationInfo")){required.insert("stationInfo");if(!body.value("stationInfo").isObject()||!validateStationInfo(body.value("stationInfo").toObject())||body.value("stationInfo").toObject().value("name")!=body.value("name"))return invalid();}
                if(mode==Mode::SiteSave)required.unite({"operationId","expectedRevisionRowVersion","expectedSetupRowVersion","stationId","model"});
                if(mode==Mode::Save)required.unite({"operationId","expectedRevisionRowVersion","expectedSetupRowVersion","setup"});
                if(mode==Mode::StateDefaultsPage)required.unite({"expectedRevisionRowVersion","expectedSetupRowVersion","page","limit","channelId","category","text","expectedPreviewSha256"});
                if(mode==Mode::Plan){required.unite({"expectedRevisionRowVersion","expectedSetupRowVersion"});if(body.contains("detail")){required.insert("detail");if(body.value("detail")!="automatic")return invalid();}}
                if((mode==Mode::Plan||mode==Mode::Generate)&&body.contains("stage")){required.insert("stage");if(!(mode==Mode::Plan?QSet<QString>{"structure","runtime","layout","locations"}:QSet<QString>{"layout","locations"}).contains(body.value("stage").toString()))return invalid();}
                if((mode==Mode::Plan||mode==Mode::Generate)&&body.value("stage")=="locations"){required.insert("stationId");if(!equipment::isEquipmentIdentifier(body.value("stationId").toString())||body.contains("detail"))return invalid();}
                if((mode==Mode::Plan||mode==Mode::Generate)&&body.value("stage")=="locations"&&body.contains("locationPages")){
                    required.insert("locationPages");const auto pages=body.value("locationPages").toArray();QSet<QString> keys;
                    if(!body.value("locationPages").isArray()||pages.isEmpty()||pages.size()>screens::MaximumRevisionScreens)return invalid();
                    for(const auto &value:pages){const auto page=value.toObject();const auto number=page.value("page");const auto key=page.value("fileId").toString()+":"+QString::number(number.toInt());
                        if(!value.isObject()||!fields(page,{"fileId","page"})||!equipment::isEquipmentIdentifier(page.value("fileId").toString())||!number.isDouble()||number.toDouble()!=number.toInt()||number.toInt()<1||number.toInt()>64||keys.contains(key))return invalid();keys.insert(key);}
                }
                if(mode==Mode::Generate)required.unite({"operationId","expectedRevisionRowVersion","expectedSetupRowVersion","planSha256","planToken","planCreatedAtUtc"});
                revisionId=body.value("revisionId").toString();operationId=body.value("operationId").toString();
                if(!fields(body,required)||body.value("schemaVersion")!="1"||body.value("projectId")!=projectId||!equipment::isEquipmentIdentifier(revisionId))return invalid();
                if(mode!=Mode::Plan&&mode!=Mode::StateDefaultsPage&&!equipment::isEquipmentIdentifier(operationId))return invalid();
                if(mode==Mode::StateDefaultsPage){
                    const auto p=body.value("page"),limit=body.value("limit");
                    if((p!=QStringLiteral("last")&&(!p.isDouble()||p.toDouble()<1||p.toDouble()>std::numeric_limits<int>::max()||p.toDouble()!=p.toInt()))
                        ||!limit.isDouble()||limit.toInt()<1||limit.toInt()>100||limit.toDouble()!=limit.toInt()
                        ||!body["channelId"].isString()||(!body["channelId"].toString().isEmpty()&&!equipment::isEquipmentIdentifier(body["channelId"].toString()))
                        ||!body["category"].isString()||!QStringList{"","fault","alarm","disconnect","action","switch_position"}.contains(body["category"].toString())
                        ||!body["text"].isString()||body["text"].toString().size()>128||!body["expectedPreviewSha256"].isString()
                        ||(!body["expectedPreviewSha256"].toString().isEmpty()&&!hash(body["expectedPreviewSha256"])))return invalid();
                    for(const auto c:body["text"].toString())if(c.isNull()||c.unicode()<32)return invalid();
                    if(p!=1&&body["expectedPreviewSha256"].toString().isEmpty())return invalid(QStringLiteral("请先读取预览第一页"));
                }
                if(mode==Mode::Initialize){if(!version(body.value("expectedProjectRowVersion"),&expectedProject)||!body.value("name").isString()||!body.value("scheme").isString())return invalid();}
                else if(!version(body.value("expectedRevisionRowVersion"),&expectedRevision)||!version(body.value("expectedSetupRowVersion"),&expectedSetup,true))return invalid();
            }
            auto backend=m_backend?m_backend():nullptr;if(!backend||deadline.hasExpired())return unavailableResponse(context,false);
            auto final=[&](transport::HttpResponse response){disableCaching(&response);return response;};
            if(mode==Mode::PublicationImpact){
                auto report=backend->publicationImpact(projectId,query.value("revisionId"));
                if(!report){
                    if(report.error().code==persistence::DbErrorCode::Internal||report.error().code==persistence::DbErrorCode::Unavailable){
                        qCWarning(engineeringLog)<<"publication impact unavailable"<<report.error().diagnosticCode;
                        return publicError(context,503,"PUBLICATION_IMPACT_UNAVAILABLE",QStringLiteral("发布影响核对暂不可用，本次未发布。"));
                    }
                    return storage(context,report.error());
                }
                const auto latest=current();
                if(!impactAllowed(latest)
                    ||latest.success->user.userId!=authorization.success->user.userId)return denied(context);
                return final(transport::HttpResponse::json(report.value()));
            }
            if(mode==Mode::Operation||mode==Mode::SiteOperation){auto found=backend->operation(projectId,query.value("operationId"));if(!found)return storage(context,found.error());if(!found.value())return publicError(context,404,"ENGINEERING_OPERATION_NOT_FOUND",QStringLiteral("操作尚无已提交凭证"));
                if(!validateEngineeringOperationRecord(*found.value())||found.value()->projectId!=projectId||found.value()->operationId!=query.value("operationId"))return unavailableResponse(context,false);
                if(mode==Mode::SiteOperation&&found.value()->action!="save")return denied(context);
                if((found.value()->action=="forwardImport" || (fixedBusiness=="auxiliary" && found.value()->action=="initialize" && found.value()->revisionId==found.value()->operationId))&&!allowed(authorization,projectId,true,false,false,false,true))return denied(context);
                if(found.value()->actorUserId!=authorization.success->user.userId)return denied(context);return final(transport::HttpResponse::json(receipt(*found.value(),true)));}
            EngineeringWriteContext writeContext;writeContext.operationId=operationId;writeContext.actorUserId=authorization.success->user.userId;writeContext.requestSha256=engineeringDigest(body);
            writeContext.auditContext.requestId=context.requestId;writeContext.auditContext.sourceId=sourceId;writeContext.auditContext.sessionId=authorization.success->session.sessionId;writeContext.auditContext.authzVersion=authorization.success->user.authzVersion;
            writeContext.authorize=[&](){const auto latest=current();return allowed(latest,projectId,true,false)&&latest.success->user.userId==writeContext.actorUserId;};
            auto savedResponse=[&](const persistence::DbResult<EngineeringWriteResult> &result,const QString &action){
                if(!result)return storage(context,result.error());const auto &r=result.value().operation;
                if(!validateEngineeringOperationRecord(r)||r.projectId!=projectId||r.revisionId!=revisionId||r.operationId!=operationId
                    ||r.actorUserId!=writeContext.actorUserId||r.requestSha256!=writeContext.requestSha256||r.action!=action
                    ||(action!="initialize"&&(r.revisionRowVersion!=expectedRevision+1||r.setupRowVersion!=expectedSetup+1)))return unavailableResponse(context,false);
                return final(transport::HttpResponse::json(receipt(r,result.value().replayed)));
            };
            if(write&&mode!=Mode::Plan&&mode!=Mode::StateDefaultsPage){auto previous=backend->operation(projectId,operationId);if(!previous)return storage(context,previous.error());if(previous.value()){
                    const auto &r=*previous.value();const auto action=mode==Mode::Initialize?"initialize":(mode==Mode::Save||mode==Mode::SiteSave)?"save":"generate";
                    if(!validateEngineeringOperationRecord(r)||r.projectId!=projectId||r.operationId!=operationId)return unavailableResponse(context,false);
                    if(r.actorUserId!=writeContext.actorUserId||r.requestSha256!=writeContext.requestSha256||r.revisionId!=revisionId||r.action!=action)return publicError(context,409,"ENGINEERING_OPERATION_CONFLICT",QStringLiteral("操作 ID 已用于其他内容"));
                    return final(transport::HttpResponse::json(receipt(r,true)));}}
            const auto businessConflict=[&](){return publicError(context,409,"ENGINEERING_BUSINESS_CONFLICT",QStringLiteral("工程业务类型与服务固定的业务不一致"));};
            if(mode==Mode::Initialize){if(!fixedBusiness.isEmpty()&&body.value("scheme").toString()!=fixedBusiness)return businessConflict();
                auto result=backend->initialize(projectId,revisionId,expectedProject,body.value("name").toString(),body.value("scheme").toString(),writeContext,body.value("stationInfo").toObject());
                return savedResponse(result,"initialize");}
            PublishedConfigurationQuery pageQuery;
            PublishedConfigurationPage page;
            EngineeringSnapshot snapshot;
            if(mode==Mode::PublishedPage){
                pageQuery.afterPointId=query.value("afterPointId");pageQuery.channelId=query.value("channelId");
                pageQuery.equipmentId=query.value("equipmentId");pageQuery.text=query.value("text");
                pageQuery.limit=query.contains("limit")?query.value("limit").toInt():50;
                pageQuery.expectedRevisionRowVersion=query.value("expectedRevisionRowVersion").toULongLong();
                pageQuery.pointKind=query.value("kind");pageQuery.lastPage=query.value("page")=="last";
                pageQuery.pageNumber=pageQuery.lastPage?1:query.value("page").toInt();
                auto loaded=backend->publishedPage(projectId,revisionId,pageQuery);
                if(!loaded)return storage(context,loaded.error());page=loaded.takeValue();
                snapshot.project=page.project;snapshot.revision=page.revision;snapshot.channels=page.channels;
                snapshot.points=page.points;snapshot.directory=page.directory;
                snapshot.setup.projectId=projectId;snapshot.setup.revisionId=revisionId;
                if(page.pointCount<0||page.pointCount>200000||page.points.size()>pageQuery.limit||page.points.size()>page.pointCount
                    ||(!page.nextAfterPointId.isEmpty()&&(page.points.size()!=pageQuery.limit||page.nextAfterPointId!=page.points.last().pointId)))return unavailableResponse(context,false);
                if(pageQuery.expectedRevisionRowVersion&&snapshot.revision.rowVersion!=pageQuery.expectedRevisionRowVersion)
                    return publicError(context,409,"ENGINEERING_PUBLISHED_CHANGED",QStringLiteral("已发布版本发生变化，请重新读取"));
                if(pageQuery.pageNumber){
                    if(page.totalCount<0||page.totalCount>page.pointCount)return unavailableResponse(context,false);
                    const int pages=qMax(1,int((page.totalCount+pageQuery.limit-1)/pageQuery.limit));
                    const int target=pageQuery.lastPage?pages:qMin(pages,pageQuery.pageNumber);
                    if(page.pageNumber!=target||page.totalPages!=pages
                        ||page.points.size()!=qMin(qsizetype(pageQuery.limit),page.totalCount-qsizetype(target-1)*pageQuery.limit)
                        ||(target==1)!=page.afterPointId.isEmpty()||((target<pages)!=!page.nextAfterPointId.isEmpty()))return unavailableResponse(context,false);
                }
                QString previous=pageQuery.pageNumber?page.afterPointId:pageQuery.afterPointId;
                const bool sortByAddress=pageQuery.pageNumber&&!pageQuery.channelId.isEmpty()&&!pageQuery.pointKind.isEmpty();
                PointMaintenanceOrder addressOrder(pageQuery.channelId,previous);
                for(const auto &point:page.points){
                    if(sortByAddress?!addressOrder.accept(point):point.pointId<=previous)
                        return publicError(context,502,QStringLiteral("ENGINEERING_POINT_ORDER_INVALID"),
                            QStringLiteral("已发布点表顺序无法核验，请重新读取"));
                    previous=point.pointId;
                    if(!pageQuery.channelId.isEmpty()&&std::none_of(point.iec104Inputs.cbegin(),point.iec104Inputs.cend(),[&](const auto &input){return input.channelId==pageQuery.channelId;}))return unavailableResponse(context,false);
                }
            }else if(site){
                auto loaded=backend->siteSnapshot(projectId,revisionId);
                if(!loaded)return storage(context,loaded.error());
                snapshot=loaded.takeValue();
            }else if(mode==Mode::Setup||mode==Mode::Save||mode==Mode::File){
                auto loaded=backend->inputState(projectId,revisionId);if(!loaded)return storage(context,loaded.error());
                static_cast<EngineeringInputState &>(snapshot)=loaded.takeValue();
                if(snapshot.channelCount<0||snapshot.channelCount>256||snapshot.pointCount<0||snapshot.pointCount>200000
                    ||snapshot.screenCount<0||snapshot.screenCount>screens::MaximumRevisionScreens)return unavailableResponse(context,false);
            }else{
                auto loaded=backend->snapshot(projectId,revisionId);if(!loaded)return storage(context,loaded.error());snapshot=loaded.takeValue();
            }
            if(snapshot.project.projectId!=projectId||snapshot.revision.projectId!=projectId||snapshot.revision.revisionId!=revisionId
                ||snapshot.setup.projectId!=projectId||snapshot.setup.revisionId!=revisionId)return unavailableResponse(context,false);
            if(mode==Mode::PublishedPage){
                if(snapshot.project.activeRevisionId!=revisionId||snapshot.revision.status!=ProjectRevisionStatus::Published)
                    return publicError(context,409,"ENGINEERING_PUBLISHED_CHANGED",QStringLiteral("已发布版本发生变化，请刷新工程概况"));
                if(snapshot.channels.size()>256||snapshot.points.size()>MaximumEngineeringRows)
                    return publicError(context,422,"ENGINEERING_PUBLISHED_LIMIT",QStringLiteral("当前工程超过只读快照预算"));
                QJsonArray channels,points;
                for(const auto &c:snapshot.channels){
                    if(c.projectId!=projectId||c.revisionId!=revisionId||!validateChannel(c))return unavailableResponse(context,false);
                    channels.append(QJsonObject{{"channelId",c.channelId},{"nodeId",c.nodeId},{"role",channelRoleName(c.role)},
                        {"protocolId",c.protocolId},{"enabled",c.enabled},{"rowVersion",QString::number(c.rowVersion)},
                        {"iec104Client",c.iec104Client?QJsonValue(QJsonDocument::fromJson(encodeIec104ClientSettings(*c.iec104Client)).object()):QJsonValue::Null}});
                }
                for(const auto &p:snapshot.points){
                    if(p.projectId!=projectId||p.revisionId!=revisionId||!validateLogicalPoint(p))return unavailableResponse(context,false);
                    points.append(QJsonObject{{"pointId",p.pointId},{"type",logicalPointTypeName(p.type)},{"name",p.name},{"unit",p.unit},
                        {"rowVersion",QString::number(p.rowVersion)},{"iec104Inputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()},
                        {"historyPolicy",p.historyPolicy?QJsonValue(QJsonDocument::fromJson(encodeHistoryRecordPolicy(*p.historyPolicy)).object()):QJsonValue::Null},
                        {"stateSemantics",p.stateSemantics?QJsonValue(QJsonDocument::fromJson(encodeSinglePointStateSemantics(*p.stateSemantics)).object()):QJsonValue::Null}});
                }
                QJsonValue directory=QJsonValue::Null;
                if(snapshot.directory.rowVersion){
                    if(snapshot.directory.projectId!=projectId||snapshot.directory.revisionId!=revisionId
                        ||!equipment::validateEquipmentDirectoryRecord(snapshot.directory))return unavailableResponse(context,false);
                    directory=QJsonDocument::fromJson(snapshot.directory.directoryJson).object();
                }
                QJsonObject responseBody{{"schemaVersion","1"},{"projectId",projectId},{"projectName",snapshot.project.name},
                    {"revisionId",revisionId},{"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},
                    {"nodeActualStatus","not_verified"},{"channels",channels},{"points",points},{"directory",directory}};
                responseBody.insert("pointCount",page.pointCount);
                responseBody.insert("nextAfterPointId",page.nextAfterPointId.isEmpty()?QJsonValue::Null:QJsonValue(page.nextAfterPointId));
                responseBody.insert("filter",QJsonObject{{"channelId",pageQuery.channelId},{"equipmentId",pageQuery.equipmentId},{"text",pageQuery.text}});
                if(pageQuery.pageNumber){
                    responseBody.insert("pageNumber",page.pageNumber);
                    responseBody.insert("pageSize",pageQuery.limit);
                    responseBody.insert("totalPages",page.totalPages);
                    responseBody.insert("totalCount",qint64(page.totalCount));
                    responseBody.insert("afterPointId",page.afterPointId.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(page.afterPointId));
                }
                auto response=transport::HttpResponse::json(responseBody);
                if(response.body.size()>4*1024*1024)return publicError(context,422,"ENGINEERING_PUBLISHED_LIMIT",QStringLiteral("只读快照超过4MiB，请缩小工程范围"));
                return final(std::move(response));
            }
            QStringList nodes=m_nodes?m_nodes(projectId):QStringList{};nodes.removeDuplicates();nodes.sort();
            if(mode==Mode::Setup){
                const auto projection=snapshot.setup.rowVersion?engineeringSetupReadProjection(snapshot.setup):std::optional<EngineeringSetupReadProjection>{};
                if(snapshot.setup.rowVersion&&!projection)return unavailableResponse(context,false);
                return final(transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"revisionId",revisionId},
                {"projectName",snapshot.project.name},{"projectStatus",projectStatusName(snapshot.project.status)},
                {"activeRevisionId",snapshot.project.activeRevisionId.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(snapshot.project.activeRevisionId)},
                {"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"setupRowVersion",QString::number(snapshot.setup.rowVersion)},
                {"setup",projection?QJsonValue(projection->summary):QJsonValue(QJsonValue::Null)},
                {"nodeIds",QJsonArray::fromStringList(nodes)},{"channelCount",snapshot.channelCount},{"pointCount",snapshot.pointCount},{"screenCount",snapshot.screenCount},
                {"generationCurrent",projection&&projection->generationInputCurrent&&projection->generatedRevisionRowVersion==snapshot.revision.rowVersion},
                {"generationInputCurrent",projection&&projection->generationInputCurrent},
                {"canGenerate",allowed(authorization,projectId,true,false)},{"cadConversionEnabled",fixedBusiness!="central"&&bool(m_dwgConverter)},{"auxiliaryStructureEnabled",true},{"pdfImportEnabled",bool(m_pdfReader)},{"supportedPointFormats",QJsonArray{"csv","tsv","txt","xlsx","xls"}},{"supportedAutomaticProtocols",QJsonArray{"iec104"}}}));
            }
            QJsonObject data;if(snapshot.setup.rowVersion&&!decodeEngineeringSetup(snapshot.setup.setupJson,&data))return unavailableResponse(context,false);
            if(site){
                if(data.isEmpty())data=emptyEngineeringSetup(projectId,u"auxiliary");
                if(data.value("scheme")!="auxiliary"||data.value("projectId")!=projectId)return businessConflict();
                const bool active=mode==Mode::SitePublished;
                if(active?(snapshot.project.status!=ProjectStatus::Active||snapshot.project.activeRevisionId!=revisionId||snapshot.revision.status!=ProjectRevisionStatus::Published)
                    :(snapshot.revision.status!=ProjectRevisionStatus::Draft||snapshot.revision.basedOnRevisionId!=snapshot.project.activeRevisionId))
                    return publicError(context,409,"SITE_REVISION_CHANGED",QStringLiteral("工程修订已变化，请重新读取"));
                const auto stationId=write?body.value("stationId").toString():query.value("stationId");
                if(!equipment::isEquipmentIdentifier(stationId))return invalid();
                equipment::EquipmentDirectory directory;
                const auto &record=snapshot.directory;
                if(!record.rowVersion||record.projectId!=projectId||record.revisionId!=revisionId
                    ||!equipment::validateEquipmentDirectoryRecord(record)
                    ||!equipment::decodeEquipmentDirectory(record.directoryJson,&directory)||directory.projectId!=projectId
                    ||std::none_of(directory.stations.cbegin(),directory.stations.cend(),[&](const auto &s){return s.stationId==stationId;}))
                    return publicError(context,409,"SITE_STATION_MISSING",QStringLiteral("请先保存当前站点及设备目录"));
                auto models=data.value("auxiliarySites").toObject().value("models").toArray();
                QJsonValue selected=QJsonValue::Null;
                for(qsizetype i=0;i<models.size();++i){
                    if(models.at(i).toObject().value("stationId")!=stationId)continue;
                    selected=models.takeAt(i);break;
                }
                if(!write){
                    if(active&&!auxiliarySiteReferences(data.value("auxiliarySites").toObject(),directory))
                        return publicError(context,409,"SITE_REFERENCES_INVALID",QStringLiteral("现场模型关联已变化，请核对工程版本"));
                    transport::HttpResponse response;
                    const auto model=selected.toObject();
                    if(query.contains("sha256")){
                        if(query.value("setupRowVersion")!=QString::number(snapshot.setup.rowVersion))
                            return publicError(context,409,"SITE_VERSION_CONFLICT",QStringLiteral("模型版本已变化，请重新读取"));
                        const auto asset=site_transfer::find(model,query.value("sha256"));
                        if(asset.isEmpty())return publicError(context,404,"SITE_FILE_MISSING",QStringLiteral("本站未关联该模型文件"));
                        if(!decodeAuxiliarySiteGlb(asset,&response.body))return unavailableResponse(context,false);
                        response.contentType="model/gltf-binary";
                        response.headers.append(qMakePair(QByteArrayLiteral("X-Content-Type-Options"),QByteArrayLiteral("nosniff")));
                    }else{
                        if(!selected.isNull()){
                            if(query.value("view")=="manifest")selected=site_transfer::manifest(model);
                            else if(!site_transfer::legacy(model))return publicError(context,409,"SITE_MANIFEST_REQUIRED",QStringLiteral("请使用清单方式读取现场模型"));
                        }
                        response=transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"revisionId",revisionId},
                            {"stationId",stationId},{"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},
                            {"setupRowVersion",QString::number(snapshot.setup.rowVersion)},{"model",selected}});
                    }
                    if(active){
                        const auto latest=backend->inputState(projectId,{});
                        if(!latest||latest.value().project.status!=ProjectStatus::Active||latest.value().project.activeRevisionId!=revisionId)
                            return publicError(context,409,"SITE_REVISION_CHANGED",QStringLiteral("发布版本已变化，请重新读取"));
                    }
                    return final(std::move(response));
                }
                if(snapshot.revision.rowVersion!=expectedRevision||snapshot.setup.rowVersion!=expectedSetup)
                    return publicError(context,409,"SITE_VERSION_CONFLICT",QStringLiteral("工程或模型已变化，请重新读取"));
                const auto owner=siteOwner(revisionId,stationId);
                QSet<QString> used;
                if(!body.value("model").isNull()){
                    auto model=body.value("model").toObject();
                    if(model.value("stationId")!=stationId)return invalid();
                    if(model.contains("bytes")){
                        if(!site_transfer::materialize(model,selected.toObject(),m_siteUploads,owner,used))
                            return invalid(QStringLiteral("模型资源超限、缺失或上传已失效，请核对模型后重新上传"));
                    }else if(!site_transfer::legacy(model)||!site_transfer::legacy(selected.toObject())){
                        return invalid(QStringLiteral("请使用清单方式保存现场模型"));
                    }
                    models.append(model);
                }
                if(models.isEmpty())data.remove("auxiliarySites");
                else data["auxiliarySites"]=QJsonObject{{"schemaVersion",1},{"models",models}};
                const auto serialized=QJsonDocument(data).toJson(QJsonDocument::Compact);
                if(serialized.size()>MaximumEngineeringSetupBytes)
                    return publicError(context,413,"SITE_SETUP_TOO_LARGE",QStringLiteral("模型与其他工程资料编码后合计超过工程容量，请精简模型或已有附件"));
                QJsonObject checked;QString error;
                if(!decodeEngineeringSetup(serialized,&checked,&error))return invalid(error);
                if(!auxiliarySiteReferences(checked.value("auxiliarySites").toObject(),directory))
                    return invalid(QStringLiteral("设备锚点必须关联当前站点已保存的设备"));
                auto result=backend->save(snapshot,expectedSetup,serialized,writeContext);
                if(result)for(const auto &id:used)m_siteUploads.discard(owner,id);
                return savedResponse(result,"save");
            }
            if(mode==Mode::File){const auto selected=findFile(data,query.value("fileId"));if(selected.isEmpty())return publicError(context,404,"ENGINEERING_FILE_NOT_FOUND",QStringLiteral("附件不存在"));
                transport::HttpResponse response;response.contentType="application/octet-stream";response.body=QByteArray::fromBase64(selected.value("contentBase64").toString().toLatin1());
                response.headers.append({"Content-Disposition","attachment; filename=\"engineering-file."+selected.value("format").toString().toLatin1()+"\"; filename*=UTF-8''"+QUrl::toPercentEncoding(selected.value("name").toString())});
                response.headers.append(qMakePair(QByteArrayLiteral("X-Content-Type-Options"),QByteArrayLiteral("nosniff")));return final(std::move(response));}
            if(snapshot.revision.rowVersion!=expectedRevision||snapshot.setup.rowVersion!=expectedSetup||snapshot.revision.status!=ProjectRevisionStatus::Draft||snapshot.revision.basedOnRevisionId!=snapshot.project.activeRevisionId)
                return publicError(context,409,"ENGINEERING_VERSION_CONFLICT",QStringLiteral("工程或草稿已变化，请重新读取"));
            if(!fixedBusiness.isEmpty()&&snapshot.setup.rowVersion&&data.value("scheme").toString()!=fixedBusiness)return businessConflict();
            if(mode==Mode::Save){QElapsedTimer timer;timer.start();auto input=body.value("setup").toObject();if(!materialize(&input,data,[&](const QJsonObject &file){return m_pdfUploads.resolve(uploadOwner,file.value("uploadId").toString(),file.value("fileId").toString(),file.value("sha256").toString()).bytes;},[&](const QJsonObject &f){return m_sclUploads.resolve(uploadOwner,f["uploadId"].toString(),f["fileId"].toString(),f["sha256"].toString()).bytes;})||input.value("projectId")!=projectId)return invalid(QStringLiteral("输入资料或原文件引用无效"));
                // Site bytes can only be changed by the auxiliary site editor.
                if(data.contains("auxiliarySites"))input["auxiliarySites"]=data.value("auxiliarySites");
                qCDebug(engineeringLog)<<"materialized input ms="<<timer.elapsed();
                const auto serialized=QJsonDocument(input).toJson(QJsonDocument::Compact);QJsonObject checked;QString error;if(!decodeEngineeringSetup(serialized,&checked,&error))return invalid(error);
                if(!fixedBusiness.isEmpty()&&checked.value("scheme").toString()!=fixedBusiness)return businessConflict();
                if(checked.value("scheme")=="central")for(const auto &entry:checked.value("drawings").toArray()){
                    const auto file=entry.toObject();const auto format=file.value("format").toString();
                    if(format!="dxf"&&format!="dwg")continue;
                    bool existing=false;for(const auto &old:data.value("drawings").toArray()){
                        const auto prior=old.toObject();
                        if(prior.value("fileId")==file.value("fileId")&&prior.value("format")==file.value("format")&&prior.value("sha256")==file.value("sha256")){existing=true;break;}
                    }
                    if(!existing)return publicError(context,409,"ENGINEERING_CAD_UNSUPPORTED",QStringLiteral("集控业务不支持 CAD 导入"));
                }
                qCDebug(engineeringLog)<<"validated input bytes="<<serialized.size()<<" ms="<<timer.elapsed();
                auto result=backend->save(snapshot,expectedSetup,serialized,writeContext);
                qCDebug(engineeringLog)<<"repository completed ms="<<timer.elapsed();
                if(result)for(const auto &value:body.value("setup").toObject().value("drawings").toArray())m_pdfUploads.discard(uploadOwner,value.toObject().value("uploadId").toString());
                return savedResponse(result,"save");}
            if(!snapshot.setup.rowVersion)return publicError(context,409,"ENGINEERING_SETUP_REQUIRED",QStringLiteral("请先保存配置资料，再生成检查结果"));
            const auto issuedText=body.value("planCreatedAtUtc").toString();
            const auto issued=QDateTime::fromString(issuedText,Qt::ISODateWithMs);
            const bool locationGeneration=mode==Mode::Generate && body.value("stage")=="locations";
            const auto validSignature=[&](const QDateTime &at,const QJsonObject &scope,const QByteArray &digest){
                return hash(body.value("planSha256")) && hash(body.value("planToken"))
                    && issued.isValid() && issued.timeSpec()==Qt::UTC && issued.toString(Qt::ISODateWithMs)==issuedText
                    && issued<=at && constantTimeEqual(body.value("planToken").toString().toLatin1(),
                        planToken(m_planKey,scope,digest,authorization,issuedText));
            };
            EngineeringPlan plan;
            if(data.contains("auxiliaryDraft")||body.value("stage")=="locations"){
                if(body.value("stage")=="locations"&&(fixedBusiness!="auxiliary"||data["scheme"]!="auxiliary"))return denied(context);
                // Only a genuine, time-expired preview may be refreshed automatically.
                // Reject it before doing a full PDF pass. No write has been attempted.
                if(locationGeneration){
                    if(!validSignature(receivedAt,body,body.value("planSha256").toString().toLatin1()))
                        return publicError(context,409,"ENGINEERING_PLAN_EXPIRED",QStringLiteral("图纸预览凭证已失效，请重新预览"));
                    if(issued.msecsTo(receivedAt)>PlanValidityMs)
                        return publicError(context,409,"ENGINEERING_LOCATION_PLAN_EXPIRED",QStringLiteral("图纸预览需要重新核对，已保存的原件仍保留"));
                }
                QJsonArray documents;
                const bool locationStage=body.value("stage")=="locations";
                const bool layoutStage=body.value("stage")=="layout"||locationStage;
                const bool runtimeStage=!layoutStage&&(data.value("auxiliaryDraft").toObject().contains("runtime")||body.value("stage")=="runtime");
                QList<QJsonObject> pdfs;
                for(const auto &drawing:runtimeStage?QJsonArray{}:data.value("drawings").toArray()) {
                    auto file=drawing.toObject();
                    if(file.value("format")=="pdf")pdfs.append(std::move(file));
                }
                if(!pdfs.isEmpty()){
                    if(!m_pdfReader)return publicError(context,503,"PDF_READER_UNAVAILABLE",QStringLiteral("PDF解析服务尚未启用，原始资料已保存"));
                    auto result=integration::cad::readPdfBatch(m_pdfReader,pdfs.size(),[&](qsizetype index){
                        return QByteArray::fromBase64(pdfs.at(index).value("contentBase64").toString().toLatin1());
                    },[&]{return allowed(current(),projectId,true,false);});
                    if(deadline.hasExpired())return publicError(context,504,"PDF_READER_TIMEOUT",QStringLiteral("本次图纸解析超时，请减少选择的文件后重试；原件仍保留"));
                    if(result.status!=200)return publicError(context,result.status,result.code,QStringLiteral("PDF解析未完成：文件可能损坏、超限或当前解析服务不可用；原始资料仍保留"));
                    for(qsizetype i=0;i<pdfs.size();++i){
                        auto &document=result.documents[i];
                        document["fileId"]=pdfs.at(i).value("fileId");
                        document["sourceSha256"]=pdfs.at(i).value("sha256");
                        documents.append(std::move(document));
                    }
                }
                plan=locationStage?business::auxiliary::planAuxiliaryLocations(snapshot,documents,body.value("stationId").toString(),body.value("locationPages").toArray()):business::auxiliary::planAuxiliaryStructure(snapshot,documents,nodes,layoutStage);
                if(runtimeStage&&!data.value("auxiliaryDraft").toObject().contains("runtime")){
                    auto issues=plan.report.value("issues").toArray();issues.append(QJsonObject{{"code","RUNTIME_MAPPING_REQUIRED"},{"message",QStringLiteral("请补齐采集节点、连接和地址类型映射")},{"target","sources"},{"channelId",""},{"fileId",""},{"row",0},{"field","runtime"},{"resolutionKey",""}});
                    plan.ready=false;plan.report["ready"]=false;plan.report["issues"]=issues;plan.report["issueCount"]=issues.size();plan.report["generationKind"]="auxiliary_runtime";
                    plan.sha256=engineeringDigest({{"base",QString::fromLatin1(plan.sha256)},{"stage","runtime_candidates"}});plan.report["planSha256"]=QString::fromLatin1(plan.sha256);
                }
            }else plan=planEngineeringSetup(snapshot,nodes,mode==Mode::Generate
                ? EngineeringPlanDetail::Generation : mode==Mode::Plan&&body.value("detail")=="automatic"
                ? EngineeringPlanDetail::Automatic : EngineeringPlanDetail::Full);
            // Automatic reports omit per-point previews only when the check and
            // all sequential-address evidence are complete.
            bool compactReport=mode==Mode::Plan&&body.value("detail")=="automatic"&&!data.contains("auxiliaryDraft");
            if(compactReport&&(!plan.ready||!completeEngineeringAddressSamples(data,plan.report))){
                plan=planEngineeringSetup(snapshot,nodes,EngineeringPlanDetail::Full);compactReport=false;
            }
            if(mode==Mode::Plan&&body.value("detail")=="automatic")plan.report["planDetail"]=compactReport?"automatic":"full";
            authorization=current();if(!allowed(authorization,projectId,true,false))return denied(context);
            if (!plan.projection.importedControls.isEmpty()) {
                controlImport=true;
                if (!allowed(authorization,projectId,true,false)) {
                    controlImport=false;
                    plan.projection.importedControls.clear();
                    auto warnings=plan.report["warnings"].toArray();
                    for(int i=warnings.size()-1;i>=0;--i)
                        if(warnings[i].toObject()["code"].toString().startsWith("AUXILIARY_CONTROL_"))warnings.removeAt(i);
                    warnings.append(QJsonObject{{"code","CONTROL_IMPORT_RESTRICTED"},
                        {"message","当前账号无控制编辑权限，仅生成监测配置。"}});
                    plan.report["warnings"]=warnings;
                    plan.sha256=engineeringDigest({{"plan",QString::fromLatin1(plan.sha256)},{"controlImport",false}});
                    plan.report["planSha256"]=QString::fromLatin1(plan.sha256);
                }
            }
            if(mode==Mode::StateDefaultsPage){
                if(!plan.ready)return publicError(context,422,"ENGINEERING_NOT_READY",QStringLiteral("工程检查未通过，请先到采集配置处理检查项，再重新预览"));
                if(!body["expectedPreviewSha256"].toString().isEmpty()&&body["expectedPreviewSha256"].toString().toLatin1()!=plan.sha256)
                    return publicError(context,409,"ENGINEERING_PREVIEW_CHANGED",QStringLiteral("预览依据已变化，请重新预览"));
                const auto channelId=body["channelId"].toString(),category=body["category"].toString(),text=body["text"].toString().trimmed();
                if(!channelId.isEmpty()&&std::none_of(snapshot.channels.cbegin(),snapshot.channels.cend(),[&](const auto &c){return c.channelId==channelId;}))
                    return publicError(context,400,"ENGINEERING_REQUEST_INVALID",QStringLiteral("所选通道不属于当前草稿"));
                QHash<QString,int> occurrences;QHash<QString,QJsonObject> candidates;
                for(const auto &entry:plan.report["candidates"].toArray()){
                    const auto c=entry.toObject();const auto id=c["pointId"].toString();++occurrences[id];candidates.insert(id,c);
                }
                QMap<QString,QJsonObject> matched;
                for(const auto &p:snapshot.points){
                    const auto c=candidates.value(p.pointId),planned=c["plannedPoint"].toObject(),candidate=c["stateDefaultCandidate"].toObject();
                    if(p.type!=LogicalPointType::SinglePoint||p.stateSemantics||occurrences.value(p.pointId)!=1||candidate.isEmpty()
                        ||planned["name"]!=p.name||planned["type"]!="single_point"||candidate["origin"]!="default")continue;
                    const auto inputs=QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array();
                    auto canonical=[](const QJsonArray &values){QMap<QString,QJsonObject> bindings;for(const auto &v:values){const auto b=v.toObject();bindings.insert(b["bindingId"].toString(),b);}return bindings;};
                    if(!planned["iec104Inputs"].isArray()||planned["iec104Inputs"].toArray().size()!=p.iec104Inputs.size()||canonical(planned["iec104Inputs"].toArray())!=canonical(inputs))continue;
                    if(!channelId.isEmpty()&&std::none_of(p.iec104Inputs.cbegin(),p.iec104Inputs.cend(),[&](const auto &i){return i.channelId==channelId;}))continue;
                    if(!category.isEmpty()&&candidate["category"]!=category)continue;
                    if(!text.isEmpty()&&!p.name.contains(text,Qt::CaseInsensitive)&&!p.pointId.contains(text,Qt::CaseInsensitive))continue;
                    if(p.projectId!=projectId||p.revisionId!=revisionId||!validateLogicalPoint(p))return unavailableResponse(context,false);
                    auto mapping=candidate;mapping.remove("evidence");mapping["schemaVersion"]=1;SinglePointStateSemantics decoded;
                    if(!decodeSinglePointStateSemantics(QJsonDocument(mapping).toJson(QJsonDocument::Compact),&decoded))return unavailableResponse(context,false);
                    QJsonObject point{{"schemaVersion","1"},{"projectId",projectId},{"revisionId",revisionId},{"pointId",p.pointId},
                        {"name",p.name},{"type","single_point"},{"unit",p.unit},{"rowVersion",QString::number(p.rowVersion)},
                        {"iec104Inputs",inputs},{"historyPolicy",p.historyPolicy?QJsonValue(QJsonDocument::fromJson(encodeHistoryRecordPolicy(*p.historyPolicy)).object()):QJsonValue::Null},{"stateSemantics",QJsonValue::Null}};
                    matched.insert(p.pointId,QJsonObject{{"point",point},{"candidate",QJsonObject{{"pointId",p.pointId},{"plannedPoint",planned},{"stateDefaultCandidate",candidate}}}});
                }
                // Do not return a page from a snapshot superseded during planning.
                auto latest=backend->inputState(projectId,revisionId);if(!latest)return storage(context,latest.error());
                if(latest.value().project.projectId!=projectId||latest.value().revision.revisionId!=revisionId||latest.value().setup.revisionId!=revisionId)return unavailableResponse(context,false);
                if(latest.value().revision.rowVersion!=expectedRevision||latest.value().setup.rowVersion!=expectedSetup
                    ||latest.value().revision.status!=ProjectRevisionStatus::Draft||latest.value().project.activeRevisionId!=snapshot.project.activeRevisionId)
                    return publicError(context,409,"ENGINEERING_VERSION_CONFLICT",QStringLiteral("工程或草稿已变化，请重新读取后预览"));
                const int size=body["limit"].toInt(),total=matched.size(),pages=std::max(1,(total+size-1)/size);
                const int number=body["page"]==QStringLiteral("last")?pages:std::min(body["page"].toInt(),pages),offset=(number-1)*size;
                QJsonArray rows;auto it=matched.cbegin();std::advance(it,offset);for(int n=0;n<size&&it!=matched.cend();++n,++it)rows.append(it.value());
                auto response=transport::HttpResponse::json({{"schemaVersion","1"},{"projectId",projectId},{"revisionId",revisionId},
                    {"revisionRowVersion",QString::number(expectedRevision)},{"setupRowVersion",QString::number(expectedSetup)},
                    {"previewSha256",QString::fromLatin1(plan.sha256)},{"pageNumber",number},{"pageSize",size},{"totalCount",total},{"totalPages",pages},
                    {"filter",QJsonObject{{"channelId",channelId},{"category",category},{"text",text}}},{"rows",rows}});
                if(response.body.size()>4*1024*1024)return unavailableResponse(context,false);
                return final(std::move(response));
            }
            if(mode==Mode::Plan){auto report=plan.report;const auto issuedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
                report.insert("planCreatedAtUtc",issuedAt);report.insert("planToken",QString::fromLatin1(planToken(m_planKey,plan.report,plan.sha256,authorization,issuedAt)));return final(transport::HttpResponse::json(report));}
            // Verify against the current authorization and the recomputed proposal.
            // PDF processing may consume more time than the preview lifetime.
            const auto validAt=locationGeneration?receivedAt:QDateTime::currentDateTimeUtc();
            if(!validSignature(validAt,plan.report,plan.sha256)||issued.msecsTo(validAt)>PlanValidityMs
                ||body.value("planSha256").toString().toLatin1()!=plan.sha256)
                return publicError(context,409,"ENGINEERING_PLAN_EXPIRED",QStringLiteral("计划已过期或配置、会话发生变化，请重新检查"));
            if(!plan.ready)return publicError(context,422,"ENGINEERING_NOT_READY",QStringLiteral("仍有阻断项，请先处理检查清单"));
            auto result=backend->generate(snapshot,plan,writeContext);return savedResponse(result,"generate");
        };
        transport::HttpResponse response;try{
            response=execute();const auto latest=current();
            bool importReceipt=false;
            if (mode==Mode::Operation && response.status==200) {
                const auto operation=QJsonDocument::fromJson(response.body).object();
                importReceipt=operation["action"]=="forwardImport" || (fixedBusiness=="auxiliary" && operation["action"]=="initialize" && operation["revisionId"]==operation["operationId"]);
            }
            if(!allowed(latest,query.value("projectId"),write||mode==Mode::Operation||inspecting,mode==Mode::File||mode==Mode::ForwardBackup,mode==Mode::PublishedPage,mode==Mode::ForwardBackup,mode==Mode::ForwardBackupPreview||mode==Mode::ForwardBackupImport||importReceipt)) {
                if(latest.outcome==identity::CurrentSessionOutcome::InvalidSession){response=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&response);}
                else response=validSession(latest)?denied(context):unavailableResponse(context,false);
            }
            disableCaching(&response);
        }catch(...){response=unavailableResponse(context,false);}
        // A finished future permits the client to submit the next chunk/save.
        // Release admission first so that this continuation cannot see a stale
        // in-flight count and be incorrectly rejected as busy.
        end.release();promise->addResult(std::move(response));promise->finish();
    }));return future;
}
} // namespace powercommscada::app
