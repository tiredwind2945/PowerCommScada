#include "../runtime/forwardruntimehost.h"
#include "../runtime/systemdwatchdog.h"
#include <QLoggingCategory>
#include "../integration/scada/managedconfigservice.h"
#include "../integration/scada/managedreconnect.h"
#include <QRandomGenerator>
#include "../integration/scada/managedscadatlsclient.h"
#include "../api/managementserver.h"
#include "../api/localruntimeservice.h"
#include <QDir>
#include <QLockFile>
#include <QEventLoop>
#include "../infrastructure/durableeventqueue.h"
#include "../../shared/maintenance/ProcessMaintenance.h"
#include <powercomm/forwardwire/LocalMemoryLog.h>
#include <powercomm/app/runtime/channelmanager.h>
#include "../infrastructure/durableobservationqueue.h"
#include "../infrastructure/configauthority.h"
#include <QJsonDocument>
#include <QJsonObject>

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslConfiguration>
#include <QSslSocket>
#include <utility>
#include <QTimer>
#include <QDebug>
#include <QUuid>

#include <csignal>
#include <algorithm>
#include <memory>

namespace {
volatile std::sig_atomic_t stopRequested = 0;
volatile std::sig_atomic_t maintenanceRequested = 0;
void requestMaintenance(int) { maintenanceRequested = 1; }

void requestStop(int)
{
    stopRequested = 1;
}

QByteArray readCredential(const QString &path)
{
    QFile file(path);
    constexpr qint64 maximumBytes = 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() < 1
        || file.size() > maximumBytes) return {};
    const QByteArray bytes = file.read(maximumBytes + 1);
    return bytes.size() == file.size() ? bytes : QByteArray{};
}

