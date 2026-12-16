#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/mysql/MySqlForwardingRepository.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationBatchRepository.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>
#include <QUuid>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
QJsonObject destination(QString node, bool enabled = true)
{
    return {{"destinationId", "dispatch"}, {"name", "中心调度上送"}, {"nodeId", node},
        {"enabled", enabled}, {"protocol", "iec104Server"}, {"qualityLossPolicy", "allowWithDiagnostic"},
        {"sendPolicy", QJsonObject{{"mode", "onChange"}, {"deadband", 0}, {"intervalMs", 1000}, {"durable", false}}},
        {"iec104Server", QJsonObject{{"listenAddress", "127.0.0.1"}, {"port", 22404}, {"commonAddress", 1},
            {"maximumConnections", 4}, {"independentSessions", true}, {"interrogationEnabled", true},
            {"clockSynchronizationEnabled", false}, {"stationTimeZone", "UTC"}}}};
}
QJsonObject mapping(QString id, QString point, int ioa, bool enabled = true)
{
    return {{"mappingId", id}, {"destinationId", "dispatch"}, {"sourcePointId", point},
        {"expectedPointType", "single_point"}, {"enabled", enabled}, {"operation", "direct"},
        {"scale", 1}, {"offset", 0}, {"iec104Address", QJsonObject{{"ioa", ioa}, {"typeId", 30}}}};
}
class FixtureConnection
{
public:
    explicit FixtureConnection(const MySqlProbeConfig &config)
        : name("forwarding-fixture-" + QUuid::createUuid().toString(QUuid::WithoutBraces)),
          db(QSqlDatabase::addDatabase("QMYSQL", name))
    {
        db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(config.databaseName);
        db.setUserName(config.username);
    }
    ~FixtureConnection() { db.close(); db = QSqlDatabase(); QSqlDatabase::removeDatabase(name); }
    QString name; QSqlDatabase db;
};
}
class MySqlForwardingTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void atomicCasAuditReplayAndUnknownCommit();
    void rangedOutputReferencesAndPagedSources();
    void managedControlEngineeringDoesNotProjectCommands();
    void managedControlConfigurationCapacity();
    void sourcePagingCrossesFullPageBoundary();
    void sourceOwnershipAndDraftMutationProtection();
    void publishedIsolationInheritanceAndBoundedPointBatches();
    void corruptConfigurationCannotBypassArtifactAndPublicationGates();
    void largeLegacyArtifactRetainsAuthoritativeForwarding();
