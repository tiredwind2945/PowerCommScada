#include "powercommscada/app/SystemInfoService.h"
#include "powercommscada/app/SystemInfoHttpApi.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLockFile>
#include <QLibraryInfo>
#include <QProcess>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QElapsedTimer>
#include <atomic>
using namespace powercommscada;
namespace {
QJsonObject raw(qint64 ms=1000,quint64 counter=9007199254740993ULL) {
    return {{"sampledAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"monotonicMs",QString::number(ms)},
        {"cpuTotal",QString::number(counter)},{"cpuIdle",QString::number(counter/2)},
        {"info",QJsonObject{{"system",QJsonObject{{"observationScope","os-visible"}}},{"cpu",QJsonObject{{"status","ok"}}}}},
        {"memory",QJsonObject{{"status","ok"},{"usedPercent",25}}},{"filesystems",QJsonArray{}},
        {"networks",QJsonArray{QJsonObject{{"id","eth0"},{"identity","2"},{"rxBytes",QString::number(counter)},{"txBytes",QString::number(counter)}}}},
        {"blockDevices",QJsonArray{QJsonObject{{"id","8:0"},{"identity","1"},{"aggregate",true},{"readBytes",QString::number(counter)},{"writeBytes",QString::number(counter)}}}},
        {"processes",QJsonArray{QJsonObject{{"id","123"},{"identity","1"},{"cpuTicks",QString::number(counter)}}}},{"clockTicks",100}};
}
identity::CurrentSessionResult session() {
    const auto now=QDateTime::currentDateTimeUtc();
    identity::UserAccount user{"user-1","admin","admin","管理员",true,false,7,1,now.addDays(-1),now};
    const auto issued=identity::SessionTokenService{}.issue(user,now);
    identity::CurrentSessionSuccess s;s.user=user;s.session=issued->record;s.authorization.authzVersion=7;
    identity::RoleBinding b;b.subjectId=user.userId;b.roleId="operator";b.projectId="default-project";b.scopeId=b.projectId;b.permissions={"workspace.diagnostics.enter","system.info.read"};s.authorization.bindings={b};
    identity::CurrentSessionResult r;r.outcome=identity::CurrentSessionOutcome::Success;r.evaluatedAtUtc=now;r.success=s;return r;
}
struct State{std::atomic_int mode{0},reads{0};QSemaphore entered,release;};
class Backend:public identity::IIdentityBackend {
public:std::shared_ptr<State> state;explicit Backend(std::shared_ptr<State> s):state(std::move(s)){}
identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}
identity::LogoutResult logout(identity::LogoutRequest)override{return {};}
identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest)override{
    ++state->reads;const auto mode=state->mode.load();
    if(mode==4){state->entered.release();state->release.acquire();}
    auto r=session();if(mode==1)r.success->authorization.bindings.clear();
    if(mode==2)r.outcome=identity::CurrentSessionOutcome::InvalidSession;
    if(mode==3)r.evaluatedAtUtc=r.evaluatedAtUtc.addSecs(-3);return r;
}
};
transport::HttpRequest request(QString query={}){transport::HttpRequest r;r.method="GET";r.path="/api/v1/system/metrics";r.query=query;r.headers["cookie"]=QString::fromLatin1(app::session_http::kSessionCookieName)+'='+QString(43,'A');return r;}
transport::HttpResponse finish(QFuture<transport::HttpResponse> f){f.waitForFinished();return f.result();}
}
class SystemInfoTest:public QObject {
Q_OBJECT
private slots:
void countersAndGaps(){
    app::SystemInfoService s("/tmp","/tmp");s.accept(raw());auto latest=s.metrics()["latest"].toObject();QVERIFY(latest["cpu"].toObject()["usedPercent"].isNull());
    s.accept(raw(6000,9007199254741493ULL));auto m=s.metrics();latest=m["latest"].toObject();
    QCOMPARE(latest["cpu"].toObject()["usedPercent"].toDouble(),50.0);
    QCOMPARE(latest["networks"].toArray()[0].toObject()["rxBytesPerSecond"].toDouble(),100.0);
    QCOMPARE(latest["processes"].toArray()[0].toObject()["cpuPercent"].toDouble(),100.0);
    s.accept(raw(11000,50));latest=s.metrics()["latest"].toObject();QVERIFY(latest["cpu"].toObject()["usedPercent"].isNull());QVERIFY(latest["networks"].toArray()[0].toObject()["rxBytesPerSecond"].isNull());
    s.accept(raw(40000,500));QVERIFY(s.metrics()["latest"].toObject()["networks"].toArray()[0].toObject()["rxBytesPerSecond"].isNull());
    auto changed=raw(45000,1000);auto n=changed["networks"].toArray()[0].toObject();n["identity"]="3";changed["networks"]=QJsonArray{n};s.accept(changed);QVERIFY(s.metrics()["latest"].toObject()["networks"].toArray()[0].toObject()["rxBytesPerSecond"].isNull());
}
void boundedHistoryAndMissingValues(){
    app::SystemInfoService s("/tmp","/tmp");
    auto first=raw(0,99500);first["sampledAt"]="2026-11-15T00:00:00.000Z";s.accept(first);
    for(int i=0;i<210;++i)s.accept(raw(1000+5000*i,100000+500*i));
    QCOMPARE(s.metrics()["samples"].toArray().size(),180);QCOMPARE(s.metrics(5)["samples"].toArray().size(),60);
    QCOMPARE(s.metrics()["startedAt"].toString(),QString("2026-11-15T00:00:00.000Z"));
    auto sample=s.metrics()["samples"].toArray().last().toObject();QVERIFY(sample.contains("ageSeconds"));QVERIFY(!sample.contains("monotonicMs"));QVERIFY(!sample.contains("processes"));
    auto broken=raw(1060000);broken.remove("cpuTotal");s.accept(broken);QVERIFY(s.metrics()["latest"].toObject()["cpu"].toObject()["usedPercent"].isNull());
}
void oneBindingAndLiveSession(){
    auto current=session();const auto now=QDateTime::currentDateTimeUtc();QVERIFY(app::canReadSystemInfo(*current.success,now));
    auto s=*current.success;s.authorization.bindings[0].permissions.remove("system.info.read");QVERIFY(!app::canReadSystemInfo(s,now));
    auto action=current.success->authorization.bindings[0];action.permissions.remove("workspace.diagnostics.enter");s.authorization.bindings.append(action);QVERIFY(!app::canReadSystemInfo(s,now));
    s=*current.success;s.authorization.bindings[0].scopeType=identity::ScopeType::Point;QVERIFY(!app::canReadSystemInfo(s,now));
    s=*current.success;s.authorization.bindings[0].validUntil=now.addSecs(-1);QVERIFY(!app::canReadSystemInfo(s,now));
    s=*current.success;s.session.revokedAtUtc=now;QVERIFY(!app::canReadSystemInfo(s,now));
    s=*current.success;++s.authorization.authzVersion;QVERIFY(!app::canReadSystemInfo(s,now));
}
void authenticatedHttpAndBackpressure(){
    auto state=std::make_shared<State>();identity::BoundedAuthenticationWorker worker([state](QString*){return std::make_unique<Backend>(state);});QVERIFY(worker.start());
    app::SystemInfoService sampler("/tmp","/tmp");sampler.accept(raw());app::SystemInfoHttpApi api(worker,sampler);
    auto anonymous=request();anonymous.headers.clear();QCOMPARE(finish(api.read(anonymous,true)).status,401);
    QCOMPARE(finish(api.read(request("window=1m"),true)).status,400);QCOMPARE(state->reads.load(),0);
    const auto response=finish(api.read(request("window=5m"),true));QCOMPARE(response.status,200);QVERIFY(response.body.contains("latest"));
    state->mode=1;QCOMPARE(finish(api.read(request(),false)).status,403);
    state->mode=2;QCOMPARE(finish(api.read(request(),true)).status,401);
    state->mode=3;QCOMPARE(finish(api.read(request(),true)).status,503);
    state->mode=4;auto first=api.read(request(),true);QVERIFY(state->entered.tryAcquire(1,5000));QVector<QFuture<transport::HttpResponse>> queue;
    for(int i=0;i<7;++i)queue.append(api.read(request(),true));QCOMPARE(finish(api.read(request(),true)).status,503);
    state->mode=0;state->release.release();QCOMPARE(finish(first).status,200);for(auto &f:queue)QCOMPARE(finish(f).status,200);QVERIFY(worker.stop());
}
void actualUnprivilegedLinuxProbe(){
#ifndef Q_OS_LINUX
    QSKIP("Linux probe");
#else
    const auto raw=app::collectSystemProbe({{"dataDirectory","/tmp"},{"logDirectory","/tmp"},{"scadaPid",QString::number(QCoreApplication::applicationPid())},{"scadaExecutable",QCoreApplication::applicationFilePath()}});
    QVERIFY(raw.contains("monotonicMs"));QVERIFY(raw["memory"].toObject()["totalBytes"].toString().toULongLong()>0);QVERIFY(!raw["dataFilesystemId"].toString().isEmpty());
    QCOMPARE(raw["processes"].toArray().size(),1);QVERIFY(raw["filesystems"].toArray().size()<=32);QVERIFY(raw["networks"].toArray().size()<=64);
#endif
}
void localForwardProcessUsesOnlyItsOwnLockedSocket(){
#ifndef Q_OS_LINUX
    QSKIP("Linux process identity");
#else
    QTemporaryDir dir;QVERIFY(dir.isValid());const auto binary=dir.filePath("powercomm-forwarderd");
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),binary));
    auto run=[&](bool viaLoader,bool viaScada=false) {
        const auto socket=dir.filePath(viaScada?"runtime.sock":(viaLoader?"loader.sock":"direct.sock"));QProcess process;
        const QStringList arguments{"--system-info-forward-fixture","--local-runtime-socket",socket};
        if(viaScada)process.start(QCoreApplication::applicationFilePath(),{"--forward-local-control-runtime",socket});
        else if(viaLoader)process.start("/lib64/ld-linux-x86-64.so.2",QStringList{"--library-path",QLibraryInfo::path(QLibraryInfo::LibrariesPath),binary}+arguments);
        else process.start(binary,arguments);
        if(!process.waitForStarted(5000))return false;
        QElapsedTimer wait;wait.start();
        while(!(QFileInfo::exists(socket+".lock")&&QFileInfo::exists(socket))
            &&process.state()!=QProcess::NotRunning&&wait.elapsed()<5000)QTest::qWait(10);
        if(!QFileInfo::exists(socket)){process.kill();process.waitForFinished();return false;}
        const QJsonObject config{{"dataDirectory",dir.path()},{"skipCapacity",true},{"scadaPid",QString::number(QCoreApplication::applicationPid())},
            {"scadaExecutable",QCoreApplication::applicationFilePath()},{"localForwardSocket",socket}};
        const auto rows=app::collectSystemProbe(config)["processes"].toArray();bool platform=false,forward=false;
        for(const auto &value:rows) {const auto row=value.toObject();platform|=row["id"].toString()==QString::number(QCoreApplication::applicationPid())&&row["name"]=="管理服务";
            forward|=row["id"].toString()==QString::number(process.processId())&&row["name"]=="采集转发服务";}
        auto wrong=config;wrong["localForwardSocket"]=dir.filePath("other.sock");
        const auto isolated=app::collectSystemProbe(wrong)["processes"].toArray();
        process.kill();process.waitForFinished();return platform&&forward&&rows.size()==2&&isolated.size()==1;
    };
    QVERIFY(run(false));QVERIFY(run(true));QVERIFY(run(false,true));
    const auto firstSocket=dir.filePath("first.sock"), secondSocket=dir.filePath("second.sock");QProcess first,second;
    first.start(binary,{"--system-info-forward-fixture","--local-runtime-socket",firstSocket});
    second.start(binary,{"--system-info-forward-fixture","--local-runtime-socket",secondSocket});
    QVERIFY(first.waitForStarted(5000));QVERIFY(second.waitForStarted(5000));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(firstSocket)&&QFileInfo::exists(secondSocket),5000);
    QJsonObject configuration{{"dataDirectory",dir.path()},{"skipCapacity",true},{"scadaPid",QString::number(QCoreApplication::applicationPid())},
        {"scadaExecutable",QCoreApplication::applicationFilePath()},{"localForwardSocket",firstSocket}};
    const auto rows=app::collectSystemProbe(configuration)["processes"].toArray();QSet<QString> ids;
    for(const auto &v:rows)ids.insert(v.toObject()["id"].toString());
    QVERIFY(ids.contains(QString::number(first.processId())));QVERIFY(!ids.contains(QString::number(second.processId())));
    first.kill();second.kill();first.waitForFinished();second.waitForFinished();
