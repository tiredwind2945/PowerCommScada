#include "powercommscada/app/AuditArchiveHttpApi.h"
#include "powercommscada/identity/audit/AuditRetention.h"
#include "audit_archive_query_fixture.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>
#include <QSemaphore>
using namespace powercommscada;
namespace {
struct State{std::atomic<int> prepares{0},completes{0},reads{0};identity::AdministrationOutcome initial=identity::AdministrationOutcome::Success,final=identity::AdministrationOutcome::Success;
    identity::IdentityAuditRecord receipt;identity::audit::ArchivedAuditEvidence evidence;};
std::shared_ptr<State> state(){
    using namespace identity::audit;auto s=std::make_shared<State>();const auto a=audit_query_fixture::archive();
    s->evidence.original=a.records[0];s->evidence.archiveSetSha256=QByteArray(64,'b');s->evidence.archiveSha256s={QString(64,'c')};
    const auto p=AuditRetention::receipt(a.records[0],QByteArray(64,'c'),a.policy,"maintenance",a.capturedAtUtc);
    s->receipt={"9007199254741999",p.event.projectId,p.event.actorId,p.event.action,p.event.subjectType,p.event.subjectId,p.event.outcome,p.event.occurredAtUtc,p.event.details,p.event.moduleId,p.event.context,p.payloadSha256,p.stableId};return s;
}
class Backend:public identity::IIdentityBackend{
public:std::shared_ptr<State>s;explicit Backend(std::shared_ptr<State> v):s(std::move(v)){}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest)override{return {};}
    identity::LogoutResult logout(identity::LogoutRequest)override{return {};}
    identity::AdministrationResult administer(identity::AdministrationRequest r)override{
        identity::AdministrationResult result;result.outcome=identity::AdministrationOutcome::Success;
        if(r.operation==identity::AdministrationOperation::PrepareArchivedAudit){++s->prepares;result.outcome=s->initial;result.audit={s->receipt};}
        else {++s->completes;result.outcome=s->final;
            if(r.archiveLookupStatus==identity::audit::ArchiveLookupStatus::Success)result.archivedEvidence=r.archivedEvidence;
            else result.outcome=r.archiveLookupStatus==identity::audit::ArchiveLookupStatus::Missing?identity::AdministrationOutcome::NotFound:identity::AdministrationOutcome::ServiceUnavailable;
        }return result;
    }
};
transport::HttpRequest request(){transport::HttpRequest r;r.method="GET";r.path="/api/v1/iam/audit-archive";r.query="schemaVersion=1&projectId=project-a&auditScope=project&receiptAuditId=9007199254741999";
    r.headers["cookie"]=QString::fromLatin1(app::session_http::kSessionCookieName)+'='+QString(43,'A');return r;}
