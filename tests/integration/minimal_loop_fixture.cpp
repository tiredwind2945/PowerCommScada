// Test-only stack: real SCADA composition/MySQL, an independent Forward process,
// and loopback IEC104 simulators. Only the explicit partition capacity mode seeds a draft.
#include "SimulatedDrainageTerminal.h"
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/alarm/AlarmRuntimeRecord.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include "powercommscada/identity/ForwardNodeTrust.h"
#include <optional>
#include <limits>
#include <vector>
#include <powercomm/iec104/iec104server.h>
#include <powercomm/app/protocol/udppayloadcodec.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QHttpServer>
#include <QPromise>
#include <QThreadPool>
#include <QUuid>
#include <QHttpServerRequest>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSslCertificate>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QSet>
#include <QUdpSocket>
#include <QNetworkDatagram>
#include <QDateTime>
#include <QVector>
#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

using namespace powercommscada;

namespace {
QProcessEnvironment productEnvironment()
{
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto &key : environment.keys())
        if (key.startsWith(QStringLiteral("POWERCOMMSCADA_TEST_ADMIN_MYSQL_")))
            environment.remove(key);
    return environment;
}

quint16 unusedPort()
{
    // Product listeners start after the simulators. Do not hand a simulator
    // the same ephemeral port already selected for HTTP or Forward TLS.
    static QSet<quint16> selected;
    for (int attempt = 0; attempt < 128; ++attempt) {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHost, 0)) return 0;
        const auto port = probe.serverPort();
        if (!selected.contains(port)) { selected.insert(port); return port; }
    }
    return 0;
}

bool certificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {
        "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
        "-keyout", name + ".key", "-out", name + ".crt", "-subj", "/CN=" + name,
        "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1"});
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

bool emptyDatabase(const persistence::mysql::MySqlProbeConfig &config,
                   const QString &password)
{
    // Harness guard, not an application repository: never migrate an existing DB.
    bool empty = false;
    {
        auto db = QSqlDatabase::addDatabase("QMYSQL", "minimal-loop-empty-check");
        db.setHostName(config.host);
        db.setPort(config.port);
        db.setDatabaseName(config.databaseName);
        db.setUserName(config.username);
        db.setPassword(password);
        db.setConnectOptions(config.connectOptions);
        if (db.open()) {
            QSqlQuery query(db);
            empty = query.exec("SELECT COUNT(*) FROM information_schema.tables "
                               "WHERE table_schema=DATABASE()")
                && query.next() && query.value(0).toLongLong() == 0;
        }
        db.close();
    }
    QSqlDatabase::removeDatabase("minimal-loop-empty-check");
    return empty;
}

QJsonObject processResources(qint64 processId)
{
    QJsonObject result{{"running",processId>0},{"available",false}};
    if(processId<=0)return result;
#ifdef Q_OS_LINUX
    // Read only the fixture's own child processes; never return /proc paths.
    const QString root=QStringLiteral("/proc/%1/").arg(processId);
    QFile status(root+QStringLiteral("status"));
    if(!status.open(QIODevice::ReadOnly))return result;
    const auto lines=status.readAll().split('\n');
    for(const auto &line:lines){
        const auto separator=line.indexOf(':');if(separator<0)continue;
        const auto key=line.first(separator),value=line.mid(separator+1).trimmed().split(' ').first();
        if(key=="VmRSS")result["rssBytes"]=QString::number(value.toULongLong()*1024);
        else if(key=="VmHWM")result["peakRssBytes"]=QString::number(value.toULongLong()*1024);
        else if(key=="Threads")result["threads"]=value.toInt();
    }
    QFile stat(root+QStringLiteral("stat"));
    if(stat.open(QIODevice::ReadOnly)){
        const auto bytes=stat.readAll();const auto fields=bytes.mid(bytes.lastIndexOf(')')+2).split(' ');
        if(fields.size()>12){result["cpuTicks"]=QString::number(fields[11].toULongLong()+fields[12].toULongLong());
            result["cpuTicksPerSecond"]=int(sysconf(_SC_CLK_TCK));}
    }
    result["openFiles"]=QDir(root+QStringLiteral("fd")).entryList(QDir::AllEntries|QDir::NoDotAndDotDot).size();
    result["available"]=true;
#endif
    return result;
}

QJsonObject localObservationStatus(const QString &dataDirectory,bool inventory)
{
    QJsonObject result{{"available",false}};QJsonArray databases;
    const auto entries=QDir(dataDirectory).entryInfoList({QStringLiteral("observations-authority-*.db")},QDir::Files,QDir::Name);
    if(entries.isEmpty()||entries.size()>64)return result;
    bool allAvailable=true;quint64 pendingSpan=0;
    for(const auto &entry:entries){
        if(entry.isSymLink()){allAvailable=false;continue;}
        QJsonObject item{{"databaseBytes",QString::number(entry.size())},
            {"walBytes",QString::number(QFileInfo(entry.absoluteFilePath()+QStringLiteral("-wal")).size())},
            {"available",false}};
        const auto name=QStringLiteral("mixed-observation-readonly-")+QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(entry.absoluteFilePath());
            db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=50"));
            if(db.open()){
                QSqlQuery q(db);QJsonArray streams;
                bool ok=q.exec("SELECT stream_id,next_sequence,ack_next_sequence,last_store_sequence,record_schema_version,unclean FROM recovery_observation_streams ORDER BY stream_id LIMIT 65");
                while(ok&&q.next()){
                    if(streams.size()>=64){ok=false;break;}
                    const auto next=q.value(1).toULongLong(),ack=q.value(2).toULongLong();
                    if(next<ack){ok=false;break;}pendingSpan+=next-ack;
                    streams.append(QJsonObject{{"streamId",q.value(0).toString()},{"nextSequence",QString::number(next)},
                        {"ackNextSequence",QString::number(ack)},{"lastStoreSequence",q.value(3).toString()},
                        {"recordSchemaVersion",q.value(4).toInt()},{"captureOpen",q.value(5).toBool()}});
                }
                q.finish();item["streams"]=streams;
                // The regular sample only reads tiny stream heads. A requested
                // final inventory explicitly scans retained rows and gap reasons.
                if(ok&&inventory){
                    ok=q.exec("SELECT COUNT(*),COALESCE(SUM(payload_bytes),0) FROM recovery_observations")&&q.next();
                    if(ok){item["retainedRows"]=q.value(0).toString();item["retainedPayloadBytes"]=q.value(1).toString();}
                    q.finish();QJsonArray gaps;
                    if(ok)ok=q.exec("SELECT json_extract(record_bytes,'$.reason'),COUNT(*) FROM recovery_observations WHERE json_extract(record_bytes,'$.kind')='gap' GROUP BY json_extract(record_bytes,'$.reason')");
                    while(ok&&q.next())gaps.append(QJsonObject{{"reason",q.value(0).toString()},{"count",q.value(1).toString()}});
                    item["retainedGaps"]=gaps;q.finish();
                }
                item["available"]=ok;if(!ok)allAvailable=false;
                db.close();
            }else allAvailable=false;
        }
        QSqlDatabase::removeDatabase(name);databases.append(item);
    }
    result["available"]=allAvailable;result["databases"]=databases;
    result["pendingSequenceSpan"]=QString::number(pendingSpan);return result;
}
} // namespace

#include "partition_browser_fixture.inc"
#include "powercommscada/history/HistorySample.h"
#include "partition_history_fixture.inc"