#endif
}
void helperIsIsolatedAndSlowCapacityDoesNotStopCpu(){
#ifdef Q_OS_LINUX
    qputenv("PC_TEST_SYSTEM_PROBE_SLOW_CAPACITY","1");
    app::SystemInfoService s("/tmp","/tmp");s.start();
    QTRY_VERIFY_WITH_TIMEOUT(s.metrics()["latest"].isObject(),4000);
    QVERIFY(!s.metrics()["latest"].toObject()["memory"].toObject().isEmpty());
    const auto fs=s.metrics()["latest"].toObject()["filesystems"].toArray();QVERIFY(!fs.isEmpty());QCOMPARE(fs[0].toObject()["status"].toString(),QString("unavailable"));
    QElapsedTimer elapsed;elapsed.start();s.stop();QVERIFY(elapsed.elapsed()<1000);qunsetenv("PC_TEST_SYSTEM_PROBE_SLOW_CAPACITY");
#else
    QSKIP("Linux probe helper");
#endif
}
void failedProbeDoesNotInventZero(){
    app::SystemInfoService s("/tmp","/tmp",[]{return QJsonObject{};});s.start();QTRY_COMPARE_WITH_TIMEOUT(s.info()["status"].toString(),QString("unavailable"),1000);QVERIFY(s.metrics()["latest"].isNull());QVERIFY(!s.metrics()["reason"].toString().isEmpty());s.stop();
}
void periodicSamplerIsSharedAndRestarts(){
    std::atomic_int probes{0};app::SystemInfoService s("/tmp","/tmp",[&]{++probes;return raw();});s.start();QTRY_VERIFY_WITH_TIMEOUT(probes.load()==1,1000);QTRY_VERIFY_WITH_TIMEOUT(s.metrics()["latest"].isObject(),1000);
    const auto generation=s.metrics()["generation"];for(int i=0;i<100;++i)s.metrics();QCOMPARE(probes.load(),1);s.stop();s.start();QTRY_VERIFY_WITH_TIMEOUT(probes.load()==2,1000);QVERIFY(s.metrics()["generation"]!=generation);s.stop();
}
};
int main(int argc,char **argv) {
    QCoreApplication application(argc,argv);
    const auto args=application.arguments();
    if(args.contains("--system-info-forward-fixture")||args.value(1)=="--forward-local-control-runtime") {
        const auto index=args.value(1)=="--forward-local-control-runtime"?1:args.indexOf("--local-runtime-socket");
        if(index<0||index+1>=args.size())return 2;const auto path=args[index+1];
        QLockFile lock(path+".lock");if(!lock.tryLock())return 3;QLocalServer listener;if(!listener.listen(path))return 4;
        return application.exec();
    }
    if(application.arguments().contains("--internal-system-info-probe")) {
        if(qEnvironmentVariableIsSet("PC_TEST_SYSTEM_PROBE_SLOW_CAPACITY")) {
            QFile input;if(!input.open(stdin,QIODevice::ReadOnly))return 2;
            const auto config=QJsonDocument::fromJson(input.readAll()).object();
            if(config["capacityOnly"].toBool())QThread::sleep(10);
            const auto result=QJsonDocument(app::collectSystemProbe(config)).toJson(QJsonDocument::Compact);
            QFile output;if(!output.open(stdout,QIODevice::WriteOnly))return 3;return output.write(result)==result.size()?0:3;
        }
        return app::systemInfoProbeMain();
    }
    SystemInfoTest test;return QTest::qExec(&test,argc,argv);
}
#include "test_system_info.moc"