transport::HttpResponse finish(QFuture<transport::HttpResponse> f){f.waitForFinished();return f.result();}
QByteArray hash(const QByteArray &b){return QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex();}
}
class TestAuditArchiveHttpApi:public QObject{
    Q_OBJECT
private slots:
    void typedBoundaryAndClosedOutput(){
        auto s=state();identity::BoundedAuthenticationWorker worker([s](QString*){return std::make_unique<Backend>(s);});QVERIFY(worker.start());
        app::AuditArchiveHttpApi api(worker,[s](const auto &,const auto &){++s->reads;return app::AuditArchiveLookup{identity::audit::ArchiveLookupStatus::Success,s->evidence};});
        auto r=request();auto response=finish(api.read(r));QCOMPARE(response.status,200);const auto body=QJsonDocument::fromJson(response.body).object();
        QCOMPARE(body.size(),7);
        if(const auto path=qEnvironmentVariable("POWERCOMM_TEST_ARCHIVE_RESPONSE");!path.isEmpty()){QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));QCOMPARE(file.write(response.body),response.body.size());file.close();QVERIFY(file.setPermissions(QFile::ReadOwner|QFile::WriteOwner));}QCOMPARE(body["original"].toObject()["sequence"].toString(),QString("9007199254740993"));
        QVERIFY(!response.body.contains("targetSha256"));QVERIFY(!response.body.contains("manifestFile"));QCOMPARE(s->prepares.load(),1);QCOMPARE(s->completes.load(),1);
        for(const auto &extra:{QString("&archiveFile=secret"),QString("&projectId=other"),QString("&export=true"),QString("&cursor=anything")}){r=request();r.query+=extra;QCOMPARE(finish(api.read(r)).status,400);}
        r=request();r.query.replace("9007199254741999","+1");QCOMPARE(finish(api.read(r)).status,400);
        r=request();r.headers.clear();QCOMPARE(finish(api.read(r)).status,401);QCOMPARE(s->prepares.load(),1);api.stop();QCOMPARE(finish(api.read(request())).status,503);api.resume();QCOMPARE(finish(api.read(request())).status,200);api.stop();QVERIFY(worker.stop());
    }
    void deniedPreparationNeverTouchesArchiveFiles(){
        auto s=state();s->initial=identity::AdministrationOutcome::Forbidden;
        identity::BoundedAuthenticationWorker worker([s](QString*){return std::make_unique<Backend>(s);});QVERIFY(worker.start());
        app::AuditArchiveHttpApi api(worker,[s](const auto &,const auto &){++s->reads;return app::AuditArchiveLookup{};});
        QCOMPARE(finish(api.read(request())).status,403);QCOMPARE(s->reads.load(),0);QCOMPARE(s->completes.load(),0);api.stop();QVERIFY(worker.stop());
    }
    void rechecksRevocationAndAuditFailureAfterFileWork(){
        auto s=state();identity::BoundedAuthenticationWorker worker([s](QString*){return std::make_unique<Backend>(s);});QVERIFY(worker.start());
        for(const auto status:{identity::AdministrationOutcome::Forbidden,identity::AdministrationOutcome::InvalidSession,identity::AdministrationOutcome::ServiceUnavailable}){
            app::AuditArchiveHttpApi api(worker,[s,status](const auto &,const auto &){s->final=status;return app::AuditArchiveLookup{identity::audit::ArchiveLookupStatus::Success,s->evidence};});
            const auto response=finish(api.read(request()));QCOMPARE(response.status,status==identity::AdministrationOutcome::Forbidden?403:status==identity::AdministrationOutcome::InvalidSession?401:503);
            QVERIFY(!response.body.contains("original"));api.stop();
        }QCOMPARE(s->completes.load(),3);QVERIFY(worker.stop());
    }
    void dedicatedPoolIsBoundedAndDoesNotBlockIdentity(){
        auto s=state();identity::BoundedAuthenticationWorker worker([s](QString*){return std::make_unique<Backend>(s);});QVERIFY(worker.start());QSemaphore entered,release;
        app::AuditArchiveHttpApi api(worker,[&](const auto &,const auto &){entered.release();release.acquire();return app::AuditArchiveLookup{};});
        auto a=api.read(request());QVERIFY(entered.tryAcquire(1,5000));auto b=api.read(request());QCOMPARE(finish(api.read(request())).status,503);QCOMPARE(api.inFlight(),2);
        identity::AdministrationRequest op;op.operation=identity::AdministrationOperation::PrepareArchivedAudit;auto auth=worker.submit(op);QVERIFY(auth.accepted());auth.result.waitForFinished();QVERIFY(auth.result.result().succeeded());
        release.release(2);QCOMPARE(finish(a).status,503);QCOMPARE(finish(b).status,503);QCOMPARE(api.rejectedCount(),quint64(1));api.stop();QVERIFY(worker.stop());
    }
    void actualReaderRequiresReceiptAndFullSetIntegrity(){
#ifndef Q_OS_LINUX
        QSKIP("Linux private archive reader only");
#else
        using namespace identity::audit;QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(QFile::setPermissions(directory.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        auto s=state();auto a=audit_query_fixture::archive();const auto bytes=AuditRetention::encode(a);const auto archivePin=hash(bytes);
        auto save=[&](const QString &name,const QByteArray &raw){QFile file(directory.filePath(name));if(!file.open(QIODevice::WriteOnly|QIODevice::Truncate))return false;file.write(raw);file.close();return file.setPermissions(QFile::ReadOwner|QFile::WriteOwner);};
        QVERIFY(save("a.json",bytes));auto receipt=AuditRetention::receipt(a.records[0],archivePin,a.policy,"maintenance",a.capturedAtUtc);
        s->receipt={"9007199254741999",receipt.event.projectId,receipt.event.actorId,receipt.event.action,receipt.event.subjectType,receipt.event.subjectId,receipt.event.outcome,receipt.event.occurredAtUtc,receipt.event.details,receipt.event.moduleId,receipt.event.context,receipt.payloadSha256,receipt.stableId};
        const auto manifest=QJsonDocument(QJsonObject{{"schemaVersion",1},{"recordType","auditRetentionSet"},{"targetSha256",QString::fromLatin1(a.targetSha256)},
            {"archives",QJsonArray{QJsonObject{{"archiveFile","a.json"},{"archiveSha256",QString::fromLatin1(archivePin)}}}}}).toJson(QJsonDocument::Compact);
        QVERIFY(save("set.json",manifest));auto read=app::createAuditArchiveReader({directory.filePath("set.json"),hash(manifest)},a.targetSha256);
        auto found=read(s->receipt,[]{return false;});QCOMPARE(found.status,ArchiveLookupStatus::Success);QVERIFY(found.evidence);QCOMPARE(found.evidence->original.record.payloadSha256,a.records[0].record.payloadSha256);
        auto wrong=app::createAuditArchiveReader({directory.filePath("set.json"),hash(manifest)},QByteArray(64,'f'));QCOMPARE(wrong(s->receipt,[]{return false;}).status,ArchiveLookupStatus::Unavailable);
        s->receipt.details["retiredPayloadSha256"]=QString(64,'0');QCOMPARE(read(s->receipt,[]{return false;}).status,ArchiveLookupStatus::Unavailable);
        QVERIFY(save("a.json",bytes+'\n'));QCOMPARE(read(s->receipt,[]{return false;}).status,ArchiveLookupStatus::Unavailable);
#endif
    }
};
QTEST_GUILESS_MAIN(TestAuditArchiveHttpApi)
#include "test_audit_archive_http_api.moc"
