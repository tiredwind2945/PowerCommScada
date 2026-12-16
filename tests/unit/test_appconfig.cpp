#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/EngineeringMySqlOptions.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using powercommscada::app::AppConfig;
using powercommscada::app::AppConfigLoadResult;
using powercommscada::app::loadAppConfig;

namespace {

/// 把内容写入临时目录下的 server.json，返回其路径；写入失败返回空串。
QString writeConfigFile(const QTemporaryDir &dir, const QByteArray &content)
{
    const QString path = QDir(dir.path()).filePath(QStringLiteral("server.json"));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};

    file.write(content);
    file.close();
    return path;
}

QString missingConfigPath(const QTemporaryDir &dir)
{
    return QDir(dir.path()).filePath(QStringLiteral("not-exists.json"));
}

}  // namespace

/// 覆盖 REQ-DB-04 的同类原则：配置不匹配时明确失败，不静默降级。
class TestAppConfig : public QObject
{
    Q_OBJECT

private slots:
    void recoveryReviewRequiresIdentityAndRejectsExecution() {
        QTemporaryDir dir;QVERIFY(dir.isValid());
        QJsonObject identity{{"enabled",true},{"bootstrapDefaultAdministrator",false},
            {"allowedOrigins",QJsonArray{"http://127.0.0.1:8080"}},
            {"mysql",QJsonObject{{"databaseName","candidate"},{"username","review"},{"allowEmptyPassword",true}}},
            {"passwordPepperSecretRefs",QJsonObject{{"identity.password.pepper.v1","env:TEST_PEPPER"}}}};
        QJsonObject valid{{"schemaVersion",1},{"businessPresentation","auxiliary"},{"identity",identity},
            {"recoveryReview",QJsonObject{{"generationId","restored-1"},{"requestId","restore-1"}}}};
        const auto load=[&](const QJsonObject &value){return loadAppConfig(writeConfigFile(dir,QJsonDocument(value).toJson()));};
        const auto parsed=load(valid);QVERIFY2(parsed.ok(),qPrintable(parsed.errors.join('\n')));
        QCOMPARE(parsed.config.recoveryReview.generationId,QStringLiteral("restored-1"));
        for(const auto &review:{QJsonObject{},QJsonObject{{"generationId","../old"},{"requestId","r"}},
                QJsonObject{{"generationId","g"},{"requestId","r"},{"enabled",true}}}) {
            auto value=valid;value["recoveryReview"]=review;QVERIFY(!load(value).ok());
        }
        auto value=valid;identity["bootstrapDefaultAdministrator"]=true;value["identity"]=identity;QVERIFY(!load(value).ok());
        value=valid;value["control"]=QJsonObject{{"enabled",true}};QVERIFY(!load(value).ok());
        value=valid;value.remove("businessPresentation");QVERIFY(!load(value).ok());
        value=valid;value["forwardIngress"]=QJsonObject{{"enabled",true}};QVERIFY(!load(value).ok());
    }
    void engineeringMySqlOptionsRespectExplicitConfiguration() {
        QTemporaryDir dir;QVERIFY(dir.isValid());
        const auto load=[&](const QJsonObject &mysql){
            return loadAppConfig(writeConfigFile(dir,QJsonDocument(QJsonObject{{"schemaVersion",1},{"identity",QJsonObject{{"mysql",mysql}}}}).toJson()));
        };
        const auto omitted=load({});QVERIFY2(omitted.ok(),qPrintable(omitted.errors.join('\n')));
        const auto defaults=omitted.config.identity.mysql.connectOptions;
        QVERIFY(!omitted.config.identity.mysql.connectOptionsExplicit);
        QCOMPARE(defaults,QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5"));
        const auto engineeringDefault=QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60");
        QCOMPARE(powercommscada::app::engineeringMySqlConnectOptions(omitted.config.identity.mysql),engineeringDefault);
        // Explicit settings are preserved byte-for-byte after the existing
        // configuration parser's outer whitespace normalization.
        const QStringList values{defaults,QStringLiteral("MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60"),
            QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=12"),QStringLiteral(""),
            QStringLiteral("mysql_opt_read_timeout=5;MYSQL_OPT_READ_TIMEOUT=9;SSL_MODE=REQUIRED")};
        for(const auto &value:values){const auto parsed=load(QJsonObject{{"connectOptions",value}});QVERIFY2(parsed.ok(),qPrintable(parsed.errors.join('\n')));
            QVERIFY(parsed.config.identity.mysql.connectOptionsExplicit);QCOMPARE(parsed.config.identity.mysql.connectOptions,value);
            QCOMPARE(powercommscada::app::engineeringMySqlConnectOptions(parsed.config.identity.mysql),value);}
        const auto invalid=load(QJsonObject{{"connectOptions",5}});QVERIFY(!invalid.ok());
        AppConfig::IdentitySettings::MySqlSettings programmatic;
        programmatic.setConnectOptions(defaults);QVERIFY(programmatic.connectOptionsExplicit);
        QCOMPARE(powercommscada::app::engineeringMySqlConnectOptions(programmatic),defaults);
        AppConfig::IdentitySettings::MySqlSettings legacy;
        legacy.connectOptions=QStringLiteral("MYSQL_OPT_READ_TIMEOUT=17");
        QCOMPARE(powercommscada::app::engineeringMySqlConnectOptions(legacy),legacy.connectOptions);
    }
    void archiveReadRequiresExplicitClosedPinnedConfig(){
        QTemporaryDir dir;QVERIFY(dir.isValid());
        for(const auto &value:{QJsonObject{{"manifestFile","relative/set.json"},{"manifestSha256",QString(64,'a')}},QJsonObject{{"manifestFile","/private/set.json"},{"manifestSha256","bad"}},QJsonObject{{"manifestFile","/private/set.json"},{"manifestSha256",QString(64,'a')},{"enabled",true}}}){
            const auto path=writeConfigFile(dir,QJsonDocument(QJsonObject{{"schemaVersion",1},{"auditArchiveRead",value}}).toJson());QVERIFY(!loadAppConfig(path).ok());
        }
        const auto path=writeConfigFile(dir,QJsonDocument(QJsonObject{{"schemaVersion",1},{"auditArchiveRead",QJsonObject{{"manifestFile","/private/set.json"},{"manifestSha256",QString(64,'a')}}}}).toJson());
        const auto result=loadAppConfig(path);
#ifdef Q_OS_LINUX
        QVERIFY(result.ok());QCOMPARE(result.config.auditArchiveRead.manifestSha256,QByteArray(64,'a'));
#else
        QVERIFY(!result.ok());
#endif
    }
    void auditJournalRequiresExplicitBoundedInstance();
    void businessPresentationRequiresExplicitKnownValue();
    void protocolControlFailsClosed();
    void protocolControlExtensionsFailClosed();
    void defaultsListenOnLoopback();
    void missingFileIsReported();
    void invalidJsonIsReported();
    void nonObjectRootIsReported();
    void missingSchemaVersionIsReported();
    void wrongSchemaVersionTypeIsReported();
    void unsupportedSchemaVersionIsReported();
    void outOfRangePortIsReported();
    void wrongPortTypeIsReported();
    void invalidListenAddressIsReported();
    void validConfigIsLoaded();
    void identityLoadsOnlySecretReferences();
    void identityLoadsDefaultAdministratorBootstrapSwitch();
    void identityBootstrapSupportsOptionalSecretReferenceAndPasswordPolicy();
    void identityAllowsOnlyExplicitEmptyDatabasePassword();
    void identityRejectsInlineSecretsAndIncompleteConfiguration();
    void identityRejectsNonLoopbackHttpListener();
    void identityLanHttpOriginNeedsPreviewOptIn();
    void failedLoadDoesNotExposePartialConfig();
    void forwardIngressRequiresPinnedRegistration();
    void cadConversionRequiresExplicitInstalledPaths();
};

void TestAppConfig::auditJournalRequiresExplicitBoundedInstance()
{
    QTemporaryDir dir;
    auto result=loadAppConfig(writeConfigFile(dir,R"({"schemaVersion":1,"auditJournal":{"directory":"/private/audit","instanceId":"instance-1","maximumBytes":65536}})"));
#ifdef Q_OS_LINUX
    QVERIFY(result.ok());QCOMPARE(result.config.auditJournal.maximumBytes,quint64(65536));
#else
    QVERIFY(!result.ok());return;
#endif
    for(const auto &value:{R"({"directory":"relative","instanceId":"instance-1"})",
        R"({"directory":"/private/audit","instanceId":"bad\n"})",R"({"directory":"/private/audit","instanceId":"a","maximumBytes":65535})",
        R"({"directory":"/private/audit","instanceId":"a","maximumBytes":1073741825})",R"({"directory":"/private/audit","instanceId":"a","extra":true})"}){
        const auto input=QByteArray("{\"schemaVersion\":1,\"auditJournal\":")+value+"}";
        QVERIFY(!loadAppConfig(writeConfigFile(dir,input)).ok());
    }
    QVERIFY(!loadAppConfig(writeConfigFile(dir,R"({"schemaVersion":1,"businessSelection":{"directory":"/private/business","instanceId":"other"},"auditJournal":{"directory":"/private/audit","instanceId":"instance-1"}})")).ok());
}

void TestAppConfig::businessPresentationRequiresExplicitKnownValue()
{
    QTemporaryDir dir;
    auto result = loadAppConfig(writeConfigFile(dir, R"({"schemaVersion":1})"));
    QVERIFY(result.ok());
    QVERIFY(result.config.businessPresentation.isEmpty());
    for (const auto &value : {QStringLiteral("forward"), QStringLiteral("auxiliary"), QStringLiteral("central")}) {
        const auto json = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"businessPresentation", value}}).toJson();
        result = loadAppConfig(writeConfigFile(dir, json));
        QVERIFY(result.ok());
        QCOMPARE(result.config.businessPresentation, value);
    }
    for (const auto &value : {QJsonValue(QStringLiteral("")), QJsonValue(QStringLiteral("other")), QJsonValue(1), QJsonValue(QJsonValue::Null)}) {
        const auto json = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"businessPresentation", value}}).toJson();
        QVERIFY(!loadAppConfig(writeConfigFile(dir, json)).ok());
    }
}

