#include <algorithm>
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/AuditArchiveHttpApi.h"
#include "powercommscada/app/ProtocolEventAudit.h"
#include "../support/ProtocolEventFixture.h"
#include <QTemporaryDir>
#include <QFile>
#include <QCryptographicHash>
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/IdentityAdministrationHttpApi.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>
#include <QUuid>
using namespace powercommscada;
namespace {
class Secrets final:public app::ISecretProvider {
public:app::SecretResolution resolve(QStringView ref) const override {return {app::SecretResolveError::None,app::SecretValue(ref==u"env:IDENTITY_TEST_BOOTSTRAP"?QByteArray("Bootstrap-Identity-Password!2026"):QByteArray(32,'p')),{}};}
};
transport::HttpResponse finish(QFuture<transport::HttpResponse> result){result.waitForFinished();return result.result();}
QJsonObject json(const transport::HttpResponse &r){return QJsonDocument::fromJson(r.body).object();}
QString valueAt(const QJsonObject &r,const char *section,const char *key){return r[QLatin1String(section)].toArray().first().toObject()[QLatin1String(key)].toString();}
}
class MySqlIdentityAdministrationTest:public QObject {
    Q_OBJECT
private slots:void managementRevocationIsolationAndAuditFailure();
    void unifiedInstanceAuditPermissionsAndRevocation();
    void protocolEventPersistenceAssociationAndRevocation();
    void archivedOriginalReadAuthorizationAndRevocation();
};