int main(int argc, char **argv)
{
    QCoreApplication eventLoop(argc, argv);
    const QString database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    const QString installedMigrator = qEnvironmentVariable("POWERCOMM_TEST_MIGRATE_EXECUTABLE");
    const bool installedMigration = !installedMigrator.isEmpty();
    if (!(installedMigration ? database == QStringLiteral("powercommscada")
                             : database.startsWith("powercommscada_loop_"))
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1) {
        qCritical("Minimal-loop fixture requires an explicitly enabled empty disposable database");
        return 77;
    }
    persistence::mysql::MySqlProbeConfig connection;
    connection.host = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_HOST", "127.0.0.1");
    connection.port = qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT");
    if (!connection.port) connection.port = 3306;
    connection.databaseName = database;
    connection.username = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME");
    const QString password = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    if (!emptyDatabase(connection, password)) {
        qCritical("Minimal-loop database must be accessible and empty");
        return 1;
    }
    const auto migrations = persistence::mysql::loadMySqlMigrations();
    if (!migrations) return 1;
    if (installedMigration) {
        // The shipped migrator deliberately accepts only this fixed local
        // target. Never loosen its CLI or silently use the linked test runner.
        const QFileInfo tool(installedMigrator);
        const QDir packageRoot(tool.absoluteDir().absoluteFilePath(QStringLiteral("..")));
        if (connection.host != QStringLiteral("127.0.0.1")
            || connection.username != QStringLiteral("powercommscada_app")
            || password.isEmpty() || !tool.isAbsolute() || !tool.isFile() || !tool.isExecutable()
            || !packageRoot.exists(QStringLiteral("lib"))
            || !packageRoot.exists(QStringLiteral("plugins"))) {
            qCritical("Installed migration requires the packaged tool and a private fixed-target database");
            return 1;
        }
        QProcess migration;
        auto environment = productEnvironment();
        environment.insert(QStringLiteral("POWERCOMMSCADA_MYSQL_PASSWORD"), password);
        environment.insert(QStringLiteral("LD_LIBRARY_PATH"), packageRoot.absoluteFilePath(QStringLiteral("lib")));
        environment.insert(QStringLiteral("QT_PLUGIN_PATH"), packageRoot.absoluteFilePath(QStringLiteral("plugins")));
        migration.setProcessEnvironment(environment);
        migration.start(installedMigrator, {QStringLiteral("--port"), QString::number(connection.port),
                                            QStringLiteral("--backup-confirmed")});
        if (!migration.waitForFinished(120000) || migration.exitStatus() != QProcess::NormalExit
            || migration.exitCode() != 0) {
            migration.kill();
            migration.waitForFinished(5000);
            qCritical("Packaged migration failed; no linked migration fallback is permitted");
            return 1;
        }
    } else {
        persistence::mysql::MySqlMigrationOptions options;
        options.connection = connection;
        // Only initial migration gets the larger deadline. Runtime repository
        // connections keep their normal business request timeout.
        options.connection.connectOptions = QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60");
        options.actor = "isolated-minimal-loop-test";
        options.backupConfirmed = true; // Verified empty, disposable test database.
        const auto migrated = persistence::mysql::MySqlMigrationRunner::apply(
            options, password, migrations.value());
        if (!migrated) {
            qCritical().noquote() << migrated.error().diagnosticCode;
            return 1;
        }
    }

    const bool mmsBundle = qEnvironmentVariableIntValue("POWERCOMMSCADA_MMS_BUNDLE") == 1;
    const bool partitionBrowser=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_PARTITION_BROWSER")==1;
    const bool forwardExtended=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_FORWARD_EXTENDED")==1;
    const bool forwardExtendedLegacy=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_FORWARD_EXTENDED_LEGACY")==1;
    const bool forwardPlantC=qEnvironmentVariableIntValue("POWERCOMMSCADA_FORWARD_PLANT_C")==1;
    const bool calculationsEnabled=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_CALCULATIONS")==1;
    const bool auxiliaryMixed=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_AUX_MIXED")==1;
    if(auxiliaryMixed&&(calculationsEnabled||qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_RTDB_POINTS")!=4096)){
        qCritical("Auxiliary mixed fixture requires exactly 4096 total points and its single-node calculation scenario");return 1;
    }
    QTemporaryDir files;
    if (!files.isValid() || !certificate(files.path(), "localhost")
        || !certificate(files.path(), "client")
        || (calculationsEnabled&&!certificate(files.path(), "client2"))) return 1;
    const auto certificates = QSslCertificate::fromPath(files.filePath("client.crt"));
    if (certificates.isEmpty()) return 1;
    app::AppConfig config;
    config.http.port = unusedPort();
    config.identity.enabled = true;
    // Interactive development trials use the built-in test administrator
    // credential; automated security tests continue using their own secret.
    config.identity.bootstrapInitialPasswordSecretRef = qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_FIXED_ADMIN") == 1
        ? QString{} : QStringLiteral("env:POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD");
    config.identity.allowedOrigins = {qEnvironmentVariable("POWERCOMMSCADA_LOOP_ORIGIN")};
    if (qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_HTTP_PREVIEW") == 1)
        config.identity.allowedOrigins.append(
            "http://127.0.0.1:" + QString::number(config.http.port));
    config.identity.mysql.host = connection.host;
    config.identity.mysql.port = connection.port;
    const int scopeProxyPort=qEnvironmentVariableIntValue("POWERCOMMSCADA_SCOPE_COMMIT_PROXY_PORT");
    config.identity.mysql.databaseName = database;
    config.identity.mysql.username = connection.username;
    if (password.isEmpty()) config.identity.mysql.allowEmptyPassword = true;
    else config.identity.mysql.passwordSecretRef = "env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD";
    QByteArray pepper(32, Qt::Uninitialized);
    for (auto &byte : pepper) byte = char(QRandomGenerator::system()->generate());
    qputenv("POWERCOMMSCADA_LOOP_PEPPER", pepper.toHex());
    config.identity.passwordPepperSecretRefs.insert(
        "identity.password.pepper.v1", "env:POWERCOMMSCADA_LOOP_PEPPER");
    config.controlEnabled=qEnvironmentVariable("POWERCOMMSCADA_CONTROL_SIMULATION")==QStringLiteral("1");
    config.protocolControlEnabled=qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_PROTOCOL")==1;
    config.automaticProtocolControlEnabled=qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_PROTOCOL_AUTOMATIC")==1;
    config.protocolControlReleaseEnabled=qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_PROTOCOL_RELEASE")==1;
    config.forwardIngress.enabled = true;
    config.forwardIngress.port = unusedPort();
    config.forwardIngress.serverCertificatePath = files.filePath("localhost.crt");
    config.forwardIngress.serverPrivateKeyPath = files.filePath("localhost.key");
    config.forwardIngress.caCertificatePath = files.filePath("client.crt");
    app::AppConfig::ForwardIngressSettings::Registration registration;
    registration.nodeId = "loop-node";
    registration.machineIdentityId = "loop-machine";
    registration.projectIds = {"default-project"};
    registration.certificateSha256 = QCryptographicHash::hash(
        certificates.first().toDer(), QCryptographicHash::Sha256).toHex();
    config.forwardIngress.registrations = {registration};
    if(calculationsEnabled){
        const auto secondCertificates=QSslCertificate::fromPath(files.filePath("client2.crt"));
        if(secondCertificates.isEmpty())return 1;
        auto second=registration;second.nodeId="loop-node-2";second.machineIdentityId="loop-machine-2";
        second.certificateSha256=QCryptographicHash::hash(secondCertificates.first().toDer(),QCryptographicHash::Sha256).toHex();
        config.forwardIngress.registrations.append(second);
        // Both separately authenticated machine certificates are trusted; each
        // registration still binds exactly its own fingerprint and node ID.
        QFile trust(files.filePath("clients.crt"));if(!trust.open(QIODevice::WriteOnly))return 1;
        for(const auto &name:{QStringLiteral("client.crt"),QStringLiteral("client2.crt")}){
            QFile pem(files.filePath(name));if(!pem.open(QIODevice::ReadOnly)||trust.write(pem.readAll())<0)return 1;
        }
        trust.close();config.forwardIngress.caCertificatePath=trust.fileName();
    }
    if (!config.http.port || !config.forwardIngress.port) return 1;
    QJsonArray registrationJson;
    for(const auto &item:config.forwardIngress.registrations)registrationJson.append(QJsonObject{
        {"nodeId",item.nodeId},{"machineIdentityId",item.machineIdentityId},
        {"certificateSha256",QString::fromLatin1(item.certificateSha256)},
        {"projectIds",QJsonArray::fromStringList(item.projectIds)}});

    QJsonObject mysql{{"host", connection.host}, {"port", config.identity.mysql.port},
        {"databaseName", database}, {"username", connection.username}};
    if (qEnvironmentVariableIntValue("POWERCOMMSCADA_REFERENCE_TIMEOUT_60") == 1)
        mysql.insert("connectOptions", "MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60");
    if (password.isEmpty()) mysql.insert("allowEmptyPassword", true);
    else mysql.insert("passwordSecretRef", "env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    QJsonObject startup{
        {"schemaVersion", 1},
        {"http", QJsonObject{{"listenAddress", "127.0.0.1"}, {"port", config.http.port}}},
        {"identity", QJsonObject{{"enabled", true}, {"bootstrapDefaultAdministrator", true},
            {"bootstrapInitialPasswordSecretRef", config.identity.bootstrapInitialPasswordSecretRef},
            {"allowedOrigins", QJsonArray::fromStringList(config.identity.allowedOrigins)},
            {"mysql", mysql}, {"passwordPepperSecretRefs", QJsonObject{
                {"identity.password.pepper.v1", "env:POWERCOMMSCADA_LOOP_PEPPER"}}}}},
        {"control",QJsonObject{{"enabled",config.controlEnabled},{"protocolEnabled",config.protocolControlEnabled},{"automaticProtocolEnabled",config.automaticProtocolControlEnabled},{"protocolReleaseEnabled",config.protocolControlReleaseEnabled}}},
        {"forwardIngress", QJsonObject{{"enabled", true}, {"listenAddress", "127.0.0.1"},
            {"port", config.forwardIngress.port},
            {"serverCertificatePath", config.forwardIngress.serverCertificatePath},
            {"serverPrivateKeyPath", config.forwardIngress.serverPrivateKeyPath},
            {"caCertificatePath", config.forwardIngress.caCertificatePath},
            {"registrations", registrationJson}}}};
    if (qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_PATROL_SIMULATION") == 1) {
        QJsonObject simulation{{"projectId", "default-project"}, {"nodeId", "loop-node"}};
        const auto port=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_PATROL_SIMULATION_PORT");
        if (port) simulation.insert("remotePort", port);
        if (qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_SIMULATED_INPUT_DECLARED") == 1)
            simulation.insert("simulatedInputDeclared", true);
        startup.insert("patrolUdpSimulation", simulation);
    }
    const auto patrolReverse = qEnvironmentVariable("POWERCOMMSCADA_LOOP_PATROL_LINKAGE_REVERSE_DIR");
    if (!patrolReverse.isEmpty()) {
        const auto port = qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_PATROL_LINKAGE_PORT");
        if (port < 1 || port > 65535 || config.controlEnabled) return 1;
        startup.insert("businessPresentation", "auxiliary");
        startup.insert("auxiliaryPatrol", QJsonObject{{"schemaVersion", 1}, {"projectId", "default-project"},
            {"udpPort", port}, {"reverseDirectory", patrolReverse}, {"mappings", QJsonArray{QJsonObject{
                {"equipmentId", "patrol-1"}, {"station", 7}, {"monitor", 42}, {"pointType", "singlePoint"},
                {"alarm", QJsonObject{{"ruleId", "patrol-alarm"}, {"pointId", "patrol-trigger"}, {"bindingId", "patrol-trigger-input"}}}}}}});
    }
    const bool drainagePump = qEnvironmentVariableIsSet("POWERCOMMSCADA_DRAINAGE_PUMP_EVIDENCE");
    const bool wellLevelAlarms = drainagePump && qEnvironmentVariableIntValue("POWERCOMMSCADA_WELL_LEVEL_ALARMS") == 1;
    const bool wellTerminal = drainagePump && qEnvironmentVariableIntValue("POWERCOMMSCADA_WELL_TERMINAL") == 1;
    const auto pumpFeedback = qEnvironmentVariable("POWERCOMMSCADA_DRAINAGE_PUMP_FEEDBACK", QStringLiteral("normal"));
    const auto pumpInterlock = qEnvironmentVariable("POWERCOMMSCADA_DRAINAGE_PUMP_INTERLOCK", QStringLiteral("none"));
    const auto pumpStatistics = qEnvironmentVariable("POWERCOMMSCADA_DRAINAGE_PUMP_STATISTICS", QStringLiteral("none"));
    const bool holdPumpReadback = pumpFeedback == "late" || pumpFeedback == "recovery"
        || pumpStatistics == "cycle" || pumpStatistics == "reconnect";
    if (drainagePump && !holdPumpReadback && pumpFeedback != "normal" && pumpFeedback != "missing") return 1;
    if (drainagePump && pumpInterlock != "none" && pumpInterlock != "local" && pumpInterlock != "maintenance" && pumpInterlock != "fault") return 1;
    if (drainagePump || auxiliaryMixed) startup.insert("businessPresentation", "auxiliary");
    if(qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_COLLECTOR")==1||qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_CENTRAL")==1)startup.insert("businessPresentation","central");
    if(qEnvironmentVariableIntValue("POWERCOMMSCADA_FORWARD_80")==1||forwardExtended)startup.insert("businessPresentation",qEnvironmentVariableIntValue("POWERCOMMSCADA_IMPORT_UNIFIED_CENTRAL")==1?"central":"forward");
    if(partitionBrowser||mmsBundle||(forwardExtended&&!forwardExtendedLegacy)){auto ingress=startup["forwardIngress"].toObject();ingress["partitionedPublication"]=true;ingress["nodeTrustMode"]="database_v1";startup["forwardIngress"]=ingress;}
    QFile configuration(files.filePath("server.json"));
    if (!configuration.open(QIODevice::WriteOnly)
        || configuration.write(QJsonDocument(startup).toJson()) < 0) return 1;
    configuration.close();
    QProcess scada;
    scada.setProcessEnvironment(productEnvironment());
    scada.setStandardOutputFile(files.filePath("scada.log"), QIODevice::Append);
    scada.setStandardErrorFile(files.filePath("scada.log"), QIODevice::Append);
    auto startScada = [&] {
        // Delivery acceptance can select the verified installed launcher; the
        // default still exercises the executable from this CMake build.
        scada.start(qEnvironmentVariable("POWERCOMM_TEST_SCADA_EXECUTABLE",
                                        QStringLiteral(SCADA_SERVER_EXECUTABLE)),
                    {"-c", configuration.fileName()});
        return scada.waitForStarted(5000);
    };
    auto stopScada = [&] {
        if (scada.state() == QProcess::NotRunning) return false;
        scada.terminate();
        if (!scada.waitForFinished(15000)) {
            scada.kill();
            scada.waitForFinished(3000);
            return false;
        }
        return scada.exitStatus() == QProcess::NormalExit && scada.exitCode() == 0;
    };
    if (!startScada()) {qCritical()<<"SCADA start failed"<<scada.errorString();return 1;}
    PowerComm::Iec104::Iec104Server device;
    std::optional<SimulatedDrainageTerminal> terminal;
    if (wellTerminal) terminal.emplace(device);
    QJsonArray commandFrames;
    std::optional<bool> heldPumpReadback;
    std::optional<bool> lastPumpReadback;
    const auto sendPumpReadback = [&device, &lastPumpReadback](bool running) {
        PowerComm::Iec104::DataUpdate readback;
        readback.ioa = 1002;
        readback.typeId = 1;
        readback.value = running;
        const auto requestId = device.requestPointUpdate(readback);
        if (requestId) lastPumpReadback = running;
        return requestId;
    };
    if (drainagePump) {
        // The motor takes time to change state. Only a command applied by the
        // IEC104 device starts the motor, independently of the water-level input.
        QObject::connect(&device, &PowerComm::Iec104::Iec104Server::commandAppliedDetailed,
                         &eventLoop, [&](const PowerComm::Iec104::ServerCommandResult &applied) {
            if (applied.typeId != 45 || applied.ioa != 500 || !applied.accepted ||
                applied.stage != PowerComm::Iec104::CommandStage::Execute) return;
            const bool running = applied.value.toBool();
            if (terminal) {
                terminal->remoteCommand(running);
                return;
            }
            if (pumpFeedback == "missing") return;
            if (holdPumpReadback) {
                if (!heldPumpReadback) heldPumpReadback = running;
                return;
            }
            QTimer::singleShot(1200, &device, [sendPumpReadback, running] { sendPumpReadback(running); });
        });
    }
    if(config.protocolControlEnabled){
        if (!terminal) device.setTypedCommandMapping(500,45,1001,1,true);
        if(!drainagePump&&qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_BATCH2")==1)device.setTypedCommandMapping(501,45,1003,1,true);
        QObject::connect(&device,&PowerComm::Iec104::Iec104Server::commandReceived,
            &eventLoop,[&](quint8 type,quint32 ioa,const QString &,const QByteArray &frame){
                if(commandFrames.size()<32) commandFrames.append(QJsonObject{
                    {"type",int(type)},{"ioa",int(ioa)},{"frame",QString::fromLatin1(frame.toHex())}});
            });
    }
    const quint16 devicePort = unusedPort();
    if (!devicePort) return 1;
    device.start("127.0.0.1", devicePort, 1);
    const bool secondaryEnabled=wellLevelAlarms||calculationsEnabled||qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_SECOND_DEVICE")==1;
    PowerComm::Iec104::Iec104Server secondaryDevice;
    const quint16 secondaryDevicePort=secondaryEnabled?unusedPort():0;
    if(secondaryEnabled){if(!secondaryDevicePort)return 1;secondaryDevice.start("127.0.0.1",secondaryDevicePort,1);}
    const auto sendWellLevel = [&secondaryDevice](float millimetres, bool invalid) {
        PowerComm::Iec104::DataUpdate sample;
        sample.ioa = 1012;
        sample.typeId = 13; // M_ME_NC_1, short floating-point measurement with QDS
        sample.value = millimetres;
        sample.quality = invalid ? 0x80 : 0;
        sample.spontaneous = secondaryDevice.isRunning();
        return secondaryDevice.requestPointUpdate(sample);
    };
    if(partitionBrowser)qInfo()<<"Partition fixture starting sources";
    std::vector<std::unique_ptr<PowerComm::Iec104::Iec104Server>> partitionDevices;
    QVector<quint16> partitionPorts; int partitionGi=0,partitionGiPoints=0,partitionGiFailures=0;
    const bool partitionHistory=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_PARTITION_HISTORY")==1;
    const int partitionPointCount=(qEnvironmentVariableIntValue("POWERCOMMSCADA_FORWARD_80")==1||qEnvironmentVariableIntValue("POWERCOMMSCADA_CENTRAL_HISTORY_60")==1)?60000:100000;
    const bool partitionJoint=qEnvironmentVariableIntValue("POWERCOMMSCADA_PARTITION_JOINT")==1;
    const bool partitionSoe=partitionJoint||qEnvironmentVariableIntValue("POWERCOMMSCADA_CENTRAL_SOE")==1;
    if(partitionBrowser)for(int channel=0;channel<80;++channel){
        auto source=std::make_unique<PowerComm::Iec104::Iec104Server>();
        for(int i=channel;i<partitionPointCount;i+=80) {
            if(partitionHistory && i>=partitionPointCount-80)source->setPointValue(i/80+1,2,false,10.0f+channel);
            else source->setPointValue(i/80+1,1,i%2==0,0);
        }
        QObject::connect(source.get(),&PowerComm::Iec104::Iec104Server::interrogationEvent,&eventLoop,[&](const PowerComm::Iec104::ServerInterrogationEvent &event){
            using Stage=PowerComm::Iec104::InterrogationStage;
            if(event.stage==Stage::Submitted){++partitionGi;partitionGiPoints+=event.pointCount;}
            if(event.stage==Stage::Rejected||event.stage==Stage::TimedOut||event.stage==Stage::Aborted)++partitionGiFailures;
        });
        const auto port=unusedPort();if(!port)return 1;source->start("127.0.0.1",port,1);
        if(partitionSoe){PowerComm::Iec104::DataUpdate u;u.ioa=1;u.typeId=30;u.value=channel%2==0;
            const auto now=QDateTime::currentDateTimeUtc();u.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;u.timestamp.date=now.date();u.timestamp.time=now.time();
            if(!source->requestPointUpdate(u))return 1;}
        partitionPorts.append(port);partitionDevices.push_back(std::move(source));
    }
    if(partitionBrowser)qInfo()<<"Partition fixture sources created";
    QTimer jointTimer; jointTimer.setInterval(1000); jointTimer.setTimerType(Qt::PreciseTimer);
    quint64 jointCycles=0,jointOffered=0,jointAccepted=0,jointCompleted=0,jointErrors=0,jointChanges=0;
    QSet<int> jointExcluded; QHash<int,bool> jointValues; QHash<int,QSet<quint64>> jointPending;
    QDateTime jointStarted;
    QByteArray jointDigest(32, char(0));
    for(int c=0;partitionJoint&&c<80;++c)QObject::connect(partitionDevices[c].get(),&PowerComm::Iec104::Iec104Server::pointUpdateFinished,&eventLoop,
        [&,c](quint64 requestId,const PowerComm::Error &error){
            if(!jointPending[c].remove(requestId))return;
            if(!error)++jointCompleted;else ++jointErrors;
        });
    QObject::connect(&jointTimer,&QTimer::timeout,&eventLoop,[&]{
        const auto now=QDateTime::currentDateTimeUtc();
        for(int c=0;c<80;++c){if(jointExcluded.contains(c))continue;
            if(jointPending[c].size()>=4){++jointErrors;jointTimer.stop();return;}
            const bool value=(jointCycles+c)%2==0;PowerComm::Iec104::DataUpdate u;u.ioa=1;u.typeId=30;u.value=value;
            u.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;u.timestamp.date=now.date();u.timestamp.time=now.time();
            ++jointOffered;const auto id=partitionDevices[c]->requestPointUpdate(u);
            if(id){++jointAccepted;jointDigestAccumulate(jointDigest,c,now.toMSecsSinceEpoch(),value);jointPending[c].insert(id);if(jointValues.value(c,c%2!=0)!=value)++jointChanges;jointValues[c]=value;}
            else ++jointErrors;
        }++jointCycles;
    });

    QProcess forward;
    forward.setProcessEnvironment(productEnvironment());
    // Forward output stays out of the JSON control channel.
    forward.setStandardOutputFile(files.filePath("forward.log"));
    forward.setStandardErrorFile(files.filePath("forward.log"), QIODevice::Append);
    const QString forwardData = files.filePath("forward-data");
    if (!QDir().mkdir(forwardData)) return 1;
    QStringList forwardArguments{
        "--data-dir", forwardData,
        "--managed-snapshot", files.filePath("forward-data/applied.json"),
        "--managed-node-id", "loop-node", "--managed-authority-id", "scada-loop", "--managed-machine-id", "loop-machine",
        "--scada-host", "127.0.0.1", "--scada-port", QString::number(config.forwardIngress.port),
        "--scada-peer-name", "localhost", "--scada-client-cert", files.filePath("client.crt"),
        "--scada-client-key", files.filePath("client.key"),
        "--scada-ca", files.filePath("localhost.crt"), "--allow-first-activation"};
    if(auxiliaryMixed&&qEnvironmentVariable("POWERCOMMSCADA_LOOP_AUX_MODE")!=QStringLiteral("overflow"))
        forwardArguments.append({"--observation-max-records","2097152","--observation-max-bytes","2147483648"});
    if(drainagePump&&pumpStatistics!="none")
        forwardArguments.append({"--observation-max-records","65536","--observation-max-bytes","67108864"});
    if(config.controlEnabled&&!(drainagePump&&pumpStatistics!="none"))
        forwardArguments.append({"--control-simulation-journal",files.filePath("forward-data/control-simulation.sqlite")});
    if(config.protocolControlEnabled) forwardArguments.append({"--control-protocol-journal",files.filePath("forward-data/control-protocol.sqlite")});
    if(config.automaticProtocolControlEnabled)forwardArguments.append("--control-protocol-automatic");
    if(config.protocolControlReleaseEnabled)forwardArguments.append("--control-protocol-release");
    QProcess forward2;
    forward2.setProcessEnvironment(productEnvironment());
    QStringList forward2Arguments;
    if(calculationsEnabled){
        const auto secondData=files.filePath("forward2-data");if(!QDir().mkdir(secondData))return 1;
        forward2Arguments={"--data-dir",secondData,"--managed-snapshot",secondData+"/applied.json",
            "--managed-node-id","loop-node-2","--managed-authority-id","scada-loop","--managed-machine-id","loop-machine-2",
            "--scada-host","127.0.0.1","--scada-port",QString::number(config.forwardIngress.port),
            "--scada-peer-name","localhost","--scada-client-cert",files.filePath("client2.crt"),
            "--scada-client-key",files.filePath("client2.key"),"--scada-ca",files.filePath("localhost.crt"),"--allow-first-activation"};
        forward2.setStandardOutputFile(files.filePath("forward2.log"));
        forward2.setStandardErrorFile(files.filePath("forward2.log"),QIODevice::Append);
    }
    auto stopForward2=[&]{if(forward2.state()==QProcess::NotRunning)return;forward2.terminate();if(!forward2.waitForFinished(5000)){forward2.kill();forward2.waitForFinished(3000);}};
    auto stopForward = [&] {
        stopForward2();
        if (forward.state() == QProcess::NotRunning) return;
        forward.terminate();
        if (!forward.waitForFinished(5000)) {
            forward.kill();
            forward.waitForFinished(3000);
        }
    };

    QUdpSocket forwardingReceiver;
    QJsonArray forwardingSamples;
    int forwardingReceived=0,forwardingInvalid=0;
    const bool forwardingEnabled=calculationsEnabled||qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_FORWARDING")==1;
    if(forwardingEnabled){
        if(!forwardingReceiver.bind(QHostAddress::LocalHost,0)){stopForward();stopScada();return 1;}
        QObject::connect(&forwardingReceiver,&QUdpSocket::readyRead,&eventLoop,[&]{
            while(forwardingReceiver.hasPendingDatagrams()){
                const auto datagram=forwardingReceiver.receiveDatagram(65507);
                const auto decoded=PowerComm::App::UdpPayloadCodec::decode(datagram.data());
                if(!decoded){++forwardingInvalid;continue;}
                const auto &sample=decoded.value();QJsonValue value;
                if(const auto *v=std::get_if<bool>(&sample.value))value=*v;
                else if(const auto *v=std::get_if<qint64>(&sample.value))value=QString::number(*v);
                else if(const auto *v=std::get_if<double>(&sample.value))value=*v;
                else {++forwardingInvalid;continue;}
                ++forwardingReceived;
                QJsonObject row{{"ordinal",forwardingReceived},{"key",sample.address.key},{"value",value},
                    {"validity",int(sample.quality.validity)},{"test",sample.quality.test},{"substituted",sample.quality.substituted},
                    {"oldData",sample.quality.oldData},{"rawQuality",QString::fromLatin1(sample.quality.protocolRawCode.toHex())},
                    {"sourceTime",sample.sourceTimestamp&&sample.sourceTimestamp->kind==PowerComm::App::TimestampKind::AbsoluteUtc
                        ?sample.sourceTimestamp->absoluteUtc.toString(Qt::ISODateWithMs):QString{}}};
                if(forwardingSamples.size()>=32)forwardingSamples.removeFirst();forwardingSamples.append(row);
            }
        });
    }

    // Explicit capacity fixture only; source scheduling is independent of
    // consumer speed, and every rejected/unfinished request remains evidence.
    const int capacityPoints = qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_RTDB_POINTS");
    const int capacitySourcePoints=auxiliaryMixed?4080:capacityPoints;
    struct SourceGroup {
        QString name;int first=0,count=0,ioa=0,type=1,maximumBatch=127;
        quint64 offered=0,accepted=0,completed=0,rejected=0,errors=0;
        int firstFrame=0,framesPerCycle=0;
        quint64 framesOffered=0,framesAccepted=0,framesCompleted=0,framesRejected=0,framesErrors=0;
    };
    QVector<SourceGroup> capacityGroups;
    if(auxiliaryMixed)capacityGroups={{"boolAlarm",0,32,1001,1,127},
        {"bool",32,3040,1033,1,127},{"analog",3072,1007,4073,13,48},
        {"soe",4079,1,6001,30,1}};
    else capacityGroups={{"bool",0,capacityPoints,1001,1,127}};
    struct SourceFrame {int group=0,first=0,count=0;};
    QVector<SourceFrame> capacityFrames;
    QVector<quint64> capacityFramePrefixes{0};
    if(auxiliaryMixed)for(int groupIndex=0;groupIndex<capacityGroups.size();++groupIndex){
        auto &group=capacityGroups[groupIndex];group.firstFrame=capacityFrames.size();
        for(int offset=0;offset<group.count;offset+=group.maximumBatch){
            const int count=qMin(group.maximumBatch,group.count-offset);
            capacityFrames.append({groupIndex,group.first+offset,count});
            capacityFramePrefixes.append(capacityFramePrefixes.last()+quint64(count));
            ++group.framesPerCycle;
        }
    }
    QTimer capacityTimer; capacityTimer.setTimerType(Qt::PreciseTimer); capacityTimer.setInterval(25);
    QElapsedTimer capacityClock,capacityWallClock;
    qint64 capacityActiveMilliseconds=0;bool capacityPaused=false;
    QDateTime capacitySourceTime;
    quint64 capacityOffered=0, capacityAccepted=0, capacityCompleted=0, capacityRejected=0, capacityErrors=0;
    quint64 capacityFramesOffered=0,capacityFramesAccepted=0,capacityFramesCompleted=0,capacityFramesRejected=0,capacityFramesErrors=0;
    int capacitySeconds=0,capacityHz=1;
    struct PendingSource {int group=0,count=0;};
    QHash<quint64,PendingSource> capacityPending;QString capacityFirstError;
    const auto sourceGroupIndex=[&](quint64 ordinal){
        const int index=int(ordinal%quint64(capacitySourcePoints));
        for(int group=0;group<capacityGroups.size();++group)
            if(index>=capacityGroups[group].first&&index<capacityGroups[group].first+capacityGroups[group].count)return group;
        return -1;
    };
    const auto sourceValue=[&](int group,quint64 cycle)->QJsonValue{
        const auto &g=capacityGroups[group];
        if(g.type==13)return double(float(10.0+double(cycle%1000)/4.0));
        return bool((g.name==QStringLiteral("boolAlarm")?cycle/10:cycle)%2);
    };
    const auto sourceElapsed=[&]{return capacityActiveMilliseconds+(capacityTimer.isActive()?capacityClock.elapsed():0);};
    const auto sourceGroupsJson=[&]{QJsonArray groups;
        for(const auto &g:capacityGroups){QJsonObject group{{"name",g.name},{"firstPointIndex",g.first},
            {"points",g.count},{"firstIoa",g.ioa},{"typeId",g.type},{"offered",QString::number(g.offered)},
            {"accepted",QString::number(g.accepted)},{"completed",QString::number(g.completed)},
            {"rejected",QString::number(g.rejected)},{"errors",QString::number(g.errors)}};
            if(auxiliaryMixed){group["framesPerCycle"]=g.framesPerCycle;
                group["framesOffered"]=QString::number(g.framesOffered);group["framesAccepted"]=QString::number(g.framesAccepted);
                group["framesCompleted"]=QString::number(g.framesCompleted);group["framesRejected"]=QString::number(g.framesRejected);
                group["framesErrors"]=QString::number(g.framesErrors);}
            groups.append(group);
        }
        return groups;};
    const auto rejectSourceRange=[&](quint64 from,quint64 through){
        // Account even very long stalls without an unbounded catch-up loop.
        for(auto &g:capacityGroups){
            const auto before=[&](quint64 end){return end/quint64(capacitySourcePoints)*quint64(g.count)
                +quint64(qBound(0,int(end%quint64(capacitySourcePoints))-g.first,g.count));};
            const auto count=before(through)-before(from);g.offered+=count;g.rejected+=count;
        }
        capacityRejected+=through-from;capacityOffered=through;
    };
    const auto frameObservationPrefix=[&](quint64 frames){return frames/quint64(capacityFrames.size())*quint64(capacitySourcePoints)
        +capacityFramePrefixes.at(int(frames%quint64(capacityFrames.size())));};
    const auto rejectSourceFrames=[&](quint64 through){
        const auto from=capacityFramesOffered;
        rejectSourceRange(capacityOffered,frameObservationPrefix(through));
        for(auto &group:capacityGroups){
            const auto before=[&](quint64 end){return end/quint64(capacityFrames.size())*quint64(group.framesPerCycle)
                +quint64(qBound(0,int(end%quint64(capacityFrames.size()))-group.firstFrame,group.framesPerCycle));};
            const auto count=before(through)-before(from);group.framesOffered+=count;group.framesRejected+=count;
        }
        capacityFramesRejected+=through-from;capacityFramesOffered=through;
    };
    QObject::connect(&device,&PowerComm::Iec104::Iec104Server::pointUpdateFinished,&eventLoop,
        [&](quint64 id,const PowerComm::Error &error){
            const auto pending=capacityPending.take(id);if(!pending.count)return;
            auto &group=capacityGroups[pending.group];
            if(error){capacityErrors+=pending.count;group.errors+=pending.count;
                if(auxiliaryMixed){++capacityFramesErrors;++group.framesErrors;}
                if(capacityFirstError.isEmpty())capacityFirstError=error.message;}
            else{capacityCompleted+=pending.count;group.completed+=pending.count;
                if(auxiliaryMixed){++capacityFramesCompleted;++group.framesCompleted;}}
        });
    const auto capacityStatus=[&]{QJsonObject status{{"points",capacityPoints},{"seconds",capacitySeconds},
        {"sourcePoints",capacitySourcePoints},{"auxMixed",auxiliaryMixed},{"paused",capacityPaused},
        {"running",capacityTimer.isActive()},{"offered",QString::number(capacityOffered)},
        {"accepted",QString::number(capacityAccepted)},{"completed",QString::number(capacityCompleted)},
        {"rejected",QString::number(capacityRejected)},{"errors",QString::number(capacityErrors)},
        {"firstError",capacityFirstError},{"pending",capacityPending.size()},{"groups",sourceGroupsJson()},
        {"elapsedMs",sourceElapsed()},{"wallElapsedMs",capacityWallClock.isValid()?capacityWallClock.elapsed():0}};
        if(auxiliaryMixed){status["framesPerCycle"]=int(capacityFrames.size());status["frameSchedule"]="uniform-full-frames-v1";
            status["maximumCatchupObservations"]=512;status["framesOffered"]=QString::number(capacityFramesOffered);
            status["framesAccepted"]=QString::number(capacityFramesAccepted);status["framesCompleted"]=QString::number(capacityFramesCompleted);
            status["framesRejected"]=QString::number(capacityFramesRejected);status["framesErrors"]=QString::number(capacityFramesErrors);}
        return status;};
    QObject::connect(&capacityTimer,&QTimer::timeout,&eventLoop,[&]{
        const auto elapsed=qMin(qint64(capacitySeconds)*1000,sourceElapsed());
        const quint64 dueFrames=auxiliaryMixed?quint64(capacityFrames.size())*quint64(elapsed)/1000:0;
        const quint64 due=auxiliaryMixed?frameObservationPrefix(dueFrames):quint64(capacitySourcePoints)*quint64(elapsed)*quint64(capacityHz)/1000;
        // Mixed input schedules 47 complete ASDUs per second independently of
        // receiver speed. Cutting each 25 ms tick at 102 points would create
        // 62 ASDUs/second and concentrate three analog frames into each tick.
        // After a scheduling stall, reject whole old frames until the remaining
        // observation count is bounded by 512; never defer to downstream speed.
        if(due>capacityOffered+512){
            if(auxiliaryMixed){
                const quint64 cutoff=due-512,cycle=cutoff/quint64(capacitySourcePoints);
                const quint64 offset=cutoff%quint64(capacitySourcePoints);
                int first=0;while(capacityFramePrefixes.at(first)<offset)++first;
                rejectSourceFrames(cycle*quint64(capacityFrames.size())+quint64(first));
            }else rejectSourceRange(capacityOffered,due-512);
        }
        while(capacityOffered<due){
            const auto ordinal=capacityOffered;
            const SourceFrame frame=auxiliaryMixed?capacityFrames.at(int(capacityFramesOffered%quint64(capacityFrames.size()))):SourceFrame{};
            const int groupIndex=auxiliaryMixed?frame.group:sourceGroupIndex(ordinal);auto &group=capacityGroups[groupIndex];
            const quint64 pointIndex=auxiliaryMixed?quint64(frame.first):ordinal%quint64(capacitySourcePoints);
            const auto cycle=ordinal/quint64(capacitySourcePoints);
            const int count=auxiliaryMixed?frame.count:int(qMin(quint64(group.maximumBatch),qMin(due-ordinal,quint64(group.first+group.count)-pointIndex)));
            capacityOffered+=count;group.offered+=count;
            if(auxiliaryMixed){++capacityFramesOffered;++group.framesOffered;}
            PowerComm::Iec104::DataUpdate update;update.ioa=group.ioa+int(pointIndex)-group.first;
            update.objectCount=count;update.sequence=true;
            update.typeId=group.type;const auto value=sourceValue(groupIndex,cycle);
            update.value=group.type==13?QVariant(float(value.toDouble())):QVariant(value.toBool());
            if(group.type==30){const auto timestamp=capacitySourceTime.addSecs(qint64(cycle));
                update.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;
                update.timestamp.date=timestamp.date();update.timestamp.time=timestamp.time();}
            if(capacityPending.size()>=512){capacityRejected+=count;group.rejected+=count;
                if(auxiliaryMixed){++capacityFramesRejected;++group.framesRejected;}continue;}
            const auto id=device.requestPointUpdate(update);
            if(!id){capacityRejected+=count;group.rejected+=count;
                if(auxiliaryMixed){++capacityFramesRejected;++group.framesRejected;}continue;}
            capacityPending.insert(id,{groupIndex,count});capacityAccepted+=count;group.accepted+=count;
            if(auxiliaryMixed){++capacityFramesAccepted;++group.framesAccepted;}
        }
        if(elapsed>=qint64(capacitySeconds)*1000){capacityActiveMilliseconds=elapsed;capacityTimer.stop();capacityPaused=false;}
    });

    // Simulator controls are test-only, loopback-bound and keyed. The product UI
    // never connects here; the Node harness controls the simulated environment.
    bool batch2Seeded=false;
    QHttpServer controls;
    QTcpServer controlListener;
    const QByteArray controlToken = pepper.toHex();
    const auto handleControl = [&](const QJsonObject &input, const QString &action) -> QHttpServerResponse {
        if (action == "pump-observation-state" && drainagePump && pumpStatistics != "none")
            return QHttpServerResponse(localObservationStatus(forwardData, false));
        if (action == "well-level-mm" && wellLevelAlarms) {
            const auto millimetres = input.value("millimetres");
            const auto quality = input.value("quality").toString();
            if (input.size() != 3 || !millimetres.isDouble()
                || qAbs(millimetres.toDouble()) > std::numeric_limits<float>::max()
                || (quality != "good" && quality != "invalid"))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            if (!sendWellLevel(float(millimetres.toDouble()), quality == "invalid"))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            return QHttpServerResponse(QJsonObject{{"submitted", true}});
        }
        if (action == "well-level-withhold-first-value" && wellLevelAlarms) {
            if (input.size() != 1)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            if (secondaryDevice.isRunning() || secondaryDevice.clientCount() != 0)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            // Removal and the subsequent start are queued to the same IEC 104 worker in order.
            secondaryDevice.removePoint(1012);
            return QHttpServerResponse(QJsonObject{{"requested", true}});
        }
        if (action == "report-pump-contacts" && (wellLevelAlarms || wellTerminal) && input.size() == 1) {
            for (const int ioa : {1001, 1002, 1005, 1006, 1007})
                device.sendPoint(ioa);
            if (wellTerminal) {
                for (const int ioa : {1016, 1017, 1018}) device.sendPoint(ioa);
            }
            return QHttpServerResponse(QJsonObject{{"requested", true}});
        }
        if (action == "repeat-pump-readback") {
            if (!drainagePump || pumpStatistics == "none" || input.size() != 1 || !lastPumpReadback)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            if (!sendPumpReadback(*lastPumpReadback))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            return QHttpServerResponse(QJsonObject{{"submitted", true}});
        }
        if (action == "deliver-pump-readback") {
            if (!drainagePump || !holdPumpReadback || input.size() != 1 || !heldPumpReadback)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            if (!sendPumpReadback(*heldPumpReadback))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            heldPumpReadback.reset();
            return QHttpServerResponse(QJsonObject{{"submitted", true}});
        }
        if(forwardExtended&&action=="forward-extended-setup") {
            if(forwardPlantC){for(int i=1;i<=5000;++i){device.setPointValue(i,1,i%2==0,0);device.setPointValue(16384+i,2,false,float(i)/10.0f);}}
            else for(int i=1;i<=10000;++i)device.setPointValue(i,1,i%2==0,0);
            return QHttpServerResponse(QJsonObject{{"registered",forwardExtendedLegacy||registerPartitionBrowserTrust(connection,password,registration.certificateSha256)}});
        }
        if(forwardExtended&&action=="forward-extended-update") {
            const int ioa=input["ioa"].toInt();
            if(forwardPlantC){if(ioa<16385||ioa>21384||!input["value"].isDouble())return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
                device.setPointValue(ioa,2,false,float(input["value"].toDouble()),0,true);}
            else {if(ioa<1||ioa>10000)return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
                device.setPointValue(ioa,1,input["value"].toBool(),0,0,true);}
            return QHttpServerResponse(QJsonObject{{"updated",true}});
        }
        if(partitionJoint&&action.startsWith("partition-joint-")) {
            if(action=="partition-joint-start"){if(jointTimer.isActive())return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);if(!jointStarted.isValid())jointStarted=QDateTime::currentDateTimeUtc();jointTimer.start();}
            else if(action=="partition-joint-pause")jointTimer.stop();
            else if(action=="partition-joint-source-pause")jointExcluded.insert(0);
            else if(action=="partition-joint-source-stop"){jointExcluded.insert(0);partitionDevices[0]->stop();}
            else if(action=="partition-joint-source-start"){partitionDevices[0]->start("127.0.0.1",partitionPorts[0],1);}
            else if(action=="partition-joint-source-resume")jointExcluded.remove(0);
            else if(action=="partition-joint-trust-disable"||action=="partition-joint-trust-enable"){
                return QHttpServerResponse(QJsonObject{{"updated",setPartitionBrowserTrustEnabled(connection,password,action.endsWith("enable"))}});
            }
            else if(action=="partition-joint-inventory")return QHttpServerResponse(partitionJointInventory(connection,password,input.value("verify").toBool()?jointStarted.toMSecsSinceEpoch():0));
            else if(action!="partition-joint-status")return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            int pending=0;for(const auto &set:jointPending)pending+=set.size();
            return QHttpServerResponse(QJsonObject{{"active",jointTimer.isActive()},{"cycles",double(jointCycles)},{"offered",double(jointOffered)},
                {"accepted",double(jointAccepted)},{"completed",double(jointCompleted)},{"errors",double(jointErrors)},{"changes",double(jointChanges)},{"pending",pending},
                {"sourcePending",jointPending.value(0).size()},{"sourceDigest",QString::fromLatin1(jointDigest.toHex())},{"started",jointStarted.toString(Qt::ISODateWithMs)},{"forward",processResources(forward.processId())},{"scada",processResources(scada.processId())}});
        }
        if(partitionHistory&&action=="partition-history-setup") {
            QJsonArray ports;for(auto port:partitionPorts)ports.append(int(port));
            return QHttpServerResponse(QJsonObject{{"registered",registerPartitionBrowserTrust(connection,password,registration.certificateSha256)},{"ports",ports}});
        }
        if(partitionHistory&&action=="partition-history-inventory")return QHttpServerResponse(partitionHistoryInventory(connection,password,input["verify"].toBool()));
        if(partitionHistory&&action=="partition-history-update") {
            const int first=input["first"].toInt(-1),count=input["count"].toInt(),step=input["step"].toInt();
            if(first<0||count<1||count>200||first+count>partitionPointCount||step<1||step>3)return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            QVector<QPair<int,PowerComm::Iec104::DataUpdate>> updates;
            for(int index=first;index<first+count;++index) {
                PowerComm::Iec104::DataUpdate u;u.ioa=index/80+1;
                if(partitionSoe&&index<80){u.typeId=30;u.value=index%2!=0;
                    const auto now=QDateTime::currentDateTimeUtc();u.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;u.timestamp.date=now.date();u.timestamp.time=now.time();
                } else if(index>=partitionPointCount-80){u.typeId=13;u.value=10.0f+index%80+step;}
                else {u.typeId=1;u.value=index%2!=0;}
                updates.append({index%80,u});
            }
            const auto delivered=publishPartitionUpdates(partitionDevices,updates);
            return QHttpServerResponse(delivered,delivered["completed"].toInt()==count
                ?QHttpServerResponder::StatusCode::Ok:QHttpServerResponder::StatusCode::ServiceUnavailable);
        }
        if (mmsBundle && action=="mms-register")
            return QHttpServerResponse(QJsonObject{{"registered",registerPartitionBrowserTrust(connection,password,registration.certificateSha256)}});
        if(partitionBrowser&&action=="partition-seed")return QHttpServerResponse(QJsonObject{{"seeded",seedPartitionBrowser(connection,password,partitionPorts,registration.certificateSha256)}});
        if(partitionBrowser&&action=="partition-status")return QHttpServerResponse(QJsonObject{{"gi",partitionGi},{"points",partitionGiPoints},{"failures",partitionGiFailures}});
        if(partitionBrowser&&action=="partition-update"){
            const int index=input["index"].toInt(-1);if(index<0||index>=100000)return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            partitionDevices[index%80]->setPointValue(index/80+1,1,input["value"].toBool(),0,0,true);
            return QHttpServerResponse(QJsonObject{{"updated",true}});
        }
        if (action.startsWith("capacity-")) {
            if(capacityPoints!=1000&&capacityPoints!=4096&&!(capacityPoints==288&&qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_COLLECTOR")==1))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Forbidden);
            if(action=="capacity-start"){
                const int seconds=input["seconds"].toInt();
                if(seconds<1||seconds>(auxiliaryMixed?3600:1800)||capacityTimer.isActive()||!capacityPending.isEmpty())
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
                capacityHz=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_COLLECTOR")==1?input["hz"].toInt(1):1;
                if(capacityHz!=1&&capacityHz!=10)return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
                capacityFirstError.clear();capacitySeconds=seconds;capacityOffered=capacityAccepted=capacityCompleted=capacityRejected=capacityErrors=0;
                capacityFramesOffered=capacityFramesAccepted=capacityFramesCompleted=capacityFramesRejected=capacityFramesErrors=0;
                for(auto &g:capacityGroups){g.offered=g.accepted=g.completed=g.rejected=g.errors=0;
                    g.framesOffered=g.framesAccepted=g.framesCompleted=g.framesRejected=g.framesErrors=0;}
                capacityActiveMilliseconds=0;capacityPaused=false;capacitySourceTime=QDateTime::currentDateTimeUtc();
                capacityClock.restart();capacityWallClock.restart();capacityTimer.start();
            }else if(action=="capacity-pause"){
                if(capacityTimer.isActive()){capacityActiveMilliseconds=sourceElapsed();capacityTimer.stop();capacityPaused=true;}
            }else if(action=="capacity-resume"){
                if(!capacityPaused||capacityTimer.isActive()||capacityActiveMilliseconds>=qint64(capacitySeconds)*1000)
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
                capacityPaused=false;capacityClock.restart();capacityTimer.start();
            }else if(action=="capacity-expected"){
                const int index=input["pointIndex"].toInt(-1);
                if(index<0||index>=capacitySourcePoints||capacityOffered<=quint64(index))
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
                const int groupIndex=sourceGroupIndex(quint64(index));const auto &group=capacityGroups[groupIndex];
                const auto cycle=(capacityOffered-1-quint64(index))/quint64(capacitySourcePoints);
                QJsonObject expected{{"pointIndex",index},{"ioa",group.ioa+index-group.first},{"typeId",group.type},
                    {"group",group.name},{"cycle",QString::number(cycle)},{"offeredCount",QString::number(cycle+1)},
                    {"value",sourceValue(groupIndex,cycle)},
                    {"complete",!capacityTimer.isActive()&&capacityPending.isEmpty()&&capacityRejected==0&&capacityErrors==0}};
                if(group.type==30)expected["sourceTime"]=capacitySourceTime.addSecs(qint64(cycle)).toString(Qt::ISODateWithMs);
                return expected;
            }
            else if(action!="capacity-status")return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            return capacityStatus();
        }
        if (terminal && (action == "terminal-input" || action == "update")) {
            const bool legacyHigh = action == "update" && input.value("ioa").toInt() == 1008;
            const auto contact = legacyHigh ? QStringLiteral("high") : input.value("contact").toString();
            if (input.size() != 3 || !input.value("value").isBool() || !terminal->hasInput(contact)
                || (action == "update" && !legacyHigh))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            if (!terminal->setInput(contact, input.value("value").toBool()))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "update") {
            PowerComm::Iec104::DataUpdate update;
            update.ioa = input.value("ioa").toInt(1001);
            if (drainagePump && update.ioa != 1008)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            const bool browserAnalog =
                (calculationsEnabled||qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_DATA_BROWSER") == 1)
                && update.ioa >= 2001 && update.ioa <= 2036;
            const bool batch2=qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_BATCH2")==1&&update.ioa>=1001&&update.ioa<=1011;
            if (update.ioa != 1001 && update.ioa != 1002 && !browserAnalog&&!batch2)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            if (browserAnalog) {
                if (!input.value("value").isDouble())
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
                update.typeId = 13;
                update.value = QVariant(float(input.value("value").toDouble()));
            } else {
                update.typeId = qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_EVENTS") == 1 ? 30 : 1;
                if (update.typeId == 30) {
                    update.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;
                    update.timestamp.date=QDate(2026,9,26);update.timestamp.time=QTime(12,0,0,345);
                }
                update.value = input.value("value").toBool();
            }
            if (!(secondaryEnabled&&input.value("device").toInt()==2?secondaryDevice:device).requestPointUpdate(update))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "event-status" || (partitionJoint && action == "event-watermark")) {
            const QString observerName=QStringLiteral("event-test-observer");
            QJsonObject result;
            {
                auto observer=QSqlDatabase::addDatabase("QMYSQL",observerName);
                observer.setHostName(connection.host);observer.setPort(connection.port);
                observer.setDatabaseName(connection.databaseName);
                if (!observer.open(connection.username,password)) return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                QSqlQuery query(observer);
                if (action == "event-watermark") {
                    // Periodic load sampling must not scan the growing inbox on
                    // the simulator event loop. Final inventory still counts
                    // and decodes actual rows independently of this watermark.
                    if (!query.exec("SELECT COALESCE(SUM(next_sequence-1),0) FROM event_input_streams WHERE project_id='default-project' AND node_id='loop-node'") || !query.next())
                        return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                    result.insert("persistedWatermark", query.value(0).toDouble());
                } else {
                    if (!query.exec("SELECT COUNT(*),COUNT(DISTINCT event_id) FROM event_inputs WHERE project_id='default-project' AND node_id='loop-node'") || !query.next())
                        return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                    result.insert("persisted",query.value(0).toInt());result.insert("unique",query.value(1).toInt());
                    if (query.exec("SELECT event_bytes FROM event_inputs WHERE project_id='default-project' ORDER BY sequence LIMIT 1") && query.next())
                        result.insert("first",QJsonDocument::fromJson(query.value(0).toByteArray()).object());
                }
            }
            QSqlDatabase::removeDatabase(observerName);
            {
                auto local=QSqlDatabase::addDatabase("QSQLITE",observerName);
                local.setDatabaseName(files.filePath("forward-data/events.db"));local.setConnectOptions("QSQLITE_OPEN_READONLY");
                if (local.open()) {QSqlQuery q(local);if(q.exec("SELECT COUNT(*) FROM events") && q.next())result.insert("queued",q.value(0).toInt());}
            }
            QSqlDatabase::removeDatabase(observerName);
            return result;
        } else if (action == "publication-commit-block" || action == "publication-commit-unblock" || (partitionJoint&&(action=="history-write-block"||action=="history-write-unblock"))) {
            // Fault injection is confined to the empty disposable loop database.
            // MySQL binlog trigger restrictions require this fixture-only admin,
            // never a global privilege grant to the product's dedicated user.
            const QString name = QStringLiteral("publication-fault-injector");
            bool ok = false;
            quint32 nativeErrorCode = 0;
            const auto recordError = [&](const QSqlError &error) {
                bool numeric = false;
                const auto code = error.nativeErrorCode().toUInt(&numeric);
                nativeErrorCode = numeric ? code : 0;
            };
            {
                auto db = QSqlDatabase::addDatabase("QMYSQL", name);
                const auto adminSocket = qEnvironmentVariable("POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET");
                const auto adminUser = qEnvironmentVariable("POWERCOMMSCADA_TEST_ADMIN_MYSQL_USERNAME");
                const auto adminPassword = qEnvironmentVariable("POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD");
                const QFileInfo socketFile(adminSocket);
                const bool explicitAdmin = connection.host == QStringLiteral("127.0.0.1")
                    && socketFile.isAbsolute() && !socketFile.isSymLink() && socketFile.exists()
                    && socketFile.fileName() == QStringLiteral("mysql.sock")
                    && !adminSocket.contains(u';') && !adminUser.isEmpty()
                    && qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD");
                db.setHostName(QStringLiteral("localhost")); db.setPort(connection.port);
                db.setDatabaseName(connection.databaseName);
                db.setConnectOptions(QStringLiteral("UNIX_SOCKET=%1;MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5").arg(adminSocket));
                if (explicitAdmin && db.open(adminUser, adminPassword)) {
                    QSqlQuery q(db);
                    const bool queried = q.exec("SELECT @@port,@@socket") && q.next();
                    const bool sameDaemon = queried && q.value(0).toInt() == connection.port
                        && QDir::cleanPath(q.value(1).toString()) == QDir::cleanPath(adminSocket);
                    if (!queried) recordError(q.lastError());
                    q.finish();
                    const bool historyFault=action.startsWith("history-write-");
                    if(sameDaemon)ok=q.exec(historyFault?"DROP TRIGGER IF EXISTS reject_joint_history":"DROP TRIGGER IF EXISTS reject_publication_commit");
                    if(ok&&historyFault)ok=q.exec("DROP TRIGGER IF EXISTS reject_joint_soe_history");
                    if(ok&&action=="history-write-block") {
                        ok=q.exec("CREATE TRIGGER reject_joint_history BEFORE INSERT ON history_samples FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated history fault'")
                            &&q.exec("CREATE TRIGGER reject_joint_soe_history BEFORE INSERT ON history_event_samples FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated SOE history fault'");
                    }
                    if (ok && action == "publication-commit-block")
                        ok = q.exec("CREATE TRIGGER reject_publication_commit BEFORE UPDATE ON project_publication_tasks "
                            "FOR EACH ROW BEGIN IF NEW.task_status='completed' AND OLD.task_status='node_applied_pending_commit' "
                            "THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated commit fault'; END IF; END");
                    if (sameDaemon && !ok) recordError(q.lastError());
                } else if (explicitAdmin) recordError(db.lastError());
                db.close();
            }
            QSqlDatabase::removeDatabase(name);
            if (!ok) {
                qWarning() << "FIXTURE_PUBLICATION_FAULT_SETUP_FAILED" << nativeErrorCode;
                return QHttpServerResponse(QJsonObject{{"errorCode", "FIXTURE_PUBLICATION_FAULT_SETUP_FAILED"},
                    {"nativeErrorCode", QString::number(nativeErrorCode)}}, QHttpServerResponder::StatusCode::ServiceUnavailable);
            }
        } else if (action == "snapshot-block") {
            // Fail QSaveFile replacement without changing the saved bytes.
            if (!QFile::rename(files.filePath("forward-data/applied.json"), files.filePath("forward-data/applied.saved"))
                || !QDir().mkdir(files.filePath("forward-data/applied.json")))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
        } else if (action == "snapshot-unblock") {
            if (!QDir().rmdir(files.filePath("forward-data/applied.json"))
                || !QFile::rename(files.filePath("forward-data/applied.saved"), files.filePath("forward-data/applied.json")))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
        } else if ((action == "secondary-device-stop"&&secondaryEnabled) ||
                   (action == "well-level-disconnect"&&wellLevelAlarms)) secondaryDevice.stop();
        else if ((action == "secondary-device-start"&&secondaryEnabled) ||
                 (action == "well-level-reconnect"&&wellLevelAlarms)) secondaryDevice.start("127.0.0.1",secondaryDevicePort,1);
        else if (action == "forward2-stop"&&calculationsEnabled) stopForward2();
        else if (action == "forward2-start"&&calculationsEnabled) {
            if(forward2.state()!=QProcess::NotRunning)return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            forward2.start(qEnvironmentVariable("POWERCOMM_TEST_FORWARD_EXECUTABLE",QStringLiteral(FORWARDER_TEST_EXECUTABLE)),forward2Arguments);
            if(!forward2.waitForStarted(5000))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "device-stop") device.stop();
        else if (action == "device-start") device.start("127.0.0.1", devicePort, 1);
        else if(action=="scada-stop-async"&&auxiliaryMixed){
            if(scada.state()!=QProcess::Running)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            // Mixed-load source scheduling shares this event loop. Observe the
            // eventual exit through status instead of blocking source ticks.
            scada.terminate();
        }else if(action=="scada-start-async"&&auxiliaryMixed){
            if(scada.state()!=QProcess::NotRunning)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            scada.start(qEnvironmentVariable("POWERCOMM_TEST_SCADA_EXECUTABLE",
                                            QStringLiteral(SCADA_SERVER_EXECUTABLE)),
                        {"-c",configuration.fileName()});
        }
        else if (action == "scada-stop") {
            if (!stopScada())
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "scada-start") {
            if (scada.state() != QProcess::NotRunning || !startScada())
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "scope-commit-proxy-enable" && !qEnvironmentVariable("POWERCOMMSCADA_SCOPE_COMMIT_FAULT").isEmpty()) {
            // Isolate the SQL fault transport to the second publication. Setup
            // and password KDFs run against the ordinary direct database path.
            if(scada.state()!=QProcess::NotRunning||scopeProxyPort<=0||scopeProxyPort>65535)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            QFile source(configuration.fileName());if(!source.open(QIODevice::ReadOnly))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            auto document=QJsonDocument::fromJson(source.readAll()).object();source.close();
            auto identity=document["identity"].toObject(),mysql=identity["mysql"].toObject();
            mysql["port"]=scopeProxyPort;identity["mysql"]=mysql;document["identity"]=identity;
            if(!source.open(QIODevice::WriteOnly|QIODevice::Truncate)||source.write(QJsonDocument(document).toJson())<0)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            source.close();
        } else if (action == "scada-kill" && !qEnvironmentVariable("POWERCOMMSCADA_SCOPE_COMMIT_FAULT").isEmpty()) {
            // Only the disposable COMMIT-fault fixture may force this process.
            if(scada.state()!=QProcess::Running)return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            scada.kill();if(!scada.waitForFinished(5000))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "forward-stop") stopForward();
        else if (action == "forward-start") {
            if (forward.state() != QProcess::NotRunning)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            if(qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_BATCH2")==1&&!batch2Seeded){
                if (terminal && !terminal->seed())
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                for(int ioa=1001;!terminal && ioa<=1011;++ioa){
                    if(drainagePump&&(ioa==1003||ioa==1004||ioa>1008))continue;
                    PowerComm::Iec104::DataUpdate sample;sample.ioa=ioa;sample.typeId=1;sample.value=(ioa==1005||ioa==1009);
                    if(drainagePump&&ioa==1005)sample.value=pumpInterlock!="local";
                    if(drainagePump&&ioa==1006)sample.value=pumpInterlock=="maintenance";
                    if(drainagePump&&ioa==1007)sample.value=pumpInterlock=="fault";
                    if(!device.requestPointUpdate(sample))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                    if(drainagePump&&ioa==1002)lastPumpReadback=sample.value.toBool();
                }
                if (wellLevelAlarms && !sendWellLevel(300.0f, false))
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                batch2Seeded=true;
            }
            forward.start(qEnvironmentVariable("POWERCOMM_TEST_FORWARD_EXECUTABLE",
                                              QStringLiteral(FORWARDER_TEST_EXECUTABLE)), forwardArguments);
            if (!forward.waitForStarted(5000))
                return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            if(calculationsEnabled){
                if(forward2.state()!=QProcess::NotRunning)return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
                forward2.start(qEnvironmentVariable("POWERCOMM_TEST_FORWARD_EXECUTABLE",QStringLiteral(FORWARDER_TEST_EXECUTABLE)),forward2Arguments);
                if(!forward2.waitForStarted(5000))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
            }
        } else if (action == "quit") QTimer::singleShot(0, &eventLoop, &QCoreApplication::quit);
        else if (action != "status")
            return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
        QJsonObject status{{"commandFrames",commandFrames},{"clients", device.clientCount()}, {"deviceRunning", device.isRunning()},
                           {"forwardRunning", forward.state() == QProcess::Running},
                           {"scadaRunning",scada.state()==QProcess::Running},
                           {"scadaStopped",scada.state()==QProcess::NotRunning&&scada.exitStatus()==QProcess::NormalExit&&scada.exitCode()==0},
                           {"scadaState",scada.state()==QProcess::Running?"running":scada.state()==QProcess::Starting?"starting":"stopped"},
                           {"scadaExitCode",scada.state()==QProcess::NotRunning?QJsonValue(scada.exitCode()):QJsonValue(QJsonValue::Null)},
                           {"scadaExitNormal",scada.state()==QProcess::NotRunning?QJsonValue(scada.exitStatus()==QProcess::NormalExit):QJsonValue(QJsonValue::Null)},
                           {"secondaryClients",secondaryDevice.clientCount()},{"secondaryForwardRunning",forward2.state()==QProcess::Running},
                           {"forwardingReceived",forwardingReceived},{"forwardingInvalid",forwardingInvalid},{"forwardingSamples",forwardingSamples}};
        if (wellLevelAlarms) status.insert("wellLevelRunning", secondaryDevice.isRunning());
        if (terminal) status.insert("terminal", terminal->status());
        return status;
    };
    // A read-only SQLite open or /proc read may block longer than the source's
    // entire catch-up allowance. Never let a measurement suppress source ticks.
    QThreadPool sampler;
    sampler.setMaxThreadCount(1);
    sampler.setExpiryTimeout(-1);
    controls.route("/control", QHttpServerRequest::Method::Post,
        [&](const QHttpServerRequest &request) -> QFuture<QHttpServerResponse> {
        using Status = QHttpServerResponder::StatusCode;
        if (request.value("X-Test-Token") != controlToken)
            return QtFuture::makeReadyValueFuture(QHttpServerResponse(Status::Forbidden));
        const auto input = QJsonDocument::fromJson(request.body()).object();
        const auto action = input.value("action").toString();
        if (action != "status") qInfo().noquote() << "fixture:" << action;
        if (!(action == "aux-runtime-status" && auxiliaryMixed)
            && !(action == "collector-runtime-status" && qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_COLLECTOR") == 1))
            return QtFuture::makeReadyValueFuture(handleControl(input, action));

        QPromise<QHttpServerResponse> promise;
        auto result = promise.future();
        // Capture timer and QProcess state on their owner thread. One sample
        // may be running, no queued samples. Overload fails the measurement.
        if (!sampler.tryStart([promise = std::move(promise), source = capacityStatus(),
                               forwardPid = forward.processId(), scadaPid = scada.processId(),
                               forwardData, inventory = input.value("inventory").toBool()]() mutable {
            promise.start();
            promise.addResult(QHttpServerResponse(QJsonObject{
                {"source", source}, {"forward", processResources(forwardPid)},
                {"scada", processResources(scadaPid)},
                {"observations", localObservationStatus(forwardData, inventory)}}));
            promise.finish();
        })) {
            qWarning("Fixture runtime sample rejected: sampler busy");
            return QtFuture::makeReadyValueFuture(QHttpServerResponse(Status::ServiceUnavailable));
        }
        return result;
    });
    if (!controlListener.listen(QHostAddress::LocalHost, 0) || !controls.bind(&controlListener)) {
        stopForward();
        return 1;
    }
    QTextStream(stdout) << QJsonDocument(QJsonObject{
        {"httpPort", config.http.port}, {"controlPort", controlListener.serverPort()},
        {"devicePort", devicePort}, {"secondaryDevicePort", secondaryDevicePort}, {"controlToken", QString::fromLatin1(controlToken)},
        {"auxMixed",auxiliaryMixed},{"capacitySourcePoints",capacitySourcePoints},{"capacityGroups",sourceGroupsJson()},
        {"forwardingUdpPort",forwardingReceiver.localPort()},
        {"certificate", config.forwardIngress.serverCertificatePath},
        {"key", config.forwardIngress.serverPrivateKeyPath},
        {"forwardLog", files.filePath("forward.log")},
        {"secondaryForwardLog",files.filePath("forward2.log")},
        {"scadaLog", files.filePath("scada.log")}}).toJson(QJsonDocument::Compact) << Qt::endl;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &eventLoop, [&] { eventLoop.exit(1); });
    // Manual browser review may keep this isolated stack alive longer than CTest.
    bool lifetimeValid = false;
    const int lifetime = qEnvironmentVariableIntValue(
        "POWERCOMMSCADA_LOOP_LIFETIME_MS", &lifetimeValid);
    watchdog.start(lifetimeValid ? qBound(180000, lifetime, 28800000) : calculationsEnabled?300000:180000);
    const int result = eventLoop.exec();
    stopForward();
    stopScada();
    device.stop();secondaryDevice.stop();
    return result;
}
