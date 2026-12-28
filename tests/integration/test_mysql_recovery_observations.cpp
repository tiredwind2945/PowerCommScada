#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/RecoveryObservationPackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryAnchorRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlObservationMonoRepository.h"
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "../../server/persistence/adapters/mysql/src/infrastructure/HistoryRetentionPrivate.h"
#include "../../server/persistence/adapters/mysql/src/infrastructure/RecoveryObservationStoragePrivate.h"
#include "powercommscada/alarm/ObservationMonoMachine.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/alarm/AlarmInhibition.h"
#include "powercommscada/project/ObservationMonoPackageCodec.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QSqlDatabase>
#include <QElapsedTimer>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>
#include <QSemaphore>
#include <future>
#include <atomic>
#include <algorithm>
using namespace powercommscada;
using namespace persistence;using namespace persistence::mysql;
namespace R=PowerComm::ForwardWire::Recovery;
namespace {
QJsonObject context(){return {{"projectId","project-1"},{"nodeId","node-1"},{"configRevision","revision-1"},{"captureId","capture-1"},{"monotonicEpoch","epoch-1"}};}
QJsonObject input(quint64 n,bool gap=false){return {{"schemaVersion",1},{"streamId","stream-1"},{"sequence",QString::number(n)},{"context",context()},{"kind",gap?"gap":"observation"},
    {"storeSequence",QString::number(gap?0:n)},{"monotonicNanos",QString::number(gap?0:n*100)},
    {"point",gap?QJsonValue(QJsonValue::Null):QJsonValue(QJsonObject{{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence",QString::number(n)},
        {"value",QJsonObject{{"kind","int64"},{"value","-9223372036854775808"}}},{"quality",QJsonObject{{"validity","bad"},{"freshness","stale"},{"test",false},{"substituted",true},{"raw",QJsonObject{{"protocol","iec104"},{"bits","255"}}}}},
        {"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","1720000000"},{"nanos",123456789}}}})}, {"reason",gap?"captureStarted":""}};}
QJsonArray groupRecords(const QString &stream,quint64 first,quint64 count){
    QJsonArray rows;for(quint64 n=first;n<first+count;++n){auto r=input(n,n==1);r["streamId"]=stream;
        auto c=r["context"].toObject();c["captureId"]=stream+"-capture";r["context"]=c;rows.append(r);}return rows;
}
std::optional<R::ValidatedGroup> validatedGroup(const QJsonArray &records){
    if(records.isEmpty()||records.size()>R::MaximumGroupRecords)return std::nullopt;
    const auto first=records.first().toObject(),ctx=first["context"].toObject();std::optional<R::ValidatedGroup> result;
    for(qsizetype offset=0;offset<records.size();offset+=R::MaximumBatchRecords){QJsonArray rows;
        for(qsizetype index=offset;index<qMin(offset+R::MaximumBatchRecords,records.size());++index)rows.append(records[index]);
        const auto frame=R::ValidatedBatch::fromObject({{"protocolVersion","1"},{"schemaVersion",first["schemaVersion"]},
            {"messageType","RecoveryObservationBatch"},{"projectId",ctx["projectId"]},{"nodeId",ctx["nodeId"]},
            {"instanceId","group-test-instance"},{"configRevision",ctx["configRevision"]},{"sessionEpoch","1"},
            {"streamId",first["streamId"]},{"records",rows}});
        if(!frame)return std::nullopt;if(!result)result.emplace(*frame);else if(!result->append(*frame))return std::nullopt;
    }return result;
}
alarm::AlarmRule isolationRule(){return {"project-1","node-1","rule-1","v1","revision-1","point-1","binding-1","channel-1"};}
QJsonObject isolationInput(quint64 n,bool value=false){auto r=input(n,n==1);r["streamId"]="isolation-stream";auto c=context();c["captureId"]="isolation-capture";r["context"]=c;
    if(n!=1){auto p=r["point"].toObject();p["sourceGeneration"]="5";p["value"]=QJsonObject{{"kind","singlePoint"},{"value",value}};p["quality"]=QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};p["receivedTime"]=QJsonObject{{"seconds",QString::number(100+n)},{"nanos",0}};r["point"]=p;}return r;}
alarm::AlarmRecoveryAnchorRecord isolationAnchor(quint64 index,quint64 rawNext){alarm::AlarmRecoveryAnchorRecord r;auto &a=r.anchor;a.anchorId=QStringLiteral("isolation-anchor-%1").arg(index);a.identity={"project-1","node-1",QStringLiteral("instance-%1").arg(index),"revision-1",QStringLiteral("point-stream-%1").arg(index)};a.sessionEpoch=index;a.snapshotId=QStringLiteral("snapshot-%1").arg(index);a.pointNextSequence=1;a.chunksSha256=QByteArray(32,char(index));a.eventStreamId="isolation-events";a.eventReplayFrom=1;a.eventNextSequence=1;a.captureId="isolation-capture";
    auto &s=r.snapshot;s.identity={a.identity.projectId,a.identity.nodeId,a.identity.instanceId,a.identity.configRevision,a.identity.streamId};s.snapshotId=a.snapshotId;s.sessionEpoch=index;s.nextSequence=1;s.availability=realtime::PartitionAvailability::Current;
    realtime::PointState p{"point-1","binding-1","channel-1",5,false,{realtime::Validity::Good,realtime::Freshness::Fresh,false,false,std::nullopt},std::nullopt,{qint64(100+rawNext-1),0}};s.points.insert(p.pointId,p);s.sourceGenerations.insert(p.bindingId,5);r.rules={isolationRule()};return r;}
QJsonObject isolationBoundary(const alarm::AlarmRecoveryAnchorRecord &r,quint64 next){const auto &a=r.anchor;auto c=context();c["captureId"]="isolation-capture";return {{"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBoundary"},{"boundaryId",a.anchorId},{"anchorId",a.anchorId},{"projectId",a.identity.projectId},{"nodeId",a.identity.nodeId},{"instanceId",a.identity.instanceId},{"configRevision",a.identity.configRevision},{"sessionEpoch",QString::number(a.sessionEpoch)},{"pointStreamId",a.identity.streamId},{"snapshotId",a.snapshotId},{"snapshotChunksSha256",QString::fromLatin1(a.chunksSha256.toHex())},
    {"cursor",QJsonObject{{"streamId","isolation-stream"},{"context",c},{"nextSequence",QString::number(next)},{"lastStoreSequence",QString::number(next-1)},{"storeThroughSequence",QString::number(next-1)},{"monotonicNanos",QString::number((next-1)*100)}}}};}