private:
    bool createBase(QString prefix, int count = 1);
    project::ForwardingConfigurationRecord record(const QJsonObject &json) const;
    QJsonObject configuration(bool enabled = true) const;
    MySqlProbeConfig m_config;
    QString m_project, m_revision, m_node, m_failure;
    quint64 m_revisionVersion = 0;
    project::Channel m_channel;
    QVector<project::LogicalPoint> m_points;
    std::unique_ptr<MySqlForwardingRepository> m_repository;
    std::unique_ptr<MySqlChannelRepository> m_channels;
    std::unique_ptr<MySqlLogicalPointRepository> m_pointRepository;
    std::unique_ptr<MySqlProjectRevisionRepository> m_revisions;
};
void MySqlForwardingTest::initTestCase()
{
    m_config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!m_config.databaseName.startsWith("powercommscada_forwarding_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable forwarding MySQL database is required");
    m_config.host = "127.0.0.1";
    m_config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    m_config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    QVERIFY(migrations.value().size() >= 28);
    MySqlMigrationOptions options; options.connection = m_config;
    options.actor = "forwarding-test"; options.backupConfirmed = true;
    QByteArray preUpgradeDigest;
    if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_LEGACY_UPGRADE")==1){
        QVector<MigrationDefinition> prior;for(const auto &migration:migrations.value())if(migration.logicalVersion<=55)prior.append(migration);
        const auto initial=MySqlMigrationRunner::apply(options,{},prior);QVERIFY2(initial,initial?"":qPrintable(initial.error().diagnosticCode));QCOMPARE(initial.value().versionAfter,quint64(55));
        FixtureConnection inspection(m_config);QVERIFY(inspection.db.open());QSqlQuery checks(inspection.db);
        QVERIFY(checks.exec("SELECT c.CONSTRAINT_NAME,c.CHECK_CLAUSE FROM information_schema.CHECK_CONSTRAINTS c JOIN information_schema.TABLE_CONSTRAINTS t ON t.CONSTRAINT_SCHEMA=c.CONSTRAINT_SCHEMA AND t.CONSTRAINT_NAME=c.CONSTRAINT_NAME WHERE t.TABLE_SCHEMA=DATABASE() AND t.TABLE_NAME='project_publication_batch_nodes' ORDER BY c.CONSTRAINT_NAME"));
        while(checks.next())qInfo()<<"Legacy batch constraint"<<checks.value(0).toString()<<checks.value(1).toString();checks.finish();
        QVERIFY2(createBase("pre56",1),qPrintable(m_failure));
        const integration::forward_::FrameworkAppRuntimeModelBuilder builder;project::DraftRuntimeModelService models(*m_revisions,builder);
        const auto model=models.buildForNode(m_revision,m_revisionVersion,m_node);QVERIFY2(model,model?"":qPrintable(model.error().diagnosticCode));
        auto artifacts=MySqlNodeRuntimeArtifactRepository::connect(m_config,{});QVERIFY(artifacts);
        const auto saved=artifacts.value()->saveFromDraft(model.value(),0);QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));preUpgradeDigest=saved.value().modelSha256;
        QSqlQuery seed(inspection.db);
        seed.prepare("INSERT INTO project_publication_batches(batch_id,project_id,revision_id,operation_id,initiated_by,expected_actual_revision,request_sha256,source_row_version,project_row_version,batch_status,row_version,created_at,updated_at) VALUES('pre56-batch',?,?,'pre56-op','engineer','',?, ?,1,'pending_authorization',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        seed.addBindValue(m_project);seed.addBindValue(m_revision);seed.addBindValue(QString(64,'a'));seed.addBindValue(m_revisionVersion);QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));seed.finish();
        seed.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id,artifact_format) VALUES('pre56-batch',?,?,?,'engineer','',?,1,?,1,'pending_authorization',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,'legacy')");
        seed.addBindValue(m_project);seed.addBindValue(m_revision);seed.addBindValue(m_node);seed.addBindValue(m_revisionVersion);seed.addBindValue(QString::fromLatin1(preUpgradeDigest));seed.addBindValue(m_revision);seed.addBindValue(m_node);QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));seed.finish();
        seed.prepare("INSERT INTO project_publication_batch_nodes(batch_id,node_id,publication_id,input_count,derived,partition_input_count,row_version) VALUES('pre56-batch',?,'pre56-batch',1,0,NULL,1)");seed.addBindValue(m_node);QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));seed.finish();
    }
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    if(!preUpgradeDigest.isEmpty()){
        auto artifacts=MySqlNodeRuntimeArtifactRepository::connect(m_config,{});QVERIFY(artifacts);const auto retained=artifacts.value()->find(m_revision,m_node);
        QVERIFY(retained&&retained.value());QCOMPARE(retained.value()->modelSha256,preUpgradeDigest);
        FixtureConnection inspection(m_config);QVERIFY(inspection.db.open());QSqlQuery check(inspection.db);
        QVERIFY(check.exec("SELECT input_count FROM project_publication_batch_nodes WHERE batch_id='pre56-batch'"));QVERIFY(check.next());QCOMPARE(check.value(0).toInt(),1);check.finish();
        QVERIFY2(check.exec("UPDATE project_publication_batch_nodes SET input_count=100000 WHERE batch_id='pre56-batch'"),qPrintable(check.lastError().text()));
        QVERIFY(!check.exec("UPDATE project_publication_batch_nodes SET input_count=100001 WHERE batch_id='pre56-batch'"));
        QVERIFY(!check.exec("UPDATE project_publication_batch_nodes SET input_count=0 WHERE batch_id='pre56-batch'"));
        QVERIFY(check.exec("UPDATE project_publication_batch_nodes SET input_count=1 WHERE batch_id='pre56-batch'"));
    }
}
bool MySqlForwardingTest::createBase(QString prefix, int count)
{
    m_failure.clear(); m_project = prefix + "-project"; m_revision = prefix + "-draft"; m_node = prefix + "-node";
    auto projects = MySqlProjectRepository::connect(m_config, {});
    if (!projects) { m_failure = projects.error().diagnosticCode; return false; }
    project::Project project; project.projectId = m_project; project.name = "中心转发实库回归";
    project.status = project::ProjectStatus::PendingActivation;
    const auto createdProject = projects.value()->create(project);
    if (!createdProject) { m_failure = createdProject.error().diagnosticCode; return false; }
    auto revisions = MySqlProjectRevisionRepository::connect(m_config, {});
    if (!revisions) return false; m_revisions = revisions.takeValue();
    project::ProjectRevision draft; draft.projectId = m_project; draft.revisionId = m_revision;
    const auto createdDraft = m_revisions->createDraft(draft, 1, 0);
    if (!createdDraft) { m_failure = createdDraft.error().diagnosticCode; return false; }
    auto channels = MySqlChannelRepository::connect(m_config, {});
    if (!channels) return false; m_channels = channels.takeValue();
    m_channel = {}; m_channel.projectId = m_project; m_channel.revisionId = m_revision;
    m_channel.channelId = prefix + "-input"; m_channel.nodeId = m_node;
    m_channel.protocolId = "iec104"; m_channel.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; m_channel.iec104Client = settings;
    const auto createdChannel = m_channels->createInDraft(m_channel, 1);
    if (!createdChannel) { m_failure = createdChannel.error().diagnosticCode; return false; }
    m_channel = createdChannel.value(); m_revisionVersion = 2;
    auto points = MySqlLogicalPointRepository::connect(m_config, {});
    if (!points) return false; m_pointRepository = points.takeValue();
    m_points.clear();
    for (int i = 0; i < count; ++i) {
        project::LogicalPoint point; point.projectId = m_project; point.revisionId = m_revision;
        point.pointId = prefix + QStringLiteral("-point-%1").arg(i); point.name = QStringLiteral("状态点%1").arg(i);
        point.iec104Inputs = {{prefix + QStringLiteral("-binding-%1").arg(i), m_channel.channelId, quint32(i + 100), 1, true}};
        const auto saved = m_pointRepository->createInDraft(point, m_revisionVersion);
        if (!saved) { m_failure = saved.error().diagnosticCode; return false; }
        m_points.append(saved.value()); ++m_revisionVersion;
    }
    auto connected = MySqlForwardingRepository::connect(m_config, {});
    if (!connected) return false; m_repository = connected.takeValue();
    return true;
}
project::ForwardingConfigurationRecord MySqlForwardingTest::record(const QJsonObject &json) const
{
    project::ForwardingConfigurationRecord result;
    result.projectId = m_project; result.revisionId = m_revision;
    result.configurationJson = QJsonDocument(json).toJson(QJsonDocument::Compact);
    return result;
}
QJsonObject MySqlForwardingTest::configuration(bool enabled) const
{
    QJsonArray mappings;
    for (qsizetype i = 0; i < m_points.size(); ++i)
        mappings.append(mapping(QStringLiteral("map-%1").arg(i), m_points[i].pointId, int(i + 1000), enabled));
    return {{"schemaVersion", 2}, {"projectId", m_project}, {"destinations", QJsonArray{destination(m_node, enabled)}},
        {"mappings", mappings}, {"iec104Ranges", QJsonArray{}}};
}
void MySqlForwardingTest::managedControlEngineeringDoesNotProjectCommands()
{
    QVERIFY2(createBase("managed-controls"),qPrintable(m_failure));
    for(int i=0;i<2;++i){
        auto p=m_points[0];p.pointId=QString("adjustment-%1").arg(i);p.name=p.pointId;
        p.type=project::LogicalPointType::Analog;p.unit="kV";
        p.iec104Inputs={{p.pointId+"-binding",m_channel.channelId,quint32(201+i),13,true}};
        const auto result=m_pointRepository->createInDraft(p,m_revisionVersion);
        QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));
        m_points.append(result.value());++m_revisionVersion;
    }
    equipment::EquipmentDirectory directory;directory.projectId=m_project;
    directory.stations={{"station","测试站",{},{}}};
    equipment::Equipment device;device.equipmentId="device";device.stationId="station";device.name="模拟设备";device.category="fan";
    device.pointSlots={{"status","遥信",{equipment::PointSemantic::SinglePoint},{},true},
        {"analog","遥测",{equipment::PointSemantic::Analog},{},true},{"feedback","反馈",{equipment::PointSemantic::Analog},{},true}};
    device.pointBindings={{"device-status","status",m_points[0].pointId},{"device-adjust","analog",m_points[1].pointId},
        {"device-feedback","feedback",m_points[2].pointId}};
    directory.equipment={device};
    FixtureConnection connection(m_config);QVERIFY(connection.db.open());QSqlQuery q(connection.db);
    const auto directoryBytes=equipment::encodeEquipmentDirectory(directory);QVERIFY(!directoryBytes.isEmpty());
    q.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?)");
    q.addBindValue(m_revision);q.addBindValue(directoryBytes);QVERIFY2(q.exec(),qPrintable(q.lastError().text()));q.finish();
    const auto make=[&](bool analog){
        control::ControlTarget t;t.targetId=analog?"adjustment-config":"breaker-config";
        t.nodeId=m_node;t.equipmentId=device.equipmentId;t.approvalRequired=true;t.executionMode="protocol";
        const auto &p=m_points[analog?1:0];t.pointId=p.pointId;t.targetBindingId=p.iec104Inputs.first().bindingId;
        t.configRevision="forwarding-config-only";t.sourceGeneration="1";
        t.action=analog?control::ControlAction::Setpoint:control::ControlAction::Close;
        t.operation=control::ControlOperation{analog?"调整":"合闸",analog?"kV":"",analog?"0.5":"",{},0};
        const auto ca=m_channel.iec104Client->commonAddress;
        t.protocolControl=control::ControlProtocol{m_channel.channelId,ca,analog?742:741,!analog};
        t.protocolControl->selectBeforeExecute=false;
        t.protocolControl->encoding=control::ControlEncoding{analog?50:45,analog?"parameter":"fixed",analog?"":"1","1","0"};
        if(analog){
            t.parameterType=control::ControlParameterType::Decimal;t.minimum="16";t.maximum="30";
            t.feedback=control::ControlFeedback{m_points[2].pointId,m_points[2].iec104Inputs.first().bindingId,"1",false,5000,
                control::ControlPredicate{"range","","0.1","0.1"},true};
        }
        t.enabled=false;return t;
    };
    const auto rc=make(false),sp=make(true);
    auto body=configuration();
    body["mappings"]=QJsonArray{mapping("status-map",m_points[0].pointId,1000)};
    body["acquisitionControlModes"]=QJsonObject{{m_channel.channelId,"direct"}};
    body["controlPoints"]=QJsonArray{control::controlTargetToJson(rc),control::controlTargetToJson(sp)};
    project::ForwardingConfiguration staged;QString configError;
    QVERIFY2(project::decodeForwardingConfiguration(record(body).configurationJson,&staged,&configError),qPrintable(configError));
    const auto savedPoints=m_repository->saveDraft(record(body),0,m_revisionVersion,u"managed-points",u"engineer",[]{return true;});
    QVERIFY2(savedPoints,savedPoints?"":qPrintable(savedPoints.error().diagnosticCode));
    m_revisionVersion=savedPoints.value().revisionRowVersion;
    const QJsonArray rows{QJsonObject{{"destinationId","dispatch"},{"targetId",rc.targetId},{"action","close"},{"ioa",951}},
        QJsonObject{{"destinationId","dispatch"},{"targetId",sp.targetId},{"action","setpoint"},{"ioa",952}}};
    body["controlMappings"]=rows;
    auto invalid=body;auto badSp=sp;badSp.feedback->bindingId="nonexistent";
    invalid["controlPoints"]=QJsonArray{control::controlTargetToJson(rc),control::controlTargetToJson(badSp)};
    QVERIFY(!m_repository->saveDraft(record(invalid),1,m_revisionVersion,u"managed-invalid",u"engineer",[]{return true;}));
    const auto saved=m_repository->saveDraft(record(body),1,m_revisionVersion,u"managed-mappings",u"engineer",[]{return true;});
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));m_revisionVersion=saved.value().revisionRowVersion;
    const auto versions=m_revisions->runtimeBundleVersions(m_project,m_revision,m_node,false);
    QVERIFY(versions);QVERIFY(versions.value().iec104ControlInventoryRequired);
    QCOMPARE(versions.value().artifactFormat,QString("bundle_v1"));
    auto point=m_points[2];point.unit="V";
    QVERIFY(!m_pointRepository->updateInDraft(point,m_revisionVersion,point.rowVersion));
    QVERIFY(!m_pointRepository->deleteInDraft(m_project,m_revision,point.pointId,m_revisionVersion,point.rowVersion));
    const integration::forward_::FrameworkAppRuntimeModelBuilder builder;
    project::DraftRuntimeModelService models(*m_revisions,builder);
    const auto model=models.buildForNode(m_revision,m_revisionVersion,m_node);
    QVERIFY2(model,model?"":qPrintable(model.error().diagnosticCode));
    QVERIFY(!model.value().modelJson.contains("controlPoints"));
    QVERIFY(!model.value().modelJson.contains("controlMappings"));
    QCOMPARE(staged.acquisitionControlModes.value(m_channel.channelId),QJsonValue("direct"));
    QVERIFY(!model.value().modelJson.contains("acquisitionControlModes"));
    QVERIFY(!model.value().modelJson.contains("selectBeforeExecute"));
    QVERIFY(!model.value().modelJson.contains(rc.targetId.toUtf8()));
    QVERIFY(!model.value().modelJson.contains(sp.targetId.toUtf8()));
    const auto bundle=models.buildRealtimeBundleForNode(m_revision,m_revisionVersion,m_node);
    QVERIFY2(bundle,bundle?"":qPrintable(bundle.error().diagnosticCode));
    const auto &inventory=bundle.value().manifest.iec104ControlInventory;
    QCOMPARE(inventory["schemaVersion"],QJsonValue(1));
    const auto inventoryRows=inventory["rows"].toArray();
    QCOMPARE(inventoryRows.size(),2);
    QCOMPARE(inventoryRows[0].toObject()["upstreamIoa"],QJsonValue(951));
    QCOMPARE(inventoryRows[0].toObject()["targetId"],QJsonValue(rc.targetId));
    QCOMPARE(inventoryRows[1].toObject()["upstreamIoa"],QJsonValue(952));
    QCOMPARE(inventoryRows[1].toObject()["action"],QJsonValue("setpoint"));
    for(const auto &row:inventoryRows){
        QCOMPARE(row.toObject()["channelId"],QJsonValue(m_channel.channelId));
        QCOMPARE(row.toObject()["downstreamMode"],QJsonValue("direct"));
        QVERIFY(!row.toObject().contains("enabled"));
    }
    for(const auto &block:bundle.value().blocks){
        QVERIFY(!block.contains("iec104ControlInventory"));
        QVERIFY(!block.contains(rc.targetId.toUtf8()));
    }
    QVERIFY(q.exec("SELECT COUNT(*) FROM project_control_targets"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);
}
void MySqlForwardingTest::managedControlConfigurationCapacity()
{
    constexpr int count=2048, deviceSize=32;
    QVERIFY2(createBase("control-capacity",count),qPrintable(m_failure));
    equipment::EquipmentDirectory directory;directory.projectId=m_project;
    directory.stations={{"station","isolated capacity station",{},{}}};
    QJsonArray controlPoints,controlMappings;
    const QString outputId="capacity-output-"+QString(40,'x');
    for(int start=0;start<count;start+=deviceSize){
        equipment::Equipment device;
        device.equipmentId=QString("device-%1").arg(start/deviceSize);
        device.stationId="station";device.name=device.equipmentId;device.category="fan";
        for(int i=start;i<start+deviceSize;++i){
            const auto &p=m_points[i];
            const QString slot=QString("status-%1").arg(i);
            device.pointSlots.append({slot,slot,{equipment::PointSemantic::SinglePoint},{},true});
            device.pointBindings.append({slot,slot,p.pointId});
            for(bool closing:{false,true}){
                const QString action=closing?"close":"open";
                control::ControlTarget t;
                t.targetId=QString("target-%1-%2").arg(i,48,10,QChar('0')).arg(action);
                t.equipmentId=device.equipmentId;t.nodeId=m_node;t.pointId=p.pointId;
                t.targetBindingId=p.iec104Inputs[0].bindingId;t.sourceGeneration="1";
                t.configRevision="forwarding-config-only";t.enabled=false;t.approvalRequired=true;
                t.executionMode="protocol";t.action=closing?control::ControlAction::Close:control::ControlAction::Open;
                t.operation=control::ControlOperation{closing?"合闸":"分闸",{},{},{},0};
                t.protocolControl=control::ControlProtocol{m_channel.channelId,m_channel.iec104Client->commonAddress,3000+i,true};
                t.protocolControl->encoding=control::ControlEncoding{45,"fixed",closing?"1":"0","1","0"};
                controlPoints.append(control::controlTargetToJson(t));
                for(int alias=0;alias<2;++alias)
                    controlMappings.append(QJsonObject{{"destinationId",outputId},{"targetId",t.targetId},
                        {"action",action},{"ioa",5000+i+alias*count}});
            }
        }
        directory.equipment.append(device);
    }
    auto destinationJson=destination(m_node);destinationJson["destinationId"]=outputId;
    auto body=configuration();body["destinations"]=QJsonArray{destinationJson};
    body["mappings"]=QJsonArray{mapping("status-map",m_points[0].pointId,1000)};
    auto telemetry=body["mappings"].toArray()[0].toObject();telemetry["destinationId"]=outputId;
    body["mappings"]=QJsonArray{telemetry};
    body["controlPoints"]=controlPoints;body["controlMappings"]=controlMappings;
    project::ForwardingConfiguration decoded;QString error;
    QVERIFY2(project::decodeForwardingConfiguration(record(body).configurationJson,&decoded,&error),qPrintable(error));
    auto over=decoded;
    auto extra=over.controlPoints.first();extra.targetId="extra";
    ++extra.protocolControl->ioa;extra.protocolControl->ioa+=count;
    // Keep the action-row count unchanged: rejection must be based on 2049 distinct addresses.
    over.controlPoints[1]=extra;
    QVERIFY(!project::validateForwardingConfiguration(over,&error));QVERIFY(error.contains("采集控制点超过"));
    over=decoded;over.controlMappings.append(over.controlMappings.first());
    QVERIFY(!project::validateForwardingConfiguration(over,&error));QVERIFY(error.contains("映射超过容量"));
    const auto directoryBytes=equipment::encodeEquipmentDirectory(directory);QVERIFY(!directoryBytes.isEmpty());
    FixtureConnection connection(m_config);QVERIFY(connection.db.open());QSqlQuery q(connection.db);
    q.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?)");
    q.addBindValue(m_revision);q.addBindValue(directoryBytes);QVERIFY2(q.exec(),qPrintable(q.lastError().text()));q.finish();
    const auto saved=m_repository->saveDraft(record(body),0,m_revisionVersion,u"managed-capacity",u"engineer",[]{return true;});
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));m_revisionVersion=saved.value().revisionRowVersion;
    const auto prepared=m_revisions->prepareRuntimeBundle(m_revision,m_revisionVersion,m_node,0);
    QVERIFY2(prepared,prepared?"":qPrintable(prepared.error().diagnosticCode));
    const auto encoded=PowerComm::ForwardWire::encodeRuntimeBundleManifest(prepared.value().bundle.manifest);
    QVERIFY(encoded.size()>1024*1024);
    const auto readback=m_revisions->runtimeBundle(m_revision,m_node);
    QVERIFY2(readback&&readback.value(),readback?"":qPrintable(readback.error().diagnosticCode));
    const auto &bundle=readback.value()->bundle;
    QCOMPARE(bundle.manifest.iec104ControlInventory["rows"].toArray().size(),8192);
    QCOMPARE(PowerComm::ForwardWire::encodeRuntimeBundleManifest(bundle.manifest),encoded);
    QVERIFY(q.exec("SELECT COUNT(*) FROM project_control_targets"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);
    qInfo()<<"Managed control capacity manifest bytes"<<encoded.size();
}

