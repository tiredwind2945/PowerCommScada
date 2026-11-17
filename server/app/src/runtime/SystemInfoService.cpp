#include "powercommscada/app/SystemInfoService.h"
#include "powercommscada/identity/Authorization.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QUuid>
#include <chrono>
#include <cerrno>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace powercommscada::app {
bool canReadSystemInfo(const identity::CurrentSessionSuccess &s,const QDateTime &now) {
    if(!s.user.enabled||s.user.authzVersion!=s.authorization.authzVersion||
       identity::SessionTokenService{}.evaluate(s.session,s.user,now)!=identity::SessionState::Active)return false;
    for(const auto &b:s.authorization.bindings) {
        if(b.scopeType!=identity::ScopeType::Project||b.scopeId!=b.projectId)continue;
        const identity::AuthorizationEvaluator e;
        if(e.allowsInAnyScope(s.user.userId,{b},u"system.info.read",now)&&
           (e.allowsInAnyScope(s.user.userId,{b},u"workspace.diagnostics.enter",now)||
            e.allowsInAnyScope(s.user.userId,{b},u"workspace.engineering.enter",now)))return true;
    }
    return false;
}
namespace {
QJsonValue null() {return QJsonValue(QJsonValue::Null);}
// Never subtract uint64 counters through floating point: long-lived hosts can
// exceed JavaScript's exact integer range. Convert only the final delta.
QJsonValue rate(const QJsonObject &a,const QJsonObject &b,const char *key,double seconds) {
    bool ok=false,oldOk=false;const auto n=a[key].toString().toULongLong(&ok),p=b[key].toString().toULongLong(&oldOk);
    return ok&&oldOk&&seconds>0&&n>=p?QJsonValue(double(n-p)/seconds):null();
}
QJsonArray rates(const QJsonArray &current,const QJsonArray &previous,double seconds,
                 const QList<QPair<QString,QString>> &fields) {
    QHash<QString,QJsonObject> old;
    for(const auto &v:previous){auto o=v.toObject();old.insert(o["id"].toString(),o);}
    QJsonArray result;
    for(const auto &v:current) {
        auto o=v.toObject();const auto p=old.value(o["id"].toString());
        const bool same=!p.isEmpty()&&o["identity"]==p["identity"];
        for(const auto &field:fields)o.insert(field.second,rate(o,same?p:QJsonObject{},field.first.toLatin1().constData(),seconds));
        result.append(o);
    }
    return result;
}
} // namespace
#ifdef Q_OS_LINUX
// The child owns every potentially blocking OS probe (including statvfs).
// A timed-out child is killed and retained until reaped; no replacement can
// spawn while it is outstanding, including an uninterruptible kernel wait.
class SystemInfoService::ProbeProcess {
public:
    ~ProbeProcess(){
        if(pid>0){::kill(pid,SIGKILL);int status=0;
            if(::waitpid(pid,&status,WNOHANG)==0){const auto child=pid;std::thread([child]{int s;while(::waitpid(child,&s,0)<0&&errno==EINTR){};}).detach();}}
    }
    QJsonObject read(const QJsonObject &config,const std::atomic_bool &stopping) {
        if(pid>0){int status;pid_t reaped;do{reaped=::waitpid(pid,&status,WNOHANG);}while(reaped<0&&errno==EINTR);if(reaped==0||(reaped<0&&errno!=ECHILD))return {};pid=-1;}
        int in[2],out[2];if(::pipe2(in,O_CLOEXEC))return {};
        if(::pipe2(out,O_CLOEXEC)){::close(in[0]);::close(in[1]);return {};}
        posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions,in[0],STDIN_FILENO);posix_spawn_file_actions_adddup2(&actions,out[1],STDOUT_FILENO);
        posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);
        for(auto fd:{in[0],in[1],out[0],out[1]})posix_spawn_file_actions_addclose(&actions,fd);
        auto exe=QFile::encodeName(QCoreApplication::applicationFilePath());QByteArray flag="--internal-system-info-probe";
        char *args[]={exe.data(),flag.data(),nullptr};
        const auto error=::posix_spawn(&pid,exe.constData(),&actions,nullptr,args,environ);posix_spawn_file_actions_destroy(&actions);
        ::close(in[0]);::close(out[1]);
        if(error){pid=-1;::close(in[1]);::close(out[0]);return {};}
        const auto input=QJsonDocument(config).toJson(QJsonDocument::Compact);
        // Configuration is bounded below PIPE_BUF and written once. Avoid
        // SIGPIPE if exec fails before reading its inherited pipe.
        sigset_t blocked,old;sigemptyset(&blocked);sigaddset(&blocked,SIGPIPE);pthread_sigmask(SIG_BLOCK,&blocked,&old);
        const auto written=::write(in[1],input.constData(),input.size());Q_UNUSED(written);::close(in[1]);
        timespec zero{};while(::sigtimedwait(&blocked,nullptr,&zero)>=0){};pthread_sigmask(SIG_SETMASK,&old,nullptr);
        ::fcntl(out[0],F_SETFL,O_NONBLOCK);
        QElapsedTimer timer;timer.start();QByteArray output;bool exited=false;int status=0;
        while(!stopping&&timer.elapsed()<2000&&output.size()<=512*1024) {
            pollfd fd{out[0],POLLIN,0};::poll(&fd,1,25);
            char bytes[8192];ssize_t n;while((n=::read(out[0],bytes,sizeof(bytes)))>0){output.append(bytes,n);if(output.size()>512*1024)break;}
            const auto reaped=::waitpid(pid,&status,WNOHANG);
            if(reaped==pid){while((n=::read(out[0],bytes,sizeof(bytes)))>0){output.append(bytes,n);if(output.size()>512*1024)break;}pid=-1;exited=true;break;}
            if(reaped<0&&errno==ECHILD){pid=-1;break;}
        }
        ::close(out[0]);
        if(!exited){if(pid>0)::kill(pid,SIGKILL);return {};}
        return output.size()<=512*1024&&WIFEXITED(status)&&WEXITSTATUS(status)==0?QJsonDocument::fromJson(output).object():QJsonObject{};
    }
