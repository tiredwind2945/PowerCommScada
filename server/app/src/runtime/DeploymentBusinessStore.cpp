#include "powercommscada/app/DeploymentBusinessStore.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <limits>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace powercommscada::app {
namespace {
using Store = DeploymentBusinessStore;
using Status = Store::Status;
constexpr int MaxBytes = 512 * 1024;
constexpr int MaxOperations = 512;
bool identifier(const QString &s) { static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9._:-]{1,128}$")); return re.match(s).hasMatch(); }
bool business(const QString &s) { return s == u"forward" || s == u"auxiliary" || s == u"central"; }
bool number(const QJsonValue &v, quint64 *out) { if (!v.isString()) return false; const auto s=v.toString(); bool ok=false; auto n=s.toULongLong(&ok); if (!ok || QString::number(n)!=s) return false; *out=n; return true; }
bool valid(const Store::Operation &o) {
    quint64 auth=0;
    const auto t=QDateTime::fromString(o.timeUtc,Qt::ISODateWithMs);
    return identifier(o.operationId) && business(o.business) && identifier(o.actorId) && identifier(o.grantId) && identifier(o.sessionId) && identifier(o.requestId)
        && number(o.authzVersion,&auth) && auth>0 && t.isValid() && t.timeSpec()==Qt::UTC
        && t.toString(Qt::ISODateWithMs)==o.timeUtc && o.expectedVersion<std::numeric_limits<quint64>::max();
}
QJsonObject encode(const Store::Operation &o) { return {{"operationId",o.operationId},{"business",o.business},{"actorId",o.actorId},{"grantId",o.grantId},{"sessionId",o.sessionId},{"requestId",o.requestId},{"authzVersion",o.authzVersion},{"timeUtc",o.timeUtc},{"expectedVersion",QString::number(o.expectedVersion)},{"resultVersion",QString::number(o.resultVersion)}}; }
bool decode(const QJsonValue &v,Store::Operation *out) {
    if (!v.isObject()) return false; const auto j=v.toObject();
    if (j.size()!=10) return false;
    Store::Operation o; o.operationId=j.value("operationId").toString(); o.business=j.value("business").toString(); o.actorId=j.value("actorId").toString(); o.grantId=j.value("grantId").toString(); o.sessionId=j.value("sessionId").toString(); o.requestId=j.value("requestId").toString(); o.authzVersion=j.value("authzVersion").toString(); o.timeUtc=j.value("timeUtc").toString();
    if (!number(j.value("expectedVersion"),&o.expectedVersion)||!number(j.value("resultVersion"),&o.resultVersion)||!valid(o)||o.resultVersion!=o.expectedVersion+1) return false;
    *out=o; return true;
}
struct State { QString instanceId; QString current; quint64 version=0; QList<Store::Operation> operations; };
bool parse(const QByteArray &bytes,const QString &instanceId,State *state) {
    QJsonParseError err; const auto doc=QJsonDocument::fromJson(bytes,&err); if(err.error!=QJsonParseError::NoError||!doc.isObject())return false;
    const auto j=doc.object(); if(j.size()!=5||!identifier(instanceId)||j.value("instanceId").toString()!=instanceId||j.value("schemaVersion")!=1||!j.value("business").isString()||!j.value("operations").isArray()||!number(j.value("version"),&state->version))return false;
    state->instanceId=instanceId; state->current=j.value("business").toString(); const auto a=j.value("operations").toArray();
    if(a.size()>MaxOperations||quint64(a.size())!=state->version||(state->version==0 ? !state->current.isEmpty() : !business(state->current)))return false;
    QSet<QString> seen; for(const auto &item:a){Store::Operation o;if(!decode(item,&o)||o.expectedVersion!=quint64(state->operations.size())||seen.contains(o.operationId))return false;seen.insert(o.operationId);state->operations.append(o);}
    return state->operations.isEmpty()||state->operations.last().business==state->current;
}
QByteArray serialize(const State &s){QJsonArray a;for(const auto &o:s.operations)a.append(encode(o));return QJsonDocument(QJsonObject{{"schemaVersion",1},{"instanceId",s.instanceId},{"business",s.current},{"version",QString::number(s.version)},{"operations",a}}).toJson(QJsonDocument::Compact);}
bool authorized(const std::function<bool()> &f) { try { return f(); } catch (...) { return false; } }
bool same(const Store::Operation &a,const Store::Operation &b){return a.operationId==b.operationId&&a.business==b.business&&a.actorId==b.actorId&&a.grantId==b.grantId&&a.sessionId==b.sessionId&&a.authzVersion==b.authzVersion&&a.expectedVersion==b.expectedVersion;}
#ifdef Q_OS_UNIX
struct Fd { int fd=-1; explicit Fd(int f=-1):fd(f){} ~Fd(){if(fd>=0)::close(fd);} Fd(const Fd&)=delete; Fd& operator=(const Fd&)=delete; };
bool directorySafe(int fd, bool root=false) {struct stat s{};return ::fstat(fd,&s)==0 && S_ISDIR(s.st_mode) && (root || s.st_uid==0 || s.st_uid==::geteuid()) && (!(s.st_mode & 0022) || (s.st_uid==0 && (s.st_mode & S_ISVTX)));}
bool fileSafe(int fd){struct stat s{};return ::fstat(fd,&s)==0 && S_ISREG(s.st_mode) && s.st_uid==::geteuid() && (s.st_mode&0777)==0600 && s.st_nlink==1 && s.st_size<=MaxBytes;}
int openDirectory(const QString &path){
    if(!path.startsWith('/')||path.contains(QChar::Null))return -1;
    const auto parts=path.split('/',Qt::SkipEmptyParts); if(parts.isEmpty())return -1;
    Fd current(::open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC)); if(current.fd<0||!directorySafe(current.fd,true))return -1;
    for(const auto &part:parts){if(part==u"."||part==u"..")return -1;const auto name=part.toUtf8();int next=::openat(current.fd,name.constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(next<0||!directorySafe(next)){if(next>=0)::close(next);return -1;}::close(current.fd);current.fd=next;}
    struct stat finalStat{}; if (::fstat(current.fd, &finalStat)!=0 || finalStat.st_uid!=::geteuid() || (finalStat.st_mode & 0777)!=0700) return -1;
    return ::dup(current.fd);
}
bool readFile(int dir, QByteArray *data,const char *name="state.json"){Fd f(::openat(dir,name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));if(f.fd<0||!fileSafe(f.fd))return false; char buffer[4096]; while(true){ssize_t n=::read(f.fd,buffer,sizeof(buffer));if(n<0&&errno==EINTR)continue;if(n<0)return false;if(n==0)break;data->append(buffer,int(n));if(data->size()>MaxBytes)return false;}return true;}
bool writeAll(int fd,const QByteArray &data){qsizetype done=0;while(done<data.size()){ssize_t n=::write(fd,data.constData()+done,size_t(data.size()-done));if(n<0&&errno==EINTR)continue;if(n<=0)return false;done+=n;}return true;}
struct Locked { Fd dir; Fd lock; explicit Locked(const QString &path):dir(openDirectory(path)),lock(dir.fd<0 ? -1 : ::openat(dir.fd,"state.lock",O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK)){if(lock.fd>=0&&(!fileSafe(lock.fd)||::flock(lock.fd,LOCK_EX|LOCK_NB)!=0)){::close(lock.fd);lock.fd=-1;}} bool ok()const{return dir.fd>=0&&lock.fd>=0;} };
#endif
}
DeploymentBusinessStore::DeploymentBusinessStore(QString directory,QString instanceId):m_directory(std::move(directory)),m_instanceId(std::move(instanceId)){}
QByteArray DeploymentBusinessStore::grants() const {
#ifdef Q_OS_UNIX
    Fd dir(openDirectory(m_directory));QByteArray bytes;
    if(dir.fd>=0&&readFile(dir.fd,&bytes,"grants.json"))return bytes;
#endif
    return {};
}
DeploymentBusinessStore::Result DeploymentBusinessStore::read() const {
#ifdef Q_OS_UNIX
    Locked l(m_directory);QByteArray bytes;State s;if(!l.ok()||!readFile(l.dir.fd,&bytes)||!parse(bytes,m_instanceId,&s)||::fsync(l.dir.fd)!=0)return {};return {Status::Ok,s.current,s.version,{}};
#else
    return {};
#endif
}
DeploymentBusinessStore::Result DeploymentBusinessStore::lookup(const QString &id) const {
    if(!identifier(id))return {Status::Invalid};
#ifdef Q_OS_UNIX
    Locked l(m_directory);QByteArray bytes;State s;if(!l.ok()||!readFile(l.dir.fd,&bytes)||!parse(bytes,m_instanceId,&s)||::fsync(l.dir.fd)!=0)return {};
    for(const auto &o:s.operations)if(o.operationId==id)return {Status::Ok,s.current,s.version,o};return {Status::NotFound,s.current,s.version,{}};
#else
    return {};
#endif
}
DeploymentBusinessStore::Result DeploymentBusinessStore::write(Operation request,const std::function<bool()> &authorize) const {
    if(!valid(request)||request.resultVersion!=0||!authorize)return {Status::Invalid};
#ifdef Q_OS_UNIX
    Locked l(m_directory);QByteArray bytes;State s;if(!l.ok()||!readFile(l.dir.fd,&bytes)||!parse(bytes,m_instanceId,&s))return {};
    if(!authorized(authorize))return {Status::Denied};
    for(const auto &o:s.operations)if(o.operationId==request.operationId){if(!same(o,request))return {Status::DuplicateMismatch};if(!authorized(authorize))return {Status::Denied};if(::fsync(l.dir.fd)!=0)return {Status::Unavailable};return {Status::Ok,s.current,s.version,o};}
    if(s.version!=request.expectedVersion)return {Status::Conflict,s.current,s.version,{}};
    if(s.operations.size()>=MaxOperations)return {Status::Full};
    request.resultVersion=request.expectedVersion+1;s.current=request.business;s.version=request.resultVersion;s.operations.append(request);const auto data=serialize(s);if(data.size()>MaxBytes)return {Status::Full};
    const auto temp=QStringLiteral(".state-%1.tmp").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)).toUtf8();
    Fd f(::openat(l.dir.fd,temp.constData(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));if(f.fd<0)return {};
    if(::fchmod(f.fd,0600)!=0||!fileSafe(f.fd)||!writeAll(f.fd,data)||::fsync(f.fd)!=0){::unlinkat(l.dir.fd,temp.constData(),0);return {};}
    if(!authorized(authorize)){::unlinkat(l.dir.fd,temp.constData(),0);return {Status::Denied};}
    if(::renameat(l.dir.fd,temp.constData(),l.dir.fd,"state.json")!=0){::unlinkat(l.dir.fd,temp.constData(),0);return {};}
    if(::fsync(l.dir.fd)!=0)return {Status::Unknown};
    QByteArray verifyBytes; State verified;
    if (!readFile(l.dir.fd,&verifyBytes) || !parse(verifyBytes,m_instanceId,&verified) || verified.version!=request.resultVersion || verified.operations.isEmpty() || !same(verified.operations.last(),request) || !authorized(authorize)) return {Status::Unknown};
    return {Status::Ok,s.current,s.version,request};
#else
    return {};
#endif
}
}