void TestAppConfig::cadConversionRequiresExplicitInstalledPaths()
{
    QTemporaryDir dir;
    auto result=loadAppConfig(writeConfigFile(dir,R"({"schemaVersion":1,"cadConversion":{"enabled":false}})"));
    QVERIFY(result.ok());QVERIFY(!result.config.cadConversion.enabled);
    for(const auto &body:{QByteArray(R"({"enabled":true})"),QByteArray(R"({"enabled":true,"converterPath":"ODAFileConverter"})"),QByteArray(R"({"enabled":false,"command":"anything"})")}){
        result=loadAppConfig(writeConfigFile(dir,"{\"schemaVersion\":1,\"cadConversion\":"+body+"}"));QVERIFY(!result.ok());QVERIFY(!result.config.cadConversion.enabled);
    }
#ifdef Q_OS_LINUX
    const auto executable=QStringLiteral("/usr/bin/true");
    result=loadAppConfig(writeConfigFile(dir,QJsonDocument(QJsonObject{{"schemaVersion",1},{"cadConversion",QJsonObject{{"enabled",true},{"converterPath",executable},{"bubblewrapPath",executable}}}}).toJson()));
    QVERIFY2(result.ok(),qPrintable(result.errors.join(u'\n')));QVERIFY(result.config.cadConversion.enabled);
#endif
}