QSslConfiguration managedTls(const QCommandLineParser &parser)
{
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_3OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    const QByteArray certificate = readCredential(parser.value(QStringLiteral("scada-client-cert")));
    const QByteArray key = readCredential(parser.value(QStringLiteral("scada-client-key")));
    const QByteArray ca = readCredential(parser.value(QStringLiteral("scada-ca")));
    tls.setLocalCertificate(QSslCertificate(certificate, QSsl::Pem));
    QSslKey privateKey(key, QSsl::Rsa, QSsl::Pem);
    if (privateKey.isNull()) privateKey = QSslKey(key, QSsl::Ec, QSsl::Pem);
    tls.setPrivateKey(privateKey);
    tls.setCaCertificates(QSslCertificate::fromData(ca, QSsl::Pem));
    return tls;
}
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QLoggingCategory::setFilterRules(QStringLiteral("powercomm.comm.packet.*=false"));
    QCoreApplication::setOrganizationName(QStringLiteral("PowerComm"));
    QCoreApplication::setApplicationName(QStringLiteral("PowerCommForwarder"));
    QCoreApplication::setApplicationVersion(QStringLiteral(POWERCOMMFORWARDER_VERSION));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("PowerCommForwarder runtime bootstrap"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption projectOption({QStringLiteral("p"), QStringLiteral("project")},
        QStringLiteral("Explicit local schemaVersion=6 project JSON"), QStringLiteral("path"));
    parser.addOption(projectOption);
    parser.addOption({QStringLiteral("local-runtime-socket"),
        QStringLiteral("Run the local-only volatile runtime on a private Unix socket"),QStringLiteral("path")});
    const QCommandLineOption managedSnapshotOption(
        QStringLiteral("managed-snapshot"),
        QStringLiteral("Restore an already applied managed runtime snapshot"),
        QStringLiteral("path"));
    parser.addOption(managedSnapshotOption);
    const QCommandLineOption managedNodeOption(
        QStringLiteral("managed-node-id"),
        QStringLiteral("Configured local node ID for snapshot ownership check"),
        QStringLiteral("id"));
    parser.addOption(managedNodeOption);
    parser.addOption({QStringLiteral("observation-max-records"),
        QStringLiteral("Managed raw observation retention count (1..2097152; default 65536)"),QStringLiteral("count")});
    parser.addOption({QStringLiteral("observation-max-bytes"),
        QStringLiteral("Managed raw observation encoded retention bytes (65536..2147483648; default 67108864; excludes SQLite overhead)"),QStringLiteral("bytes")});
    parser.addOption({QStringLiteral("control-protocol-journal"), QStringLiteral("Explicit IEC104 protocol control SQLite journal for an authorized isolated environment"), QStringLiteral("path")});
    parser.addOption({QStringLiteral("control-protocol-automatic"),QStringLiteral("Explicit finite automatic protocol scenes; requires protocol journal")});
    parser.addOption({QStringLiteral("control-protocol-typed"),QStringLiteral("Explicit managed TI50 preset/execute for independently approved human commands; requires protocol journal")});
    parser.addOption({QStringLiteral("control-protocol-managed-direct"),QStringLiteral("Explicit managed IEC104 direct execution for independently approved humans; requires protocol journal")});
    parser.addOption({QStringLiteral("control-protocol-release"),QStringLiteral("Explicit audited protocol interlock release; requires protocol journal")});
    parser.addOption({QStringLiteral("control-simulation-journal"), QStringLiteral("Explicit isolated control simulator SQLite journal; never sends device commands"), QStringLiteral("path")});
    const QStringList scadaOptions{
        QStringLiteral("scada-host"), QStringLiteral("scada-port"),
        QStringLiteral("scada-peer-name"), QStringLiteral("scada-client-cert"),
        QStringLiteral("scada-client-key"), QStringLiteral("scada-ca"),
        QStringLiteral("managed-machine-id")};
    for (const QString &name : scadaOptions)
        parser.addOption({name, QStringLiteral("Explicit managed connection %1").arg(name),
                          QStringLiteral("value")});
    parser.addOption({QStringLiteral("allow-first-activation"),
        QStringLiteral("Allow an empty managed runtime only when the snapshot is absent")});
    parser.addOption({QStringLiteral("validate-only"),
        QStringLiteral("Validate and load the project without opening channels")});
    for (const QString &name : {QStringLiteral("management-address"), QStringLiteral("management-port"),
             QStringLiteral("data-dir"), QStringLiteral("web-root"), QStringLiteral("management-token-file"),
             QStringLiteral("management-cert"), QStringLiteral("management-key"), QStringLiteral("management-hostname")})
        parser.addOption({name, QStringLiteral("Local management service %1").arg(name), QStringLiteral("value")});
    parser.addOption({QStringLiteral("managed-authority-id"),
        QStringLiteral("Stable identity of the SCADA configuration owner"),QStringLiteral("id")});
    for (const QString &name : {QStringLiteral("authority-action"),QStringLiteral("authority-expected-generation"),
             QStringLiteral("authority-actor"),QStringLiteral("authority-reason")})
        parser.addOption({name,QStringLiteral("Offline configuration authority %1").arg(name),QStringLiteral("value")});
    parser.process(app);
    if (parser.isSet(QStringLiteral("local-runtime-socket"))) {
        if (parser.optionNames() != QStringList{QStringLiteral("local-runtime-socket")}
            || !parser.positionalArguments().isEmpty()) {
            qCritical() << "Local runtime mode does not accept other options"; return 2;
        }
        PowerComm::ForwardWire::LocalMemoryLog::install();
        PowerCommForwarder::LocalRuntimeService service; QString error;
        if (!service.listen(parser.value(QStringLiteral("local-runtime-socket")),&error)) {
            qCritical().noquote() << error; return 3;
        }
        std::signal(SIGINT,requestStop); std::signal(SIGTERM,requestStop);
        QTimer poll; poll.setInterval(100);
        QObject::connect(&poll,&QTimer::timeout,&app,[&] {
            if (stopRequested) { poll.stop(); service.shutdown(); app.quit(); }
        });
        poll.start(); return app.exec();
    }
    PowerCommForwarder::DurableObservationQueue::Limits observationLimits;
    const bool explicitObservationLimits=parser.isSet("observation-max-records")||parser.isSet("observation-max-bytes");
    if(explicitObservationLimits){
        if(!parser.isSet(managedSnapshotOption)||parser.isSet(projectOption)
            ||parser.isSet("management-port")||parser.isSet("authority-action")){
            qCritical()<<"Observation retention options require managed snapshot runtime mode";return 2;
        }
        const auto positiveDecimal=[&](const char *name,qint64 fallback,bool *ok){
            if(!parser.isSet(name))return fallback;
            const auto value=parser.value(name);
            if(value.isEmpty()||!std::all_of(value.begin(),value.end(),[](QChar c){return c>='0'&&c<='9';})){*ok=false;return qint64(0);}
            bool parsed=false;const auto result=value.toLongLong(&parsed);*ok=*ok&&parsed;return result;
        };
        bool valid=true;
        const auto records=positiveDecimal("observation-max-records",observationLimits.maximumObservations,&valid);
        observationLimits.maximumBytes=positiveDecimal("observation-max-bytes",observationLimits.maximumBytes,&valid);
        if(!valid||records<1||records>PowerCommForwarder::DurableObservationQueue::MaximumRetainedObservations){
            qCritical()<<"Observation retention budget is invalid";return 2;
        }
        observationLimits.maximumObservations=int(records);
        if(!PowerCommForwarder::DurableObservationQueue::validLimits(observationLimits)){
            qCritical()<<"Observation retention budget is invalid";return 2;
        }
    }
    if((parser.isSet("control-protocol-automatic")||parser.isSet("control-protocol-release")||parser.isSet("control-protocol-typed")||parser.isSet("control-protocol-managed-direct"))&&!parser.isSet("control-protocol-journal")){qCritical()<<"Automatic, typed and managed direct protocol and release require explicit protocol journal";return 2;}
    if(parser.isSet("control-protocol-journal")){
        const QFileInfo protocol(parser.value("control-protocol-journal"));
        const QFileInfo simulation(parser.value("control-simulation-journal"));
        const auto normalized=[](const QFileInfo &file){return file.exists()?file.canonicalFilePath():QDir::cleanPath(file.absoluteFilePath());};
        if(parser.isSet("management-port")||parser.isSet("authority-action")||!parser.isSet("scada-host")||parser.value("control-protocol-journal").isEmpty()||!protocol.isAbsolute()
            ||protocol.isDir()||(parser.isSet("control-simulation-journal")&&normalized(protocol)==normalized(simulation))){
            qCritical()<<"Protocol control requires managed SCADA mode and a separate absolute journal file";return 2;
        }
    }

    if (parser.isSet(QStringLiteral("authority-action"))) {
        if (parser.isSet(projectOption) || parser.isSet(QStringLiteral("management-port"))
            || parser.isSet(QStringLiteral("validate-only")) || parser.isSet(QStringLiteral("allow-first-activation"))
            || std::any_of(scadaOptions.begin(),scadaOptions.end(),[&](const QString &name){return parser.isSet(name);})) {
            qCritical()<<"Authority maintenance cannot start a runtime or connect to SCADA";return 2;
        }
        const QString directory=parser.value(QStringLiteral("data-dir"));
        if (directory.isEmpty() || !QFileInfo(directory).isDir() || QFileInfo(directory).isSymLink()) {
            qCritical()<<"Authority maintenance requires an existing non-symlink --data-dir";return 2;
        }
        QLockFile lock(QDir(directory).filePath("forwarder.lock"));lock.setStaleLockTime(0);
        if (!lock.tryLock()) {qCritical()<<"Stop the Forwarder before changing configuration authority";return 2;}
        PowerCommForwarder::ConfigAuthorityStore store(directory);
        PowerCommForwarder::ConfigAuthority authority;QString error;
        const QString action=parser.value(QStringLiteral("authority-action"));
        if (action=="status") {
            if (!store.load(&authority,&error)) {qCritical().noquote()<<error;return 2;}
        } else {
            bool valid=false;
            const int expected=parser.value(QStringLiteral("authority-expected-generation")).toInt(&valid);
            if (!valid || expected<0 || !store.transition(action,expected,
                    parser.value(QStringLiteral("managed-authority-id")),parser.value(managedNodeOption),
                    parser.value(managedSnapshotOption),parser.value(QStringLiteral("authority-actor")),
                    parser.value(QStringLiteral("authority-reason")),&authority,&error)) {
                qCritical().noquote()<<(error.isEmpty()?QStringLiteral("Explicit expected authority generation is required"):error);return 2;
            }
        }
        const QJsonObject state{{"generation",authority.generation},{"mode",authority.mode},
            {"ownerId",authority.ownerId},{"nodeId",authority.nodeId},{"resetLocalConfig",authority.resetLocalConfig}};
        qInfo().noquote()<<QJsonDocument(state).toJson(QJsonDocument::Compact);
        return 0;
    }
    if (parser.isSet(QStringLiteral("authority-expected-generation")) || parser.isSet(QStringLiteral("authority-actor"))
        || parser.isSet(QStringLiteral("authority-reason"))) {
        qCritical()<<"Authority annotations require --authority-action";return 2;
    }
    if (parser.isSet(QStringLiteral("management-port"))) {
        if (parser.isSet(projectOption) || parser.isSet(managedSnapshotOption)
            || parser.isSet(QStringLiteral("validate-only")) || parser.isSet(managedNodeOption)
            || parser.isSet(QStringLiteral("managed-authority-id"))
            || parser.isSet(QStringLiteral("allow-first-activation"))
            || std::any_of(scadaOptions.begin(), scadaOptions.end(), [&](const QString &name) {return parser.isSet(name);})) {
            qCritical() << "Local management and SCADA authority modes are mutually exclusive"; return 2;
        }
        PowerCommForwarder::ManagementServer::Options options;
        if (parser.isSet(QStringLiteral("management-cert")) || parser.isSet(QStringLiteral("management-key"))) {
            options.tls = powercomm::network::makeServerTls(
                readCredential(parser.value(QStringLiteral("management-cert"))).toStdString(),
                readCredential(parser.value(QStringLiteral("management-key"))).toStdString());
            if (!options.tls) {
                qCritical() << "Invalid management TLS credentials";
                return 2;
            }
        }
        bool validPort=false;
        const uint port=parser.value(QStringLiteral("management-port")).toUInt(&validPort);
        const QString directory=parser.value(QStringLiteral("data-dir"));
        if (!validPort || port>65535 || directory.isEmpty() || QFileInfo(directory).isSymLink() || !QDir().mkpath(directory)) {
            qCritical() << "Management requires a valid port and --data-dir"; return 2;
        }
        QLockFile writerLock(QDir(directory).filePath("forwarder.lock"));
        writerLock.setStaleLockTime(0);
        if (!writerLock.tryLock()) { qCritical() << "Data directory is already owned by another Forwarder"; return 2; }
        PowerCommForwarder::ConfigAuthority authority;QString authorityError;
        PowerCommForwarder::ConfigAuthorityStore authorityStore(directory);
        if (!authorityStore.authorizeStartup("local",{},{},{},&authority,&authorityError)) {
            qCritical().noquote()<<authorityError;return 2;
        }
        options.port=quint16(port); options.dataDirectory=directory;
        options.address=QHostAddress(parser.isSet(QStringLiteral("management-address"))
            ? parser.value(QStringLiteral("management-address")) : QStringLiteral("127.0.0.1"));
        options.webRoot=parser.value(QStringLiteral("web-root"));
        options.tokenFile=parser.value(QStringLiteral("management-token-file"));
        options.hostname=parser.value(QStringLiteral("management-hostname"));
        const auto managementAddress = options.address.toString();
        PowerCommForwarder::ManagementServer server;
        QString error;
        if (!server.start(std::move(options),&error)) {qCritical().noquote()<<error;return 3;}
        PowerCommForwarder::SystemdWatchdog watchdog([&server](std::function<void()> completed) {
            server.probeLiveness(std::move(completed));
        });
        watchdog.start();
        std::signal(SIGINT,requestStop);std::signal(SIGTERM,requestStop);
        QObject::connect(&server,&PowerCommForwarder::ManagementServer::stopped,&app,&QCoreApplication::quit);
        QTimer poll;poll.setInterval(100);
        QObject::connect(&poll,&QTimer::timeout,&app,[&] {
            if (!stopRequested) return;
            poll.stop();watchdog.stopping();server.shutdown();QTimer::singleShot(15000,&app,[&]{app.exit(4);});
        });
        poll.start();
        qInfo().noquote()<<"Management listening on"<<managementAddress<<server.port();
        return app.exec();
    }
    for (const QString &name : {QStringLiteral("management-address"),QStringLiteral("web-root"),
            QStringLiteral("management-token-file"),QStringLiteral("management-cert"),QStringLiteral("management-key"),QStringLiteral("management-hostname")}) {
        if (parser.isSet(name)) {qCritical()<<"Management options require --management-port";return 2;}
    }
    const bool standalone = parser.isSet(projectOption);
    const bool managed = parser.isSet(managedSnapshotOption);
    const bool scadaConnection = parser.isSet(scadaOptions.first());
    bool portValid = false;
    if (parser.isSet("control-simulation-journal") && !parser.isSet("scada-host")) {
        qCritical() << "Control simulation requires explicitly configured managed SCADA mode";
        return 2;
    }
    const uint requestedPort = parser.value(QStringLiteral("scada-port")).toUInt(&portValid);
    const bool allScadaOptions = std::all_of(scadaOptions.begin(), scadaOptions.end(),
        [&](const QString &name) { return parser.isSet(name) && !parser.value(name).isEmpty(); });
    if (standalone == managed || (managed && (!parser.isSet(managedNodeOption)
        || !parser.isSet(QStringLiteral("managed-authority-id"))
        || parser.isSet(QStringLiteral("validate-only"))))
        || (standalone && (parser.isSet(managedNodeOption) || parser.isSet(QStringLiteral("managed-authority-id"))))
        || (scadaConnection && (!managed || !allScadaOptions || !portValid
                                || requestedPort == 0 || requestedPort > 65535))
        || (!scadaConnection && (std::any_of(scadaOptions.begin(), scadaOptions.end(),
                [&](const QString &name) { return parser.isSet(name); })
            || parser.isSet(QStringLiteral("allow-first-activation"))))) {
        qCritical().noquote()
            << "Specify exactly one of --project or --managed-snapshot;"
               " managed snapshot requires --managed-node-id and --managed-authority-id;"
               " --validate-only requires --project;"
               " SCADA connection requires every --scada-* and --managed-machine-id option";
        return 2;
    }
    const bool snapshotExists = managed && (QFileInfo::exists(parser.value(managedSnapshotOption))
        || QFileInfo::exists(parser.value(managedSnapshotOption)+".bundles/committed.json")
        || QFileInfo(parser.value(managedSnapshotOption)+".bundles/committed.json").isSymLink());
    if (scadaConnection && !snapshotExists
        && !parser.isSet(QStringLiteral("allow-first-activation"))) {
        qCritical().noquote() << "Missing managed snapshot requires --allow-first-activation";
        return 2;
    }
    QSslConfiguration tls;
    if (scadaConnection) {
        tls = managedTls(parser);
        if (!QSslSocket::supportsSsl() || tls.localCertificate().isNull()
            || tls.privateKey().isNull() || tls.caCertificates().isEmpty()) {
            qCritical().noquote() << "Managed TLS credentials are missing or invalid";
            return 2;
        }
    }
    std::unique_ptr<PowerCommForwarder::DurableProtocolQueue> protocolQueue;
    std::unique_ptr<PowerCommForwarder::DurableEventQueue> eventQueue;
    std::unique_ptr<PowerCommForwarder::DurableObservationQueue> observationQueue;
    std::shared_ptr<PowerCommForwarder::DurableForwardQueue> forwardQueue;
    std::unique_ptr<QLockFile> eventWriterLock;
    if (managed) {
        const QString dataDirectory=parser.isSet(QStringLiteral("data-dir"))?parser.value(QStringLiteral("data-dir"))
            : QFileInfo(parser.value(managedSnapshotOption)).absolutePath();
        if (QFileInfo(dataDirectory).isSymLink() || !QDir().mkpath(dataDirectory)) {qCritical()<<"Cannot create managed event data directory";return 2;}
        eventWriterLock=std::make_unique<QLockFile>(QDir(dataDirectory).filePath("forwarder.lock"));
        eventWriterLock->setStaleLockTime(0);
        if (!eventWriterLock->tryLock()) {qCritical()<<"Managed data directory is already in use";return 2;}
        PowerCommForwarder::ConfigAuthority authority;QString authorityError;
        PowerCommForwarder::ConfigAuthorityStore authorityStore(dataDirectory);
        if (!authorityStore.authorizeStartup("managed",parser.value(QStringLiteral("managed-authority-id")),
                parser.value(managedNodeOption),parser.value(managedSnapshotOption),&authority,&authorityError)) {
            qCritical().noquote()<<authorityError;return 2;
        }
        eventQueue=std::make_unique<PowerCommForwarder::DurableEventQueue>();
        QEventLoop readyLoop;QTimer deadline;deadline.setSingleShot(true);bool ready=false;
        const auto connection=QObject::connect(eventQueue.get(),&PowerCommForwarder::DurableEventQueue::ready,&readyLoop,[&](bool ok){ready=ok;readyLoop.quit();});
        QObject::connect(&deadline,&QTimer::timeout,&readyLoop,&QEventLoop::quit);
        eventQueue->open(QDir(dataDirectory).filePath(authority.eventDatabase));deadline.start(10000);readyLoop.exec();
        QObject::disconnect(connection);
        if (!ready) {qCritical()<<"Managed durable event queue unavailable";return 3;}
        protocolQueue=std::make_unique<PowerCommForwarder::DurableProtocolQueue>();
        ready=false;const auto protocolReady=QObject::connect(protocolQueue.get(),&PowerCommForwarder::DurableProtocolQueue::ready,&readyLoop,[&](bool ok){ready=ok;readyLoop.quit();});
        protocolQueue->open(QDir(dataDirectory).filePath(QString("protocol-authority-%1.db").arg(authority.generation)));deadline.start(10000);readyLoop.exec();QObject::disconnect(protocolReady);
        if(!ready){qWarning()<<"PROTOCOL_EVIDENCE_QUEUE_UNAVAILABLE";protocolQueue.reset();}
        else QObject::connect(protocolQueue.get(),&PowerCommForwarder::DurableProtocolQueue::failed,&app,[]{qWarning()<<"PROTOCOL_EVIDENCE_QUEUE_DEGRADED";});
        observationQueue=std::make_unique<PowerCommForwarder::DurableObservationQueue>(observationLimits);
        ready=false;const auto observationReady=QObject::connect(observationQueue.get(),&PowerCommForwarder::DurableObservationQueue::ready,&readyLoop,[&](bool ok){ready=ok;readyLoop.quit();});
        observationQueue->open(QDir(dataDirectory).filePath(QString("observations-authority-%1.db").arg(authority.generation)));deadline.start(10000);readyLoop.exec();QObject::disconnect(observationReady);
        if(!ready){
            if(explicitObservationLimits){qCritical()<<"Explicit observation retention queue unavailable";return 3;}
            qWarning()<<"Recoverable observation capture unavailable";observationQueue.reset();
        }else{
            const auto budget=observationQueue->status();
            qInfo().noquote()<<"Observation retention budget records="+QString::number(observationLimits.maximumObservations)
                <<"encodedBytes="+QString::number(observationLimits.maximumBytes)
                <<"maximumDatabaseBytes="+budget["maximumDatabaseBytes"].toString()
                <<"retentionOverBudget="+(budget["retentionOverBudget"].toBool()?QStringLiteral("true"):QStringLiteral("false"));
        }
        forwardQueue=std::make_shared<PowerCommForwarder::DurableForwardQueue>();
        if(!forwardQueue->open(QDir(dataDirectory).filePath(QString("forwarding-authority-%1.db").arg(authority.generation)),&authorityError)) {
            qCritical().noquote()<<authorityError;return 3;
        }
        QObject::connect(eventQueue.get(),&PowerCommForwarder::DurableEventQueue::operationFailed,&app,
            [](const QString &code,const QString &message){qCritical().noquote()<<"Durable event capture failed"<<code<<message;});
    }
    std::unique_ptr<PowerCommForwarder::ForwardRuntimeHost> host;
    std::unique_ptr<PowerCommForwarder::Scada::ManagedConfigService> managedService;
    std::unique_ptr<PowerCommForwarder::Scada::ManagedScadaTlsClient> scadaClient;
    PowerComm::App::ProjectRuntime *runtime = nullptr;
    if (standalone) {
        QFile file(parser.value(projectOption));
        constexpr qint64 maxProjectBytes = 8 * 1024 * 1024;
        if (!file.open(QIODevice::ReadOnly) || file.size() < 0
            || file.size() > maxProjectBytes) {
            qCritical().noquote() << "Project file cannot be read or exceeds 8 MiB";
            return 2;
        }
        const QByteArray bytes = file.read(maxProjectBytes + 1);
        if (bytes.size() > maxProjectBytes || bytes.size() != file.size()) {
            qCritical().noquote() << "Project file read failed or exceeds 8 MiB";
            return 2;
        }
        host = std::make_unique<PowerCommForwarder::ForwardRuntimeHost>();
        const auto loaded = host->load(bytes,{},parser.isSet(QStringLiteral("validate-only")));
        if (!loaded) {
            qCritical().noquote() << "Project rejected:" << loaded.error().message;
            return 2;
        }
        if (parser.isSet(QStringLiteral("validate-only"))) {
            qInfo().noquote() << "Project validated and loaded";
            return 0;
        }
        runtime = &host->runtime();
    } else {
        managedService = std::make_unique<PowerCommForwarder::Scada::ManagedConfigService>(
            10000, parser.value(managedSnapshotOption));
        managedService->setProtocolQueue(protocolQueue.get());
        managedService->setEventQueue(eventQueue.get());
        managedService->setObservationQueue(observationQueue.get());
        managedService->setForwardQueue(forwardQueue);
        runtime = &managedService->runtime();
    }

    std::signal(SIGINT, requestStop);
    std::signal(SIGTERM, requestStop);
    powercomm::maintenance::ProcessMaintenance maintenance(QStringLiteral("Forward"));
    if (!maintenance.initialize()) return 4;
    bool maintenanceAccepted = false;
#ifdef Q_OS_LINUX
    if (maintenance.enabled()) std::signal(SIGUSR1, requestMaintenance);
#endif
    int result = 0;
    PowerCommForwarder::SystemdWatchdog managedWatchdog(
        [&](std::function<void()> complete) {
            if (eventQueue) eventQueue->probe(std::move(complete));
        });
    QTimer reconnectTimer;
    reconnectTimer.setSingleShot(true);
    PowerCommForwarder::Scada::ManagedReconnect reconnect;
    QObject::connect(runtime, &PowerComm::App::ProjectRuntime::stateChanged,
        &app, [&](PowerComm::App::ProjectRuntimeState state,
                  const PowerComm::App::AppError &error) {
            using PowerComm::App::ProjectRuntimeState;
            if (state == ProjectRuntimeState::Running)
                qInfo().noquote() << "Project runtime running";
            if (state == ProjectRuntimeState::Degraded)
                qWarning().noquote() << "Project runtime degraded:" << error.message;
            if (state == ProjectRuntimeState::Error
                && (!managedService || !managedService->isApplying())) {
                qCritical().noquote() << "Project runtime failed:" << error.message;
                result = 4;
                stopRequested = 1;
            }
            if (state == ProjectRuntimeState::Stopped && stopRequested)
                app.quit();
        });
    QTimer stopPoll;
    QTimer stopDeadline;
    stopDeadline.setSingleShot(true);
    QObject::connect(&stopDeadline, &QTimer::timeout, &app, [&] {
        qCritical().noquote() << "Project stop timed out";
        result = 4;
        app.quit();
    });
    stopPoll.setInterval(100);
    QObject::connect(&stopPoll, &QTimer::timeout, &app, [&] {
        if (maintenanceRequested) {
            maintenanceRequested = 0;
            if (maintenance.acceptRequest()) {
                maintenanceAccepted = true;
                stopRequested = 1;
                reconnectTimer.stop();
                managedWatchdog.stopping();
                // Block new prepare/activate/control input before draining runtime.
                if (managedService && managedService->isApplying()) result = 4;
                scadaClient.reset();
            }
        }
        if (!stopRequested) return;
        if (qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP") == 1)
            qInfo().noquote() << "FORWARD_PROCESS_STOP_REQUESTED";
        stopPoll.stop();
        stopDeadline.start(30000);
        if (runtime->state() == PowerComm::App::ProjectRuntimeState::Empty
            || runtime->state() == PowerComm::App::ProjectRuntimeState::Stopped) {
            app.quit();
            return;
        }
        const auto stopped = standalone ? host->stop() : runtime->stop();
        if (!stopped) {
            qCritical().noquote() << "Project stop failed:" << stopped.error().message;
            result = 4;
            app.quit();
        } else if (runtime->state() == PowerComm::App::ProjectRuntimeState::Stopped) {
            app.quit();
        }
    });
    stopPoll.start();
    if (standalone) {
        const auto started = host->start();
        if (!started) {
            qCritical().noquote() << "Project start failed:" << started.error().message;
            return 3;
        }
    } else {
        auto connectManaged = [&] {
            if (!scadaConnection || stopRequested) return;
            if (managedService->isApplying()) { reconnectTimer.start(250); return; }
            // A fresh client creates a fresh instance ID for each authenticated session.
            scadaClient.reset();
            if (!managedService->actualRevision().isEmpty() && managedService->pointSource()->needsResubscribe()
                && !managedService->pointSource()->attach(&managedService->runtime(), managedService->partitionPlan())) {
                qCritical().noquote() << "Managed point source resubscription failed";
                result = 4;
                stopRequested = 1;
                return;
            }
            PowerCommForwarder::Scada::ForwardHello hello;
            hello.nodeId = parser.value(managedNodeOption);
            hello.instanceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            hello.machineIdentityId = parser.value(QStringLiteral("managed-machine-id"));
            hello.mode = PowerCommForwarder::Scada::ForwardMode::Managed;
            hello.appliedConfigRevision = managedService->actualRevision();
            hello.capabilities = {QStringLiteral("configFirstApply"), QStringLiteral("configReplace"), QStringLiteral("configStateQuery"), QStringLiteral("capabilityNegotiationV1"),
                QStringLiteral("iec61850ResourcesV1"), QStringLiteral("iec61850BundleV1"),QStringLiteral("iec61850EngineeringV1"),QStringLiteral("iec61850DataV1"), QStringLiteral("recoveryObservationTransportV2")};
            if(managedService->derivedInputsAvailable())hello.capabilities.insert(QStringLiteral("derivedPointInputV1"));
            hello.capabilities.unite({QStringLiteral("largeSingleModelV1"),QStringLiteral("pointSnapshotSubsetV1"),QStringLiteral("pointDisplaySubsetV1"),QStringLiteral("publicationQuiesceV1"),QStringLiteral("ev8000PointOutputV1"),QStringLiteral("configEmptyStateV1"),QStringLiteral("runtimeBundleV1"),QStringLiteral("partitionedPointStreamV1"),QStringLiteral("pointSnapshotCompactV2"),QStringLiteral("iec104ControlInventoryV1")});
            hello.maxBatchBytes = PowerCommForwarder::Scada::PointSnapshotEncoder::MaximumMessageBytes;
            if (!hello.appliedConfigRevision.isEmpty()) {
                hello.capabilities.insert(QStringLiteral("eventBatch"));
                hello.supportedValueKinds = {QStringLiteral("singlePoint"), QStringLiteral("doublePoint"),
                    QStringLiteral("int64"), QStringLiteral("float64")};
                hello.sourceProtocols = {QStringLiteral("iec104"), QStringLiteral("iec61850")};
            }
            if (!hello.appliedConfigRevision.isEmpty()
                && managedService->pointSource()->canStream()) {
                hello.capabilities.insert(QStringLiteral("controlContextV1"));
                QSet<QString> observedChannels;
                for(const auto &binding:managedService->pointSource()->bindings())observedChannels.insert(binding.channelId.value);
                if(!observedChannels.isEmpty()&&observedChannels.size()<=1024)hello.capabilities.unite({QStringLiteral("channelStateV1"),QStringLiteral("forwardingStateV1"),QStringLiteral("networkDiagnosticsV1")});
                hello.capabilities.insert(QStringLiteral("pointUpdateBatch"));
                hello.capabilities.insert(QStringLiteral("pointSnapshotCursor"));
                if (managedService->canRecoveryAnchor())
                    hello.capabilities.insert(QStringLiteral("alarmRecoveryAnchorV1"));
                if(managedService->observationQueue()&&managedService->observationQueue()->status()["ready"].toBool())
                    hello.capabilities.insert(QStringLiteral("recoveryObservationsV1"));
                if(managedService->canRecoveryAnchor()&&managedService->observationMonoSupported())hello.capabilities.insert(QStringLiteral("recoveryObservationsV2"));
                if(managedService->canRecoveryAnchor()&&managedService->observationQueue()&&managedService->observationQueue()->status()["captureActive"].toBool())
                    hello.capabilities.insert(QStringLiteral("recoveryObservationBoundariesV1"));
                if (!managedService->realtimeOnly()
                    && hello.capabilities.contains("recoveryObservationBoundariesV1")
                    && hello.capabilities.contains("recoveryObservationsV1"))
                    hello.capabilities.unite({QStringLiteral("recoveryPointDisplayV1"),
                                              QStringLiteral("recoveryPointPreviewV1"),
                                              QStringLiteral("pointAckPreviewV1")});
                hello.supportedValueKinds = {
                    QStringLiteral("singlePoint"), QStringLiteral("doublePoint"),
                    QStringLiteral("int64"), QStringLiteral("float64")};
                hello.sourceProtocols = {QStringLiteral("iec104"), QStringLiteral("iec61850")};
                hello.maxBatchBytes = PowerCommForwarder::Scada::PointSnapshotEncoder::MaximumMessageBytes;
            }
            if (parser.isSet("control-simulation-journal")) { hello.capabilities.insert(QStringLiteral("controlSimulationV1")); hello.capabilities.insert(QStringLiteral("controlAutomaticSimulationV1")); }
            if(parser.isSet("control-protocol-journal")&&hello.capabilities.contains("controlContextV1"))
                hello.capabilities.unite({QStringLiteral("controlProtocolV1"),QStringLiteral("controlProtocolFeedbackV1"),QStringLiteral("controlProtocolSceneV1")});
#if defined(POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1)
            if(parser.isSet("control-protocol-typed")&&hello.capabilities.contains("controlProtocolFeedbackV1"))
                hello.capabilities.insert("controlTypedDeviceV2");
#endif
#if defined(POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1) && defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
            if(parser.isSet("control-protocol-managed-direct")&&hello.capabilities.contains("controlProtocolFeedbackV1"))
                hello.capabilities.insert("controlManagedDirectV1");
#endif
            if(parser.isSet("control-protocol-journal"))hello.capabilities.insert("controlProtocolJournalQueryV1");
            if(parser.isSet("control-protocol-automatic")&&hello.capabilities.contains("controlProtocolSceneV1"))hello.capabilities.insert("controlAutomaticProtocolV1");
            if(parser.isSet("control-protocol-release")&&hello.capabilities.contains("controlProtocolJournalQueryV1"))hello.capabilities.insert("controlProtocolReleaseV1");
            if(protocolQueue&&protocolQueue->status()["ready"].toBool())hello.capabilities.insert("protocolEventsV1");
            PowerCommForwarder::Scada::ForwardHandshakeCodec::fitManagedCapabilityBudget(hello);
            scadaClient = std::make_unique<PowerCommForwarder::Scada::ManagedScadaTlsClient>();
            if(parser.isSet("control-protocol-journal"))scadaClient->setProtocolControlJournal(parser.value("control-protocol-journal"));
            if(!scadaClient->setProtocolControlOptions(parser.isSet("control-protocol-automatic"),parser.isSet("control-protocol-release"),
                    parser.isSet("control-protocol-typed"),parser.isSet("control-protocol-managed-direct"))){
                qCritical()<<"Managed typed/direct protocol requires the matching checked Framework transport SDK";
                QCoreApplication::exit(2);return;
            }
            scadaClient->setControlSimulationJournal(parser.value("control-simulation-journal"));
            QObject::connect(scadaClient.get(),
                &PowerCommForwarder::Scada::ManagedScadaTlsClient::admitted,
                &app, [&] { reconnect.admitted(); managedWatchdog.start(); });
            QObject::connect(scadaClient.get(),
                &PowerCommForwarder::Scada::ManagedScadaTlsClient::disconnected,
                &app, [&] {
                    qWarning().noquote() << "SCADA managed session disconnected";
                    if (stopRequested) return;
                    // An explicitly allowed empty node must survive a platform
                    // restart too. Reconnect only; configuration still requires
                    // an authorized prepare/activate from the platform.
                    const auto *queue = managedService->observationQueue();
                    const auto state = queue ? queue->status() : QJsonObject{};
                    const bool capturing = state.value("ready").toBool() && state.value("captureActive").toBool();
                    reconnectTimer.start(reconnect.nextDelay(capturing, QRandomGenerator::global()->bounded(1001)));
                });
            if (!scadaClient->connectToScada(
                    parser.value(QStringLiteral("scada-host")), quint16(requestedPort),
                    parser.value(QStringLiteral("scada-peer-name")), tls, hello,
                    managedService.get())) {
                qCritical().noquote() << "Managed SCADA connection configuration rejected";
                result = 4;
                stopRequested = 1;
            }
        };
        QObject::connect(&reconnectTimer, &QTimer::timeout, &app, connectManaged);
        QObject::connect(managedService.get(),
                         &PowerCommForwarder::Scada::ManagedConfigService::restored,
                         &app, [&, connectManaged](bool running) {
            if (running) {
                managedWatchdog.start();
                qInfo().noquote() << "Managed runtime restored at revision"
                                  << managedService->actualRevision();
                connectManaged();
            } else {
                qCritical().noquote() << "Managed snapshot runtime failed to start";
                result = 4;
                stopRequested = 1;
            }
        });
        if (snapshotExists || !scadaConnection) {
            QString error;
            if (!managedService->restore(parser.value(managedNodeOption), {}, &error)) {
                qCritical().noquote() << "Managed snapshot restore rejected:" << error;
                return 3;
            }
        } else {
            connectManaged();
            // An explicitly empty node is ready to wait for its first trusted
            // configuration even while the center has no business selected.
            // Applied snapshots still require successful restore above.
            if (!stopRequested) managedWatchdog.start();
        }
    }
    app.exec();
    if (maintenanceAccepted) {
        reconnectTimer.stop();
        stopPoll.stop();
        managedWatchdog.stopping();
        bool drained = result == 0 && (runtime->state() == PowerComm::App::ProjectRuntimeState::Stopped
                                      || runtime->state() == PowerComm::App::ProjectRuntimeState::Empty);
        scadaClient.reset();
        managedService.reset();
        host.reset();
        // Producers are gone; every queue closes on its owning writer thread.
        // Missing optional queues cannot silently establish full-host coverage.
        if (managed && (!eventQueue || !protocolQueue || !observationQueue || !forwardQueue)) drained = false;
        if (eventQueue) drained = eventQueue->closeForMaintenance() && drained;
        if (protocolQueue) drained = protocolQueue->closeForMaintenance() && drained;
        if (observationQueue) drained = observationQueue->closeForMaintenance() && drained;
        if (forwardQueue) {
            const auto saved = forwardQueue->status();
            drained = saved["ready"].toBool() && saved["rejectedThisProcess"].toString().toULongLong()==0 && drained;
        }
        eventQueue.reset(); protocolQueue.reset(); observationQueue.reset(); forwardQueue.reset();
        eventWriterLock.reset();
        if (!maintenance.complete(drained) || !drained) result = 4;
    }
    return result;
}
