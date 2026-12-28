#include "powercommscada/persistence/mysql/MySqlCalculationRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationBatchRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/persistence/mysql/MySqlForwardingRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/project/CalculationConfigurationPackageCodec.h"
#include "powercommscada/project/CalculationOperationPackageCodec.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>
#include <QUuid>
#include <algorithm>
#include "powercommscada/app/CalculationComposition.h"
#include "powercommscada/app/DerivedOutputCoordinator.h"
#include "powercommscada/app/CalculationHistoryWriter.h"
#include <QPromise>
#include <QScopeGuard>
#include <QThreadPool>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
class Fixture {
public:
    explicit Fixture(const MySqlProbeConfig &config):name("calc-fixture-"+QUuid::createUuid().toString(QUuid::WithoutBraces)),db(QSqlDatabase::addDatabase("QMYSQL",name)){
        db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);db.setUserName(config.username);
    }
    ~Fixture(){db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase(name);}
    quint64 counter(const QString &name) const {
        QSqlQuery query(db);
        if(!query.exec("SHOW GLOBAL STATUS LIKE '"+name+"'")||!query.next())return 0;
        return query.value(1).toULongLong();
    }
    QString name;QSqlDatabase db;
};
}
class MySqlCalculationTest final:public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void pollingConnectionsAreBoundedAndReconnectAfterFailure();
    void idleHistoryWatermarksReuseConnectionAndSealOnStop();
    void savesCasIdempotencyAuditAndUnknownCommit();
    void capacitySavePublishAndPackage();
    void rejectsBadSourceCrossPointUnitsAndChannelMutation();
    void referencedCalculatedOutputCannotDisappear();
    void publishedIsolationDraftInheritanceAndNonemptyPackageClone();
    void pureOutputArtifactKeepsRealOwnershipAndMultiNodeCommitClosed();
    void aggregatePublicationPersistsEveryAppliedAndHoldsReadiness();
    void calculatedHistoryMetadataPreservesPointErrors();
    void activeHistoryBatchesReuseSessionsAndRecover();