void TestAppConfig::forwardIngressRequiresPinnedRegistration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray fingerprint(64, 'a');
    const QByteArray valid = QByteArrayLiteral(
        "{\"schemaVersion\":1,\"forwardIngress\":{\"enabled\":true,"
        "\"listenAddress\":\"127.0.0.1\",\"port\":9443,"
        "\"serverCertificatePath\":\"server.crt\","
        "\"serverPrivateKeyPath\":\"server.key\","
        "\"caCertificatePath\":\"ca.crt\",\"registrations\":[{"
        "\"certificateSha256\":\"") + fingerprint + QByteArrayLiteral(
        "\",\"nodeId\":\"node-1\",\"machineIdentityId\":\"machine-1\","
        "\"projectIds\":[\"project-a\"]}]}}");
    auto result = loadAppConfig(writeConfigFile(dir, valid));
    QVERIFY2(result.ok(), qPrintable(result.errors.join(u'\n')));
    auto enabled=QJsonDocument::fromJson(valid).object();
    enabled["control"]=QJsonObject{{"enabled",true},{"protocolEnabled",true}};
    enabled["identity"]=QJsonObject{{"enabled",true},{"allowedOrigins",QJsonArray{"https://scada.example.com"}},
        {"mysql",QJsonObject{{"host","127.0.0.1"},{"port",3306},{"databaseName","powercommscada"},{"username","scada"},{"passwordSecretRef","env:MYSQL_PASSWORD"}}},
        {"passwordPepperSecretRefs",QJsonObject{{"identity.password.pepper.v1","env:IAM_PEPPER"}}}};
    const auto protocol=loadAppConfig(writeConfigFile(dir,QJsonDocument(enabled).toJson()));
    QVERIFY2(protocol.ok(),qPrintable(protocol.errors.join(u'\n')));QVERIFY(protocol.config.protocolControlEnabled);
    QVERIFY(protocol.config.patrolUdpSimulation.nodeId.isEmpty());
    QCOMPARE(protocol.config.forwardIngress.nodeTrustMode,QString("static_v1"));
    auto dynamic=enabled;
    auto ingress=dynamic["forwardIngress"].toObject();ingress["nodeTrustMode"]="database_v1";
    dynamic["forwardIngress"]=ingress;
    const auto databaseTrust=loadAppConfig(writeConfigFile(dir,QJsonDocument(dynamic).toJson()));
    QVERIFY2(databaseTrust.ok(),qPrintable(databaseTrust.errors.join(u'\n')));
    QCOMPARE(databaseTrust.config.forwardIngress.nodeTrustMode,QString("database_v1"));
    QVERIFY(!databaseTrust.config.forwardIngress.partitionedPublication);
    auto partitioned=dynamic;auto partitionIngress=ingress;partitionIngress["partitionedPublication"]=true;partitioned["forwardIngress"]=partitionIngress;
    auto partitionResult=loadAppConfig(writeConfigFile(dir,QJsonDocument(partitioned).toJson()));
    QVERIFY2(partitionResult.ok(),qPrintable(partitionResult.errors.join(u'\n')));QVERIFY(partitionResult.config.forwardIngress.partitionedPublication);
    partitionIngress["nodeTrustMode"]="static_v1";partitioned["forwardIngress"]=partitionIngress;
    QVERIFY(!loadAppConfig(writeConfigFile(dir,QJsonDocument(partitioned).toJson())).ok());
    auto missingIdentity=dynamic;missingIdentity.remove("identity");missingIdentity.remove("control");
    QVERIFY(!loadAppConfig(writeConfigFile(dir,QJsonDocument(missingIdentity).toJson())).ok());
    for(const auto &bad:QJsonArray{"database",true,1,QJsonValue::Null}) {
        ingress["nodeTrustMode"]=bad;dynamic["forwardIngress"]=ingress;
        QVERIFY(!loadAppConfig(writeConfigFile(dir,QJsonDocument(dynamic).toJson())).ok());
    }
    auto simulation=enabled;
    simulation["patrolUdpSimulation"]=QJsonObject{{"projectId","project-a"},{"nodeId","node-1"}};
    auto simResult=loadAppConfig(writeConfigFile(dir,QJsonDocument(simulation).toJson()));
    QVERIFY2(simResult.ok(),qPrintable(simResult.errors.join(u'\n')));
    QCOMPARE(simResult.config.patrolUdpSimulation.projectId,QString("project-a"));
    QCOMPARE(simResult.config.patrolUdpSimulation.nodeId,QString("node-1"));
    QCOMPARE(simResult.config.patrolUdpSimulation.remotePort,quint16(9300));
    QVERIFY(!simResult.config.patrolUdpSimulation.simulatedInputDeclared);
    simulation["patrolUdpSimulation"]=QJsonObject{{"projectId","project-a"},{"nodeId","node-1"},{"remotePort",12345}};
    simResult=loadAppConfig(writeConfigFile(dir,QJsonDocument(simulation).toJson()));
    QVERIFY(simResult.ok());QCOMPARE(simResult.config.patrolUdpSimulation.remotePort,quint16(12345));
    simulation["patrolUdpSimulation"]=QJsonObject{{"projectId","project-a"},{"nodeId","node-1"},{"remotePort",12345},{"simulatedInputDeclared",true}};
    simResult=loadAppConfig(writeConfigFile(dir,QJsonDocument(simulation).toJson()));
    QVERIFY(simResult.ok());QVERIFY(simResult.config.patrolUdpSimulation.simulatedInputDeclared);
    simulation["patrolUdpSimulation"]=QJsonObject{{"projectId","project-a"},{"nodeId","node-1"},{"simulatedInputDeclared",false}};
    simResult=loadAppConfig(writeConfigFile(dir,QJsonDocument(simulation).toJson()));
    QVERIFY(simResult.ok());QVERIFY(!simResult.config.patrolUdpSimulation.simulatedInputDeclared);
    for(const auto &sim : {QJsonObject{{"projectId","other"},{"nodeId","node-1"}},
                           QJsonObject{{"projectId","project-a"},{"nodeId","other"}},
                           QJsonObject{{"projectId","project-a"},{"nodeId","node-1"},{"remoteAddress","192.0.2.1"}},
                           QJsonObject{{"projectId","project-a"},{"nodeId","node-1"},{"remotePort",65536}},
                           QJsonObject{{"projectId","project-a"},{"nodeId","node-1"},{"simulatedInputDeclared","true"}}}) {
        simulation["patrolUdpSimulation"]=sim;
        QVERIFY(!loadAppConfig(writeConfigFile(dir,QJsonDocument(simulation).toJson())).ok());
    }

    QVERIFY(result.config.forwardIngress.enabled);
    QCOMPARE(result.config.forwardIngress.registrations.first().certificateSha256,
             fingerprint);
    QCOMPARE(result.config.forwardIngress.registrations.first().projectIds,
             QStringList{QStringLiteral("project-a")});

    QByteArray invalid = valid;
    invalid.replace("\"project-a\"]", "\"project-a\",\"project-a\"]");
    result = loadAppConfig(writeConfigFile(dir, invalid));
    QVERIFY(!result.ok());
    QVERIFY(!result.config.forwardIngress.enabled);
}

