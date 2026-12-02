#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include <QElapsedTimer>
#include <QUuid>
#include <QFile>
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/alarm/AlarmRuntimeRecord.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/mysql/MySqlReportRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/app/ReportHttpApi.h"
#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/integration/forward/EventHistoryCheckpoint.h"
#include "powercommscada/project/ReportPackageCodec.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/identity/Session.h"
#include <QTest>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QMutex>
#include <QThread>
using namespace powercommscada;using namespace persistence::mysql;
namespace {
struct AuthState {QMutex mutex;identity::UserAccount user;identity::IssuedSession issued;identity::AuthorizationSnapshot grants;};
class Auth:public identity::IIdentityBackend {std::shared_ptr<AuthState> s;public:Auth(std::shared_ptr<AuthState> v):s(v){}identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}identity::LogoutResult logout(identity::LogoutRequest)override{return {};}identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest r)override{QMutexLocker lock(&s->mutex);if(r.rawToken!=s->issued.rawToken)return {};return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,identity::CurrentSessionSuccess{s->issued.record,s->user,s->grants},r.nowUtc};}};
}
class MySqlReportsTest:public QObject {
 Q_OBJECT

 MySqlProbeConfig config;QSqlDatabase sql;
private slots:
 void initTestCase(){const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_reports_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable report MySQL required");config.host="127.0.0.1";config.port=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT");config.databaseName=database;config.username="root";config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60";
  // The dense HTTP probe reopens only the isolated seed instance. It neither
  // migrates the database nor seeds another project before measuring.
  const auto monthlyServer=qEnvironmentVariable("POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID");
  if (!monthlyServer.isEmpty()) {
   sql=QSqlDatabase::addDatabase("QMYSQL","report-test");
   sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);
   QVERIFY(sql.open("root",{}));
   QSqlQuery server(sql);QVERIFY(server.exec("SELECT @@server_uuid"));QVERIFY(server.next());
   QCOMPARE(server.value(0).toString(),monthlyServer);
   return;
  }
  auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="report-test";options.backupConfirmed=true;auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));QCOMPARE(applied.value().versionAfter,quint64(migrations.value().last().logicalVersion));sql=QSqlDatabase::addDatabase("QMYSQL","report-test");sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));QSqlQuery q(sql);
 QVERIFY2(q.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('report-p','报表测试','pending_activation',1,NOW(),NOW())"),qPrintable(q.lastError().text()));
 QVERIFY2(q.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('report-r','report-p',1,'published','reports',1,NOW(),NOW())"),qPrintable(q.lastError().text()));QVERIFY(q.exec("UPDATE projects SET active_revision_id='report-r',project_status='active' WHERE project_id='report-p'"));
 QVERIFY2(q.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) VALUES('report-r','p1','analog','电压','kV',1,NOW(),NOW())"),qPrintable(q.lastError().text()));
 }
 void recordingStatusSnapshot(){
  QSqlQuery q(sql);auto setup=project::emptyEngineeringSetup(u"report-p",u"central");setup["historyRecordingEnabled"]=true;
  q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('report-r',1,?)");q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
  report::Request r{"report-p","status","hourly",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};
  auto source=MySqlReportRepository::connect(config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());auto before=source.value()->freeze(r);QVERIFY(before);QVERIFY(!before.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool());
  auto emptyCatalog=source.value()->catalog("report-p",{},{},true);QVERIFY(emptyCatalog);QVERIFY(emptyCatalog.value()["points"].toArray().isEmpty());
  q.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='report-r' AND point_id='p1'");q.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(q.exec());
  auto old=source.value()->freeze(r);QVERIFY(old);QVERIFY(!old.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool());
  source=MySqlReportRepository::connect(config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());auto selected=source.value()->freeze(r);QVERIFY(selected);QVERIFY(selected.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool());
  auto selectedCatalog=source.value()->catalog("report-p",{},{},true);QVERIFY(selectedCatalog);QCOMPARE(selectedCatalog.value()["points"].toArray().size(),1);QVERIFY(selectedCatalog.value()["points"].toArray()[0].toObject()["historySelected"].toBool());
  setup["historyRecordingEnabled"]=false;q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='report-r'");q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
  source=MySqlReportRepository::connect(config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());auto disabled=source.value()->freeze(r);QVERIFY(disabled);QVERIFY(!disabled.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool());
  setup["historyRecordingEnabled"]=true;q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='report-r'");q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
  // Business selection cannot turn forwarding point policies into history;
  // auxiliary and central share the same report source semantics.
  for (const auto &business : {"forward", "auxiliary", "central"}) {
   auto businessSetup=project::emptyEngineeringSetup(u"report-p",QString::fromLatin1(business));businessSetup["historyRecordingEnabled"]=true;
   q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='report-r'");q.addBindValue(QJsonDocument(businessSetup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
   source=MySqlReportRepository::connect(this->config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());
   auto businessSnapshot=source.value()->freeze(r);QVERIFY(businessSnapshot);
   QCOMPARE(businessSnapshot.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool(),QString::fromLatin1(business)!=u"forward");
  }
  project::CalculationConfiguration config;config.projectId="report-p";config.revisionId="report-r";rules::CalculationDefinition d;d.pointId="calculated";d.unit="kV";d.maxSkewMillis=100;d.inputs.append({"p1","node",rules::CalculationValueType::Float64,"kV",1000});d.expression={{"op","ref"},{"pointId","p1"}};config.definitions.append(d);
  q.prepare("INSERT INTO project_calculation_configs(revision_id,row_version,configuration_json) VALUES('report-r',1,?)");q.addBindValue(project::encodeCalculationConfiguration(config));QVERIFY(q.exec());
  source=MySqlReportRepository::connect(this->config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());r.pointIds={"calculated"};auto calculation=source.value()->freeze(r);QVERIFY(calculation);QVERIFY(!calculation.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool());
  QVERIFY(q.exec("DELETE FROM project_calculation_configs WHERE revision_id='report-r'"));
 }
 void auxiliaryRecordingCountsSelectedPolicies(){
  QSqlQuery q(sql);auto setup=project::emptyEngineeringSetup(u"report-p",u"auxiliary");setup["historyRecordingEnabled"]=true;
  q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='report-r'");q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
  QVERIFY(q.exec("CREATE TABLE auxiliary_digits(n INT PRIMARY KEY)"));
  QVERIFY(q.exec("INSERT INTO auxiliary_digits VALUES(0),(1),(2),(3),(4),(5),(6),(7),(8),(9)"));
  QVERIFY(q.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) SELECT 'report-r',CONCAT('aux-budget-',a.n+10*b.n+100*c.n+1000*d.n),'analog','未选留史测点','',1,NOW(),NOW() FROM auxiliary_digits a CROSS JOIN auxiliary_digits b CROSS JOIN auxiliary_digits c CROSS JOIN auxiliary_digits d"));
  report::Request request{"report-p","aux-budget","hourly",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};
  auto read=[&]{auto source=MySqlReportRepository::connect(config,{});if(!source||!source.value()->beginSnapshot())return false;const auto frozen=source.value()->freeze(request);return frozen&&frozen.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool();};
  QVERIFY(read()); // 10001 acquired points, only p1 selected.
  q.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='report-r' AND point_id LIKE 'aux-budget-%'");q.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(q.exec());
  QVERIFY(!read()); // 10001 selected policies remains unsupported.
  QVERIFY(q.exec("DELETE FROM logical_points WHERE revision_id='report-r' AND point_id LIKE 'aux-budget-%'"));
  QVERIFY(q.exec("DROP TABLE auxiliary_digits"));QVERIFY(read());
 }
 void persistenceAndSnapshot(){report::Request req{"report-p","repo-op","hourly",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};auto repo=MySqlReportRepository::connect(config,{});QVERIFY(repo);auto source=MySqlReportRepository::connect(config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());auto retention=MySqlHistoryRetentionRepository::connect(config,{});QVERIFY(retention);auto protection=retention.value()->inspect({"report-p","p1","history"});QVERIFY(protection);QVERIFY(!protection.value()["blockers"].toArray().isEmpty());auto frozen=source.value()->freeze(req);QVERIFY2(frozen,frozen?"":qPrintable(frozen.error().diagnosticCode));auto created=repo.value()->create(req,"actor",frozen.value());QVERIFY(created);QVERIFY(repo.value()->create(req,"actor",{}));auto changed=req;changed.toleranceMinutes=6;QVERIFY(!repo.value()->create(changed,"actor",{}));QVERIFY(!repo.value()->task(req.projectId,req.operationId,"other"));QVERIFY(repo.value()->transition(req.projectId,req.operationId,"actor","running"));QJsonArray rows{QJsonObject{{"pointId","p1"},{"value",QJsonObject{{"kind","uint64"},{"value","18446744073709551615"}}}}};QVERIFY(repo.value()->append(req.projectId,req.operationId,"actor",0,rows));QVERIFY(!repo.value()->rows(req.projectId,req.operationId,"actor",0,100));QVERIFY(!repo.value()->transition(req.projectId,req.operationId,"actor","completed",{{"rowCount",2}}));QVERIFY(repo.value()->transition(req.projectId,req.operationId,"actor","completed",{{"rowCount",1}}));auto result=repo.value()->rows(req.projectId,req.operationId,"actor",0,100);QVERIFY(result);QCOMPARE(result.value(),rows);
 auto task=repo.value()->task(req.projectId,req.operationId,"actor");QVERIFY(task);std::optional<QJsonObject> restored;auto payload=QJsonDocument(task.value()).toJson(QJsonDocument::Compact);QVERIFY(project::ReportPackageCodec::decode(u"tasks",payload,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QVERIFY(project::ReportPackageCodec::decode(u"tasks",payload,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
 auto sampleRepo=MySqlHistorySampleRepository::connect(config,{});QVERIFY(sampleRepo);history::HistorySample s;s.identity={"report-p","node","instance","report-r","stream"};s.sessionEpoch=1;s.sequence=1;s.point.pointId="p1";s.point.bindingId="binding";s.point.channelId="channel";s.point.sourceGeneration=1;s.point.value=quint64(18446744073709551615ULL);s.point.quality.validity=realtime::Validity::Good;s.point.quality.freshness=realtime::Freshness::Fresh;s.point.receivedTime={report::midnight(req.fromDate),0};QVERIFY(sampleRepo.value()->appendBatch({s}));int seen=0;auto scan=source.value()->scan(req,"p1",report::midnight(req.throughDate.addDays(1)),[&](const auto &){++seen;return true;},[](const auto &){return true;},[]{return true;});QVERIFY(scan);QCOMPARE(seen,0);source=MySqlReportRepository::connect(config,{});QVERIFY(source.value()->beginSnapshot());scan=source.value()->scan(req,"p1",report::midnight(req.throughDate.addDays(1)),[&](const auto &){++seen;return true;},[](const auto &){return true;},[]{return true;});QVERIFY(scan);QCOMPARE(seen,1);
 req.operationId="restart-op";QVERIFY(repo.value()->create(req,"actor",frozen.value()));QVERIFY(repo.value()->interrupt());QCOMPARE(repo.value()->task(req.projectId,req.operationId,"actor").value()["state"].toString(),QString("interrupted"));QVERIFY(repo.value()->transition("report-p","repo-op","actor","deleted"));QVERIFY(!repo.value()->rows("report-p","repo-op","actor",0,100));
 }
 void queueCancelAndRestore(){
  auto repo=MySqlReportRepository::connect(config,{});QVERIFY(repo);report::Request r{"report-p","queued-0","hourly",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};
  for(int n=0;n<11;++n){r.operationId=QString("queued-%1").arg(n);QVERIFY(repo.value()->create(r,"actor",{}));}r.operationId="queue-full";auto full=repo.value()->create(r,"actor",{});QVERIFY(!full);QCOMPARE(full.error().diagnosticCode,QString("REPORT_QUEUE_FULL"));
  QVERIFY(repo.value()->transition("report-p","queued-0","actor","cancelled"));QVERIFY(repo.value()->create(r,"actor",{}));QVERIFY(repo.value()->transition(r.projectId,r.operationId,"actor","running"));auto task=repo.value()->task(r.projectId,r.operationId,"actor");QVERIFY(task);std::optional<QJsonObject> restored;QVERIFY(project::ReportPackageCodec::decode(u"tasks",QJsonDocument(task.value()).toJson(QJsonDocument::Compact),project::ProjectPackageImportMode::BackupRestore,&restored));QCOMPARE((*restored)["state"].toString(),QString("interrupted"));QVERIFY(repo.value()->interrupt());QVERIFY(!repo.value()->rows(r.projectId,r.operationId,"actor",0,100));
 }
 void eventFixtures(){
 const auto at=report::midnight(QDate(2026,11,1));
 QJsonObject event{{"eventId","report-event"},{"sequence","1"},{"eventKind","pointTransition"},{"effectiveConfigRevision","report-r"},{"pointId","p1"},{"bindingId","binding"},{"channelId","channel"},{"sourceGeneration","1"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"origin","replay"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},{"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds",QString::number(at)},{"nanos",123}}}};
 auto inbox=MySqlEventInboxRepository::connect(config,{});QVERIFY(inbox);QVERIFY(inbox.value()->persist({"report-p","node","events",QJsonArray{event}}));
 auto events=MySqlEventHistorySampleRepository::connect(config,{});QVERIFY(events);auto eventCheckpoints=MySqlEventConsumerRepository::connect(config,{});QVERIFY(eventCheckpoints);
 app::EventHistoryConsumer eventConsumer(*eventCheckpoints.value(),*events.value(),app::EventHistoryConsumer::PolicyLoader{[](QStringView,QStringView,QStringView){history::HistoryRecordPolicy policy;policy.inputSource=history::HistoryInputSource::Events;return std::optional{QHash<QString,history::HistoryRecordPolicy>{{"p1",policy}}};}});
 auto consumed=eventConsumer.process({"report-p","node","events"});QVERIFY(consumed);QCOMPARE(consumed.value().recorded,qsizetype(1));
 alarm::AlarmTransitionRecord record;auto &r=record.rule;r.projectId="report-p";r.pointId="p1";r.nodeId="node";r.ruleId="rule";r.ruleVersion="rv1";r.configRevision="report-r";r.bindingId="binding";r.channelId="channel";
 auto &t=record.transition;t.transitionId="transition";t.occurrenceId="occurrence";t.projectId=r.projectId;t.pointId=r.pointId;t.ruleId=r.ruleId;t.ruleVersion=r.ruleVersion;t.configRevision=r.configRevision;t.inputId="input";t.sequence=1;t.identity={r.projectId,r.nodeId,"instance",r.configRevision,"stream"};t.point.pointId=r.pointId;t.point.bindingId=r.bindingId;t.point.channelId=r.channelId;t.point.sourceGeneration=1;t.point.value=true;t.point.quality.validity=realtime::Validity::Good;t.point.quality.freshness=realtime::Freshness::Fresh;t.point.receivedTime={at,123};t.processedTime={at+1,0};
 auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();QVERIFY(!conditions.isEmpty());for(auto k:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})conditions.remove(k);
 QSqlQuery q(sql);q.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES('report-r','rule','node','rv1','p1','binding','channel',1,1,?)");q.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY2(q.exec(),qPrintable(q.lastError().text()));auto encoded=alarm::encodeAlarmTransitionRecord(record);QVERIFY(!encoded.isEmpty());q.prepare("INSERT INTO alarm_transitions(transition_id,project_id,config_revision,rule_id,transition_json) VALUES('transition','report-p','report-r','rule',?)");q.addBindValue(encoded);QVERIFY2(q.exec(),qPrintable(q.lastError().text()));
 auto consumers=MySqlEventConsumerRepository::connect(config,{});QVERIFY(consumers);auto page=consumers.value()->loadPage(u"alarm-events-v1",{"report-p","node","events"},100);QVERIFY(page);auto candidate=alarm::AlarmEventRecovery::prepare(page.value(),[r](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(QVector<alarm::AlarmRule>{r});},{at+2,0});QVERIFY(candidate);QVERIFY(!candidate.value().records.isEmpty());auto recovery=MySqlAlarmRecoveryRepository::connect(config,{});QVERIFY(recovery);auto committed=recovery.value()->commit(candidate.value());QVERIFY2(committed,committed?"":qPrintable(committed.error().diagnosticCode));
 }
 void httpLifecycleAndRevocation(){
  // Exercise generation/download/print/revocation using an auxiliary project.
  const bool monthly = !qEnvironmentVariableIsEmpty("POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID");
  if (!monthly) {
  QSqlQuery setupQuery(sql);auto auxiliarySetup=project::emptyEngineeringSetup(u"report-p",u"auxiliary");auxiliarySetup["historyRecordingEnabled"]=true;
  setupQuery.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='report-r'");setupQuery.addBindValue(QJsonDocument(auxiliarySetup).toJson(QJsonDocument::Compact));QVERIFY(setupQuery.exec());
  }
  auto state=std::make_shared<AuthState>();auto now=QDateTime::currentDateTimeUtc();state->user.userId="report-user";state->user.username="admin";state->user.normalizedUsername="admin";state->user.displayName="测试";state->user.authzVersion=1;state->user.rowVersion=1;state->user.createdAtUtc=now;state->user.updatedAtUtc=now;auto issued=identity::SessionTokenService{}.issue(state->user,now);QVERIFY(issued);state->issued=*issued;identity::RoleBinding binding;binding.subjectId=state->user.userId;binding.roleId="report-role";binding.projectId="report-p";binding.scopeType=identity::ScopeType::Project;binding.scopeId="report-p";binding.permissions={"workspace.ops.enter","history.read","history.export","alarm.read","alarm.export","event.read","event.export"};state->grants={1,{binding}};
 identity::BoundedAuthenticationWorker auth([state](QString *){return std::make_unique<Auth>(state);});QVERIFY(auth.start());app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=config.databaseName;settings.mysql.username=config.username;settings.mysql.allowEmptyPassword=true;app::AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("https://report.test");app::ReportHttpApi api(auth,policy,settings,std::make_shared<app::EnvironmentSecretProvider>());
 auto call=[&](QString method,QString path,QJsonObject body={},QString query={}){transport::HttpRequest request;request.method=method;request.path=path;request.query=query;request.headers={{"cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+state->issued.rawToken},{"origin","https://report.test"},{"content-type","application/json"},{"x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(state->issued.rawToken.toLatin1()))}};if(method=="POST")request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto f=api.handle(request);f.waitForFinished();return f.result();};
 if (monthly) {
  const auto operation = QStringLiteral("monthly-http-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  QStringList points;
  for (int i = 0; i < 100; ++i) points.append(QString("scale-%1").arg(i, 6, 10, QChar('0')));
  const report::Request spec{"report-p", operation, "hourly", QDate(2026,10,1), QDate(2026,10,31), points, 5};
  auto body = report::requestJson(spec);
  body["action"] = "create";
  const QString query = "projectId=report-p&operationId=" + operation;
  QElapsedTimer timer;timer.start();
  const auto submitted = call("POST","/api/v1/reports",body);
  QVERIFY2(submitted.status == 200, submitted.body.constData());
  QJsonObject task;
  // Poll the stored task once a second. The worker retains its own 120 s deadline.
  do {
   const auto response = call("GET","/api/v1/reports/task",{},query);
   QVERIFY2(response.status == 200, response.body.constData());
   task = QJsonDocument::fromJson(response.body).object();
   if (task["state"] != "queued" && task["state"] != "running") break;
   QTest::qWait(1000);
  } while (timer.elapsed() < 150000);
  QJsonObject measurement{{"operation",operation},{"state",task["state"]},{"errorCode",task["errorCode"]},
   {"observedMillis",timer.elapsed()},{"elapsedMillis",task["elapsedMillis"]},{"rowCount",task["rowCount"]},
   {"scannedRows",task["scannedRows"]},{"readBytes",task["readBytes"]}};
  qInfo().noquote() << "MONTHLY_HTTP" << QJsonDocument(measurement).toJson(QJsonDocument::Compact);
  QVERIFY2(task["state"] == "completed", qPrintable(task["errorCode"].toString()));
  QCOMPARE(task["rowCount"].toInt(),74400);
  QCOMPARE(task["scannedRows"].toString().toLongLong(),4464000);
  QVERIFY(task["elapsedMillis"].toString().toInt()<=120000);
  const auto lastPage = call("GET","/api/v1/reports/rows",{},query+"&offset=74300");
  QVERIFY2(lastPage.status == 200, lastPage.body.constData());
  QCOMPARE(QJsonDocument::fromJson(lastPage.body).object()["rows"].toArray().size(),100);
  return;
 }
 auto catalog=call("GET","/api/v1/reports/catalog",{},"projectId=report-p&kind=hourly");QVERIFY2(catalog.status==200,catalog.body.constData());QCOMPARE(QJsonDocument::fromJson(catalog.body).object()["points"].toArray().size(),1);
 auto selectedCatalog=call("GET","/api/v1/reports/catalog",{},"projectId=report-p&kind=hourly&selected=1");QVERIFY2(selectedCatalog.status==200,selectedCatalog.body.constData());QVERIFY(QJsonDocument::fromJson(selectedCatalog.body).object()["points"].toArray()[0].toObject()["historySelected"].toBool());
 QCOMPARE(call("GET","/api/v1/reports/catalog",{},"projectId=report-p&kind=hourly&selected=invalid").status,400);
 auto projects=call("GET","/api/v1/reports/catalog/projects",{},"kind=hourly");QVERIFY2(projects.status==200,projects.body.constData());QCOMPARE(QJsonDocument::fromJson(projects.body).object()["projects"].toArray().size(),1);
 for(const auto &kind:{"hourly","statistics","alarms","soe"}){QString op=QString("http-")+kind;QJsonObject body{{"schemaVersion",1},{"action","create"},{"projectId","report-p"},{"operationId",op},{"kind",kind},{"fromDate","2026-11-01"},{"throughDate","2026-11-01"},{"pointIds",QJsonArray{"p1"}},{"toleranceMinutes",5}};auto created=call("POST","/api/v1/reports",body);QVERIFY2(created.status==200,created.body.constData());QString query="projectId=report-p&operationId="+op;QJsonObject task;for(int i=0;i<300;++i){auto response=call("GET","/api/v1/reports/task",{},query);QVERIFY2(response.status==200,response.body.constData());task=QJsonDocument::fromJson(response.body).object();if(task["state"]!="queued"&&task["state"]!="running")break;QTest::qWait(20);}QVERIFY2(task["state"]=="completed",QJsonDocument(task).toJson().constData());QVERIFY(task["rowCount"].toInt()>0);if(QString(kind)=="hourly"||QString(kind)=="statistics"){auto result=call("GET","/api/v1/reports/rows",{},query+"&offset=0");QVERIFY2(result.status==200,result.body.constData());bool seen=false;for(const auto &row:QJsonDocument::fromJson(result.body).object()["rows"].toArray()){const auto value=row.toObject();if(QString(kind)=="hourly"&&value["status"]=="valid"&&value["value"].toObject()["value"]=="18446744073709551615")seen=true;if(QString(kind)=="statistics"&&value["validSlots"].toInt()>0)seen=true;}QVERIFY(seen);}if(QString(kind)=="soe"){auto response=call("GET","/api/v1/reports/rows",{},query+"&offset=0");QVERIFY2(response.status==200,response.body.constData());bool found=false;for(const auto &row:QJsonDocument::fromJson(response.body).object()["rows"].toArray())if(row.toObject()["evidence"].toObject()["eventId"]=="report-event")found=true;QVERIFY(found);}if(QString(kind)=="alarms"){auto response=call("GET","/api/v1/reports/rows",{},query+"&offset=0");QCOMPARE(response.status,200);bool replay=false;for(auto row:QJsonDocument::fromJson(response.body).object()["rows"].toArray())if(row.toObject()["origin"]=="replay")replay=true;QVERIFY(replay);}auto file=call("GET","/api/v1/reports/download",{},query);QCOMPARE(file.status,200);QVERIFY(file.body.startsWith("PK"));QCOMPARE(call("GET","/api/v1/reports/print",{},query).status,200);}
 {QMutexLocker lock(&state->mutex);state->grants.bindings[0].permissions.remove("history.export");}QCOMPARE(call("GET","/api/v1/reports/download",{},"projectId=report-p&operationId=http-hourly").status,403);QCOMPARE(call("GET","/api/v1/reports/rows",{},"projectId=report-p&operationId=http-hourly&offset=0").status,200);{QMutexLocker lock(&state->mutex);state->grants.bindings[0].permissions.remove("history.read");}QCOMPARE(call("GET","/api/v1/reports/rows",{},"projectId=report-p&operationId=http-hourly&offset=0").status,403);auto stored=MySqlReportRepository::connect(config,{});QVERIFY(stored);report::Request spec{"report-p","closure-report","hourly",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};QVERIFY(stored.value()->create(spec,state->user.userId,{}));QVERIFY(stored.value()->transition(spec.projectId,spec.operationId,state->user.userId,"running"));QVERIFY(stored.value()->transition(spec.projectId,spec.operationId,state->user.userId,"completed",{{"rowCount",0},{"closures",QJsonObject{{"p1",QJsonArray{"dependency"}}}}}));
 {QMutexLocker lock(&state->mutex);binding.permissions.insert("history.read");binding.scopeType=identity::ScopeType::Point;binding.scopeId="p1";auto other=binding;other.scopeId="dependency";other.roleId="second-role";state->grants.bindings={binding,other};}QCOMPARE(call("GET","/api/v1/reports/task",{},"projectId=report-p&operationId=closure-report").status,403);
 {QMutexLocker lock(&state->mutex);binding.scopeType=identity::ScopeType::Project;binding.scopeId="report-p";state->grants.bindings={binding};}QCOMPARE(call("GET","/api/v1/reports/task",{},"projectId=report-p&operationId=closure-report").status,200);
 api.stop();auth.stop();
 }
 void backup(){auto capture=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(capture);QMap<QString,int> counts;auto result=capture.value()->captureInstance([&](QStringView id,QByteArrayView raw,QString *){if(id.startsWith(u"report.")){++counts[id.toString()];std::optional<QJsonObject> record;return project::ReportPackageCodec::decode(id.mid(7),raw,project::ProjectPackageImportMode::BackupRestore,&record);}return true;});QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QVERIFY(counts["report.tasks"]>=6);QVERIFY(counts["report.chunks"]>0);QVERIFY(counts["report.audit"]>0);}
 void tenThousandSoeEventsInRealMySql(){
  if(qEnvironmentVariableIntValue("POWERCOMMSCADA_SOE_SCALE")!=1)QSKIP("Explicit isolated 10000-point SOE run");
  const event::EventStreamId stream{"report-p","scale-soe-node","scale-soe-stream"};QElapsedTimer timer;timer.start();
  auto inbox=MySqlEventInboxRepository::connect(config,{});QVERIFY(inbox);
  for(int first=1;first<=10002;first+=100){QJsonArray batch;for(int n=first;n<=qMin(first+99,10002);++n){const auto id=n<=10000?QString("soe-point-%1").arg(n,5,10,QChar('0')):n==10001?QString("soe-point-00001"):QString("soe-unselected");
   batch.append(QJsonObject{{"eventId",QString("scale-soe-%1").arg(n)},{"sequence",QString::number(n)},{"eventKind","pointTransition"},{"effectiveConfigRevision","report-r"},{"pointId",id},{"bindingId","binding"},{"channelId","channel"},{"sourceGeneration","1"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"origin","live"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},{"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds",QString::number(report::midnight(QDate(2026,11,1)))},{"nanos",n}}}});}
   const auto saved=inbox.value()->persist({stream.projectId,stream.nodeId,stream.streamId,batch});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));}
  auto checkpoints=MySqlEventConsumerRepository::connect(config,{});auto samples=MySqlEventHistorySampleRepository::connect(config,{});QVERIFY(checkpoints);QVERIFY(samples);
  const app::EventHistoryConsumer::SelectedPolicyLoader loader=[](QStringView,QStringView,QStringView,const QStringList &ids)->std::optional<QHash<QString,history::HistoryRecordPolicy>>{QHash<QString,history::HistoryRecordPolicy> policies;history::HistoryRecordPolicy p;p.inputSource=history::HistoryInputSource::Events;for(const auto &id:ids)if(id!="soe-unselected")policies.insert(id,p);return policies;};
  for(int page=0;page<101;++page){if(page==50){const auto pending=checkpoints.value()->loadPage(u"history-events-v1",stream,100);QVERIFY(pending);QVERIFY(!pending.value().events.isEmpty());QVERIFY(samples.value()->appendBatch({history::EventHistorySample{stream,pending.value().events.first().toObject()}}));}
   app::EventHistoryConsumer consumer(*checkpoints.value(),*samples.value(),loader);auto done=consumer.process(stream);QVERIFY2(done,done?"":qPrintable(done.error().diagnosticCode));}
  QSqlQuery q(sql);QVERIFY(q.exec("SELECT COUNT(*),COUNT(DISTINCT point_id) FROM history_event_samples WHERE node_id='scale-soe-node'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),10001);QCOMPARE(q.value(1).toInt(),10000);q.finish();
  auto page=checkpoints.value()->loadPage(u"history-events-v1",stream,100);QVERIFY(page);QCOMPARE(page.value().checkpoint.nextSequence,quint64(10003));QCOMPARE(page.value().checkpoint.stateBytes,integration::forward_::eventHistoryCheckpoint());QVERIFY(page.value().events.isEmpty());
  app::EventHistoryConsumer restarted(*checkpoints.value(),*samples.value(),loader);QVERIFY(restarted.process(stream));
  qInfo("10000-point SOE durable input, sample and restart: %lld ms",timer.elapsed());
 }
 void capacity(){
  if(qEnvironmentVariableIntValue("POWERCOMMSCADA_REPORT_SCALE")!=1)QSKIP("Explicit isolated 100 point / 31 day capacity run");
  const QDate day(2026,10,1);const qint64 start=report::midnight(day);QElapsedTimer timer;timer.start();
  QSqlQuery q(sql);QVERIFY(q.exec("CREATE TABLE report_digits(n INT PRIMARY KEY)"));QVERIFY(q.exec("INSERT INTO report_digits VALUES(0),(1),(2),(3),(4),(5),(6),(7),(8),(9)"));
  QVERIFY2(q.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) SELECT 'report-r',CONCAT('scale-',LPAD(a.n+10*b.n+100*c.n+1000*d.n+10000*e.n,6,'0')),'analog',CONCAT('容量测点',a.n+10*b.n+100*c.n+1000*d.n+10000*e.n),'kV',1,NOW(),NOW() FROM report_digits a CROSS JOIN report_digits b CROSS JOIN report_digits c CROSS JOIN report_digits d CROSS JOIN report_digits e"),qPrintable(q.lastError().text()));
  {auto catalog=MySqlReportRepository::connect(config,{});QVERIFY(catalog);QVERIFY(catalog.value()->beginSnapshot());auto first=catalog.value()->catalog("report-p",{},{});QVERIFY(first);QCOMPARE(first.value()["points"].toArray().size(),500);auto last=catalog.value()->catalog("report-p",{},"scale-099999");QVERIFY(last);QCOMPARE(last.value()["points"].toArray().size(),1);QCOMPARE(last.value()["points"].toArray()[0].toObject()["pointId"].toString(),QString("scale-099999"));qInfo()<<"100k report catalog bounded/search checks passed, elapsed ms"<<timer.elapsed();}
  history::HistorySample sample;sample.identity={"report-p","scale-node","scale-instance","report-r","scale-stream"};sample.sessionEpoch=1;sample.point.bindingId="binding";sample.point.channelId="channel";sample.point.sourceGeneration=1;sample.point.quality.validity=realtime::Validity::Good;sample.point.quality.freshness=realtime::Freshness::Fresh;report::Request request{"report-p","scale-report","hourly",day,day.addDays(30),{},5};
  for(int point=0;point<100;++point){sample.point.pointId=QString("scale-%1").arg(point,6,10,QChar('0'));request.pointIds.append(sample.point.pointId);QVERIFY(sql.transaction());
   for(int minute=0;minute<31*1440;){QStringList placeholders;QVariantList binds;for(int n=0;n<500&&minute<31*1440;++n,++minute){sample.sequence=quint64(point)*31*1440+minute+1;sample.point.receivedTime={start+minute*60,0};sample.point.value=qint64(minute);QByteArray raw;QVERIFY(history::HistorySampleCodec::encode(sample,&raw));placeholders.append("('report-p','scale-node','scale-instance','scale-stream',1,?,'report-r',?,?,0,?)");binds.append(QString::number(sample.sequence));binds.append(sample.point.pointId);binds.append(sample.point.receivedTime.seconds);binds.append(raw);}q.prepare("INSERT INTO history_samples(project_id,node_id,instance_id,stream_id,session_epoch,sequence,config_revision,point_id,received_seconds,received_nanos,sample_bytes) VALUES "+placeholders.join(','));for(const auto &v:binds)q.addBindValue(v);QVERIFY2(q.exec(),qPrintable(q.lastError().text()));}
   QVERIFY(sql.commit());if(point%20==19)qInfo()<<"Report capacity seeded points"<<point+1<<"elapsed ms"<<timer.elapsed();
  }
  qInfo()<<"Report capacity seed rows"<<4464000<<"milliseconds"<<timer.elapsed();
  if(qEnvironmentVariableIntValue("POWERCOMMSCADA_REPORT_SEED_ONLY")==1)return;
  timer.restart();auto source=MySqlReportRepository::connect(config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());auto frozen=source.value()->freeze(request);QVERIFY(frozen);QJsonArray rows;bool stopped=false;QString code;
  for(auto item:frozen.value()["points"].toArray()){auto point=item.toObject();report::Reducer reducer(request,point,QDateTime::fromSecsSinceEpoch(start+31*86400,Qt::UTC),[&](const auto &r){rows.append(r);return rows.size()<=100000;});auto result=source.value()->scan(request,point["pointId"].toString(),start+31*86400,[&](const auto &s){return reducer.consume(s);},[](const auto &){return true;},[&]{return timer.elapsed()<120000;});if(!result){stopped=true;code=result.error().diagnosticCode;break;}QVERIFY(reducer.finish());}
  QFile memory("/proc/self/status");if(memory.open(QIODevice::ReadOnly))for(const auto &line:memory.readAll().split('\n'))if(line.startsWith("VmHWM:"))qInfo()<<"Report capacity peak process memory"<<line;
  qInfo()<<"Report capacity scan rows"<<source.value()->scannedRows()<<"bytes"<<source.value()->scannedBytes()<<"elapsed ms"<<timer.elapsed()<<"result rows"<<rows.size()<<"stopped"<<stopped<<code;
  if(!stopped){QCOMPARE(rows.size(),74400);QJsonObject task=report::requestJson(request);task["frozen"]=frozen.value();task["rowCount"]=rows.size();const auto workbook=report::workbook(task,rows);QVERIFY(!workbook.isEmpty());qInfo()<<"Report capacity XLSX bytes"<<workbook.size()<<"total ms"<<timer.elapsed();QVERIFY(timer.elapsed()<120000);}else QVERIFY(timer.elapsed()>=120000||source.value()->scannedBytes()>report::MaximumScanBytes||source.value()->scannedRows()>report::MaximumScanRows);
 }
 void cleanupTestCase(){sql.close();sql={};QSqlDatabase::removeDatabase("report-test");}
};
QTEST_GUILESS_MAIN(MySqlReportsTest)
#include "test_mysql_reports.moc"