private:
    bool base(const QString &prefix);
    bool enableOutputHistory(QSqlDatabase &);
    project::CalculationConfiguration configuration()const;
    project::CalculationConfigurationRecord record(const project::CalculationConfiguration &c)const{
        const auto bytes=project::encodeCalculationConfiguration(c);return {c.projectId,c.revisionId,1,bytes,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256),{}};
    }
    MySqlProbeConfig m_config;QString m_project,m_revision,m_node,m_channel,m_source,m_output,m_error;
    quint64 m_version=0;
    std::unique_ptr<MySqlCalculationRepository> m_repository;
};
void MySqlCalculationTest::initTestCase(){
    m_config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!m_config.databaseName.startsWith("powercommscada_calculation_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("A disposable real calculation MySQL8 database is required");
    m_config.host="127.0.0.1";m_config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));m_config.username="root";
    auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=m_config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor="calculation-regression";options.backupConfirmed=true;auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));
}
bool MySqlCalculationTest::base(const QString &prefix){
    m_project=prefix+"-project";m_revision=prefix+"-draft";m_node=prefix+"-node";m_channel=prefix+"-input";m_source=prefix+"-source";m_output=prefix+"-output";m_version=1;m_error.clear();m_repository.reset();
    auto projects=MySqlProjectRepository::connect(m_config,{});if(!projects)return false;project::Project project;project.projectId=m_project;project.name="计算点实库验证";project.status=project::ProjectStatus::PendingActivation;auto p=projects.value()->create(project);if(!p){m_error=p.error().diagnosticCode;return false;}
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});if(!revisions)return false;project::ProjectRevision revision;revision.projectId=m_project;revision.revisionId=m_revision;auto r=revisions.value()->createDraft(revision,1,0);if(!r){m_error=r.error().diagnosticCode;return false;}
    auto channels=MySqlChannelRepository::connect(m_config,{});if(!channels)return false;project::Channel ch;ch.projectId=m_project;ch.revisionId=m_revision;ch.channelId=m_channel;ch.nodeId=m_node;ch.protocolId="iec104";ch.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="UTC";ch.iec104Client=settings;auto c=channels.value()->createInDraft(ch,m_version);if(!c){m_error=c.error().diagnosticCode;return false;}++m_version;
    auto points=MySqlLogicalPointRepository::connect(m_config,{});if(!points)return false;project::LogicalPoint point;point.projectId=m_project;point.revisionId=m_revision;point.pointId=m_source;point.name="原始电压";point.unit="kV";point.type=project::LogicalPointType::Analog;point.iec104Inputs.append({prefix+"-binding",m_channel,1,36,true});auto input=points.value()->createInDraft(point,m_version);if(!input){m_error=input.error().diagnosticCode;return false;}++m_version;point.pointId=m_output;point.name="计算电压";point.iec104Inputs.clear();auto output=points.value()->createInDraft(point,m_version);if(!output){m_error=output.error().diagnosticCode;return false;}++m_version;
    auto repo=MySqlCalculationRepository::connect(m_config,{});if(!repo)return false;m_repository=repo.takeValue();return true;
}
project::CalculationConfiguration MySqlCalculationTest::configuration()const{
    project::CalculationConfiguration c;c.projectId=m_project;c.revisionId=m_revision;rules::CalculationDefinition d;d.pointId=m_output;d.valueType=rules::CalculationValueType::Float64;d.unit="kV";d.maxSkewMillis=100;d.inputs.append({m_source,m_node,rules::CalculationValueType::Float64,"kV",1000});d.expression={{"op","ref"},{"pointId",m_source}};c.definitions.append(d);return c;
}
void MySqlCalculationTest::pollingConnectionsAreBoundedAndReconnectAfterFailure(){
    Fixture fixture(m_config);QVERIFY(fixture.db.open());
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=m_config.host;
    settings.mysql.port=m_config.port;settings.mysql.databaseName=m_config.databaseName;
    settings.mysql.username=m_config.username;settings.mysql.allowEmptyPassword=true;
    const auto secrets=std::make_shared<app::EnvironmentSecretProvider>();
    auto calculations=app::createMySqlCalculationLoader(settings,secrets);
    auto derived=app::createMySqlDerivedOutputLoader(settings,secrets);
    QThreadPool pool;pool.setMaxThreadCount(1);pool.setExpiryTimeout(-1);
    const auto cleanup=qScopeGuard([&]{pool.start([&]{calculations.resetWorkerState();derived.resetWorkerState();});pool.waitForDone();});
    const auto invoke=[&](auto &loader){
        using Result=decltype(loader());auto promise=std::make_shared<QPromise<Result>>();promise->start();auto future=promise->future();
        pool.start([promise,&loader]{promise->addResult(loader());promise->finish();});future.waitForFinished();return future.result();};
    const auto before=fixture.counter("Connections");
    for(int i=0;i<12;++i){auto loaded=invoke(calculations);QVERIFY(loaded);QVERIFY(loaded.value().isEmpty());
        auto outputs=invoke(derived);QVERIFY(outputs);QVERIFY(outputs.value().isEmpty());}
    // No configurations: one connection per loader; no IAM connections needed.
    QCOMPARE(fixture.counter("Connections")-before,quint64(2));
    QVector<quint64> ids;QSqlQuery connections(fixture.db);
    QVERIFY(connections.exec("SELECT PROCESSLIST_ID FROM performance_schema.threads WHERE TYPE='FOREGROUND' AND PROCESSLIST_USER='root' AND PROCESSLIST_ID<>CONNECTION_ID()"));
    while(connections.next())ids.append(connections.value(0).toULongLong());connections.finish();QCOMPARE(ids.size(),2);
    for(auto id:ids){QSqlQuery kill(fixture.db);QVERIFY(kill.exec(QStringLiteral("KILL CONNECTION %1").arg(id)));}
    QVERIFY(!invoke(calculations));QVERIFY(!invoke(derived));
    QVERIFY(invoke(calculations));QVERIFY(invoke(derived));
    QCOMPARE(fixture.counter("Connections")-before,quint64(4));
    pool.start([&]{calculations.resetWorkerState();derived.resetWorkerState();});pool.waitForDone();
    QCOMPARE(fixture.counter("Threads_connected"),quint64(1));
}
void MySqlCalculationTest::idleHistoryWatermarksReuseConnectionAndSealOnStop(){
    Fixture fixture(m_config);QVERIFY(fixture.db.open());
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=m_config.host;
    settings.mysql.port=m_config.port;settings.mysql.databaseName=m_config.databaseName;
    settings.mysql.username=m_config.username;settings.mysql.allowEmptyPassword=true;
    const auto before=fixture.counter("Connections");
    app::CalculationHistoryWriter writer(settings,std::make_shared<app::EnvironmentSecretProvider>());
    QTRY_VERIFY(writer.statistics()["durableStatusKnown"].toBool());QTest::qWait(2200);
    QCOMPARE(fixture.counter("Connections")-before,quint64(1));
    QSqlQuery connection(fixture.db);QVERIFY(connection.exec("SELECT PROCESSLIST_ID FROM performance_schema.threads WHERE TYPE='FOREGROUND' AND PROCESSLIST_USER='root' AND PROCESSLIST_ID<>CONNECTION_ID()"));
    QVERIFY(connection.next());const auto id=connection.value(0).toULongLong();connection.finish();
    QSqlQuery kill(fixture.db);QVERIFY(kill.exec(QStringLiteral("KILL CONNECTION %1").arg(id)));
    QTRY_COMPARE(fixture.counter("Connections")-before,quint64(2));
    QTRY_VERIFY(writer.statistics()["durableStatusKnown"].toBool());writer.stop();
    QCOMPARE(fixture.counter("Threads_connected"),quint64(1));
    QSqlQuery sealed(fixture.db);QVERIFY(sealed.exec("SELECT record_bytes FROM history_retention_producers"));QVERIFY(sealed.next());
    const auto state=QJsonDocument::fromJson(sealed.value(0).toByteArray()).object()["payload"].toObject();
    QCOMPARE(state["state"].toString(),QString("sealed"));QCOMPARE(state["pendingCount"].toString(),QString("0"));
}
void MySqlCalculationTest::capacitySavePublishAndPackage(){
    QVERIFY2(base("capacity"),qPrintable(m_error));
    Fixture fixture(m_config);QVERIFY(fixture.db.open());QVERIFY(fixture.db.transaction());QSqlQuery sql(fixture.db);
    sql.prepare("INSERT INTO logical_points (revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) SELECT revision_id,?,point_type,point_name,unit,1,created_at,updated_at FROM logical_points WHERE revision_id=? AND point_id=?");
    auto c=configuration();
    // Large enough to cross the former 2 MiB configuration CHECK.
    auto expression=c.definitions[0].expression;
    for(int depth=0;depth<3;++depth)expression={{"op","add"},{"args",QJsonArray{expression,expression}}};
    c.definitions[0].expression=expression;const auto first=c.definitions.first();
    for(int i=1;i<rules::Calculations::MaximumDefinitions;++i){
        auto d=first;d.pointId=QStringLiteral("capacity-output-%1").arg(i);c.definitions.append(d);
        sql.bindValue(0,d.pointId);sql.bindValue(1,m_revision);sql.bindValue(2,m_output);QVERIFY(sql.exec());sql.finish();
    }
    QVERIFY(fixture.db.commit());
    const auto original=record(c);QVERIFY(original.configurationJson.size()>2*1024*1024);
    const auto saved=m_repository->saveDraft(original,0,m_version,u"capacity-save",u"engineer");QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
    auto found=m_repository->find(m_project,m_revision);QVERIFY(found&&found.value());QCOMPARE(found.value()->configurationJson,original.configurationJson);
    const auto payload=project::CalculationConfigurationPackageCodec::encode(*found.value());QVERIFY(!payload.isEmpty());
    project::CalculationConfigurationRecord restored;QVERIFY(project::CalculationConfigurationPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(restored.configurationJson,original.configurationJson);
    auto extra=first;extra.pointId="capacity-overflow";c.definitions.append(extra);QVERIFY(project::encodeCalculationConfiguration(c).isEmpty());
    sql.prepare("UPDATE project_revisions SET revision_status='published',row_version=row_version+1 WHERE revision_id=?");sql.addBindValue(m_revision);QVERIFY(sql.exec());sql.finish();
    sql.prepare("UPDATE projects SET active_revision_id=?,project_status='active' WHERE project_id=?");sql.addBindValue(m_revision);sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();
    const auto published=m_repository->findPublished(m_project);QVERIFY(published&&published.value());QCOMPARE(published.value()->configurationJson,original.configurationJson);
}
void MySqlCalculationTest::savesCasIdempotencyAuditAndUnknownCommit(){
    QVERIFY2(base("atomic"),qPrintable(m_error));const auto initial=record(configuration());const auto originalVersion=m_version;auto saved=m_repository->saveDraft(initial,0,m_version,u"first",u"engineer",[]{return true;});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));++m_version;QCOMPARE(saved.value().configurationRowVersion,quint64(1));QCOMPARE(saved.value().revisionRowVersion,m_version);QVERIFY(!m_repository->findPublished(m_project).value());
    auto replay=m_repository->saveDraft(initial,0,originalVersion,u"first",u"engineer");QVERIFY(replay&&replay.value().replayed);QCOMPARE(replay.value().contentSha256,saved.value().contentSha256);
    auto changed=configuration();changed.definitions[0].maxSkewMillis=101;const auto candidate=record(changed);auto rejected=m_repository->saveDraft(candidate,0,originalVersion,u"first",u"engineer");QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QString("CALCULATION_OPERATION_CONFLICT"));rejected=m_repository->saveDraft(candidate,0,m_version,u"cas",u"engineer");QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::Conflict);
    rejected=m_repository->saveDraft(candidate,1,m_version,u"revoked",u"engineer",[]{return false;});QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::PermissionDenied);QVERIFY(!m_repository->findOperation(m_project,u"revoked").value());
    Fixture fixture(m_config);QVERIFY(fixture.db.open());QSqlQuery sql(fixture.db);QVERIFY(sql.exec("CREATE TRIGGER calculation_audit_failure BEFORE INSERT ON project_calculation_operations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected failure'"));rejected=m_repository->saveDraft(candidate,1,m_version,u"audit-failure",u"engineer");QVERIFY(!rejected);QVERIFY(!m_repository->findOperation(m_project,u"audit-failure").value());QVERIFY(sql.exec("DROP TRIGGER calculation_audit_failure"));sql.finish();
    bool killed=false;int checks=0;auto loseCommit=[&]{if(++checks<2)return true;for(const auto &name:QSqlDatabase::connectionNames())if(name.startsWith("powercommscada-calculation-")){auto db=QSqlDatabase::database(name,false);QSqlQuery id(db);if(!id.exec("SELECT CONNECTION_ID()")||!id.next())return false;const auto connection=id.value(0).toULongLong();id.finish();QSqlQuery kill(fixture.db);killed=kill.exec(QStringLiteral("KILL CONNECTION %1").arg(connection));return killed;}return false;};
    rejected=m_repository->saveDraft(candidate,1,m_version,u"unknown",u"engineer",loseCommit);QVERIFY(killed);QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::CommitResultUnknown);m_repository.reset();auto reopened=MySqlCalculationRepository::connect(m_config,{});QVERIFY(reopened);m_repository=reopened.takeValue();QVERIFY(!m_repository->findOperation(m_project,u"unknown").value());auto unchanged=m_repository->find(m_project,m_revision);QVERIFY(unchanged&&unchanged.value());QCOMPARE(unchanged.value()->rowVersion,quint64(1));QCOMPARE(unchanged.value()->sha256,initial.sha256);
    const auto committed=m_repository->findOperation(m_project,u"first");QVERIFY(committed&&committed.value());QCOMPARE(committed.value()->configurationRowVersion,quint64(1));
}
void MySqlCalculationTest::rejectsBadSourceCrossPointUnitsAndChannelMutation(){
    QVERIFY2(base("source"),qPrintable(m_error));auto c=configuration();auto bad=c;bad.definitions[0].inputs[0].nodeId="foreign-node";QVERIFY(!m_repository->saveDraft(record(bad),0,m_version,u"bad-node",u"engineer"));bad=c;bad.definitions[0].inputs[0].pointId="foreign-point";bad.definitions[0].expression["pointId"]="foreign-point";QVERIFY(!m_repository->saveDraft(record(bad),0,m_version,u"bad-point",u"engineer"));bad=c;bad.definitions[0].inputs[0].unit="A";bad.definitions[0].unit="A";QVERIFY(!m_repository->saveDraft(record(bad),0,m_version,u"bad-unit",u"engineer"));bad=c;bad.definitions[0].valueType=rules::CalculationValueType::Int64;bad.definitions[0].inputs[0].valueType=rules::CalculationValueType::Int64;auto invalid=m_repository->saveDraft(record(bad),0,m_version,u"wrong-value-family",u"engineer");QVERIFY(!invalid);QCOMPARE(invalid.error().diagnosticCode,QString("CALCULATION_INPUT_VALUE_TYPE_INVALID"));
    auto otherProjects=MySqlProjectRepository::connect(m_config,{});QVERIFY(otherProjects);project::Project otherProject;otherProject.projectId="foreign-project";otherProject.name="另一工程";otherProject.status=project::ProjectStatus::PendingActivation;QVERIFY(otherProjects.value()->create(otherProject));
    auto otherRevisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(otherRevisions);project::ProjectRevision otherRevision;otherRevision.projectId=otherProject.projectId;otherRevision.revisionId="foreign-draft";QVERIFY(otherRevisions.value()->createDraft(otherRevision,1,0));
    auto otherPoints=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(otherPoints);project::LogicalPoint otherPoint;otherPoint.projectId=otherProject.projectId;otherPoint.revisionId=otherRevision.revisionId;otherPoint.pointId="actual-foreign-point";otherPoint.name="另一工程真实点";otherPoint.type=project::LogicalPointType::Analog;otherPoint.unit="kV";QVERIFY(otherPoints.value()->createInDraft(otherPoint,1));
    bad=c;bad.definitions[0].inputs[0].pointId=otherPoint.pointId;bad.definitions[0].expression["pointId"]=otherPoint.pointId;const auto foreign=m_repository->saveDraft(record(bad),0,m_version,u"actual-cross-project",u"engineer");QVERIFY(!foreign);QCOMPARE(foreign.error().diagnosticCode,QString("CALCULATION_INPUT_POINT_INVALID"));
    auto before=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(before);auto output=before.value()->find(m_revision,m_output);QVERIFY(output&&output.value());auto disabled=*output.value();disabled.iec104Inputs.append({"disabled-output-source",m_channel,2,36,false});auto updated=before.value()->updateInDraft(disabled,m_version,output.value()->rowVersion);QVERIFY(updated);++m_version;auto duplicate=m_repository->saveDraft(record(c),0,m_version,u"disabled-source-output",u"engineer");QVERIFY(!duplicate);QCOMPARE(duplicate.error().diagnosticCode,QString("CALCULATION_DUPLICATE_SOURCE"));disabled.iec104Inputs.clear();updated=before.value()->updateInDraft(disabled,m_version,updated.value().rowVersion);QVERIFY(updated);++m_version;
    auto saved=m_repository->saveDraft(record(c),0,m_version,u"valid",u"engineer");QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));++m_version;
    auto points=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(points);auto p=points.value()->find(m_revision,m_source);QVERIFY(p&&p.value());auto unitChanged=*p.value();unitChanged.unit="A";QVERIFY(!points.value()->updateInDraft(unitChanged,m_version,p.value()->rowVersion));auto typeChanged=*p.value();typeChanged.iec104Inputs[0].typeId=35;QVERIFY(!points.value()->updateInDraft(typeChanged,m_version,p.value()->rowVersion));
    auto sourceDeletion=points.value()->deleteInDraft(m_project,m_revision,m_source,m_version,p.value()->rowVersion);QVERIFY(!sourceDeletion);QCOMPARE(sourceDeletion.error().diagnosticCode,QString("POINT_REFERENCED"));
    auto channels=MySqlChannelRepository::connect(m_config,{});QVERIFY(channels);auto ch=channels.value()->find(m_revision,m_channel);QVERIFY(ch&&ch.value());auto moved=*ch.value();moved.nodeId="other-node";QVERIFY(!channels.value()->updateInDraft(moved,m_version,ch.value()->rowVersion));moved=*ch.value();moved.enabled=false;QVERIFY(!channels.value()->updateInDraft(moved,m_version,ch.value()->rowVersion));QVERIFY(!channels.value()->deleteInDraft(m_project,m_revision,m_channel,m_version,ch.value()->rowVersion));
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);auto source=revisions.value()->loadDraftRuntimeModelSource(m_revision);QVERIFY(source&&source.value().calculations);QCOMPARE(source.value().revision.rowVersion,m_version);QCOMPARE(source.value().calculations->definitions.size(),1);
}
void MySqlCalculationTest::referencedCalculatedOutputCannotDisappear(){
    QVERIFY2(base("reference"),qPrintable(m_error));auto c=configuration();QVERIFY(m_repository->saveDraft(record(c),0,m_version,u"calculation",u"engineer"));++m_version;
    project::ForwardingConfiguration f;f.projectId=m_project;project::ForwardingDestination d;d.destinationId="upper";d.name="上级UDP";d.nodeId=m_node;d.enabled=true;d.protocol=project::ForwardingProtocol::UdpSender;d.udpSender=project::ForwardingUdpSenderSettings{};d.udpSender->remoteAddress="127.0.0.1";d.udpSender->remotePort=9000;f.destinations.append(d);project::ForwardingMapping m;m.mappingId="calculated-map";m.destinationId=d.destinationId;m.sourcePointId=m_output;m.sourceKind="calculated";m.expectedPointType=project::LogicalPointType::Analog;m.enabled=true;m.udpAddress=project::ForwardingUdpAddress{"calculated.voltage"};f.mappings.append(m);const auto bytes=project::encodeForwardingConfiguration(f);QVERIFY(!bytes.isEmpty());project::ForwardingConfigurationRecord fr{m_project,m_revision,1,bytes,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)};auto forwarding=MySqlForwardingRepository::connect(m_config,{});QVERIFY(forwarding);auto stored=forwarding.value()->saveDraft(fr,0,m_version,u"forward-calculated",u"engineer");QVERIFY2(stored,stored?"":qPrintable(stored.error().diagnosticCode));++m_version;
    c.definitions.clear();auto removed=m_repository->saveDraft(record(c),1,m_version,u"delete-referenced",u"engineer");QVERIFY(!removed);QCOMPARE(removed.error().diagnosticCode,QString("FORWARDING_CALCULATION_INVALID"));QVERIFY(!m_repository->findOperation(m_project,u"delete-referenced").value());QCOMPARE(m_repository->find(m_project,m_revision).value()->rowVersion,quint64(1));
}
void MySqlCalculationTest::publishedIsolationDraftInheritanceAndNonemptyPackageClone(){
    QVERIFY2(base("package"),qPrintable(m_error));auto c=configuration();QVERIFY(m_repository->saveDraft(record(c),0,m_version,u"seed",u"engineer"));++m_version;Fixture fixture(m_config);QVERIFY(fixture.db.open());QSqlQuery sql(fixture.db);sql.prepare("UPDATE project_revisions SET revision_status='published',row_version=row_version+1 WHERE revision_id=?");sql.addBindValue(m_revision);QVERIFY(sql.exec());sql.finish();sql.prepare("UPDATE projects SET active_revision_id=?,project_status='active',row_version=row_version+1 WHERE project_id=?");sql.addBindValue(m_revision);sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();auto published=m_repository->findPublished(m_project);QVERIFY(published&&published.value());QCOMPARE(published.value()->configurationJson,record(c).configurationJson);
    auto projects=MySqlProjectRepository::connect(m_config,{});QVERIFY(projects);auto p=projects.value()->findById(m_project);QVERIFY(p&&p.value());auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);project::ProjectRevision next;next.projectId=m_project;next.revisionId="package-inherited";next.basedOnRevisionId=m_revision;auto draft=revisions.value()->createDraft(next,p.value()->rowVersion,m_version+1);QVERIFY2(draft,draft?"":qPrintable(draft.error().diagnosticCode));auto inherited=m_repository->find(m_project,next.revisionId);QVERIFY(inherited&&inherited.value());project::CalculationConfiguration copy;QVERIFY(project::decodeCalculationConfiguration(inherited.value()->configurationJson,&copy));QCOMPARE(copy.revisionId,next.revisionId);QCOMPARE(copy.definitions[0].pointId,m_output);QCOMPARE(copy.definitions[0].inputs[0].pointId,m_source);QCOMPARE(copy.definitions[0].expression,c.definitions[0].expression);QVERIFY(!m_repository->findOperation(m_project,u"copied-operation").value());
    const auto payload=project::CalculationConfigurationPackageCodec::encode(*inherited.value());QVERIFY(!payload.isEmpty());project::ReferenceRewriteMap rewrites;rewrites.add(u"project",m_project,u"clone-project");rewrites.add(u"projectRevision",next.revisionId,u"clone-draft");rewrites.add(u"logicalPoint",m_source,u"clone-source");rewrites.add(u"logicalPoint",m_output,u"clone-output");rewrites.add(u"forwardNode",m_node,u"clone-node");project::CalculationConfigurationRecord cloned;QString error;QVERIFY2(project::CalculationConfigurationPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,rewrites,&cloned,&error),qPrintable(error));QVERIFY(project::decodeCalculationConfiguration(cloned.configurationJson,&copy));QCOMPARE(copy.projectId,QString("clone-project"));QCOMPARE(copy.revisionId,QString("clone-draft"));QCOMPARE(copy.definitions[0].pointId,QString("clone-output"));QCOMPARE(copy.definitions[0].inputs[0].pointId,QString("clone-source"));QCOMPARE(copy.definitions[0].inputs[0].nodeId,QString("clone-node"));QCOMPARE(copy.definitions[0].expression["pointId"],QJsonValue("clone-source"));QCOMPARE(cloned.rowVersion,quint64(1));
    auto snapshot=MySqlPackageSnapshotRepository::connect(m_config,{});QVERIFY(snapshot);int count=0;auto captured=snapshot.value()->captureInstance([&](QStringView participant,QByteArrayView row,QString *reason){if(participant!=u"project.calculationConfiguration")return true;project::CalculationConfigurationRecord capturedRecord;if(!project::CalculationConfigurationPackageCodec::decode(row,project::ProjectPackageImportMode::BackupRestore,{},&capturedRecord,reason))return false;++count;return true;});QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QVERIFY(count>=2);
}