void TestAppConfig::defaultsListenOnLoopback()
{
    const AppConfig config;

    QCOMPARE(config.schemaVersion, AppConfig::kSupportedSchemaVersion);
    QCOMPARE(config.http.listenAddress, QStringLiteral("127.0.0.1"));
    QCOMPARE(config.http.port, static_cast<quint16>(8000));
}

void TestAppConfig::missingFileIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const AppConfigLoadResult result = loadAppConfig(missingConfigPath(dir));

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("不存在")));
}

void TestAppConfig::invalidJsonIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral("{ \"schemaVersion\": "));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("解析失败")));
}

void TestAppConfig::nonObjectRootIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral("[1, 2, 3]"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("JSON 对象")));
}

void TestAppConfig::missingSchemaVersionIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral(R"({"http": {"port": 8080}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("schemaVersion")));
}

void TestAppConfig::wrongSchemaVersionTypeIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path =
        writeConfigFile(dir, QByteArrayLiteral(R"({"schemaVersion": "1"})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("整数")));
}

void TestAppConfig::unsupportedSchemaVersionIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral(R"({"schemaVersion": 99})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("不支持")));
}

void TestAppConfig::outOfRangePortIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({"schemaVersion": 1, "http": {"port": 70000}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("http.port")));
}

