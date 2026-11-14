#include "powercommscada/app/AuditSpool.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <limits>
#ifdef Q_OS_LINUX
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace powercommscada::app {
namespace {
constexpr qsizetype MaximumFileBytes=32768;
bool identifier(const QString &s) {
    static const QRegularExpression re(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
    return re.match(s).hasMatch();
}
QString filename(quint64 n) { return QStringLiteral("%1.json").arg(n,20,10,QChar('0')); }
#ifdef Q_OS_LINUX
struct Fd { int value=-1; explicit Fd(int n=-1):value(n){} ~Fd(){if(value>=0)::close(value);} };
bool directorySafe(int fd) {
    struct stat s{};return ::fstat(fd,&s)==0&&S_ISDIR(s.st_mode)&&(s.st_uid==0||s.st_uid==::geteuid())
        &&(!(s.st_mode&0022)||(s.st_uid==0&&(s.st_mode&S_ISVTX)));
}
int openDirectory(const QString &path) {
    if(!path.startsWith('/')||path.contains(QChar::Null))return -1;
    const auto parts=path.split('/',Qt::SkipEmptyParts);if(parts.isEmpty())return -1;
    Fd current(::open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    for(qsizetype i=0;i<parts.size();++i){
        const auto part=parts[i];if(part==u"."||part==u".."||current.value<0||!directorySafe(current.value))return -1;
        const auto name=part.toUtf8();
        int next=::openat(current.value,name.constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(next<0&&errno==ENOENT&&i==parts.size()-1){
            struct stat parent{};
            if(::fstat(current.value,&parent)!=0||parent.st_uid!=::geteuid()||(parent.st_mode&0777)!=0700
                ||::mkdirat(current.value,name.constData(),0700)!=0||::fsync(current.value)!=0)return -1;
            next=::openat(current.value,name.constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        }
        if(next<0)return -1;::close(current.value);current.value=next;
    }
    struct stat s{};if(!directorySafe(current.value)||::fstat(current.value,&s)!=0
        ||s.st_uid!=::geteuid()||(s.st_mode&0777)!=0700)return -1;
    return ::dup(current.value);
}
bool fileSafe(int fd) {
    struct stat s{};return ::fstat(fd,&s)==0&&S_ISREG(s.st_mode)&&s.st_uid==::geteuid()
        &&(s.st_mode&0777)==0600&&s.st_nlink==1&&s.st_size<=MaximumFileBytes;
}
bool readFile(int dir,const QByteArray &name,QByteArray *data) {
    Fd f(::openat(dir,name.constData(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));if(f.value<0||!fileSafe(f.value))return false;
    char buffer[4096];for(;;){const auto n=::read(f.value,buffer,sizeof(buffer));if(n<0&&errno==EINTR)continue;
        if(n<0)return false;if(!n)return true;data->append(buffer,qsizetype(n));if(data->size()>MaximumFileBytes)return false;}
}
bool atomicWrite(int dir,const QByteArray &name,const QByteArray &data) {
    const auto temp=QByteArray(".pending-")+QUuid::createUuid().toByteArray(QUuid::WithoutBraces)+".tmp";
    Fd f(::openat(dir,temp.constData(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    if(f.value<0||!fileSafe(f.value))return false;
    qsizetype done=0;while(done<data.size()){auto n=::write(f.value,data.constData()+done,size_t(data.size()-done));
        if(n<0&&errno==EINTR)continue;if(n<=0)return false;done+=n;}
    if(::fsync(f.value)!=0||::renameat(dir,temp.constData(),dir,name.constData())!=0||::fsync(dir)!=0)return false;
    return true;
}
#endif
}
class AuditSpool::Impl {
public:
    explicit Impl(Options o):options(std::move(o)){}
    Options options;std::deque<Entry> entries;quint64 size=0,next=1;bool opened=false;
#ifdef Q_OS_LINUX
    Fd dir,lock;
#endif
};
AuditSpool::AuditSpool(Options options):m_impl(std::make_unique<Impl>(std::move(options))){}
AuditSpool::~AuditSpool()=default;
const std::deque<AuditSpool::Entry> &AuditSpool::entries() const{return m_impl->entries;}
quint64 AuditSpool::bytes() const{return m_impl->size;}
bool AuditSpool::open() {
#ifdef Q_OS_LINUX
    auto &s=*m_impl;const auto &o=s.options;
    if(s.opened||s.dir.value>=0||!identifier(o.instanceId)||!identifier(o.journalId)
        ||o.maximumBytes<65536||o.maximumBytes>1024ULL*1024*1024)return false;
    s.dir.value=openDirectory(o.directory);if(s.dir.value<0)return false;
    s.lock.value=::openat(s.dir.value,"journal.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
    if(s.lock.value<0||!fileSafe(s.lock.value)||::flock(s.lock.value,LOCK_EX|LOCK_NB)!=0)return false;
    QStringList names;DIR *stream=::fdopendir(::dup(s.dir.value));if(!stream)return false;
    errno=0;while(const auto entry=::readdir(stream)){
        const auto name=QString::fromUtf8(entry->d_name);if(name==u"."||name==u".."||name==u"journal.lock")continue;
        names.push_back(name);if(names.size()>qsizetype(MaximumFiles+1)){::closedir(stream);return false;}
    }
    const auto readError=errno;::closedir(stream);if(readError)return false;
    const QJsonObject identity{{"schemaVersion",1},{"instanceId",o.instanceId},{"journalId",o.journalId}};
    if(names.removeOne(QStringLiteral("identity.json"))){
        QByteArray data;QJsonParseError error;
        if(!readFile(s.dir.value,"identity.json",&data))return false;
        const auto doc=QJsonDocument::fromJson(data,&error);
        if(error.error!=QJsonParseError::NoError||!doc.isObject()||doc.object()!=identity
            ||data!=QJsonDocument(identity).toJson(QJsonDocument::Compact))return false;
    }else if(!names.isEmpty()||!atomicWrite(s.dir.value,"identity.json",QJsonDocument(identity).toJson(QJsonDocument::Compact)))return false;
    std::sort(names.begin(),names.end());
    const QRegularExpression pattern(QStringLiteral("\\A[0-9]{20}\\.json\\z"));
    QSet<QString> stableIds;
    for(const auto &name:names){
        if(!pattern.match(name).hasMatch())return false;
        QByteArray bytes;QJsonParseError error;if(!readFile(s.dir.value,name.toUtf8(),&bytes))return false;
        const auto doc=QJsonDocument::fromJson(bytes,&error);if(error.error!=QJsonParseError::NoError||!doc.isObject())return false;
        const auto j=doc.object();if(bytes!=QJsonDocument(j).toJson(QJsonDocument::Compact))return false;
        Entry e;bool ok=false;e.order=j["order"].toString().toULongLong(&ok);
        e.bytes=quint64(bytes.size());e.queuedAt=QDateTime::fromString(j["queuedAt"].toString(),Qt::ISODateWithMs);
        if(j.size()!=7||j["schemaVersion"]!=1||j["instanceId"]!=o.instanceId||j["journalId"]!=o.journalId
            ||!ok||!e.order||e.order==std::numeric_limits<quint64>::max()||QString::number(e.order)!=j["order"].toString()
            ||filename(e.order)!=name||!e.queuedAt.isValid()||e.queuedAt.timeSpec()!=Qt::UTC
            ||e.queuedAt.toString(Qt::ISODateWithMs)!=j["queuedAt"].toString()||!j["record"].isObject()
            ||!identity::audit::AuditWriter::decodeCanonical(QJsonDocument(j["record"].toObject()).toJson(QJsonDocument::Compact),
                j["payloadSha256"].toString().toLatin1(),&e.record))return false;
        if(stableIds.contains(e.record.stableId))return false;stableIds.insert(e.record.stableId);
        s.size+=e.bytes;if(s.size>o.maximumBytes)return false;s.next=e.order+1;s.entries.push_back(std::move(e));
    }
    if(::fsync(s.dir.value)!=0)return false;s.opened=true;return true;
#else
    return false;
#endif
}
AuditSpool::PutResult AuditSpool::put(const identity::audit::PreparedAuditEvent &record) {
#ifdef Q_OS_LINUX
    auto &s=*m_impl;if(!s.opened||!identity::audit::AuditWriter::verify(record)||s.next==std::numeric_limits<quint64>::max())return PutResult::Failed;
    const auto now=QDateTime::currentDateTimeUtc();
    const QJsonObject j{{"schemaVersion",1},{"instanceId",s.options.instanceId},{"journalId",s.options.journalId},
        {"order",QString::number(s.next)},{"queuedAt",now.toString(Qt::ISODateWithMs)},
        {"record",QJsonDocument::fromJson(identity::audit::AuditWriter::canonicalPayload(record.stableId,record.event)).object()},
        {"payloadSha256",QString::fromLatin1(record.payloadSha256)}};
    const auto bytes=QJsonDocument(j).toJson(QJsonDocument::Compact);
    if(s.entries.size()>=MaximumFiles||s.size+quint64(bytes.size())>s.options.maximumBytes)return PutResult::Full;
    if(!atomicWrite(s.dir.value,filename(s.next).toLatin1(),bytes))return PutResult::Failed;
    s.entries.push_back({s.next++,quint64(bytes.size()),now,record});s.size+=quint64(bytes.size());return PutResult::Stored;
#else
    Q_UNUSED(record);return PutResult::Failed;
#endif
}
bool AuditSpool::acknowledge() {
#ifdef Q_OS_LINUX
    auto &s=*m_impl;if(!s.opened||s.entries.empty())return false;
    if(::unlinkat(s.dir.value,filename(s.entries.front().order).toLatin1().constData(),0)!=0||::fsync(s.dir.value)!=0)return false;
    s.size-=s.entries.front().bytes;s.entries.pop_front();return true;
#else
    return false;
#endif
}
}
