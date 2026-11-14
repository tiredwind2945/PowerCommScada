#include "powercommscada/app/AuditArchiveHttpApi.h"
#include "powercommscada/identity/audit/AuditArchiveSetQuery.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPromise>
#include <QRunnable>
#include <QRegularExpression>
#include <QThread>
#include <QUrlQuery>
#include <QUuid>
#ifdef Q_OS_LINUX
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif
namespace powercommscada::app {
using namespace session_http;
using namespace identity;
namespace {
audit::StoredAuditEvent stored(const IdentityAuditRecord &r){
    return {r.auditId.toULongLong(),{r.stableId,{r.projectId,r.actorId,r.action,r.subjectType,r.subjectId,r.outcome,r.occurredAtUtc,r.details,r.moduleId,r.auditContext},r.payloadSha256},false};
}
QByteArray privateRead(const QString &path,qsizetype maximum){
#ifdef Q_OS_LINUX
    if(!QDir::isAbsolutePath(path)||QDir::cleanPath(path)!=path)return {};
    QString walked;const auto parent=QFileInfo(path).absolutePath();
    for(const auto &part:parent.split('/',Qt::SkipEmptyParts)){
        walked+='/'+part;struct stat s{};
        if(::lstat(QFile::encodeName(walked).constData(),&s)||!S_ISDIR(s.st_mode)||(s.st_uid!=0&&s.st_uid!=::geteuid())
            ||((s.st_mode&0022)&&!(s.st_uid==0&&(s.st_mode&S_ISVTX))))return {};
    }
    struct stat parentInfo{};
    if(::lstat(QFile::encodeName(parent).constData(),&parentInfo)||parentInfo.st_uid!=::geteuid()||(parentInfo.st_mode&0077))return {};
    const int fd=::open(QFile::encodeName(path).constData(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);if(fd<0)return {};
    struct stat s{};QByteArray result;
    if(!::fstat(fd,&s)&&S_ISREG(s.st_mode)&&s.st_nlink==1&&s.st_uid==::geteuid()&&!(s.st_mode&0077)&&s.st_size>0&&s.st_size<=maximum){
        QFile file;if(file.open(fd,QIODevice::ReadOnly,QFileDevice::DontCloseHandle))result=file.read(maximum+1);
    }
    ::close(fd);return result.size()<=maximum?result:QByteArray{};
#else
    Q_UNUSED(path);Q_UNUSED(maximum);return {};
#endif
}
transport::HttpResponse outcome(const transport::HttpRequest &context,const AdministrationResult &r){
    int status=503;QString code="AUDIT_ARCHIVE_UNAVAILABLE",message=QStringLiteral("归档原文暂时无法核验，请重试");
    if(r.outcome==AdministrationOutcome::InvalidSession){status=401;code="AUTH_SESSION_INVALID";message=QStringLiteral("登录会话无效或已过期");}
    else if(r.outcome==AdministrationOutcome::Forbidden){status=403;code="IAM_ACCESS_DENIED";message=QStringLiteral("无权读取此范围的日志");}
    else if(r.outcome==AdministrationOutcome::NotFound){status=404;code="AUDIT_ARCHIVE_NOT_FOUND";message=QStringLiteral("当前范围或已配置归档中没有此原文");}
    auto response=publicError(context,status,code,message);if(status==401)addClearedCookies(&response);return response;
}
}
AuditArchiveReader createAuditArchiveReader(AppConfig::AuditArchiveReadSettings settings,QByteArray expectedTarget){
    return [settings=std::move(settings),expectedTarget=std::move(expectedTarget)](const IdentityAuditRecord &r,const std::function<bool()> &cancelled)->AuditArchiveLookup{
        if(settings.manifestFile.isEmpty()||cancelled()||!audit::AuditWriter::verify(stored(r).record)||r.action!=u"audit.retention.record")return {};
        const auto manifest=privateRead(settings.manifestFile,audit::AuditArchiveSetQuery::MaximumManifestBytes);
        const auto parent=QFileInfo(settings.manifestFile).absolutePath();audit::AuditArchiveFilter f;
        f.scope=r.projectId.isEmpty()?"instance":"project";f.projectId=r.projectId;f.stableId=r.subjectId;f.limit=1;
        const auto raw=audit::AuditArchiveSetQuery::read(manifest,settings.manifestSha256,[&](const QString &name,qsizetype maximum){return cancelled()?QByteArray{}:privateRead(parent+'/'+name,maximum);},f);
        if(raw.isEmpty()||cancelled())return {};
        const auto result=QJsonDocument::fromJson(raw).object();
        if(result["targetSha256"].toString().toLatin1()!=expectedTarget)return {};
        const auto rows=result["records"].toArray();if(rows.isEmpty())return {audit::ArchiveLookupStatus::Missing,{}};
        if(rows.size()!=1||result["hasMore"].toBool())return {};
        const auto row=rows[0].toObject();audit::ArchivedAuditEvidence evidence;evidence.archiveSetSha256=settings.manifestSha256;
        evidence.original.sequence=row["sequence"].toString().toULongLong();
        if(!audit::AuditWriter::decodeCanonical(QJsonDocument(row["event"].toObject()).toJson(QJsonDocument::Compact),row["payloadSha256"].toString().toLatin1(),&evidence.original.record))return {};
        for(const auto &pin:row["archiveSha256s"].toArray())evidence.archiveSha256s.push_back(pin.toString());
        if(!audit::matchesArchivedReceipt(stored(r),evidence))return {};
        return {audit::ArchiveLookupStatus::Success,std::move(evidence)};
    };
}
AuditArchiveHttpApi::AuditArchiveHttpApi(BoundedAuthenticationWorker &auth,AuditArchiveReader reader):m_auth(auth),m_reader(std::move(reader)){m_pool.setMaxThreadCount(1);}
AuditArchiveHttpApi::~AuditArchiveHttpApi(){stop();}
void AuditArchiveHttpApi::stop(){m_stopping=true;m_pool.waitForDone();}
QFuture<transport::HttpResponse> AuditArchiveHttpApi::read(const transport::HttpRequest &r){
    const auto context=responseContext(r);auto c=cookie(r,kSessionCookieName);
    if(c.state!=CookieState::Found||!canonicalToken(c.value)){wipe(c.value);return ready(outcome(context,{AdministrationOutcome::InvalidSession}));}
    const QSet<QString> keys{"schemaVersion","projectId","auditScope","receiptAuditId"};QMap<QString,QString> values;
    bool valid=r.method==u"GET"&&r.body.isEmpty()&&r.query.size()<=512;
    for(const auto &pair:QUrlQuery(r.query).queryItems(QUrl::FullyDecoded)){
        if(!keys.contains(pair.first)||values.contains(pair.first))valid=false;values[pair.first]=pair.second;
    }
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
    bool sequenceOk=false;const auto sequence=values["receiptAuditId"].toULongLong(&sequenceOk);
    if(!valid||values.size()!=4||values["schemaVersion"]!="1"||!id.match(values["projectId"]).hasMatch()
        ||!QStringList{"project","instance"}.contains(values["auditScope"])||!sequenceOk||!sequence||QString::number(sequence)!=values["receiptAuditId"]){
        wipe(c.value);return ready(publicError(context,400,"AUDIT_ARCHIVE_REQUEST_INVALID",QStringLiteral("归档原文查询参数无效")));}
    if(m_stopping){++m_rejected;wipe(c.value);return ready(unavailableResponse(context,false));}
    if(m_inFlight.fetch_add(1)>=2){--m_inFlight;++m_rejected;wipe(c.value);return ready(unavailableResponse(context,true));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    m_pool.start(QRunnable::create([this,promise,context,values,token=QString::fromLatin1(c.value),deadline=QDeadlineTimer(60000)]()mutable{
        struct Done{AuditArchiveHttpApi *self;QString &token;~Done(){wipe(token);--self->m_inFlight;}}done{this,token};
        const auto cancelled=[&]{return m_stopping||deadline.hasExpired()||promise->isCanceled();};
        const auto unavailable=[&]{return outcome(context,{});};
        auto submit=[&](AdministrationRequest op){
            if(cancelled())return AdministrationResult{};
            op.rawToken=token;op.projectId=values["projectId"];op.auditScope=values["auditScope"];op.receiptAuditId=values["receiptAuditId"];op.limit=1;
            op.auditContext.requestId=context.requestId.isEmpty()?QUuid::createUuid().toString(QUuid::WithoutBraces):context.requestId;
            op.auditContext.sourceId="transport";op.auditContext.reasonCode="AUDIT_ARCHIVE_READ";
            auto submitted=m_auth.submit(std::move(op));if(!submitted.accepted())return AdministrationResult{};
            while(!submitted.result.isFinished()&&!cancelled())QThread::msleep(2);
            return submitted.result.isFinished()&&!cancelled()?submitted.result.result():AdministrationResult{};
        };
        auto execute=[&]()->transport::HttpResponse{
            AdministrationRequest prepare;prepare.operation=AdministrationOperation::PrepareArchivedAudit;
            const auto initial=submit(prepare);if(!initial.succeeded())return outcome(context,initial);
            if(initial.audit.size()!=1)return unavailable();
            const auto lease=m_auth.authorizationLeaseProof();const auto epoch=lease->stamp();
            if(cancelled()||!lease->usable(epoch))return unavailable();
            AuditArchiveLookup lookup;
            try{if(m_reader)lookup=m_reader(initial.audit[0],[&]{return cancelled()||!lease->usable(epoch);});}catch(...){lookup={};}
            if(cancelled()||!lease->usable(epoch))return unavailable();
            AdministrationRequest complete;complete.operation=AdministrationOperation::CompleteArchivedAudit;
            complete.archiveLookupStatus=lookup.status;complete.archivedEvidence=std::move(lookup.evidence);
            const auto result=submit(std::move(complete));if(!result.succeeded())return outcome(context,result);
            if(cancelled()||!lease->usable(epoch)||!result.archivedEvidence)return unavailable();
            const auto &e=*result.archivedEvidence;const auto &o=e.original;
            QJsonObject original{{"sequence",QString::number(o.sequence)},{"event",QJsonDocument::fromJson(audit::AuditWriter::canonicalPayload(o.record.stableId,o.record.event)).object()},{"payloadSha256",QString::fromLatin1(o.record.payloadSha256)}};
            auto response=transport::HttpResponse::json({{"schemaVersion",1},{"projectId",values["projectId"]},{"auditScope",values["auditScope"]},
                {"receiptAuditId",values["receiptAuditId"]},{"archiveSetSha256",QString::fromLatin1(e.archiveSetSha256)},
                {"archiveSha256s",QJsonArray::fromStringList(e.archiveSha256s)},{"original",original}});disableCaching(&response);return response;
        };
        try{promise->addResult(execute());}catch(...){promise->addResult(unavailable());}promise->finish();
    }));wipe(c.value);return future;
}
}
