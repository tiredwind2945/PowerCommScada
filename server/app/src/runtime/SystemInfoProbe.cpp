#include "powercommscada/app/SystemInfoService.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>
#ifdef Q_OS_LINUX
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

namespace powercommscada::app {
namespace {
constexpr int MaximumFileBytes = 1024 * 1024;
thread_local bool fileTruncated=false;
QString read(const QString &path, int limit = MaximumFileBytes) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    auto b=f.read(limit+1);
    if(b.size()>limit){fileTruncated=true;return {};}
    return QString::fromUtf8(b);
}
QJsonObject unavailable(QString reason = QStringLiteral("系统未提供或当前账号无读取权限")) {
    return {{"status","unavailable"},{"reason",reason}};
}
QJsonObject available() { return {{"status","ok"}}; }
QString unescapeMount(QString value) {
    value.replace("\\040"," ");value.replace("\\011","\t");value.replace("\\012","\n");value.replace("\\134","\\");return value;
}
bool containsPath(const QString &mount, const QString &path) {
    return !path.isEmpty() && (mount=="/" || path==mount || path.startsWith(mount+'/'));
}
#ifdef Q_OS_LINUX
// A local instance's private listener lock identifies the owning PID. Verify
// the socket, process owner, executable form and exact socket argument before
// attributing resource usage; never connect to or modify the endpoint.
qint64 localForwardPid(const QString &socket) {
    if(socket.isEmpty() || !QDir::isAbsolutePath(socket) || QDir::cleanPath(socket)!=socket)return 0;
    struct stat socketInfo{}, lockInfo{}; const auto path=QFile::encodeName(socket),lockPath=QFile::encodeName(socket+".lock");
    if(::lstat(path.constData(),&socketInfo) || !S_ISSOCK(socketInfo.st_mode) || socketInfo.st_uid!=geteuid()
       || ::lstat(lockPath.constData(),&lockInfo) || !S_ISREG(lockInfo.st_mode) || lockInfo.st_uid!=geteuid())return 0;
    QLockFile lock(socket+".lock");qint64 pid=0;QString host,application;
    if(!lock.getLockInfo(&pid,&host,&application) || pid<=0 || host!=QSysInfo::machineHostName())return 0;
    return pid;
}
bool localForwardProcess(const QString &proc,const QString &exe,const QString &socket,const QString &scada) {
    if(QFileInfo(proc).ownerId()!=uint(geteuid()) || exe.isEmpty())return false;
    const auto args=read(proc+"/cmdline",16384).split(QChar(0),Qt::SkipEmptyParts);
    if(args.size()<3 || QFileInfo(args[0]).canonicalFilePath()!=exe)return false;
    if(exe==scada&&args==QStringList{args[0],"--forward-local-control-runtime",socket})
        return QFileInfo(proc+"/exe").symLinkTarget()==exe
            &&read(proc+"/cmdline",16384).split(QChar(0),Qt::SkipEmptyParts)==args;
    int firstArgument=1;
    if(QFileInfo(exe).fileName().startsWith("ld-linux")) {
        if(args.size()<6 || args[1]!="--library-path")return false;
        const QFileInfo program(args[3]);
        if(!program.isAbsolute() || program.fileName()!="powercomm-forwarderd" || !program.isFile()
           || !program.isExecutable() || program.ownerId()!=uint(geteuid()))return false;
        firstArgument=4;
    } else if(QFileInfo(exe).fileName()!="powercomm-forwarderd")return false;
    int matches=0;
    for(int i=firstArgument;i<args.size();++i) {
        if(args[i]=="--local-runtime-socket" && i+1<args.size()) { if(args[++i]!=socket)return false; ++matches; }
        else if(args[i].startsWith("--local-runtime-socket=")) {if(args[i].mid(23)!=socket)return false; ++matches;}
    }
    return matches==1 && QFileInfo(proc+"/exe").symLinkTarget()==exe && read(proc+"/cmdline",16384).split(QChar(0),Qt::SkipEmptyParts)==args;
}
#endif
}

