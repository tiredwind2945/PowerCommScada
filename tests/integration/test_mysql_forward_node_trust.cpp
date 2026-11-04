#include "powercommscada/app/ForwardNodeTrustRuntime.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QProcess>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSslSocket>
#include <QSslKey>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

using namespace powercommscada;
using namespace persistence::mysql;
namespace {
QByteArray frame(QByteArray bytes) {
    QByteArray prefix(4,Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(bytes.size()),reinterpret_cast<uchar *>(prefix.data()));return prefix+bytes;
}
bool certificate(const QString &dir,const QString &name) {
    QProcess p;p.setWorkingDirectory(dir);
    p.start("openssl",{"req","-x509","-newkey","rsa:2048","-nodes","-days","1","-keyout",name+".key",
        "-out",name+".crt","-subj","/CN="+name,"-addext","subjectAltName=DNS:localhost"});
    return p.waitForFinished(10000)&&p.exitCode()==0;
}
}
class Test : public QObject {
    Q_OBJECT
private slots:
    void sqlAuthorityRevokesLiveIngress() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_forward_node_trust_")
            ||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Requires disposable MySQL");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
        config.databaseName=database;config.username="root";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);
        MySqlMigrationOptions options;options.connection=config;options.actor="node-trust-test";options.backupConfirmed=true;
        const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY(migrated);
        auto db=QSqlDatabase::addDatabase("QMYSQL","node-trust-fixture");
        db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
        {
        QSqlQuery q(db);
        QVERIFY(q.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('project-a','trust','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_users VALUES('trust-admin','trust-admin','trust-admin','trust-admin',1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QTemporaryDir certs;QVERIFY(certs.isValid());QVERIFY(certificate(certs.path(),"localhost"));QVERIFY(certificate(certs.path(),"client"));
        const auto clientCert=QSslCertificate::fromPath(certs.filePath("client.crt")).first();
        const auto serverCert=QSslCertificate::fromPath(certs.filePath("localhost.crt")).first();
        const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
        app::AppConfig::ForwardIngressSettings settings;
        settings.enabled=true;settings.port=0;settings.nodeTrustMode="database_v1";
        settings.serverCertificatePath=certs.filePath("localhost.crt");settings.serverPrivateKeyPath=certs.filePath("localhost.key");
        settings.caCertificatePath=certs.filePath("client.crt");settings.registrations={{fingerprint,"node-1","machine-1",{"project-a"}}};
        auto lease=std::make_shared<identity::AuthorizationLeaseProof>();lease->beginEpoch();QVERIFY(lease->renew());
        QTimer renewal;renewal.setInterval(200);connect(&renewal,&QTimer::timeout,this,[lease]{lease->renew();});renewal.start();
        app::AppConfig::IdentitySettings identitySettings;identitySettings.enabled=true;
        identitySettings.mysql.host=config.host;identitySettings.mysql.port=config.port;identitySettings.mysql.databaseName=database;
        identitySettings.mysql.username="root";identitySettings.mysql.allowEmptyPassword=true;
        auto runtime=app::createMySqlForwardNodeTrustRuntime(identitySettings,std::make_shared<app::EnvironmentSecretProvider>(),settings.registrations,lease);
        QVERIFY(runtime);QVERIFY(runtime->start());
        const auto allowed=[&] {return runtime->guard(u"node-1")([]{});};QVERIFY(!allowed());
        app::ForwardIngress ingress;QString error;
        QVERIFY(!ingress.start(settings,{},&error)); // No fallback to config-only trust.
        QVERIFY(ingress.setNodeTrustGuardFactory([runtime](QStringView node){return runtime->guard(node);}));
        QVERIFY2(ingress.start(settings,{},&error),qPrintable(error));
        QFile keyFile(certs.filePath("client.key"));QVERIFY(keyFile.open(QIODevice::ReadOnly));
        auto tls=QSslConfiguration::defaultConfiguration();tls.setProtocol(QSsl::TlsV1_3OrLater);
        tls.setLocalCertificate(clientCert);tls.setPrivateKey(QSslKey(keyFile.readAll(),QSsl::Rsa));tls.setCaCertificates({serverCert});tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
        const auto greeting=frame(QJsonDocument(QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ForwardHello"},
            {"nodeId","node-1"},{"instanceId","instance-1"},{"machineIdentityId","machine-1"},{"mode","managed"},
            {"appliedConfigRevision",QJsonValue::Null},{"capabilities",QJsonArray{"configFirstApply","configStateQuery","pointSnapshotCursor","pointUpdateBatch"}},
            {"maxBatchBytes",4096},{"supportedValueKinds",QJsonArray{"doublePoint","int64"}},{"sourceProtocols",QJsonArray{"iec104"}}}).toJson(QJsonDocument::Compact));
        const auto connectClient=[&](QSslSocket &client){client.setSslConfiguration(tls);client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");};
        QSslSocket rejected;connectClient(rejected);QTRY_VERIFY(rejected.isEncrypted());rejected.write(greeting);
        QTRY_COMPARE(rejected.state(),QAbstractSocket::UnconnectedState);QVERIFY(!ingress.activeSession(u"node-1"));
        auto repository=MySqlForwardNodeTrustRepository::connect(config,{});QVERIFY(repository);
        identity::ForwardNodeTrustService service(*repository.value(),[runtime]{return runtime->authorizationMutation();},[]{return true;});
        identity::ForwardNodeMutation m;m.actorId="trust-admin";m.desired.nodeId="node-1";m.desired.machineIdentityId="machine-1";
        m.desired.certificateSha256=QString::fromLatin1(fingerprint);m.desired.grants={{"project-a",true,0}};
        auto created=service.replace(m);QVERIFY(created);
        m.expectedRowVersion=created.value().rowVersion;m.desired.enabled=m.desired.managed=true;
        auto enabled=service.replace(m);QVERIFY(enabled);QTRY_VERIFY(allowed());auto old=runtime->guard(u"node-1");
        QSslSocket client;connectClient(client);QTRY_VERIFY(client.isEncrypted());client.write(greeting);
        QTRY_VERIFY(ingress.activeSession(u"node-1"));QTRY_VERIFY(client.bytesAvailable()>0);client.readAll();
        auto session=ingress.activeSession(u"node-1");const auto epoch=session->welcome()->sessionEpoch;
        m.expectedRowVersion=enabled.value().rowVersion;m.desired.enabled=false;
        auto disabled=service.replace(m);QVERIFY(disabled);QVERIFY(!old([]{}));
        integration::forward_::ConfigStateQuery query{"trust-query","project-a","node-1","instance-1",epoch};
        QVERIFY(!session->queryConfigState(query));
        QCOMPARE(session->closeReason(),integration::forward_::ForwardSessionCloseReason::CenterRevoked);
        QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(client.readAll().size(),qsizetype(0));
        m.expectedRowVersion=disabled.value().rowVersion;m.desired.enabled=true;
        enabled=service.replace(m);QVERIFY(enabled);QTRY_VERIFY(allowed());QVERIFY(!old([]{}));
        QSslSocket idle;connectClient(idle);QTRY_VERIFY(idle.isEncrypted());idle.write(greeting);QTRY_VERIFY(ingress.activeSession(u"node-1"));
        // Simulate a change by an external repository owner. Polling observes
        // it without any new inbound frame or application mutation callback.
        QVERIFY(db.transaction());
        QVERIFY(q.exec("UPDATE forward_node_project_grants SET enabled=0,row_version=row_version+1 WHERE node_id='node-1'"));
        QVERIFY(q.exec("UPDATE forward_node_credentials SET authz_version=authz_version+1,row_version=row_version+1 WHERE node_id='node-1'"));
        QVERIFY(db.commit());QTRY_COMPARE(idle.state(),QAbstractSocket::UnconnectedState);QVERIFY(!allowed());
        QVERIFY(q.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE action='forward_node_trust_replace' AND subject_id='node-1'")&&q.next());
        QCOMPARE(q.value(0).toInt(),4);
        runtime->stop();ingress.stop();
        }
        db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase("node-trust-fixture");
    }
};
QTEST_GUILESS_MAIN(Test)
#include "test_mysql_forward_node_trust.moc"
