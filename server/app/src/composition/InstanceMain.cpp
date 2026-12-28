#include "powercommscada/app/InstanceMain.h"
#include "powercommscada/app/InstanceConfigurationStore.h"
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/WebShellHttpApi.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/transport/BeastHttpTransport.h"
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
#include <QUuid>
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
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#endif

namespace powercommscada::app {
namespace {
volatile std::sig_atomic_t stopRequested=0;
extern "C" void stopInstance(int){stopRequested=1;}
bool localHost(const QString &host){return host=="localhost"||QHostAddress(host).isLoopback();}
bool syncDirectory(const QString &directory)
{
#ifdef Q_OS_UNIX
    const auto path = QFile::encodeName(directory);
    const auto descriptor = ::open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (descriptor < 0) return false;
    const bool synced = ::fsync(descriptor) == 0;
    ::close(descriptor);
    return synced;
#else
    return false;
#endif
}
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
        {"business","安装时确定的业务：forward/auxiliary/central","business"},
        {"isolated-forward-control","仅采集转发：旧版兼容选项，本机运行进程已由普通实例启动"},
        {"data-dir","已存在的本机私有目录","path"},{"origin","本机入口的精确 Origin","origin"},
        {"listen","HTTP 回环地址","address","127.0.0.1"},{"port","HTTP 端口","port","8000"},
        {"scada-config","辅控/集控选定后才读取的平台配置","path"},
        {"scada-secrets","辅控/集控选定后才读取的私有凭据文件","path"},
        {"managed-forward-config","辅控/集控选定后才读取的本机纳管节点配置","path"},
        {"managed-mysql-helper","选定平台后才调用的安装器数据库准备程序","path"}});parser.process(app);
    bool portOk=false;const auto port=parser.value("port").toUInt(&portOk);const QUrl origin(parser.value("origin"));
    const auto directory=parser.value("data-dir");const QHostAddress address(parser.value("listen"));
    if(!parser.isSet("instance")||!QSet<QString>{"forward","auxiliary","central"}.contains(parser.value("business"))||!parser.positionalArguments().isEmpty()||!parser.isSet("data-dir")
        ||(parser.isSet("isolated-forward-control")&&parser.value("business")!="forward")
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
    if(parser.isSet("initialize-instance")&&store.select(parser.value("business"),"install-"+QUuid::createUuid().toString(QUuid::WithoutBraces),&error).isEmpty()){
        qCritical("fixed business initialization failed; rerun the installer to create a fresh instance");return 2;
    }
    const auto installed=store.read();
    if(installed.value("business")!=parser.value("business")||installed.value("version")!="1"){
        qCritical("instance business does not match installation; rerun the installer to create a fresh instance");return 2;
    }
    if(parser.isSet("initialize-only"))return parser.isSet("initialize-instance")?0:2;
    QLockFile lock(directory+"/instance.lock");lock.setStaleLockTime(0);
    if(!lock.tryLock(0)){qCritical("instance is already running or its lock cannot be verified");return 3;}
    WebShellHttpApi web;if(!web.buildValid()){qCritical("instance Web resources unavailable");return 3;}
    transport::BeastHttpTransport http({}, [](QStringView, QStringView) { return std::size_t(64 * 1024); });
    QProcess platform,node,database,preparation;platform.setProcessChannelMode(QProcess::ForwardedChannels);node.setProcessChannelMode(QProcess::ForwardedChannels);
#ifdef Q_OS_UNIX
    // MySQL starts while the bootstrap listener still owns the entry port.
    // An inherited Asio socket would keep it bound after http.stop().
    for (auto *child : {&platform, &node, &database, &preparation})
        child->setUnixProcessParameters(QProcess::UnixProcessFlag::CloseFileDescriptors);
#endif
    QThreadPool pool;pool.setMaxThreadCount(1);std::atomic_int pending{0};bool stopping=false,transitioning=false,failed=false,controlledStop=false,healthInFlight=false,ready=false;
    QString launchedVersion,preparedVersion,preparationVersion;QElapsedTimer startup;QNetworkAccessManager network;
    std::function<void()> launch;
    std::shared_ptr<void> rebuildLease;
    const auto stopProcess=[&](QProcess &process){
        process.terminate();if(process.state()!=QProcess::NotRunning&&!process.waitForFinished(3000)){process.kill();process.waitForFinished(1000);}
    };
    const auto stopDatabase=[&]{
        if(database.state()==QProcess::NotRunning)return true;
        // MySQL may be confined by AppArmor and reject process signals even
        // from its owner. Use its own private socket, verify UUID, then SHUTDOWN.
        const auto current=store.read();const QFileInfo helper(parser.value("managed-mysql-helper"));QProcess shutdown;
#ifdef Q_OS_UNIX
        shutdown.setUnixProcessParameters(QProcess::UnixProcessFlag::CloseFileDescriptors);
#endif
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
        controlledStop=false;
        if(!store.phase("failed",code,current.value("version").toString())){qCritical("instance failure could not be persisted");app.exit(4);return;}
        if(!http.listen(address.toString(),quint16(port),&error)){qCritical("instance failure listener unavailable");app.exit(3);}
    };
    auto publicState=[&](QJsonObject state){state.remove("settings");return state;};
    const auto stopForRebuild = [&](QProcess &process) {
        if (process.state() == QProcess::NotRunning) return true;
        process.terminate();
        return process.waitForFinished(60000) && process.exitStatus() == QProcess::NormalExit
            && process.exitCode() == 0;
    };
    http.addRoute("GET","/api/v1/instance",[&](const auto &request){
        if(!request.query.isEmpty()||!request.body.isEmpty())return errorResponse(400,"INSTANCE_INVALID_REQUEST");
        auto response=transport::HttpResponse::json(publicState(store.read()));
        response.headers.push_back({"Cache-Control","no-store"});return response;
    });
    http.addRoute("GET","/api/v1/web/business",[&](const auto &request){
        const auto state=store.read();
        if(!request.query.isEmpty()||!request.body.isEmpty())return errorResponse(400,"INSTANCE_INVALID_REQUEST");
        QJsonObject body{{"schemaVersion","1"},{"state","fixed"},{"business",state.value("business")},{"version",state.value("version")},
            {"writable",false},{"reselectable",false},{"runtimeReady",false},{"instanceManaged",true}};
        for(const auto &key:{"operationId","operationBusiness","operationVersion","operationStatus","operationCode"})body.insert(key,state.value(key));
        auto response=transport::HttpResponse::json(body);response.headers.push_back({"Cache-Control","no-store"});return response;
    });
    const auto assets=web.assets();
    for(auto i=assets.cbegin();i!=assets.cend();++i){const auto path=i.key();http.addRoute("GET",path,[&,path](const auto &){
        auto response=web.asset(path);if(response.contentType.startsWith("text/html"))response.body.replace("<head>",
            "<head><meta name=\"powercomm-profile\" content=\"instance-status\">");return response;});}
    for(const auto &path:web.documentRoutes())if(!assets.contains(path))http.addRoute("GET",path,[&](const auto &){
        auto response=web.index();response.body.replace("<head>","<head><meta name=\"powercomm-profile\" content=\"instance-status\">");return response;});
    launch=[&]{
        if(stopping)return;failed=false;transitioning=true;
        const auto state=store.read();const auto business=state.value("business").toString();
        launchedVersion=state.value("version").toString();ready=false;startup.start();
        if(!QSet<QString>{"forward","auxiliary","central"}.contains(business)){transitioning=false;return;}
        if(!store.phase("starting",{},launchedVersion)){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}
        QStringList args;QStringList nodeArgs;
#ifdef Q_OS_UNIX
        const bool localComposition=business=="forward";
#else
        const bool localComposition=false;
#endif
        const auto forward=localComposition?QCoreApplication::applicationFilePath():forwardExecutable();
        auto environment=QProcessEnvironment::systemEnvironment();
        if(business=="forward"){
            if(forward.isEmpty()){fail("FORWARD_EXECUTABLE_UNAVAILABLE");return;}
            args={"--forward-local","--instance-id",state.value("instanceId").toString(),"--instance-version",launchedVersion,"--data-dir",directory,"--listen",address.toString(),"--port",QString::number(port),"--origin",parser.value("origin")};
            nodeArgs={localComposition?QStringLiteral("--forward-local-control-runtime"):QStringLiteral("--local-runtime-socket"),
                directory+"/runtime.sock"};
        }else{
            // This is deliberately the first read/validation of any platform/MySQL input.
            QJsonObject config;
            if(!jsonFile(settings.value("scadaConfig").toString(),&config)){fail("MYSQL_CONFIGURATION_REQUIRED");return;}
            const auto managed=config.value("instanceDatabase");
            QString rebuildNodeId, rebuildNodeDirectory;
            if (business == u"auxiliary" && managed.toObject() == QJsonObject{{"mode","managed-local"}}) {
                QJsonObject nodeConfig;
                if (jsonFile(settings.value("managedForwardConfig").toString(), &nodeConfig)
                    && nodeConfig.value("allowFirstActivation").toBool()
                    && localHost(nodeConfig.value("scada").toObject().value("host").toString())
                    && project::ProjectRebuildRequest::isIdentifier(nodeConfig.value("nodeId").toString())) {
                    rebuildNodeId = nodeConfig.value("nodeId").toString();
                }
            }
            if(!managed.isUndefined()){
                if(managed.toObject()!=QJsonObject{{"mode","managed-local"}}){fail("MYSQL_CONFIGURATION_INVALID");return;}
                if(preparedVersion!=launchedVersion){
                    const auto helper=parser.value("managed-mysql-helper");const QFileInfo info(helper);
                    if(!info.isAbsolute()||info.isSymLink()||!info.isFile()){fail("MANAGED_MYSQL_PREPARATION_FAILED");return;}
                    if(!store.phase("preparing",{},launchedVersion)){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}
                    if(!http.boundPort()&&!http.listen(address.toString(),quint16(port),&error)){fail("INSTANCE_RUNTIME_CONFIGURATION_FAILED");return;}
                    preparationVersion=launchedVersion;
                    preparation.start("/usr/bin/python3",{helper,"--instance-dir",directory,"--instance-id",state.value("instanceId").toString(),
                        "--version",launchedVersion,"--verify-only","--scada-config",settings.value("scadaConfig").toString(),"--scada-secrets",settings.value("scadaSecrets").toString(),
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
                    "--port="+QString::number(marker.value("port").toInt()),"--innodb-buffer-pool-size=67108864","--skip-log-bin","--max-allowed-packet=268435456"};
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
            config.insert("instanceControl",QJsonObject{{"directory",directory},{"instanceId",state.value("instanceId")},
                {"version",launchedVersion},{"projectRebuild",!rebuildNodeId.isEmpty()}});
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
                rebuildNodeDirectory = nodeDirectory;
            }
            if (business == u"auxiliary") {
                const auto operation = store.projectRebuild();
                if (!operation) { fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return; }
                if (InstanceConfigurationStore::projectRebuildPending(*operation)) {
                    auto stage = operation->value("stage").toString();
                    const auto operationId = operation->value("operationId").toString();
                    if (!rebuildLease) rebuildLease = store.configurationLock(true);
                    if (!rebuildLease || rebuildNodeId.isEmpty() || rebuildNodeDirectory.isEmpty()
                        || node.state() != QProcess::NotRunning || platform.state() != QProcess::NotRunning) {
                        fail("PROJECT_REBUILD_STOP_NOT_CONFIRMED");
                        return;
                    }
                    if (stage == u"accepted") {
                        if (!store.advanceProjectRebuild(operationId, stage, "rebuilding")) {
                            fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return;
                        }
                        stage = "rebuilding";
                    }
                    if (stage == u"rebuilding") {
                        auto rawRequest = *operation;
                        for (const auto &key : {"actorId","sessionId","authzVersion","stage","code"}) rawRequest.remove(key);
                        const auto request = project::ProjectRebuildRequest::parse(rawRequest);
                        if (!request) { fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return; }
                        const project::ProjectRebuildActor actor{operation->value("actorId").toString(),
                            operation->value("sessionId").toString(), operation->value("authzVersion").toString().toULongLong()};
                        const auto &sql = loaded.config.identity.mysql;
                        const persistence::mysql::MySqlProbeConfig connection{sql.host,sql.port,sql.databaseName,
                            sql.username,sql.connectOptions};
                        const auto password = environment.value(sql.passwordSecretRef.mid(4));
                        if (!http.boundPort() && !http.listen(address.toString(), quint16(port), &error)) {
                            fail("INSTANCE_RUNTIME_CONFIGURATION_FAILED"); return;
                        }
                        pool.start(QRunnable::create([&,request,actor,connection,password,operationId,rebuildNodeId] {
                            auto repository = persistence::mysql::MySqlProjectRepository::connect(connection, password);
                            const auto result = repository ? repository.value()->rebuild(*request, actor, rebuildNodeId)
                                : persistence::DbResult<void>::failure(repository.error());
                            QMetaObject::invokeMethod(&app, [&,operationId,result] {
                                if (stopping) return;
                                if (!result && result.error().code == persistence::DbErrorCode::CommitResultUnknown) {
                                    fail("PROJECT_REBUILD_RESULT_UNKNOWN"); return;
                                }
                                auto code = result ? QString{} : result.error().diagnosticCode;
                                if (!result && !code.startsWith("REBUILD_")) code = "REBUILD_STORAGE_FAILED";
                                if (!store.advanceProjectRebuild(operationId, "rebuilding",
                                        result ? "database_cleared" : "failed", code)) {
                                    fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return;
                                }
                                launch();
                            }, Qt::QueuedConnection);
                        }));
                        return;
                    }
                    if (stage == u"database_cleared" || stage == u"restarting") {
                        QLockFile nodeLock(rebuildNodeDirectory + "/forwarder.lock");
                        nodeLock.setStaleLockTime(0);
                        const auto snapshotPath = rebuildNodeDirectory + "/managed-snapshot.json";
                        const QFileInfo snapshot(snapshotPath);
                        const QFileInfo bundles(snapshotPath + ".bundles");
                        if (!nodeLock.tryLock(0) || snapshot.isSymLink() || bundles.isSymLink()
                            || (snapshot.exists() && (!snapshot.isFile() || !QFile::remove(snapshotPath)))
                            || (bundles.exists() && (!bundles.isDir() || !QDir(bundles.absoluteFilePath()).removeRecursively()))
                            || !syncDirectory(rebuildNodeDirectory)) {
                            fail("PROJECT_REBUILD_SNAPSHOT_CLEANUP_FAILED"); return;
                        }
                        if (stage == u"database_cleared"
                            && !store.advanceProjectRebuild(operationId, "database_cleared", "restarting")) {
                            fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return;
                        }
                    }
                }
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
        fail(store.read().value("business")=="forward"?"FORWARD_PLATFORM_STOPPED":
             ready?"SCADA_PLATFORM_STOPPED":"MYSQL_PLATFORM_START_FAILED");});
    QObject::connect(&node,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&app,[&](int,QProcess::ExitStatus){if(!controlledStop)fail("FORWARD_RUNTIME_STOPPED");});
    if(!http.listen(address.toString(),quint16(port),&error)){qCritical("instance HTTP listener unavailable");return 3;}
    if(store.read().value("version")!="0"){transitioning=true;QTimer::singleShot(0,&app,launch);}
    QTimer supervisor;supervisor.setInterval(500);
    QObject::connect(&supervisor,&QTimer::timeout,&app,[&]{
        if(stopping||transitioning)return;
        const auto state=store.read();if(state.isEmpty()){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}
        if(state.value("version")!="1"||state.value("business")!=parser.value("business")){
            fail("INSTANCE_BUSINESS_CHANGED");return;
        }
        if (ready && state.value("business") == QStringLiteral("auxiliary")) {
            const auto operation = store.projectRebuild();
            if (!operation) { fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return; }
            if (operation->value("stage") == QStringLiteral("accepted")) {
                rebuildLease = store.configurationLock(true);
                if (!rebuildLease) return;
                controlledStop = true;
                const bool stopped = stopForRebuild(node) && stopForRebuild(platform);
                controlledStop = false;
                if (!stopped) {
                    store.advanceProjectRebuild(operation->value("operationId").toString(),
                                                "accepted", "failed", "REBUILD_STOP_FAILED");
                    fail("PROJECT_REBUILD_STOP_NOT_CONFIRMED"); return;
                }
                launch();
                return;
            }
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
                if (rebuildLease) {
                    const auto operation = store.projectRebuild();
                    if (!operation || (operation->value("stage") == QStringLiteral("restarting")
                        && !store.advanceProjectRebuild(operation->value("operationId").toString(),
                                                        "restarting", "completed"))) {
                        fail("PROJECT_REBUILD_STATE_UNAVAILABLE"); return;
                    }
                    rebuildLease.reset();
                }
                if(!store.complete(version)){fail("INSTANCE_SETTINGS_UNAVAILABLE");return;}ready=true;
            }
        });
    });supervisor.start();
    stopRequested=0;std::signal(SIGINT,stopInstance);std::signal(SIGTERM,stopInstance);QTimer poll;poll.setInterval(100);
    QObject::connect(&poll,&QTimer::timeout,&app,[&]{if(stopRequested)app.quit();});poll.start();
    const int result=app.exec();stopping=true;http.stop();pool.waitForDone();
    preparation.terminate();if(preparation.state()!=QProcess::NotRunning)preparation.waitForFinished(25000);
    controlledStop=true;
    // Let the platform finish its SQL transactions before stopping its database.
    for(auto *process:{&platform,&node}){
        process->terminate();
        if(process->state()!=QProcess::NotRunning&&!process->waitForFinished(60000)){
            process->kill();process->waitForFinished(1000);
        }
    }
    if(!stopDatabase()){qCritical("managed database shutdown pending");return 4;}
    return result;
}
}