QJsonObject collectSystemProbe(const QJsonObject &config) {
#ifndef Q_OS_LINUX
    Q_UNUSED(config);
    return {{"info",QJsonObject{{"system",unavailable(QStringLiteral("当前平台尚未支持系统采集"))}}}};
#else
    fileTruncated=false;
    struct timespec mono{};clock_gettime(CLOCK_MONOTONIC,&mono);
    const auto now=QDateTime::currentDateTimeUtc();
    QJsonObject raw{{"sampledAt",now.toString(Qt::ISODateWithMs)},
        {"monotonicMs",QString::number(qint64(mono.tv_sec)*1000+mono.tv_nsec/1000000)}};
    bool truncated=false;
    const auto uptime=read("/proc/uptime",256).section(' ',0,0).toDouble();
    QString environment="unknown";
    if(QFileInfo::exists("/.dockerenv") || QFileInfo::exists("/run/.containerenv") ||
       read("/proc/1/cgroup",65536).contains(QRegularExpression("docker|kubepods|lxc|containerd")) ||
       !read("/run/systemd/container",256).trimmed().isEmpty()) environment="container";
    else {
        const auto vendor=read("/sys/class/dmi/id/sys_vendor",1024).trimmed();
        const auto product=read("/sys/class/dmi/id/product_name",1024).trimmed();
        if((vendor+' '+product).contains(QRegularExpression("QEMU|VMware|VirtualBox|KVM|Xen|Virtual Machine|Amazon EC2|Google Compute|oVirt|OpenStack",QRegularExpression::CaseInsensitiveOption)) || QFileInfo::exists("/sys/hypervisor/type") || read("/proc/cpuinfo").contains(QRegularExpression("\\bhypervisor\\b"))) environment="virtual";
        else if(!product.isEmpty()&&vendor.contains(QRegularExpression("Dell|Hewlett|HP|LENOVO|ASUSTeK|Supermicro|GIGABYTE|Intel|AMD|FUJITSU|HUAWEI|Inspur",QRegularExpression::CaseInsensitiveOption))) environment="physical";
    }
    // /proc may expose host counters inside a container. Keep that distinction
    // explicit and show cgroup constraints separately, never call it bare metal.
    QJsonObject system=available();
    system.insert("hostname",QSysInfo::machineHostName());system.insert("os",QSysInfo::prettyProductName());
    system.insert("kernel",QSysInfo::kernelVersion());system.insert("architecture",QSysInfo::currentCpuArchitecture());
    system.insert("environment",environment);system.insert("observationScope",environment=="container"?"container-visible":"os-visible");
    system.insert("uptimeSeconds",uptime>0?QJsonValue(uptime):QJsonValue(QJsonValue::Null));
    system.insert("bootedAt",uptime>0?QJsonValue(now.addSecs(-qint64(uptime)).toString(Qt::ISODateWithMs)):QJsonValue(QJsonValue::Null));
    QString cgroup;
    for(const auto &line:read("/proc/self/cgroup",65536).split('\n'))if(line.startsWith("0::")) {
        const auto own=QDir::cleanPath(line.mid(3));
        for(const auto &mount:read("/proc/self/mountinfo").split('\n')) {
            const auto p=mount.split(' ');const int separator=p.indexOf("-");
            if(separator<6||p.size()<=separator+1||p[separator+1]!="cgroup2")continue;
            const auto root=unescapeMount(p[3]),base=unescapeMount(p[4]);
            if(containsPath(root,own))cgroup=base+(root=="/"?own:own.mid(root.size()));
        }
    }
    system.insert("cpuQuota",cgroup.isEmpty()?QString{}:read(cgroup+"/cpu.max",256).trimmed());
    system.insert("memoryLimit",cgroup.isEmpty()?QString{}:read(cgroup+"/memory.max",256).trimmed());
    system.insert("memoryCurrent",cgroup.isEmpty()?QString{}:read(cgroup+"/memory.current",256).trimmed());
    system.insert("cpuSet",cgroup.isEmpty()?QString{}:read(cgroup+"/cpuset.cpus.effective",4096).trimmed());
    QJsonObject cpu=available();QSet<QString> sockets,cores;int logical=0;QString model;
    for(const auto &block:read("/proc/cpuinfo").split("\n\n",Qt::SkipEmptyParts)) {
        QMap<QString,QString> values;
        for(const auto &line:block.split('\n'))if(line.contains(':'))values[line.section(':',0,0).trimmed()]=line.section(':',1).trimmed();
        if(!values.contains("processor"))continue;
        ++logical;if(model.isEmpty())model=values.value("model name",values.value("Processor",values.value("Hardware")));
        if(values.contains("physical id"))sockets.insert(values["physical id"]);
        if(values.contains("core id"))cores.insert(values.value("physical id")+':'+values["core id"]);
    }
    cpu.insert("model",model);cpu.insert("logicalProcessors",logical?QJsonValue(logical):QJsonValue(QJsonValue::Null));
    cpu.insert("sockets",sockets.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(sockets.size()));
    cpu.insert("cores",cores.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(cores.size()));
    auto cpuLine=read("/proc/stat").section('\n',0,0).simplified().split(' ');
    if(cpuLine.size()>=9&&cpuLine[0]=="cpu") {
        quint64 total=0;for(int i=1;i<=8;++i)total+=cpuLine[i].toULongLong();
        raw.insert("cpuTotal",QString::number(total));raw.insert("cpuIdle",QString::number(cpuLine[4].toULongLong()+cpuLine[5].toULongLong()));
    } else {cpu.insert("status","unavailable");cpu.insert("reason",QStringLiteral("CPU使用率计数无法读取"));}
    QJsonArray loads;const auto load=read("/proc/loadavg",256).simplified().split(' ');
    if(load.size()>=3)for(int i=0;i<3;++i)loads.append(load[i].toDouble());cpu.insert("load",loads);
    QMap<QString,quint64> mem;
    for(const auto &line:read("/proc/meminfo",65536).split('\n')) {
        const auto bits=line.simplified().split(' ');if(bits.size()>=2)mem[bits[0].chopped(1)]=bits[1].toULongLong()*1024;
    }
    QJsonObject memory=unavailable();
    if(mem.contains("MemTotal")&&mem.contains("MemAvailable")&&mem["MemTotal"]>0&&mem["MemAvailable"]<=mem["MemTotal"]) {
        memory=available();memory.insert("totalBytes",QString::number(mem["MemTotal"]));memory.insert("availableBytes",QString::number(mem["MemAvailable"]));
        memory.insert("usedBytes",QString::number(mem["MemTotal"]-mem["MemAvailable"]));
        memory.insert("usedPercent",100.0*(mem["MemTotal"]-mem["MemAvailable"])/mem["MemTotal"]);
        memory.insert("swapTotalBytes",mem.contains("SwapTotal")?QJsonValue(QString::number(mem["SwapTotal"])):QJsonValue(QJsonValue::Null));
        memory.insert("swapUsedBytes",mem.contains("SwapTotal")&&mem.contains("SwapFree")&&mem["SwapFree"]<=mem["SwapTotal"]?QJsonValue(QString::number(mem["SwapTotal"]-mem["SwapFree"])):QJsonValue(QJsonValue::Null));
    }
    QJsonArray temperatures;
    const auto chips=QDir("/sys/class/hwmon").entryList({"hwmon*"},QDir::Dirs,QDir::Name);
    for(const auto &chip:chips.mid(0,32)) {
        const auto base="/sys/class/hwmon/"+chip+'/';
        const auto sensors=QDir(base).entryList({"temp*_input"},QDir::Files,QDir::Name);
        for(const auto &sensor:sensors.mid(0,32)) {
            if(temperatures.size()>=32){truncated=true;break;}
            bool ok=false;const auto value=read(base+sensor,256).trimmed().toDouble(&ok)/1000;
            const auto label=read(base+sensor.chopped(6)+"_label",256).trimmed();
            if(ok&&value>-50&&value<200)temperatures.append(QJsonObject{{"name",(read(base+"name",256).trimmed()+' '+(label.isEmpty()?sensor.chopped(6):label)).trimmed()},{"celsius",value}});
        }
        if(sensors.size()>32)truncated=true;
    }
    if(chips.size()>32)truncated=true;
    const auto zones=QDir("/sys/class/thermal").entryList({"thermal_zone*"},QDir::Dirs,QDir::Name);
    for(const auto &zone:zones.mid(0,32)) {
        if(temperatures.size()>=32){truncated=true;break;}
        bool ok=false;const auto value=read("/sys/class/thermal/"+zone+"/temp",256).trimmed().toDouble(&ok)/1000;
        if(ok&&value>-50&&value<200)temperatures.append(QJsonObject{{"name",read("/sys/class/thermal/"+zone+"/type",256).trimmed()},{"celsius",value}});
    }
    if(zones.size()>32)truncated=true;
    raw.insert("info",QJsonObject{{"system",system},{"cpu",cpu},{"memory",memory},
        {"temperature",temperatures.isEmpty()?unavailable():QJsonObject{{"status","ok"},{"items",temperatures}}}});
    raw.insert("memory",memory);
    QJsonArray disks;const QSet<QString> pseudo{"proc","sysfs","tmpfs","devtmpfs","devpts","cgroup","cgroup2","securityfs","debugfs","tracefs","pstore","mqueue","hugetlbfs","fusectl","configfs","autofs","binfmt_misc","ramfs","nsfs","efivarfs","rpc_pipefs","bpf","fuse.portal","fuse.xrdp-chansrv","squashfs","iso9660"};
    // Resolving a configured symlink may touch a network filesystem too. Only
    // the independently bounded capacity child follows those paths.
    const auto data=config["skipCapacity"].toBool()?QString{}:QFileInfo(config["dataDirectory"].toString()).canonicalFilePath();
    const auto logs=config["skipCapacity"].toBool()?QString{}:QFileInfo(config["logDirectory"].toString()).canonicalFilePath();
    QMap<QString,QJsonObject> mounts;
    for(const auto &line:read("/proc/self/mountinfo").split('\n',Qt::SkipEmptyParts)) {
        const auto parts=line.split(' ');const auto split=parts.indexOf("-");if(parts.size()<7||split<6||parts.size()<=split+2)continue;
        const auto type=parts[split+1],mount=unescapeMount(parts[4]);
        if(pseudo.contains(type))continue;
        const auto id=parts[2];
        // Mount IDs distinguish unmount/remount at the same path. Group bind
        // mounts by device, prefer their shortest path for one capacity row.
        auto candidate=QJsonObject{{"id",id},{"identity",parts[0]},{"mount",mount},{"device",unescapeMount(parts[split+2])},{"type",type}};
        if(!mounts.contains(id)||mount.size()<mounts[id]["mount"].toString().size())mounts[id]=candidate;
        if(mounts.size()>128){truncated=true;break;}
    }
    QString dataId,logId;int dataLength=-1,logLength=-1;
    // Resolve deepest mount first; assigning '/' to every data directory would
    // otherwise mislabel data on a separate filesystem.
    for(const auto &line:read("/proc/self/mountinfo").split('\n',Qt::SkipEmptyParts)) {
        const auto p=line.split(' ');if(p.size()<7||!mounts.contains(p[2]))continue;
        const auto mount=unescapeMount(p[4]);
        if(containsPath(mount,data)&&mount.size()>dataLength){dataId=p[2];dataLength=mount.size();}
        if(containsPath(mount,logs)&&mount.size()>logLength){logId=p[2];logLength=mount.size();}
    }
    auto ids=mounts.keys();if(ids.removeOne(dataId))ids.prepend(dataId);if(logId!=dataId&&ids.removeOne(logId))ids.prepend(logId);
    for(const auto &id:ids.mid(0,32)) {
        auto d=mounts[id];QJsonArray uses;if(id==dataId)uses.append("data");if(id==logId)uses.append("logs");d.insert("uses",uses);
        struct statvfs s{};
        if(!config["skipCapacity"].toBool()&&!::statvfs(QFile::encodeName(d["mount"].toString()).constData(),&s)&&s.f_blocks&&s.f_frsize) {
            const auto total=quint64(s.f_blocks)*s.f_frsize,free=quint64(s.f_bfree)*s.f_frsize,avail=quint64(s.f_bavail)*s.f_frsize;
            d.insert("status","ok");d.insert("totalBytes",QString::number(total));d.insert("usedBytes",QString::number(total-qMin(total,free)));d.insert("availableBytes",QString::number(avail));d.insert("usedPercent",100.0*(total-qMin(total,free))/total);
        }else {d.insert("status","unavailable");d.insert("reason",QStringLiteral("文件系统容量无法读取"));}
        disks.append(d);
    }
    if(ids.size()>32)truncated=true;
    raw.insert("filesystems",disks);raw.insert("dataFilesystemId",dataId);
    if(config["capacityOnly"].toBool())return {{"filesystems",disks},{"dataFilesystemId",dataId},{"truncated",truncated||fileTruncated}};
    QJsonArray blocks;
    for(const auto &line:read("/proc/diskstats").split('\n',Qt::SkipEmptyParts)) {
        const auto p=line.simplified().split(' ');if(p.size()<14)continue;
        const auto name=p[2];if(!QFileInfo::exists("/sys/block/"+name)||name.startsWith("loop")||name.startsWith("ram"))continue;
        // diskstats sectors are always 512 bytes, independent of hardware sector size.
        blocks.append(QJsonObject{{"id",p[0]+':'+p[1]},{"identity",read("/sys/block/"+name+"/diskseq",256).trimmed()},
            {"aggregate",QDir("/sys/block/"+name+"/slaves").entryList(QDir::Dirs|QDir::NoDotAndDotDot).isEmpty()},
            {"name",name},{"readBytes",QString::number(p[5].toULongLong()*512)},{"writeBytes",QString::number(p[9].toULongLong()*512)}});
        if(blocks.size()>=64){truncated=true;break;}
    }
    raw.insert("blockDevices",blocks);
    QMap<QString,QJsonArray> addresses;struct ifaddrs *interfaces=nullptr;
    if(!getifaddrs(&interfaces)) {
        int count=0;for(auto *p=interfaces;p&&++count<512;p=p->ifa_next) {
            if(!p->ifa_addr||(p->ifa_addr->sa_family!=AF_INET&&p->ifa_addr->sa_family!=AF_INET6))continue;
            char host[NI_MAXHOST]{};const auto len=p->ifa_addr->sa_family==AF_INET?sizeof(sockaddr_in):sizeof(sockaddr_in6);
            if(!getnameinfo(p->ifa_addr,len,host,sizeof(host),nullptr,0,NI_NUMERICHOST)&&addresses[p->ifa_name].size()<16)addresses[p->ifa_name].append(QString::fromLatin1(host));
        }freeifaddrs(interfaces);
    }
    QJsonArray networks;
    for(const auto &line:read("/proc/net/dev",65536).split('\n')) {
        if(!line.contains(':'))continue;const auto name=line.section(':',0,0).trimmed();const auto p=line.section(':',1).simplified().split(' ');if(p.size()<16)continue;
        const auto base="/sys/class/net/"+name+'/';
        networks.append(QJsonObject{{"id",name},{"identity",read(base+"ifindex",256).trimmed()},{"name",name},{"loopback",name=="lo"},
            {"state",read(base+"operstate",256).trimmed()},{"speedMbps",read(base+"speed",256).trimmed()},
            {"addresses",addresses[name]},{"rxBytes",p[0]},{"txBytes",p[8]},
            {"rxErrors",p[2]},{"txErrors",p[10]},{"rxDropped",p[3]},{"txDropped",p[11]}});
        if(networks.size()>=64){truncated=true;break;}
    }
    raw.insert("networks",networks);
    QJsonArray processes;
    const auto scada=config["scadaExecutable"].toString(),forward=QFileInfo(QFileInfo(scada).absolutePath()+"/powercomm-forwarderd").canonicalFilePath();
    const auto scadaPid=config["scadaPid"].toString();
    const auto localSocket=config["localForwardSocket"].toString();const auto localPid=localForwardPid(localSocket);
    QStringList pids{scadaPid};
    if(!localSocket.isEmpty()) {if(localPid>0 && QString::number(localPid)!=scadaPid)pids.append(QString::number(localPid));}
    else {QDirIterator entries("/proc",QDir::Dirs|QDir::NoDotAndDotDot);
        while(entries.hasNext()&&pids.size()<4097){entries.next();bool ok=false;entries.fileName().toULongLong(&ok);if(ok&&entries.fileName()!=scadaPid)pids.append(entries.fileName());}}
    int inspected=0;
    for(const auto &pid:pids) {
        bool pidOk=false;pid.toULongLong(&pidOk);if(!pidOk)continue;
        if(++inspected>4096){truncated=true;break;}
        const auto path="/proc/"+pid;
        const auto exe=QFileInfo(path+"/exe").symLinkTarget();
        const bool self=pid==scadaPid&&exe==scada;
        if(!self) {
            if(!localSocket.isEmpty()) {
                if(pid!=QString::number(localPid)||!localForwardProcess(path,exe,localSocket,scada))continue;
            } else {
            const auto expected=config["forwardDataDirectory"].toString();
            if(forward.isEmpty()||exe!=forward||expected.isEmpty())continue;
            const auto args=read(path+"/cmdline",16384).split(QChar(0),Qt::SkipEmptyParts);
            QString directory;int matches=0;
            for(int i=1;i<args.size();++i) {
                if(args[i]=="--data-dir"&&i+1<args.size()){directory=args[++i];++matches;}
                else if(args[i].startsWith("--data-dir=")){directory=args[i].mid(11);++matches;}
            }
            if(matches!=1||!QDir::isAbsolutePath(directory)||QDir::cleanPath(directory)!=expected)continue;
            }
        }
        const auto stat=read(path+"/stat",16384);const auto end=stat.lastIndexOf(')');if(end<0)continue;
        const auto f=stat.mid(end+2).simplified().split(' ');if(f.size()<22)continue;
        const auto start=f[19].toULongLong();const auto hz=::sysconf(_SC_CLK_TCK),page=::sysconf(_SC_PAGESIZE);
        if(hz<=0||page<=0)continue;
        // Recheck executable after stat to reject a concurrent exec/PID reuse.
        if(QFileInfo(path+"/exe").symLinkTarget()!=exe)continue;
        const QString name=localSocket.isEmpty()?(self?QStringLiteral("Scada"):QStringLiteral("Forward"))
            :(self?QStringLiteral("管理服务"):QStringLiteral("采集转发服务"));
        processes.append(QJsonObject{{"id",pid},{"identity",QString::number(start)},{"name",name},
            {"state",f[0]},{"cpuTicks",QString::number(f[11].toULongLong()+f[12].toULongLong())},
            {"rssBytes",QString::number(qMax(qint64(0),f[21].toLongLong())*page)},
            {"uptimeSeconds",qMax(0.0,uptime-double(start)/hz)}});
        if(processes.size()>=16){truncated=true;break;}
    }
    raw.insert("processes",processes);raw.insert("clockTicks",double(::sysconf(_SC_CLK_TCK)));
    raw.insert("filesystemStatus",disks.isEmpty()?unavailable():available());
    raw.insert("blockStatus",blocks.isEmpty()?unavailable():available());
    raw.insert("networkStatus",networks.isEmpty()?unavailable():available());
    raw.insert("processStatus",processes.isEmpty()?unavailable(QStringLiteral("未找到可核验身份的本部署进程")):available());
    raw.insert("truncated",truncated||fileTruncated);return raw;
#endif
}

int systemInfoProbeMain() {
    QFile input;if(!input.open(stdin,QIODevice::ReadOnly))return 2;const auto bytes=input.read(16385);
    const auto config=QJsonDocument::fromJson(bytes).object();
    if(bytes.size()>16384||config.isEmpty())return 2;
    const auto body=QJsonDocument(collectSystemProbe(config)).toJson(QJsonDocument::Compact);
    QFile output;if(!output.open(stdout,QIODevice::WriteOnly))return 3;return output.write(body)==body.size()?0:3;
}
}
