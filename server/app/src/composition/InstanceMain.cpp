#include "powercommscada/app/InstanceMain.h"
#include "powercommscada/app/InstanceConfigurationStore.h"
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/WebShellHttpApi.h"
#include "powercommscada/transport/QtHttpTransport.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLockFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPromise>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QRunnable>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QTcpSocket>
#include <QThreadPool>
#include <QTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QElapsedTimer>
#include <QUrl>
#include <atomic>
#include <csignal>

namespace powercommscada::app {
namespace {
volatile std::sig_atomic_t stopRequested=0;
extern "C" void stopInstance(int){stopRequested=1;}
bool localHost(const QString &host){return host=="localhost"||QHostAddress(host).isLoopback();}
bool sameToken(const QByteArray &a,const QByteArray &b){if(a.size()!=b.size())return false;unsigned char d=0;for(int i=0;i<a.size();++i)d|=a[i]^b[i];return d==0;}
transport::HttpResponse errorResponse(int status,const QString &code){return transport::HttpResponse::json({{"code",code}},status);}
bool jsonFile(const QString &path,QJsonObject *out){
    QFile f(path);const QFileInfo info(f);
    if(!info.isAbsolute()||info.isSymLink()||!info.isFile()||info.size()>2*1024*1024||!f.open(QIODevice::ReadOnly))return false;
    QJsonParseError e;const auto doc=QJsonDocument::fromJson(f.readAll(),&e);
    if(e.error!=QJsonParseError::NoError||!doc.isObject())return false;*out=doc.object();return true;
}
bool secretEnvironment(const QString &path,QProcessEnvironment *environment){
    if(path.isEmpty())return true;
    QFile f(path);const QFileInfo info(f);
    if(!info.isAbsolute()||info.isSymLink()||!info.isFile()||info.size()>1024*1024
        ||info.permissions()!=(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadUser|QFile::WriteUser)
        ||!f.open(QIODevice::ReadOnly))return false;
    const QRegularExpression assignment("^(POWERCOMM[A-Z0-9_]*)=(?:'([^']*)'|\"([^\"]*)\"|([^\\s'\"]+))$");
    QSet<QString> names;
    for(const auto &raw:f.readAll().split('\n')){
        const auto line=QString::fromUtf8(raw).trimmed();if(line.isEmpty()||line.startsWith('#'))continue;
        const auto match=assignment.match(line);if(!match.hasMatch()||names.contains(match.captured(1)))return false;
        names.insert(match.captured(1));QString value;
        for(int group=2;group<=4;++group)if(!match.captured(group).isNull())value=match.captured(group);
        environment->insert(match.captured(1),value);
    }
    return true;
}
QString forwardExecutable(){
    const auto bin=QCoreApplication::applicationDirPath();
    for(const auto &path:{bin+"/powercomm-forwarderd",QDir::cleanPath(bin+"/../forward/powercomm-forwarderd")})
        if(QFileInfo(path).isExecutable())return path;
    return {};
}
QStringList managedArguments(const QJsonObject &config,const QString &directory){
    if(config.value("schemaVersion")!=1||config.value("mode")!="managed"||config.value("nodeId").toString().isEmpty())return {};
    const auto scada=config.value("scada").toObject();
    QStringList args{"--managed-snapshot",directory+"/managed-snapshot.json","--managed-node-id",config.value("nodeId").toString(),
        "--managed-authority-id",config.value("authorityId").toString(),"--managed-machine-id",config.value("machineId").toString()};
    for(const auto &pair:QList<QPair<QString,QString>>{{"host","scada-host"},{"peerName","scada-peer-name"},{"caFile","scada-ca"},
        {"certificateFile","scada-client-cert"},{"privateKeyFile","scada-client-key"}}){
        const auto value=scada.value(pair.first).toString();if(value.isEmpty())return {};args<<"--"+pair.second<<value;
    }
    const auto port=scada.value("port").toInt();if(port<1||port>65535)return {};args<<"--scada-port"<<QString::number(port);
    if(config.value("allowFirstActivation").toBool())args<<"--allow-first-activation";
    return args;
}
}

int runInstanceMain(QCoreApplication &app){
    QCommandLineParser parser;parser.setApplicationDescription(QStringLiteral("SQLite 实例引导与业务启动"));parser.addHelpOption();
    parser.addOptions({{"instance","使用 SQLite 实例配置"},{"initialize-instance","显式创建新实例，拒绝覆盖已有实例"},
        {"initialize-only","仅创建新实例后退出，须与 initialize-instance 一起使用"},
        {"data-dir","已存在的本机私有目录","path"},{"origin","本机入口的精确 Origin","origin"},
        {"listen","HTTP 回环地址","address","127.0.0.1"},{"port","HTTP 端口","port","8000"},
        {"scada-config","辅控/集控选定后才读取的平台配置","path"},
        {"scada-secrets","辅控/集控选定后才读取的私有凭据文件","path"},
        {"managed-forward-config","辅控/集控选定后才读取的本机纳管节点配置","path"},
        {"managed-mysql-helper","选定平台后才调用的安装器数据库准备程序","path"}});parser.process(app);
    bool portOk=false;const auto port=parser.value("port").toUInt(&portOk);const QUrl origin(parser.value("origin"));
    const auto directory=parser.value("data-dir");const QHostAddress address(parser.value("listen"));
    if(!parser.isSet("instance")||!parser.positionalArguments().isEmpty()||!parser.isSet("data-dir")
        ||!QDir::isAbsolutePath(directory)||QDir::cleanPath(directory)!=directory||!portOk||port==0||port>65535
        ||!address.isLoopback()||!origin.isValid()||!localHost(origin.host())||!origin.userInfo().isEmpty()
        ||!origin.path().isEmpty()||origin.hasQuery()||origin.hasFragment()
        ||!QSet<QString>{"http","https"}.contains(origin.scheme())||origin.toString(QUrl::FullyEncoded)!=parser.value("origin")){
        qCritical("invalid instance startup arguments; a loopback origin and private directory are required");return 2;
    }
    const QJsonObject settings{{"listen",address.toString()},{"port",int(port)},{"origin",parser.value("origin")},
        {"scadaConfig",parser.value("scada-config")},{"scadaSecrets",parser.value("scada-secrets")},
        {"managedForwardConfig",parser.value("managed-forward-config")}};
    InstanceConfigurationStore store(directory);QString error;
    if(!store.open(parser.isSet("initialize-instance"),settings,&error)){qCritical().noquote()<<error;return 2;}
    if(parser.isSet("initialize-only"))return parser.isSet("initialize-instance")?0:2;
    QLockFile lock(directory+"/instance.lock");lock.setStaleLockTime(0);
    if(!lock.tryLock(0)){qCritical("instance is already running or its lock cannot be verified");return 3;}
    WebShellHttpApi web;if(!web.buildValid()){qCritical("instance Web resources unavailable");return 3;}
    QByteArray token;for(int i=0;i<8;++i)token+=QByteArray::number(QRandomGenerator::system()->generate(),16).rightJustified(8,'0');
    transport::QtHttpTransport http;QProcess platform,node,database,preparation;platform.setProcessChannelMode(QProcess::ForwardedChannels);node.setProcessChannelMode(QProcess::ForwardedChannels);
    QThreadPool pool;pool.setMaxThreadCount(1);std::atomic_int pending{0};bool stopping=false,transitioning=false,failed=false,controlledStop=false,healthInFlight=false,ready=false;
    QString launchedVersion,preparedVersion,preparationVersion;QElapsedTimer startup;QNetworkAccessManager network;
    std::function<void()> launch;
    const auto stopProcess=[&](QProcess &process){
        process.terminate();if(process.state()!=QProcess::NotRunning&&!process.waitForFinished(3000)){process.kill();process.waitForFinished(1000);}
    };
    const auto stopDatabase=[&]{
        if(database.state()==QProcess::NotRunning)return true;
        // MySQL may be confined by AppArmor and reject process signals even
        // from its owner. Use its own private socket, verify UUID, then SHUTDOWN.
        const auto current=store.read();const QFileInfo helper(parser.value("managed-mysql-helper"));QProcess shutdown;
        shutdown.start("/usr/bin/python3",{helper.absoluteFilePath(),"--stop","--instance-dir",directory,
            "--instance-id",current.value("instanceId").toString(),"--version",current.value("version").toString(),
            "--scada-config",settings.value("scadaConfig").toString(),"--scada-secrets",settings.value("scadaSecrets").toString(),
            "--release-dir",QDir(helper.absolutePath()).absoluteFilePath("../../..")});
        if(!shutdown.waitForFinished(20000)||shutdown.exitStatus()!=QProcess::NormalExit||shutdown.exitCode()!=0)return false;
        return database.state()==QProcess::NotRunning||database.waitForFinished(15000);
    };
    auto fail=[&](const QString &code){
        if(stopping||failed)return;failed=true;transitioning=false;
        http.stop();
        // A failed management/database process must not stop an already applied
        // acquisition runtime. Only an explicit instance shutdown stops both.
        controlledStop=true;stopProcess(platform);
        const auto current=store.read();
        if(current.value("operationStatus")=="pending"){
            stopProcess(node);
            if(!stopDatabase()){qCritical("managed database shutdown pending; refusing business rollback");app.exit(4);return;}
            if(!store.rollback(current.value("version").toString(),code)){qCritical("instance rollback could not be persisted");app.exit(4);return;}
            controlledStop=false;launchedVersion.clear();ready=false;
            QTimer::singleShot(0,&app,launch);return;
        }
        controlledStop=false;
        if(!store.phase("failed",code,current.value("version").toString())){qCritical("instance failure could not be persisted");app.exit(4);return;}
        if(!http.listen(address.toString(),quint16(port),&error)){qCritical("instance failure listener unavailable");app.exit(3);}
    };
    auto publicState=[&](QJsonObject state){state.remove("settings");return state;};
    const auto dispatch=[&](const transport::HttpRequest &request,bool mutation,bool retry){
        auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
        const auto reject=[&](int status,const QString &code){promise->addResult(errorResponse(status,code));promise->finish();return future;};
        if(stopping)return reject(503,"INSTANCE_STOPPING");
        if(!request.query.isEmpty()||(!mutation&&!request.body.isEmpty()))return reject(400,"INSTANCE_INVALID_REQUEST");
        if(mutation&&(request.headers.value("origin")!=parser.value("origin")
            ||!sameToken(request.headers.value("x-instance-token").toLatin1(),token)))return reject(403,"INSTANCE_SETUP_DENIED");
        QJsonObject body;if(mutation){QJsonParseError e;auto doc=QJsonDocument::fromJson(request.body,&e);body=doc.object();
            if(request.body.size()>1024||e.error!=QJsonParseError::NoError||!doc.isObject()
                ||!request.headers.value("content-type").startsWith("application/json")
                ||(retry?body!=QJsonObject{{"schemaVersion","1"}}:body.size()!=4||body.value("schemaVersion")!="1"||body.value("expectedVersion")!="0"))return reject(400,"INSTANCE_INVALID_REQUEST");}
        if(mutation&&!retry&&(!QSet<QString>{"forward","auxiliary","central"}.contains(body.value("business").toString())
            ||!QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$").match(body.value("operationId").toString()).hasMatch()))
            return reject(400,"INSTANCE_INVALID_REQUEST");
        if(pending.fetch_add(1)>=4){--pending;return reject(503,"INSTANCE_BUSY");}
        pool.start(QRunnable::create([&,promise,body,mutation,retry]{
            QString problem;auto state=mutation&&!retry?store.select(body.value("business").toString(),body.value("operationId").toString(),&problem):store.read(&problem);
            auto response=state.isEmpty()?errorResponse(problem=="INSTANCE_SELECTION_CONFLICT"?409:503,problem=="INSTANCE_SELECTION_CONFLICT"?problem:"INSTANCE_SETTINGS_UNAVAILABLE")
                :transport::HttpResponse::json(publicState(state));
            response.headers.push_back(QPair<QByteArray,QByteArray>{"Cache-Control","no-store"});promise->addResult(response);promise->finish();--pending;
            if(mutation&&!state.isEmpty()&&state.value("version")!="0")QMetaObject::invokeMethod(&app,[&]{
                if(!stopping&&!transitioning&&platform.state()==QProcess::NotRunning){transitioning=true;QTimer::singleShot(250,&app,launch);}
            },Qt::QueuedConnection);
        }));return future;
    };
    http.addAsyncRoute("GET","/api/v1/instance",[&](const auto &r){return dispatch(r,false,false);});
    http.addAsyncRoute("POST","/api/v1/instance/business",[&](const auto &r){return dispatch(r,true,false);});
    http.addAsyncRoute("POST","/api/v1/instance/start",[&](const auto &r){return dispatch(r,true,true);});
    http.addRoute("GET","/api/v1/web/business",[&](const auto &request){
        const auto state=store.read();
        if(!request.query.isEmpty()||!request.body.isEmpty())return errorResponse(400,"INSTANCE_INVALID_REQUEST");
        if(state.value("phase")!="preparing")return errorResponse(503,"INSTANCE_RUNTIME_STARTING");
        QJsonObject body{{"schemaVersion","1"},{"state","fixed"},{"business",state.value("business")},{"version",state.value("version")},
            {"writable",false},{"reselectable",false},{"runtimeReady",false},{"instanceManaged",true}};
        for(const auto &key:{"operationId","operationBusiness","operationVersion","operationStatus","operationCode"})body.insert(key,state.value(key));
        auto response=transport::HttpResponse::json(body);response.headers.push_back({"Cache-Control","no-store"});return response;
    });
    const auto assets=web.assets();
    for(auto i=assets.cbegin();i!=assets.cend();++i){const auto path=i.key();http.addRoute("GET",path,[&,path](const auto &){
        auto response=web.asset(path);if(response.contentType.startsWith("text/html"))response.body.replace("<head>",
            "<head><meta name=\"powercomm-profile\" content=\"instance-setup\"><meta name=\"powercomm-instance-token\" content=\""+token+"\">");return response;});}
    for(const auto &path:web.documentRoutes())if(!assets.contains(path))http.addRoute("GET",path,[&](const auto &){
        auto response=web.index();response.body.replace("<head>","<head><meta name=\"powercomm-profile\" content=\"instance-setup\"><meta name=\"powercomm-instance-token\" content=\""+token+"\">");return response;});
    launch=[&]{
        if(stopping)return;failed=false;transitioning=true;
        const auto state=store.read();const auto business=state.value("business").toString();
        launchedVersion=state.value("version").toString();ready=false;startup.start();
        if(!QSet<QString>{"forward","auxiliary","central"}.contains(business)){transitioning=false;return;}
        if(!store.phase("starting",{},launchedVersion)){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}
        QStringList args;QStringList nodeArgs;const auto forward=forwardExecutable();
        auto environment=QProcessEnvironment::systemEnvironment();
        if(business=="forward"){
            if(forward.isEmpty()){fail("FORWARD_EXECUTABLE_UNAVAILABLE");return;}
            args={"--forward-local","--instance-id",state.value("instanceId").toString(),"--instance-version",launchedVersion,"--data-dir",directory,"--listen",address.toString(),"--port",QString::number(port),"--origin",parser.value("origin")};
            nodeArgs={"--local-runtime-socket",directory+"/runtime.sock"};
        }else{
            // This is deliberately the first read/validation of any platform/MySQL input.
            QJsonObject config;
            if(!jsonFile(settings.value("scadaConfig").toString(),&config)){fail("MYSQL_CONFIGURATION_REQUIRED");return;}
            const auto managed=config.value("instanceDatabase");
            if(!managed.isUndefined()){
                if(managed.toObject()!=QJsonObject{{"mode","managed-local"}}){fail("MYSQL_CONFIGURATION_INVALID");return;}
                if(preparedVersion!=launchedVersion){
                    const auto helper=parser.value("managed-mysql-helper");const QFileInfo info(helper);
                    if(!info.isAbsolute()||info.isSymLink()||!info.isFile()){fail("MANAGED_MYSQL_PREPARATION_FAILED");return;}
                    if(!store.phase("preparing",{},launchedVersion)){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}
                    if(!http.boundPort()&&!http.listen(address.toString(),quint16(port),&error)){fail("INSTANCE_RUNTIME_CONFIGURATION_FAILED");return;}
                    preparationVersion=launchedVersion;
                    preparation.start("/usr/bin/python3",{helper,"--instance-dir",directory,"--instance-id",state.value("instanceId").toString(),
                        "--version",launchedVersion,"--scada-config",settings.value("scadaConfig").toString(),"--scada-secrets",settings.value("scadaSecrets").toString(),
                        "--release-dir",QDir(info.absolutePath()).absoluteFilePath("../../..")});
                    if(!preparation.waitForStarted(3000)){fail("MANAGED_MYSQL_PREPARATION_FAILED");return;}
                    const auto version=preparationVersion;QTimer::singleShot(180000,&app,[&,version]{
                        if(!stopping&&preparationVersion==version&&preparation.state()!=QProcess::NotRunning)preparation.terminate();
                    });
                    return;
                }
                QJsonObject marker;
                if(!jsonFile(directory+"/mysql-control/ready.json",&marker)||marker.value("instanceId")!=state.value("instanceId")
                    ||marker.value("port")!=config.value("identity").toObject().value("mysql").toObject().value("port")){
                    fail("MANAGED_MYSQL_PREPARATION_FAILED");return;
                }
                const auto executable=marker.value("mysqld").toString();
                const QStringList databaseArgs{"--no-defaults","--datadir="+directory+"/mysql","--socket="+directory+"/mysql/mysql.sock",
                    "--pid-file="+directory+"/mysql/mysql.pid","--log-error="+directory+"/mysql/mysql.log","--mysqlx=0","--bind-address=127.0.0.1",
                    "--port="+QString::number(marker.value("port").toInt()),"--innodb-buffer-pool-size=67108864","--skip-log-bin","--max-allowed-packet=67108864"};
                if(!QFileInfo(executable).isExecutable()){fail("MYSQL_SERVER_PROGRAM_REQUIRED");return;}
                if(database.state()==QProcess::NotRunning){
                    QProcessEnvironment databaseEnvironment;databaseEnvironment.insert("PATH","/usr/sbin:/usr/bin:/sbin:/bin");
                    databaseEnvironment.insert("HOME",directory+"/mysql");databaseEnvironment.insert("LC_ALL","C");database.setProcessEnvironment(databaseEnvironment);
                    database.start(executable,databaseArgs);
                    if(!database.waitForStarted(3000)){fail("MANAGED_MYSQL_START_FAILED");return;}
                    QElapsedTimer waiting;waiting.start();bool connected=false;
                    while(waiting.elapsed()<15000&&database.state()!=QProcess::NotRunning){
                        QTcpSocket probe;probe.connectToHost("127.0.0.1",quint16(marker.value("port").toInt()));
                        if(probe.waitForConnected(100)){connected=true;break;}database.waitForFinished(50);
                    }
                    if(!connected){fail("MANAGED_MYSQL_START_FAILED");return;}
                }else if(database.program()!=executable||database.arguments()!=databaseArgs){fail("MANAGED_MYSQL_START_FAILED");return;}
                config.remove("instanceDatabase");
            }
            config.insert("businessPresentation",business);config.remove("businessSelection");
            config.insert("instanceControl",QJsonObject{{"directory",directory},{"instanceId",state.value("instanceId")},{"version",launchedVersion}});
            config.insert("http",QJsonObject{{"listenAddress",address.toString()},{"port",int(port)}});
            if(!config.contains("auditJournal")){
                const auto path=directory+"/audit";const QFileInfo info(path);
                if(info.exists()&&(info.isSymLink()||!info.isDir())){fail("INSTANCE_AUDIT_DIRECTORY_INVALID");return;}
                if(!info.exists()&&!QDir(directory).mkdir("audit",QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner)){
                    fail("INSTANCE_AUDIT_DIRECTORY_INVALID");return;
                }
                config.insert("auditJournal",QJsonObject{{"directory",path},{"instanceId",state.value("instanceId")},{"maximumBytes",64*1024*1024}});
            }
            auto identity=config.value("identity").toObject();identity.insert("allowedOrigins",QJsonArray{parser.value("origin")});config.insert("identity",identity);
            const auto mysql=identity.value("mysql").toObject();
            if(!identity.value("enabled").toBool()||!localHost(mysql.value("host").toString())){fail("LOCAL_MYSQL_CONFIGURATION_REQUIRED");return;}
            if(!QSqlDatabase::isDriverAvailable("QMYSQL")){fail("MYSQL_DRIVER_UNAVAILABLE");return;}
            QTcpSocket probe;probe.connectToHost(mysql.value("host").toString(),quint16(mysql.value("port").toInt(3306)));
            if(!probe.waitForConnected(1500)){fail("LOCAL_MYSQL_UNAVAILABLE");return;}probe.abort();
            const auto path=directory+"/selected-server.json";QSaveFile output(path);output.setDirectWriteFallback(false);
            if(!output.open(QIODevice::WriteOnly)||!output.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
                ||output.write(QJsonDocument(config).toJson())<0||!output.commit()){fail("INSTANCE_RUNTIME_CONFIGURATION_FAILED");return;}
            const auto loaded=loadAppConfig(path);if(!loaded.ok()){fail("MYSQL_CONFIGURATION_INVALID");return;}
            if(!secretEnvironment(settings.value("scadaSecrets").toString(),&environment)){fail("MYSQL_CREDENTIALS_UNAVAILABLE");return;}
            const auto hasSecret=[&](const QString &reference){
                return EnvironmentSecretProvider::isValidReference(reference)&&!environment.value(reference.mid(4)).isEmpty();
            };
            if(!loaded.config.identity.mysql.allowEmptyPassword&&!hasSecret(loaded.config.identity.mysql.passwordSecretRef)){
                fail("MYSQL_CREDENTIALS_REQUIRED");return;
            }
            for(const auto &reference:loaded.config.identity.passwordPepperSecretRefs)
                if(!hasSecret(reference)){fail("IDENTITY_CREDENTIALS_REQUIRED");return;}
            if(!loaded.config.identity.bootstrapInitialPasswordSecretRef.isEmpty()&&!hasSecret(loaded.config.identity.bootstrapInitialPasswordSecretRef)){
                fail("IDENTITY_CREDENTIALS_REQUIRED");return;
            }
            args={"--config",path};
            if(!settings.value("managedForwardConfig").toString().isEmpty()){
                // Preserve explicitly existing managed authority, otherwise use
                // a separate private directory from local forwarding/config.
                QString nodeDirectory=directory;
                if(!QFileInfo::exists(directory+"/authority.json")&&!QFileInfo::exists(directory+"/managed-snapshot.json")){
                    nodeDirectory=directory+"/managed-node";const QFileInfo info(nodeDirectory);
                    if(info.exists()&&(info.isSymLink()||!info.isDir())){fail("MANAGED_NODE_CONFIGURATION_INVALID");return;}
                    if(!info.exists()&&!QDir(directory).mkdir("managed-node",QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner)){
                        fail("MANAGED_NODE_CONFIGURATION_INVALID");return;
                    }
                }
                QJsonObject nodeConfig;if(forward.isEmpty()||!jsonFile(settings.value("managedForwardConfig").toString(),&nodeConfig)
                    ||(nodeArgs=managedArguments(nodeConfig,nodeDirectory)).isEmpty()){fail("MANAGED_NODE_CONFIGURATION_INVALID");return;}
            }
        }
        http.stop();
        if(!nodeArgs.isEmpty()){
            if(node.state()==QProcess::NotRunning){node.start(forward,nodeArgs);if(!node.waitForStarted(3000)){fail("FORWARD_START_FAILED");return;}}
            else if(node.program()!=forward||node.arguments()!=nodeArgs){fail("RUNNING_NODE_CONFIGURATION_CHANGED");return;}
        }
        if(origin.scheme()=="http")environment.insert("POWERCOMMSCADA_INSECURE_LAN_HTTP","1");
        platform.setProcessEnvironment(environment);platform.start(QCoreApplication::applicationFilePath(),args);
        if(!platform.waitForStarted(3000)){fail(business=="forward"?"FORWARD_PLATFORM_START_FAILED":"MYSQL_PLATFORM_START_FAILED");return;}
        transitioning=false;
    };
    QObject::connect(&preparation,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&app,[&](int code,QProcess::ExitStatus status){
        if(stopping)return;
        const auto diagnostic=QString::fromUtf8(preparation.readAllStandardError()).trimmed();
        if(code!=0||status!=QProcess::NormalExit){fail(diagnostic=="MYSQL_SERVER_PROGRAM_REQUIRED"?diagnostic:QStringLiteral("MANAGED_MYSQL_PREPARATION_FAILED"));return;}
        if(store.read().value("version")!=preparationVersion){fail("INSTANCE_SELECTION_CONFLICT");return;}
        preparedVersion=preparationVersion;QTimer::singleShot(0,&app,launch);
    });
    QObject::connect(&platform,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&app,[&](int,QProcess::ExitStatus){
        if(controlledStop)return;
        fail(store.read().value("business")=="forward"?"FORWARD_PLATFORM_STOPPED":"MYSQL_PLATFORM_START_FAILED");});
    QObject::connect(&node,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&app,[&](int,QProcess::ExitStatus){if(!controlledStop)fail("FORWARD_RUNTIME_STOPPED");});
    if(!http.listen(address.toString(),quint16(port),&error)){qCritical("instance HTTP listener unavailable");return 3;}
    if(store.read().value("version")!="0"){transitioning=true;QTimer::singleShot(0,&app,launch);}
    QTimer supervisor;supervisor.setInterval(500);
    QObject::connect(&supervisor,&QTimer::timeout,&app,[&]{
        if(stopping||transitioning)return;
        const auto state=store.read();if(state.isEmpty()){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}
        if(state.value("version")!="0"&&state.value("version")!=launchedVersion){
            // A committed authenticated reselection is the only reason to stop
            // the empty acquisition executor as part of a business transition.
            controlledStop=true;http.stop();stopProcess(platform);stopProcess(node);
            if(!stopDatabase()){qCritical("managed database shutdown pending; refusing business transition");app.exit(4);return;}
            controlledStop=false;launch();return;
        }
        if(failed||ready||launchedVersion.isEmpty())return;
        if(startup.elapsed()>25000){fail("INSTANCE_RUNTIME_NOT_READY");return;}
        if(healthInFlight)return;healthInFlight=true;
        const auto version=launchedVersion,business=state.value("business").toString();
        QNetworkRequest request(QUrl(parser.value("origin")+"/api/v1/health"));request.setTransferTimeout(1000);
        auto *reply=network.get(request);
        QObject::connect(reply,&QNetworkReply::finished,&app,[&,reply,version,business]{
            healthInFlight=false;const auto value=QJsonDocument::fromJson(reply->readAll()).object();
            const bool ok=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200&&value.value("business")==business;reply->deleteLater();
            if(!stopping&&!failed&&version==launchedVersion&&ok){
                if(store.read().value("version")!=version)return;
                if(!store.complete(version)){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}ready=true;
            }
        });
    });supervisor.start();
    stopRequested=0;std::signal(SIGINT,stopInstance);std::signal(SIGTERM,stopInstance);QTimer poll;poll.setInterval(100);
    QObject::connect(&poll,&QTimer::timeout,&app,[&]{if(stopRequested)app.quit();});poll.start();
    const int result=app.exec();stopping=true;http.stop();pool.waitForDone();
    preparation.terminate();if(preparation.state()!=QProcess::NotRunning)preparation.waitForFinished(25000);
    platform.terminate();node.terminate();
    for(auto *process:{&platform,&node})if(process->state()!=QProcess::NotRunning&&!process->waitForFinished(5000)){process->kill();process->waitForFinished(1000);}
    if(!stopDatabase()){qCritical("managed database shutdown pending");return 4;}
    return result;
}
}