void MySqlIdentityAdministrationTest::protocolEventPersistenceAssociationAndRevocation(){
    using namespace persistence::mysql;using namespace identity::audit;namespace P=PowerComm::ForwardWire::ProtocolEvents;
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_identity_admin_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="protocol-event-test";options.backupConfirmed=true;QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.bootstrapDefaultAdministrator=true;settings.bootstrapInitialPasswordSecretRef="env:IDENTITY_TEST_BOOTSTRAP";settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=database;settings.mysql.username="root";settings.mysql.allowEmptyPassword=true;settings.passwordPepperSecretRefs.insert("identity.password.pepper.v1","test:pepper");
    auto worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QString error;QVERIFY(worker&&worker->start(&error));auto login=worker->submit(identity::AuthenticationRequest{"admin","Bootstrap-Identity-Password!2026","loopback",{}, {}});login.result.waitForFinished();QVERIFY(login.result.result().succeeded());const auto token=login.result.result().success->issuedSession.rawToken;
    auto persist=app::createProtocolEventPersister(app::createMySqlReliableAuditSinkFactory(settings,std::make_shared<Secrets>()));
    auto a=protocolEventFixture("default-project"),b=protocolEventFixture("default-project","node-1",2);b["phase"]="running";const auto batch=protocolBatchFixture({a,b});QVERIFY(persist(batch));QVERIFY(persist(batch));
    auto conflicting=a;conflicting["phase"]="error";QVERIFY(!persist(protocolBatchFixture({conflicting})));
    auto db=QSqlDatabase::addDatabase("QMYSQL","protocol-evidence-proof");db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
    auto execute=[&](const QString &sql){QSqlQuery q(db);return q.exec(sql);};
    QVERIFY(execute("CREATE TRIGGER reject_protocol_log BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='protocol-test-reject'"));
    auto c=protocolEventFixture("default-project","node-1",3);QVERIFY(!persist(protocolBatchFixture({c})));QVERIFY(execute("DROP TRIGGER reject_protocol_log"));QVERIFY(persist(protocolBatchFixture({c})));
    app::IdentityAdministrationHttpApi api(*worker,{});auto request=[&]{transport::HttpRequest r;r.method="GET";r.path="/api/v1/iam/administration";r.headers={{"cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+token}};r.query="schemaVersion=1&projectId=default-project&section=audit&moduleId=integration.forward.protocol&sourceId="+a["incidentId"].toString()+"&configRevision=revision-3&subjectId=channel-1";return r;};
    const auto response=finish(api.read(request()));QCOMPARE(response.status,200);const auto rows=json(response)["audit"].toArray();QCOMPARE(rows.size(),3);QSet<QString> ids;
    for(const auto &v:rows){const auto r=v.toObject();QCOMPARE(r["details"].toObject()["sampledNanos"],QJsonValue(999999999));QCOMPARE(r["context"].toObject()["sourceId"],a["incidentId"]);ids.insert(r["stableId"].toString());}QCOMPARE(ids.size(),3);
    auto wrong=request();wrong.query.replace("revision-3","other-revision");QCOMPARE(json(finish(api.read(wrong)))["audit"].toArray().size(),0);
    auto logout=worker->submit(identity::LogoutRequest{token,{}, {}});logout.result.waitForFinished();QCOMPARE(finish(api.read(request())).status,401);
    db.close();db={};QSqlDatabase::removeDatabase("protocol-evidence-proof");worker->stop();
}

void MySqlIdentityAdministrationTest::archivedOriginalReadAuthorizationAndRevocation(){
    using namespace persistence::mysql;using namespace identity::audit;
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_identity_admin_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="archive-read-test";options.backupConfirmed=true;
    auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY(migrated);
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.bootstrapDefaultAdministrator=true;settings.bootstrapInitialPasswordSecretRef="env:IDENTITY_TEST_BOOTSTRAP";
    settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=database;settings.mysql.username="root";settings.mysql.allowEmptyPassword=true;settings.passwordPepperSecretRefs.insert("identity.password.pepper.v1","test:pepper");
    auto worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QVERIFY(worker);QString error;QVERIFY2(worker->start(&error),qPrintable(error));
    auto login=[&](const QString &name,const QString &password){auto s=worker->submit(identity::AuthenticationRequest{name,password,"loopback",{}, {}});s.result.waitForFinished();return s.result.result();};
    auto admin=login("admin","Bootstrap-Identity-Password!2026");QVERIFY(admin.succeeded());const auto adminToken=admin.success->issuedSession.rawToken;QString token=adminToken;
    app::IdentityAdministrationHttpApi iam(*worker,{},true);
    auto request=[&](bool write=false){transport::HttpRequest r;r.method=write?"POST":"GET";r.path="/api/v1/iam/administration";r.headers={{"cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+token},{"origin","http://127.0.0.1:8080"},{"content-type","application/json"},{"x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(token.toLatin1()))}};return r;};
    // The mutation API needs its normal trusted origin policy.
    app::IdentityAdministrationHttpApi administration(*worker,{{"http://127.0.0.1:8080"}},true);
    auto save=[&](QJsonObject body){auto r=request(true);body["schemaVersion"]=1;body["projectId"]="default-project";r.body=QJsonDocument(body).toJson();return finish(administration.mutate(r));};
    auto journal=MySqlAuditRepository::connect(config,{});QVERIFY(journal);AuditRetentionArchive a;a.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);a.targetSha256=MySqlAuditRepository::targetDigest(config);a.capturedAtUtc=QDateTime::currentDateTimeUtc();a.policy={true,{{"operation",1},{"event",1},{"security",1},{"performance",1},{"network",1},{"system",1}},1000,0};
    for(const auto &id:{QString("archive-original-project"),QString("archive-original-instance")}){
        AuditEvent e;e.projectId=id.endsWith("project")?"default-project":"";e.actorId="system";e.moduleId="integration.forward.network";e.action="network.channel.window";e.subjectType="channel";e.subjectId="channel";e.outcome="success";e.occurredAtUtc=a.capturedAtUtc.addDays(-10);e.details={{"sampledSeconds","-9223372036854775808"},{"sampledNanos",999999999},{"receivedBytes","18446744073709551615"},{"currentDisplayName",QString::fromUtf8("归档中文原文")}};
        PreparedAuditEvent p;QVERIFY(AuditWriter::prepare(e,&p,nullptr,id));auto appended=journal.value()->appendPrepared(p);QVERIFY(appended);a.records.push_back({appended.value(),p,false});
    }a.scannedThrough=a.records.last().sequence;
    const auto bytes=AuditRetention::encode(a);QVERIFY(!bytes.isEmpty());const auto pin=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
    QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(QFile::setPermissions(directory.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
    auto write=[&](const QString &name,const QByteArray &data){QFile file(directory.filePath(name));if(!file.open(QIODevice::WriteOnly|QIODevice::Truncate))return false;file.write(data);file.close();return file.setPermissions(QFile::ReadOwner|QFile::WriteOwner);};QVERIFY(write("a.json",bytes));
    const auto manifest=QJsonDocument(QJsonObject{{"schemaVersion",1},{"recordType","auditRetentionSet"},{"targetSha256",QString::fromLatin1(a.targetSha256)},{"archives",QJsonArray{QJsonObject{{"archiveFile","a.json"},{"archiveSha256",QString::fromLatin1(pin)}}}}}).toJson(QJsonDocument::Compact);QVERIFY(write("set.json",manifest));
    if(const auto exported=qEnvironmentVariable("POWERCOMM_TEST_ARCHIVE_EXPORT");!exported.isEmpty()){
        QVERIFY(QFile::copy(directory.filePath("a.json"),exported+"/a.json"));QVERIFY(QFile::copy(directory.filePath("set.json"),exported+"/set.json"));
    }
    const auto reader=app::createAuditArchiveReader({directory.filePath("set.json"),QCryptographicHash::hash(manifest,QCryptographicHash::Sha256).toHex()},a.targetSha256);
    auto retired=journal.value()->retireArchived(a,pin,"maintenance");QVERIFY(retired);QCOMPARE(retired.value(),2);
    auto receipt=[&](QString scope,QString original){auto r=request();r.query="schemaVersion=1&projectId=default-project&section=audit&auditScope="+scope+"&action=audit.retention.record&subjectId="+original;const auto response=finish(iam.read(r));return json(response)["audit"].toArray().first().toObject()["auditId"].toString();};
    const auto projectReceipt=receipt("project","archive-original-project"),instanceReceipt=receipt("instance","archive-original-instance");QVERIFY(!projectReceipt.isEmpty());QVERIFY(!instanceReceipt.isEmpty());
    app::AuditArchiveHttpApi api(*worker,reader);
    auto read=[&](app::AuditArchiveHttpApi &target,QString id,QString scope="project"){auto r=request();r.path="/api/v1/iam/audit-archive";r.query="schemaVersion=1&projectId=default-project&auditScope="+scope+"&receiptAuditId="+id;return finish(target.read(r));};
    const auto original=read(api,projectReceipt);QCOMPARE(original.status,200);const auto row=json(original)["original"].toObject();QCOMPARE(row["sequence"].toString(),QString::number(a.records[0].sequence));QCOMPARE(row["payloadSha256"].toString().toLatin1(),a.records[0].record.payloadSha256);QCOMPARE(row["event"].toObject()["details"].toObject()["sampledNanos"].toInt(),999999999);
    QCOMPARE(read(api,instanceReceipt,"instance").status,200);QCOMPARE(read(api,instanceReceipt).status,404);
    app::AuditArchiveHttpApi mismatched(*worker,[&](const auto &r,const auto &cancelled){auto result=reader(r,cancelled);if(result.evidence)++result.evidence->original.sequence;return result;});
    QCOMPARE(read(mismatched,projectReceipt).status,503);mismatched.stop();
    // Real permissions: audit.read alone cannot read an instance receipt.
    const QString password="Archive-Reader-Password!2026";QCOMPARE(save({{"operation","createUser"},{"password",password},{"user",QJsonObject{{"userId","archive-reader"},{"username","archivereader"},{"displayName","归档读取"},{"enabled",true}}}}).status,200);
    QJsonObject role{{"roleId","archive-role"},{"name","归档只读"},{"enabled",true},{"permissions",QJsonArray{"workspace.diagnostics.enter","audit.read"}},{"delegablePermissions",QJsonArray{}}};QCOMPARE(save({{"operation","createRole"},{"role",role}}).status,200);
    QJsonObject binding{{"bindingId","archive-binding"},{"subjectType","human_user"},{"subjectId","archive-reader"},{"roleId","archive-role"},{"scopeType","project"},{"scopeId","default-project"},{"validFrom",""},{"validUntil",""},{"enabled",true}};QCOMPARE(save({{"operation","createBinding"},{"binding",binding}}).status,200);
    auto loggedIn=login("archivereader",password);QVERIFY(loggedIn.succeeded());token=loggedIn.success->issuedSession.rawToken;QCOMPARE(read(api,projectReceipt).status,200);QCOMPARE(read(api,instanceReceipt,"instance").status,403);
    // Revoke a real session between preparation and completion, after valid file I/O.
    app::AuditArchiveHttpApi revoked(*worker,[&](const auto &r,const auto &cancelled){auto result=reader(r,cancelled);auto logout=worker->submit(identity::LogoutRequest{token,{},{}});logout.result.waitForFinished();return result;});QCOMPARE(read(revoked,projectReceipt).status,401);revoked.stop();token=adminToken;
    QVERIFY(write("a.json",bytes+'\n'));QCOMPARE(read(api,projectReceipt).status,503);QVERIFY(write("a.json",bytes));
    // An actual SQL trigger rejects only archive access-audit writes. Original must not escape.
    const auto name="archive-access-trigger-"+QUuid::createUuid().toString();{
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());QSqlQuery sql(db);
        QVERIFY(sql.exec("CREATE TRIGGER reject_archive_access BEFORE INSERT ON iam_administration_audit FOR EACH ROW BEGIN IF NEW.action='audit.archive.read' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test refusal'; END IF; END"));QCOMPARE(read(api,projectReceipt).status,503);QVERIFY(sql.exec("DROP TRIGGER reject_archive_access"));db.close();
    }QSqlDatabase::removeDatabase(name);QCOMPARE(read(api,projectReceipt).status,200);
    auto records=journal.value()->readPage({{},0,0,1000});QVERIFY(records);int access=0;for(const auto &r:records.value().records)if(r.record.event.action==u"audit.archive.read"){++access;QVERIFY(!r.record.event.details.contains("manifestFile"));}QVERIFY(access>=5);
    api.stop();QVERIFY(worker->stop());
}
void MySqlIdentityAdministrationTest::unifiedInstanceAuditPermissionsAndRevocation(){
    using namespace persistence::mysql;
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_identity_admin_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("Disposable identity administration MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="audit-scope-test";options.backupConfirmed=true;
    auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.bootstrapDefaultAdministrator=true;
    settings.bootstrapInitialPasswordSecretRef="env:IDENTITY_TEST_BOOTSTRAP";settings.mysql.host=config.host;settings.mysql.port=config.port;
    settings.mysql.databaseName=database;settings.mysql.username="root";settings.mysql.allowEmptyPassword=true;
    settings.passwordPepperSecretRefs.insert("identity.password.pepper.v1","test:pepper");
    auto worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QVERIFY(worker);QString error;QVERIFY2(worker->start(&error),qPrintable(error));
    auto login=[&](const QString &name,const QString &password){auto submitted=worker->submit(identity::AuthenticationRequest{name,password,"loopback",{}, {}});submitted.result.waitForFinished();return submitted.result.result();};
    auto administrator=login("admin","Bootstrap-Identity-Password!2026");QVERIFY(administrator.succeeded());
    const auto adminToken=administrator.success->issuedSession.rawToken;QString token=adminToken;
    app::IdentityAdministrationHttpApi api(*worker,{{"http://127.0.0.1:8080"}});
    auto request=[&](bool write=false){transport::HttpRequest r;r.method=write?"POST":"GET";r.path="/api/v1/iam/administration";
        r.headers={{"cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+token},{"origin","http://127.0.0.1:8080"},{"content-type","application/json"},{"x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(token.toLatin1()))}};return r;};
    auto read=[&](const QString &suffix){auto r=request();r.query="schemaVersion=1&projectId=default-project&section=audit"+suffix;return finish(api.read(r));};
    auto save=[&](QJsonObject body){auto r=request(true);body["schemaVersion"]=1;body["projectId"]="default-project";r.body=QJsonDocument(body).toJson();return finish(api.mutate(r));};
    auto journal=MySqlAuditRepository::connect(config,{});QVERIFY(journal);
    identity::audit::AuditEvent event;event.actorId="anonymous";event.moduleId="security.authentication";
    event.action="identity.login.rejected";event.subjectType="session";event.subjectId="login";event.outcome="denied";
    event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context.requestId="instance-security-request";
    event.context.reasonCode="AUTH_ORIGIN_REJECTED";event.details={{"requestRoute","/api/v1/auth/login"},{"requestMethod","POST"}};
    QVERIFY(journal.value()->append(event));
    auto instance=read("&auditScope=instance&requestId=instance-security-request");QVERIFY2(instance.status==200,instance.body.constData());
    auto rows=json(instance)["audit"].toArray();QCOMPARE(rows.size(),1);QVERIFY(rows.first().toObject()["projectId"].toString().isEmpty());
    auto business=read("&requestId=instance-security-request");QCOMPARE(business.status,200);QVERIFY(json(business)["audit"].toArray().isEmpty());
    QCOMPARE(read("&auditScope=instance&export=true").status,200);
    QVector<identity::audit::AuditEvent> categoryRows;
    for(const auto &pair:QVector<QPair<QString,QString>>{{"identity.login.rejected","denied"},{"forward.connection.observed","success"},
        {"alarm.state.transition","success"},{"alarm.ack","success"},{"task.queue.rejected","failed"},{"performance.http.slow","failed"},
        {"future.unknown.action","success"},{"audit.journal","success"},{"iam.role.update","failed"},
        {"network.channel.window","success"},{"network.channel.window.warning","success"},{"network.observation.gap","success"}}){
        auto candidate=event;candidate.action=pair.first;candidate.outcome=pair.second;candidate.context.requestId="category-fixture";
        categoryRows.push_back(candidate);QVERIFY(journal.value()->append(candidate));
    }
    for(const auto &rule:identity::audit::auditCategoryRules())for(const auto &level:{"info","warning","error"}){
        QStringList expected;for(const auto &e:categoryRows)if(identity::audit::auditCategories(e.action).contains(rule.id)&&identity::audit::auditLevel(e.action,e.outcome)==QString::fromLatin1(level))expected.push_back(e.action);
        const auto suffix="&auditScope=instance&requestId=category-fixture&category="+rule.id+"&level="+level+"&limit=2";
        auto filtered=read(suffix);QVERIFY2(filtered.status==200,filtered.body.constData());QStringList actual;const auto through=json(filtered)["throughAuditId"].toString();
        for(;;){const auto body=json(filtered);for(const auto &v:body["audit"].toArray()){
            const auto row=v.toObject();QVERIFY(row["categories"].toArray().contains(rule.id));QCOMPARE(row["level"].toString(),QString::fromLatin1(level));actual.push_back(row["action"].toString());}
            const auto after=body["nextAfter"].toString();if(after.isEmpty())break;filtered=read(suffix+"&after="+after+"&throughAuditId="+through);QVERIFY(filtered.status==200);
        }
        std::sort(actual.begin(),actual.end());std::sort(expected.begin(),expected.end());QCOMPARE(actual,expected);
    }
    QCOMPARE(read("&auditScope=instance&category=performance&level=warning&export=true&requestId=category-fixture").status,200);
    const QString password="Audit-Reader-Password!2026";
    QCOMPARE(save({{"operation","createUser"},{"password",password},{"user",QJsonObject{{"userId","audit-reader"},{"username","auditreader"},{"displayName","审计读取验证"},{"enabled",true}}}}).status,200);
    QJsonArray permissions{"workspace.diagnostics.enter","audit.read","audit.export"};
    QJsonObject role{{"roleId","audit-scope-role"},{"name","审计范围验证"},{"enabled",true},{"permissions",permissions},{"delegablePermissions",QJsonArray{}}};
    QCOMPARE(save({{"operation","createRole"},{"role",role}}).status,200);
    QJsonObject binding{{"bindingId","audit-scope-binding"},{"subjectType","human_user"},{"subjectId","audit-reader"},{"roleId","audit-scope-role"},{"scopeType","project"},{"scopeId","default-project"},{"validFrom",""},{"validUntil",""},{"enabled",true}};
    QCOMPARE(save({{"operation","createBinding"},{"binding",binding}}).status,200);
    auto reader=login("auditreader",password);QVERIFY(reader.succeeded());token=reader.success->issuedSession.rawToken;
    QCOMPARE(read("").status,200);QCOMPARE(read("&auditScope=instance").status,403);
    QCOMPARE(read("&auditScope=instance&export=true").status,403);
    token=adminToken;permissions.append("audit.instance.read");role["permissions"]=permissions;
    QCOMPARE(save({{"operation","updateRole"},{"role",role},{"expectedRowVersion","1"}}).status,200);
    token=reader.success->issuedSession.rawToken;QCOMPARE(read("&auditScope=instance").status,401);
    reader=login("auditreader",password);QVERIFY(reader.succeeded());token=reader.success->issuedSession.rawToken;
    QCOMPARE(read("&auditScope=instance").status,200);QCOMPARE(read("&auditScope=instance&export=true").status,403);
    token=adminToken;permissions.append("audit.instance.export");role["permissions"]=permissions;
    QCOMPARE(save({{"operation","updateRole"},{"role",role},{"expectedRowVersion","2"}}).status,200);
    reader=login("auditreader",password);QVERIFY(reader.succeeded());token=reader.success->issuedSession.rawToken;
    QCOMPARE(read("&auditScope=instance&export=true").status,200);
    token=adminToken;permissions.removeAt(3);role["permissions"]=permissions;
    QCOMPARE(save({{"operation","updateRole"},{"role",role},{"expectedRowVersion","3"}}).status,200);
    reader=login("auditreader",password);QVERIFY(reader.succeeded());token=reader.success->issuedSession.rawToken;
    QCOMPARE(read("&auditScope=instance&export=true").status,403);QVERIFY(worker->stop(&error));
}
void MySqlIdentityAdministrationTest::managementRevocationIsolationAndAuditFailure(){
    using namespace persistence::mysql;
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_identity_admin_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable identity administration MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="identity-admin-test";options.backupConfirmed=true;
    auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));QCOMPARE(migrated.value().versionAfter,quint64(migrations.value().last().logicalVersion));QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.bootstrapDefaultAdministrator=true;settings.bootstrapInitialPasswordSecretRef="env:IDENTITY_TEST_BOOTSTRAP";settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=database;settings.mysql.username="root";settings.mysql.allowEmptyPassword=true;settings.passwordPepperSecretRefs.insert("identity.password.pepper.v1","test:pepper");
    auto worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QVERIFY(worker);QString error;QVERIFY2(worker->start(&error),qPrintable(error));
    app::AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("http://127.0.0.1:8080");app::AuthenticationHttpApi auth(*worker,policy);app::IdentityAdministrationHttpApi admin(*worker,policy);
    QString token;
    auto login=[&](QString username,QString password){
        auto submitted=worker->submit(identity::AuthenticationRequest{username,password,"loopback",{}, {}});submitted.result.waitForFinished();return submitted.result.result();
    };
    // Keep the shared installation credential unchanged across test cases.
    auto loginAdmin=[&]{return login("admin","Bootstrap-Identity-Password!2026");};
    auto administrator=loginAdmin();
    QVERIFY(administrator.succeeded());
    QVERIFY(!administrator.success->user.passwordChangeRequired);
    QVERIFY(!administrator.success->authorization.bindings.isEmpty());
    token=administrator.success->issuedSession.rawToken;
    auto req=[&](bool write=false){transport::HttpRequest r;r.method=write?"POST":"GET";r.path="/api/v1/iam/administration";r.headers.insert("cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+token);r.headers.insert("origin","http://127.0.0.1:8080");r.headers.insert("content-type","application/json");r.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(token.toLatin1())));return r;};
    auto read=[&](QString section,QString suffix=QString()){auto r=req();r.query="schemaVersion=1&projectId=default-project&section="+section+suffix;return finish(admin.read(r));};
    auto save=[&](QString operation,QString entity,QJsonObject data,QString expected=QString(),QString password=QString()){auto r=req(true);QJsonObject o{{"schemaVersion",1},{"projectId","default-project"},{"operation",operation},{entity,data}};if(!expected.isEmpty())o["expectedRowVersion"]=expected;if(!password.isEmpty())o["password"]=password;r.body=QJsonDocument(o).toJson();return finish(admin.mutate(r));};
    const QJsonObject newUser{{"userId","operator-1"},{"username","operator1"},{"displayName","运行值班员"},{"enabled",true}};
    auto created=save("createUser","user",newUser,{},"Temporary-password!1");QVERIFY2(created.status==200,created.body.constData());
    QCOMPARE(json(created)["users"].toArray().first().toObject().value("passwordChangeRequired"),QJsonValue(false));
    auto users=read("users");QCOMPARE(users.status,200);QVERIFY2(users.body.contains("operator-1"),users.body.constData());QVERIFY(!users.body.contains("derivedKey"));QVERIFY(!users.body.contains("Temporary-password"));
    auto duplicate=save("createUser","user",QJsonObject{{"userId","operator-2"},{"username","OPERATOR1"},{"displayName","重复"},{"enabled",true}},{},"Temporary-password!1");QCOMPARE(duplicate.status,409);
    auto changePassword=[&](const QString &rawToken,const QString &current,const QString &replacement) {
        auto change=worker->submit(identity::PasswordChangeRequest{rawToken,current,replacement,{}});
        change.result.waitForFinished();return change.result.result().outcome;
    };
    // The initial password is usable immediately. Changing it still requires permission.
    auto first=login("operator1","Temporary-password!1");QVERIFY(first.succeeded());
    QVERIFY(!first.success->user.passwordChangeRequired);
    QVERIFY(first.success->authorization.bindings.isEmpty());QVERIFY(first.success->workspaceAccess.availableWorkspaces.isEmpty());
    QCOMPARE(changePassword(first.success->issuedSession.rawToken,"Temporary-password!1","New-operator-password!2"),identity::PasswordChangeOutcome::Forbidden);
    QJsonObject role{{"roleId","operator-role"},{"name","运行只读"},{"permissions",QJsonArray{"workspace.ops.enter","point.read","identity.password.change_self"}},{"delegablePermissions",QJsonArray{"point.read"}},{"enabled",true}};
    auto roleCreated=save("createRole","role",role);QVERIFY2(roleCreated.status==200,roleCreated.body.constData());
    QJsonObject binding{{"bindingId","operator-binding"},{"subjectType","human_user"},{"subjectId","operator-1"},{"roleId","operator-role"},{"scopeType","project"},{"scopeId","default-project"},{"validFrom",""},{"validUntil",""},{"enabled",true}};
    auto granted=save("createBinding","binding",binding);QVERIFY2(granted.status==200,granted.body.constData());
    auto authorized=login("operator1","Temporary-password!1");QVERIFY(authorized.succeeded());
    QCOMPARE(changePassword(authorized.success->issuedSession.rawToken,"Temporary-password!1","New-operator-password!2"),identity::PasswordChangeOutcome::Success);
    auto expired=worker->submit(identity::CurrentSessionRequest{authorized.success->issuedSession.rawToken,{},false});expired.result.waitForFinished();QCOMPARE(expired.result.result().outcome,identity::CurrentSessionOutcome::InvalidSession);
    auto ordinary=login("operator1","New-operator-password!2");QVERIFY(ordinary.succeeded());QCOMPARE(ordinary.success->workspaceAccess.availableWorkspaces.size(),1);
    auto ordinaryToken=ordinary.success->issuedSession.rawToken;auto adminToken=token;token=ordinaryToken;QCOMPARE(read("roles").status,403);token=adminToken;
    const auto findObject=[](const QJsonObject &body,const char *section,const char *key,const QString &id) {
        for(const auto &value:body[QLatin1String(section)].toArray()) if(value.toObject()[QLatin1String(key)].toString()==id) return value.toObject();
        return QJsonObject{};
    };
    auto targetSave=[&](QString operation,QString userId,QString expected,QString password=QString(),QString sessionId=QString()) {
        auto request=req(true);QJsonObject body{{"schemaVersion",1},{"projectId","default-project"},{"operation",operation},{"targetUserId",userId},{"expectedRowVersion",expected}};
        if(!password.isEmpty()) body["password"]=password;
        if(!sessionId.isEmpty()) body["sessionId"]=sessionId;
        request.body=QJsonDocument(body).toJson();return finish(admin.mutate(request));
    };
    auto unassignedLogin=[&](const QString &username,const QString &password) {
        auto authenticated=login(username,password);
        return authenticated.succeeded() && !authenticated.success->user.passwordChangeRequired
            && authenticated.success->authorization.bindings.isEmpty()
            && authenticated.success->workspaceAccess.availableWorkspaces.isEmpty();
    };
    auto sessionValid=[&](const QString &rawToken) {
        auto current=worker->submit(identity::CurrentSessionRequest{rawToken,{},false});current.result.waitForFinished();return current.result.result().outcome==identity::CurrentSessionOutcome::Success;
    };
    // Names are metadata: neither account nor role renaming invalidates an existing session.
    auto operatorBefore=findObject(json(read("users")),"users","userId","operator-1");QVERIFY(!operatorBefore.isEmpty());
    auto renamedUser=newUser;renamedUser["displayName"]="运行值班员（改名）";
    auto renamed=save("updateUser","user",renamedUser,operatorBefore["rowVersion"].toString());QVERIFY2(renamed.status==200,renamed.body.constData());
    QCOMPARE(valueAt(json(renamed),"users","authzVersion"),operatorBefore["authzVersion"].toString());QVERIFY(sessionValid(ordinaryToken));
    role["name"]="运行只读（改名）";
    auto renamedRole=save("updateRole","role",role,valueAt(json(roleCreated),"roles","rowVersion"));QVERIFY2(renamedRole.status==200,renamedRole.body.constData());
    QCOMPARE(findObject(json(read("users")),"users","userId","operator-1")["authzVersion"].toString(),operatorBefore["authzVersion"].toString());QVERIFY(sessionValid(ordinaryToken));

    // Independent reset/revoke privileges cannot be replaced by legacy user.manage.
    QJsonObject maintenanceUser{{"userId","maintenance-1"},{"username","maintenance1"},{"displayName","维护会话测试"},{"enabled",true}};
    QVERIFY2(save("createUser","user",maintenanceUser,{},"Maintenance-Normal-Password!2026").status==200,"Maintenance account creation failed");
    QVERIFY(unassignedLogin("maintenance1","Maintenance-Normal-Password!2026"));
    QJsonObject maintenanceRole{{"roleId","maintenance-reader"},{"name","会话只读维护员"},{"permissions",QJsonArray{"workspace.engineering.enter","iam.user.read","iam.user.manage","iam.session.read","identity.password.change_self"}},{"delegablePermissions",QJsonArray{}},{"enabled",true}};
    auto maintenanceRoleCreated=save("createRole","role",maintenanceRole);QVERIFY2(maintenanceRoleCreated.status==200,maintenanceRoleCreated.body.constData());
    auto maintenanceBinding=binding;maintenanceBinding["bindingId"]="maintenance-binding";maintenanceBinding["subjectId"]="maintenance-1";maintenanceBinding["roleId"]="maintenance-reader";
    QCOMPARE(save("createBinding","binding",maintenanceBinding).status,200);
    auto maintenanceA=login("maintenance1","Maintenance-Normal-Password!2026");auto maintenanceB=login("maintenance1","Maintenance-Normal-Password!2026");QVERIFY(maintenanceA.succeeded());QVERIFY(maintenanceB.succeeded());
    token=maintenanceA.success->issuedSession.rawToken;
    auto maintenanceSessions=read("sessions","&userId=maintenance-1");QVERIFY2(maintenanceSessions.status==200,maintenanceSessions.body.constData());
    QJsonObject secondSession;bool currentMarked=false;
    for(const auto &value:json(maintenanceSessions)["sessions"].toArray()) {const auto record=value.toObject();if(record["currentSession"].toBool())currentMarked=true;if(record["sessionId"].toString()==maintenanceB.success->issuedSession.record.sessionId)secondSession=record;}
    QVERIFY(currentMarked);QVERIFY(!secondSession.isEmpty());QVERIFY(!maintenanceSessions.body.contains("tokenHash"));QVERIFY(!maintenanceSessions.body.contains(maintenanceB.success->issuedSession.rawToken.toUtf8()));
    QCOMPARE(targetSave("revokeSession","maintenance-1",secondSession["rowVersion"].toString(),{},secondSession["sessionId"].toString()).status,403);
    auto resetTarget=findObject(json(read("users")),"users","userId","operator-1");QVERIFY(!resetTarget.isEmpty());
    QCOMPARE(targetSave("resetPassword","operator-1",resetTarget["rowVersion"].toString(),"Temporary-Denied-Password!2026").status,403);
    auto maintenanceActions=json(read("capabilities"))["availableActions"].toArray();QVERIFY(maintenanceActions.contains("listUsers"));QVERIFY(maintenanceActions.contains("listSessions"));QVERIFY(maintenanceActions.contains("updateUser"));QVERIFY(!maintenanceActions.contains("resetPassword"));QVERIFY(!maintenanceActions.contains("revokeSession"));
    token=adminToken;
    maintenanceSessions=read("sessions","&userId=maintenance-1");QCOMPARE(maintenanceSessions.status,200);
    secondSession=findObject(json(maintenanceSessions),"sessions","sessionId",maintenanceB.success->issuedSession.record.sessionId);QVERIFY(!secondSession.isEmpty());
    auto revoked=targetSave("revokeSession","maintenance-1",secondSession["rowVersion"].toString(),{},secondSession["sessionId"].toString());QVERIFY2(revoked.status==200,revoked.body.constData());
    QVERIFY(!sessionValid(maintenanceB.success->issuedSession.rawToken));QVERIFY(sessionValid(maintenanceA.success->issuedSession.rawToken));
    auto maintenanceBefore=findObject(json(read("users")),"users","userId","maintenance-1");QVERIFY(!maintenanceBefore.isEmpty());
    QCOMPARE(targetSave("resetPassword","maintenance-1","1","Temporary-Reset-Password!2026").status,409);
    auto reset=targetSave("resetPassword","maintenance-1",maintenanceBefore["rowVersion"].toString(),"Temporary-Reset-Password!2026");QVERIFY2(reset.status==200,reset.body.constData());
    QCOMPARE(json(reset)["users"].toArray().first().toObject().value("passwordChangeRequired"),QJsonValue(false));
    QVERIFY(!sessionValid(maintenanceA.success->issuedSession.rawToken));QCOMPARE(login("maintenance1","Maintenance-Normal-Password!2026").outcome,identity::AuthenticationOutcome::InvalidCredentials);
    auto resetLogin=login("maintenance1","Temporary-Reset-Password!2026");QVERIFY(resetLogin.succeeded());
    QVERIFY(!resetLogin.success->user.passwordChangeRequired);
    QVERIFY(!resetLogin.success->authorization.bindings.isEmpty());
    QCOMPARE(changePassword(resetLogin.success->issuedSession.rawToken,"Temporary-Reset-Password!2026","Maintenance-Final-Password!2026"),identity::PasswordChangeOutcome::Success);
    QVERIFY(!sessionValid(resetLogin.success->issuedSession.rawToken));QVERIFY(login("maintenance1","Maintenance-Final-Password!2026").succeeded());
    const auto selfBefore=findObject(json(read("users")),"users","userId","builtin-admin");
    QCOMPARE(targetSave("resetPassword","builtin-admin",selfBefore["rowVersion"].toString(),"Temporary-Self-Password!2026").status,403);QVERIFY(sessionValid(adminToken));

    // An exact candidate lookup does not enumerate global accounts. Joining grants no role.
    QJsonObject externalUser{{"userId","external-1"},{"username","external1"},{"displayName","外工程账号"},{"enabled",true}};
    QCOMPARE(save("createUser","user",externalUser,{},"External-Normal-Password!2026").status,200);
    QVERIFY(unassignedLogin("external1","External-Normal-Password!2026"));
    auto membershipProjects=MySqlProjectRepository::connect(config,{});QVERIFY(membershipProjects);
    project::Project sourceProject;sourceProject.projectId="join-source-project";sourceProject.name="成员来源工程";QVERIFY(membershipProjects.value()->create(sourceProject));
    const auto membershipConnection=QUuid::createUuid().toString();{
        auto sql=QSqlDatabase::addDatabase("QMYSQL",membershipConnection);sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));QSqlQuery q(sql);
        QVERIFY(q.exec("DELETE FROM iam_project_users WHERE project_id='default-project' AND user_id='external-1'"));
        QVERIFY(q.exec("INSERT INTO iam_project_users(project_id,user_id) VALUES('join-source-project','external-1'),('join-source-project','builtin-admin')"));
        QVERIFY(q.exec("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES('source-entry-role','来源工程入口',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_role_permissions(role_id,permission_key,created_at) VALUES('source-entry-role','workspace.engineering.enter',UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_project_roles(project_id,role_id) VALUES('join-source-project','source-entry-role')"));
        QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES('source-entry-binding','human_user','builtin-admin','source-entry-role','join-source-project','project','join-source-project',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("UPDATE iam_users SET authz_version=authz_version+1,row_version=row_version+1 WHERE user_id='builtin-admin'"));sql.close();
    }QSqlDatabase::removeDatabase(membershipConnection);
    administrator=loginAdmin();QVERIFY(administrator.succeeded());token=adminToken=administrator.success->issuedSession.rawToken;
    QCOMPARE(read("users","&search=external1").status,200);QVERIFY(json(read("users","&search=external1"))["users"].toArray().isEmpty());
    auto candidate=read("memberCandidate","&username=EXTERNAL1");QVERIFY2(candidate.status==200,candidate.body.constData());QCOMPARE(json(candidate)["users"].toArray().size(),1);QCOMPARE(valueAt(json(candidate),"users","userId"),QString("external-1"));
    QCOMPARE(read("memberCandidate","&username=external").status,200);QVERIFY(json(read("memberCandidate","&username=external"))["users"].toArray().isEmpty());
    auto added=targetSave("addProjectMember","external-1",valueAt(json(candidate),"users","rowVersion"));QVERIFY2(added.status==200,added.body.constData());
    auto unassigned=read("users","&search=external1&userStatus=unassigned");QCOMPARE(unassigned.status,200);QCOMPARE(json(unassigned)["users"].toArray().size(),1);
    QCOMPARE(json(read("access","&userId=external-1"))["effectiveAccess"].toArray().size(),0);
    auto externalBinding=binding;externalBinding["bindingId"]="external-default-binding";externalBinding["subjectId"]="external-1";
    QCOMPARE(save("createBinding","binding",externalBinding).status,200);
    auto externalBefore=findObject(json(read("users")),"users","userId","external-1");QVERIFY(!externalBefore.isEmpty());
    // Entry exists in the other project, but its independent reset/session privileges do not.
    QCOMPARE(targetSave("resetPassword","external-1",externalBefore["rowVersion"].toString(),"Temporary-Cross-Project-Password!2026").status,403);
    QCOMPARE(read("sessions","&userId=external-1").status,403);
    auto removed=targetSave("removeProjectMember","external-1",externalBefore["rowVersion"].toString());QVERIFY2(removed.status==200,removed.body.constData());QVERIFY(json(removed)["users"].toArray().first().toObject()["enabled"].toBool());
    QVERIFY(login("external1","External-Normal-Password!2026").succeeded());QVERIFY(json(read("users","&search=external1"))["users"].toArray().isEmpty());
    const auto verifyMembershipConnection=QUuid::createUuid().toString();{
        auto sql=QSqlDatabase::addDatabase("QMYSQL",verifyMembershipConnection);sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));QSqlQuery q(sql);
        QVERIFY(q.exec("SELECT COUNT(*) FROM iam_project_users WHERE user_id='external-1' AND project_id='join-source-project'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),1);
        QVERIFY(q.exec("SELECT COUNT(*) FROM iam_project_users WHERE user_id='external-1' AND project_id='default-project'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);
        QVERIFY(q.exec("SELECT enabled FROM iam_subject_role_scope_bindings WHERE binding_id='external-default-binding'"));QVERIFY(q.next());QVERIFY(!q.value(0).toBool());sql.close();
    }QSqlDatabase::removeDatabase(verifyMembershipConnection);

    // A separate delegation ceiling can authorize another operator without giving the manager execution rights.
    QJsonObject identityUser{{"userId","identity-admin-1"},{"username","identityadmin1"},{"displayName","仅身份委派管理员"},{"enabled",true}};
    QCOMPARE(save("createUser","user",identityUser,{},"Identity-Normal-Password!2026").status,200);QVERIFY(unassignedLogin("identityadmin1","Identity-Normal-Password!2026"));
    QJsonObject recipientUser{{"userId","recipient-1"},{"username","recipient1"},{"displayName","权限接收者"},{"enabled",true}};
    QCOMPARE(save("createUser","user",recipientUser,{},"Recipient-Normal-Password!2026").status,200);QVERIFY(unassignedLogin("recipient1","Recipient-Normal-Password!2026"));
    QJsonObject delegatorRole{{"roleId","identity-delegator"},{"name","仅身份委派"},{"permissions",QJsonArray{"workspace.engineering.enter","iam.user.read","iam.role.read","iam.role.manage","identity.password.change_self"}},{"delegablePermissions",QJsonArray{"point.read"}},{"enabled",true}};
    QCOMPARE(save("createRole","role",delegatorRole).status,200);
    auto delegatorBinding=binding;delegatorBinding["bindingId"]="identity-delegator-binding";delegatorBinding["subjectId"]="identity-admin-1";delegatorBinding["roleId"]="identity-delegator";QCOMPARE(save("createBinding","binding",delegatorBinding).status,200);
    auto identityOnly=login("identityadmin1","Identity-Normal-Password!2026");QVERIFY(identityOnly.succeeded());
    identity::AuthorizationEvaluator evaluator;QVERIFY(!evaluator.allows(u"identity-admin-1",identityOnly.success->authorization.bindings,u"point.read",identity::ResourceContext{"default-project",{}},QDateTime::currentDateTimeUtc()));
    token=identityOnly.success->issuedSession.rawToken;
    QJsonObject pointOnlyRole{{"roleId","delegated-point-reader"},{"name","委派点读取"},{"permissions",QJsonArray{"point.read"}},{"delegablePermissions",QJsonArray{}},{"enabled",true}};
    auto pointCreated=save("createRole","role",pointOnlyRole);QVERIFY2(pointCreated.status==200,pointCreated.body.constData());
    auto recipientBinding=binding;recipientBinding["bindingId"]="recipient-project-binding";recipientBinding["subjectId"]="recipient-1";recipientBinding["roleId"]="delegated-point-reader";
    auto recipientGranted=save("createBinding","binding",recipientBinding);QVERIFY2(recipientGranted.status==200,recipientGranted.body.constData());
    auto selfGrant=recipientBinding;selfGrant["bindingId"]="identity-self-escalation";selfGrant["subjectId"]="identity-admin-1";QCOMPARE(save("createBinding","binding",selfGrant).status,403);
    auto delegationActions=json(read("capabilities"))["availableActions"].toArray();QVERIFY(delegationActions.contains("createRole"));QVERIFY(delegationActions.contains("createBinding"));QVERIFY(delegationActions.contains("listRoles"));QVERIFY(!delegationActions.contains("updateUser"));QVERIFY(!delegationActions.contains("resetPassword"));token=adminToken;
    // The explanation retains every scope and validity state instead of inventing a union grant.
    auto pointBinding=recipientBinding;pointBinding["bindingId"]="recipient-point-binding";pointBinding["scopeType"]="point";pointBinding["scopeId"]="demo-point";QCOMPARE(save("createBinding","binding",pointBinding).status,200);
    auto futureBinding=recipientBinding;futureBinding["bindingId"]="recipient-future-binding";futureBinding["validFrom"]=QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODateWithMs);futureBinding["validUntil"]=QDateTime::currentDateTimeUtc().addSecs(7200).toString(Qt::ISODateWithMs);QCOMPARE(save("createBinding","binding",futureBinding).status,200);
    auto oldBinding=recipientBinding;oldBinding["bindingId"]="recipient-expired-binding";oldBinding["validFrom"]=QDateTime::currentDateTimeUtc().addSecs(-7200).toString(Qt::ISODateWithMs);oldBinding["validUntil"]=QDateTime::currentDateTimeUtc().addSecs(-3600).toString(Qt::ISODateWithMs);QCOMPARE(save("createBinding","binding",oldBinding).status,200);
    auto inactiveBinding=recipientBinding;inactiveBinding["bindingId"]="recipient-disabled-binding";inactiveBinding["scopeType"]="area";inactiveBinding["scopeId"]="demo-area";inactiveBinding["enabled"]=false;QCOMPARE(save("createBinding","binding",inactiveBinding).status,200);
    auto access=read("access","&userId=recipient-1");QVERIFY2(access.status==200,access.body.constData());QCOMPARE(json(access)["effectiveAccess"].toArray().size(),5);
    QCOMPARE(findObject(json(access),"effectiveAccess","bindingId","recipient-point-binding")["scopeType"].toString(),QString("point"));QCOMPARE(findObject(json(access),"effectiveAccess","bindingId","recipient-point-binding")["scopeId"].toString(),QString("demo-point"));
    QCOMPARE(findObject(json(access),"effectiveAccess","bindingId","recipient-project-binding")["state"].toString(),QString("effective"));QCOMPARE(findObject(json(access),"effectiveAccess","bindingId","recipient-future-binding")["state"].toString(),QString("not_yet_valid"));QCOMPARE(findObject(json(access),"effectiveAccess","bindingId","recipient-expired-binding")["state"].toString(),QString("expired"));QCOMPARE(findObject(json(access),"effectiveAccess","bindingId","recipient-disabled-binding")["state"].toString(),QString("disabled"));
    auto adminActions=json(access)["availableActions"].toArray();QVERIFY(adminActions.contains("listUsers"));QVERIFY(adminActions.contains("updateUser"));QVERIFY(adminActions.contains("resetPassword"));
    auto related=read("audit","&relatedUserId=recipient-1&action=iam.binding.create&limit=50");QVERIFY2(related.status==200,related.body.constData());QCOMPARE(json(related)["audit"].toArray().size(),5);
    const auto contextRecord=json(related)["audit"].toArray().first().toObject();const auto recordContext=contextRecord["context"].toObject();QVERIFY(!recordContext["requestId"].toString().isEmpty());QVERIFY(!contextRecord["stableId"].toString().isEmpty());QCOMPARE(contextRecord["payloadSha256"].toString().size(),64);
    auto exactAudit=read("audit","&relatedUserId=recipient-1&moduleId=identity&requestId="+recordContext["requestId"].toString()+"&action=iam.binding.create");QCOMPARE(exactAudit.status,200);QCOMPARE(json(exactAudit)["audit"].toArray().size(),1);
    auto loaded=read("users");QVERIFY(loaded.status==200);QJsonObject operatorObject;for(const auto &v:json(loaded)["users"].toArray())if(v.toObject()["userId"]==QString("operator-1"))operatorObject=v.toObject();QVERIFY(!operatorObject.isEmpty());
    auto disabled=newUser;disabled["enabled"]=false;auto stopped=save("updateUser","user",disabled,operatorObject["rowVersion"].toString());QVERIFY2(stopped.status==200,stopped.body.constData());
    auto active=worker->submit(identity::CurrentSessionRequest{ordinaryToken,{},false});active.result.waitForFinished();QCOMPARE(active.result.result().outcome,identity::CurrentSessionOutcome::InvalidSession);QCOMPARE(login("operator1","New-operator-password!2").outcome,identity::AuthenticationOutcome::InvalidCredentials);
    auto conflict=save("updateUser","user",newUser,operatorObject["rowVersion"].toString());QCOMPARE(conflict.status,409);
    auto self=QJsonObject{{"userId","builtin-admin"},{"displayName","管理员"},{"enabled",false}};QCOMPARE(save("updateUser","user",self,"1").status,403);
    auto system=QJsonObject{{"systemId","upstream-1"},{"displayName","上级平台"},{"nodeId","node-1"},{"channelId","channel-1"},{"peerIdentity",""},{"trustMode","unverified"},{"enabled",false}};auto systemCreated=save("createSystem","system",system);QVERIFY2(systemCreated.status==200,systemCreated.body.constData());QCOMPARE(read("systems").status,200);
    binding["bindingId"]="system-binding";binding["subjectType"]="system";binding["subjectId"]="upstream-1";QCOMPARE(save("createBinding","binding",binding).status,200);QCOMPARE(login("upstream-1","any-password").outcome,identity::AuthenticationOutcome::InvalidCredentials);
    auto audit=read("audit","&limit=2");QVERIFY2(audit.status==200,audit.body.constData());QCOMPARE(json(audit)["audit"].toArray().size(),2);QVERIFY(!json(audit)["nextAfter"].toString().isEmpty());auto next=read("audit","&limit=2&after="+json(audit)["nextAfter"].toString()+"&throughAuditId="+json(audit)["throughAuditId"].toString());QCOMPARE(next.status,200);QVERIFY(json(next)["audit"].toArray().first().toObject()["auditId"]!=json(audit)["audit"].toArray().last().toObject()["auditId"]);
    // Descending traversal must cover exactly the frozen ascending set despite new read audits.
    const auto frozen=json(audit)["throughAuditId"].toString();
    QStringList ascIds,descIds;
    for (const auto &order : {QString("asc"),QString("desc")}) {
        QString cursor; int pages=0;
        do {
            auto part=read("audit","&limit=2&order="+order+"&throughAuditId="+frozen+(cursor.isEmpty()?QString():"&after="+cursor));
            QCOMPARE(part.status,200);
            for(const auto &record:json(part)["audit"].toArray()) (order=="asc"?ascIds:descIds).append(record.toObject()["auditId"].toString());
            cursor=json(part)["nextAfter"].toString();
            QVERIFY(++pages<500);
        } while(!cursor.isEmpty());
    }
    std::reverse(ascIds.begin(),ascIds.end());QCOMPARE(descIds,ascIds);
    QCOMPARE(read("audit","&order=invalid").status,400);
    QCOMPARE(read("users","&order=desc").status,400);
    auto filtered=read("audit","&action=iam.user.create&outcome=success&subjectId=operator-1");QCOMPARE(filtered.status,200);QCOMPARE(json(filtered)["audit"].toArray().size(),1);QCOMPARE(read("audit","&export=true").status,200);
    // Querying is itself audited; a fixed upper sequence must still make limit=1 traversal terminate.
    auto one=read("audit","&limit=1");QCOMPARE(one.status,200);const auto watermark=json(one)["throughAuditId"].toString();
    int auditPages=1;
    while(!json(one)["nextAfter"].toString().isEmpty() && auditPages<500) {
        one=read("audit","&limit=1&after="+json(one)["nextAfter"].toString()+"&throughAuditId="+watermark);
        QCOMPARE(one.status,200);QCOMPARE(json(one)["throughAuditId"].toString(),watermark);
        for(const auto &record:json(one)["audit"].toArray())QVERIFY(record.toObject()["auditId"].toString().toULongLong()<=watermark.toULongLong());
        ++auditPages;
    }
    QVERIFY(auditPages<500);QCOMPARE(read("audit","&after=1").status,400);
    // Removing the sole identity administrator rolls back both grants and session revocation.
    auto administratorRole=findObject(json(read("roles")),"roles","roleId","builtin-administrator");QVERIFY(!administratorRole.isEmpty());
    const auto administratorRoleVersion=administratorRole["rowVersion"].toString();
    auto irrecoverableRole=QJsonObject{{"roleId","builtin-administrator"},{"name",administratorRole["name"]},{"permissions",administratorRole["permissions"]},{"delegablePermissions",QJsonArray{}},{"enabled",true}};
    QCOMPARE(save("updateRole","role",irrecoverableRole,administratorRoleVersion).status,403);
    auto lastAdminAudit=read("audit","&action=iam.role.update&reasonCode=IAM_LAST_ADMINISTRATOR_PROTECTED&subjectId=builtin-administrator");QCOMPARE(lastAdminAudit.status,200);QVERIFY(!json(lastAdminAudit)["audit"].toArray().isEmpty());
    auto reducedPermissions=administratorRole["permissions"].toArray();for(int i=reducedPermissions.size()-1;i>=0;--i)if(reducedPermissions[i].toString()=="iam.role.manage")reducedPermissions.removeAt(i);
    irrecoverableRole["permissions"]=reducedPermissions;irrecoverableRole["delegablePermissions"]=administratorRole["delegablePermissions"];
    QCOMPARE(save("updateRole","role",irrecoverableRole,administratorRoleVersion).status,403);
    QCOMPARE(read("roles").status,200);
    // A role manager cannot combine IAM authority from one binding with a point permission from another.
    auto activated=save("updateUser","user",newUser,valueAt(json(stopped),"users","rowVersion"));QCOMPARE(activated.status,200);
    auto delegatedRole=QJsonObject{{"roleId","identity-operator"},{"name","身份维护"},{"permissions",QJsonArray{"workspace.engineering.enter","iam.user.read","iam.role.manage"}},{"delegablePermissions",QJsonArray{"iam.user.read"}},{"enabled",true}};
    QCOMPARE(save("createRole","role",delegatedRole).status,200);
    binding["bindingId"]="identity-operator-binding";binding["subjectType"]="human_user";binding["subjectId"]="operator-1";binding["roleId"]="identity-operator";
    QCOMPARE(save("createBinding","binding",binding).status,200);
    auto limited=login("operator1","New-operator-password!2");QVERIFY(limited.succeeded());token=limited.success->issuedSession.rawToken;
    auto overgrant=QJsonObject{{"roleId","must-not-escalate"},{"name","越权"},{"permissions",QJsonArray{"point.read"}},{"enabled",true}};
    QCOMPARE(save("createRole","role",overgrant).status,403);QCOMPARE(read("audit").status,403);token=adminToken;
    // The target is the only identity administrator in another project. Authority to
    // manage its global account must not bypass that project's administrator guard.
    auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);
    project::Project otherProject;otherProject.projectId="other-project";otherProject.name="其他工程";QVERIFY(projects.value()->create(otherProject));
    const auto fixtureConnection=QUuid::createUuid().toString();{
        auto sql=QSqlDatabase::addDatabase("QMYSQL",fixtureConnection);sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));QSqlQuery q(sql);
        QVERIFY(q.exec("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES('other-user-manager','其他工程用户维护',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_role_permissions(role_id,permission_key,created_at) VALUES('other-user-manager','iam.user.manage',UTC_TIMESTAMP(6)),('other-user-manager','workspace.engineering.enter',UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_project_users(project_id,user_id) VALUES('other-project','builtin-admin'),('other-project','operator-1')"));
        QVERIFY(q.exec("INSERT INTO iam_project_roles(project_id,role_id) VALUES('other-project','other-user-manager'),('other-project','builtin-administrator')"));
        QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES('other-user-manager-binding','human_user','builtin-admin','other-user-manager','other-project','project','other-project',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('other-last-admin-binding','human_user','operator-1','builtin-administrator','other-project','project','other-project',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("UPDATE iam_users SET authz_version=authz_version+1,row_version=row_version+1 WHERE user_id IN ('builtin-admin','operator-1')"));
        sql.close();
    }QSqlDatabase::removeDatabase(fixtureConnection);
    administrator=loginAdmin();QVERIFY(administrator.succeeded());token=adminToken=administrator.success->issuedSession.rawToken;
    loaded=read("users");QCOMPARE(loaded.status,200);for(const auto &v:json(loaded)["users"].toArray())if(v.toObject()["userId"]==QString("operator-1"))operatorObject=v.toObject();
    QCOMPARE(save("updateUser","user",disabled,operatorObject["rowVersion"].toString()).status,403);
    QVERIFY(login("operator1","New-operator-password!2").succeeded());
    auto passwordSession=login("operator1","New-operator-password!2");QVERIFY(passwordSession.succeeded());
    // SQL failure in immutable audit must roll back a requested role creation.
    const auto conn=QUuid::createUuid().toString();{
        auto sql=QSqlDatabase::addDatabase("QMYSQL",conn);sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));QSqlQuery q(sql);
        QVERIFY(q.exec("CREATE TRIGGER deny_identity_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test audit failure'"));
        auto deniedPassword=worker->submit(identity::PasswordChangeRequest{passwordSession.success->issuedSession.rawToken,"New-operator-password!2","Must-not-commit-password!3",{}});deniedPassword.result.waitForFinished();QCOMPARE(deniedPassword.result.result().outcome,identity::PasswordChangeOutcome::ServiceUnavailable);
        role["roleId"]="must-rollback";auto rejected=save("createRole","role",role);QCOMPARE(rejected.status,503);QVERIFY(q.exec("DROP TRIGGER deny_identity_audit"));QVERIFY(q.exec("SELECT COUNT(*) FROM iam_roles WHERE role_id='must-rollback'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);
        sql.close();
    }QSqlDatabase::removeDatabase(conn);
    QVERIFY(login("operator1","New-operator-password!2").succeeded());
    QCOMPARE(login("operator1","Must-not-commit-password!3").outcome,identity::AuthenticationOutcome::InvalidCredentials);
    QVERIFY(worker->stop());worker=app::createMySqlAuthenticationWorker(settings,std::make_shared<Secrets>());QVERIFY(worker->start());administrator=loginAdmin();QVERIFY(administrator.succeeded());token=administrator.success->issuedSession.rawToken;
    app::IdentityAdministrationHttpApi restarted(*worker,policy);auto restartRequest=req();restartRequest.query="schemaVersion=1&projectId=default-project&section=systems";auto restored=finish(restarted.read(restartRequest));QCOMPARE(restored.status,200);QVERIFY(restored.body.contains("upstream-1"));QVERIFY(worker->stop());
}
QTEST_GUILESS_MAIN(MySqlIdentityAdministrationTest)
#include "test_mysql_identity_administration.moc"
