#pragma once
// Deployment-owned local protocol. No network, business authorization or SQL.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace powercomm::maintenance {
class ProcessMaintenance final {
public:
    explicit ProcessMaintenance(QString component) : m_component(std::move(component)) {}
    ~ProcessMaintenance() {
#ifdef Q_OS_LINUX
        if(m_directory>=0)::close(m_directory);
#endif
    }
    bool enabled() const { return !qEnvironmentVariableIsEmpty("POWERCOMM_MAINTENANCE_DIRECTORY"); }
    bool initialize() {
        if(!enabled())return true;
#ifdef Q_OS_LINUX
        const auto binding=qEnvironmentVariable("POWERCOMM_MAINTENANCE_BINDING");
        if(!QRegularExpression("\\A[a-f0-9]{64}\\z").match(binding).hasMatch())return false;
        const auto path=qEnvironmentVariable("POWERCOMM_MAINTENANCE_DIRECTORY");
        if(!path.startsWith('/')||path.contains("//"))return false;
        int fd=::open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        for(const auto &part:path.split('/',Qt::SkipEmptyParts)) {
            if(part=="."||part==".."){::close(fd);return false;}
            const int next=::openat(fd,part.toUtf8().constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            ::close(fd);fd=next;if(fd<0)return false;
        }
        struct stat info{};
        if(::fstat(fd,&info)!=0||info.st_uid!=::geteuid()||(info.st_mode&0077)){::close(fd);return false;}
        m_directory=fd;
        QFile process(QStringLiteral("/proc/self/stat"));
        if(!process.open(QIODevice::ReadOnly))return false;
        const auto raw=process.readAll();
        const auto parts=raw.mid(raw.lastIndexOf(')')+2).split(' ');
        if(parts.size()<20)return false;
        m_ticks=QString::fromLatin1(parts[19]);
        return write("capability.json",{{"schemaVersion",1},{"component",m_component},
            {"pid",QCoreApplication::applicationPid()},{"startTicks",m_ticks},{"protocol","drain-v1"},{"startupBinding",binding}});
#else
        return false;
#endif
    }
    bool acceptRequest() {
#ifdef Q_OS_LINUX
        if(m_directory<0)return false;
        const int fd=::openat(m_directory,"request.json",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        if(fd<0)return false;
        struct stat info{};QFile file;
        if(::fstat(fd,&info)!=0||!S_ISREG(info.st_mode)||info.st_uid!=::geteuid()||(info.st_mode&0077)
            ||info.st_size>4096||!file.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){::close(fd);return false;}
        const auto request=QJsonDocument::fromJson(file.read(4097)).object();
        const auto nonce=request["nonce"].toString();
        const auto expires=request["expiresUtc"].toInteger();const auto now=QDateTime::currentSecsSinceEpoch();
        if(request.size()!=5||request["schemaVersion"]!=1||request["pid"].toInteger()!=QCoreApplication::applicationPid()
            ||request["startTicks"]!=m_ticks||!QRegularExpression("\\A[a-f0-9]{64}\\z").match(nonce).hasMatch()
            ||expires<now||expires>now+180)return false;
        m_nonce=nonce;return true;
#else
        return false;
#endif
    }
    bool complete(bool drained) {
        if(m_nonce.isEmpty())return false;
        return write("receipt.json",{{"schemaVersion",1},{"component",m_component},
            {"pid",QCoreApplication::applicationPid()},{"startTicks",m_ticks},{"nonce",m_nonce},
            {"drained",drained},{"completedUtc",QDateTime::currentSecsSinceEpoch()}});
    }
private:
    bool write(const char *name,const QJsonObject &value) {
#ifdef Q_OS_LINUX
        if(m_directory<0)return false;
        const QByteArray temporary=QByteArray(name)+"."+QByteArray::number(::getpid())+".tmp";
        const int fd=::openat(m_directory,temporary.constData(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd<0)return false;
        const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);qint64 written=0;
        while(written<bytes.size()) {const auto n=::write(fd,bytes.constData()+written,size_t(bytes.size()-written));
            if(n<0&&errno==EINTR)continue;if(n<=0)break;written+=n;}
        const bool flushed=written==bytes.size()&&::fsync(fd)==0;::close(fd);
        const bool ok=flushed&&::renameat(m_directory,temporary.constData(),m_directory,name)==0&&::fsync(m_directory)==0;
        ::unlinkat(m_directory,temporary.constData(),0);return ok;
#else
        Q_UNUSED(name);Q_UNUSED(value);return false;
#endif
    }
    QString m_component,m_ticks,m_nonce;
    int m_directory=-1;
};
}