void MySqlCalculationTest::pureOutputArtifactKeepsRealOwnershipAndMultiNodeCommitClosed()
{
    QVERIFY2(base("pure-output"),qPrintable(m_error));
    const auto stored=m_repository->saveDraft(record(configuration()),0,m_version,u"pure-calc",u"engineer");
    QVERIFY2(stored,stored?"":qPrintable(stored.error().diagnosticCode));++m_version;
    project::ForwardingConfiguration forwarding;forwarding.projectId=m_project;
    project::ForwardingDestination destination;destination.destinationId="pure-upper";destination.name="纯输出UDP";destination.nodeId="pure-target-node";destination.enabled=true;destination.protocol=project::ForwardingProtocol::UdpSender;destination.qualityLossPolicy=project::ForwardingQualityLossPolicy::AllowWithDiagnostic;destination.udpSender=project::ForwardingUdpSenderSettings{};destination.udpSender->remoteAddress="127.0.0.1";destination.udpSender->remotePort=9001;forwarding.destinations.append(destination);
    project::ForwardingMapping mapping;mapping.mappingId="pure-map";mapping.destinationId=destination.destinationId;mapping.sourcePointId=m_output;mapping.sourceKind="calculated";mapping.expectedPointType=project::LogicalPointType::Analog;mapping.enabled=true;mapping.udpAddress=project::ForwardingUdpAddress{"pure.calculated.voltage"};forwarding.mappings.append(mapping);
    const auto bytes=project::encodeForwardingConfiguration(forwarding);QVERIFY(!bytes.isEmpty());
    project::ForwardingConfigurationRecord input{m_project,m_revision,1,bytes,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)};
    auto configurations=MySqlForwardingRepository::connect(m_config,{});QVERIFY(configurations);
    const auto saved=configurations.value()->saveDraft(input,0,m_version,u"pure-forward",u"engineer");QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));++m_version;
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);
    integration::forward_::FrameworkAppRuntimeModelBuilder builder;project::DraftRuntimeModelService models(*revisions.value(),builder);
    const auto model=models.buildForNode(m_revision,m_version,destination.nodeId);QVERIFY2(model,model?"":qPrintable(model.error().diagnosticCode));
    const auto object=QJsonDocument::fromJson(model.value().modelJson).object();QCOMPARE(object["channels"].toArray().size(),1);
    for(const auto &v:object["bindings"].toArray())QCOMPARE(v.toObject()["mode"],QJsonValue(1));
    QHash<QString,integration::forward_::PublishedInputBinding> bindings;QVERIFY(integration::forward_::FrameworkAppRuntimeModelValidator{}.inputBindings(model.value().modelJson,&bindings));QVERIFY(bindings.isEmpty());
    auto artifacts=MySqlNodeRuntimeArtifactRepository::connect(m_config,{});QVERIFY(artifacts);
    auto corrupt=model.value();corrupt.modelSha256=QByteArray(64,'0');QVERIFY(!artifacts.value()->saveFromDraft(corrupt,0));
    corrupt=model.value();corrupt.nodeId="unrelated-node";QVERIFY(!artifacts.value()->saveFromDraft(corrupt,0));
    corrupt=model.value();auto changed=object;auto extension=changed["scadaDerivedInputs"].toObject();auto routes=extension["routes"].toArray();auto route=routes[0].toObject();route["definitionSha256"]=QString(64,'0');routes[0]=route;extension["routes"]=routes;changed["scadaDerivedInputs"]=extension;corrupt.modelJson=QJsonDocument(changed).toJson(QJsonDocument::Compact);corrupt.modelSha256=QCryptographicHash::hash(corrupt.modelJson,QCryptographicHash::Sha256).toHex();
    const auto rejectedDigest=artifacts.value()->saveFromDraft(corrupt,0);QVERIFY(!rejectedDigest);QCOMPARE(rejectedDigest.error().diagnosticCode,QString("FORWARDING_ARTIFACT_AUTHORITY_MISMATCH"));
    corrupt=model.value();changed=object;changed.remove("scadaDerivedInputs");for(const auto &key:{"points","channels","bindings","mappings","mappingGroups","forwardRules"})changed[key]=QJsonArray{};corrupt.modelJson=QJsonDocument(changed).toJson(QJsonDocument::Compact);corrupt.modelSha256=QCryptographicHash::hash(corrupt.modelJson,QCryptographicHash::Sha256).toHex();QVERIFY(!artifacts.value()->saveFromDraft(corrupt,0));
    const auto artifact=artifacts.value()->saveFromDraft(model.value(),0);QVERIFY2(artifact,artifact?"":qPrintable(artifact.error().diagnosticCode));
    auto tasks=MySqlPublicationTaskRepository::connect(m_config,{});QVERIFY(tasks);
    const auto pending=tasks.value()->createPending(u"pure-output-task",artifact.value(),u"engineer",{},true);QVERIFY2(pending,pending?"":qPrintable(pending.error().diagnosticCode));
    // Persisted-state fixture, not a remote Applied receipt. Even with a
    // candidate node-applied state, the real input node must not disappear
    // from the project-wide publication set to make this a single-node task.
    Fixture fixture(m_config);QVERIFY(fixture.db.open());QSqlQuery sql(fixture.db);QVERIFY(sql.exec("UPDATE project_publication_tasks SET task_status='node_applied_pending_commit' WHERE publication_id='pure-output-task'"));sql.finish();
    const auto commit=tasks.value()->commitAppliedSingleNode(u"pure-output-task",pending.value().rowVersion,2,m_revision);QVERIFY(!commit);QCOMPARE(commit.error().code,DbErrorCode::Conflict);
    const auto retained=tasks.value()->find(u"pure-output-task");QVERIFY(retained&&retained.value());QCOMPARE(retained.value()->status,project::PublicationTaskStatus::NodeAppliedPendingCommit);
    const auto draft=revisions.value()->findById(m_revision);QVERIFY(draft&&draft.value());QCOMPARE(draft.value()->status,project::ProjectRevisionStatus::Draft);
    // Separate inert read fixture for the startup artifact loader; it does
    // not execute a multi-node publication or establish a trusted safety graph.
    sql.prepare("UPDATE projects SET project_status='active',active_revision_id=? WHERE project_id=?");sql.addBindValue(m_revision);sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();
    sql.prepare("UPDATE project_revisions SET revision_status='published' WHERE revision_id=?");sql.addBindValue(m_revision);QVERIFY(sql.exec());sql.finish();QVERIFY(sql.exec("UPDATE project_publication_tasks SET task_status='completed' WHERE publication_id='pure-output-task'"));sql.finish();
    const auto published=m_repository->publishedDerivedArtifacts();QVERIFY2(published,published?"":qPrintable(published.error().diagnosticCode));QVERIFY(std::any_of(published.value().cbegin(),published.value().cend(),[&](const auto &row){return row.projectId==m_project&&row.nodeId==destination.nodeId;}));
    changed=object;changed["tampered"]=true;sql.prepare("UPDATE project_node_runtime_artifacts SET model_json=? WHERE revision_id=? AND node_id=?");sql.addBindValue(QJsonDocument(changed).toJson(QJsonDocument::Compact));sql.addBindValue(m_revision);sql.addBindValue(destination.nodeId);QVERIFY(sql.exec());sql.finish();
    const auto badRead=m_repository->publishedDerivedArtifacts();QVERIFY(!badRead);QCOMPARE(badRead.error().diagnosticCode,QString("DERIVED_ARTIFACT_DIGEST_INVALID"));
    sql.prepare("UPDATE project_node_runtime_artifacts SET model_json=? WHERE revision_id=? AND node_id=?");sql.addBindValue(model.value().modelJson);sql.addBindValue(m_revision);sql.addBindValue(destination.nodeId);QVERIFY(sql.exec());sql.finish();
}
void MySqlCalculationTest::aggregatePublicationPersistsEveryAppliedAndHoldsReadiness()
{
    QVERIFY2(base("aggregate"),qPrintable(m_error));
    auto channels=MySqlChannelRepository::connect(m_config,{});QVERIFY(channels);
    project::Channel channel;channel.projectId=m_project;channel.revisionId=m_revision;channel.channelId="aggregate-second-channel";channel.nodeId="aggregate-z-node";channel.protocolId="iec104";channel.enabled=true;channel.iec104Client=project::Iec104ClientSettings{};channel.iec104Client->remoteAddress="127.0.0.1";channel.iec104Client->port=2405;channel.iec104Client->stationTimeZone="UTC";
    QVERIFY(channels.value()->createInDraft(channel,m_version));++m_version;
    auto points=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(points);project::LogicalPoint second;second.projectId=m_project;second.revisionId=m_revision;second.pointId="aggregate-second-source";second.name="第二温度";second.unit="kV";second.type=project::LogicalPointType::Analog;second.iec104Inputs={{"aggregate-second-binding",channel.channelId,2,36,true}};QVERIFY(points.value()->createInDraft(second,m_version));++m_version;
    auto calculation=configuration();calculation.definitions[0].inputs.append({second.pointId,channel.nodeId,rules::CalculationValueType::Float64,"kV",1000});calculation.definitions[0].expression={{"op","max"},{"args",QJsonArray{QJsonObject{{"op","ref"},{"pointId",m_source}},QJsonObject{{"op","ref"},{"pointId",second.pointId}}}}};
    const auto calculated=m_repository->saveDraft(record(calculation),0,m_version,u"aggregate-calculation",u"batch-engineer");QVERIFY2(calculated,calculated?"":qPrintable(calculated.error().diagnosticCode));++m_version;
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);integration::forward_::FrameworkAppRuntimeModelBuilder builder;project::DraftRuntimeModelService modelService(*revisions.value(),builder);auto artifacts=MySqlNodeRuntimeArtifactRepository::connect(m_config,{});QVERIFY(artifacts);
    for(const auto &node:{m_node,channel.nodeId}){const auto model=modelService.buildForNode(m_revision,m_version,node);QVERIFY2(model,model?"":qPrintable(model.error().diagnosticCode));const auto saved=artifacts.value()->saveFromDraft(model.value(),0);QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));}
    identity::UserAccount user;user.userId="batch-engineer";user.username="batchengineer";user.normalizedUsername=user.username;user.displayName="批次工程师";user.createdAtUtc=user.updatedAtUtc=QDateTime::currentDateTimeUtc();auto issued=identity::SessionTokenService{}.issue(user,user.createdAtUtc);QVERIFY(issued);
    Fixture fixture(m_config);QVERIFY(fixture.db.open());QSqlQuery sql(fixture.db);QVERIFY(sql.exec("SET time_zone='+00:00'"));
    QVERIFY(sql.exec("INSERT INTO iam_users VALUES('batch-engineer','batchengineer','batchengineer','批次工程师',1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));sql.finish();
    sql.prepare("INSERT INTO iam_password_credentials VALUES('batch-engineer',?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");sql.addBindValue(identity::PasswordHasher::algorithmId());sql.addBindValue(identity::PasswordHasher::formatVersion());sql.addBindValue(600000);sql.addBindValue(QByteArray(16,'s'));sql.addBindValue(QByteArray(32,'h'));sql.addBindValue("identity.password.pepper.v1");QVERIFY(sql.exec());sql.finish();
    sql.prepare("INSERT INTO iam_project_users VALUES(?,'batch-engineer')");sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();QVERIFY(sql.exec("INSERT INTO iam_roles VALUES('batch-role','聚合发布',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));sql.finish();
    const QSet<QString> permissions{"workspace.engineering.enter","project.publish","project.activate","point.read","project.read"};for(const auto &permission:permissions){sql.prepare("INSERT INTO iam_role_permissions VALUES('batch-role',?,UTC_TIMESTAMP(6))");sql.addBindValue(permission);QVERIFY(sql.exec());sql.finish();}
    sql.prepare("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES('batch-binding','human_user','batch-engineer','batch-role',?,'project',?,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'exact_v1')");sql.addBindValue(m_project);sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();
    sql.prepare("INSERT INTO iam_sessions(session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,row_version) VALUES(?,'batch-engineer',?,1,?,?,?,?,1)");sql.addBindValue(issued->record.sessionId);sql.addBindValue(issued->record.tokenHash);sql.addBindValue(issued->record.createdAtUtc);sql.addBindValue(issued->record.lastActivityAtUtc);sql.addBindValue(issued->record.idleExpiresAtUtc);sql.addBindValue(issued->record.absoluteExpiresAtUtc);QVERIFY(sql.exec());sql.finish();
    const auto current=[&]{identity::CurrentSessionResult auth;auth.outcome=identity::CurrentSessionOutcome::Success;auth.evaluatedAtUtc=QDateTime::currentDateTimeUtc();identity::CurrentSessionSuccess success;success.user=user;success.session=issued->record;success.authorization.authzVersion=1;identity::RoleBinding binding;binding.subjectId=user.userId;binding.roleId="batch-role";binding.projectId=m_project;binding.scopeType=identity::ScopeType::Project;binding.scopeId=m_project;binding.permissions=permissions;success.authorization.bindings.append(binding);auth.success=success;return auth;};
    auto batches=MySqlPublicationBatchRepository::connect(m_config,{});QVERIFY(batches);const auto source=batches.value()->sources(m_project,m_revision);QVERIFY2(source,source?"":qPrintable(source.error().diagnosticCode));QCOMPARE(source.value()["nodes"].toArray().size(),2);
    project::PublicationBatchCreate request;request.projectId=m_project;request.revisionId=m_revision;request.batchId="aggregate-batch";request.operationId="aggregate-create";request.expectedProjectRowVersion=source.value()["projectRowVersion"].toString().toULongLong();request.expectedRevisionRowVersion=m_version;for(const auto &v:source.value()["nodes"].toArray()){const auto node=v.toObject();request.nodes.append({node["nodeId"].toString(),node["artifactRowVersion"].toString().toULongLong()});}
    // Simulate an imported scene that has lost its destination. No node
    // artifact references this drawing, so only the station gate can catch it.
    const QJsonObject link{{"id","nav"},{"kind","rectangle"},{"x",10},{"y",10},{"width",80},{"height",30},
        {"rotation",0},{"layer",1},{"templateVersion",1},{"stroke","#00cc88"},{"fill","none"},
        {"strokeWidth",2},{"text",""},{"linkScreenId","missing"}};
    const QJsonObject broken{{"schemaVersion",1},{"projectId",m_project},{"screenId","main"},{"name","接线图"},
        {"width",1200},{"height",800},{"background","#101827"},{"gridSize",10},
        {"elements",QJsonArray{link}},{"resources",QJsonArray{}}};
    const auto insertBroken=[&]{
        sql.prepare("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES(?,'main',1,?)");
        sql.addBindValue(m_revision);sql.addBindValue(QJsonDocument(broken).toJson(QJsonDocument::Compact));
        const bool ok=sql.exec();sql.finish();return ok;
    };
    const auto removeBroken=[&]{
        sql.prepare("DELETE FROM project_screen_scenes WHERE revision_id=? AND screen_id='main'");
        sql.addBindValue(m_revision);
        const bool ok=sql.exec()&&sql.numRowsAffected()==1;sql.finish();return ok;
    };
    QVERIFY(insertBroken());
    const auto brokenSource=batches.value()->sources(m_project,m_revision);QVERIFY(!brokenSource);
    QCOMPARE(brokenSource.error().diagnosticCode,QString("SCREEN_PUBLICATION_LINK_INVALID"));
    const auto brokenCreate=batches.value()->create(request,current());QVERIFY(!brokenCreate);
    QCOMPARE(brokenCreate.error().diagnosticCode,QString("SCREEN_PUBLICATION_LINK_INVALID"));
    QVERIFY(removeBroken());
    // Legacy installations may already contain an unresolved independent task.
    // It must block both new batch creation and a previously created batch.
    const auto seedIndependentUnknown=[&]{sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) SELECT 'batch-legacy-unknown',?,?,node_id,'batch-engineer','',source_row_version,row_version,model_sha256,1,'actual_unknown',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),revision_id,node_id FROM project_node_runtime_artifacts WHERE revision_id=? ORDER BY node_id LIMIT 1");sql.addBindValue(m_project);sql.addBindValue(m_revision);sql.addBindValue(m_revision);const bool ok=sql.exec()&&sql.numRowsAffected()==1;sql.finish();return ok;};
    QVERIFY(seedIndependentUnknown());
    auto blockedCreate=batches.value()->create(request,current());QVERIFY(!blockedCreate);QCOMPARE(blockedCreate.error().diagnosticCode,QString("PUBLICATION_BATCH_UNSETTLED_TASK"));
    QVERIFY(sql.exec("DELETE FROM project_publication_tasks WHERE publication_id='batch-legacy-unknown'"));sql.finish();
    auto incomplete=request;incomplete.nodes.removeLast();const auto rejected=batches.value()->create(incomplete,current());QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QString("PUBLICATION_BATCH_NODE_SET_MISMATCH"));
    auto created=batches.value()->create(request,current());QVERIFY2(created,created?"":qPrintable(created.error().diagnosticCode));auto batch=created.value();QCOMPARE(batch.nodes.size(),2);const auto replay=batches.value()->create(request,current());QVERIFY(replay);QCOMPARE(replay.value().rowVersion,batch.rowVersion);
    const auto command=[&](QString action,QString node=QString{},QJsonObject proof=QJsonObject{}){project::PublicationBatchCommand c{m_project,batch.batchId,QUuid::createUuid().toString(QUuid::WithoutBraces),action,node,batch.rowVersion,proof};return batches.value()->command(c,current());};
    QVERIFY(insertBroken());
    const auto brokenBegin=command("begin");QVERIFY(!brokenBegin);
    QCOMPARE(brokenBegin.error().diagnosticCode,QString("SCREEN_PUBLICATION_LINK_INVALID"));
    QVERIFY(removeBroken());
    QVERIFY(seedIndependentUnknown());
    const auto blockedBegin=command("begin");QVERIFY(!blockedBegin);QCOMPARE(blockedBegin.error().diagnosticCode,QString("PUBLICATION_BATCH_UNSETTLED_TASK"));
    QVERIFY(sql.exec("DELETE FROM project_publication_tasks WHERE publication_id='batch-legacy-unknown'"));sql.finish();
    auto changed=command("begin");QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();QVERIFY(!command("commit"));
    sql.prepare("SELECT pending_publication_id FROM project_scope_security_heads WHERE project_id=?");sql.addBindValue(m_project);QVERIFY(sql.exec()&&sql.next());QCOMPARE(sql.value(0).toString(),batch.batchId);sql.finish();
    auto tasks=MySqlPublicationTaskRepository::connect(m_config,{});QVERIFY(tasks);
    for(const auto &member:QVector<project::PublicationBatchNode>(batch.nodes)){auto task=tasks.value()->find(member.task.publicationId);QVERIFY(task&&task.value());tasks.value()->rememberScopeAuthorization(member.task.publicationId,current());
        if(member.task.nodeId==channel.nodeId){
            for(const auto next:{project::PublicationTaskStatus::Preparing,project::PublicationTaskStatus::Prepared,project::PublicationTaskStatus::Activating,project::PublicationTaskStatus::ActualUnknown}){const auto step=tasks.value()->transition(member.task.publicationId,task.value()->status,next,task.value()->rowVersion);QVERIFY2(step,step?"":qPrintable(step.error().diagnosticCode));task=DbResult<std::optional<project::PublicationTask>>::success(step.value());}
            changed=command("block");QVERIFY(changed);batch=changed.value();
            QJsonObject old{{"kind","knownOld"},{"projectId",m_project},{"nodeId",member.task.nodeId},{"instanceId","batch-fixture-instance"},{"sessionEpoch","2"},{"configRevision",""},{"publicationId",""},{"modelSha256",""},{"committed",false},{"observedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
            auto unproved=old;unproved["committed"]=true;QVERIFY(!command("retryKnownOld",member.task.nodeId,unproved));changed=command("retryKnownOld",member.task.nodeId,old);QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();QCOMPARE(batch.nodes.first().task.status,project::PublicationTaskStatus::NodeAppliedPendingCommit);QVERIFY(!batch.nodes.first().appliedProof.isEmpty());QCOMPARE(batch.nodes.last().task.status,project::PublicationTaskStatus::PendingAuthorization);
            changed=command("begin");QVERIFY(changed);batch=changed.value();task=tasks.value()->find(member.task.publicationId);QVERIFY(task&&task.value());
        }
        for(const auto next:{project::PublicationTaskStatus::Preparing,project::PublicationTaskStatus::Prepared,project::PublicationTaskStatus::Activating,project::PublicationTaskStatus::NodeAppliedPendingCommit}){auto transition=tasks.value()->transition(member.task.publicationId,task.value()->status,next,task.value()->rowVersion);QVERIFY2(transition,transition?"":qPrintable(transition.error().diagnosticCode));task=DbResult<std::optional<project::PublicationTask>>::success(transition.value());}
        // This SQL test supplies a typed persisted receipt fixture. Real TLS Applied and
        // current snapshots are independently required by the formal process/browser run.
        QJsonObject proof{{"kind","configState"},{"projectId",m_project},{"nodeId",member.task.nodeId},{"instanceId","batch-fixture-instance"},{"sessionEpoch","1"},{"configRevision",m_revision},{"publicationId",member.task.publicationId},{"modelSha256",QString::fromLatin1(member.task.modelSha256)},{"committed",true},{"observedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
        if(member.task.nodeId==batch.nodes.first().task.nodeId){proof["schemaVersion"]=2;proof["requiredCapability"]="pointDependencyIsolationV1";
            auto malformed=proof;malformed["schemaVersion"]=1;QVERIFY(!command("applied",member.task.nodeId,malformed));}
        changed=command("applied",member.task.nodeId,proof);QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();const auto single=tasks.value()->commitAppliedSingleNode(member.task.publicationId,task.value()->rowVersion,request.expectedProjectRowVersion,m_revision);QVERIFY(!single);QCOMPARE(single.error().diagnosticCode,QString("PUBLICATION_BATCH_MEMBER_REQUIRES_BATCH_COMMIT"));
    }
    QVERIFY(insertBroken());
    const auto brokenCommit=command("commit");QVERIFY(!brokenCommit);
    QCOMPARE(brokenCommit.error().diagnosticCode,QString("SCREEN_PUBLICATION_LINK_INVALID"));
    sql.prepare("SELECT active_revision_id FROM projects WHERE project_id=?");sql.addBindValue(m_project);
    QVERIFY(sql.exec()&&sql.next());QVERIFY(sql.value(0).toString().isEmpty());sql.finish();
    const auto unchanged=batches.value()->find(m_project,batch.batchId);QVERIFY(unchanged&&unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion,batch.rowVersion);
    for(const auto &n:unchanged.value()->nodes)QCOMPARE(n.task.status,project::PublicationTaskStatus::NodeAppliedPendingCommit);
    QVERIFY(removeBroken());
    changed=command("commit");QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();QCOMPARE(batch.status,QString("committed_waiting_ready"));for(const auto &n:batch.nodes)QCOMPARE(n.task.status,project::PublicationTaskStatus::Completed);
    const auto committedReplay=batches.value()->create(request,current());QVERIFY(committedReplay);QCOMPARE(committedReplay.value().status,QString("pending_authorization"));
    sql.prepare("SELECT active_revision_id FROM projects WHERE project_id=?");sql.addBindValue(m_project);QVERIFY(sql.exec()&&sql.next());QCOMPARE(sql.value(0).toString(),m_revision);sql.finish();sql.prepare("SELECT pending_publication_id FROM project_scope_security_heads WHERE project_id=?");sql.addBindValue(m_project);QVERIFY(sql.exec()&&sql.next());QCOMPARE(sql.value(0).toString(),batch.batchId);sql.finish();QVERIFY(!command("ready"));
    for(const auto &member:QVector<project::PublicationBatchNode>(batch.nodes)){auto proof=member.appliedProof;proof["kind"]="inputSnapshot";proof["inputCount"]=QString::number(member.inputCount);proof["snapshotId"]="real-snapshot-fixture";proof["observedAt"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if(project::pointDependencyPublication(member)){QVERIFY(!command("readyProof",member.task.nodeId,proof));proof["kind"]="configurationApplied";proof.remove("inputCount");proof.remove("snapshotId");}
        changed=command("readyProof",member.task.nodeId,proof);QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();}
    QVERIFY(sql.exec("UPDATE iam_users SET authz_version=2 WHERE user_id='batch-engineer'"));sql.finish();const auto revoked=command("ready");QVERIFY(!revoked);QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);QVERIFY(sql.exec("UPDATE iam_users SET authz_version=1 WHERE user_id='batch-engineer'"));sql.finish();
    changed=command("ready");QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();QCOMPARE(batch.status,QString("ready"));
    const auto completedBeforeReconcile=batch.nodes;
    changed=command("begin",{},{{"mode","reconcile"}});QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();QCOMPARE(batch.status,QString("committed_waiting_ready"));
    sql.prepare("SELECT pending_publication_id FROM project_scope_security_heads WHERE project_id=?");sql.addBindValue(m_project);QVERIFY(sql.exec()&&sql.next());QCOMPARE(sql.value(0).toString(),batch.batchId);sql.finish();
    for(qsizetype index=0;index<batch.nodes.size();++index){const auto &node=batch.nodes[index];QCOMPARE(node.task.status,project::PublicationTaskStatus::Completed);QCOMPARE(node.task.rowVersion,completedBeforeReconcile[index].task.rowVersion);QCOMPARE(node.appliedProof,completedBeforeReconcile[index].appliedProof);QVERIFY(node.readyProof.isEmpty());}QVERIFY(!command("ready"));
    for(const auto &member:QVector<project::PublicationBatchNode>(batch.nodes)){auto proof=member.appliedProof;proof["kind"]="inputSnapshot";proof["inputCount"]=QString::number(member.inputCount);proof["snapshotId"]="reconnected-snapshot-fixture";proof["instanceId"]="batch-fixture-reconnected";proof["sessionEpoch"]="2";proof["observedAt"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if(project::pointDependencyPublication(member)){QVERIFY(!command("readyProof",member.task.nodeId,proof));proof["kind"]="configurationApplied";proof.remove("inputCount");proof.remove("snapshotId");}
        changed=command("readyProof",member.task.nodeId,proof);QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();}
    changed=command("ready");QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));batch=changed.value();QCOMPARE(batch.status,QString("ready"));
    const auto recovered=batches.value()->recover();QVERIFY(recovered);const auto restored=batches.value()->find(m_project,batch.batchId);QVERIFY(restored&&restored.value());batch=*restored.value();QCOMPARE(batch.status,QString("committed_waiting_ready"));for(const auto &n:batch.nodes){QCOMPARE(n.task.status,project::PublicationTaskStatus::Completed);QVERIFY(n.readyProof.isEmpty());QVERIFY(!n.appliedProof.isEmpty());}QVERIFY(!command("ready"));
    project::PackageParticipantRegistry registry;QString error;QVERIFY(project::registerProductionPackageParticipants(&registry,&error));project::PackageRecoveryCatalogProjector projector(registry);QHash<QString,int> counts;auto snapshot=MySqlPackageSnapshotRepository::connect(m_config,{});QVERIFY(snapshot);const auto capture=snapshot.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *why){++counts[participant.toString()];return projector.appendValidatedRecord(participant,bytes,why);});QVERIFY2(capture,capture?"":qPrintable(capture.error().diagnosticCode));for(const auto &id:{"project.publicationBatches","project.publicationBatchNodes","project.publicationBatchOperations"})QVERIFY(counts.value(id)>0);project::PackageRecoveryCatalog catalog;QVERIFY2(projector.finish(50,true,&catalog,&error),qPrintable(error));
}
bool MySqlCalculationTest::enableOutputHistory(QSqlDatabase &db){
    QSqlQuery sql(db);
    sql.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,1,?)");
    sql.addBindValue(m_revision);
    const QJsonObject setup{{"scheme","auxiliary"},{"historyRecordingEnabled",true}};
    sql.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));
    if(!sql.exec())return false;
    sql.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id=? AND point_id=?");
    sql.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));
    sql.addBindValue(m_revision);sql.addBindValue(m_output);
    return sql.exec()&&sql.numRowsAffected()==1;
}

