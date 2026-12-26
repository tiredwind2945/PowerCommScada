#include "powercommscada/app/LocalForwardMain.h"
#include "mcp/LocalForwardMcp.h"
#include "powercommscada/app/InstanceRequestFence.h"
#include <QFileInfo>
#include <QCryptographicHash>
#include "powercommscada/app/LocalForwardHttpApi.h"
#include "powercommscada/app/LocalForwardControlHttpApi.h"
#include "powercommscada/app/LocalForwardRealtimeApi.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/WebShellHttpApi.h"
#include "powercommscada/app/SystemInfoHttpApi.h"
#include "powercommscada/identity/LocalForwardIdentityBackend.h"
#include "powercommscada/transport/BeastHttpTransport.h"
#include <powercomm/forwardwire/LocalMemoryLog.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QHostAddress>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <atomic>
#include <csignal>

namespace powercommscada::app {
namespace {
std::atomic_bool stopping{false};
extern "C" void signalStopLocalForward(int) { stopping.store(true); }
}
int runLocalForwardMain(QCoreApplication &application) {
    QCommandLineParser parser; parser.setApplicationDescription(QStringLiteral("本机采集转发服务"));
    parser.addHelpOption();
    const QCommandLineOption profile("forward-local",QStringLiteral("使用本机采集转发配置"));
    const QCommandLineOption data("data-dir",QStringLiteral("本机配置目录（绝对路径）"),"path");
    const QCommandLineOption listen("listen",QStringLiteral("内部 HTTP 监听地址（仅回环）"),"address","127.0.0.1");
    const QCommandLineOption port("port",QStringLiteral("内部 HTTP 监听端口"),"port","8000");
    const QCommandLineOption origin("origin",QStringLiteral("HTTPS 入口的精确 Origin"),"origin");
    parser.addOptions({profile,data,listen,port,origin,{"instance-id","SQLite 实例标识","id"},{"instance-version","SQLite 业务版本","version"}}); parser.process(application);
    bool portOk=false; const auto number=parser.value(port).toUInt(&portOk);
    const QHostAddress address(parser.value(listen)); const QUrl url(parser.value(origin));
    const auto directory=parser.value(data);
    const QHostAddress originAddress(url.host());
    const bool privateHttpOrigin = qEnvironmentVariable("POWERCOMMSCADA_INSECURE_LAN_HTTP") == QStringLiteral("1")
        && url.scheme() == "http" && originAddress.protocol() == QAbstractSocket::IPv4Protocol
        && (originAddress.isLoopback()
            || originAddress.isInSubnet(QHostAddress("10.0.0.0"), 8)
            || originAddress.isInSubnet(QHostAddress("172.16.0.0"), 12)
            || originAddress.isInSubnet(QHostAddress("192.168.0.0"), 16));
    if (!parser.isSet(profile) || !parser.isSet(data) || !QDir::isAbsolutePath(directory)
        || QDir::cleanPath(directory)!=directory || !portOk || number==0 || number>65535
        || address.isNull() || !address.isLoopback() || !parser.isSet(origin)
        || !url.isValid() || (url.scheme()!="https" && !privateHttpOrigin) || url.host().isEmpty() || !url.userInfo().isEmpty()
        || !url.path().isEmpty() || url.hasQuery() || url.hasFragment()
        || url.toString(QUrl::FullyEncoded)!=parser.value(origin)) {
        qCritical("invalid forward-local startup arguments"); return 2;
    }
    const auto instanceId=parser.value("instance-id"),instanceVersion=parser.value("instance-version");
    if(parser.isSet("instance-id")!=parser.isSet("instance-version"))return 2;
    if(parser.isSet("instance-id")){
        const auto s=InstanceConfigurationStore(directory).read();
        if(s.isEmpty()||s.value("instanceId")!=instanceId||s.value("business")!="forward"||s.value("version")!=instanceVersion)return 2;
    }
    PowerComm::ForwardWire::LocalMemoryLog::install();
    identity::BoundedAuthenticationWorker auth([](QString *) { return identity::createLocalForwardIdentityBackend(); });
    auto commitGate=std::make_shared<std::mutex>();
    auth.setAuthorizationMutationFence([commitGate]()->std::shared_ptr<void>{
        auto lock=std::make_shared<std::unique_lock<std::mutex>>(*commitGate,std::try_to_lock);return lock->owns_lock()?lock:std::shared_ptr<void>{};
    });
    QString error; if (!auth.start(&error)) { qCritical("local identity initialization failed"); return 3; }
    LocalForwardWorker worker(directory,QDir(directory).filePath("runtime.sock"));
    if (!worker.start(&error)) { qCritical("local configuration initialization failed"); auth.stop(); return 3; }
    AuthenticationHttpPolicy policy; policy.allowedOrigins.insert(parser.value(origin));
    AuthenticationHttpApi identityApi(auth,policy);
    SystemInfoService systemInfo(directory,QString{}, {}, true);
    SystemInfoHttpApi systemInfoApi(auth,systemInfo);
    const auto identity=instanceId.isEmpty()?"legacy-"+QString::fromLatin1(QCryptographicHash::hash(directory.toUtf8(),QCryptographicHash::Sha256).toHex()):instanceId;
    LocalForwardHttpApi localApi(auth,worker,policy,nullptr,identity);
    LocalForwardControlHttpApi controlConfigApi(auth,worker,policy,commitGate);
    LocalForwardMcp mcp(worker,directory,identity,parser.value(origin));
    const bool mcpAvailable=mcp.start();
    if (!mcpAvailable) qWarning("local MCP listener unavailable");
    LocalForwardRealtimeApi realtime(localApi,policy);
    WebShellHttpApi web;
    if (!web.buildValid()) { qCritical("web resources unavailable"); worker.stop(); auth.stop(); return 3; }
    auto fence = instanceId.isEmpty() ? transport::RequestFence{}
        : instanceRequestFence(directory, instanceId, "forward", instanceVersion);
    transport::BeastHttpTransport http(std::move(fence), LocalForwardHttpApi::bodyLimit);
    const auto documentRoutes=web.documentRoutes();
    const auto localAsset=[&web](const QString &path) {
        auto response=web.asset(path);
        if (response.status==200 && response.contentType.startsWith("text/html"))
            response.body.replace("<head>","<head><meta name=\"powercomm-profile\" content=\"forward-local\">");
        return response;
    };
    for (const auto &path : documentRoutes) http.addRoute("GET",path,[localAsset,path](const auto &) { return localAsset(path); });
    const auto documents=QSet<QString>(documentRoutes.begin(),documentRoutes.end());
    const auto assets=web.assets();
    for (auto i=assets.cbegin();i!=assets.cend();++i)
        if (!documents.contains(i.key())) http.addRoute("GET",i.key(),[localAsset,path=i.key()](const auto &) { return localAsset(path); });
    http.addRoute("GET","/api/v1/web/host",[](const auto &r) { return AuthenticationHttpApi::webHost(r); });
    http.addAsyncRoute("GET","/api/v1/web/business",[&](const auto &r) { return QtFuture::makeReadyValueFuture(AuthenticationHttpApi::webBusiness(r,u"forward")); });
    http.addRoute("GET","/api/v1/health",[](const auto &) { return transport::HttpResponse::json({{"schemaVersion","1"},{"status","ok"},{"business","forward"},{"mode","forward-local"}}); });
    http.addAsyncRoute("GET","/api/v1/web/context",[&identityApi](const auto &r) { return identityApi.webContext(r); });
    http.addAsyncRoute("POST","/api/v1/auth/login",[&identityApi](const auto &r) { return identityApi.login(r); });
    http.addAsyncRoute("GET","/api/v1/auth/me",[&identityApi](const auto &r) { return identityApi.currentSession(r); });
    http.addAsyncRoute("POST","/api/v1/auth/logout",[&identityApi](const auto &r) { return identityApi.logout(r); });
    http.addAsyncRoute("GET","/api/v1/system/info",[&systemInfoApi](const auto &r) { return systemInfoApi.read(r,false); });
    http.addAsyncRoute("GET","/api/v1/system/metrics",[&systemInfoApi](const auto &r) { return systemInfoApi.read(r,true); });
    using Action=LocalForwardHttpApi::Action;
    const auto route=[&](const QString &method,const QString &path,Action action) {
        http.addAsyncRoute(method,"/api/forward-local/v1/"+path,[&localApi,action](const auto &r) { return localApi.handle(r,action); });
    };
    route("GET","configuration",Action::Read); route("GET","directory",Action::Directory); route("GET","selection",Action::Selection); route("GET","catalog",Action::Catalog); route("GET","status",Action::Status);
    route("POST","draft",Action::SaveDraft); route("GET","draft",Action::ReadDraft); route("POST","publish",Action::PublishDraft); route("GET","drafts",Action::ListDrafts); route("POST","draft/discard",Action::DiscardDraft);
#ifdef Q_OS_LINUX
    if (mcpAvailable) {
        route("GET","mcp/grant",Action::ReadMcpGrant);
        route("POST","mcp/grant",Action::SetMcpGrant);
    }
#endif
    route("POST","apply",Action::Apply); route("POST","retry",Action::Retry);
    route("POST","rebuild",Action::Rebuild);
    route("POST","iec61850/model",Action::MmsModel);
    route("POST","point-table/parse",Action::Import); route("GET","backup",Action::Backup);
    route("POST","backup/preview",Action::Preview); route("POST","backup/restore",Action::Restore);
    route("GET","points",Action::Points);
    route("GET","changes",Action::Changes);
    route("GET","events",Action::Events);
    route("GET","channels",Action::Channels);
    route("GET","diagnostics",Action::Diagnostics);
    using ControlAction=LocalForwardControlHttpApi::Action;
    http.addAsyncRoute("GET","/api/forward-local/v1/control-targets",[&controlConfigApi](const auto &r){
        return controlConfigApi.handle(r,ControlAction::TargetRead);
    });
    http.addAsyncRoute("POST","/api/forward-local/v1/control-targets/save",[&controlConfigApi](const auto &r){
        return controlConfigApi.handle(r,ControlAction::TargetSave);
    });
    http.addAsyncRoute("POST","/api/forward-local/v1/control-targets/remove",[&controlConfigApi](const auto &r){
        return controlConfigApi.handle(r,ControlAction::TargetRemove);
    });
    http.addAsyncRoute("POST","/api/forward-local/v1/control-targets/apply",[&controlConfigApi](const auto &r){
        return controlConfigApi.handle(r,ControlAction::TargetBatch);
    });
    const auto controlRoute=[&](const QString &method,const QString &suffix,ControlAction action) {
        http.addAsyncRoute(method,"/api/forward-local/v1/control-routes"+suffix,[&controlConfigApi,action](const auto &r){
            return controlConfigApi.handle(r,action);
        });
    };
    controlRoute("GET","",ControlAction::Read); controlRoute("POST","/draft",ControlAction::Stage);
    controlRoute("POST","/publish",ControlAction::Publish); controlRoute("POST","/rollback",ControlAction::Rollback);
    controlRoute("POST","/retry-apply",ControlAction::RetryApply);
    controlRoute("POST","/import",ControlAction::Import); controlRoute("GET","/backup",ControlAction::Backup);
    const auto journalRoute=[&](const QString &method,const QString &suffix,ControlAction action) {
        http.addAsyncRoute(method,"/api/forward-local/v1/control-journal"+suffix,[&controlConfigApi,action](const auto &r){
            return controlConfigApi.handle(r,action);
        });
    };
    journalRoute("GET","/backup",ControlAction::JournalBackup);
    journalRoute("POST","/preview",ControlAction::JournalPreview);
    journalRoute("POST","/recover",ControlAction::JournalRecover);
    http.addWebSocketRoute("/api/forward-local/v1/realtime",
        [&realtime](const auto &request) { return realtime.canAccept(request); },
        [&realtime](const auto &request,auto *peer) { realtime.accept(request,peer); });
    if (!http.listen(address.toString(),quint16(number),&error)) { qCritical("local HTTP listener failed"); worker.stop(); auth.stop(); return 3; }
    systemInfo.start();
    stopping.store(false); std::signal(SIGINT,signalStopLocalForward); std::signal(SIGTERM,signalStopLocalForward);
    QTimer shutdown; shutdown.setInterval(200); QObject::connect(&shutdown,&QTimer::timeout,&application,[&application] {
        if (stopping.exchange(false)) application.quit();
    }); shutdown.start();
    const auto result=application.exec(); http.stop(); systemInfo.stop(); worker.stop(); auth.stop(); return result;
}
}