// Typed schema2 integration fixtures use actual Repository transactions. They
// are deliberately separate from the real TLS/browser evidence; no fixture
// anchor is claimed to be a received physical snapshot.
struct MonoSqlFixture {
    MySqlProbeConfig config;QString prefix,name,projectId,revisionId,nodeId,pointId,bindingId,channelId,streamId,error;QSqlDatabase db;QVector<alarm::AlarmRule> definitions;bool twoSources=false;
    explicit MonoSqlFixture(MySqlProbeConfig c,QString id):config(std::move(c)),prefix(std::move(id)),name(prefix+"-sql"),projectId(prefix+"-project"),revisionId(prefix+"-revision"),nodeId(prefix+"-node"),pointId(prefix+"-point"),bindingId(prefix+"-binding"),channelId(prefix+"-channel"),streamId(prefix+"-raw") {
        db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
    }
    ~MonoSqlFixture(){db.close();db={};QSqlDatabase::removeDatabase(name);}
    QJsonObject ctx()const{return {{"projectId",projectId},{"nodeId",nodeId},{"configRevision",revisionId},{"captureId",prefix+"-capture"},{"monotonicEpoch",prefix+"-epoch"}};}
    QString pointName(bool second=false)const{return second?pointId+"2":pointId;}
    QString bindingName(bool second=false)const{return second?bindingId+"2":bindingId;}
    alarm::AlarmRule rule(QString suffix="rule",bool second=false)const {alarm::AlarmRule r{projectId,nodeId,prefix+"-"+suffix,"v1",revisionId,pointName(second),bindingName(second),channelId};r.severity="warning";r.timingPolicy="observationMonoV1";r.activationDelayMillis=500;r.recoveryDelayMillis=300;return r;}
    realtime::PointState point(bool value,quint64 millis,bool second=false)const{return {pointName(second),bindingName(second),channelId,5,value,{realtime::Validity::Good,realtime::Freshness::Fresh,false,false,realtime::RawQuality{"iec104",0}},std::nullopt,{qint64(1000+millis/1000),quint32(millis%1000*1000000)}};}
    QJsonObject observation(quint64 seq,quint64 store,quint64 millis,bool value,bool second=false)const{return {{"schemaVersion",2},{"streamId",streamId},{"sequence",QString::number(seq)},{"context",ctx()},{"kind","observation"},{"storeSequence",QString::number(store)},{"monotonicNanos",QString::number(millis*1000000)},{"point",alarm::observationMonoPointWire(point(value,millis,second),store)},{"reason",""},{"fence",QJsonValue::Null}};}
    QJsonObject gap()const{return {{"schemaVersion",2},{"streamId",streamId},{"sequence","1"},{"context",ctx()},{"kind","gap"},{"storeSequence","0"},{"monotonicNanos","0"},{"point",QJsonValue::Null},{"reason","captureStarted"},{"fence",QJsonValue::Null}};}
    QJsonObject source(quint64 raw,quint64 store,quint64 millis,bool second=false,QString validity="valid")const{return {{"pointId",pointName(second)},{"bindingId",bindingName(second)},{"channelId",channelId},{"sourceGeneration","5"},{"lastRawSequence",QString::number(raw)},{"lastStoreSequence",QString::number(store)},{"lastMonotonicNanos",QString::number(millis*1000000)},{"validity",validity}};}
    QJsonObject fence(quint64 seq,quint64 store,quint64 millis,quint64 previous,quint64 previousMillis,QJsonArray sources,QString channelState="running")const{return {{"schemaVersion",2},{"streamId",streamId},{"sequence",QString::number(seq)},{"context",ctx()},{"kind","clockFence"},{"storeSequence",QString::number(store)},{"monotonicNanos",QString::number(millis*1000000)},{"point",QJsonValue::Null},{"reason",""},{"fence",QJsonObject{{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds",QString::number(1000+millis/1000)},{"nanos",int(millis%1000*1000000)}}},{"previousSequence",QString::number(previous)},{"previousMonotonicNanos",QString::number(previousMillis*1000000)},{"nodeState","running"},{"sources",sources},{"channels",QJsonArray{QJsonObject{{"channelId",channelId},{"generation","1"},{"state",channelState}}}}}}};}
    bool configure(QVector<alarm::AlarmRule> rules,bool second=false){
        definitions=std::move(rules);twoSources=second;if(!db.open("root",{})){error=db.lastError().text();return false;}QSqlQuery q(db);
        const auto execute=[&](const QString &sql,const QVariantList &values=QVariantList{}){q.prepare(sql);for(const auto &v:values)q.addBindValue(v);if(!q.exec()){error=q.lastError().text();return false;}q.finish();return true;};
        if(!execute("SET time_zone='+00:00'")||!execute("INSERT INTO projects VALUES(?,?,'active',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",{projectId,prefix,revisionId})||!execute("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES(?,?,NULL,1,'published','typed mono fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",{revisionId,projectId}))return false;
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="UTC";
        if(!execute("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,'acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)",{revisionId,channelId,nodeId,QString::fromUtf8(project::encodeIec104ClientSettings(settings))}))return false;
        for(int index=0;index<(twoSources?2:1);++index)if(!execute("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES(?,?,'single_point',?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)",{revisionId,pointName(index),pointName(index),QString::fromUtf8(project::encodeIec104InputBindings({{bindingName(index),channelId,quint32(index+1),1,true}}))}))return false;
        for(const auto &r:definitions){if(!alarm::validateAlarmRule(r)){error="invalid mono rule";return false;}auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();for(const auto key:{"projectId","nodeId","configRevision","ruleId","ruleVersion","pointId","bindingId","channelId"})conditions.remove(key);if(!execute("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES(?,?,?,?,?,?,?,1,1,?)",{revisionId,r.ruleId,nodeId,r.ruleVersion,r.pointId,r.bindingId,r.channelId,QString::fromUtf8(QJsonDocument(conditions).toJson(QJsonDocument::Compact))}))return false;}
        // These disabled accounts make ACK/audit actor references complete in
        // the full-instance capture; no login or authorization is fabricated.
        for(const auto &actor:{QString("operator-1"),QString("mono-operator")}){
            if(!execute("INSERT IGNORE INTO iam_users VALUES(?,?,?, ?,0,1,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",{actor,actor,actor,actor}))return false;
            // Full-instance encrypted capture requires complete supported
            // credentials even for disabled reset-required fixture accounts.
            // This fixed test hash enables no login and grants no role/scope.
            if(!execute("INSERT IGNORE INTO iam_password_credentials VALUES(?,?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",{actor,identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,QByteArray(16,'s'),QByteArray(32,'h'),QString("identity.password.pepper.v1")}))return false;
        }
        return true;
    }
    alarm::AlarmRecoveryAnchorRecord anchor(int index,quint64 next,quint64 store,quint64 millis,const QVector<realtime::PointState> &points)const{
        alarm::AlarmRecoveryAnchorRecord r;auto &a=r.anchor;a.anchorId=prefix+QString("-anchor-%1").arg(index);a.identity={projectId,nodeId,prefix+QString("-instance-%1").arg(index),revisionId,prefix+QString("-point-stream-%1").arg(index)};a.sessionEpoch=index;a.snapshotId=prefix+QString("-snapshot-%1").arg(index);a.pointNextSequence=1;a.chunksSha256=QByteArray(32,char(index));a.eventStreamId=prefix+"-events";a.eventReplayFrom=a.eventNextSequence=1;a.captureId=prefix+"-capture";a.observationBoundaryId=prefix+QString("-boundary-%1").arg(index);a.observationCursor=QJsonObject{{"streamId",streamId},{"context",ctx()},{"nextSequence",QString::number(next)},{"lastStoreSequence",QString::number(store)},{"storeThroughSequence",QString::number(store)},{"monotonicNanos",QString::number(millis*1000000)}};
        auto &snapshot=r.snapshot;snapshot.identity={a.identity.projectId,a.identity.nodeId,a.identity.instanceId,a.identity.configRevision,a.identity.streamId};snapshot.availability=realtime::PartitionAvailability::Current;snapshot.sessionEpoch=index;snapshot.snapshotId=a.snapshotId;snapshot.nextSequence=1;for(const auto &p:points){snapshot.points.insert(p.pointId,p);snapshot.sourceGenerations.insert(p.bindingId,p.sourceGeneration);}for(const auto &rule:definitions)if(!alarm::connectionAlarm(rule)&&rule.kind!=alarm::AlarmConditionKind::CrossPoint)r.rules.append(rule);return r;
    }
    QJsonObject mapping(const alarm::AlarmRecoveryAnchorRecord &r)const{const auto &a=r.anchor;return {{"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBoundary"},{"boundaryId",a.observationBoundaryId},{"anchorId",a.anchorId},{"projectId",projectId},{"nodeId",nodeId},{"instanceId",a.identity.instanceId},{"configRevision",revisionId},{"sessionEpoch",QString::number(a.sessionEpoch)},{"pointStreamId",a.identity.streamId},{"snapshotId",a.snapshotId},{"snapshotChunksSha256",QString::fromLatin1(a.chunksSha256.toHex())},{"cursor",*a.observationCursor}};}
    DbResult<alarm::ObservationMonoBoundary> capture(MySqlRecoveryObservationRepository &raw,MySqlObservationMonoRepository &mono,MySqlAlarmRecoveryAnchorRepository &anchors,const alarm::AlarmRecoveryAnchorRecord &a){
        using Out=DbResult<alarm::ObservationMonoBoundary>;auto captured=mono.capture(a.anchor,a.snapshot);if(!captured)return captured;QVector<alarm::AlarmRuntimeRecord> ordinary;for(const auto &r:captured.value().checkpoint.states)if(!alarm::connectionAlarm(r.rule)&&r.rule.kind!=alarm::AlarmConditionKind::CrossPoint)ordinary.append(r);
        auto appended=anchors.appendWithCheckpoints(a,ordinary,{2000,0});if(!appended)return Out::failure(appended.error());auto bound=raw.appendBoundary(mapping(a));if(!bound)return Out::failure(bound.error());if(!bound.value())return Out::failure({DbErrorCode::Conflict,{},"FIXTURE_BOUNDARY_RAW_BEHIND",false});auto result=mono.monoBoundary(a.anchor.observationBoundaryId);if(!result)return Out::failure(result.error());if(!result.value())return Out::failure({DbErrorCode::InvalidData,{},"FIXTURE_MONO_BOUNDARY_MISSING",false});return Out::success(*result.value());
    }
};
MySqlProbeConfig monoConfig(){MySqlProbeConfig c;c.host="127.0.0.1";c.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));c.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");c.username="root";return c;}
}
class MySqlRecoveryObservationTests:public QObject {
    Q_OBJECT
private slots:void coveredMissingSourcesRoundTripAndInstall();void transactionsOverlapTamperAndRoundTrip();void boundariesAndDurableIsolation();void commitUnknownRequiresFreshConnection();void installationCommitUnknownUsesOriginalReceipt();void concurrentAcknowledgementAndCurrentFence();void monoDelayTailAcknowledgementAndNonemptyCapture();void monoRuleFamiliesAndGaps();void monoRetentionAndFreshCaptureFromCompleteCheckpoint();void monoRawCommitUnknownRequiresFreshConnection();void monoInstallationCommitUnknownUsesOriginalReceipt();
    void retentionGuardSerializesTwoRawNodesAndCalculatedHistory();
    void sustainedRawAppend();
    void storageFrameRoundTripAndLimits();
    void groupTransactionsRollbackAndExactReplay();
    void groupCommitUnknownRequiresFreshConnection();
};
#include "mysql_recovery_append_benchmark.inc"
void MySqlRecoveryObservationTests::storageFrameRoundTripAndLimits()
{
    namespace storage = observation_storage;
    // Frozen frame generated independently with Python zlib. A change to
    // the version-1 dictionary must not strand previously written rows.
    const auto v1=QByteArray::fromHex("89524f0100000116482c60c80320ab460aeb8a51000e01a55a0040328052");
    QCOMPARE(storage::decode(v1),QByteArray("{\"pointId\":\"")+QByteArray(264,'x')+"\"}");
    const auto preset=storage::streamDictionary(u"s",R"({"k":"v"})");
    const auto wrong=storage::streamDictionary(u"t",R"({"k":"v"})");
    const auto v2=QByteArray::fromHex("89524f0200000116482c46781cd3ab468ab88a51000e01a55a0040328052");
    QCOMPARE(storage::decode(v2,preset),storage::decode(v1,preset));
    QVERIFY(storage::decode(v2).isEmpty());
    QVERIFY(storage::decode(v2,wrong).isEmpty());
    const auto sample=R::encode(input(2));
    const auto actual=storage::streamDictionary(u"stream-1",R::encode(context()));
    const auto compact=storage::encode(sample,actual);
    QVERIFY(compact.startsWith(QByteArray::fromHex("89524f02")));
    QVERIFY(compact.size()<storage::encode(sample).size());
    QCOMPARE(storage::decode(compact,actual),sample);
    QVERIFY(storage::decode(compact,preset).isEmpty());
    const auto raw=R::encode(input(42));
    const auto packed=storage::encode(raw);
    QVERIFY(packed.startsWith(QByteArray::fromHex("89524f01")));
    QVERIFY(packed.size()<raw.size());
    QCOMPARE(storage::decode(packed),raw);
    QCOMPARE(storage::decode(raw),raw);
    QCOMPARE(storage::encode("{}"),QByteArray("{}"));
    for (auto size : {0, 4, 8, 9, int(packed.size()-1)})
        QVERIFY(storage::decode(packed.left(size)).isEmpty());
    for (auto offset : {0, 3, 4, 7, 8, 11, int(packed.size()-1)}) {
        auto damaged=packed;
        damaged[offset]=char(damaged.at(offset)^1);
        QVERIFY(storage::decode(damaged).isEmpty());
    }
    QVERIFY(storage::decode(packed+"x").isEmpty());
    QVERIFY(storage::decode(packed+packed).isEmpty());
    const auto exact=QByteArray("{")+QByteArray(R::MaximumRecordBytes-2,' ')+QByteArray("}");
    QCOMPARE(storage::decode(storage::encode(exact)),exact);
    // A group may mix streams of deflate output sizes, a record too large
    // to profit from compression, and a short record that bypasses zlib.
    QByteArray incompressible(256,Qt::Uninitialized);
    for(int i=0;i<incompressible.size();++i)incompressible[i]=char(i);
    incompressible[0]='{';
    for (const auto &dictionary : {QByteArray{}, actual}) {
        storage::GroupEncoder encoder(dictionary);
        for (const auto &bytes : {sample, exact, raw, incompressible, QByteArray("{}"), sample}) {
            const auto stored=encoder.encode(bytes);
            QCOMPARE(stored,storage::encode(bytes,dictionary));
            QCOMPARE(storage::decode(stored,dictionary),bytes);
            if (bytes==incompressible) QCOMPARE(stored,bytes);
        }
    }
    QVERIFY(storage::encode(exact+"x").isEmpty());
    QVERIFY(storage::decode(exact+"x").isEmpty());
    auto falseSize=storage::encode(exact);
    falseSize.replace(4,4,QByteArray::fromHex("00000100"));
    QVERIFY(storage::decode(falseSize).isEmpty());
    falseSize.replace(4,4,QByteArray::fromHex("ffffffff"));
    QVERIFY(storage::decode(falseSize).isEmpty());
}
void MySqlRecoveryObservationTests::transactionsOverlapTamperAndRoundTrip(){
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable recovery-observations MySQL database required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor="recovery-observation-test";options.backupConfirmed=true;
    qInfo()<<"RAW_TRANSACTION_PHASE migrations_begin";
    const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    qInfo()<<"RAW_TRANSACTION_PHASE migrations_complete";
    auto connected=MySqlRecoveryObservationRepository::connect(config,{});QVERIFY(connected);auto repo=connected.takeValue();
    QVERIFY(!repo->read(u"stream-1",std::numeric_limits<quint64>::max(),100));
    const auto missingStart=repo->persist("stream-1",{input(2)});QVERIFY(!missingStart);QCOMPARE(missingStart.error().diagnosticCode,QString("RECOVERY_OBSERVATION_CAPTURE_START_REQUIRED"));QVERIFY(repo->stream(u"stream-1"));QVERIFY(!repo->stream(u"stream-1").value());
    auto receipt=repo->persist("stream-1",{input(1,true),input(2)});QVERIFY(receipt);QCOMPARE(receipt.value().nextSequence,quint64(3));
    const auto original=receipt.value();receipt=repo->persist("stream-1",{input(1,true),input(2)});QVERIFY(receipt);QCOMPARE(receipt.value().checkpointId,original.checkpointId);QCOMPARE(receipt.value().rowVersion,original.rowVersion);
    auto changed=input(2);changed["monotonicNanos"]="201";const auto duplicateMismatch=repo->persist("stream-1",{changed});QVERIFY(!duplicateMismatch);QCOMPARE(duplicateMismatch.error().diagnosticCode,QString("RECOVERY_OBSERVATION_DUPLICATE_MISMATCH"));
    auto regressed=input(3);regressed["monotonicNanos"]="1";const auto monotonicRegression=repo->persist("stream-1",{regressed});QVERIFY(!monotonicRegression);QCOMPARE(monotonicRegression.error().diagnosticCode,QString("RECOVERY_OBSERVATION_MONOTONIC_REGRESSION"));const auto prefixGap=repo->persist("stream-1",{input(4)});QVERIFY(!prefixGap);QCOMPARE(prefixGap.error().diagnosticCode,QString("RECOVERY_OBSERVATION_PREFIX_GAP"));
    receipt=repo->persist("stream-1",{input(2),input(3)});QVERIFY(receipt);QCOMPARE(receipt.value().nextSequence,quint64(4));
    const auto head=repo->stream(u"stream-1");QVERIFY(head&&head.value());QCOMPARE(head.value()->nextSequence,quint64(4));
    const auto bytes=project::RecoveryObservationStreamPackageCodec::encode(*head.value());QVERIFY(!bytes.isEmpty());std::optional<alarm::RecoveryObservationStream> decoded;
    QVERIFY(project::RecoveryObservationStreamPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&decoded));QVERIFY(decoded);QCOMPARE(decoded->context,context());
    QVERIFY(project::RecoveryObservationStreamPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&decoded));QVERIFY(!decoded);
    repo.reset();connected=MySqlRecoveryObservationRepository::connect(config,{});QVERIFY(connected);repo=connected.takeValue();const auto rows=repo->read(u"stream-1",0,100);QVERIFY(rows);QCOMPARE(rows.value(),QJsonArray({input(1,true),input(2),input(3)}));
    for(const auto &v:rows.value()){std::optional<QJsonObject> record;const auto b=project::RecoveryObservationPackageCodec::encode(v.toObject());QVERIFY(!b.isEmpty());QVERIFY(project::RecoveryObservationPackageCodec::decode(b,project::ProjectPackageImportMode::BackupRestore,&record));QVERIFY(record);QCOMPARE(*record,v.toObject());}
    // A late SQL fault must roll back both inserted rows and the stream head.
    QJsonArray largeGroup;for(quint64 n=4;n<1028;++n)largeGroup.append(input(n));
    qInfo()<<"RAW_TRANSACTION_PHASE fault_triggers_begin";
    const auto connectionName=QStringLiteral("recovery-observation-test-fixture");{
        auto db=QSqlDatabase::addDatabase("QMYSQL",connectionName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);QVERIFY(db.open("root",{}));QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TRIGGER reject_observation_member BEFORE INSERT ON recovery_observation_inputs FOR EACH ROW SET NEW.payload_bytes=IF(NEW.sequence=515,NULL,NEW.payload_bytes)"));
        QVERIFY(!repo->persist("stream-1",largeGroup));QCOMPARE(repo->read(u"stream-1",0,100).value().size(),3);QCOMPARE(repo->stream(u"stream-1").value()->nextSequence,quint64(4));
        QVERIFY(q.exec("DROP TRIGGER reject_observation_member"));
        qInfo()<<"RAW_TRANSACTION_PHASE member_fault_verified";
        QVERIFY(q.exec("CREATE TRIGGER reject_observation_head BEFORE UPDATE ON recovery_observation_streams FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated test rejection'"));
        QVERIFY(!repo->persist("stream-1",largeGroup));QCOMPARE(repo->read(u"stream-1",0,100).value().size(),3);QCOMPARE(repo->stream(u"stream-1").value()->nextSequence,quint64(4));
        QVERIFY(q.exec("DROP TRIGGER reject_observation_head"));db.close();}
    QSqlDatabase::removeDatabase(connectionName);
    const auto largeReceipt=repo->persist("stream-1",largeGroup);QVERIFY(largeReceipt);QCOMPARE(largeReceipt.value().nextSequence,quint64(1028));
    const auto duplicatePrefix=repo->persist("stream-1",{input(4),input(5)});QVERIFY(duplicatePrefix);
    QCOMPARE(duplicatePrefix.value().nextSequence,quint64(6));QCOMPARE(duplicatePrefix.value().checkpointId,largeReceipt.value().checkpointId);
    auto excessive=largeGroup;excessive.append(input(1028));QVERIFY(!repo->persist("stream-1",excessive));
    QCOMPARE(repo->stream(u"stream-1").value()->nextSequence,quint64(1028));

    // Compact array accounting includes escaped text, UTF-8, brackets and
    // commas. The single-batch entry must still enforce its own byte budget.
    const QString text=QStringLiteral("测点\n\"\\");
    const auto textRow=[&](quint64 n,qsizetype padding){
        auto record=input(n);
        auto point=record["point"].toObject();
        point["value"]=QJsonObject{{"kind","text"},{"value",text+QString(padding,QChar('x'))}};
        record["point"]=point;
        return record;
    };
    QJsonArray exact;
    for(quint64 n=1028;n<1284;++n)exact.append(textRow(n,0));
    const auto padding=R::MaximumBatchBytes-QJsonDocument(exact).toJson(QJsonDocument::Compact).size();
    QVERIFY(padding>0 && padding/exact.size()+text.size()+2<4096);
    for(qsizetype i=0;i<exact.size();++i)
        exact[i]=textRow(1028+quint64(i),padding/exact.size()+(i<padding%exact.size()));
    QCOMPARE(QJsonDocument(exact).toJson(QJsonDocument::Compact).size(),R::MaximumBatchBytes);
    auto over=exact;
    over[0]=textRow(1028,padding/exact.size()+(padding%exact.size()!=0)+1);
    QCOMPARE(QJsonDocument(over).toJson(QJsonDocument::Compact).size(),R::MaximumBatchBytes+1);
    const auto tooLarge=repo->persist("stream-1",over);
    QVERIFY(!tooLarge);QCOMPARE(tooLarge.error().diagnosticCode,QString("RECOVERY_OBSERVATION_BATCH_INVALID"));
    const auto fits=repo->persist("stream-1",exact);
    QVERIFY(fits);QCOMPARE(fits.value().nextSequence,quint64(1284));
    const auto retry=repo->persist("stream-1",exact);
    QVERIFY(retry);QCOMPARE(retry.value().checkpointId,fits.value().checkpointId);
    qInfo()<<"RAW_TRANSACTION_PHASE complete";
}
void MySqlRecoveryObservationTests::groupTransactionsRollbackAndExactReplay(){
    auto c=monoConfig();if(!c.databaseName.startsWith("powercommscada_recovery_observations_")||!c.databaseName.endsWith("_groups")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Separate disposable four-frame group database required");
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=c;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor="raw-four-frame-group";options.backupConfirmed=true;
    const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    const auto existingConnections=QSqlDatabase::connectionNames();
    auto connected=MySqlRecoveryObservationRepository::connect(c,{});QVERIFY(connected);auto repo=connected.takeValue();
    const QString stream="four-frame-stream";const auto records=groupRecords(stream,1,4096);const auto group=validatedGroup(records);QVERIFY(group);
    QCOMPARE(group->frameCount(),qsizetype(4));QCOMPARE(group->recordCount(),qsizetype(4096));
    QVERIFY(!repo->persist(stream,records));QVERIFY(repo->stream(stream));QVERIFY(!repo->stream(stream).value());
    // This is structurally valid wire data, but the fourth frame regresses the
    // source order. No prefix from the first three frames may be installed.
    auto invalidRows=records;auto invalid=invalidRows[3500].toObject();invalid["storeSequence"]="2";invalidRows[3500]=invalid;
    const auto invalidGroup=validatedGroup(invalidRows);QVERIFY(invalidGroup);const auto rejected=repo->persistGroup(*invalidGroup);
    QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QString("RECOVERY_OBSERVATION_STORE_ORDER_MISMATCH"));
    QVERIFY(!repo->stream(stream).value());QVERIFY(repo->read(stream,0,100).value().isEmpty());
    const QString name="four-frame-group-faults";{
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(c.host);db.setPort(c.port);db.setDatabaseName(c.databaseName);QVERIFY(db.open("root",{}));QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TRIGGER reject_group_member BEFORE INSERT ON recovery_observation_inputs FOR EACH ROW SET NEW.payload_bytes=IF(NEW.sequence=3501,NULL,NEW.payload_bytes)"));
        QVERIFY(!repo->persistGroup(*group));QVERIFY(!repo->stream(stream).value());QVERIFY(repo->read(stream,0,100).value().isEmpty());
        QVERIFY(q.exec("DROP TRIGGER reject_group_member"));
        QVERIFY(q.exec("CREATE TRIGGER reject_group_head BEFORE UPDATE ON recovery_observation_streams FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated four-frame rejection'"));
        QVERIFY(!repo->persistGroup(*group));QVERIFY(!repo->stream(stream).value());QVERIFY(repo->read(stream,0,100).value().isEmpty());
        QVERIFY(q.exec("DROP TRIGGER reject_group_head"));db.close();
    }QSqlDatabase::removeDatabase(name);
    const auto committed=repo->persistGroup(*group);QVERIFY2(committed,committed?"":qPrintable(committed.error().diagnosticCode));QCOMPARE(committed.value().nextSequence,quint64(4097));
    const auto replayed=repo->persistGroup(*group);QVERIFY(replayed);QCOMPARE(replayed.value().checkpointId,committed.value().checkpointId);QCOMPARE(replayed.value().rowVersion,committed.value().rowVersion);
    auto changedRows=records;auto changed=changedRows[3500].toObject();auto point=changed["point"].toObject();point["value"]=QJsonObject{{"kind","int64"},{"value","-9223372036854775807"}};changed["point"]=point;changedRows[3500]=changed;
    const auto changedGroup=validatedGroup(changedRows);QVERIFY(changedGroup);const auto mismatched=repo->persistGroup(*changedGroup);QVERIFY(!mismatched);QCOMPARE(mismatched.error().diagnosticCode,QString("RECOVERY_OBSERVATION_DUPLICATE_MISMATCH"));
    QCOMPARE(repo->stream(stream).value()->nextSequence,quint64(4097));
    // A short final page of a partially replayed prefix must verify every
    // sequence and both stored fields before it can append the fresh suffix.
    const auto partial=validatedGroup(groupRecords(stream,4079,36));QVERIFY(partial);
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);
        db.setHostName(c.host);db.setPort(c.port);db.setDatabaseName(c.databaseName);
        QVERIFY(db.open("root",{}));QSqlQuery q(db);
        const auto plain=R::encode(records[4093].toObject());
        auto packed=observation_storage::encode(plain);
        QVERIFY(packed.size()<plain.size());
        packed.chop(1);
        const auto replace=[&](const QByteArray &bytes) {
            if(!q.prepare("UPDATE recovery_observation_inputs SET record_bytes=?,payload_bytes=? "
                          "WHERE stream_id='four-frame-stream' AND sequence=4094"))return false;
            q.addBindValue(bytes);q.addBindValue(bytes.size());
            return q.exec();
        };
        QVERIFY(replace(packed));
        QVERIFY(!repo->read(stream,4093,1));
        QVERIFY(!repo->persistGroup(*partial));
        QCOMPARE(repo->stream(stream).value()->nextSequence,quint64(4097));
        QVERIFY(replace(plain)); // retain a legacy row in the next prefix replay
        QVERIFY(q.exec("UPDATE recovery_observation_inputs SET record_sha256=REPEAT('0',64) "
                       "WHERE stream_id='four-frame-stream' AND sequence=4095"));
        QCOMPARE(q.numRowsAffected(),1);
        const auto digestMismatch=repo->persistGroup(*partial);
        QVERIFY(!digestMismatch);QCOMPARE(digestMismatch.error().diagnosticCode,QString("RECOVERY_OBSERVATION_DUPLICATE_MISMATCH"));
        QVERIFY(q.prepare("UPDATE recovery_observation_inputs SET record_sha256=?,sequence=5000 "
                          "WHERE stream_id='four-frame-stream' AND sequence=4095"));
        q.addBindValue(R::digest(records.at(4094).toObject()));
        QVERIFY(q.exec());
        QCOMPARE(q.numRowsAffected(),1);
        const auto missing=repo->persistGroup(*partial);
        QVERIFY(!missing);QCOMPARE(missing.error().diagnosticCode,QString("RECOVERY_OBSERVATION_DUPLICATE_MISSING"));
        QVERIFY(q.exec("UPDATE recovery_observation_inputs SET sequence=4095 "
                       "WHERE stream_id='four-frame-stream' AND sequence=5000"));
        QCOMPARE(q.numRowsAffected(),1);db.close();
    }
    QSqlDatabase::removeDatabase(name);
    QCOMPARE(repo->stream(stream).value()->checkpointId,committed.value().checkpointId);
    QVERIFY(repo->read(stream,4096,100).value().isEmpty());
    const auto overlap=validatedGroup(groupRecords(stream,2049,4096));QVERIFY(overlap);const auto advanced=repo->persistGroup(*overlap);QVERIFY(advanced);QCOMPARE(advanced.value().nextSequence,quint64(6145));
    // A retry returns its own frame tail while keeping the newer durable head.
    const auto prefix=repo->persistGroup(*group);QVERIFY(prefix);QCOMPARE(prefix.value().nextSequence,quint64(4097));QCOMPARE(prefix.value().checkpointId,advanced.value().checkpointId);QCOMPARE(prefix.value().rowVersion,advanced.value().rowVersion);
    QCOMPARE(repo->stream(stream).value()->nextSequence,quint64(6145));
    QJsonArray actual;for(quint64 after=0;after<6144;){const auto page=repo->read(stream,after,100);QVERIFY(page);QVERIFY(!page.value().isEmpty());for(const auto &row:page.value())actual.append(row);after=page.value().last().toObject()["sequence"].toString().toULongLong();}
    QCOMPARE(actual,groupRecords(stream,1,6144));

    // This retry spans a verified prefix of 44 records, two full INSERTs
    // and 14 final records. A late SQL failure must roll back both pages
    // without modifying the existing head or exposing a partial receipt.
    const auto tail=validatedGroup(groupRecords(stream,6101,1082));
    QVERIFY(tail);
    auto names=QSqlDatabase::connectionNames();
    for(const auto &old:existingConnections)names.removeAll(old);
    QCOMPARE(names.size(),1);
    auto writer=QSqlDatabase::database(names.first(),false);
    QVERIFY(writer.isOpen());
    QCOMPARE(writer.databaseName(),c.databaseName);
    QSqlQuery inspect(writer);
    QVERIFY(inspect.exec("CREATE TRIGGER reject_insert_tail BEFORE INSERT ON recovery_observation_inputs "
                         "FOR EACH ROW BEGIN IF NEW.sequence=7182 THEN SIGNAL SQLSTATE '45000' "
                         "SET MESSAGE_TEXT='isolated last insert rejection'; END IF; END"));
    const auto lateFailure=repo->persistGroup(*tail);
    QVERIFY(inspect.exec("DROP TRIGGER reject_insert_tail"));
    QVERIFY(!lateFailure);
    QVERIFY(lateFailure.error().diagnosticCode.startsWith("RECOVERY_OBSERVATION_INPUT_INSERT"));
    const auto unchanged=repo->stream(stream);
    QVERIFY(unchanged&&unchanged.value());
    QCOMPARE(unchanged.value()->nextSequence,quint64(6145));
    QCOMPARE(unchanged.value()->rowVersion,advanced.value().rowVersion);
    QCOMPARE(unchanged.value()->checkpointId,advanced.value().checkpointId);
    QVERIFY(repo->read(stream,6144,100).value().isEmpty());

    // The SQL round trips are bounded independently of the one transaction.
    const auto counters=[&]{
        QHash<QString,quint64> values;
        if(inspect.exec("SHOW SESSION STATUS WHERE Variable_name IN ('Com_insert','Com_commit')"))
            while(inspect.next())values.insert(inspect.value(0).toString(),inspect.value(1).toULongLong());
        inspect.finish();
        return values;
    };
    const auto before=counters();
    QCOMPARE(before.size(),2);
    const auto retried=repo->persistGroup(*tail);
    QVERIFY2(retried,retried?"":qPrintable(retried.error().diagnosticCode));
    QCOMPARE(retried.value().rowVersion,advanced.value().rowVersion+1);
    QCOMPARE(retried.value().nextSequence,quint64(7183));
    const auto afterRetry=counters();
    QCOMPARE(afterRetry.size(),2);
    QCOMPARE(afterRetry.value("Com_insert")-before.value("Com_insert"),quint64(3));
    QCOMPARE(afterRetry.value("Com_commit")-before.value("Com_commit"),quint64(1));
    const auto repeated=repo->persistGroup(*tail);
    QVERIFY(repeated);
    QCOMPARE(repeated.value().checkpointId,retried.value().checkpointId);
    QCOMPARE(counters().value("Com_insert"),afterRetry.value("Com_insert"));
    QCOMPARE(repo->read(stream,7168,100).value(),groupRecords(stream,7169,14));

    // Session-wide Com_stmt_prepare also counts automatic reprepares and
    // unrelated statements. Track the actual retained INSERT on this writer.
    struct Statement {
        quint64 id=0, executions=0, prepares=0, reprepares=0;
    };
    const auto inspectPage=[&]() -> Statement {
        if(!inspect.exec("SELECT p.STATEMENT_ID,p.COUNT_EXECUTE "
                         "FROM performance_schema.prepared_statements_instances p "
                         "JOIN performance_schema.threads t ON t.THREAD_ID=p.OWNER_THREAD_ID "
                         "WHERE t.PROCESSLIST_ID=CONNECTION_ID() "
                         "AND p.SQL_TEXT LIKE 'INSERT INTO recovery_observation_inputs(%'")
            || !inspect.next())return {};
        Statement page{inspect.value(0).toULongLong(),inspect.value(1).toULongLong()};
        if(inspect.next())return {}; // at most one retained INSERT
        inspect.finish();
        if(!inspect.exec("SHOW SESSION STATUS WHERE Variable_name IN ('Com_stmt_prepare','Com_stmt_reprepare')"))
            return {};
        while(inspect.next()){
            if(inspect.value(0).toString()=="Com_stmt_prepare")page.prepares=inspect.value(1).toULongLong();
            else page.reprepares=inspect.value(1).toULongLong();
        }
        inspect.finish();
        return page;
    };
    const auto beforeFull=inspectPage();
    QVERIFY(beforeFull.id);
    QCOMPARE(beforeFull.executions,quint64(2)); // retried two full pages, then a short tail and replay
    QVERIFY(repo->persist(stream,groupRecords(stream,7183,512)));
    const auto afterFull=inspectPage();
    QCOMPARE(afterFull.id,beforeFull.id);
    QCOMPARE(afterFull.executions,beforeFull.executions+1);
    QVERIFY(repo->persist(stream,groupRecords(stream,7695,511)));
    const auto afterTail=inspectPage();
    QCOMPARE(afterTail.id,beforeFull.id);
    QCOMPARE(afterTail.executions,afterFull.executions);
    qInfo()<<"RECOVERY_INSERT_REUSE"<<"full_prepares"<<afterFull.prepares-beforeFull.prepares
           <<"full_reprepares"<<afterFull.reprepares-beforeFull.reprepares
           <<"tail_prepares"<<afterTail.prepares-afterFull.prepares
           <<"tail_reprepares"<<afterTail.reprepares-afterFull.reprepares;
    QVERIFY(repo->persist(stream,groupRecords(stream,8206,512)));
    const auto secondFull=inspectPage();
    QCOMPARE(secondFull.id,beforeFull.id);
    QCOMPARE(secondFull.executions,afterFull.executions+1);
    QCOMPARE(repo->read(stream,8205,8).value(),groupRecords(stream,8206,8));

    // A different stream on this worker must bind every slot again.
    const QString other="other-full-page-stream";
    QVERIFY(repo->persist(other,groupRecords(other,1,512)));
    const auto otherPage=inspectPage();
    QCOMPARE(otherPage.id,beforeFull.id);
    QCOMPARE(otherPage.executions,secondFull.executions+1);
    QCOMPARE(repo->read(other,504,8).value(),groupRecords(other,505,8));
    QCOMPARE(repo->read(stream,8709,8).value(),groupRecords(stream,8710,8));
}
void MySqlRecoveryObservationTests::groupCommitUnknownRequiresFreshConnection(){
    auto direct=monoConfig();const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT");
    if(!direct.databaseName.startsWith("powercommscada_recovery_observations_")||!direct.databaseName.endsWith("_groups")||!proxy)QSKIP("Separate disposable four-frame COMMIT fault proxy required");
    const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE")=="after_commit";
    const QString stream=committed?"group-fault-after":"group-fault-before";const auto records=groupRecords(stream,1,4096);const auto group=validatedGroup(records);QVERIFY(group);QCOMPARE(group->frameCount(),qsizetype(4));
    auto proxied=direct;proxied.port=quint16(proxy);auto connection=MySqlRecoveryObservationRepository::connect(proxied,{});QVERIFY(connection);auto repo=connection.takeValue();
    const auto result=repo->persistGroup(*group);QVERIFY(!result);QCOMPARE(result.error().code,DbErrorCode::CommitResultUnknown);
    QVERIFY(!repo->stream(stream));QVERIFY(!repo->read(stream,0,100));QVERIFY(!repo->persistGroup(*group));
    auto fresh=MySqlRecoveryObservationRepository::connect(direct,{});QVERIFY(fresh);const auto before=fresh.value()->stream(stream);QVERIFY(before);QCOMPARE(bool(before.value()),committed);
    if(before.value())QCOMPARE(before.value()->nextSequence,quint64(4097));else QVERIFY(fresh.value()->read(stream,0,100).value().isEmpty());
    const auto retry=fresh.value()->persistGroup(*group);QVERIFY2(retry,retry?"":qPrintable(retry.error().diagnosticCode));QCOMPARE(retry.value().nextSequence,quint64(4097));
    if(before.value()){QCOMPARE(retry.value().checkpointId,before.value()->checkpointId);QCOMPARE(retry.value().rowVersion,before.value()->rowVersion);}
    const auto again=fresh.value()->persistGroup(*group);QVERIFY(again);QCOMPARE(again.value().checkpointId,retry.value().checkpointId);QCOMPARE(again.value().rowVersion,retry.value().rowVersion);
    QJsonArray actual;for(quint64 after=0;after<4096;){const auto page=fresh.value()->read(stream,after,100);QVERIFY(page);QVERIFY(!page.value().isEmpty());for(const auto &row:page.value())actual.append(row);after=page.value().last().toObject()["sequence"].toString().toULongLong();}QCOMPARE(actual,records);
}
void MySqlRecoveryObservationTests::retentionGuardSerializesTwoRawNodesAndCalculatedHistory(){
    auto c=monoConfig();if(!c.databaseName.startsWith("powercommscada_recovery_observations_")||!c.databaseName.endsWith("_guard")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Explicit separate disposable guard-regression database required");
    c.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=10;MYSQL_OPT_WRITE_TIMEOUT=5;MYSQL_OPT_RECONNECT=FALSE";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=c;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor="retention-guard-regression";options.backupConfirmed=true;
    const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    // This database is created only for this final runner phase. Its calculated
    // history fixture never enters another test's full-instance source catalog.
    MonoSqlFixture fixture(c,"guard-writers");QVERIFY2(fixture.configure({},true),qPrintable(fixture.error));
    const QString secondNode=fixture.nodeId+"2",secondChannel=fixture.channelId+"2",secondStream=fixture.streamId+"2",resultPoint="guard-calculated-result";
    QSqlQuery sql(fixture.db);project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="UTC";
    sql.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,?,?,'acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");sql.addBindValue(fixture.revisionId);sql.addBindValue(secondChannel);sql.addBindValue(secondNode);sql.addBindValue(QString::fromUtf8(project::encodeIec104ClientSettings(settings)));QVERIFY(sql.exec());sql.finish();
    sql.prepare("UPDATE logical_points SET point_type='analog',iec104_inputs=? WHERE revision_id=? AND point_id=?");sql.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{fixture.bindingName(true),secondChannel,2,13,true}})));sql.addBindValue(fixture.revisionId);sql.addBindValue(fixture.pointName(true));QVERIFY(sql.exec());QCOMPARE(sql.numRowsAffected(),qint64(1));sql.finish();
    sql.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES(?,?,'analog','guard calculated result','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");sql.addBindValue(fixture.revisionId);sql.addBindValue(resultPoint);sql.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({})));QVERIFY(sql.exec());sql.finish();
    const auto rawRows=[&](int node,int index){
        const quint64 sequence=quint64(2+index*2),store=quint64(index+1),millis=quint64((index+1)*100),previous=index?sequence-1:0,previousMillis=quint64(index*100);
        auto observation=fixture.observation(sequence,store,millis,bool(index%2),node==1);auto source=fixture.source(sequence,store,millis,node==1);
        if(node==1){auto point=observation["point"].toObject();point["channelId"]=secondChannel;point["value"]=QJsonObject{{"kind","float64"},{"value",20.0+index}};observation["point"]=point;source["channelId"]=secondChannel;}
        auto fence=fixture.fence(sequence+1,store,millis,previous,previousMillis,{source});
        if(node==1){auto proof=fence["fence"].toObject();proof["channels"]=QJsonArray{QJsonObject{{"channelId",secondChannel},{"generation","1"},{"state","running"}}};fence["fence"]=proof;}
        QJsonArray rows{observation,fence};if(node==1)for(qsizetype i=0;i<rows.size();++i){auto r=rows[i].toObject();auto ctx=fixture.ctx();ctx["nodeId"]=secondNode;ctx["captureId"]="guard-second-capture";ctx["monotonicEpoch"]="guard-second-epoch";r["context"]=ctx;r["streamId"]=secondStream;rows[i]=r;}return rows;
    };
    using GuardMode=history_retention::GuardMode;
    QVERIFY(fixture.db.transaction());
    const auto missing=history_retention::lockExistingGuard(fixture.db,GuardMode::SharedAppend);
    QVERIFY(fixture.db.rollback());QVERIFY(!missing);
    QCOMPARE(missing.error().diagnosticCode,QString("HISTORY_RETENTION_GUARD_MISSING"));

    // Two independently authenticated sessions race on both a new database
    // and a new stream. The guard bootstrap must finish before BEGIN.
    const auto concurrentAppend=[&](const QJsonArray &rows,quint64 nextSequence,quint64 version){
        QSemaphore ready,start;
        const auto writer=[&]{
            using Result=DbResult<alarm::RecoveryObservationReceipt>;
            auto repository=MySqlRecoveryObservationRepository::connect(c,{});
            ready.release();start.acquire();
            if(!repository)return Result::failure(repository.error());
            return repository.value()->persist(fixture.streamId,rows);
        };
        auto left=std::async(std::launch::async,writer),right=std::async(std::launch::async,writer);
        const bool bothReady=ready.tryAcquire(2,10000);start.release(2);
        const auto a=left.get(),b=right.get();
        QVERIFY(bothReady);QVERIFY2(a,a?"":qPrintable(a.error().diagnosticCode));QVERIFY2(b,b?"":qPrintable(b.error().diagnosticCode));
        QCOMPARE(a.value().nextSequence,nextSequence);QCOMPARE(b.value().nextSequence,nextSequence);
        QCOMPARE(a.value().rowVersion,version);QCOMPARE(b.value().rowVersion,version);
        QCOMPARE(a.value().checkpointId,b.value().checkpointId);
    };
    concurrentAppend({fixture.gap()},2,2);
    auto raw=MySqlRecoveryObservationRepository::connect(c,{});QVERIFY(raw);
    auto secondStart=fixture.gap();secondStart["context"]=rawRows(1,0).first().toObject()["context"];secondStart["streamId"]=secondStream;QVERIFY(raw.value()->persist(secondStream,{secondStart}));
    const QString selectGuard="SELECT row_version,record_bytes FROM history_retention_heads WHERE project_id='instance-retention-guard' AND point_id='retention-guard' AND kind='guard'";
    QVERIFY(sql.exec(selectGuard));QVERIFY(sql.next());const auto originalVersion=sql.value(0).toULongLong();const auto originalBytes=sql.value(1).toByteArray();sql.finish();

    // Bootstrap never repairs a damaged guard. Warm sessions must validate
    // again on each append, even after successfully starting a stream.
    QVERIFY(sql.exec("UPDATE history_retention_heads SET row_version=row_version+1 WHERE kind='guard'"));
    const auto corrupt=raw.value()->persist(fixture.streamId,rawRows(0,0));QVERIFY(!corrupt);
    QCOMPARE(corrupt.error().diagnosticCode,QString("HISTORY_RETENTION_GUARD_INVALID"));
    QVERIFY(sql.exec("UPDATE history_retention_heads SET row_version=row_version-1 WHERE kind='guard'"));
    const auto unchanged=raw.value()->stream(fixture.streamId);QVERIFY(unchanged&&unchanged.value());
    QCOMPARE(unchanged.value()->nextSequence,quint64(2));

    // Reproduce the former algorithm deterministically: both INSERT IGNORE
    // statements finish while holding S, before either requests its X upgrade.
    QSemaphore sharedLocks,upgrade;
    const auto oldUpgrade=[&](QString name){MonoSqlFixture connection(c,name);connection.db.setConnectOptions(c.connectOptions);if(!connection.db.open("root",{}))return quint32(1);QSqlQuery q(connection.db);if(!q.exec("SET innodb_lock_wait_timeout=3")||!connection.db.transaction())return quint32(2);
        q.prepare("INSERT IGNORE INTO history_retention_heads(project_id,point_id,kind,row_version,record_bytes) VALUES ('instance-retention-guard','retention-guard','guard',1,?)");q.addBindValue(originalBytes);if(!q.exec()){connection.db.rollback();return quint32(3);}q.finish();sharedLocks.release();if(!upgrade.tryAcquire(1,10000)){connection.db.rollback();return quint32(4);}
        const bool acquired=q.exec(selectGuard+" FOR UPDATE");bool numeric=false;const auto native=acquired?0:q.lastError().nativeErrorCode().toUInt(&numeric);q.finish();connection.db.rollback();return acquired?quint32(0):(numeric?native:quint32(5));};
    auto oldLeft=std::async(std::launch::async,oldUpgrade,"guard-old-left"),oldRight=std::async(std::launch::async,oldUpgrade,"guard-old-right");const bool bothShared=sharedLocks.tryAcquire(2,10000);upgrade.release(2);const auto leftNative=oldLeft.get(),rightNative=oldRight.get();QVERIFY(bothShared);QVERIFY((leftNative==1213&&rightNative==0)||(rightNative==1213&&leftNative==0));qInfo()<<"OLD_GUARD_UPGRADE_NATIVE"<<leftNative<<rightNative;

    // Native diagnostics must survive the helper boundary, without SQL text.
    QVERIFY(fixture.db.transaction());QVERIFY(sql.exec(selectGuard+" FOR UPDATE"));QVERIFY(sql.next());sql.finish();
    const auto blockedGuard=[&](GuardMode mode){
        MonoSqlFixture connection(c,"guard-timeout");connection.db.setConnectOptions(c.connectOptions);
        if(!connection.db.open("root",{}))return QString("TEST_CONNECTION_FAILED");
        QSqlQuery q(connection.db);
        if(!q.exec("SET innodb_lock_wait_timeout=1")||!connection.db.transaction())return QString("TEST_BEGIN_FAILED");
        const auto result=mode==GuardMode::Exclusive?history_retention::lockGuard(connection.db)
            :history_retention::lockExistingGuard(connection.db,mode);
        connection.db.rollback();
        return result?QString("TEST_UNEXPECTED_SUCCESS"):result.error().diagnosticCode;
    };
    const auto timeoutCode=std::async(std::launch::async,blockedGuard,GuardMode::Exclusive).get();
    const auto appendTimeout=std::async(std::launch::async,blockedGuard,GuardMode::SharedAppend).get();
    QVERIFY(fixture.db.rollback());QCOMPARE(timeoutCode,QString("HISTORY_RETENTION_GUARD_INSERT_MYSQL_1205"));
    QCOMPARE(appendTimeout,QString("HISTORY_RETENTION_GUARD_LOCK_MYSQL_1205"));
    qInfo()<<"GUARD_NATIVE_DIAGNOSTIC"<<timeoutCode<<appendTimeout;

    // Keep a shared guard for all 64 rounds. Cleanup must wait, while both
    // raw sessions and the history writer can acquire their own shared locks.
    QVERIFY(fixture.db.transaction());QVERIFY(history_retention::lockExistingGuard(fixture.db,GuardMode::SharedAppend));
    QCOMPARE(std::async(std::launch::async,blockedGuard,GuardMode::Exclusive).get(),timeoutCode);

    constexpr int Rounds=64;QSemaphore writerReady,writerDone;QSemaphore writerStart[3];
    const auto rawWriter=[&](int node){auto repository=MySqlRecoveryObservationRepository::connect(c,{});QString failure=repository?QString{}:repository.error().diagnosticCode;const auto stream=node?secondStream:fixture.streamId;for(int index=0;index<Rounds;++index){writerReady.release();if(!writerStart[node].tryAcquire(1,15000)){failure="TEST_WRITER_START_TIMEOUT";break;}if(failure.isEmpty()){const auto rows=rawRows(node,index);const auto result=repository.value()->persist(stream,rows);if(!result)failure=result.error().diagnosticCode;else{const auto duplicate=repository.value()->persist(stream,rows);if(!duplicate)failure=duplicate.error().diagnosticCode;else if(duplicate.value().checkpointId!=result.value().checkpointId||duplicate.value().rowVersion!=result.value().rowVersion)failure="TEST_DUPLICATE_CHANGED_RECEIPT";}}writerDone.release();}return failure;};
    const auto historyWriter=[&]{auto repository=MySqlHistorySampleRepository::connect(c,{});QString failure=repository?QString{}:repository.error().diagnosticCode;for(int index=0;index<Rounds;++index){writerReady.release();if(!writerStart[2].tryAcquire(1,15000)){failure="TEST_HISTORY_START_TIMEOUT";break;}if(failure.isEmpty()){QJsonObject calculated{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",fixture.projectId},{"configRevision",fixture.revisionId},{"pointId",resultPoint},{"definitionSha256",QString(64,'a')},{"executionId","guard-calculation-execution"},{"sequence",QString::number(index+1)},{"availability","current"},{"value",QJsonObject{{"kind","float64"},{"value",10.0+index/2.0}}},{"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(1700000000+index)},{"nanos",0}}},{"dependencies",QJsonArray{fixture.pointId,fixture.pointName(true)}},{"evidence",QJsonArray{}},{"errorCode",""}};history::HistorySample sample;if(!history::HistorySampleCodec::fromCalculated(calculated,&sample))failure="TEST_CALCULATED_SAMPLE_INVALID";else{const auto result=repository.value()->appendBatch({sample});if(!result)failure=result.error().diagnosticCode;else{const auto duplicate=repository.value()->appendBatch({sample});if(!duplicate)failure=duplicate.error().diagnosticCode;}}}writerDone.release();}return failure;};
    auto first=std::async(std::launch::async,rawWriter,0),second=std::async(std::launch::async,rawWriter,1),history=std::async(std::launch::async,historyWriter);bool synchronized=true;
    for(int round=0;round<Rounds;++round){if(!writerReady.tryAcquire(3,15000)){synchronized=false;for(auto &start:writerStart)start.release(Rounds);break;}for(auto &start:writerStart)start.release();if(!writerDone.tryAcquire(3,15000)){synchronized=false;for(auto &start:writerStart)start.release(Rounds);break;}}
    const auto firstError=first.get(),secondError=second.get(),historyError=history.get();QVERIFY(synchronized);QVERIFY2(firstError.isEmpty(),qPrintable(firstError));QVERIFY2(secondError.isEmpty(),qPrintable(secondError));QVERIFY2(historyError.isEmpty(),qPrintable(historyError));
    QVERIFY(fixture.db.rollback());
    for(int node=0;node<2;++node){const auto stream=node?secondStream:fixture.streamId;const auto head=raw.value()->stream(stream);QVERIFY(head&&head.value());QCOMPARE(head.value()->nextSequence,quint64(2+Rounds*2));QCOMPARE(head.value()->lastFenceSequence,quint64(1+Rounds*2));QCOMPARE(head.value()->rowVersion,quint64(Rounds+2));QJsonArray expected{node?secondStart:fixture.gap()},actual;for(int index=0;index<Rounds;++index)for(const auto &record:rawRows(node,index))expected.append(record);quint64 after=0;while(actual.size()<expected.size()){const auto page=raw.value()->read(stream,after,100);QVERIFY(page);QVERIFY(!page.value().isEmpty());for(const auto &record:page.value())actual.append(record);after=page.value().last().toObject()["sequence"].toString().toULongLong();}QCOMPARE(actual,expected);}
    auto storedHistory=MySqlHistorySampleRepository::connect(c,{});QVERIFY(storedHistory);const auto samples=storedHistory.value()->query(fixture.projectId,resultPoint,{1699999999,0},{1700000100,0},1000);QVERIFY(samples);QCOMPARE(samples.value().size(),Rounds);for(int index=0;index<Rounds;++index){QVERIFY(samples.value()[index].calculated);QCOMPARE(samples.value()[index].sequence,quint64(index+1));}
    // On an established stream the stream head serializes the two identical
    // appends into one durable advancement.
    concurrentAppend(rawRows(0,Rounds),quint64(4+2*Rounds),quint64(Rounds+3));

    // Two workers may see the same absent sample. One primary-key insert
    // wins and both may confirm only after comparing the exact stored bytes.
    auto next=*samples.value().last().calculated;next["sequence"]=QString::number(Rounds+1);
    history::HistorySample candidate;QVERIFY(history::HistorySampleCodec::fromCalculated(next,&candidate));
    QSemaphore historyReady,historyStart;
    const auto sameHistory=[&]{
        auto repo=MySqlHistorySampleRepository::connect(c,{});
        historyReady.release();historyStart.acquire();
        if(!repo)return DbResult<void>::failure(repo.error());
        return repo.value()->appendBatch({candidate});
    };
    auto left=std::async(std::launch::async,sameHistory),right=std::async(std::launch::async,sameHistory);
    const bool ready=historyReady.tryAcquire(2,10000);historyStart.release(2);
    const auto leftResult=left.get(),rightResult=right.get();
    QVERIFY(ready);QVERIFY2(leftResult,leftResult?"":qPrintable(leftResult.error().diagnosticCode));
    QVERIFY2(rightResult,rightResult?"":qPrintable(rightResult.error().diagnosticCode));
    next["definitionSha256"]=QString(64,'b');
    history::HistorySample conflict;QVERIFY(history::HistorySampleCodec::fromCalculated(next,&conflict));
    const auto mismatch=storedHistory.value()->appendBatch({conflict});
    QVERIFY(!mismatch);QCOMPARE(mismatch.error().diagnosticCode,QString("HISTORY_SAMPLE_CONFLICT"));
    QVERIFY(!mismatch.error().retryable);
    const auto afterRace=storedHistory.value()->query(fixture.projectId,resultPoint,{1699999999,0},{1700000100,0},1000);
    QVERIFY(afterRace);QCOMPARE(afterRace.value().size(),Rounds+1);

    // The session counter survives rollback. Two insert races exhaust one
    // internal retry. The next call must see the simulated idle disconnect.
    next["sequence"]=QString::number(Rounds+2);
    history::HistorySample deferred;QVERIFY(history::HistorySampleCodec::fromCalculated(next,&deferred));
    QVERIFY(sql.exec("CREATE TRIGGER history_guard_retry BEFORE INSERT ON calculated_history_samples FOR EACH ROW "
                     "BEGIN SET @history_guard_attempt=COALESCE(@history_guard_attempt,0)+1; "
                     "IF @history_guard_attempt<=2 THEN SIGNAL SQLSTATE '23000' SET MYSQL_ERRNO=1062; "
                     "ELSE SIGNAL SQLSTATE '45000' SET MYSQL_ERRNO=4031; END IF; END"));
    const auto exhausted=storedHistory.value()->appendBatch({deferred});
    const auto disconnected=storedHistory.value()->appendBatch({deferred});
    QVERIFY(sql.exec("DROP TRIGGER history_guard_retry"));
    QVERIFY(!exhausted);QCOMPARE(exhausted.error().diagnosticCode,QString("QMYSQL:1062"));
    QVERIFY(exhausted.error().retryable);
    QVERIFY(!disconnected);QCOMPARE(disconnected.error().diagnosticCode,QString("QMYSQL:4031"));
    QCOMPARE(disconnected.error().code,DbErrorCode::Unavailable);QVERIFY(disconnected.error().retryable);
    auto reconnected=MySqlHistorySampleRepository::connect(c,{});QVERIFY(reconnected);
    QVERIFY(reconnected.value()->appendBatch({deferred}));
    QVERIFY(sql.exec(selectGuard));QVERIFY(sql.next());QCOMPARE(sql.value(0).toULongLong(),originalVersion);QCOMPARE(sql.value(1).toByteArray(),originalBytes);sql.finish();qInfo()<<"GUARD_CONCURRENT_WRITERS"<<3<<"ROUNDS"<<Rounds<<"NEW_INPUT_TRANSACTIONS"<<Rounds*3<<"DUPLICATE_TRANSACTIONS"<<Rounds*3;
}
void MySqlRecoveryObservationTests::boundariesAndDurableIsolation(){
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable migrated recovery-observations MySQL required");
    MySqlProbeConfig c;c.host="127.0.0.1";c.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));c.databaseName=database;c.username="root";
    const QString name="isolation-fixture";{
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(c.host);db.setPort(c.port);db.setDatabaseName(database);QVERIFY(db.open("root",{}));QSqlQuery q(db);
        QVERIFY(q.exec("INSERT INTO projects VALUES('project-1','isolation','active','revision-1',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('revision-1','project-1',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="Asia/Shanghai";
        q.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES('revision-1','channel-1','node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");q.addBindValue(QString::fromUtf8(project::encodeIec104ClientSettings(settings)));QVERIFY(q.exec());
        q.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES('revision-1','point-1','single_point','point','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");q.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{"binding-1","channel-1",1,1,true}})));QVERIFY(q.exec());
        auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(isolationRule())).object();for(const auto key:{"projectId","nodeId","configRevision","ruleId","ruleVersion","pointId","bindingId","channelId"})conditions.remove(key);
        q.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES('revision-1','rule-1','node-1','v1','point-1','binding-1','channel-1',1,1,?)");q.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY(q.exec());
        auto repo=MySqlRecoveryObservationRepository::connect(c,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(c,{});auto runtime=MySqlAlarmRuntimeRepository::connect(c,{});QVERIFY(repo&&anchors&&runtime);
        auto first=isolationAnchor(1,3);
        const auto start=isolationBoundary(first,3);
        first.anchor.observationCursor=start["cursor"].toObject();
        first.anchor.observationBoundaryId=start["boundaryId"].toString();
        alarm::AlarmStateMachine machine(isolationRule());QVERIFY(machine.commit(machine.prepareBoundary({first.snapshot.identity,0,"boundary-first",alarm::AlarmInputOrigin::Live,first.snapshot.points["point-1"]})));
        alarm::AlarmRuntimeRecord state{machine.rule(),machine.state(),machine.checkpoint()};QVERIFY(runtime.value()->replaceState(state,0,std::nullopt));QVERIFY(anchors.value()->appendWithCheckpoints(first,{state},{200,0}));
        QVERIFY(!repo.value()->appendBoundary(start).value()); // exact raw prefix has not arrived
        QVERIFY(repo.value()->persist("isolation-stream",{isolationInput(1),isolationInput(2)}));
        const auto replaceTail=[&](const QJsonObject &record, bool compressed) {
            const auto raw=R::encode(record);
            const auto stored=compressed?observation_storage::encode(raw):raw;
            if(!q.prepare("UPDATE recovery_observation_inputs SET record_bytes=?,payload_bytes=?,record_sha256=? "
                          "WHERE stream_id='isolation-stream' AND sequence=2"))return false;
            q.addBindValue(stored);q.addBindValue(stored.size());q.addBindValue(R::digest(record));
            return q.exec();
        };
        // A digest alone does not bind a record to its physical key.
        for(const auto &field:{"streamId","sequence"}){
            auto misplaced=isolationInput(2);
            misplaced[field]=QString("3");
            QVERIFY(R::record(misplaced));
            QVERIFY(replaceTail(misplaced,true));
            QVERIFY(!repo.value()->appendBoundary(start));
            QVERIFY(!repo.value()->read(u"isolation-stream",1,1));
        }
        QVERIFY(replaceTail(isolationInput(2),false));
        QVERIFY(repo.value()->persist("isolation-stream",{isolationInput(2)}));
        QCOMPARE(repo.value()->read(u"isolation-stream",1,1).value(),QJsonArray{isolationInput(2)});
        // Hold the revision to stop the boundary after its second project
        // check. Both project reads must allow the history FK, while the raw
        // stream must remain exclusive and publication must be excluded.
        const auto probeName=QStringLiteral("boundary-history-probe");
        {
            auto probe=QSqlDatabase::cloneDatabase(db,probeName);
            QVERIFY(probe.open("root",{}));
            QSqlQuery history(probe);
            QVERIFY(history.exec("SET SESSION innodb_lock_wait_timeout=1"));
            QVERIFY(db.transaction());
            QVERIFY(q.exec("SELECT revision_id FROM project_revisions WHERE revision_id='revision-1' FOR UPDATE"));
            QVERIFY(q.next());
            q.finish();
            auto writing=std::async(std::launch::async,[c,start]{
                auto peer=MySqlRecoveryObservationRepository::connect(c,{});
                if(!peer)return false;
                const auto result=peer.value()->appendBoundary(start);
                return result&&result.value();
            });
            const auto waitingOnRevision=[&]{
                if(!q.exec("SELECT 1 FROM performance_schema.data_locks WHERE OBJECT_SCHEMA=DATABASE() "
                           "AND OBJECT_NAME='project_revisions' AND LOCK_STATUS='WAITING' LIMIT 1"))
                    return false;
                const auto found=q.next();
                q.finish();
                return found;
            };
            QTRY_VERIFY_WITH_TIMEOUT(waitingOnRevision(),2500);
            QVERIFY(probe.transaction());
            QVERIFY(!history.exec("SELECT project_id FROM projects WHERE project_id='project-1' FOR UPDATE NOWAIT"));
            QCOMPARE(history.lastError().nativeErrorCode(),QStringLiteral("3572"));
            QVERIFY(!history.exec("SELECT stream_id FROM recovery_observation_streams "
                                  "WHERE stream_id='isolation-stream' FOR SHARE NOWAIT"));
            QCOMPARE(history.lastError().nativeErrorCode(),QStringLiteral("3572"));
            QElapsedTimer fk;
            fk.start();
            const auto inserted=history.exec("INSERT INTO calculated_history_samples "
                "(project_id,point_id,execution_id,sequence,config_revision,definition_sha256,"
                "calculated_seconds,calculated_nanos,sample_bytes) VALUES "
                "('project-1','test-output','test-execution',1,'revision-1',REPEAT('a',64),101,0,REPEAT('x',64))");
            qInfo()<<"calculated history during boundary: ms"<<fk.elapsed()
                   <<"mysql"<<history.lastError().nativeErrorCode();
            QVERIFY(probe.rollback());
            QVERIFY(db.rollback());
            QVERIFY(writing.get());
            QVERIFY(inserted);
        }
        QSqlDatabase::removeDatabase(probeName);
        QVERIFY(repo.value()->appendBoundary(start).value());QVERIFY(repo.value()->appendBoundary(start).value());
        auto changed=start;changed["snapshotId"]="changed-snapshot";QVERIFY(!repo.value()->appendBoundary(changed));
        auto last=isolationAnchor(2,5);QVERIFY(machine.commit(machine.prepareBoundary({last.snapshot.identity,0,"boundary-last",alarm::AlarmInputOrigin::Live,last.snapshot.points["point-1"]})));state={machine.rule(),machine.state(),machine.checkpoint()};QVERIFY(runtime.value()->replaceState(state,1,std::nullopt));QVERIFY(anchors.value()->appendWithCheckpoints(last,{state},{300,0}));
        QVERIFY(repo.value()->persist("isolation-stream",{isolationInput(3,true),isolationInput(4)}));const auto finish=isolationBoundary(last,5);QVERIFY(repo.value()->appendBoundary(finish).value());
        const auto boundaryPage=repo.value()->boundaries(u"project-1",u"node-1",{},1);QVERIFY(boundaryPage);QCOMPARE(boundaryPage.value().size(),1);QCOMPARE(boundaryPage.value()[0].toObject()["boundaryId"].toString(),start["boundaryId"].toString());
        const auto laterPage=repo.value()->boundaries(u"project-1",u"node-1",start["boundaryId"].toString(),1);QVERIFY(laterPage);QCOMPARE(laterPage.value().size(),1);QCOMPARE(laterPage.value()[0].toObject()["boundaryId"].toString(),finish["boundaryId"].toString());
        // This published node has a rule. Omitting it must remain a catalog
        // conflict; it cannot be used as a successful empty recovery anchor.
        auto emptyFirst=first;emptyFirst.anchor.anchorId="empty-anchor-1";emptyFirst.rules.clear();
        const auto missingRules=anchors.value()->appendWithCheckpoints(emptyFirst,{},{200,0});QVERIFY2(!missingRules, "An incomplete published rule catalog was accepted");
        QCOMPARE(missingRules.error().code,DbErrorCode::Conflict);QCOMPARE(missingRules.error().diagnosticCode,QString("ALARM_ANCHOR_RULE_CATALOG_CHANGED"));
        const auto isolated=repo.value()->isolate("isolation-operation",start["boundaryId"].toString(),finish["boundaryId"].toString(),{1000,0});QVERIFY2(isolated,isolated?"":qPrintable(isolated.error().diagnosticCode));QVERIFY2(isolated.value().report.rulesComplete,qPrintable(isolated.value().report.blockers.join(',')));QCOMPARE(isolated.value().report.transitions.size(),2);
        // Negative storage fixture: canonical empty report with existing valid
        // boundary references. The internal install port must reject it before
        // any state/consumer/receipt writes. Remove it before full capture.
        auto emptyOperation=isolated.value();emptyOperation.operationId="empty-scope-operation";emptyOperation.report.states.clear();emptyOperation.report.transitions.clear();
        const auto emptyBytes=alarm::encodeObservationRecoveryOperation(emptyOperation);QVERIFY(!emptyBytes.isEmpty());
        q.prepare("INSERT INTO recovery_observation_operations(operation_id,project_id,node_id,stream_id,start_boundary_id,end_boundary_id,operation_json,operation_sha256) VALUES(?,?,?,?,?,?,?,?)");
        for(const auto &s:{emptyOperation.operationId,emptyOperation.projectId,emptyOperation.nodeId,emptyOperation.report.streamId,emptyOperation.report.startBoundaryId,emptyOperation.report.endBoundaryId})q.addBindValue(s);
        q.addBindValue(emptyBytes);q.addBindValue(QCryptographicHash::hash(emptyBytes,QCryptographicHash::Sha256).toHex());QVERIFY(q.exec());q.finish();
        const auto emptyReadback=repo.value()->operation(u"empty-scope-operation");QVERIFY(emptyReadback&&emptyReadback.value());QVERIFY(emptyReadback.value()->report.states.isEmpty());
        const auto emptyInstall=repo.value()->install("empty-scope-operation","empty-scope-installation",[]{return true;});QVERIFY(!emptyInstall);QCOMPARE(emptyInstall.error().code,DbErrorCode::Conflict);
        QVERIFY(!repo.value()->installation(u"empty-scope-installation").value());QCOMPARE(repo.value()->stream(u"isolation-stream").value()->consumerRowVersion,quint64(0));QCOMPARE(runtime.value()->findState(isolationRule()).value()->state.rowVersion,quint64(2));
        QVERIFY(q.exec("DELETE FROM recovery_observation_operations WHERE operation_id='empty-scope-operation'"));
        const auto retry=repo.value()->isolate("isolation-operation",start["boundaryId"].toString(),finish["boundaryId"].toString(),{1000,0});QVERIFY(retry);QCOMPARE(alarm::encodeObservationRecoveryOperation(retry.value()),alarm::encodeObservationRecoveryOperation(isolated.value()));QVERIFY(!repo.value()->isolate("isolation-operation",start["boundaryId"].toString(),finish["boundaryId"].toString(),{1001,0}));
        auto fresh=MySqlRecoveryObservationRepository::connect(c,{});QVERIFY(fresh);const auto proof=fresh.value()->operation(u"isolation-operation");QVERIFY(proof&&proof.value());QCOMPARE(proof.value()->report.transitions.size(),2);
        std::optional<alarm::ObservationRecoveryOperation> restored;const auto bytes=project::RecoveryObservationOperationPackageCodec::encode(*proof.value());QVERIFY(project::RecoveryObservationOperationPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QVERIFY(project::RecoveryObservationOperationPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
        QVERIFY(q.exec("SELECT (SELECT COUNT(*) FROM alarm_transitions),(SELECT COUNT(*) FROM alarm_recovery_records),(SELECT COUNT(*) FROM control_commands),(SELECT COUNT(*) FROM alarm_runtime_states)"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);QCOMPARE(q.value(1).toInt(),0);QCOMPARE(q.value(2).toInt(),0);QCOMPARE(q.value(3).toInt(),1);q.finish();
        QVERIFY(q.exec("CREATE TRIGGER reject_isolation_operation BEFORE INSERT ON recovery_observation_operations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated test rejection'"));QVERIFY(!repo.value()->isolate("rejected-operation",start["boundaryId"].toString(),finish["boundaryId"].toString(),{1000,0}));QVERIFY(!repo.value()->operation(u"rejected-operation").value());QVERIFY(q.exec("DROP TRIGGER reject_isolation_operation"));
        int checks=0;const auto revoked=repo.value()->isolate("revoked-operation",start["boundaryId"].toString(),finish["boundaryId"].toString(),{1000,0},[&]{return ++checks==1;});QVERIFY(!revoked);QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);QVERIFY(!repo.value()->operation(u"revoked-operation").value());
        QVERIFY(!repo.value()->install("isolation-operation","installation-1",[]{return false;}));
        QVERIFY(q.exec("CREATE TRIGGER reject_observation_install BEFORE INSERT ON recovery_observation_installations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated install rejection'"));QVERIFY(!repo.value()->install("isolation-operation","installation-1",[]{return true;}));QVERIFY(!repo.value()->installation(u"installation-1").value());QCOMPARE(runtime.value()->findState(isolationRule()).value()->state.rowVersion,quint64(2));QCOMPARE(repo.value()->stream(u"isolation-stream").value()->consumerNextSequence,quint64(0));QVERIFY(q.exec("DROP TRIGGER reject_observation_install"));
        const auto installed=repo.value()->install("isolation-operation","installation-1",[]{return true;});QVERIFY2(installed,installed?"":qPrintable(installed.error().diagnosticCode));QCOMPARE(installed.value().consumerNextSequence,quint64(5));QCOMPARE(installed.value().consumerRetainedFrom,quint64(3));QVERIFY(!installed.value().states[0].state.synchronized);QCOMPARE(installed.value().states[0].state.rowVersion,quint64(3));
        const auto installedAgain=repo.value()->install("isolation-operation","installation-1",[]{return true;});QVERIFY(installedAgain);QCOMPARE(alarm::encodeObservationRecoveryInstallation(installedAgain.value()),alarm::encodeObservationRecoveryInstallation(installed.value()));QVERIFY(!repo.value()->install("isolation-operation","replacement-installation",[]{return true;}));
        const auto consumer=fresh.value()->stream(u"isolation-stream");QVERIFY(consumer&&consumer.value());QCOMPARE(consumer.value()->consumerNextSequence,quint64(5));QCOMPARE(consumer.value()->consumerInstallationId,QString("installation-1"));
        alarm::AlarmRuntimeProcessor::State empty;int outputs=0;alarm::AlarmRuntimeProcessor processor(*runtime.value(),empty,[&](const auto &,quint64){++outputs;});QVERIFY(processor.adoptRecoveryInstallation(installed.value(),[]{return true;}));QCOMPARE(outputs,0);QVERIFY(!empty.machines.begin()->second->state().synchronized);
        std::optional<alarm::ObservationRecoveryInstallation> restoredInstall;QVERIFY(project::RecoveryObservationInstallationPackageCodec::decode(project::RecoveryObservationInstallationPackageCodec::encode(installed.value()),project::ProjectPackageImportMode::BackupRestore,&restoredInstall));QVERIFY(restoredInstall);QCOMPARE(restoredInstall->consumerNextSequence,quint64(5));
        QVERIFY(q.exec("SELECT (SELECT COUNT(*) FROM alarm_transitions),(SELECT COUNT(*) FROM control_commands),(SELECT COUNT(*) FROM iam_administration_audit WHERE action='alarm.recovery.install')"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);QCOMPARE(q.value(1).toInt(),0);QCOMPARE(q.value(2).toInt(),1);q.finish();
        auto capture=MySqlPackageSnapshotRepository::connect(c,{});QVERIFY(capture);project::PackageParticipantRegistry registry;QString packageError;QVERIFY(project::registerProductionPackageParticipants(&registry,&packageError));project::PackageRecoveryCatalogProjector catalog(registry);QMap<QString,int> counts;
        // SQL capture follows the latest migration. The recovery reader has
        // its own version boundary. Feed both projectors the same original
        // bytes so the schema-46 fixture cannot omit any nonempty participant.
        constexpr quint32 recoverySchema=46;
        static_assert(project::supportsPackageRecoverySourceSchema(recoverySchema));
        project::PackageRecoveryCatalogProjector recoveryFixture(registry);
        const auto captured=capture.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *error){
            ++counts[participant.toString()];
            return catalog.appendValidatedRecord(participant,bytes,error)
                && recoveryFixture.appendValidatedRecord(participant,bytes,error);
        });QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));
        for(const auto id:{"alarm.recoveryObservationStreams","alarm.recoveryObservations","alarm.recoveryObservationBoundaries","alarm.recoveryObservationOperations","alarm.recoveryObservationInstallations"})QVERIFY(counts.value(id)>0);
        project::PackageRecoveryCatalog snapshot,projected;
        QVERIFY2(catalog.finish(quint32(captured.value().sourceSchemaVersion),true,&snapshot,&packageError),qPrintable(packageError));
        QVERIFY2(project::validatePackageRecoveryCatalog(snapshot,&packageError),qPrintable(packageError));
        QVERIFY2(recoveryFixture.finish(recoverySchema,true,&projected,&packageError),qPrintable(packageError));
        const auto manifestFor=[&](const project::PackageRecoveryCatalog &source){
            project::PackageManifest m;
            m.packageId="observation-full-backup";m.formatVersion=2;m.scope=project::PackageScope::Instance;
            m.packageType=project::PackageCoverage::FullBackup;m.producerVersion="test";m.sourceDeploymentId="source";
            m.sourceIdentityDomainId="identity-source";m.exportBoundaryUtc=captured.value().boundaryUtc;
            m.sourceSchemaVersion=source.sourceSchemaVersion;m.security={true,"AES-256-GCM","fixture:key"};
            m.projects=captured.value().projects;m.identitySnapshot=captured.value().identitySnapshot;
            m.externalSecretRefs=captured.value().externalSecretRefs;
            QSet<QString> included;
            for(const auto &d:registry.descriptors()){
                if(!d.coverage.contains(m.packageType)||d.introducedSourceSchemaVersion>m.sourceSchemaVersion)continue;
                included.insert(d.participantId);
                m.modules.append({d.participantId,project::productionPackageParticipantSchemaVersion(d,m.sourceSchemaVersion),true});
            }
            for(const auto &part:source.participants)
                m.entries.append({"data/"+part.participantId+".ndjson",part.participantId,part.recordCount,part.bytes,part.contentSha256});
            for(const auto &w:captured.value().watermarks)
                if(included.contains(w.participantId))m.watermarks.append(w);
            return m;
        };
        const auto currentManifest=manifestFor(snapshot);
        QCOMPARE(currentManifest.watermarks.size(),captured.value().watermarks.size());
        const auto report=project::PackageManifestValidator::validate(currentManifest,registry);
        QVERIFY2(report.isValid(),qPrintable(report.errors.join(';')));
        QString currentError;
        const bool accepted=project::finalizePackageRecoverySourceCatalog(currentManifest,registry,{},&snapshot,&currentError);
        QCOMPARE(accepted,project::supportsPackageRecoverySourceSchema(currentManifest.sourceSchemaVersion));
        if(!accepted)QCOMPARE(currentError,QStringLiteral("RECOVERY_SOURCE_CATALOG_INVALID"));
        // Publication tasks use a different payload schema before migration 50.
        QCOMPARE(counts.value("project.publicationTasks"),0);
        const auto manifest=manifestFor(projected);
        const auto originalCatalog=projected;QVERIFY2(project::finalizePackageRecoverySourceCatalog(manifest,registry,{},&projected,&packageError),qPrintable(packageError));int headWatermarks=0;
        for(const auto &w:manifest.watermarks)if(w.participantId==u"alarm.recoveryObservationStreams")++headWatermarks;
        // The prior typed-input fixture and this isolation fixture have distinct
        // stream IDs, so successful capture must also advance the keyset page.
        QCOMPARE(headWatermarks,counts.value("alarm.recoveryObservationStreams"));QVERIFY(headWatermarks>=2);
        auto changedManifest=manifest;for(auto &w:changedManifest.watermarks)if(w.participantId==u"alarm.recoveryObservationStreams"){w.nextSequence++;break;}auto rejectedCatalog=originalCatalog;QVERIFY(!project::finalizePackageRecoverySourceCatalog(changedManifest,registry,{},&rejectedCatalog,&packageError));
        // A participant-wide digest cannot substitute the exact stream heads.
        changedManifest=manifest;changedManifest.watermarks.erase(std::remove_if(changedManifest.watermarks.begin(),changedManifest.watermarks.end(),[](const auto &w){return w.participantId==u"alarm.recoveryObservationStreams";}),changedManifest.watermarks.end());for(const auto &part:originalCatalog.participants)if(part.participantId==u"alarm.recoveryObservationStreams")changedManifest.watermarks.append({part.participantId,{},{},{},0,part.recordCount,part.contentSha256});rejectedCatalog=originalCatalog;QVERIFY(!project::finalizePackageRecoverySourceCatalog(changedManifest,registry,{},&rejectedCatalog,&packageError));

        db.close();
    }QSqlDatabase::removeDatabase(name);
}
void MySqlRecoveryObservationTests::commitUnknownRequiresFreshConnection(){
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT");
    if(!database.startsWith("powercommscada_recovery_observations_")||!proxy)QSKIP("Explicit disposable COMMIT fault proxy required");
    const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE")=="after_commit";
    MySqlProbeConfig direct;direct.host="127.0.0.1";direct.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));direct.databaseName=database;direct.username="root";
    auto proxied=direct;proxied.port=quint16(proxy);auto connection=MySqlRecoveryObservationRepository::connect(proxied,{});QVERIFY(connection);auto repo=connection.takeValue();
    const QString stream=committed?"fault-after-stream":"fault-before-stream";QJsonArray records;for(quint64 n=1;n<=1024;++n)records.append(input(n,n==1));
    for(int i=0;i<records.size();++i){auto r=records[i].toObject();r["streamId"]=stream;auto c=r["context"].toObject();c["captureId"]=committed?"fault-after-capture":"fault-before-capture";r["context"]=c;records[i]=r;}
    const auto result=repo->persist(stream,records);QVERIFY(!result);QCOMPARE(result.error().code,DbErrorCode::CommitResultUnknown);
    QVERIFY(!repo->stream(stream));QVERIFY(!repo->read(stream,0,100)); // the original session is permanently closed
    auto fresh=MySqlRecoveryObservationRepository::connect(direct,{});QVERIFY(fresh);const auto state=fresh.value()->stream(stream);QVERIFY(state);QCOMPARE(bool(state.value()),committed);
    const auto retry=fresh.value()->persist(stream,records);QVERIFY(retry);QCOMPARE(retry.value().nextSequence,quint64(1025));
    QJsonArray final;for(quint64 after=0;after<1024;){const auto page=fresh.value()->read(stream,after,100);QVERIFY(page);QVERIFY(!page.value().isEmpty());for(const auto &v:page.value())final.append(v);after=page.value().last().toObject()["sequence"].toString().toULongLong();}QCOMPARE(final,records);
}
void MySqlRecoveryObservationTests::installationCommitUnknownUsesOriginalReceipt(){
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT");if(!database.startsWith("powercommscada_recovery_observations_")||!proxy)QSKIP("Explicit isolated installation COMMIT proxy required");
    const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE")=="after_commit";
    MySqlProbeConfig direct;direct.host="127.0.0.1";direct.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));direct.databaseName=database;direct.username="root";
    // Restore this disposable fixture's exact endpoint before each independent
    // fault case. Production never resets a consumer or overwrites an endpoint.
    const QString name="installation-fault-fixture";{
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(direct.host);db.setPort(direct.port);db.setDatabaseName(database);QVERIFY(db.open("root",{}));QSqlQuery q(db);
        QVERIFY(q.exec("SELECT c.record_json FROM alarm_recovery_checkpoints c JOIN alarm_recovery_anchors a ON a.ordinal=c.anchor_ordinal WHERE a.anchor_id='isolation-anchor-2' AND c.rule_id='rule-1'"));QVERIFY(q.next());alarm::AlarmRecoveryCheckpointRecord end;QVERIFY(alarm::decodeAlarmRecoveryCheckpointRecord(q.value(0).toByteArray(),&end));q.finish();const auto bytes=alarm::encodeAlarmRuntimeRecord(end.runtime);
        q.prepare("UPDATE alarm_runtime_states SET row_version=?,state_json=?,commit_digest=? WHERE project_id='project-1' AND config_revision='revision-1' AND rule_id='rule-1'");q.addBindValue(QString::number(end.runtime.state.rowVersion));q.addBindValue(bytes);q.addBindValue(QCryptographicHash::hash(bytes+'\0',QCryptographicHash::Sha256).toHex());QVERIFY(q.exec());q.finish();QVERIFY(q.exec("UPDATE recovery_observation_streams SET consumer_retained_from=0,consumer_next_sequence=0,consumer_row_version=0,consumer_installation_id='' WHERE stream_id='isolation-stream'"));db.close();
    }QSqlDatabase::removeDatabase(name);
    const QString operation=committed?"install-fault-after-operation":"install-fault-before-operation",installation=committed?"install-fault-after":"install-fault-before";
    auto source=MySqlRecoveryObservationRepository::connect(direct,{});QVERIFY(source);QVERIFY(source.value()->isolate(operation,"isolation-anchor-1","isolation-anchor-2",{1000,0}));
    auto proxied=direct;proxied.port=quint16(proxy);auto connected=MySqlRecoveryObservationRepository::connect(proxied,{});QVERIFY(connected);const auto result=connected.value()->install(operation,installation,[]{return true;});QVERIFY(!result);QCOMPARE(result.error().code,DbErrorCode::CommitResultUnknown);QVERIFY(!connected.value()->installation(installation));QVERIFY(!connected.value()->stream(u"isolation-stream"));
    auto fresh=MySqlRecoveryObservationRepository::connect(direct,{});QVERIFY(fresh);const auto receipt=fresh.value()->installation(installation);QVERIFY(receipt);QCOMPARE(bool(receipt.value()),committed);const auto position=fresh.value()->stream(u"isolation-stream");QVERIFY(position&&position.value());QCOMPARE(position.value()->consumerNextSequence,committed?quint64(5):quint64(0));
    const auto retried=fresh.value()->install(operation,installation,[]{return true;});QVERIFY(retried);QCOMPARE(retried.value().consumerNextSequence,quint64(5));if(receipt.value())QCOMPARE(alarm::encodeObservationRecoveryInstallation(*receipt.value()),alarm::encodeObservationRecoveryInstallation(retried.value()));
    auto runtime=MySqlAlarmRuntimeRepository::connect(direct,{});QVERIFY(runtime);alarm::AlarmRuntimeProcessor::State state;int outputs=0;alarm::AlarmRuntimeProcessor processor(*runtime.value(),state,[&](const auto &,quint64){++outputs;});QVERIFY(processor.adoptRecoveryInstallation(retried.value(),[]{return true;}));QCOMPARE(outputs,0);QVERIFY(!state.machines.begin()->second->state().synchronized);
}
void MySqlRecoveryObservationTests::concurrentAcknowledgementAndCurrentFence(){
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Explicit disposable migrated MySQL required");
    MySqlProbeConfig c;c.host="127.0.0.1";c.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));c.databaseName=database;c.username="root";
    auto repo=MySqlRecoveryObservationRepository::connect(c,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(c,{});auto runtime=MySqlAlarmRuntimeRepository::connect(c,{});QVERIFY(repo&&anchors&&runtime);
    const auto original=runtime.value()->findState(isolationRule());QVERIFY(original&&original.value());alarm::AlarmStateMachine machine(isolationRule());QVERIFY(machine.restoreStale(original.value()->checkpointBytes));
    auto start=isolationAnchor(3,3),end=isolationAnchor(4,5);for(auto *r:{&start,&end}){r->anchor.captureId="ack-capture";r->snapshot.points["point-1"].value=true;}
    const auto boundary=[](const alarm::AlarmRecoveryAnchorRecord &r,quint64 next){auto b=isolationBoundary(r,next);auto cursor=b["cursor"].toObject();cursor["streamId"]="ack-stream";auto context=cursor["context"].toObject();context["captureId"]="ack-capture";cursor["context"]=context;b["cursor"]=cursor;return b;};
    const auto raw=[](quint64 n){auto r=isolationInput(n,true);r["streamId"]="ack-stream";auto context=r["context"].toObject();context["captureId"]="ack-capture";r["context"]=context;return r;};
    QVERIFY(machine.commit(machine.prepareBoundary({start.snapshot.identity,0,"ack-start",alarm::AlarmInputOrigin::Live,start.snapshot.points["point-1"]})));alarm::AlarmRuntimeRecord state{machine.rule(),machine.state(),machine.checkpoint()};QVERIFY(runtime.value()->replaceState(state,original.value()->state.rowVersion,std::nullopt));QVERIFY(anchors.value()->appendWithCheckpoints(start,{state},{400,0}));QVERIFY(repo.value()->persist("ack-stream",{raw(1),raw(2)}));QVERIFY(repo.value()->appendBoundary(boundary(start,3)).value());
    const auto prior=state.state.rowVersion;QVERIFY(machine.commit(machine.prepareBoundary({end.snapshot.identity,0,"ack-end",alarm::AlarmInputOrigin::Live,end.snapshot.points["point-1"]})));state={machine.rule(),machine.state(),machine.checkpoint()};QVERIFY(runtime.value()->replaceState(state,prior,std::nullopt));QVERIFY(anchors.value()->appendWithCheckpoints(end,{state},{500,0}));QVERIFY(repo.value()->persist("ack-stream",{raw(3),raw(4)}));QVERIFY(repo.value()->appendBoundary(boundary(end,5)).value());
    const auto isolated=repo.value()->isolate("ack-operation",start.anchor.anchorId,end.anchor.anchorId,{1000,0});QVERIFY(isolated&&isolated.value().report.rulesComplete);QVERIFY(isolated.value().report.transitions.isEmpty());
    QSemaphore started,acknowledged;std::atomic<int> checks{0};
    auto pending=std::async(std::launch::async,[&]{auto worker=MySqlRecoveryObservationRepository::connect(c,{});if(!worker)return DbResult<alarm::ObservationRecoveryInstallation>::failure(worker.error());return worker.value()->install("ack-operation","ack-installation",[&]{if(checks.fetch_add(1)==0){started.release();return acknowledged.tryAcquire(1,5000);}return true;});});
    const bool waiting=started.tryAcquire(1,5000);if(!waiting){acknowledged.release();QFAIL("Installation did not reach the pre-transaction authorization fence");}
    auto ack=machine.prepareAcknowledgement({machine.state().occurrenceId,"operator-1","concurrent-ack",{900,0}});QVERIFY(ack.transition);const alarm::AlarmRuntimeRecord confirmed{machine.rule(),ack.state,machine.checkpoint(ack)};const auto saved=runtime.value()->replaceState(confirmed,state.state.rowVersion,ack.transition);acknowledged.release();QVERIFY(saved);
    const auto installed=pending.get();QVERIFY2(installed,installed?"":qPrintable(installed.error().diagnosticCode));QVERIFY(installed.value().states[0].state.acknowledged);QCOMPARE(installed.value().states[0].state.acknowledgementId,QString("concurrent-ack"));QCOMPARE(installed.value().states[0].state.rowVersion,confirmed.state.rowVersion+1);
    const auto stored=runtime.value()->findState(isolationRule());QVERIFY(stored&&stored.value());QCOMPARE(stored.value()->state.acknowledgementId,QString("concurrent-ack"));const auto history=runtime.value()->listTransitions(u"project-1",u"revision-1",u"rule-1",100,0);QVERIFY(history);QCOMPARE(history.value().size(),1);QCOMPARE(history.value()[0].transition.kind,alarm::AlarmTransitionKind::Acknowledged);
    // A later trustworthy snapshot is a different current fence. Reusing an
    // old endpoint for another installation must not overwrite that state.
    alarm::AlarmStateMachine latest(isolationRule());QVERIFY(latest.restoreStale(stored.value()->checkpointBytes));auto fresh=end.snapshot;fresh.identity.instanceId="instance-fresh";fresh.identity.streamId="stream-fresh";fresh.snapshotId="snapshot-fresh";fresh.sessionEpoch=8;fresh.points["point-1"].receivedTime={106,0};QVERIFY(latest.commit(latest.prepareBoundary({fresh.identity,0,"fresh-boundary",alarm::AlarmInputOrigin::Live,fresh.points["point-1"]})));
    alarm::AlarmRuntimeRecord advanced{latest.rule(),latest.state(),latest.checkpoint()};QVERIFY(runtime.value()->replaceState(advanced,stored.value()->state.rowVersion,std::nullopt));QVERIFY(repo.value()->isolate("advanced-operation",start.anchor.anchorId,end.anchor.anchorId,{1000,0}));const auto rejected=repo.value()->install("advanced-operation","advanced-installation",[]{return true;});QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::Conflict);QVERIFY(!repo.value()->installation(u"advanced-installation").value());QCOMPARE(runtime.value()->findState(isolationRule()).value()->state.rowVersion,advanced.state.rowVersion);QCOMPARE(repo.value()->stream(u"ack-stream").value()->consumerInstallationId,QString("ack-installation"));
}
void MySqlRecoveryObservationTests::coveredMissingSourcesRoundTripAndInstall(){
    const auto c=monoConfig();if(!c.databaseName.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable migrated recovery-observations MySQL required");
    MonoSqlFixture f(c,"mono-covered");QVERIFY2(f.configure({f.rule(),f.rule("missing",true)},true),qPrintable(f.error));
    auto raw=MySqlRecoveryObservationRepository::connect(c,{});auto mono=MySqlObservationMonoRepository::connect(c,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(c,{});QVERIFY(raw&&mono&&anchors);
    auto missing=f.source(0,0,0,true,"unknown");missing["sourceGeneration"]="0";
    const auto covered=[&](alarm::AlarmRecoveryAnchorRecord a){
        QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings;for(const bool second:{false,true})bindings.append({f.pointName(second),f.bindingName(second),f.channelId,"iec104","singlePoint",1});
        a.anchor.catalogDigest=PowerComm::ForwardWire::pointCoverageCatalogDigest(f.projectId,f.revisionId,f.nodeId,bindings);
        a.snapshot.coverage=realtime::PointCoverageSnapshot{a.anchor.catalogDigest,{}};
        for(const auto &b:bindings)a.snapshot.coverage->entries.insert(b.pointId,{b,a.snapshot.points.contains(b.pointId)?realtime::PointAvailability::Current:realtime::PointAvailability::MissingFirstValue,1});return a;
    };
    QVERIFY(raw.value()->persist(f.streamId,{f.gap(),f.observation(2,1,100,false),f.fence(3,1,100,0,0,{f.source(2,1,100),missing})}));
    const auto first=f.capture(*raw.value(),*mono.value(),*anchors.value(),covered(f.anchor(1,4,1,100,{f.point(false,100)})));
    QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QCOMPARE(first.value().checkpoint.points.size(),1);QCOMPARE(first.value().checkpoint.coverageCatalog.size(),2);
    QVERIFY(raw.value()->persist(f.streamId,{f.observation(4,2,200,true),f.fence(5,2,700,3,100,{f.source(4,2,200),missing})}));
    const auto consumed=mono.value()->consume(f.streamId,6,{2500,0});QVERIFY2(consumed,consumed?"":qPrintable(consumed.error().diagnosticCode));QCOMPARE(consumed.value().transitions.size(),1);
    const auto second=f.capture(*raw.value(),*mono.value(),*anchors.value(),covered(f.anchor(2,6,2,700,{f.point(true,200)})));QVERIFY2(second,second?"":qPrintable(second.error().diagnosticCode));
    auto reopened=MySqlObservationMonoRepository::connect(c,{});QVERIFY(reopened);const auto loaded=reopened.value()->monoBoundary(first.value().boundaryId);QVERIFY(loaded&&loaded.value());QCOMPARE(loaded.value()->snapshot.availability,realtime::PartitionAvailability::Stale);QCOMPARE(alarm::encodeObservationMonoCheckpoint(loaded.value()->checkpoint),alarm::encodeObservationMonoCheckpoint(first.value().checkpoint));
    const auto isolated=raw.value()->isolate("covered-operation",first.value().boundaryId,second.value().boundaryId,{3000,0},[]{return true;},"mono-operator");QVERIFY2(isolated,isolated?"":qPrintable(isolated.error().diagnosticCode));QVERIFY2(isolated.value().report.rulesComplete,qPrintable(isolated.value().report.blockers.join(',')));QVERIFY(isolated.value().report.rawInputComplete);QCOMPARE(isolated.value().report.transitions.size(),1);
    const auto beforeHead=mono.value()->head(f.streamId);QVERIFY(beforeHead&&beforeHead.value());
    const auto beforeCursor=raw.value()->stream(f.streamId);QVERIFY(beforeCursor&&beforeCursor.value());
    QSqlQuery fault(f.db);QVERIFY(fault.exec("CREATE TRIGGER reject_covered_install BEFORE INSERT ON recovery_observation_installations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated covered install rejection'"));
    const auto rejected=raw.value()->install("covered-operation","covered-installation",[]{return true;},"mono-operator");
    QVERIFY(fault.exec("DROP TRIGGER reject_covered_install"));QVERIFY(!rejected);
    const auto absent=raw.value()->installation(u"covered-installation");QVERIFY(absent&&!absent.value());
    const auto unchanged=mono.value()->head(f.streamId);QVERIFY(unchanged&&unchanged.value());QCOMPARE(alarm::encodeObservationMonoCheckpoint(*unchanged.value()),alarm::encodeObservationMonoCheckpoint(*beforeHead.value()));
    QCOMPARE(raw.value()->stream(f.streamId).value()->consumerNextSequence,beforeCursor.value()->consumerNextSequence);
    const auto installed=raw.value()->install("covered-operation","covered-installation",[]{return true;},"mono-operator");QVERIFY2(installed,installed?"":qPrintable(installed.error().diagnosticCode));QCOMPARE(installed.value().consumerNextSequence,quint64(6));
    int unknown=0;for(const auto &r:installed.value().states){QVERIFY(!r.state.synchronized);QVERIFY(r.state.indeterminate);if(!r.state.lastPoint)++unknown;}QCOMPARE(unknown,1);
    const auto receipt=raw.value()->installation(u"covered-installation");QVERIFY(receipt&&receipt.value());QCOMPARE(receipt.value()->consumerNextSequence,quint64(6));
    const auto replay=raw.value()->install("covered-operation","covered-installation",[]{return true;},"mono-operator");QVERIFY(replay);QCOMPARE(replay.value().consumerNextSequence,quint64(6));
    qInfo("Covered missing input persists without invented sample; healthy delay, exact recovery/install watermark and stale original receipt verified");
}
void MySqlRecoveryObservationTests::monoDelayTailAcknowledgementAndNonemptyCapture(){
    const auto c=monoConfig();if(!c.databaseName.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable migrated recovery-observations MySQL required");
    MonoSqlFixture f(c,"mono-delay");const auto rule=f.rule();QVERIFY2(f.configure({rule}),qPrintable(f.error));
    auto raw=MySqlRecoveryObservationRepository::connect(c,{});auto mono=MySqlObservationMonoRepository::connect(c,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(c,{});auto runtime=MySqlAlarmRuntimeRepository::connect(c,{});QVERIFY(raw&&mono&&anchors&&runtime);
    // A negotiated format upgrade creates a new capture, not just a new raw
    // stream under the previous capture's unique authoritative identity.
    const auto legacyStream=f.streamId+"-legacy";auto legacy=f.gap();legacy["schemaVersion"]=1;legacy.remove("fence");legacy["streamId"]=legacyStream;auto legacyContext=f.ctx();legacyContext["captureId"]=f.prefix+"-legacy-capture";legacyContext["monotonicEpoch"]=f.prefix+"-legacy-epoch";legacy["context"]=legacyContext;
    auto stopped=legacy;stopped["sequence"]="2";stopped["monotonicNanos"]="1";stopped["reason"]="captureStopped";const QJsonArray legacyRows{legacy,stopped};QVERIFY(raw.value()->persist(legacyStream,legacyRows));
    const QJsonArray baseline{f.gap(),f.observation(2,1,100,false),f.fence(3,1,100,0,0,{f.source(2,1,100)})};for(const auto &v:baseline)QVERIFY(R::record(v.toObject()));
    auto persisted=raw.value()->persist(f.streamId,baseline);QVERIFY2(persisted,persisted?"":qPrintable(persisted.error().diagnosticCode));QCOMPARE(persisted.value().nextSequence,quint64(4));
    const auto retainedLegacy=raw.value()->stream(legacyStream);QVERIFY(retainedLegacy&&retainedLegacy.value());QVERIFY(retainedLegacy.value()->captureClosed);QCOMPARE(retainedLegacy.value()->recordSchemaVersion,1);QCOMPARE(retainedLegacy.value()->nextSequence,quint64(3));QCOMPARE(raw.value()->read(legacyStream,0,100).value(),legacyRows);
    const auto duplicateStream=f.streamId+"-duplicate";auto duplicate=f.gap();duplicate["streamId"]=duplicateStream;QVERIFY(R::record(duplicate));const auto collision=raw.value()->persist(duplicateStream,{duplicate});QVERIFY(!collision);QCOMPARE(collision.error().diagnosticCode,QString("RECOVERY_OBSERVATION_STREAM_INSERT_MYSQL_1062"));const auto absent=raw.value()->stream(duplicateStream);QVERIFY(absent);QVERIFY(!absent.value());QCOMPARE(raw.value()->stream(f.streamId).value()->nextSequence,quint64(4));
    const auto first=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(1,4,1,100,{f.point(false,100)}));QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QVERIFY(first.value().boundToAnchor);QCOMPARE(first.value().checkpoint.states.size(),1);QVERIFY(!first.value().checkpoint.states[0].state.active);
    const QJsonArray occurrence{f.observation(4,2,200,true),f.fence(5,2,699,3,100,{f.source(4,2,200)}),f.fence(6,2,700,5,699,{f.source(4,2,200)})};QVERIFY(raw.value()->persist(f.streamId,occurrence));
    const auto consumed=mono.value()->consume(f.streamId,7,{2500,0});QVERIFY2(consumed,consumed?"":qPrintable(consumed.error().diagnosticCode));QCOMPARE(consumed.value().transitions.size(),1);QVERIFY(consumed.value().checkpoint.states[0].state.active);QCOMPARE(consumed.value().transitions[0].transition.kind,alarm::AlarmTransitionKind::Activated);
    const auto second=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(2,7,2,700,{f.point(true,200)}));QVERIFY2(second,second?"":qPrintable(second.error().diagnosticCode));QVERIFY(second.value().boundToAnchor);
    const auto boundaryPage=raw.value()->boundaries(f.projectId,f.nodeId,{},100);QVERIFY(boundaryPage);QCOMPARE(boundaryPage.value().size(),2);for(const auto &v:boundaryPage.value()){const auto b=v.toObject();QCOMPARE(b["timingPolicy"],QJsonValue("observationMonoV1"));QVERIFY(b["monoBound"].toBool());QCOMPARE(b["monoRuleCount"].toInt(),1);QVERIFY(b["rawPrefixPersisted"].toBool());}
    const auto isolated=raw.value()->isolate("mono-delay-operation",first.value().boundaryId,second.value().boundaryId,{3000,0},[]{return true;},"mono-operator");QVERIFY2(isolated,isolated?"":qPrintable(isolated.error().diagnosticCode));QVERIFY2(isolated.value().report.rulesComplete,qPrintable(isolated.value().report.blockers.join(',')));QVERIFY(isolated.value().report.monoCheckpoint);QCOMPARE(isolated.value().report.transitions.size(),1);QCOMPARE(QJsonDocument::fromJson(alarm::encodeObservationRecoveryReport(isolated.value().report))["schemaVersion"].toInt(),2);
    // Advance the actual durable 44 consumer after the frozen report endpoint.
    // Installation must replay this exact tail and merge a concurrently saved
    // acknowledgement; it cannot overwrite current state with the old endpoint.
    const QJsonArray tail{f.observation(7,3,800,false),f.fence(8,3,1100,6,700,{f.source(7,3,800)})};QVERIFY(raw.value()->persist(f.streamId,tail));const auto tailCommit=mono.value()->consume(f.streamId,9,{3001,0});QVERIFY2(tailCommit,tailCommit?"":qPrintable(tailCommit.error().diagnosticCode));QCOMPARE(tailCommit.value().transitions.size(),1);QCOMPARE(tailCommit.value().transitions[0].transition.kind,alarm::AlarmTransitionKind::Recovered);QVERIFY(!tailCommit.value().checkpoint.states[0].state.active);
    alarm::AlarmRuntimeProcessor::State loaded;int observerCalls=0;alarm::AlarmRuntimeProcessor processor(*runtime.value(),loaded,[&](const auto &,quint64){++observerCalls;});QVERIFY(processor.adoptObservationMono(tailCommit.value().checkpoint,[]{return true;}));QCOMPARE(observerCalls,0);
    QSemaphore started,acknowledged;std::atomic<int> checks{0};
    auto pending=std::async(std::launch::async,[&]{auto worker=MySqlRecoveryObservationRepository::connect(c,{});if(!worker)return DbResult<alarm::ObservationRecoveryInstallation>::failure(worker.error());return worker.value()->install("mono-delay-operation","mono-delay-installation",[&]{if(checks.fetch_add(1)==0){started.release();return acknowledged.tryAcquire(1,5000);}return true;},"mono-operator");});
    if(!started.tryAcquire(1,5000)){acknowledged.release();QFAIL("Mono installation did not reach its current authorization fence");}
    const auto &current=tailCommit.value().checkpoint.states[0];const auto confirmed=processor.acknowledge(rule,{current.state.occurrenceId,"mono-operator","mono-concurrent-ack",{3002,0}},current.state.rowVersion,[]{return true;});acknowledged.release();QVERIFY2(confirmed,confirmed?"":qPrintable(confirmed.error().diagnosticCode));
    const auto installed=pending.get();QVERIFY2(installed,installed?"":qPrintable(installed.error().diagnosticCode));QVERIFY(installed.value().monoCheckpoint);QCOMPARE(installed.value().catchUpFromSequence,quint64(7));QCOMPARE(installed.value().consumerNextSequence,quint64(9));QCOMPARE(installed.value().consumerRetainedFrom,quint64(4));QVERIFY(installed.value().states[0].state.acknowledged);QCOMPARE(installed.value().states[0].state.acknowledgementId,QString("mono-concurrent-ack"));QVERIFY(!installed.value().states[0].state.synchronized);QCOMPARE(installed.value().states[0].state.rowVersion,confirmed.value().state.rowVersion+1);
    QCryptographicHash commitments(QCryptographicHash::Sha256);for(const auto &v:tail)commitments.addData(alarm::observationMonoInputCommitment(v.toObject()));QCOMPARE(installed.value().catchUpInputSha256,commitments.result().toHex());
    const auto originalBytes=alarm::encodeObservationRecoveryInstallation(installed.value());QCOMPARE(QJsonDocument::fromJson(originalBytes)["schemaVersion"].toInt(),2);
    auto fresh=MySqlRecoveryObservationRepository::connect(c,{});QVERIFY(fresh);const auto receipt=fresh.value()->installation(u"mono-delay-installation");QVERIFY(receipt&&receipt.value());QCOMPARE(alarm::encodeObservationRecoveryInstallation(*receipt.value()),originalBytes);const auto consumer=fresh.value()->stream(f.streamId);QVERIFY(consumer&&consumer.value());QCOMPARE(consumer.value()->consumerNextSequence,quint64(9));QCOMPARE(consumer.value()->consumerInstallationId,QString("mono-delay-installation"));
    alarm::AlarmRuntimeProcessor::State recovering;alarm::AlarmRuntimeProcessor recovery(*runtime.value(),recovering,[&](const auto &,quint64){++observerCalls;});QVERIFY(!recovery.adoptRecoveryInstallation(installed.value(),[]{return false;}));const auto sameId=fresh.value()->install("mono-delay-operation","mono-delay-installation",[]{return true;},"mono-operator");QVERIFY(sameId);QCOMPARE(alarm::encodeObservationRecoveryInstallation(sameId.value()),originalBytes);QVERIFY(recovery.adoptCommittedInstallationCurrent(sameId.value(),[]{return true;}));QCOMPARE(observerCalls,0);QVERIFY(!recovering.machines.begin()->second->state().synchronized);
    // A later trustworthy boundary may advance SQL before retrying an already
    // completed installation handoff. The immutable receipt stays unchanged;
    // current adoption reads current SQL and never rolls back to old receipt rows.
    QVERIFY(raw.value()->persist(f.streamId,{f.fence(9,3,1200,8,1100,{f.source(7,3,800)})}));const auto resumed=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(3,10,3,1200,{f.point(false,800)}));QVERIFY2(resumed,resumed?"":qPrintable(resumed.error().diagnosticCode));QVERIFY(resumed.value().checkpoint.states[0].state.synchronized);QVERIFY(resumed.value().checkpoint.states[0].state.acknowledged);
    const auto completedAgain=fresh.value()->install("mono-delay-operation","mono-delay-installation",[]{return true;},"mono-operator");QVERIFY(completedAgain);QCOMPARE(alarm::encodeObservationRecoveryInstallation(completedAgain.value()),originalBytes);QVERIFY(!recovery.adoptRecoveryInstallation(completedAgain.value(),[]{return true;}));QVERIFY(recovery.adoptCommittedInstallationCurrent(completedAgain.value(),[]{return true;}));QCOMPARE(observerCalls,0);QCOMPARE(recovering.machines.begin()->second->state().rowVersion,resumed.value().checkpoint.states[0].state.rowVersion);QVERIFY(recovering.machines.begin()->second->state().synchronized);
    const auto history=runtime.value()->listTransitions(f.projectId,f.revisionId,rule.ruleId,100,0);QVERIFY(history);QCOMPARE(history.value().size(),3);QSet<QString> identities;for(const auto &r:history.value()){QVERIFY(!identities.contains(r.transition.transitionId));identities.insert(r.transition.transitionId);}QSqlQuery q(f.db);QVERIFY(q.exec("SELECT COUNT(*) FROM control_commands"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);q.finish();
    const auto head=mono.value()->head(f.streamId);QVERIFY(head&&head.value());std::optional<alarm::ObservationMonoCheckpoint> decodedHead;QVERIFY(project::ObservationMonoHeadPackageCodec::decode(project::ObservationMonoHeadPackageCodec::encode(*head.value()),project::ProjectPackageImportMode::BackupRestore,&decodedHead));QVERIFY(decodedHead);QVERIFY(project::ObservationMonoHeadPackageCodec::decode(project::ObservationMonoHeadPackageCodec::encode(*head.value()),project::ProjectPackageImportMode::Clone,&decodedHead));QVERIFY(!decodedHead);std::optional<alarm::ObservationMonoBoundary> decodedBoundary;QVERIFY(project::ObservationMonoBoundaryPackageCodec::decode(project::ObservationMonoBoundaryPackageCodec::encode(first.value()),project::ProjectPackageImportMode::BackupRestore,&decodedBoundary));QVERIFY(decodedBoundary&&decodedBoundary->boundToAnchor);
    auto snapshot=MySqlPackageSnapshotRepository::connect(c,{});QVERIFY(snapshot);project::PackageParticipantRegistry registry;QString packageError;QVERIFY(project::registerProductionPackageParticipants(&registry,&packageError));project::PackageRecoveryCatalogProjector catalog(registry);QHash<QString,int> counts;
    QString lastCaptureParticipant,captureSinkError;const auto captured=snapshot.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *why){lastCaptureParticipant=participant.toString();++counts[lastCaptureParticipant];const bool accepted=catalog.appendValidatedRecord(participant,bytes,why);if(!accepted)captureSinkError=lastCaptureParticipant+":"+(why?*why:QString{});return accepted;});QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode+"; last delivered participant="+lastCaptureParticipant+"; sink="+captureSinkError));for(const auto &id:{"alarm.observationMonoHeads","alarm.observationMonoBoundaries","alarm.recoveryObservationOperations","alarm.recoveryObservationInstallations"})QVERIFY(counts.value(id)>0);project::PackageRecoveryCatalog result;QVERIFY2(catalog.finish(quint32(captured.value().sourceSchemaVersion),true,&result,&packageError),qPrintable(packageError));
}
void MySqlRecoveryObservationTests::monoRuleFamiliesAndGaps(){
    const auto c=monoConfig();if(!c.databaseName.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable migrated recovery-observations MySQL required");
    MonoSqlFixture f(c,"mono-families");auto first=f.rule("first"),second=f.rule("second",true);first.activationDelayMillis=first.recoveryDelayMillis=second.activationDelayMillis=second.recoveryDelayMillis=0;
    auto combined=f.rule("combined");combined.kind=alarm::AlarmConditionKind::CrossPoint;combined.activationDelayMillis=combined.recoveryDelayMillis=100;combined.inputs={{first.ruleId,first.pointId,first.bindingId,first.channelId},{second.ruleId,second.pointId,second.bindingId,second.channelId}};
    auto target=first;target.ruleId=f.prefix+"-target";target.inhibition=alarm::AlarmInhibition{second.ruleId,second.pointId,second.bindingId,second.channelId};
    auto heartbeat=f.rule("heartbeat");heartbeat.kind=alarm::AlarmConditionKind::HeartbeatTimeout;heartbeat.recoveryDelayMillis=0;
    QVERIFY2(f.configure({first,second,combined,target,heartbeat},true),qPrintable(f.error));auto raw=MySqlRecoveryObservationRepository::connect(c,{});auto mono=MySqlObservationMonoRepository::connect(c,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(c,{});QVERIFY(raw&&mono&&anchors);
    QVERIFY(raw.value()->persist(f.streamId,{f.gap(),f.observation(2,1,100,false),f.observation(3,2,100,false,true),f.fence(4,2,100,0,0,{f.source(2,1,100),f.source(3,2,100,true)})}));const auto start=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(1,5,2,100,{f.point(false,100),f.point(false,100,true)}));QVERIFY2(start,start?"":qPrintable(start.error().diagnosticCode));QCOMPARE(start.value().checkpoint.states.size(),5);
    QVERIFY(raw.value()->persist(f.streamId,{f.observation(5,3,200,true),f.observation(6,4,200,true,true),f.fence(7,4,300,4,100,{f.source(5,3,200),f.source(6,4,200,true)}),f.fence(8,4,700,7,300,{f.source(5,3,200),f.source(6,4,200,true)})}));
    const auto active=mono.value()->consume(f.streamId,9,{4000,0});QVERIFY2(active,active?"":qPrintable(active.error().diagnosticCode));const auto find=[&](const alarm::ObservationMonoCheckpoint &cp,QStringView id)->const alarm::AlarmRuntimeRecord*{for(const auto &r:cp.states)if(r.rule.ruleId==id)return &r;return nullptr;};const auto *crossState=find(active.value().checkpoint,combined.ruleId),*heartState=find(active.value().checkpoint,heartbeat.ruleId),*targetState=find(active.value().checkpoint,target.ruleId),*gateState=find(active.value().checkpoint,second.ruleId);QVERIFY(crossState&&heartState&&targetState&&gateState);QVERIFY(crossState->state.active);QVERIFY(heartState->state.active);QCOMPARE(alarm::evaluateAlarmInhibition(targetState->rule,targetState->state,&gateState->rule,&gateState->state),alarm::AlarmInhibitionStatus::Suppressed);
    QVERIFY(raw.value()->persist(f.streamId,{f.fence(9,4,800,8,700,{f.source(5,3,200),f.source(6,4,200,true)}),f.fence(10,4,1300,9,800,{f.source(5,3,200),f.source(6,4,200,true)}),f.observation(11,5,1400,false),f.observation(12,6,1400,false,true),f.fence(13,6,1500,10,1300,{f.source(11,5,1400),f.source(12,6,1400,true)})}));
    const auto recovered=mono.value()->consume(f.streamId,14,{4001,0});QVERIFY2(recovered,recovered?"":qPrintable(recovered.error().diagnosticCode));for(const auto &r:recovered.value().checkpoint.states){QVERIFY(!r.state.indeterminate);QVERIFY(!r.state.active);}
    const auto finish=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(2,14,6,1500,{f.point(false,1400),f.point(false,1400,true)}));QVERIFY2(finish,finish?"":qPrintable(finish.error().diagnosticCode));const auto isolated=raw.value()->isolate("mono-family-operation",start.value().boundaryId,finish.value().boundaryId,{5000,0},[]{return true;},"mono-operator");QVERIFY2(isolated,isolated?"":qPrintable(isolated.error().diagnosticCode));QVERIFY(isolated.value().report.rulesComplete);QCOMPARE(isolated.value().report.states.size(),5);for(const auto &rule:{first,second,combined,target,heartbeat})for(const auto kind:{alarm::AlarmTransitionKind::Activated,alarm::AlarmTransitionKind::Recovered})QVERIFY(std::any_of(isolated.value().report.transitions.cbegin(),isolated.value().report.transitions.cend(),[&](const auto &t){return t.rule.ruleId==rule.ruleId&&t.transition.kind==kind;}));
    const auto installed=raw.value()->install("mono-family-operation","mono-family-installation",[]{return true;},"mono-operator");QVERIFY2(installed,installed?"":qPrintable(installed.error().diagnosticCode));QVERIFY(installed.value().monoCheckpoint);QCOMPARE(installed.value().states.size(),5);
    // Persist rejects regressing raw2 time before it can alter the durable head.
    const auto bad=f.fence(14,6,1499,13,1500,{f.source(11,5,1400),f.source(12,6,1400,true)});const auto invalidRecord=raw.value()->persist(f.streamId,{bad});QVERIFY(!invalidRecord);QCOMPARE(invalidRecord.error().diagnosticCode,QString("RECOVERY_OBSERVATION_RECORD_INVALID"));
    const auto wrongChain=raw.value()->persist(f.streamId,{f.fence(14,6,1600,10,1300,{f.source(11,5,1400),f.source(12,6,1400,true)})});QVERIFY(!wrongChain);QCOMPARE(wrongChain.error().diagnosticCode,QString("RECOVERY_OBSERVATION_FENCE_CHAIN_MISMATCH"));
    const auto oldSource=raw.value()->persist(f.streamId,{f.fence(14,6,1600,13,1500,{f.source(5,3,200),f.source(12,6,1400,true)})});QVERIFY(!oldSource);QCOMPARE(oldSource.error().diagnosticCode,QString("RECOVERY_OBSERVATION_FENCE_SOURCE_MISMATCH"));QCOMPARE(raw.value()->stream(f.streamId).value()->nextSequence,quint64(14));
    // A real channel outage makes value/heartbeat rules on that channel
    // indeterminate. Keep its published scope separate so this positive
    // connection-only interval never launders an intermediate unknown value.
    MonoSqlFixture connectionFixture(c,"mono-channel");auto channel=connectionFixture.rule("channel-lost");channel.kind=alarm::AlarmConditionKind::ChannelConnectionLost;channel.recoveryDelayMillis=0;QVERIFY2(connectionFixture.configure({channel}),qPrintable(connectionFixture.error));
    QVERIFY(raw.value()->persist(connectionFixture.streamId,{connectionFixture.gap(),connectionFixture.observation(2,1,100,false),connectionFixture.fence(3,1,100,0,0,{connectionFixture.source(2,1,100)})}));const auto channelStart=connectionFixture.capture(*raw.value(),*mono.value(),*anchors.value(),connectionFixture.anchor(1,4,1,100,{connectionFixture.point(false,100)}));QVERIFY2(channelStart,channelStart?"":qPrintable(channelStart.error().diagnosticCode));
    QVERIFY(raw.value()->persist(connectionFixture.streamId,{connectionFixture.fence(4,1,200,3,100,{connectionFixture.source(2,1,100)},"disconnected"),connectionFixture.fence(5,1,700,4,200,{connectionFixture.source(2,1,100)},"disconnected"),connectionFixture.fence(6,1,800,5,700,{connectionFixture.source(2,1,100)})}));const auto channelConsumed=mono.value()->consume(connectionFixture.streamId,7,{4100,0});QVERIFY2(channelConsumed,channelConsumed?"":qPrintable(channelConsumed.error().diagnosticCode));QCOMPARE(channelConsumed.value().transitions.size(),2);QVERIFY(!channelConsumed.value().checkpoint.states[0].state.active);QVERIFY(!channelConsumed.value().checkpoint.states[0].state.indeterminate);
    const auto channelEnd=connectionFixture.capture(*raw.value(),*mono.value(),*anchors.value(),connectionFixture.anchor(2,7,1,800,{connectionFixture.point(false,100)}));QVERIFY2(channelEnd,channelEnd?"":qPrintable(channelEnd.error().diagnosticCode));const auto channelOperation=raw.value()->isolate("mono-channel-operation",channelStart.value().boundaryId,channelEnd.value().boundaryId,{5100,0},[]{return true;},"mono-operator");QVERIFY2(channelOperation,channelOperation?"":qPrintable(channelOperation.error().diagnosticCode));QVERIFY2(channelOperation.value().report.rulesComplete,qPrintable(channelOperation.value().report.blockers.join(',')));QCOMPARE(channelOperation.value().report.transitions.size(),2);const auto channelInstalled=raw.value()->install("mono-channel-operation","mono-channel-installation",[]{return true;},"mono-operator");QVERIFY2(channelInstalled,channelInstalled?"":qPrintable(channelInstalled.error().diagnosticCode));QVERIFY(channelInstalled.value().monoCheckpoint);
}
void MySqlRecoveryObservationTests::monoRetentionAndFreshCaptureFromCompleteCheckpoint(){
    const auto c=monoConfig();if(!c.databaseName.startsWith("powercommscada_recovery_observations_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable migrated recovery-observations MySQL required");
    // The preceding real Repository case owns this complete published fixture.
    // Only the raw prefix's admission age changes; payload, source time, hashes,
    // actual consumer positions and all bound recovery evidence remain intact.
    MonoSqlFixture f(c,"mono-delay");QVERIFY(f.db.open("root",{}));f.definitions={f.rule()};auto retention=MySqlRetentionTaskRepository::connect(c,{});auto raw=MySqlRecoveryObservationRepository::connect(c,{});auto mono=MySqlObservationMonoRepository::connect(c,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(c,{});QVERIFY(retention&&raw&&mono&&anchors);
    const auto before=mono.value()->head(f.streamId);QVERIFY(before&&before.value());QCOMPARE(before.value()->nextSequence,quint64(10));QVERIFY(before.value()->states[0].state.synchronized);QVERIFY(before.value()->states[0].state.acknowledged);
    QSqlQuery q(f.db);q.prepare("UPDATE recovery_observation_inputs SET retention_received_at=UTC_TIMESTAMP(6)-INTERVAL 2 DAY WHERE stream_id=? AND sequence<9");q.addBindValue(f.streamId);QVERIFY(q.exec());QCOMPARE(q.numRowsAffected(),qint64(8));q.finish();
    const history::RetentionTarget target{"recoveryObservations",f.projectId,{},f.nodeId,f.streamId};const history::HistoryRetentionAuthorizer authorize=[](){return history::HistoryRetentionAuthorization{"mono-operator","3c31f672-8c06-4417-87a7-1cf5748c5d84",1,true};};
    const auto configured=retention.value()->configure(target,1,true,1,1000,authorize,"mono-retention-policy");QVERIFY2(configured,configured?"":qPrintable(configured.error().diagnosticCode));QVERIFY(retention.value()->pin("mono-retention-protected-interval",target,"observationRecovery","mono-prefix-owner",QJsonValue("4"),QJsonValue("7")));
    const auto blockedInspect=retention.value()->inspect(target);QVERIFY(blockedInspect);QVERIFY(blockedInspect.value()["blockers"].toArray().contains("FIXED_READ_OR_RECOVERY_INTERVAL"));QVERIFY(!blockedInspect.value()["cleanupEligible"].toBool());
    const auto created=retention.value()->create("mono-retention-task",target,2,authorize);QVERIFY(created);auto task=created.value();const auto version=[](const QJsonObject &body){return body["record"].toObject()["rowVersion"].toString().toULongLong();};
    auto changed=retention.value()->transition(f.projectId,u"mono-retention-task",u"start",version(task),authorize,"mono-retention-start");QVERIFY(changed);task=changed.value();const auto protectedChunk=retention.value()->prepareChunk(f.projectId,u"mono-retention-task",version(task),authorize);QVERIFY(protectedChunk);QCOMPARE(protectedChunk.value()["record"].toObject()["payload"].toObject()["state"],QJsonValue("blocked"));QVERIFY(protectedChunk.value()["activeChunk"].isNull());
    QVERIFY(retention.value()->releasePin(u"mono-retention-protected-interval",u"mono-prefix-owner"));changed=retention.value()->transition(f.projectId,u"mono-retention-task",u"resume",version(protectedChunk.value()),authorize,"mono-retention-resume");QVERIFY(changed);task=changed.value();
    // Resume persists a new rate boundary even when no chunk was prepared.
    // Read that exact task back and wait for its boundary; do not change SQL
    // timestamps or repeatedly submit prepare while the task is rate-limited.
    const auto resumedTask=retention.value()->task(f.projectId,u"mono-retention-task");QVERIFY(resumedTask);QCOMPARE(version(resumedTask.value()),version(task));task=resumedTask.value();
    const auto nextEligibleAt=QDateTime::fromString(task.value("record").toObject().value("payload").toObject().value("nextEligibleAt").toString(),Qt::ISODateWithMs);
    QVERIFY(nextEligibleAt.isValid());QVERIFY2(QDateTime::currentDateTimeUtc().msecsTo(nextEligibleAt)<=5000,"Persisted retention rate boundary exceeded the fixture's five-second wait budget");
    QTRY_VERIFY_WITH_TIMEOUT(QDateTime::currentDateTimeUtc()>=nextEligibleAt,5000);
    const auto prepared=retention.value()->prepareChunk(f.projectId,u"mono-retention-task",version(task),authorize);QVERIFY2(prepared,prepared?"":qPrintable(prepared.error().diagnosticCode));const auto chunk=prepared.value()["activeChunk"].toObject();QVERIFY2(!chunk.isEmpty(),qPrintable(QString::fromUtf8(QJsonDocument(prepared.value()).toJson(QJsonDocument::Compact))));const auto payload=chunk["payload"].toObject();QCOMPARE(payload["from"],QJsonValue("1"));QCOMPARE(payload["through"],QJsonValue("9"));QCOMPARE(payload["candidateCount"],QJsonValue("8"));
    const auto committed=retention.value()->commitChunk(f.projectId,u"mono-retention-task",chunk["recordId"].toString(),authorize);QVERIFY2(committed,committed?"":qPrintable(committed.error().diagnosticCode));const auto inspect=retention.value()->inspect(target);QVERIFY(inspect);QCOMPARE(inspect.value()["head"].toObject()["payload"].toObject()["retainedFrom"],QJsonValue("9"));QCOMPARE(inspect.value()["dependencies"].toObject()["retainedFrom"],QJsonValue("9"));
    auto reopened=MySqlRecoveryObservationRepository::connect(c,{});auto newMono=MySqlObservationMonoRepository::connect(c,{});QVERIFY(reopened&&newMono);const auto gap=reopened.value()->read(f.streamId,0,100);QVERIFY(!gap);QCOMPARE(gap.error().diagnosticCode,QString("OBSERVATION_RETAINED_INPUT_GAP"));const auto tail=reopened.value()->read(f.streamId,8,100);QVERIFY(tail);QCOMPARE(tail.value().size(),1);QCOMPARE(tail.value()[0].toObject()["sequence"],QJsonValue("9"));
    // The original point update is sequence7 and has now been deleted. Marking
    // SQL state stale through the real runtime port requires a fresh capture
    // from the complete durable checkpoint and newly buffered raw tail. The
    // deleted-prefix leaf only authenticates the removed original point; it
    // never supplies a reducer input or substitutes a value for the checkpoint.
    auto runtime=MySqlAlarmRuntimeRepository::connect(c,{});QVERIFY(runtime);alarm::AlarmRuntimeProcessor::State state;int observerCalls=0;alarm::AlarmRuntimeProcessor processor(*runtime.value(),state,[&](const auto &,quint64){++observerCalls;});QVERIFY(processor.adoptObservationMono(*before.value(),[]{return true;}));QVERIFY(processor.markStale(f.projectId,f.nodeId));
    QVERIFY(reopened.value()->persist(f.streamId,{f.fence(10,3,1300,9,1200,{f.source(7,3,800)})}));const auto fresh=f.capture(*reopened.value(),*newMono.value(),*anchors.value(),f.anchor(4,11,3,1300,{f.point(false,800)}));QVERIFY2(fresh,fresh?"":qPrintable(fresh.error().diagnosticCode));QVERIFY(fresh.value().boundToAnchor);QVERIFY(fresh.value().checkpoint.states[0].state.synchronized);QVERIFY(fresh.value().checkpoint.states[0].state.acknowledged);QCOMPARE(observerCalls,0);
    auto snapshot=MySqlPackageSnapshotRepository::connect(c,{});QVERIFY(snapshot);project::PackageParticipantRegistry registry;QString error;QVERIFY(project::registerProductionPackageParticipants(&registry,&error));project::PackageRecoveryCatalogProjector projector(registry);QHash<QString,int> counts;QString lastCaptureParticipant,captureSinkError;const auto capture=snapshot.value()->captureInstance([&](QStringView id,QByteArrayView bytes,QString *why){lastCaptureParticipant=id.toString();++counts[lastCaptureParticipant];const bool accepted=projector.appendValidatedRecord(id,bytes,why);if(!accepted)captureSinkError=lastCaptureParticipant+":"+(why?*why:QString{});return accepted;});QVERIFY2(capture,capture?"":qPrintable(capture.error().diagnosticCode+"; last delivered participant="+lastCaptureParticipant+"; sink="+captureSinkError));QVERIFY(counts.value("history.retentionTasks")>0);QVERIFY(counts.value("alarm.observationMonoHeads")>0);QVERIFY(counts.value("alarm.observationMonoBoundaries")>0);project::PackageRecoveryCatalog catalog;QVERIFY2(projector.finish(quint32(capture.value().sourceSchemaVersion),true,&catalog,&error),qPrintable(error));
}
void MySqlRecoveryObservationTests::monoRawCommitUnknownRequiresFreshConnection(){
    const auto direct=monoConfig();const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT");if(!direct.databaseName.startsWith("powercommscada_recovery_observations_")||!proxy)QSKIP("Explicit disposable raw2 COMMIT proxy required");const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE")=="after_commit";
    MonoSqlFixture f(direct,committed?"mono-raw-after":"mono-raw-before");QVERIFY2(f.configure({f.rule()}),qPrintable(f.error));const QJsonArray records{f.gap(),f.observation(2,1,100,false),f.fence(3,1,100,0,0,{f.source(2,1,100)})};auto proxied=direct;proxied.port=quint16(proxy);auto connection=MySqlRecoveryObservationRepository::connect(proxied,{});QVERIFY(connection);const auto outcome=connection.value()->persist(f.streamId,records);QVERIFY(!outcome);QCOMPARE(outcome.error().code,DbErrorCode::CommitResultUnknown);QVERIFY(!connection.value()->stream(f.streamId));
    auto fresh=MySqlRecoveryObservationRepository::connect(direct,{});QVERIFY(fresh);const auto old=fresh.value()->stream(f.streamId);QVERIFY(old);QCOMPARE(bool(old.value()),committed);const auto retry=fresh.value()->persist(f.streamId,records);QVERIFY(retry);QCOMPARE(retry.value().nextSequence,quint64(4));QCOMPARE(fresh.value()->read(f.streamId,0,100).value(),records);
    auto mono=MySqlObservationMonoRepository::connect(direct,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(direct,{});QVERIFY(mono&&anchors);const auto bound=f.capture(*fresh.value(),*mono.value(),*anchors.value(),f.anchor(1,4,1,100,{f.point(false,100)}));QVERIFY2(bound,bound?"":qPrintable(bound.error().diagnosticCode));QVERIFY(bound.value().boundToAnchor);
}
void MySqlRecoveryObservationTests::monoInstallationCommitUnknownUsesOriginalReceipt(){
    const auto direct=monoConfig();const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT");if(!direct.databaseName.startsWith("powercommscada_recovery_observations_")||!proxy)QSKIP("Explicit disposable mono installation COMMIT proxy required");const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE")=="after_commit";
    MonoSqlFixture f(direct,committed?"mono-install-after":"mono-install-before");QVERIFY2(f.configure({f.rule()}),qPrintable(f.error));auto raw=MySqlRecoveryObservationRepository::connect(direct,{});auto mono=MySqlObservationMonoRepository::connect(direct,{});auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(direct,{});QVERIFY(raw&&mono&&anchors);
    QVERIFY(raw.value()->persist(f.streamId,{f.gap(),f.observation(2,1,100,false),f.fence(3,1,100,0,0,{f.source(2,1,100)})}));const auto first=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(1,4,1,100,{f.point(false,100)}));QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QVERIFY(raw.value()->persist(f.streamId,{f.observation(4,2,200,true),f.fence(5,2,700,3,100,{f.source(4,2,200)})}));const auto consume=mono.value()->consume(f.streamId,6,{4000,0});QVERIFY2(consume,consume?"":qPrintable(consume.error().diagnosticCode));const auto second=f.capture(*raw.value(),*mono.value(),*anchors.value(),f.anchor(2,6,2,700,{f.point(true,200)}));QVERIFY2(second,second?"":qPrintable(second.error().diagnosticCode));
    const auto operation=f.prefix+"-operation",installation=f.prefix+"-installation";const auto isolated=raw.value()->isolate(operation,first.value().boundaryId,second.value().boundaryId,{5000,0},[]{return true;},"mono-operator");QVERIFY2(isolated,isolated?"":qPrintable(isolated.error().diagnosticCode));QVERIFY(isolated.value().report.monoCheckpoint);
    auto proxied=direct;proxied.port=quint16(proxy);auto connection=MySqlRecoveryObservationRepository::connect(proxied,{});QVERIFY(connection);const auto outcome=connection.value()->install(operation,installation,[]{return true;},"mono-operator");QVERIFY(!outcome);QCOMPARE(outcome.error().code,DbErrorCode::CommitResultUnknown);QVERIFY(!connection.value()->installation(installation));
    auto fresh=MySqlRecoveryObservationRepository::connect(direct,{});QVERIFY(fresh);const auto receipt=fresh.value()->installation(installation);QVERIFY(receipt);QCOMPARE(bool(receipt.value()),committed);const auto position=fresh.value()->stream(f.streamId);QVERIFY(position&&position.value());QCOMPARE(position.value()->consumerNextSequence,committed?quint64(6):quint64(0));const auto retried=fresh.value()->install(operation,installation,[]{return true;},"mono-operator");QVERIFY2(retried,retried?"":qPrintable(retried.error().diagnosticCode));QVERIFY(retried.value().monoCheckpoint);QCOMPARE(retried.value().consumerNextSequence,quint64(6));if(receipt.value())QCOMPARE(alarm::encodeObservationRecoveryInstallation(retried.value()),alarm::encodeObservationRecoveryInstallation(*receipt.value()));
    auto runtime=MySqlAlarmRuntimeRepository::connect(direct,{});QVERIFY(runtime);alarm::AlarmRuntimeProcessor::State state;int outputs=0;alarm::AlarmRuntimeProcessor processor(*runtime.value(),state,[&](const auto &,quint64){++outputs;});QVERIFY(processor.adoptCommittedInstallationCurrent(retried.value(),[]{return true;}));QCOMPARE(outputs,0);QSqlQuery q(f.db);q.prepare("SELECT COUNT(*) FROM iam_administration_audit WHERE action='alarm.recovery.install' AND subject_id=?");q.addBindValue(installation);QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),1);
}
QTEST_GUILESS_MAIN(MySqlRecoveryObservationTests)
#include "test_mysql_recovery_observations.moc"