void MySqlForwardingTest::rangedOutputReferencesAndPagedSources()
{
    QVERIFY2(createBase("ranges",3),qPrintable(m_failure));
    project::DraftSourcePageRequest page;page.limit=2;page.nodeId=m_node;
    auto first=m_revisions->loadDraftSourcePage(m_revision,page);
    QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));
    QCOMPARE(first.value().points.size(),2);QCOMPARE(first.value().channels.size(),1);
    page.afterPointId=first.value().points.last().pointId;page.search=QStringLiteral("状态点2");
    auto tail=m_revisions->loadDraftSourcePage(m_revision,page);QVERIFY(tail);
    QCOMPARE(tail.value().points.size(),1);QCOMPARE(tail.value().points[0].pointId,m_points[2].pointId);
    page.search="%";QVERIFY(m_revisions->loadDraftSourcePage(m_revision,page).value().points.isEmpty());
    page.search.clear();page.nodeId="other-node";QVERIFY(m_revisions->loadDraftSourcePage(m_revision,page).value().points.isEmpty());
    // The forwarding API requests one lookahead row on top of a page of up to
    // 128 points, so the repository must accept 129 rows and reject only above.
    page.nodeId=m_node;page.afterPointId={};page.limit=project::MaximumDraftSourcePageRows;
    auto widest=m_revisions->loadDraftSourcePage(m_revision,page);
    QVERIFY2(widest,widest?"":qPrintable(widest.error().diagnosticCode));
    QCOMPARE(widest.value().points.size(),qsizetype(3));
    page.limit=project::MaximumDraftSourcePageRows+1;
    auto tooWide=m_revisions->loadDraftSourcePage(m_revision,page);
    QVERIFY(!tooWide);QCOMPARE(tooWide.error().diagnosticCode,QStringLiteral("MODEL_SOURCE_QUERY_INVALID"));
    page.limit=project::MaximumDraftSourcePageSize;
    auto json=configuration();json["schemaVersion"]=2;json["mappings"]=QJsonArray{};
    json["iec104Ranges"]=QJsonArray{QJsonObject{{"rangeId","range"},{"destinationId","dispatch"},
        {"sourceChannelId",m_channel.channelId},{"sourceTypeId",1},{"firstInputIoa",100},{"lastInputIoa",102},
        {"firstOutputIoa",1000},{"outputTypeId",1},{"enabled",true}}};
    auto saved=m_repository->saveDraft(record(json),0,m_revisionVersion,u"range-save",u"engineer",[]{return true;});
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));m_revisionVersion=saved.value().revisionRowVersion;
    auto duplicate=m_points[0];duplicate.pointId="new-colliding-point";duplicate.iec104Inputs[0].bindingId="new-binding";
    auto inserted=m_pointRepository->createInDraft(duplicate,m_revisionVersion);
    QVERIFY(!inserted);QCOMPARE(inserted.error().diagnosticCode,QStringLiteral("FORWARDING_RANGE_DUPLICATE_SOURCE"));
    auto changed=m_points[0];changed.iec104Inputs[0].ioa=200;
    QVERIFY(!m_pointRepository->updateInDraft(changed,m_revisionVersion,changed.rowVersion));
    const auto rangeDelete=m_pointRepository->deleteInDraft(m_project,m_revision,m_points[0].pointId,m_revisionVersion,m_points[0].rowVersion);
    QVERIFY(!rangeDelete);QCOMPARE(rangeDelete.error().diagnosticCode,QStringLiteral("POINT_REFERENCED"));
    QCOMPARE(m_revisions->findById(m_revision).value()->rowVersion,m_revisionVersion);
}