private:pid_t pid=-1;
};
#else
class SystemInfoService::ProbeProcess {};
#endif
SystemInfoService::SystemInfoService(QString data,QString logs,Probe probe,bool localForward)
    :m_process(std::make_unique<ProbeProcess>()),m_capacityProcess(std::make_unique<ProbeProcess>()),m_dataDirectory(std::move(data)),m_logDirectory(std::move(logs)),m_probe(std::move(probe)),m_localForward(localForward){}
SystemInfoService::~SystemInfoService(){stop();}
void SystemInfoService::start(){
    if(!m_stopping.exchange(false))return;
    {QMutexLocker lock(&m_mutex);m_generation=QUuid::createUuid().toString(QUuid::WithoutBraces);m_previous={};m_latest={};m_samples.clear();m_info={};m_error.clear();m_startedAt.clear();}
    m_thread=std::thread([this]{run();});
}
void SystemInfoService::stop(){m_stopping=true;m_wait.notify_all();if(m_thread.joinable())m_thread.join();}
void SystemInfoService::run(){
#ifndef Q_OS_LINUX
    QMutexLocker lock(&m_mutex);m_error=QStringLiteral("当前平台尚未支持系统信息采集");return;
#endif
    const QJsonObject config{{"dataDirectory",m_dataDirectory},{"logDirectory",m_logDirectory},{"skipCapacity",true},
        {"localForwardSocket",m_localForward?QDir(m_dataDirectory).filePath("runtime.sock"):QString{}},
        {"forwardDataDirectory",QFileInfo(m_dataDirectory).fileName()=="scada"?QDir::cleanPath(m_dataDirectory+"/../forward"):QString{}},
        {"scadaPid",QString::number(QCoreApplication::applicationPid())},{"scadaExecutable",QCoreApplication::applicationFilePath()}};
    while(!m_stopping){
        const auto next=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        QElapsedTimer elapsed;elapsed.start();
        bool accepted=false;
        try {
            auto raw=m_probe?m_probe():
#ifdef Q_OS_LINUX
                m_process->read(config,m_stopping);
#else
                collectSystemProbe(config);
#endif
            if(!m_probe&&!raw.isEmpty()&&!m_stopping) {
#ifdef Q_OS_LINUX
                auto capacityConfig=config;capacityConfig.insert("skipCapacity",false);capacityConfig.insert("capacityOnly",true);
                const auto capacity=m_capacityProcess->read(capacityConfig,m_stopping);
                const auto capacities=capacity["filesystems"].toArray();
                QJsonArray filesystems;
                for(const auto &value:raw["filesystems"].toArray()) {
                    auto row=value.toObject();for(const auto &candidate:capacities){const auto c=candidate.toObject();if(c["id"]==row["id"]&&c["identity"]==row["identity"]){row=c;break;}}
                    if(row["type"]=="overlay"&&row["mount"]!="/"&&row["uses"].toArray().isEmpty())continue;
                    if(row["uses"].toArray().isEmpty())filesystems.append(row);else filesystems.prepend(row);
                }
                raw.insert("filesystems",filesystems);
                raw.insert("dataFilesystemId",capacity["dataFilesystemId"].toString());
                raw.insert("truncated",raw["truncated"].toBool()||capacity["truncated"].toBool());
#endif
            }
            if(!raw.isEmpty()&&!m_stopping){raw.insert("probeDurationMs",elapsed.elapsed());accept(std::move(raw));accepted=true;}
        }catch(...){/* preserve last sample; its age reports failure honestly */}
        if(!accepted&&!m_stopping){QMutexLocker lock(&m_mutex);m_error=QStringLiteral("系统采集超时或暂时无法读取，等待下一次采样");}
        std::unique_lock lock(m_waitMutex);m_wait.wait_until(lock,next,[this]{return m_stopping.load();});
    }
}
void SystemInfoService::accept(QJsonObject raw){
    QMutexLocker lock(&m_mutex);
    const auto at=QDateTime::fromString(raw["sampledAt"].toString(),Qt::ISODateWithMs);
    if(!at.isValid()||!raw.contains("monotonicMs"))return;
    if(m_startedAt.isEmpty())m_startedAt=raw["sampledAt"].toString();
    const auto delta=raw["monotonicMs"].toString().toLongLong()-m_previous["monotonicMs"].toString().toLongLong();
    const double seconds=!m_previous.isEmpty()&&delta>0&&delta<=15000?double(delta)/1000:0;
    QJsonObject sample=raw;
    sample.remove("info");sample.remove("cpuTotal");sample.remove("cpuIdle");sample.remove("clockTicks");sample.remove("monotonicMs");
    sample.remove("probeDurationMs");
    auto cpu=raw["info"].toObject()["cpu"].toObject();cpu.insert("usedPercent",null());
    if(seconds>0) {
        const auto total=rate(raw,m_previous,"cpuTotal",seconds),idle=rate(raw,m_previous,"cpuIdle",seconds);
        if(total.isDouble()&&idle.isDouble()&&total.toDouble()>0&&idle.toDouble()<=total.toDouble())cpu.insert("usedPercent",100*(1-idle.toDouble()/total.toDouble()));
    }
    sample.insert("cpu",cpu);
    sample.insert("networks",rates(raw["networks"].toArray(),m_previous["networks"].toArray(),seconds,{{"rxBytes","rxBytesPerSecond"},{"txBytes","txBytesPerSecond"}}));
    sample.insert("blockDevices",rates(raw["blockDevices"].toArray(),m_previous["blockDevices"].toArray(),seconds,{{"readBytes","readBytesPerSecond"},{"writeBytes","writeBytesPerSecond"}}));
    auto processes=rates(raw["processes"].toArray(),m_previous["processes"].toArray(),seconds,{{"cpuTicks","ticksPerSecond"}});QJsonArray ps;
    for(auto v:processes){auto p=v.toObject();auto ticks=p.take("ticksPerSecond");const auto hz=raw["clockTicks"].toDouble();p.insert("cpuPercent",ticks.isDouble()&&hz>0?QJsonValue(100*ticks.toDouble()/hz):null());p.remove("cpuTicks");ps.append(p);}sample.insert("processes",ps);
    sample.insert("uptimeSeconds",raw["info"].toObject()["system"].toObject()["uptimeSeconds"]);
    m_info=raw["info"].toObject();m_info.insert("sampledAt",raw["sampledAt"]);m_info.insert("dataDirectory",m_dataDirectory);m_info.insert("logDirectory",m_logDirectory);
    m_latest=sample;m_lastAccepted=std::chrono::steady_clock::now()-std::chrono::milliseconds(raw["probeDurationMs"].toInteger());m_error.clear();
    auto sum=[](const QJsonArray &rows,const char *key,bool network)->QJsonValue {
        double total=0;bool any=false;
        for(const auto &v:rows){const auto o=v.toObject();if(network?o["loopback"].toBool():!o["aggregate"].toBool())continue;
            if(!o[key].isDouble())return null();total+=o[key].toDouble();any=true;}
        return any?QJsonValue(total):null();
    };
    m_samples.append(QJsonObject{{"sampledAt",sample["sampledAt"]},{"monotonicMs",raw["monotonicMs"]},
        {"cpuPercent",cpu["usedPercent"]},{"memoryPercent",sample["memory"].toObject()["usedPercent"]},
        {"diskReadBytesPerSecond",sum(sample["blockDevices"].toArray(),"readBytesPerSecond",false)},
        {"diskWriteBytesPerSecond",sum(sample["blockDevices"].toArray(),"writeBytesPerSecond",false)},
        {"networkRxBytesPerSecond",sum(sample["networks"].toArray(),"rxBytesPerSecond",true)},
        {"networkTxBytesPerSecond",sum(sample["networks"].toArray(),"txBytesPerSecond",true)}});
    while(m_samples.size()>180)m_samples.removeFirst();m_previous=std::move(raw);
}
QJsonObject SystemInfoService::info()const{
    QMutexLocker lock(&m_mutex);auto result=m_info;result.insert("schemaVersion","1");result.insert("generation",m_generation);result.insert("status",m_error.isEmpty()?(m_samples.isEmpty()?"pending":"ok"):"unavailable");if(!m_error.isEmpty())result.insert("reason",m_error);return result;
}
QJsonObject SystemInfoService::metrics(int minutes)const{
    QMutexLocker lock(&m_mutex);QJsonArray samples;
    if(!m_samples.isEmpty()) {
        const auto current=m_previous["monotonicMs"].toString().toLongLong()+std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-m_lastAccepted).count();
        const auto cutoff=current-(minutes==5?300000:900000);
        for(auto sample:m_samples)if(sample["monotonicMs"].toString().toLongLong()>cutoff){sample.insert("ageSeconds",double(current-sample["monotonicMs"].toString().toLongLong())/1000);sample.remove("monotonicMs");samples.append(sample);}
    }
    return {{"schemaVersion","1"},{"generation",m_generation},{"status",m_error.isEmpty()?(m_samples.isEmpty()?"pending":"ok"):"unavailable"},{"reason",m_error},
        {"sampleIntervalSeconds",5},{"windowMinutes",minutes==5?5:15},{"startedAt",m_startedAt.isEmpty()?null():QJsonValue(m_startedAt)},
        {"observationScope",m_info["system"].toObject()["observationScope"]},
        {"sampleAgeSeconds",m_samples.isEmpty()?null():QJsonValue(double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-m_lastAccepted).count())/1000)},
        {"latest",m_samples.isEmpty()?null():QJsonValue(m_latest)},{"samples",samples}};
}
}