void TestAppConfig::wrongPortTypeIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({"schemaVersion": 1, "http": {"port": "8080"}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("http.port")));
}

void TestAppConfig::invalidListenAddressIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir,
        QByteArrayLiteral(
            R"({"schemaVersion": 1, "http": {"listenAddress": "999.999.999.999"}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("listenAddress")));
}

void TestAppConfig::validConfigIsLoaded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir,
        QByteArrayLiteral(
            R"({"schemaVersion": 1, "http": {"listenAddress": "0.0.0.0", "port": 9000}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY2(result.ok(), qPrintable(result.errors.join(QLatin1Char('\n'))));
    QCOMPARE(result.config.schemaVersion, 1);
    QCOMPARE(result.config.http.listenAddress, QStringLiteral("0.0.0.0"));
    QCOMPARE(result.config.http.port, static_cast<quint16>(9000));
}

void TestAppConfig::identityLoadsOnlySecretReferences()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({
          "schemaVersion": 1,
          "identity": {
            "enabled": true,
            "allowedOrigins": ["https://scada.example.com"],
            "mysql": {
              "host": "127.0.0.1",
              "port": 3306,
              "databaseName": "powercommscada",
              "username": "scada",
              "passwordSecretRef": "env:POWERCOMMSCADA_MYSQL_PASSWORD"
            },
            "passwordPepperSecretRefs": {
              "identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"
            },
            "authenticationQueueCapacity": 32,
            "passwordWorkerCount": 2,
            "passwordMaximumInFlight": 6
          }
        })"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);
    QVERIFY2(result.ok(), qPrintable(result.errors.join(QLatin1Char('\n'))));
    QVERIFY(result.config.identity.enabled);
    QCOMPARE(result.config.identity.mysql.databaseName,
             QStringLiteral("powercommscada"));
    QCOMPARE(result.config.identity.mysql.passwordSecretRef,
             QStringLiteral("env:POWERCOMMSCADA_MYSQL_PASSWORD"));
    QCOMPARE(result.config.identity.passwordPepperSecretRefs.value(
                 QStringLiteral("identity.password.pepper.v1")),
             QStringLiteral("env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"));
    QCOMPARE(result.config.identity.authenticationQueueCapacity, qsizetype{32});
    QCOMPARE(result.config.identity.allowedOrigins,
             QStringList{QStringLiteral("https://scada.example.com")});
}

