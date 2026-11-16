#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/SystemInfoHttpApi.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>
using namespace powercommscada;
namespace {
class Secrets final:public app::ISecretProvider {
public:app::SecretResolution resolve(QStringView ref)const override{return {app::SecretResolveError::None,app::SecretValue(ref==u"test:password"?QByteArray("System-Information-Review!2026"):QByteArray(32,'p')),{}};}
};
transport::HttpResponse finish(QFuture<transport::HttpResponse> f){f.waitForFinished();return f.result();}
}
class MySqlSystemInfoTest:public QObject {
Q_OBJECT
private slots:
void migrationPermissionsAndRevocation(){
    using namespace persistence::mysql;
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_system_info_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT");config.databaseName=database;config.username="root";
    auto catalog=loadMySqlMigrations();QVERIFY(catalog);auto old=catalog.value();while(!old.isEmpty()&&old.last().logicalVersion>57)old.removeLast();QCOMPARE(old.last().logicalVersion,quint64(57));
    MySqlMigrationOptions options;options.connection=config;options.actor="system-info-test";options.backupConfirmed=true;
    auto migrated=MySqlMigrationRunner::apply(options,{},old);QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.bootstrapDefaultAdministrator=true;settings.bootstrapInitialPasswordSecretRef="test:password";
    settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=database;settings.mysql.username="root";settings.mysql.allowEmptyPassword=true;settings.passwordPepperSecretRefs.insert("identity.password.pepper.v1","test:pepper");
    auto worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QString error;QVERIFY2(worker&&worker->start(&error),qPrintable(error));QVERIFY(worker->stop());worker.reset();
    auto sql=QSqlDatabase::addDatabase("QMYSQL","system-info-test");sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));
    auto exec=[&](const QString &statement){QSqlQuery query(sql);return query.exec(statement);};
    // Simulate an installed schema57 administrator and an ordinary role before
    // the upgrade. Only the complete built-in administrator gains the action.
    QVERIFY(exec("DELETE FROM iam_role_permissions WHERE permission_key='system.info.read'"));
    QVERIFY(exec("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES('ordinary','普通角色',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    QVERIFY(exec("INSERT INTO iam_role_permissions VALUES('ordinary','workspace.diagnostics.enter',UTC_TIMESTAMP(6))"));
    migrated=MySqlMigrationRunner::apply(options,{},catalog.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));QCOMPARE(migrated.value().versionAfter,quint64(61));
    QSqlQuery check(sql);QVERIFY(check.exec("SELECT role_id FROM iam_role_permissions WHERE permission_key='system.info.read'"));QVERIFY(check.next());QCOMPARE(check.value(0).toString(),QString("builtin-administrator"));QVERIFY(!check.next());
    worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QVERIFY2(worker&&worker->start(&error),qPrintable(error));
    auto login=worker->submit(identity::AuthenticationRequest{"admin","System-Information-Review!2026","loopback",{}, {}});login.result.waitForFinished();QVERIFY(login.result.result().succeeded());
    const auto token=login.result.result().success->issuedSession.rawToken;
    app::SystemInfoService sampler("/tmp","/tmp");app::SystemInfoHttpApi api(*worker,sampler);
    transport::HttpRequest request;request.method="GET";request.path="/api/v1/system/info";request.headers["cookie"]=QString::fromLatin1(app::session_http::kSessionCookieName)+'='+token;
    QCOMPARE(finish(api.read(request,false)).status,200);
    QVERIFY(exec("DELETE FROM iam_role_permissions WHERE role_id='builtin-administrator' AND permission_key='system.info.read'"));
    QCOMPARE(finish(api.read(request,false)).status,403);
    QVERIFY(exec("INSERT INTO iam_role_permissions VALUES('builtin-administrator','system.info.read',UTC_TIMESTAMP(6))"));
    QCOMPARE(finish(api.read(request,true)).status,200);
    QVERIFY(exec("UPDATE iam_sessions SET revoked_at=UTC_TIMESTAMP(6),revoke_reason='system-info-test' WHERE user_id='builtin-admin'"));
    QCOMPARE(finish(api.read(request,false)).status,401);QVERIFY(worker->stop());worker.reset();
    sql.close();sql={};QSqlDatabase::removeDatabase("system-info-test");
}
};
QTEST_GUILESS_MAIN(MySqlSystemInfoTest)
#include "test_mysql_system_info.moc"