void MySqlCalculationTest::calculatedHistoryMetadataPreservesPointErrors(){
    QVERIFY2(base("metadata"),qPrintable(m_error));
    Fixture fixture(m_config);QVERIFY(fixture.db.open());QVERIFY(enableOutputHistory(fixture.db));
    auto points=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(points);
    const QSet<QString> ids{m_output,m_source,"missing"};
    const auto lookup=[&]{return points.value()->calculatedHistoryPolicies(m_project,m_revision,ids);};
    const auto selected=lookup();QVERIFY(selected);
    QCOMPARE(selected.value().policies.size(),1);QVERIFY(selected.value().policies.contains(m_output));
    QVERIFY(selected.value().rejected.isEmpty());
    const auto mismatch=points.value()->calculatedHistoryPolicies(u"unrelated",m_revision,{m_output});
    QVERIFY(mismatch);QVERIFY(mismatch.value().policies.isEmpty());
    QCOMPARE(mismatch.value().rejected.value(m_output).diagnosticCode,QString("CALCULATED_HISTORY_PROJECT_MISMATCH"));
    QSet<QString> overBudget;
    for(int i=0;i<=MySqlLogicalPointRepository::MaximumCalculatedHistoryPointsPerRead;++i)overBudget.insert(QString::number(i));
    QVERIFY(!points.value()->calculatedHistoryPolicies(m_project,m_revision,overBudget));

    QSqlQuery sql(fixture.db);
    auto eventPolicy=history::HistoryRecordPolicy{};eventPolicy.inputSource=history::HistoryInputSource::Events;
    sql.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id=? AND point_id=?");
    sql.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(eventPolicy)));
    sql.addBindValue(m_revision);sql.addBindValue(m_source);QVERIFY(sql.exec());
    const auto auxiliary=lookup();QVERIFY(auxiliary);QVERIFY(auxiliary.value().rejected.isEmpty());
    QVERIFY(!auxiliary.value().policies.contains(m_source));
    sql.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id=?");
    const QJsonObject central{{"scheme","central"},{"historyRecordingEnabled",true}};
    sql.addBindValue(QJsonDocument(central).toJson(QJsonDocument::Compact));sql.addBindValue(m_revision);QVERIFY(sql.exec());
    const auto both=lookup();QVERIFY(both);QCOMPARE(both.value().policies.size(),2);
    QVERIFY(both.value().policies.value(m_source)==eventPolicy);

    sql.prepare("UPDATE logical_points SET history_policy='{}' WHERE revision_id=? AND point_id=?");
    sql.addBindValue(m_revision);sql.addBindValue(m_source);QVERIFY(sql.exec());
    const auto single=points.value()->find(m_revision,m_source);QVERIFY(!single);
    const auto damaged=lookup();QVERIFY(damaged);
    QCOMPARE(damaged.value().policies.size(),1);QVERIFY(damaged.value().policies.contains(m_output));
    QCOMPARE(damaged.value().rejected.size(),1);
    QCOMPARE(damaged.value().rejected.value(m_source).diagnosticCode,single.error().diagnosticCode);
    sql.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id=?");
    const QJsonObject disabled{{"scheme","auxiliary"},{"historyRecordingEnabled",false}};
    sql.addBindValue(QJsonDocument(disabled).toJson(QJsonDocument::Compact));sql.addBindValue(m_revision);
    QVERIFY(sql.exec());const auto off=lookup();QVERIFY(off);
    QVERIFY(off.value().policies.isEmpty());QVERIFY(off.value().rejected.isEmpty());
}