void TestAppConfig::identityLoadsDefaultAdministratorBootstrapSwitch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({
          "schemaVersion": 1,
          "identity": {
            "enabled": true,
            "bootstrapDefaultAdministrator": false,
            "allowedOrigins": ["http://127.0.0.1:8080"],
            "mysql": {
              "databaseName": "powercommscada",
              "username": "scada",
              "allowEmptyPassword": true
            },
            "passwordPepperSecretRefs": {
              "identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"
            }
          }
        })"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);
    QVERIFY2(result.ok(), qPrintable(result.errors.join(QLatin1Char('\n'))));
    QVERIFY(!result.config.identity.bootstrapDefaultAdministrator);
}

void TestAppConfig::identityBootstrapSupportsOptionalSecretReferenceAndPasswordPolicy()
{
    QTemporaryDir dir;
    const auto encode = [](const QJsonObject &identity) {
        return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"identity", identity}}).toJson();
    };
    QJsonObject identity{{"enabled", true}, {"allowedOrigins", QJsonArray{"http://127.0.0.1:8080"}},
        {"mysql", QJsonObject{{"databaseName", "powercommscada"}, {"username", "scada"}, {"allowEmptyPassword", true}}},
        {"passwordPepperSecretRefs", QJsonObject{{"identity.password.pepper.v1", "env:TEST_PEPPER"}}}};
    auto loaded = loadAppConfig(writeConfigFile(dir, encode(identity)));
    QVERIFY(loaded.ok());
    QVERIFY(!loaded.config.identity.bootstrapDefaultAdministrator);
    identity.insert("bootstrapDefaultAdministrator", true);
    loaded = loadAppConfig(writeConfigFile(dir, encode(identity)));
    QVERIFY(loaded.ok());
    QVERIFY(loaded.config.identity.bootstrapInitialPasswordSecretRef.isEmpty());
    identity.insert("bootstrapInitialPasswordSecretRef", "plain:known-password");
    QVERIFY(!loadAppConfig(writeConfigFile(dir, encode(identity))).ok());
    identity.insert("bootstrapInitialPasswordSecretRef", "env:TEST_INITIAL_PASSWORD");
    identity.insert("minimumPasswordCharacters", 18);
    loaded = loadAppConfig(writeConfigFile(dir, encode(identity)));
    QVERIFY2(loaded.ok(), qPrintable(loaded.errors.join('\n')));
    QCOMPARE(loaded.config.identity.passwordPolicy.minimumCharacters, 18);
    for (const int invalid : {14, 129}) {
        identity.insert("minimumPasswordCharacters", invalid);
        QVERIFY(!loadAppConfig(writeConfigFile(dir, encode(identity))).ok());
    }
}

void TestAppConfig::identityRejectsInlineSecretsAndIncompleteConfiguration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({
          "schemaVersion": 1,
          "identity": {
            "enabled": true,
            "allowedOrigins": ["https://scada.example.com"],
            "mysql": {
              "databaseName": "powercommscada",
              "username": "scada",
              "password": "must-not-be-here",
              "passwordSecretRef": "plain:also-invalid"
            },
            "passwordPepperSecretRefs": {
              "identity.password.pepper.v1": "inline:not-allowed"
            }
          }
        })"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);
    QVERIFY(!result.ok());
    const QString errors = result.errors.join(QLatin1Char('\n'));
    QVERIFY(errors.contains(QStringLiteral("明文 password")));
    QVERIFY(errors.contains(QStringLiteral("passwordSecretRef")));
    QVERIFY(errors.contains(QStringLiteral("passwordPepperSecretRefs")));
}

void TestAppConfig::identityAllowsOnlyExplicitEmptyDatabasePassword()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({
          "schemaVersion": 1,
          "identity": {
            "enabled": true,
            "allowedOrigins": ["http://127.0.0.1:8080"],
            "mysql": {
              "databaseName": "powercommscada",
              "username": "scada",
              "allowEmptyPassword": true
            },
            "passwordPepperSecretRefs": {
              "identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"
            }
          }
        })"));
    QVERIFY(!path.isEmpty());
    const AppConfigLoadResult result = loadAppConfig(path);
    QVERIFY2(result.ok(), qPrintable(result.errors.join(QLatin1Char('\n'))));
    QVERIFY(result.config.identity.mysql.allowEmptyPassword);
    QVERIFY(result.config.identity.mysql.passwordSecretRef.isEmpty());
}