void MySqlForwardingTest::sourcePagingCrossesFullPageBoundary()
{
    QVERIFY2(createBase("page-boundary",130),qPrintable(m_failure));
    project::DraftSourcePageRequest page;page.limit=project::MaximumDraftSourcePageRows;page.nodeId=m_node;
    const auto first=m_revisions->loadDraftSourcePage(m_revision,page);
    QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));
    QCOMPARE(first.value().points.size(),qsizetype(129));
    QSet<QString> seen;
    for(int i=0;i<project::MaximumDraftSourcePageSize;++i)seen.insert(first.value().points[i].pointId);
    QCOMPARE(seen.size(),qsizetype(128));
    page.afterPointId=first.value().points[project::MaximumDraftSourcePageSize-1].pointId;
    const auto second=m_revisions->loadDraftSourcePage(m_revision,page);
    QVERIFY2(second,second?"":qPrintable(second.error().diagnosticCode));
    QCOMPARE(second.value().points.size(),qsizetype(2));
    QCOMPARE(second.value().points.first().pointId,first.value().points.last().pointId);
    for(const auto &point:second.value().points){QVERIFY(!seen.contains(point.pointId));seen.insert(point.pointId);}
    QCOMPARE(seen.size(),qsizetype(130));
    project::DraftSourcePageRequest numbered;numbered.pageNumber=1;numbered.pageSize=10;numbered.limit=10;numbered.lastPage=true;numbered.nodeId=m_node;numbered.channelId=m_channel.channelId;numbered.acquiredOnly=true;
    const auto last=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY2(last,last?"":qPrintable(last.error().diagnosticCode));QCOMPARE(last.value().sourceTotalCount,quint64(130));QCOMPARE(last.value().sourcePageNumber,13);QCOMPARE(last.value().sourceTotalPages,13);QCOMPARE(last.value().points.size(),10);
    numbered.lastPage=false;numbered.pageNumber=7;const auto middle=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY(middle);QCOMPARE(middle.value().sourcePageNumber,7);QCOMPARE(middle.value().points.first().pointId,first.value().points[60].pointId);
    numbered.search="状态点12";const auto filtered=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY(filtered);QCOMPARE(filtered.value().sourceTotalCount,quint64(11));QCOMPARE(filtered.value().sourcePageNumber,2);QCOMPARE(filtered.value().points.size(),1);
    numbered.search="%_!";const auto literal=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY(literal);QCOMPARE(literal.value().sourceTotalCount,quint64(0));
    numbered.selectedOnly=true;numbered.selectedPointIds={m_points[0].pointId,m_points[129].pointId};numbered.search="状态点129";numbered.searchSelectionIndexes={0};const auto selected=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY(selected);QCOMPARE(selected.value().sourceTotalCount,quint64(2));
    numbered.selectedPointIds={m_points[0].pointId,m_points[0].pointId,m_points[129].pointId};numbered.search.clear();const auto repeated=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY2(repeated,repeated?"":qPrintable(repeated.error().diagnosticCode));QCOMPARE(repeated.value().sourceTotalCount,quint64(3));QCOMPARE(repeated.value().sourceSelectionIndexes[0],0);QCOMPARE(repeated.value().sourceSelectionIndexes[1],1);
    numbered.selectedPointIds.clear();numbered.searchSelectionIndexes.clear();const auto empty=m_revisions->loadDraftSourcePage(m_revision,numbered);QVERIFY(empty);QCOMPARE(empty.value().sourceTotalCount,quint64(0));QCOMPARE(empty.value().points.size(),0);
    QCOMPARE(empty.value().revision.rowVersion,m_revisionVersion);
}