void MySqlCalculationTest::activeHistoryBatchesReuseSessionsAndRecover(){
    Fixture fixture(m_config);QVERIFY(fixture.db.open());
    QVERIFY2(base("active-a"),qPrintable(m_error));QVERIFY(enableOutputHistory(fixture.db));
    QVERIFY2(base("active-b"),qPrintable(m_error));QVERIFY(enableOutputHistory(fixture.db));
    const auto sample=[](const QString &prefix,int sequence,int value,qint64 at){
        return QJsonObject{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",prefix+"-project"},
            {"configRevision",prefix+"-draft"},{"pointId",prefix+"-output"},{"definitionSha256",QString(64,'a')},
            {"executionId","active-execution"},{"sequence",QString::number(sequence)},{"availability","current"},
            {"value",QJsonObject{{"kind","int64"},{"value",QString::number(value)}}},
            {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
            {"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(at/1000)},{"nanos",int(at%1000)*1000000}}},
            {"dependencies",QJsonArray{prefix+"-source"}},{"evidence",QJsonArray{}},{"errorCode",""}};
    };
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=m_config.host;
    settings.mysql.port=m_config.port;settings.mysql.databaseName=m_config.databaseName;
    settings.mysql.username=m_config.username;settings.mysql.allowEmptyPassword=true;
    const auto before=fixture.counter("Connections"),baseline=fixture.counter("Threads_connected");
    QSqlQuery sql(fixture.db);
    QVERIFY(sql.exec("SELECT MAX(PROCESSLIST_ID) FROM performance_schema.threads WHERE PROCESSLIST_DB=DATABASE()"));
    QVERIFY(sql.next());const auto lastId=sql.value(0).toULongLong();sql.finish();
    app::CalculationHistoryWriter writer(settings,std::make_shared<app::EnvironmentSecretProvider>());
    const auto at=QDateTime::currentMSecsSinceEpoch();
    QVERIFY(writer.submit(sample("active-a",1,1,at)));
    QVERIFY(writer.submit(sample("active-b",1,1,at)));
    QVERIFY(writer.submit(sample("active-a",2,1,at)));
    QVERIFY(writer.submit(sample("active-a",3,2,at)));
    QVERIFY(writer.submit(sample("active-a",4,1,at)));
    QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("5"));
    QCOMPARE(writer.statistics()["committed"].toString(),QString("4"));
    const auto next=QDateTime::currentMSecsSinceEpoch();
    QVERIFY(writer.submit(sample("active-a",5,1,next)));
    QVERIFY(writer.submit(sample("active-b",2,2,next)));
    QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("7"));
    QCOMPARE(writer.statistics()["filtered"].toString(),QString("2"));
    QCOMPARE(fixture.counter("Connections")-before,quint64(3));
    QVERIFY(writer.healthy());

    // In the isolated test DB these are the worker's producer, metadata and
    // append sessions, in that order. Interrupt only its idle metadata read.
    QVERIFY(sql.exec(QStringLiteral("SELECT PROCESSLIST_ID FROM performance_schema.threads "
        "WHERE TYPE='FOREGROUND' AND PROCESSLIST_DB=DATABASE() AND PROCESSLIST_ID>%1 ORDER BY PROCESSLIST_ID").arg(lastId)));
    QVector<quint64> workerIds;while(sql.next())workerIds.append(sql.value(0).toULongLong());sql.finish();
    QCOMPARE(workerIds.size(),3);
    QVERIFY(sql.exec(QStringLiteral("KILL CONNECTION %1").arg(workerIds[1])));
    QVERIFY(writer.submit(sample("active-a",6,3,QDateTime::currentMSecsSinceEpoch())));
    QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("8"));
    QCOMPARE(writer.statistics()["committed"].toString(),QString("6"));
    QCOMPARE(writer.statistics()["durablyAccepted"].toString(),QString("8"));
    QCOMPARE(writer.rejectedCount(),quint64(0));QVERIFY(writer.statistics()["failedCycles"].toString().toInt()>=1);
    QCOMPARE(fixture.counter("Connections")-before,quint64(6));
    writer.stop();QTRY_COMPARE(fixture.counter("Threads_connected"),baseline);
    QVERIFY(sql.exec("SELECT sequence FROM calculated_history_samples WHERE project_id='active-a-project' ORDER BY sequence"));
    QVector<int> sequences;while(sql.next())sequences.append(sql.value(0).toInt());
    QCOMPARE(sequences,QVector<int>({1,3,4,6}));sql.finish();

    // Block only the destination in this disposable database, leaving the
    // durable inbox writable. A RAM burst must reach the inbox in two
    // admission transactions before retirement waits for the destination.
    app::CalculationHistoryWriter burst(settings,std::make_shared<app::EnvironmentSecretProvider>());
    QVERIFY(sql.exec("LOCK TABLES calculated_history_samples WRITE"));
    auto unlock=qScopeGuard([&]{sql.exec("UNLOCK TABLES");});
    const auto stamp=QDateTime::currentMSecsSinceEpoch();
    const auto offer=[&](int n){return burst.submit(sample("active-b",n+2,n%2,stamp));};
    for(int n=1;n<=256;++n)QVERIFY(offer(n));
    QTRY_COMPARE_WITH_TIMEOUT(burst.statistics()["durablyAccepted"].toString(),QString("256"),5000);
    QCOMPARE(burst.statistics()["ramPending"].toString(),QString("0"));
    QCOMPARE(burst.statistics()["durablePending"].toString(),QString("256"));
    QCOMPARE(burst.statistics()["retired"].toString(),QString("0"));
    const auto durableAge=[&]{return burst.statistics()["oldestPendingMilliseconds"].toString().toLongLong();};
    const auto initialAge=durableAge();
    QTRY_VERIFY_WITH_TIMEOUT(durableAge()>initialAge,1000);
    // More than 256 admissions while blocked, without raising either
    // budget. Only the committed prefix has been released from RAM.
    for(int n=257;n<=448;++n)QVERIFY(offer(n));
    QCOMPARE(burst.statistics()["ramPending"].toString(),QString("192"));
    QVERIFY(sql.exec("UNLOCK TABLES"));unlock.dismiss();
    QTRY_COMPARE_WITH_TIMEOUT(burst.statistics()["retired"].toString(),QString("448"),15000);
    QCOMPARE(burst.statistics()["durablyAccepted"].toString(),QString("448"));
    QCOMPARE(burst.statistics()["committed"].toString(),QString("448"));
    QCOMPARE(burst.statistics()["ramBytes"].toString(),QString("0"));
    QCOMPARE(burst.statistics()["durableBytes"].toString(),QString("0"));
    QCOMPARE(durableAge(),qint64(0));
    QVERIFY(burst.healthy());burst.stop();
    QVERIFY(sql.exec("SELECT sequence FROM calculated_history_samples WHERE project_id='active-b-project' ORDER BY sequence"));
    int sequence=0;while(sql.next()){++sequence;QCOMPARE(sql.value(0).toInt(),sequence);}
    QCOMPARE(sequence,450);
    sql.finish();

    // Stop without returning to the event loop. A partial collection window
    // must participate in the same durable drain and final producer seal.
    app::CalculationHistoryWriter partial(settings,std::make_shared<app::EnvironmentSecretProvider>());
    const auto stopTime=QDateTime::currentMSecsSinceEpoch();
    QVERIFY(partial.submit(sample("active-a",7,4,stopTime)));
    QCOMPARE(partial.statistics()["ramPending"].toString(),QString("1"));
    partial.stop();
    QCOMPARE(partial.statistics()["retired"].toString(),QString("1"));
    QCOMPARE(partial.statistics()["durablePending"].toString(),QString("0"));
    QCOMPARE(partial.rejectedCount(),quint64(0));
    QVERIFY(partial.lastFailureCode().isEmpty());
    QVERIFY(sql.exec("SELECT COUNT(*) FROM calculated_history_samples WHERE project_id='active-a-project' AND sequence=7"));
    QVERIFY(sql.next());
    QCOMPARE(sql.value(0).toInt(),1);
    sql.finish();

    // Fail before opening the first connection. The bounded retry must
    // keep this input charged and seal only after confirming its retirement.
    struct UnavailableOnce final : app::ISecretProvider {
        mutable int attempts=0;
        app::SecretResolution resolve(QStringView)const override {
            app::SecretResolution result;
            if(++attempts==1)result.error=app::SecretResolveError::BackendUnavailable;
            else result.value.emplace(); // isolated MySQL uses an empty password
            return result;
        }
    };
    auto transient=std::make_shared<UnavailableOnce>();
    auto withProvider=settings;
    withProvider.mysql.allowEmptyPassword=false;
    app::CalculationHistoryWriter retry(withProvider,transient);
    QVERIFY(retry.submit(sample("active-a",8,5,QDateTime::currentMSecsSinceEpoch())));
    retry.stop();
    QCOMPARE(retry.statistics()["failedCycles"].toString(),QString("1"));
    QCOMPARE(retry.statistics()["durablyAccepted"].toString(),QString("1"));
    QCOMPARE(retry.statistics()["retired"].toString(),QString("1"));
    QCOMPARE(retry.statistics()["ramPending"].toString(),QString("0"));
    QVERIFY(sql.exec("SELECT COUNT(*) FROM calculated_history_samples WHERE project_id='active-a-project' AND sequence=8"));
    QVERIFY(sql.next());
    QCOMPARE(sql.value(0).toInt(),1);
    sql.finish();
    QVERIFY(sql.exec("SELECT record_bytes FROM history_retention_producers WHERE producer_id='calculated-history'"));
    QVERIFY(sql.next());
    const auto sealed=QJsonDocument::fromJson(sql.value(0).toByteArray()).object()["payload"].toObject();
    QCOMPARE(sealed["state"].toString(),QString("sealed"));
    QCOMPARE(sealed["unclean"],QJsonValue(false));
}

QTEST_GUILESS_MAIN(MySqlCalculationTest)
#include "test_mysql_calculation.moc"