void TestAppConfig::identityRejectsNonLoopbackHttpListener()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({
          "schemaVersion": 1,
          "http": {"listenAddress": "0.0.0.0", "port": 8080},
          "identity": {
            "enabled": true,
            "allowedOrigins": ["https://scada.example.com"],
            "mysql": {
              "databaseName": "powercommscada",
              "username": "scada",
              "allowEmptyPassword": true
            },
            "passwordPepperSecretRefs": {
              "identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"
            }
          }
        })"));
    QVERIFY(!path.isEmpty());
    const AppConfigLoadResult result = loadAppConfig(path);
    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(
        QStringLiteral("回环地址")));
}

void TestAppConfig::identityLanHttpOriginNeedsPreviewOptIn()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray privateConfig = QByteArrayLiteral(R"({
      "schemaVersion": 1,
      "identity": {
        "enabled": true,
        "allowedOrigins": ["http://172.18.87.100:8000"],
        "mysql": {
          "databaseName": "powercommscada",
          "username": "scada",
          "allowEmptyPassword": true
        },
        "passwordPepperSecretRefs": {
          "identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"
        }
      }
    })");
    const char *variable = "POWERCOMMSCADA_INSECURE_LAN_HTTP";
    const bool wasSet = qEnvironmentVariableIsSet(variable);
    const QByteArray previous = qgetenv(variable);
    qunsetenv(variable);
    const auto normal = loadAppConfig(writeConfigFile(dir, privateConfig));
    qputenv(variable, "1");
    const auto preview = loadAppConfig(writeConfigFile(dir, privateConfig));
    QByteArray publicConfig = privateConfig;
    publicConfig.replace("172.18.87.100", "8.8.8.8");
    const auto publicOrigin = loadAppConfig(writeConfigFile(dir, publicConfig));
    if (wasSet)
        qputenv(variable, previous);
    else
        qunsetenv(variable);

    QVERIFY(!normal.ok());
    QVERIFY2(preview.ok(), qPrintable(preview.errors.join(QLatin1Char('\n'))));
    QCOMPARE(preview.config.identity.allowedOrigins,
             QStringList{QStringLiteral("http://172.18.87.100:8000")});
    QVERIFY(!publicOrigin.ok());
}

