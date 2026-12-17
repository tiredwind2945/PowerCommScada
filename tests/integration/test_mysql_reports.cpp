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
#include "powercommscada/app/PartitionHistoryComposition.h"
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
#include <atomic>
#include <algorithm>
#include <thread>
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include "../../server/persistence/adapters/mysql/src/infrastructure/AutomaticHistoryPublicationPrivate.h"
using namespace powercommscada;using namespace persistence::mysql;
namespace {
struct AuthState {QMutex mutex;identity::UserAccount user;identity::IssuedSession issued;identity::AuthorizationSnapshot grants;};
class Auth:public identity::IIdentityBackend {std::shared_ptr<AuthState> s;public:Auth(std::shared_ptr<AuthState> v):s(v){}identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}identity::LogoutResult logout(identity::LogoutRequest)override{return {};}identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest r)override{QMutexLocker lock(&s->mutex);if(r.rawToken!=s->issued.rawToken)return {};return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,identity::CurrentSessionSuccess{s->issued.record,s->user,s->grants},r.nowUtc};}};
// A paced writer using the production SQL history adapter. The 50k point
// selector/partition feed has a separate regression; this isolates DB contention.
QDate denseMonthStart()
{
 const auto fixtureDate=QDate::fromString(qEnvironmentVariable("POWERCOMMSCADA_REPORT_FIXTURE_START"),Qt::ISODate);
 return qEnvironmentVariableIntValue("POWERCOMMSCADA_HISTORY_JOINT")==1&&fixtureDate.isValid()?fixtureDate:QDate(2026,10,1);
}
class JointWriter {
 std::atomic_bool stopping{false};
 std::atomic_int durableRows{0};
 std::thread worker;
public:
 QVector<qint64> batchMillis;
 QString error;
 int rows=0;
 static constexpr int Batch=250,IntervalMs=300;
 explicit JointWriter(const MySqlProbeConfig &config):worker(){
  worker=std::thread([this,config]{
   auto store=MySqlHistorySampleRepository::connect(config,{});
   if(!store){error=store.error().diagnosticCode;return;}
   QElapsedTimer schedule;schedule.start();
   auto deadline=qint64(0);
   while(!stopping){
    QVector<history::HistorySample> samples;samples.reserve(Batch);
    const auto now=QDateTime::currentMSecsSinceEpoch();
    for(int i=0;i<Batch;++i){
     history::HistorySample sample;
     sample.identity={"report-p","joint-node","joint-instance","report-r","joint-live"};
     sample.sessionEpoch=1;sample.sequence=quint64(rows+i+1);
     sample.point.pointId=QString("scale-%1").arg(50000+(rows+i)%50000,6,10,QChar('0'));
     sample.point.bindingId="binding";sample.point.channelId="channel";sample.point.sourceGeneration=1;
     sample.point.quality.validity=realtime::Validity::Good;sample.point.quality.freshness=realtime::Freshness::Fresh;
     sample.point.receivedTime={now/1000,quint32(now%1000)*1000000};sample.point.value=qint64(rows+i);
     samples.append(std::move(sample));
    }
    QElapsedTimer commit;commit.start();
    auto result=store.value()->appendBatch(samples);
    if(!result){error=result.error().diagnosticCode;return;}
    batchMillis.append(commit.elapsed());rows+=Batch;durableRows.store(rows,std::memory_order_release);
    deadline+=IntervalMs;
    if(deadline<schedule.elapsed())deadline=schedule.elapsed();
    while(!stopping&&schedule.elapsed()<deadline)QThread::msleep(10);
   }
  });
 }
 int committed()const{return durableRows.load(std::memory_order_acquire);}
 void stop(){stopping=true;if(worker.joinable())worker.join();}
 ~JointWriter(){stop();}
};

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
  QVERIFY(q.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) SELECT 'report-r',CONCAT('aux-budget-',a.n+10*b.n+100*c.n+1000*d.n+10000*e.n),'analog','未选留史测点','',1,NOW(),NOW() FROM auxiliary_digits a CROSS JOIN auxiliary_digits b CROSS JOIN auxiliary_digits c CROSS JOIN auxiliary_digits d CROSS JOIN auxiliary_digits e WHERE e.n<5"));
  report::Request request{"report-p","aux-budget","hourly",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};
  auto read=[&]{auto source=MySqlReportRepository::connect(config,{});if(!source||!source.value()->beginSnapshot())return false;const auto frozen=source.value()->freeze(request);return frozen&&frozen.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool();};
  QVERIFY(read()); // 50001 acquired points, only p1 selected.
  q.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='report-r' AND point_id LIKE 'aux-budget-%'");q.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(q.exec());
  QVERIFY(!read()); // Exceeding 50000 policies disables recording visibility.
  QVERIFY(q.exec("UPDATE logical_points SET history_policy=NULL WHERE revision_id='report-r' AND point_id='aux-budget-49999'"));
  QVERIFY(read()); // Exactly 50000 selected policies remains enabled.
  auto samples=MySqlHistorySampleRepository::connect(config,{});QVERIFY(samples);
  QVERIFY2(q.exec("UPDATE logical_points SET iec104_inputs=JSON_ARRAY(JSON_OBJECT("
     "'bindingId',CONCAT('history-binding-',IF(point_id='p1',0,CAST(SUBSTRING(point_id,12) AS UNSIGNED)+1)),"
     "'channelId','channel','ioa',IF(point_id='p1',1,CAST(SUBSTRING(point_id,12) AS UNSIGNED)+2),"
     "'typeId',13,'enabled',CAST('true' AS JSON))) WHERE revision_id='report-r' AND history_policy IS NOT NULL"),
     qPrintable(q.lastError().text()));
  QVector<PowerComm::ForwardWire::RuntimePartitionInput> inputs;
  for(int i=0;i<50000;++i)inputs.append({i?QStringLiteral("aux-budget-%1").arg(i-1):QStringLiteral("p1"),
      QStringLiteral("history-binding-%1").arg(i),"channel"});
  const auto plan=PowerComm::ForwardWire::buildRuntimePartitionPlan("report-p","report-r","node",1,std::move(inputs));
  QVERIFY(plan);QCOMPARE(plan->partitions.size(),1);
  const auto partition=plan->partitions.first().partitionId;
  app::AppConfig::IdentitySettings settings;
  settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=config.databaseName;
  settings.mysql.username=config.username;settings.mysql.connectOptions=config.connectOptions;settings.mysql.allowEmptyPassword=true;
  const auto metrics=std::make_shared<app::PartitionHistoryMetrics>();
  const auto factory=app::createMySqlPartitionHistoryFactory(settings,std::make_shared<app::EnvironmentSecretProvider>(),metrics);
  const auto pipeline=factory(*plan);QVERIFY(pipeline);
  const auto at=report::midnight(request.fromDate);
  QElapsedTimer ingest;ingest.start();
  for(int base=0;base<50000;base+=500){
   realtime::PointPartitionBatch batch;
   batch.identity={"report-p","node","instance","report-r","history-50k"};batch.sessionEpoch=1;
   for(int i=base;i<base+500;++i){
    realtime::PointState point;
    point.pointId=i?QStringLiteral("aux-budget-%1").arg(i-1):QStringLiteral("p1");
    point.channelId="channel";point.bindingId=QStringLiteral("history-binding-%1").arg(i);
    point.sourceGeneration=1;point.value=double(i);
    point.quality.validity=realtime::Validity::Good;point.quality.freshness=realtime::Freshness::Fresh;
    point.receivedTime={at+120,0};
    batch.updates.append({quint64(i+1),point});
   }
   if(base==49500){
    QVERIFY2(q.exec("CREATE TRIGGER history_50k_failure BEFORE INSERT ON history_samples FOR EACH ROW "
       "IF NEW.stream_id='history-50k' AND NEW.sequence>=49501 THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='fixture failure'; END IF"),
       qPrintable(q.lastError().text()));
    QVERIFY(!(*pipeline)(partition,batch));
    QCOMPARE(metrics->samples.load(),quint64(49500));
    QCOMPARE(metrics->failures.load(),quint64(1));
    QVERIFY(q.exec("DROP TRIGGER history_50k_failure"));
   }
   QVERIFY((*pipeline)(partition,batch));
   QCOMPARE(metrics->samples.load(),quint64(base+500));
   if(base==49500){
    const auto restarted=factory(*plan);QVERIFY(restarted);
    QVERIFY((*restarted)(partition,batch));
   }
  }
  QVERIFY(q.exec("SELECT COUNT(*),COUNT(DISTINCT point_id) FROM history_samples WHERE stream_id='history-50k'"));
  QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),50000);QCOMPARE(q.value(1).toInt(),50000);q.finish();
  qInfo("50000 distinct history samples including fault/retry/replay: %lld ms",ingest.elapsed());
  const auto tail=samples.value()->query(u"report-p",u"aux-budget-49998",{at,0},{at+86400,0},8);
  QVERIFY(tail);QCOMPARE(tail.value().size(),1);QCOMPARE(std::get<double>(tail.value().first().point.value),49999.0);
  {
   auto source=MySqlReportRepository::connect(config,{});QVERIFY(source);QVERIFY(source.value()->beginSnapshot());
   request.pointIds={"aux-budget-49998"};
   const auto frozen=source.value()->freeze(request);QVERIFY(frozen);
   QVERIFY(frozen.value()["points"].toArray()[0].toObject()["historyEnabled"].toBool());
   int seen=0;const auto result=source.value()->scan(request,"aux-budget-49998",at+86400,
       [&](const auto &){++seen;return true;},[](const auto &){return true;},[]{return true;});
   QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QCOMPARE(seen,1);
  }
  QVERIFY(q.exec("DELETE FROM history_samples WHERE stream_id='history-50k'"));
  QVERIFY(q.exec("UPDATE logical_points SET iec104_inputs=NULL WHERE revision_id='report-r' AND point_id='p1'"));
  QVERIFY(q.exec("DELETE FROM logical_points WHERE revision_id='report-r' AND point_id LIKE 'aux-budget-%'"));
  request.pointIds={"p1"};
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
  const bool joint=qEnvironmentVariableIntValue("POWERCOMMSCADA_HISTORY_JOINT")==1;
  const bool monthly=joint||!qEnvironmentVariableIsEmpty("POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID");
  if (!monthly) {
  QSqlQuery setupQuery(sql);auto auxiliarySetup=project::emptyEngineeringSetup(u"report-p",u"auxiliary");auxiliarySetup["historyRecordingEnabled"]=true;
  setupQuery.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='report-r'");setupQuery.addBindValue(QJsonDocument(auxiliarySetup).toJson(QJsonDocument::Compact));QVERIFY(setupQuery.exec());
  }
  auto state=std::make_shared<AuthState>();auto now=QDateTime::currentDateTimeUtc();state->user.userId="report-user";state->user.username="admin";state->user.normalizedUsername="admin";state->user.displayName="测试";state->user.authzVersion=1;state->user.rowVersion=1;state->user.createdAtUtc=now;state->user.updatedAtUtc=now;auto issued=identity::SessionTokenService{}.issue(state->user,now);QVERIFY(issued);state->issued=*issued;identity::RoleBinding binding;binding.subjectId=state->user.userId;binding.roleId="report-role";binding.projectId="report-p";binding.scopeType=identity::ScopeType::Project;binding.scopeId="report-p";binding.permissions={"workspace.ops.enter","history.read","history.export","alarm.read","alarm.export","event.read","event.export"};state->grants={1,{binding}};
 identity::BoundedAuthenticationWorker auth([state](QString *){return std::make_unique<Auth>(state);});QVERIFY(auth.start());app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=config.databaseName;settings.mysql.username=config.username;settings.mysql.allowEmptyPassword=true;app::AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("https://report.test");app::ReportHttpApi api(auth,policy,settings,std::make_shared<app::EnvironmentSecretProvider>());
 auto call=[&](QString method,QString path,QJsonObject body={},QString query={}){transport::HttpRequest request;request.method=method;request.path=path;request.query=query;request.headers={{"cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+"="+state->issued.rawToken},{"origin","https://report.test"},{"content-type","application/json"},{"x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(state->issued.rawToken.toLatin1()))}};if(method=="POST")request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);auto f=api.handle(request);f.waitForFinished();return f.result();};
 if (monthly) {

  const auto rawAt=QDateTime::currentDateTimeUtc().addDays(-120).toSecsSinceEpoch();
  std::unique_ptr<MySqlRetentionTaskRepository> cleaner;
  std::unique_ptr<JointWriter> writer;
  QVector<qint64> cleanupMillis;
  int removed=0,blocked=0;
  bool cleanupFailed=false;
  QString cleanupError;
  QElapsedTimer cleanupClock;cleanupClock.start();
  constexpr int OldRows=9600;
  auto tickCleanup=[&]{
   if(!cleaner||cleanupFailed)return;
   QElapsedTimer lap;lap.start();
   auto tick=cleaner->automaticCleanup(QUuid::createUuid().toString(QUuid::WithoutBraces));
   if(!tick){cleanupFailed=true;cleanupError=tick.error().diagnosticCode;return;}
   const auto result=tick.value();
   if(result["state"]=="blocked"){
    if(result["reason"]=="persistentPin"||result["reason"]=="PERSISTENT_EXPORT_OR_BACKUP_PIN"||result["reason"]=="HISTORY_RETENTION_PINNED"){++blocked;return;}
    cleanupFailed=true;cleanupError=result["reason"].toString();return;
   }
   const auto count=result["deleted"].toInt();
   if(count){removed+=count;cleanupMillis.append(lap.elapsed());}
  };
  if(joint){
   QSqlQuery q(sql);
   auto setup=project::emptyEngineeringSetup(u"report-p",u"auxiliary");
   setup["historyRecordingEnabled"]=true;setup["historyAutoCleanupEnabled"]=true;setup["historyRetentionDays"]=90;
   q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('report-r',1,?) AS incoming "
             "ON DUPLICATE KEY UPDATE setup_json=incoming.setup_json");
   q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
   QVERIFY(q.exec("INSERT INTO iam_users VALUES('joint-actor','joint','joint','Joint report',1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
   QVERIFY(q.exec("INSERT INTO iam_project_users VALUES('report-p','joint-actor')"));
   QVERIFY(q.exec("INSERT INTO iam_roles VALUES('joint-role','Joint report',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
   QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) "
                "VALUES('joint-binding','human_user','joint-actor','joint-role','report-p','project','report-p',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
   for(const auto *key:{"project.publish","history.read","history.retention.manage","history.retention.execute"}){
    q.prepare("INSERT INTO iam_role_permissions VALUES('joint-role',?,UTC_TIMESTAMP(6))");q.addBindValue(key);QVERIFY(q.exec());
   }
   const equipment::ScopeAuthorization publisher{"joint-actor","05f81df4-5614-4a2d-9830-d439af255785",1,false,false,{},true};
   QVERIFY(sql.transaction());
   const auto publication=automatic_history::applyPublication(sql,u"report-p",u"report-r",{},publisher,true);
   QVERIFY2(publication,publication?"":qPrintable(publication.error().diagnosticCode));QVERIFY(sql.commit());
   auto worker=MySqlRetentionTaskRepository::connect(config,{});QVERIFY(worker);cleaner=worker.takeValue();
   const auto begun=cleaner->producerBegin("joint-producer");QVERIFY(begun);
   const auto ts=QDateTime::currentSecsSinceEpoch();
   QVERIFY(cleaner->producerBarrier(u"joint-producer",{ts,0}));
   QVERIFY(cleaner->producerAdvance(u"joint-producer",{ts,0},true));
   auto store=MySqlHistorySampleRepository::connect(config,{});QVERIFY(store);
   for(int base=0;base<OldRows;base+=400){
    QVector<history::HistorySample> batch;batch.reserve(400);
    for(int i=base;i<base+400;++i){
     history::HistorySample sample;
     sample.identity={"report-p","joint-node","joint-instance","report-r","joint-expired"};
     sample.sessionEpoch=1;sample.sequence=quint64(i+1);sample.point.pointId=QString("p1");
     sample.point.bindingId="binding";sample.point.channelId="channel";sample.point.sourceGeneration=1;
     sample.point.quality.validity=realtime::Validity::Good;sample.point.quality.freshness=realtime::Freshness::Fresh;
     sample.point.receivedTime={rawAt+i,0};sample.point.value=qint64(i);
     batch.append(std::move(sample));
    }
    auto saved=store.value()->appendBatch(batch);QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
   }
   tickCleanup();QVERIFY2(!cleanupFailed,qPrintable(cleanupError));
   QVERIFY(removed>0&&removed<OldRows);
   cleanupClock.restart();
   writer=std::make_unique<JointWriter>(config);
  }
  const auto operation = QStringLiteral("monthly-http-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  QStringList points;
  for (int i = 0; i < 100; ++i) points.append(QString("scale-%1").arg(i, 6, 10, QChar('0')));
  const auto from=denseMonthStart();
  const report::Request spec{"report-p", operation, "hourly", from, from.addDays(30), points, 5};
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
   if(joint&&task["state"]=="running")tickCleanup();
  } while (timer.elapsed() < 150000);
  QJsonObject measurement{{"operation",operation},{"state",task["state"]},{"errorCode",task["errorCode"]},
   {"observedMillis",timer.elapsed()},{"elapsedMillis",task["elapsedMillis"]},{"rowCount",task["rowCount"]},
   {"scannedRows",task["scannedRows"]},{"readBytes",task["readBytes"]}};
  qInfo().noquote() << "MONTHLY_HTTP" << QJsonDocument(measurement).toJson(QJsonDocument::Compact);
  QVERIFY2(task["state"] == "completed", qPrintable(task["errorCode"].toString()));
  QCOMPARE(task["rowCount"].toInt(),74400);
  const auto minutes=qEnvironmentVariableIntValue("POWERCOMMSCADA_REPORT_SAMPLE_MINUTES");
  QCOMPARE(task["scannedRows"].toString().toLongLong(),qint64(100)*((31*1440+qMax(1,minutes)-1)/qMax(1,minutes)));
  QVERIFY(task["elapsedMillis"].toString().toInt()<=120000);
  const auto lastPage = call("GET","/api/v1/reports/rows",{},query+"&offset=74300");
  QVERIFY2(lastPage.status == 200, lastPage.body.constData());
  QCOMPARE(QJsonDocument::fromJson(lastPage.body).object()["rows"].toArray().size(),100);
  if(joint){
   QVERIFY2(!cleanupFailed,qPrintable(cleanupError));QVERIFY(blocked>0);
   QElapsedTimer catchup;catchup.start();
   while(removed<OldRows&&catchup.elapsed()<35000&&!cleanupFailed){tickCleanup();QTest::qWait(1010);}
   const auto drained=catchup.elapsed();
   // Complete one minute-rate lap over all 50,000 distinct points, even if
   // a relatively sparse monthly fixture finishes quickly.
   while(writer->committed()<50000&&cleanupClock.elapsed()<95000)QTest::qWait(100);
   writer->stop();QVERIFY2(writer->error.isEmpty(),qPrintable(writer->error));
   QVERIFY2(!cleanupFailed,qPrintable(cleanupError));QCOMPARE(removed,OldRows);
   QVERIFY(writer->rows>=50000&&writer->batchMillis.size()>=200);
   QSqlQuery check(sql);
   QVERIFY(check.exec("SELECT COUNT(*),COUNT(DISTINCT point_id) FROM history_samples WHERE stream_id='joint-live'"));
   QVERIFY(check.next());QCOMPARE(check.value(0).toInt(),writer->rows);const auto distinct=check.value(1).toInt();QCOMPARE(distinct,50000);
   QVERIFY(check.exec("SELECT COUNT(*) FROM history_samples WHERE stream_id='joint-expired'"));QVERIFY(check.next());QCOMPARE(check.value(0).toInt(),0);
   const auto date=QDateTime::fromSecsSinceEpoch(rawAt+8*3600,Qt::UTC).date();
   report::Request gaps{"report-p","joint-gaps","statistics",date,date,{"p1"},5};
   auto body=report::requestJson(gaps);body["action"]="create";
   const auto start=call("POST","/api/v1/reports",body);QVERIFY2(start.status==200,start.body.constData());
   const QString gapQuery="projectId=report-p&operationId=joint-gaps";
   QJsonObject outcome;
   for(int i=0;i<250;++i){auto answer=call("GET","/api/v1/reports/task",{},gapQuery);QCOMPARE(answer.status,200);
    outcome=QJsonDocument::fromJson(answer.body).object();if(outcome["state"]!="queued"&&outcome["state"]!="running")break;QTest::qWait(20);}
   QCOMPARE(outcome["state"].toString(),QString("completed"));QCOMPARE(outcome["algorithmVersion"].toString(),QString("central-report-v3"));
   const auto web=call("GET","/api/v1/reports/rows",{},gapQuery);
   const auto print=call("GET","/api/v1/reports/print",{},gapQuery);
   QCOMPARE(web.status,200);QCOMPARE(print.status,200);
   const auto rows=QJsonDocument::fromJson(web.body).object()["rows"].toArray();
   QCOMPARE(rows,QJsonDocument::fromJson(print.body).object()["rows"].toArray());
   bool seen=false;for(auto v:rows){const auto row=v.toObject();if(row["date"]=="total"){
    seen=true;QCOMPARE(row["status"].toString(),QString("retainedGap"));QCOMPARE(row["retainedSlots"].toInt(),24);QCOMPARE(row["validSlots"].toInt(),0);
   }}
   QVERIFY(seen);
   const auto file=call("GET","/api/v1/reports/download",{},gapQuery);QCOMPARE(file.status,200);QVERIFY(file.body.startsWith("PK"));
   const auto workbook=qEnvironmentVariable("POWERCOMMSCADA_JOINT_XLSX");
   if(!workbook.isEmpty()){QFile f(workbook);QVERIFY(f.open(QIODevice::WriteOnly));QCOMPARE(f.write(file.body),file.body.size());}
   const auto p95=[](QVector<qint64> times){std::sort(times.begin(),times.end());return times.at((times.size()*95+99)/100-1);};
   qInfo().noquote()<<"HISTORY_JOINT"<<QJsonDocument(QJsonObject{{"writtenRows",writer->rows},{"distinctPoints",distinct},
    {"ingestBatchP95Ms",p95(writer->batchMillis)},{"ingestBatchMaxMs",*std::max_element(writer->batchMillis.begin(),writer->batchMillis.end())},
    {"expiredRowsRemoved",removed},{"cleanupWriteP95Ms",p95(cleanupMillis)},{"cleanupCatchupMs",drained},
    {"protectedAttempts",blocked},{"combinedMillis",cleanupClock.elapsed()}}).toJson(QJsonDocument::Compact);
  }

  return;
 }
 auto catalog=call("GET","/api/v1/reports/catalog",{},"projectId=report-p&kind=hourly");QVERIFY2(catalog.status==200,catalog.body.constData());QCOMPARE(QJsonDocument::fromJson(catalog.body).object()["points"].toArray().size(),1);
 auto selectedCatalog=call("GET","/api/v1/reports/catalog",{},"projectId=report-p&kind=hourly&selected=1");QVERIFY2(selectedCatalog.status==200,selectedCatalog.body.constData());QVERIFY(QJsonDocument::fromJson(selectedCatalog.body).object()["points"].toArray()[0].toObject()["historySelected"].toBool());
 QCOMPARE(call("GET","/api/v1/reports/catalog",{},"projectId=report-p&kind=hourly&selected=invalid").status,400);
 auto projects=call("GET","/api/v1/reports/catalog/projects",{},"kind=hourly");QVERIFY2(projects.status==200,projects.body.constData());QCOMPARE(QJsonDocument::fromJson(projects.body).object()["projects"].toArray().size(),1);
 for(const auto &kind:{"hourly","statistics","alarms","soe"}){QString op=QString("http-")+kind;QJsonObject body{{"schemaVersion",1},{"action","create"},{"projectId","report-p"},{"operationId",op},{"kind",kind},{"fromDate","2026-11-01"},{"throughDate","2026-11-01"},{"pointIds",QJsonArray{"p1"}},{"toleranceMinutes",5}};auto created=call("POST","/api/v1/reports",body);QVERIFY2(created.status==200,created.body.constData());QString query="projectId=report-p&operationId="+op;QJsonObject task;for(int i=0;i<300;++i){auto response=call("GET","/api/v1/reports/task",{},query);QVERIFY2(response.status==200,response.body.constData());task=QJsonDocument::fromJson(response.body).object();if(task["state"]!="queued"&&task["state"]!="running")break;QTest::qWait(20);}QVERIFY2(task["state"]=="completed",QJsonDocument(task).toJson().constData());QVERIFY(task["rowCount"].toInt()>0);if(QString(kind)=="hourly"||QString(kind)=="statistics"){auto result=call("GET","/api/v1/reports/rows",{},query+"&offset=0");QVERIFY2(result.status==200,result.body.constData());bool seen=false;for(const auto &row:QJsonDocument::fromJson(result.body).object()["rows"].toArray()){const auto value=row.toObject();if(QString(kind)=="hourly"&&value["status"]=="valid"&&value["value"].toObject()["value"]=="18446744073709551615")seen=true;if(QString(kind)=="statistics"&&value["validSlots"].toInt()>0)seen=true;}QVERIFY(seen);}if(QString(kind)=="soe"){auto response=call("GET","/api/v1/reports/rows",{},query+"&offset=0");QVERIFY2(response.status==200,response.body.constData());bool found=false;for(const auto &row:QJsonDocument::fromJson(response.body).object()["rows"].toArray())if(row.toObject()["evidence"].toObject()["eventId"]=="report-event")found=true;QVERIFY(found);}if(QString(kind)=="alarms"){auto response=call("GET","/api/v1/reports/rows",{},query+"&offset=0");QCOMPARE(response.status,200);bool replay=false;for(auto row:QJsonDocument::fromJson(response.body).object()["rows"].toArray())if(row.toObject()["origin"]=="replay")replay=true;QVERIFY(replay);}auto file=call("GET","/api/v1/reports/download",{},query);QCOMPARE(file.status,200);QVERIFY(file.body.startsWith("PK"));QCOMPARE(call("GET","/api/v1/reports/print",{},query).status,200);}

 // The earlier SOE task is a frozen snapshot. Clean the original through the
 // independent SOE policy, then require an explicit coverage row on a new task.
 {
  auto retention=MySqlHistoryRetentionRepository::connect(config,{});QVERIFY(retention);
  const history::HistoryRetentionAuthorizer authorize=[&]{
   return history::HistoryRetentionAuthorization{state->user.userId,state->issued.record.sessionId,1,true};
  };
  const history::HistoryRetentionKey key{"report-p","p1","soe"};
  auto configured=retention.value()->configure(key,0,true,1,authorize);
  QVERIFY2(configured,configured?"":qPrintable(configured.error().diagnosticCode));
  auto prepared=retention.value()->prepare(key,"report-soe-purge",1,authorize);
  QVERIFY2(prepared,prepared?"":qPrintable(prepared.error().diagnosticCode));
  auto purged=retention.value()->execute(u"report-p",u"report-soe-purge",authorize);
  QVERIFY2(purged,purged?"":qPrintable(purged.error().diagnosticCode));
  QCOMPARE(purged.value()["payload"].toObject()["deletedCount"].toString(),QString("1"));
  report::Request request{"report-p","post-cleanup-soe","soe",QDate(2026,11,1),QDate(2026,11,1),{"p1"},5};
  auto input=report::requestJson(request);input["action"]="create";
  const auto submitted=call("POST","/api/v1/reports",input);QCOMPARE(submitted.status,200);
  const QString query="projectId=report-p&operationId=post-cleanup-soe";
  QJsonObject task;
  for(int i=0;i<250;++i){const auto result=call("GET","/api/v1/reports/task",{},query);QCOMPARE(result.status,200);
   task=QJsonDocument::fromJson(result.body).object();if(task["state"]!="queued"&&task["state"]!="running")break;QTest::qWait(20);}
  QCOMPARE(task["state"].toString(),QString("completed"));QCOMPARE(task["rowCount"].toInt(),1);
  const auto newer=call("GET","/api/v1/reports/rows",{},query);QCOMPARE(newer.status,200);
  const auto row=QJsonDocument::fromJson(newer.body).object()["rows"].toArray().first().toObject();
  QCOMPARE(row["status"].toString(),QString("retainedGap"));QVERIFY(!row.contains("sourceTime"));QVERIFY(!row.contains("value"));
  QCOMPARE(row["evidence"].toObject()["gapThrough"].toString(),QString("2026-11-02 00:00:00"));
  const auto older=call("GET","/api/v1/reports/rows",{},"projectId=report-p&operationId=http-soe");QCOMPARE(older.status,200);
  const auto oldRows=QJsonDocument::fromJson(older.body).object()["rows"].toArray();QCOMPARE(oldRows.size(),1);
  QCOMPARE(oldRows.first().toObject()["evidence"].toObject()["eventId"].toString(),QString("report-event"));
 }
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
  const auto interval=qMax(1,qEnvironmentVariableIntValue("POWERCOMMSCADA_REPORT_SAMPLE_MINUTES"));
  QVERIFY(interval<=60);
  const int samplesPerPoint=(31*1440+interval-1)/interval;
  const auto day=denseMonthStart();const qint64 start=report::midnight(day);QElapsedTimer timer;timer.start();
  QSqlQuery q(sql);QVERIFY(q.exec("CREATE TABLE report_digits(n INT PRIMARY KEY)"));QVERIFY(q.exec("INSERT INTO report_digits VALUES(0),(1),(2),(3),(4),(5),(6),(7),(8),(9)"));
  QVERIFY2(q.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) SELECT 'report-r',CONCAT('scale-',LPAD(a.n+10*b.n+100*c.n+1000*d.n+10000*e.n,6,'0')),'analog',CONCAT('容量测点',a.n+10*b.n+100*c.n+1000*d.n+10000*e.n),'kV',1,NOW(),NOW() FROM report_digits a CROSS JOIN report_digits b CROSS JOIN report_digits c CROSS JOIN report_digits d CROSS JOIN report_digits e"),qPrintable(q.lastError().text()));
  {auto catalog=MySqlReportRepository::connect(config,{});QVERIFY(catalog);QVERIFY(catalog.value()->beginSnapshot());auto first=catalog.value()->catalog("report-p",{},{});QVERIFY(first);QCOMPARE(first.value()["points"].toArray().size(),500);auto last=catalog.value()->catalog("report-p",{},"scale-099999");QVERIFY(last);QCOMPARE(last.value()["points"].toArray().size(),1);QCOMPARE(last.value()["points"].toArray()[0].toObject()["pointId"].toString(),QString("scale-099999"));qInfo()<<"100k report catalog bounded/search checks passed, elapsed ms"<<timer.elapsed();}
  history::HistorySample sample;sample.identity={"report-p","scale-node","scale-instance","report-r","scale-stream"};sample.sessionEpoch=1;sample.point.bindingId="binding";sample.point.channelId="channel";sample.point.sourceGeneration=1;sample.point.quality.validity=realtime::Validity::Good;sample.point.quality.freshness=realtime::Freshness::Fresh;report::Request request{"report-p","scale-report","hourly",day,day.addDays(30),{},5};
  for(int point=0;point<100;++point){sample.point.pointId=QString("scale-%1").arg(point,6,10,QChar('0'));request.pointIds.append(sample.point.pointId);QVERIFY(sql.transaction());
   for(int minute=0;minute<31*1440;){QStringList placeholders;QVariantList binds;for(int n=0;n<500&&minute<31*1440;++n,minute+=interval){sample.sequence=quint64(point)*samplesPerPoint+minute/interval+1;sample.point.receivedTime={start+minute*60,0};sample.point.value=qint64(minute);QByteArray raw;QVERIFY(history::HistorySampleCodec::encode(sample,&raw));placeholders.append("('report-p','scale-node','scale-instance','scale-stream',1,?,'report-r',?,?,0,?)");binds.append(QString::number(sample.sequence));binds.append(sample.point.pointId);binds.append(sample.point.receivedTime.seconds);binds.append(raw);}q.prepare("INSERT INTO history_samples(project_id,node_id,instance_id,stream_id,session_epoch,sequence,config_revision,point_id,received_seconds,received_nanos,sample_bytes) VALUES "+placeholders.join(','));for(const auto &v:binds)q.addBindValue(v);QVERIFY2(q.exec(),qPrintable(q.lastError().text()));}
   QVERIFY(sql.commit());if(point%20==19)qInfo()<<"Report capacity seeded points"<<point+1<<"elapsed ms"<<timer.elapsed();
  }
  qInfo()<<"Report capacity seed rows"<<100*samplesPerPoint<<"milliseconds"<<timer.elapsed();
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
