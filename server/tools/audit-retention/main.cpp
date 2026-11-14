#include "powercommscada/identity/audit/AuditRetention.h"
#include "powercommscada/identity/audit/AuditArchiveQuery.h"
#include "powercommscada/identity/audit/AuditArchiveSetQuery.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStorageInfo>
#include <QTextStream>
#include <QUuid>
#ifdef Q_OS_LINUX
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif
using namespace powercommscada::identity::audit;
using namespace powercommscada::persistence::mysql;
namespace {
int failure(QStringView code){QTextStream(stderr)<<"Audit retention failed: "<<code<<". Archive evidence was not removed.\n";return 2;}
QByteArray digest(QByteArrayView bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
#ifdef Q_OS_LINUX
bool privateParent(const QString &path){
    if(!QDir::isAbsolutePath(path)||QDir::cleanPath(path)!=path)return false;
    const auto parent=QFileInfo(path).absolutePath();QString walked;
    for(const auto &part:parent.split('/',Qt::SkipEmptyParts)){
        walked+='/'+part;struct stat s{};
        if(::lstat(QFile::encodeName(walked).constData(),&s)!=0||!S_ISDIR(s.st_mode)
            ||(s.st_uid!=::geteuid()&&s.st_uid!=0)
            ||((s.st_mode&0022)&&!(s.st_uid==0&&(s.st_mode&S_ISVTX))))return false;
    }
    struct stat s{};return ::lstat(QFile::encodeName(parent).constData(),&s)==0&&s.st_uid==::geteuid()&&!(s.st_mode&0077);
}
QByteArray readPrivate(const QString &path,qsizetype maximum){
    if(!privateParent(path))return {};
    const int fd=::open(QFile::encodeName(path).constData(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);if(fd<0)return {};
    struct stat s{};QByteArray result;
    if(::fstat(fd,&s)==0&&S_ISREG(s.st_mode)&&s.st_nlink==1&&s.st_uid==::geteuid()&&!(s.st_mode&0077)&&s.st_size>0&&s.st_size<=maximum){
        QFile file;if(file.open(fd,QIODevice::ReadOnly,QFileDevice::DontCloseHandle))result=file.read(maximum+1);
    }
    ::close(fd);if(result.size()>maximum)return {};return result;
}
bool writePrivate(const QString &path,const QByteArray &bytes,qint64 reserve){
    if(!privateParent(path))return false;
    QStorageInfo storage(QFileInfo(path).absolutePath());storage.refresh();
    if(!storage.isValid()||!storage.isReady()||storage.bytesAvailable()<reserve+bytes.size())return false;
    const int fd=::open(QFile::encodeName(path).constData(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)return false;
    bool ok=false;{QFile file;if(file.open(fd,QIODevice::WriteOnly,QFileDevice::DontCloseHandle))ok=file.write(bytes)==bytes.size()&&file.flush()&&::fsync(fd)==0;}
    if(::close(fd)!=0)ok=false;
    const int dir=::open(QFile::encodeName(QFileInfo(path).absolutePath()).constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return false;ok=(::fsync(dir)==0)&&ok;::close(dir);return ok;
}
#endif
void report(const AuditRetentionArchive &a,const QByteArray &pin,int retired=-1){
    QJsonObject o{{"schemaVersion",1},{"archiveId",a.archiveId},{"archiveSha256",QString::fromLatin1(pin)},
        {"targetSha256",QString::fromLatin1(a.targetSha256)},{"afterSequence",QString::number(a.afterSequence)},
        {"recordCount",a.records.size()},{"scannedThrough",QString::number(a.scannedThrough)},
        {"hasMore",a.hasMore},{"cleanupEnabled",a.policy.cleanupEnabled}};
    if(retired>=0)o["retiredCount"]=retired;
    QTextStream(stdout)<<QJsonDocument(o).toJson(QJsonDocument::Compact)<<'\n';
}
}
int main(int argc,char **argv){
    QCoreApplication app(argc,argv);QCommandLineParser p;p.addHelpOption();
    p.setApplicationDescription("Bounded audit archive, offline query/verification and exact retirement. Only DB operations require maintenance credentials.");
    p.addPositionalArgument("operation","archive, verify, query, query-set, prune or cycle");
    p.addOptions({{"host","MySQL host","host","127.0.0.1"},{"port","MySQL TCP port","port","3306"},
        {"database","Exact database name","name"},{"username","Dedicated archive/maintenance account","name"},
        {"password-env","DB password environment variable, including explicitly empty","name","POWERCOMMSCADA_AUDIT_MAINTENANCE_PASSWORD"},
        {"policy","Current private policy file for archive/cycle/prune","path"},{"output","New absolute private archive filename","path"},
        {"input","Private archive or query-set manifest for verify/query/query-set/prune","path"},{"expected-sha256","Independently pinned archive or manifest digest","hex"},
        {"after-sequence","Bounded scan cursor; start a subsequent sweep at zero","number","0"},
        {"actor","Safe deployment operator identifier for cleanup receipts","id","maintenance"},
        {"scope","Query only: project, instance or all (required)","scope"},
        {"project-id","Query only: exact project scope","id"},{"category","Query only: shared category","category"},
        {"level","Query only: info, warning or error","level"},{"action","Query only: exact action","code"},
        {"module-id","Query only: exact module","id"},{"actor-id","Query only: exact actor","id"},
        {"subject-id","Query only: exact direct subject","id"},{"stable-id","Query only: original stable audit ID","id"},
        {"outcome","Query only: original outcome","outcome"},{"request-id","Query only: request correlation","id"},
        {"task-id","Query only: task correlation","id"},{"command-id","Query only: command correlation","id"},
        {"reason-code","Query only: reason code","code"},{"source-id","Query only: source generation","id"},
        {"config-revision","Query only: original configuration revision","id"},
        {"from-utc","Query only: inclusive UTC milliseconds","time"},{"until-utc","Query only: exclusive UTC milliseconds","time"},
        {"order","Query only: asc or desc by original sequence","order","asc"},
        {"limit","Query only: 1..100 records","number","50"},{"cursor","Query only: bound nextCursor from previous page","cursor"}});
    p.process(app);const auto positional=p.positionalArguments();
    if(positional.size()!=1||!QStringList{"archive","verify","query","query-set","prune","cycle"}.contains(positional[0]))return failure(u"OPERATION_INVALID");
    const bool isQuery=positional[0]==u"query"||positional[0]==u"query-set";
    for(const auto &name:{"scope","project-id","category","level","action","module-id","actor-id","subject-id","stable-id","outcome", "request-id","task-id","command-id","reason-code","source-id","config-revision","from-utc","until-utc","order","limit","cursor"})
        if(!isQuery&&p.isSet(name))return failure(u"QUERY_OPTION_REQUIRES_QUERY");
    for(const auto &name:{"host","port","database","username","password-env","policy","output","after-sequence","actor"})
        if(isQuery&&p.isSet(name))return failure(u"QUERY_STORAGE_OPTION_INVALID");
#ifndef Q_OS_LINUX
    return failure(u"PLATFORM_UNAVAILABLE");
#else
    const auto operation=positional[0];AuditRetentionArchive archive;QByteArray bytes,pin;
    if(operation==u"verify"||isQuery||operation==u"prune"){
        bytes=readPrivate(p.value("input"),operation==u"query-set"?AuditArchiveSetQuery::MaximumManifestBytes:AuditRetention::MaximumArchiveBytes);pin=p.value("expected-sha256").toLatin1();
        if(isQuery){
            AuditArchiveFilter filter;filter.scope=p.value("scope");filter.projectId=p.value("project-id");
            filter.category=p.value("category");filter.level=p.value("level");filter.action=p.value("action");
            filter.moduleId=p.value("module-id");filter.actorId=p.value("actor-id");filter.subjectId=p.value("subject-id");
            filter.stableId=p.value("stable-id");filter.outcome=p.value("outcome");filter.requestId=p.value("request-id");
            filter.taskId=p.value("task-id");filter.commandId=p.value("command-id");filter.reasonCode=p.value("reason-code");
            filter.sourceId=p.value("source-id");filter.configRevision=p.value("config-revision");filter.fromUtc=p.value("from-utc");
            filter.untilUtc=p.value("until-utc");filter.order=p.value("order");bool limitOk=false;filter.limit=p.value("limit").toInt(&limitOk);
            if(!limitOk||QString::number(filter.limit)!=p.value("limit"))return failure(u"QUERY_LIMIT_INVALID");
            QString error;const auto parent=QFileInfo(p.value("input")).absolutePath();
            const auto result=operation==u"query-set"
                ?AuditArchiveSetQuery::read(bytes,pin,[&](const QString &name,qsizetype maximum){return readPrivate(parent+'/'+name,maximum);},filter,p.value("cursor"),&error)
                :AuditArchiveQuery::read(bytes,pin,filter,p.value("cursor"),&error);
            if(result.isEmpty())return failure(error);
            QTextStream(stdout)<<result<<'\n';return 0;
        }
        if(bytes.isEmpty()||pin.size()!=64||digest(bytes)!=pin||!AuditRetention::decode(bytes,&archive))return failure(u"ARCHIVE_PIN_OR_CONTENT_INVALID");
        if(operation==u"verify"){report(archive,pin);return 0;}
        AuditRetentionPolicy current;
        const auto policy=QJsonDocument::fromJson(readPrivate(p.value("policy"),8192));
        if(!policy.isObject()||!AuditRetention::decodePolicy(policy.object(),&current)
            ||!current.cleanupEnabled||AuditRetention::policyDigest(current)!=AuditRetention::policyDigest(archive.policy))
            return failure(u"CURRENT_POLICY_CHANGED_OR_DISABLED");
    }
    bool portOk=false;const auto port=p.value("port").toUInt(&portOk);const auto env=p.value("password-env").toUtf8();
    if(!portOk||port<1||port>65535||p.value("database").isEmpty()||p.value("username").isEmpty()||!qEnvironmentVariableIsSet(env.constData()))return failure(u"DATABASE_CONFIG_INVALID");
    MySqlProbeConfig config;config.host=p.value("host");config.port=quint16(port);config.databaseName=p.value("database");config.username=p.value("username");
    config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=30;MYSQL_OPT_WRITE_TIMEOUT=30";
    const auto repository=MySqlAuditRepository::connect(config,QString::fromUtf8(qgetenv(env.constData())));
    if(!repository)return failure(repository.error().diagnosticCode);
    if(operation==u"archive"||operation==u"cycle"){
        const auto policy=QJsonDocument::fromJson(readPrivate(p.value("policy"),8192));
        bool cursorOk=false;archive.afterSequence=p.value("after-sequence").toULongLong(&cursorOk);
        if(!policy.isObject()||!AuditRetention::decodePolicy(policy.object(),&archive.policy)||!cursorOk
            ||QString::number(archive.afterSequence)!=p.value("after-sequence"))return failure(u"POLICY_OR_CURSOR_INVALID");
        archive.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);archive.targetSha256=MySqlAuditRepository::targetDigest(config);
        archive.capturedAtUtc=QDateTime::currentDateTimeUtc();archive.scannedThrough=archive.afterSequence;
        const auto page=repository.value()->readPage({{},archive.afterSequence,0,archive.policy.batchLimit,true});
        if(!page)return failure(page.error().diagnosticCode);
        archive.hasMore=page.value().hasMore;
        for(const auto &r:page.value().records){archive.scannedThrough=r.sequence;if(AuditRetention::eligible(r,archive.policy,archive.capturedAtUtc))archive.records.push_back(r);}
        bytes=AuditRetention::encode(archive);pin=digest(bytes);
        if(bytes.isEmpty()||!writePrivate(p.value("output"),bytes,archive.policy.minimumArchiveFreeBytes))return failure(u"ARCHIVE_WRITE_OR_SPACE_FAILED");
        const auto reread=readPrivate(p.value("output"),AuditRetention::MaximumArchiveBytes);
        if(reread!=bytes||!AuditRetention::decode(reread,&archive))return failure(u"ARCHIVE_READBACK_FAILED");
        if(operation==u"archive"||!archive.policy.cleanupEnabled){report(archive,pin);return 0;}
    }
    const auto result=repository.value()->retireArchived(archive,pin,p.value("actor"));
    if(!result){report(archive,pin);return failure(result.error().diagnosticCode);}
    report(archive,pin,result.value());return 0;
#endif
}