void MySqlForwardingTest::atomicCasAuditReplayAndUnknownCommit()
{
    QVERIFY2(createBase("atomic"), qPrintable(m_failure));
    auto input = record(configuration());
    const auto originalRevisionVersion = m_revisionVersion;
    const auto empty = m_repository->find(m_project, m_revision); QVERIFY(empty && !empty.value());
    auto saved = m_repository->saveDraft(input, 0, m_revisionVersion, u"first-save", u"engineer", [] { return true; });
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().configurationRowVersion, quint64(1)); QCOMPARE(saved.value().revisionRowVersion, ++m_revisionVersion);
    const auto originalDigest = saved.value().contentSha256;
    auto operation = m_repository->findOperation(m_project, u"first-save"); QVERIFY(operation && operation.value());
    QVERIFY(operation.value()->createdAtUtc.isValid()); QCOMPARE(operation.value()->actorUserId, QStringLiteral("engineer"));
    auto replay = m_repository->saveDraft(input, 0, originalRevisionVersion, u"first-save", u"engineer");
    QVERIFY(replay); QVERIFY(replay.value().replayed);
    auto rejected = m_repository->saveDraft(input, 0, originalRevisionVersion, u"first-save", u"different-engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_OPERATION_CONFLICT"));
    rejected = m_repository->saveDraft(input, 0, m_revisionVersion, u"wrong-config-version", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::Conflict);
    rejected = m_repository->saveDraft(input, 1, originalRevisionVersion, u"wrong-revision-version", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::Conflict);
    rejected = m_repository->saveDraft(input, 1, m_revisionVersion, u"revoked-save", u"engineer", [] { return false; });
    QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::PermissionDenied);
    operation = m_repository->findOperation(m_project, u"revoked-save"); QVERIFY(operation && !operation.value());
    auto changed = configuration(); auto destinations = changed.value("destinations").toArray();
    auto target = destinations[0].toObject(); target.insert("name", "修改后的调度出口"); destinations[0] = target; changed["destinations"] = destinations;
    auto changedInput = record(changed);
    rejected = m_repository->saveDraft(changedInput, 0, originalRevisionVersion, u"first-save", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_OPERATION_CONFLICT"));
    FixtureConnection fixture(m_config); QVERIFY(fixture.db.open()); QSqlQuery query(fixture.db);
    QVERIFY(query.exec("CREATE TRIGGER reject_forwarding_audit BEFORE INSERT ON project_forwarding_operations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test audit rejection'"));
    rejected = m_repository->saveDraft(changedInput, 1, m_revisionVersion, u"audit-failure", u"engineer"); QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("MYSQL_FORWARDING_AUDIT_WRITE_FAILED"));
    QVERIFY(query.exec("DROP TRIGGER reject_forwarding_audit")); query.finish();
    const auto unchanged = m_repository->find(m_project, m_revision); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion, quint64(1)); QCOMPARE(unchanged.value()->sha256, originalDigest);
    operation = m_repository->findOperation(m_project, u"audit-failure"); QVERIFY(operation && !operation.value());
    saved = m_repository->saveDraft(changedInput, 1, m_revisionVersion, u"second-save", u"engineer"); QVERIFY(saved); ++m_revisionVersion;
    m_repository.reset(); auto reconnected = MySqlForwardingRepository::connect(m_config, {}); QVERIFY(reconnected); m_repository = reconnected.takeValue();
    replay = m_repository->saveDraft(input, 0, originalRevisionVersion, u"first-save", u"engineer");
    QVERIFY(replay); QVERIFY(replay.value().replayed); QCOMPARE(replay.value().contentSha256, originalDigest);
    const auto hidden = m_repository->find(u"other-project", m_revision); QVERIFY(hidden && !hidden.value());
    const auto hiddenOperation = m_repository->findOperation(u"other-project", u"first-save"); QVERIFY(hiddenOperation && !hiddenOperation.value());
    // Even a caller-provided automatic reconnect option cannot turn a lost
    // original transaction into a successful COMMIT on a new empty session.
    m_repository.reset(); auto reconnectRequested = m_config;
    reconnectRequested.connectOptions += QStringLiteral(";MYSQL_OPT_RECONNECT=TRUE");
    reconnected = MySqlForwardingRepository::connect(reconnectRequested, {}); QVERIFY(reconnected);
    m_repository = reconnected.takeValue();
    bool killed = false;
    auto disconnectBeforeCommit = [&] {
        for (const auto &name : QSqlDatabase::connectionNames()) {
            if (!name.startsWith("powercommscada-forwarding-")) continue;
            auto source = QSqlDatabase::database(name, false); QSqlQuery connection(source);
            if (!connection.exec("SELECT CONNECTION_ID()") || !connection.next()) return false;
            const auto connectionId = connection.value(0).toULongLong(); connection.finish();
            QSqlQuery kill(fixture.db); killed = kill.exec(QStringLiteral("KILL CONNECTION %1").arg(connectionId)); return killed;
        }
        return false;
    };
    rejected = m_repository->saveDraft(changedInput, 2, m_revisionVersion, u"lost-commit-ack", u"engineer", disconnectBeforeCommit);
    QVERIFY(killed); QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::CommitResultUnknown);
    m_repository.reset(); reconnected = MySqlForwardingRepository::connect(m_config, {}); QVERIFY(reconnected); m_repository = reconnected.takeValue();
    operation = m_repository->findOperation(m_project, u"lost-commit-ack"); QVERIFY(operation && !operation.value());
    const auto retained = m_repository->find(m_project, m_revision); QVERIFY(retained && retained.value());
    QCOMPARE(retained.value()->rowVersion, quint64(2));
}
void MySqlForwardingTest::sourceOwnershipAndDraftMutationProtection()
{
    QVERIFY2(createBase("references"), qPrintable(m_failure));
    auto json = configuration(); auto input = record(json);
    auto saved = m_repository->saveDraft(input, 0, m_revisionVersion, u"bind-source", u"engineer");
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode)); ++m_revisionVersion;
    const auto mappedDelete=m_pointRepository->deleteInDraft(m_project,m_revision,m_points[0].pointId,m_revisionVersion,m_points[0].rowVersion);
    QVERIFY(!mappedDelete);QCOMPARE(mappedDelete.error().diagnosticCode,QStringLiteral("POINT_REFERENCED"));
    auto wrongNodeJson = json; auto wrongTargets = wrongNodeJson.value("destinations").toArray();
    auto wrongTarget = wrongTargets[0].toObject(); wrongTarget["nodeId"] = "wrong-node";
    wrongTargets[0] = wrongTarget; wrongNodeJson["destinations"] = wrongTargets;
    const auto wrongNodeSave = m_repository->saveDraft(record(wrongNodeJson), 1, m_revisionVersion, u"wrong-node", u"engineer");
    QVERIFY(!wrongNodeSave); QCOMPARE(wrongNodeSave.error().diagnosticCode, QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    auto multipleInputs = m_points[0];
    multipleInputs.iec104Inputs.append(project::Iec104InputBinding{"second-active-input", m_channel.channelId, 500, 1, true});
    const auto rejectedMultipleInputs = m_pointRepository->updateInDraft(multipleInputs, m_revisionVersion, 1);
    QVERIFY(!rejectedMultipleInputs); QCOMPARE(rejectedMultipleInputs.error().diagnosticCode, QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    auto incompatible = m_points[0]; incompatible.type = project::LogicalPointType::Analog;
    incompatible.iec104Inputs[0].typeId = 13;
    const auto rejectedPoint = m_pointRepository->updateInDraft(incompatible, m_revisionVersion, 1);
    QVERIFY(!rejectedPoint); QCOMPARE(rejectedPoint.error().diagnosticCode, QStringLiteral("DRAFT_POINT_FORWARDING_REFERENCED"));
    auto disabledPoint = m_points[0]; disabledPoint.iec104Inputs[0].enabled = false;
    const auto rejectedInput = m_pointRepository->updateInDraft(disabledPoint, m_revisionVersion, 1);
    QVERIFY(!rejectedInput); QCOMPARE(rejectedInput.error().diagnosticCode, QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    auto moved = m_channel; moved.nodeId = "other-node";
    const auto rejectedChannel = m_channels->updateInDraft(moved, m_revisionVersion, 1);
    QVERIFY(!rejectedChannel); QCOMPARE(rejectedChannel.error().diagnosticCode, QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    auto disabledChannel = m_channel; disabledChannel.enabled = false;
    const auto rejectedDisable = m_channels->updateInDraft(disabledChannel, m_revisionVersion, 1);
    QVERIFY(!rejectedDisable); QCOMPARE(rejectedDisable.error().diagnosticCode, QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    // Disabled destinations keep reference identity/type but permit absent live sources.
    auto destinations = json.value("destinations").toArray(); auto target = destinations[0].toObject();
    target["enabled"] = false; target["nodeId"] = ""; destinations[0] = target; json["destinations"] = destinations;
    saved = m_repository->saveDraft(record(json), 1, m_revisionVersion, u"disable-destination", u"engineer"); QVERIFY(saved); ++m_revisionVersion;
    const auto disabledSaved = m_pointRepository->updateInDraft(disabledPoint, m_revisionVersion, 1);
    QVERIFY2(disabledSaved, disabledSaved ? "" : qPrintable(disabledSaved.error().diagnosticCode)); ++m_revisionVersion;
    target["enabled"] = true; target["nodeId"] = m_node; destinations[0] = target; json["destinations"] = destinations;
    auto rejected = m_repository->saveDraft(record(json), 2, m_revisionVersion, u"enable-without-source", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    json["destinations"] = QJsonArray{destination(m_node, false)};
    auto mappings = json.value("mappings").toArray(); auto missing = mappings[0].toObject();
    missing["sourcePointId"] = "missing-point"; mappings[0] = missing; json["mappings"] = mappings;
    rejected = m_repository->saveDraft(record(json), 2, m_revisionVersion, u"disabled-missing-source", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_POINT_MISSING"));
    auto mismatchedProject = input; mismatchedProject.projectId = "atomic-project";
    auto sourceJson = configuration(); sourceJson["projectId"] = mismatchedProject.projectId;
    mismatchedProject.configurationJson = QJsonDocument(sourceJson).toJson(QJsonDocument::Compact);
    rejected = m_repository->saveDraft(mismatchedProject, 2, m_revisionVersion, u"cross-project", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_PROJECT_MISMATCH"));
}
void MySqlForwardingTest::publishedIsolationInheritanceAndBoundedPointBatches()
{
    QVERIFY2(createBase("batches", 300), qPrintable(m_failure));
    auto input = record(configuration()); const auto originalRevisionVersion = m_revisionVersion;
    auto saved = m_repository->saveDraft(input, 0, m_revisionVersion, u"batch-save", u"engineer");
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode)); ++m_revisionVersion;
    FixtureConnection fixture(m_config); QVERIFY(fixture.db.open()); QSqlQuery query(fixture.db);
    query.prepare("UPDATE project_revisions SET revision_status='published' WHERE revision_id=?"); query.addBindValue(m_revision); QVERIFY(query.exec());
    query.prepare("UPDATE projects SET active_revision_id=?,project_status='active' WHERE project_id=?");
    query.addBindValue(m_revision); query.addBindValue(m_project); QVERIFY(query.exec()); query.finish();
    // These pointer changes are a persistence fixture. Forward activation is covered separately.
    const auto published = m_repository->findPublished(m_project); QVERIFY(published && published.value());
    auto rejected = m_repository->saveDraft(input, 1, m_revisionVersion, u"edit-published", u"engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_REVISION_CONFLICT"));
    project::ProjectRevision next; next.projectId = m_project; next.revisionId = "batches-next"; next.basedOnRevisionId = m_revision;
    const auto nextSaved = m_revisions->createDraft(next, 2, m_revisionVersion); QVERIFY(nextSaved);
    const auto inherited = m_repository->find(m_project, next.revisionId); QVERIFY(inherited && inherited.value());
    QCOMPARE(inherited.value()->rowVersion, quint64(1)); QCOMPARE(inherited.value()->configurationJson, published.value()->configurationJson);
    const auto replay = m_repository->saveDraft(input, 0, originalRevisionVersion, u"batch-save", u"engineer");
    QVERIFY(replay && replay.value().replayed);
    input.revisionId = next.revisionId;
    auto changed = configuration(); auto targets = changed.value("destinations").toArray(); auto target = targets[0].toObject();
    target["name"] = "继承草稿修改"; targets[0] = target; changed["destinations"] = targets;
    input.configurationJson = QJsonDocument(changed).toJson(QJsonDocument::Compact);
    saved = m_repository->saveDraft(input, 1, 1, u"next-edit", u"engineer"); QVERIFY(saved);
    const auto retained = m_repository->findPublished(m_project); QVERIFY(retained && retained.value());
    QCOMPARE(retained.value()->sha256, published.value()->sha256);
    const auto noClonedOperation = m_repository->findOperation(m_project, u"next-unrelated"); QVERIFY(noClonedOperation && !noClonedOperation.value());
}
void MySqlForwardingTest::largeLegacyArtifactRetainsAuthoritativeForwarding()
{
    QVERIFY2(createBase("large-legacy",0),qPrintable(m_failure));
    const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_LARGE_FORWARD_POINTS")==10000?10000:5000;
    for(int first=0;first<count;first+=500){QVector<project::LogicalPoint> batch;
        for(int i=first;i<first+500;++i){project::LogicalPoint point;point.projectId=m_project;point.revisionId=m_revision;
            point.pointId=QString("large-point-%1").arg(i,5,10,QChar('0'));point.name=point.pointId;
            point.iec104Inputs={{QString("large-binding-%1").arg(i,5,10,QChar('0')),m_channel.channelId,quint32(i+100),1,true}};
            batch.append(point);m_points.append(point);}
        const auto saved=m_pointRepository->createBatchInDraft(batch,m_revisionVersion);QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));m_revisionVersion=saved.value();}
    const auto saved=m_repository->saveDraft(record(configuration()),0,m_revisionVersion,u"large-save",u"engineer");
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));m_revisionVersion=saved.value().revisionRowVersion;
    const integration::forward_::FrameworkAppRuntimeModelBuilder builder;project::DraftRuntimeModelService models(*m_revisions,builder);
    const auto model=models.buildForNode(m_revision,m_revisionVersion,m_node);QVERIFY2(model,model?"":qPrintable(model.error().diagnosticCode));
    qInfo()<<"Large legacy source count"<<count<<"model bytes"<<model.value().modelJson.size();
    auto artifacts=MySqlNodeRuntimeArtifactRepository::connect(m_config,{});QVERIFY(artifacts);
    auto substituted=model.value();auto candidate=QJsonDocument::fromJson(substituted.modelJson).object();auto bindings=candidate["bindings"].toArray();bool changed=false;
    for(qsizetype i=0;i<bindings.size();++i){auto binding=bindings[i].toObject();if(binding["mode"].toInt(-1)!=0||binding["pointId"].toString()!=m_points.last().pointId)continue;
        auto address=binding["address"].toObject();address["ioa"]=800000;binding["address"]=address;bindings[i]=binding;changed=true;break;}
    QVERIFY(changed);candidate["bindings"]=bindings;substituted.modelJson=QJsonDocument(candidate).toJson(QJsonDocument::Compact);
    substituted.modelSha256=QCryptographicHash::hash(substituted.modelJson,QCryptographicHash::Sha256).toHex();
    const auto rejected=artifacts.value()->saveFromDraft(substituted,0);QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("FORWARDING_ARTIFACT_SOURCE_MISMATCH"));
    const auto artifact=artifacts.value()->saveFromDraft(model.value(),0);QVERIFY2(artifact,artifact?"":qPrintable(artifact.error().diagnosticCode));
    const auto read=artifacts.value()->find(m_revision,m_node);QVERIFY(read&&read.value());QCOMPARE(read.value()->modelSha256,model.value().modelSha256);
    const auto backup=project::NodeRuntimeArtifactPackageCodec::encode(*read.value());QVERIFY(!backup.isEmpty());
    std::optional<project::NodeRuntimeArtifact> restored;QString error;
    QVERIFY2(project::NodeRuntimeArtifactPackageCodec::decode(backup,project::ProjectPackageImportMode::BackupRestore,&restored,&error),qPrintable(error));
    QVERIFY(restored);QCOMPARE(restored->modelSha256,read.value()->modelSha256);QCOMPARE(restored->modelJson,read.value()->modelJson);
    if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_LARGE_FORWARD_CAPTURE")==1){
        auto repository=MySqlPackageSnapshotRepository::connect(m_config,{});QVERIFY(repository);bool found=false;
        const auto captured=repository.value()->captureInstance([&](QStringView participant,QByteArrayView payload,QString *failure){
            if(participant!=u"project.nodeRuntimeArtifacts")return true;
            std::optional<project::NodeRuntimeArtifact> decoded;
            if(!project::NodeRuntimeArtifactPackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&decoded,failure)||!decoded)return false;
            if(decoded->revisionId==m_revision){found=decoded->modelSha256==model.value().modelSha256&&decoded->modelJson==model.value().modelJson;return found;}
            return true;
        });
        QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QVERIFY(found);
    }
    if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_LEGACY_BATCH")==1){
        identity::UserAccount user;user.userId="large-engineer";user.username=user.normalizedUsername="largeengineer";user.displayName="Large batch engineer";
        user.createdAtUtc=user.updatedAtUtc=QDateTime::currentDateTimeUtc();const auto issued=identity::SessionTokenService{}.issue(user,user.createdAtUtc);QVERIFY(issued);
        FixtureConnection fixture(m_config);QVERIFY(fixture.db.open());QSqlQuery sql(fixture.db);QVERIFY(sql.exec("SET time_zone='+00:00'"));
        QVERIFY(sql.exec("INSERT INTO iam_users VALUES('large-engineer','largeengineer','largeengineer','Large batch engineer',1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));sql.finish();
        sql.prepare("INSERT INTO iam_password_credentials VALUES('large-engineer',?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        sql.addBindValue(identity::PasswordHasher::algorithmId());sql.addBindValue(identity::PasswordHasher::formatVersion());sql.addBindValue(600000);sql.addBindValue(QByteArray(16,'s'));sql.addBindValue(QByteArray(32,'h'));sql.addBindValue("identity.password.pepper.v1");QVERIFY(sql.exec());sql.finish();
        sql.prepare("INSERT INTO iam_project_users VALUES(?,'large-engineer')");sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();
        QVERIFY(sql.exec("INSERT INTO iam_roles VALUES('large-role','Large batch',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));sql.finish();
        const QSet<QString> permissions{"workspace.engineering.enter","project.publish","project.activate","point.read","project.read"};
        for(const auto &permission:permissions){sql.prepare("INSERT INTO iam_role_permissions VALUES('large-role',?,UTC_TIMESTAMP(6))");sql.addBindValue(permission);QVERIFY(sql.exec());sql.finish();}
        sql.prepare("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES('large-role-binding','human_user','large-engineer','large-role',?,'project',?,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'exact_v1')");sql.addBindValue(m_project);sql.addBindValue(m_project);QVERIFY(sql.exec());sql.finish();
        sql.prepare("INSERT INTO iam_sessions(session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,row_version) VALUES(?,'large-engineer',?,1,?,?,?,?,1)");
        sql.addBindValue(issued->record.sessionId);sql.addBindValue(issued->record.tokenHash);sql.addBindValue(issued->record.createdAtUtc);sql.addBindValue(issued->record.lastActivityAtUtc);sql.addBindValue(issued->record.idleExpiresAtUtc);sql.addBindValue(issued->record.absoluteExpiresAtUtc);QVERIFY(sql.exec());sql.finish();
        identity::CurrentSessionResult current;current.outcome=identity::CurrentSessionOutcome::Success;current.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        identity::CurrentSessionSuccess success;success.user=user;success.session=issued->record;success.authorization.authzVersion=1;
        identity::RoleBinding binding;binding.subjectId=user.userId;binding.roleId="large-role";binding.projectId=m_project;binding.scopeType=identity::ScopeType::Project;binding.scopeId=m_project;binding.permissions=permissions;success.authorization.bindings.append(binding);current.success=success;
        auto batches=MySqlPublicationBatchRepository::connect(m_config,{});QVERIFY(batches);const auto sources=batches.value()->sources(m_project,m_revision);QVERIFY2(sources,sources?"":qPrintable(sources.error().diagnosticCode));
        const auto nodes=sources.value()["nodes"].toArray();QCOMPARE(nodes.size(),1);QCOMPARE(nodes[0].toObject()["inputCount"].toString(),QString::number(count));
        project::PublicationBatchCreate request;request.projectId=m_project;request.revisionId=m_revision;request.batchId="large-batch";request.operationId="large-create";
        request.expectedProjectRowVersion=sources.value()["projectRowVersion"].toString().toULongLong();request.expectedRevisionRowVersion=m_revisionVersion;
        request.nodes.append({m_node,nodes[0].toObject()["artifactRowVersion"].toString().toULongLong()});
        current.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        const auto created=batches.value()->create(request,current);QVERIFY2(created,created?"":qPrintable(created.error().diagnosticCode));
        QCOMPARE(created.value().nodes.size(),1);QCOMPARE(created.value().nodes[0].inputCount,quint64(count));
        const auto reread=batches.value()->find(m_project,request.batchId);QVERIFY(reread&&reread.value());QCOMPARE(reread.value()->nodes[0].inputCount,quint64(count));
    }
}

void MySqlForwardingTest::corruptConfigurationCannotBypassArtifactAndPublicationGates()
{
    QVERIFY2(createBase("gates"), qPrintable(m_failure));
    project::LogicalPoint unbound; unbound.projectId = m_project; unbound.revisionId = m_revision;
    unbound.pointId = "gates-unbound"; unbound.name = "目录中保留的未绑业务点";
    const auto savedUnbound = m_pointRepository->createInDraft(unbound, m_revisionVersion);
    QVERIFY(savedUnbound); ++m_revisionVersion;
    const integration::forward_::FrameworkAppRuntimeModelBuilder builder;
    project::DraftRuntimeModelService models(*m_revisions, builder);
    const auto pureInputs = models.buildForNode(m_revision, m_revisionVersion, m_node);
    if (!pureInputs && pureInputs.error().diagnosticCode == u"FRAMEWORK_APP_BUILDER_UNAVAILABLE")
        QSKIP("Real Framework/app validation is required for the forwarding gates regression");
    QVERIFY2(pureInputs, pureInputs ? "" : qPrintable(pureInputs.error().diagnosticCode));
    const auto json = configuration(); const auto input = record(json);
    auto saved = m_repository->saveDraft(input, 0, m_revisionVersion, u"gates-save", u"engineer");
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode)); ++m_revisionVersion;
    const auto model = models.buildForNode(m_revision, m_revisionVersion, m_node);
    if (!model && model.error().diagnosticCode == u"FRAMEWORK_APP_BUILDER_UNAVAILABLE")
        QSKIP("Real Framework/app validation is required for the forwarding gates regression");
    QVERIFY2(model, model ? "" : qPrintable(model.error().diagnosticCode));
    auto artifacts = MySqlNodeRuntimeArtifactRepository::connect(m_config, {}); QVERIFY(artifacts);
    FixtureConnection fixture(m_config); QVERIFY(fixture.db.open()); QSqlQuery query(fixture.db);
    auto omittedOutput = pureInputs.value(); omittedOutput.sourceRowVersion = m_revisionVersion;
    const auto rejectedOmitted = artifacts.value()->saveFromDraft(omittedOutput, 0);
    QVERIFY(!rejectedOmitted); QCOMPARE(rejectedOmitted.error().diagnosticCode, QStringLiteral("FORWARDING_ARTIFACT_AUTHORITY_MISMATCH"));
    query.prepare("DELETE FROM project_forwarding_configs WHERE revision_id=?"); query.addBindValue(m_revision); QVERIFY(query.exec()); query.finish();
    const auto rejectedExtra = artifacts.value()->saveFromDraft(model.value(), 0);
    QVERIFY(!rejectedExtra); QCOMPARE(rejectedExtra.error().diagnosticCode, QStringLiteral("FORWARDING_ARTIFACT_AUTHORITY_MISMATCH"));
    query.prepare("INSERT INTO project_forwarding_configs(revision_id,row_version,configuration_json) VALUES(?,1,?)");
    query.addBindValue(m_revision); query.addBindValue(input.configurationJson); QVERIFY(query.exec()); query.finish();
    // A valid native model with identical outputs still cannot replace the
    // authorized physical source address or network endpoint.
    for (int change = 0; change < 2; ++change) {
        auto substituted = model.value(); auto document = QJsonDocument::fromJson(substituted.modelJson).object();
        if (change == 0) {
            auto bindings = document.value("bindings").toArray(); bool changed = false;
            for (qsizetype i = 0; i < bindings.size(); ++i) {
                auto binding = bindings[i].toObject();
                if (binding.value("mode").toInt(-1) != 0 || binding.value("pointId").toString() != m_points[0].pointId) continue;
                auto address = binding.value("address").toObject(); address["ioa"] = 101; binding["address"] = address;
                bindings[i] = binding; changed = true;
            }
            QVERIFY(changed); document["bindings"] = bindings;
        } else {
            auto channels = document.value("channels").toArray(); bool changed = false;
            for (qsizetype i = 0; i < channels.size(); ++i) {
                auto channel = channels[i].toObject();
                if (channel.value("id").toString() != m_channel.channelId) continue;
                auto config = channel.value("config").toObject(); QVERIFY(config.contains("remoteAddress"));
                config["remoteAddress"] = "127.0.0.2"; channel["config"] = config; channels[i] = channel; changed = true;
            }
            QVERIFY(changed); document["channels"] = channels;
        }
        substituted.modelJson = QJsonDocument(document).toJson(QJsonDocument::Compact);
        substituted.modelSha256 = QCryptographicHash::hash(substituted.modelJson, QCryptographicHash::Sha256).toHex();
        const auto rejectedSource = artifacts.value()->saveFromDraft(substituted, 0);
        QVERIFY(!rejectedSource); QCOMPARE(rejectedSource.error().diagnosticCode, QStringLiteral("FORWARDING_ARTIFACT_SOURCE_MISMATCH"));
    }
    auto broken = json; auto mappings = broken.value("mappings").toArray(); auto mapping = mappings[0].toObject();
    mapping["sourcePointId"] = "missing-source"; mappings[0] = mapping; broken["mappings"] = mappings;
    auto write = [&](QByteArrayView bytes) {
        query.prepare("UPDATE project_forwarding_configs SET configuration_json=? WHERE revision_id=?");
        query.addBindValue(QByteArray(bytes.data(), bytes.size())); query.addBindValue(m_revision);
        const bool result = query.exec(); query.finish(); return result;
    };
    QVERIFY(write(QJsonDocument(broken).toJson(QJsonDocument::Compact)));
    auto rejected = artifacts.value()->saveFromDraft(model.value(), 0);
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_POINT_MISSING"));
    const auto absent = artifacts.value()->find(m_revision, m_node); QVERIFY(absent && !absent.value());
    QVERIFY(write("{"));
    rejected = artifacts.value()->saveFromDraft(model.value(), 0); QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("FORWARDING_CONFIGURATION_INVALID"));
    QVERIFY(write(input.configurationJson));
    const auto artifact = artifacts.value()->saveFromDraft(model.value(), 0);
    QVERIFY2(artifact, artifact ? "" : qPrintable(artifact.error().diagnosticCode));
    // Runtime outgoing points are execution details. They neither become
    // SCADA logical points nor appear as extra unbound catalog rows. The
    // temporary publication pointers below only exercise this read projection.
    query.prepare("UPDATE project_revisions SET revision_status='published' WHERE revision_id=?"); query.addBindValue(m_revision); QVERIFY(query.exec()); query.finish();
    query.prepare("UPDATE projects SET project_status='active',active_revision_id=? WHERE project_id=?");
    query.addBindValue(m_revision); query.addBindValue(m_project); QVERIFY(query.exec()); query.finish();
    auto catalog = MySqlRuntimeCatalogRepository::connect(m_config, {}); QVERIFY(catalog);
    for (auto purpose : {project::RuntimeCatalogPurpose::Realtime, project::RuntimeCatalogPurpose::History}) {
        const auto snapshot = catalog.value()->snapshot(m_project, purpose);
        QVERIFY2(snapshot, snapshot ? "" : qPrintable(snapshot.error().diagnosticCode));
        QCOMPARE(snapshot.value().points.size(), qsizetype(2));
        bool sourceSeen = false, unboundSeen = false;
        for (const auto &point : snapshot.value().points) {
            QVERIFY(!point.pointId.startsWith("fw-point-"));
            if (point.pointId == m_points[0].pointId) { sourceSeen = true; QCOMPARE(point.sourceStatus, QStringLiteral("active")); }
            else if (point.pointId == unbound.pointId) { unboundSeen = true; QCOMPARE(point.sourceStatus, QStringLiteral("unbound")); }
            else QFAIL("Artifact-only outgoing point leaked into runtime catalog");
        }
        QVERIFY(sourceSeen && unboundSeen);
    }
    query.prepare("SELECT COUNT(*) FROM logical_points WHERE revision_id=?"); query.addBindValue(m_revision);
    QVERIFY(query.exec() && query.next()); QCOMPARE(query.value(0).toInt(), 2); query.finish();
    query.prepare("UPDATE projects SET project_status='pending_activation',active_revision_id=NULL WHERE project_id=?"); query.addBindValue(m_project); QVERIFY(query.exec()); query.finish();
    query.prepare("UPDATE project_revisions SET revision_status='draft' WHERE revision_id=?"); query.addBindValue(m_revision); QVERIFY(query.exec()); query.finish();
    auto tasks = MySqlPublicationTaskRepository::connect(m_config, {}); QVERIFY(tasks);
    QVERIFY(write(QJsonDocument(broken).toJson(QJsonDocument::Compact)));
    const auto badPending = tasks.value()->createPending(u"forwarding-bad-task", artifact.value(), u"engineer", {}, true);
    QVERIFY(!badPending); QCOMPARE(badPending.error().diagnosticCode, QStringLiteral("FORWARDING_POINT_MISSING"));
    const auto absentTask = tasks.value()->find(u"forwarding-bad-task"); QVERIFY(absentTask && !absentTask.value());
    QVERIFY(write(input.configurationJson));
    const auto pending = tasks.value()->createPending(u"forwarding-valid-task", artifact.value(), u"engineer", {}, true);
    QVERIFY2(pending, pending ? "" : qPrintable(pending.error().diagnosticCode));
    // Isolated persisted-state fixture exercises commit gating; this does not
    // claim Forward activation or remote-device acceptance.
    QVERIFY(query.exec("UPDATE project_publication_tasks SET task_status='node_applied_pending_commit' WHERE publication_id='forwarding-valid-task'")); query.finish();
    QVERIFY(write(QJsonDocument(broken).toJson(QJsonDocument::Compact)));
    const auto badCommit = tasks.value()->commitAppliedSingleNode(u"forwarding-valid-task", pending.value().rowVersion, 2, m_revision);
    QVERIFY(!badCommit); QCOMPARE(badCommit.error().diagnosticCode, QStringLiteral("FORWARDING_POINT_MISSING"));
    const auto retainedTask = tasks.value()->find(u"forwarding-valid-task"); QVERIFY(retainedTask && retainedTask.value());
    QCOMPARE(retainedTask.value()->status, project::PublicationTaskStatus::NodeAppliedPendingCommit);
    const auto revision = m_revisions->findById(m_revision); QVERIFY(revision && revision.value());
    QCOMPARE(revision.value()->status, project::ProjectRevisionStatus::Draft);
    const auto unpublished = m_repository->findPublished(m_project); QVERIFY(unpublished && !unpublished.value());
    QVERIFY(write(input.configurationJson));
    auto edited = json; auto destinations = edited.value("destinations").toArray(); auto destination = destinations[0].toObject();
    destination["name"] = "版本变更后的出口"; destinations[0] = destination; edited["destinations"] = destinations;
    saved = m_repository->saveDraft(record(edited), 1, m_revisionVersion, u"gates-next-version", u"engineer"); QVERIFY(saved); ++m_revisionVersion;
    const auto staleArtifact = artifacts.value()->saveFromDraft(model.value(), 1);
    QVERIFY(!staleArtifact); QCOMPARE(staleArtifact.error().diagnosticCode,
        QStringLiteral("NODE_ARTIFACT_PUBLICATION_UNSETTLED/forwarding-valid-task"));
    const auto staleTask = tasks.value()->createPending(u"forwarding-stale-task", artifact.value(), u"engineer", {}, true);
    // The unresolved activation fence is stronger than the later source check.
    QVERIFY(!staleTask); QCOMPARE(staleTask.error().diagnosticCode, QStringLiteral("PUBLICATION_UNSETTLED_TASK/forwarding-valid-task"));
}
QTEST_GUILESS_MAIN(MySqlForwardingTest)
#include "test_mysql_forwarding.moc"