void TestAppConfig::failedLoadDoesNotExposePartialConfig()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 监听地址合法、端口越界：失败时不得把已解析的地址当作生效配置暴露出去。
    const QString path = writeConfigFile(
        dir,
        QByteArrayLiteral(
            R"({"schemaVersion": 1, "http": {"listenAddress": "0.0.0.0", "port": 70000}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QCOMPARE(result.config.http.listenAddress, QStringLiteral("127.0.0.1"));
    QCOMPARE(result.config.http.port, static_cast<quint16>(8000));
}

void TestAppConfig::protocolControlFailsClosed(){
    QTemporaryDir dir;
    auto load=[&](QJsonObject control){return loadAppConfig(writeConfigFile(dir,QJsonDocument(QJsonObject{{"schemaVersion",1},{"control",control}}).toJson()));};
    auto defaults=load({{"enabled",false}});QVERIFY(defaults.ok());QVERIFY(!defaults.config.protocolControlEnabled);
    auto off=load({{"enabled",false},{"protocolEnabled",false}});QVERIFY(off.ok());
    for(auto invalid:{QJsonObject{{"enabled",false},{"protocolEnabled",true}},QJsonObject{{"enabled",true},{"protocolEnabled",true}},
        QJsonObject{{"enabled",false},{"protocolEnabled","true"}},QJsonObject{{"enabled",false},{"protocolEnabled",false},{"unknown",false}}}){
        auto result=load(invalid);QVERIFY(!result.ok());QVERIFY(!result.config.controlEnabled);QVERIFY(!result.config.protocolControlEnabled);
    }
}

void TestAppConfig::protocolControlExtensionsFailClosed(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    const AppConfig initial;
    QVERIFY(!initial.controlEnabled);QVERIFY(!initial.protocolControlEnabled);
    QVERIFY(!initial.automaticProtocolControlEnabled);QVERIFY(!initial.protocolControlReleaseEnabled);
    auto baseline=loadAppConfig(writeConfigFile(dir,R"({"schemaVersion":1})"));QVERIFY(baseline.ok());
    QVERIFY(!baseline.config.automaticProtocolControlEnabled);QVERIFY(!baseline.config.protocolControlReleaseEnabled);
    const QJsonObject base{{"schemaVersion",1},
        {"identity",QJsonObject{{"enabled",true},{"allowedOrigins",QJsonArray{"https://scada.example.com"}},
            {"mysql",QJsonObject{{"host","127.0.0.1"},{"port",3306},{"databaseName","powercommscada"},{"username","scada"},{"passwordSecretRef","env:MYSQL_PASSWORD"}}},
            {"passwordPepperSecretRefs",QJsonObject{{"identity.password.pepper.v1","env:IAM_PEPPER"}}}}},
        {"forwardIngress",QJsonObject{{"enabled",true},{"listenAddress","127.0.0.1"},{"port",9443},
            {"serverCertificatePath","server.crt"},{"serverPrivateKeyPath","server.key"},{"caCertificatePath","ca.crt"},
            {"registrations",QJsonArray{QJsonObject{{"certificateSha256",QString(64,'a')},{"nodeId","node-1"},{"machineIdentityId","machine-1"},{"projectIds",QJsonArray{"project-a"}}}}}}}};
    auto load=[&](const QJsonObject &control){auto root=base;root["control"]=control;return loadAppConfig(writeConfigFile(dir,QJsonDocument(root).toJson()));};
    const auto old=load({{"enabled",true},{"protocolEnabled",true}});QVERIFY2(old.ok(),qPrintable(old.errors.join(u'\n')));
    QVERIFY(!old.config.automaticProtocolControlEnabled);QVERIFY(!old.config.protocolControlReleaseEnabled);
    QVERIFY(!old.config.typedProtocolControlEnabled);QVERIFY(!old.config.managedDirectEnabled);
    const auto typed=load({{"enabled",true},{"protocolEnabled",true},{"typedProtocolEnabled",true}});
    QVERIFY2(typed.ok(),qPrintable(typed.errors.join(u'\n')));QVERIFY(typed.config.typedProtocolControlEnabled);
    const auto direct=load({{"enabled",true},{"protocolEnabled",true},{"managedDirectEnabled",true}});
    QVERIFY(direct.ok());QVERIFY(direct.config.managedDirectEnabled);QVERIFY(!direct.config.typedProtocolControlEnabled);
    for(bool automatic:{false,true})for(bool release:{false,true}){
        const auto result=load({{"enabled",true},{"protocolEnabled",true},{"automaticProtocolEnabled",automatic},{"protocolReleaseEnabled",release}});
        QVERIFY2(result.ok(),qPrintable(result.errors.join(u'\n')));QCOMPARE(result.config.automaticProtocolControlEnabled,automatic);QCOMPARE(result.config.protocolControlReleaseEnabled,release);
    }
    for(const auto &key:{QStringLiteral("automaticProtocolEnabled"),QStringLiteral("protocolReleaseEnabled"),QStringLiteral("typedProtocolEnabled"),QStringLiteral("managedDirectEnabled")}){
        for(const auto &parents:{QJsonObject{{"enabled",false},{"protocolEnabled",false}},QJsonObject{{"enabled",true},{"protocolEnabled",false}},QJsonObject{{"enabled",false},{"protocolEnabled",true}}}){
            auto invalid=parents;invalid[key]=true;const auto result=load(invalid);QVERIFY(!result.ok());
            QVERIFY(!result.config.controlEnabled);QVERIFY(!result.config.protocolControlEnabled);QVERIFY(!result.config.automaticProtocolControlEnabled);QVERIFY(!result.config.protocolControlReleaseEnabled);
        }
        for(const auto &value:QVector<QJsonValue>{QJsonValue("true"),QJsonValue(1),QJsonValue(QJsonValue::Null),QJsonValue(QJsonArray{}),QJsonValue(QJsonObject{})}){
            QJsonObject invalid{{"enabled",true},{"protocolEnabled",true}};invalid[key]=value;const auto result=load(invalid);QVERIFY(!result.ok());
            QVERIFY(!result.config.controlEnabled);QVERIFY(!result.config.protocolControlEnabled);QVERIFY(!result.config.automaticProtocolControlEnabled);QVERIFY(!result.config.protocolControlReleaseEnabled);
        }
    }
    auto extra=QJsonObject{{"enabled",true},{"protocolEnabled",true},{"automaticProtocolEnabled",true},{"protocolReleaseEnabled",true},{"releaseApproved",true}};
    const auto unknown=load(extra);QVERIFY(!unknown.ok());QVERIFY(!unknown.config.automaticProtocolControlEnabled);QVERIFY(!unknown.config.protocolControlReleaseEnabled);
}

QTEST_APPLESS_MAIN(TestAppConfig)

#include "test_appconfig.moc"
