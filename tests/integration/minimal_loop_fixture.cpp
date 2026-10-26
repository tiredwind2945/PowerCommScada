// Test-only stack: real SCADA composition/MySQL, an independent Forward process,
// and one loopback IEC104 simulator. No business records are seeded by this fixture.
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include <powercomm/iec104/iec104server.h>
#include <powercomm/app/protocol/udppayloadcodec.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QHttpServer>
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
#include <QElapsedTimer>
#include <QSet>
#include <QUdpSocket>
#include <QNetworkDatagram>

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
    QTcpServer probe;
    return probe.listen(QHostAddress::LocalHost, 0) ? probe.serverPort() : 0;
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
} // namespace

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

    const bool calculationsEnabled=qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_CALCULATIONS")==1;
    QTemporaryDir files;
    if (!files.isValid() || !certificate(files.path(), "localhost")
        || !certificate(files.path(), "client")
        || (calculationsEnabled&&!certificate(files.path(), "client2"))) return 1;
    const auto certificates = QSslCertificate::fromPath(files.filePath("client.crt"));
    if (certificates.isEmpty()) return 1;
    app::AppConfig config;
    config.http.port = unusedPort();
    config.identity.enabled = true;
    config.identity.bootstrapInitialPasswordSecretRef = QStringLiteral("env:POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD");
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
    if (password.isEmpty()) mysql.insert("allowEmptyPassword", true);
    else mysql.insert("passwordSecretRef", "env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const QJsonObject startup{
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
    if (!startScada()) return 1;
    PowerComm::Iec104::Iec104Server device;
    QJsonArray commandFrames;
    if(config.protocolControlEnabled){
        device.setTypedCommandMapping(500,45,1001,1,true);
        if(qEnvironmentVariableIntValue("POWERCOMMSCADA_CONTROL_BATCH2")==1)device.setTypedCommandMapping(501,45,1003,1,true);
        QObject::connect(&device,&PowerComm::Iec104::Iec104Server::commandReceived,
            &eventLoop,[&](quint8 type,quint32 ioa,const QString &,const QByteArray &frame){
                if(commandFrames.size()<32) commandFrames.append(QJsonObject{
                    {"type",int(type)},{"ioa",int(ioa)},{"frame",QString::fromLatin1(frame.toHex())}});
            });
    }
    const quint16 devicePort = unusedPort();
    if (!devicePort) return 1;
    device.start("127.0.0.1", devicePort, 1);
    const bool secondaryEnabled=calculationsEnabled||qEnvironmentVariableIntValue("POWERCOMMSCADA_LOOP_SECOND_DEVICE")==1;
    PowerComm::Iec104::Iec104Server secondaryDevice;
    const quint16 secondaryDevicePort=secondaryEnabled?unusedPort():0;
    if(secondaryEnabled){if(!secondaryDevicePort)return 1;secondaryDevice.start("127.0.0.1",secondaryDevicePort,1);}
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
    if(config.controlEnabled) forwardArguments.append({"--control-simulation-journal",files.filePath("forward-data/control-simulation.sqlite")});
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
    QTimer capacityTimer; capacityTimer.setTimerType(Qt::PreciseTimer); capacityTimer.setInterval(25);
    QElapsedTimer capacityClock;
    quint64 capacityOffered=0, capacityAccepted=0, capacityCompleted=0, capacityRejected=0, capacityErrors=0;
    int capacitySeconds=0;
    QHash<quint64,int> capacityPending;QString capacityFirstError;
    QObject::connect(&device,&PowerComm::Iec104::Iec104Server::pointUpdateFinished,&eventLoop,
        [&](quint64 id,const PowerComm::Error &error){
            const auto count=capacityPending.take(id);if(!count)return;
            if(error){capacityErrors+=count;if(capacityFirstError.isEmpty())capacityFirstError=error.message;}else capacityCompleted+=count;
        });
    const auto capacityStatus=[&]{return QJsonObject{{"points",capacityPoints},{"seconds",capacitySeconds},
        {"running",capacityTimer.isActive()},{"offered",QString::number(capacityOffered)},
        {"accepted",QString::number(capacityAccepted)},{"completed",QString::number(capacityCompleted)},
        {"rejected",QString::number(capacityRejected)},{"errors",QString::number(capacityErrors)},
        {"firstError",capacityFirstError},{"pending",capacityPending.size()},{"elapsedMs",capacityClock.isValid()?capacityClock.elapsed():0}};};
    QObject::connect(&capacityTimer,&QTimer::timeout,&eventLoop,[&]{
        const auto elapsed=qMin(qint64(capacitySeconds)*1000,capacityClock.elapsed());
        const quint64 due=quint64(capacityPoints)*quint64(elapsed)/1000;
        // A source scheduling stall must not become an unbounded catch-up loop.
        if(due>capacityOffered+512){capacityRejected+=due-capacityOffered-512;capacityOffered=due-512;}
        while(capacityOffered<due){
            const auto ordinal=capacityOffered;
            const int count=int(qMin(quint64(127),qMin(due-ordinal,quint64(capacityPoints)-ordinal%quint64(capacityPoints))));
            capacityOffered+=count;
            PowerComm::Iec104::DataUpdate update;update.ioa=1001+int(ordinal%quint64(capacityPoints));
            update.objectCount=count;update.sequence=true;
            update.typeId=1;update.value=bool((ordinal/quint64(capacityPoints))%2);
            if(capacityPending.size()>=512){capacityRejected+=count;continue;}
            const auto id=device.requestPointUpdate(update);
            if(!id){capacityRejected+=count;continue;}
            capacityPending.insert(id,count);capacityAccepted+=count;
        }
        if(elapsed>=qint64(capacitySeconds)*1000)capacityTimer.stop();
    });

    // Simulator controls are test-only, loopback-bound and keyed. The product UI
    // never connects here; the Node harness controls the simulated environment.
    bool batch2Seeded=false;
    QHttpServer controls;
    QTcpServer controlListener;
    const QByteArray controlToken = pepper.toHex();
    controls.route("/control", QHttpServerRequest::Method::Post,
        [&](const QHttpServerRequest &request) -> QHttpServerResponse {
        if (request.value("X-Test-Token") != controlToken)
            return QHttpServerResponse(QHttpServerResponder::StatusCode::Forbidden);
        const auto input = QJsonDocument::fromJson(request.body()).object();
        const QString action = input.value("action").toString();
        if (action != "status") qInfo().noquote() << "fixture:" << action;
        if (action.startsWith("capacity-")) {
            if(capacityPoints!=1000&&capacityPoints!=4096)
                return QHttpServerResponse(QHttpServerResponder::StatusCode::Forbidden);
            if(action=="capacity-start"){
                const int seconds=input["seconds"].toInt();
                if(seconds<1||seconds>1800||capacityTimer.isActive()||!capacityPending.isEmpty())
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
                capacityFirstError.clear();capacitySeconds=seconds;capacityOffered=capacityAccepted=capacityCompleted=capacityRejected=capacityErrors=0;
                capacityClock.restart();capacityTimer.start();
            }else if(action=="capacity-pause")capacityTimer.stop();
            else if(action!="capacity-status")return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
            return capacityStatus();
        }
        if (action == "update") {
            PowerComm::Iec104::DataUpdate update;
            update.ioa = input.value("ioa").toInt(1001);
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
        } else if (action == "event-status") {
            const QString observerName=QStringLiteral("event-test-observer");
            QJsonObject result;
            {
                auto observer=QSqlDatabase::addDatabase("QMYSQL",observerName);
                observer.setHostName(connection.host);observer.setPort(connection.port);
                observer.setDatabaseName(connection.databaseName);
                if (!observer.open(connection.username,password)) return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                QSqlQuery query(observer);
                if (!query.exec("SELECT COUNT(*),COUNT(DISTINCT event_id) FROM event_inputs WHERE project_id='default-project' AND node_id='loop-node'") || !query.next())
                    return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
                result.insert("persisted",query.value(0).toInt());result.insert("unique",query.value(1).toInt());
                if (query.exec("SELECT event_bytes FROM event_inputs WHERE project_id='default-project' ORDER BY sequence LIMIT 1") && query.next())
                    result.insert("first",QJsonDocument::fromJson(query.value(0).toByteArray()).object());
            }
            QSqlDatabase::removeDatabase(observerName);
            {
                auto local=QSqlDatabase::addDatabase("QSQLITE",observerName);
                local.setDatabaseName(files.filePath("forward-data/events.db"));local.setConnectOptions("QSQLITE_OPEN_READONLY");
                if (local.open()) {QSqlQuery q(local);if(q.exec("SELECT COUNT(*) FROM events") && q.next())result.insert("queued",q.value(0).toInt());}
            }
            QSqlDatabase::removeDatabase(observerName);
            return result;
        } else if (action == "publication-commit-block" || action == "publication-commit-unblock") {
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
                    if (sameDaemon) ok = q.exec("DROP TRIGGER IF EXISTS reject_publication_commit");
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
        } else if (action == "secondary-device-stop"&&secondaryEnabled) secondaryDevice.stop();
        else if (action == "secondary-device-start"&&secondaryEnabled) secondaryDevice.start("127.0.0.1",secondaryDevicePort,1);
        else if (action == "forward2-stop"&&calculationsEnabled) stopForward2();
        else if (action == "forward2-start"&&calculationsEnabled) {
            if(forward2.state()!=QProcess::NotRunning)return QHttpServerResponse(QHttpServerResponder::StatusCode::Conflict);
            forward2.start(qEnvironmentVariable("POWERCOMM_TEST_FORWARD_EXECUTABLE",QStringLiteral(FORWARDER_TEST_EXECUTABLE)),forward2Arguments);
            if(!forward2.waitForStarted(5000))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);
        } else if (action == "device-stop") device.stop();
        else if (action == "device-start") device.start("127.0.0.1", devicePort, 1);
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
                for(int ioa=1001;ioa<=1011;++ioa){PowerComm::Iec104::DataUpdate sample;sample.ioa=ioa;sample.typeId=1;sample.value=(ioa==1005||ioa==1009);
                    if(!device.requestPointUpdate(sample))return QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable);}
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
        return QJsonObject{{"commandFrames",commandFrames},{"clients", device.clientCount()}, {"deviceRunning", device.isRunning()},
                           {"forwardRunning", forward.state() == QProcess::Running},
                           {"secondaryClients",secondaryDevice.clientCount()},{"secondaryForwardRunning",forward2.state()==QProcess::Running},
                           {"forwardingReceived",forwardingReceived},{"forwardingInvalid",forwardingInvalid},{"forwardingSamples",forwardingSamples}};
    });
    if (!controlListener.listen(QHostAddress::LocalHost, 0) || !controls.bind(&controlListener)) {
        stopForward();
        return 1;
    }
    QTextStream(stdout) << QJsonDocument(QJsonObject{
        {"httpPort", config.http.port}, {"controlPort", controlListener.serverPort()},
        {"devicePort", devicePort}, {"secondaryDevicePort", secondaryDevicePort}, {"controlToken", QString::fromLatin1(controlToken)},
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
