#include "powercommscada/persistence/mysql/MySqlStatisticsRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include <QTest>
#include "../../server/persistence/adapters/mysql/src/infrastructure/EquipmentPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/StatisticsPackageCodec.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
using namespace powercommscada;
using namespace persistence::mysql;
using namespace statistics;
namespace {
constexpr qint64 Second=1000000000;
equipment::EquipmentDirectory makeDirectory(){
    equipment::EquipmentDirectory d;d.projectId="statistics-p";d.stations.append({"station","站","",""});
    equipment::Equipment e;e.equipmentId="pump";e.stationId="station";e.category="pump";e.name="泵";
    e.pointSlots={{"run","运行",{equipment::PointSemantic::SinglePoint},"",false},{"fault","故障",{equipment::PointSemantic::SinglePoint},"",false}};
    e.pointBindings={{"b-run","run","run"},{"b-fault","fault","fault"}};
    e.runtimeStatistics=equipment::RuntimeStatisticsConfig{true,{"run","singlePoint",{true},{false}},equipment::RuntimeStatisticsSignal{"fault","singlePoint",{true},{false}}};d.equipment.append(e);
    return d;
}
Plan makePlan(){
    const auto d=makeDirectory();
    QHash<QString,QVector<Source>> sources;
    for(const auto &point:{QStringLiteral("run"),QStringLiteral("fault")})sources[point]={{point,"input-"+point,"node","channel","singlePoint",true,true,true}};
    Plan p;QString error;if(!compilePlan(d,"statistics-r",sources,&p,&error))qFatal("%s",qPrintable(error));return p;
}
EvidenceRecord record(InputKind kind,quint64 seq,int sec,QString point={},bool active=false){
    EvidenceRecord r;r.input.kind=kind;r.input.sequence=seq;r.input.epoch="epoch";r.input.utcNanos=qint64(sec)*Second;r.input.monotonicNanos=quint64(sec)*Second;
    r.input.quality.validity=realtime::Validity::Good;r.input.quality.freshness=realtime::Freshness::Fresh;
    if(!point.isEmpty()){r.pointId=point;r.channelId="channel";r.bindingId="input-"+point;r.input.sourceGeneration=1;r.input.value={{"kind","singlePoint"},{"value",active}};}return r;
}
EvidenceBatch batch(const Plan &p,QVector<EvidenceRecord> records){return {p.projectId,p.revisionId,"node","stream","epoch",p.sha256,std::move(records)};}
}
class MySqlStatisticsTest : public QObject {
    Q_OBJECT
    MySqlProbeConfig config; QSqlDatabase sql; Plan p=makePlan();
private slots:
    void initTestCase(){
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_statistics_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable statistics MySQL required");
        config.host="127.0.0.1";config.port=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT");config.databaseName=database;config.username="root";
        config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);
        MySqlMigrationOptions options;options.connection=config;options.actor="statistics-test";options.backupConfirmed=true;
        const auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));
        QCOMPARE(applied.value().versionAfter,quint64(migrations.value().last().logicalVersion));
        sql=QSqlDatabase::addDatabase("QMYSQL","statistics-test");sql.setHostName(config.host);sql.setPort(config.port);sql.setDatabaseName(database);QVERIFY(sql.open("root",{}));
    }
    void publicationRemainsClosedUntilTheRuntimeIsInstalled(){
        QSqlQuery q(sql);
        QVERIFY(q.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('statistics-p','隔离统计测试','pending_activation',1,NOW(),NOW())"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('statistics-r','statistics-p',1,'draft','statistics',1,NOW(),NOW())"));
        q.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES('statistics-r',1,?)");q.addBindValue(equipment::encodeEquipmentDirectory(makeDirectory()));QVERIFY(q.exec());
        QVERIFY(sql.transaction());auto rejected=validateEquipmentReferences(sql,u"statistics-p",u"statistics-r");
        QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("EQUIPMENT_STATISTICS_RUNTIME_UNAVAILABLE"));QVERIFY(sql.rollback());
        QVERIFY(q.exec("DELETE FROM project_equipment_directories WHERE revision_id='statistics-r'"));
        QVERIFY(sql.transaction());QVERIFY(validateEquipmentReferences(sql,u"statistics-p",u"statistics-r"));QVERIFY(sql.rollback());
    }
    void replayAndRestartAreExactlyOnce(){
        auto repo=MySqlStatisticsRepository::connect(config,{});QVERIFY(repo);
        auto begun=repo.value()->begin(p,"replay",0);QVERIFY(begun);QCOMPARE(begun.value().rowVersion,1ULL);
        QVERIFY(repo.value()->begin(p,"replay",0));QVERIFY(!repo.value()->begin(p,"replay",Second));
        auto first=batch(p,{record(InputKind::Baseline,1,0,"run"),record(InputKind::Baseline,2,0,"fault")});
        auto committed=repo.value()->commit(p,"replay",first,1);QVERIFY2(committed,committed?"":qPrintable(committed.error().diagnosticCode));QCOMPARE(committed.value().rowVersion,2ULL);
        auto replay=repo.value()->commit(p,"replay",first,1);QVERIFY(replay);QVERIFY(replay.value().replayed);
        auto next=batch(p,{record(InputKind::Observation,3,10,"run",true),record(InputKind::Observation,4,20,"fault",true),record(InputKind::Fence,5,30)});
        QVERIFY(!repo.value()->commit(p,"replay",next,1));auto saved=repo.value()->commit(p,"replay",next,2);QVERIFY(saved);
        repo=MySqlStatisticsRepository::connect(config,{});QVERIFY(repo);
        auto original=repo.value()->receipt(p.projectId,u"replay",u"node",u"stream",1);QVERIFY(original&&original.value());QCOMPARE(original.value()->rowVersion,2ULL);
        replay=repo.value()->commit(p,"replay",first,1);QVERIFY(replay);QVERIFY(replay.value().replayed);
        auto conflict=first;conflict.records[0].input.value["value"]=true;QVERIFY(!repo.value()->commit(p,"replay",conflict,1));
        auto totals=repo.value()->totals(p.projectId,{"pump"},{},{});QVERIFY2(totals,totals?"":qPrintable(totals.error().diagnosticCode));QCOMPARE(totals.value().size(),2);
        for(auto item:totals.value()){const auto o=item.toObject();QCOMPARE(o["activations"].toString(),QStringLiteral("1"));QCOMPARE(o["unknownNanos"].toString(),QStringLiteral("0"));
            QCOMPARE(o["activeNanos"].toString(),QString::number((o["role"]=="running"?20:10)*Second));}
        // A later verified raw fence resumes this exact stream. Merely loading
        // a checkpoint does not advance time or make a restored device current.
        auto state=repo.value()->find(p.projectId,u"replay");QVERIFY(state&&state.value());QCOMPARE(state.value()->rowVersion,3ULL);
        QVERIFY(repo.value()->commit(p,"replay",batch(p,{record(InputKind::Fence,6,40)}),3));
        QSqlQuery q(sql);QVERIFY(q.exec("SELECT COUNT(*) FROM equipment_statistics_intervals WHERE run_id='replay'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),4);
    }
    void lateDatabaseFailureRollsBackEveryProjection(){
        auto repo=MySqlStatisticsRepository::connect(config,{});QVERIFY(repo);QVERIFY(repo.value()->begin(p,"failure",0));
        QVERIFY(repo.value()->commit(p,"failure",batch(p,{record(InputKind::Baseline,1,0,"run"),record(InputKind::Baseline,2,0,"fault")}),1));
        auto before=repo.value()->totals(p.projectId,{"pump"},{},{});QVERIFY2(before,before?"":qPrintable(before.error().diagnosticCode));
        QSqlQuery q(sql);QVERIFY2(q.exec("CREATE TRIGGER statistics_fail BEFORE INSERT ON equipment_statistics_batches FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected statistics rollback'"),qPrintable(q.lastError().text()));
        auto change=batch(p,{record(InputKind::Observation,3,10,"run",true),record(InputKind::Fence,4,20)});
        QVERIFY(!repo.value()->commit(p,"failure",change,2));
        auto state=repo.value()->find(p.projectId,u"failure");QVERIFY(state&&state.value());QCOMPARE(state.value()->rowVersion,2ULL);
        auto receipt=repo.value()->receipt(p.projectId,u"failure",u"node",u"stream",3);QVERIFY(receipt);QVERIFY(!receipt.value());
        auto after=repo.value()->totals(p.projectId,{"pump"},{},{});QVERIFY(after);QCOMPARE(after.value(),before.value());
        QVERIFY(q.exec("SELECT COUNT(*) FROM equipment_statistics_intervals WHERE run_id='failure'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);
        QVERIFY(q.exec("DROP TRIGGER statistics_fail"));QVERIFY(repo.value()->commit(p,"failure",change,2));
    }
    void queryBoundsAndUnknownCoverage(){
        auto repo=MySqlStatisticsRepository::connect(config,{});QVERIFY(repo);QVERIFY(repo.value()->begin(p,"unknown",0));
        auto first=batch(p,{record(InputKind::Baseline,1,0,"run"),record(InputKind::Baseline,2,0,"fault"),record(InputKind::Fence,3,10)});QVERIFY(repo.value()->commit(p,"unknown",first,1));
        auto loss=record(InputKind::Unavailable,4,10);loss.channelId="channel";loss.input.reason="channelDisconnected";
        QVERIFY(repo.value()->commit(p,"unknown",batch(p,{loss,record(InputKind::Fence,5,30)}),2));
        auto totals=repo.value()->totals(p.projectId,{"pump"},QDate(1970,1,1),QDate(1970,1,1));QVERIFY2(totals,totals?"":qPrintable(totals.error().diagnosticCode));
        for(auto item:totals.value()){const auto o=item.toObject();QCOMPARE(o["unknownNanos"].toString(),QString::number(20*Second));QVERIFY(o["confirmedCountsOnly"].toBool());}
        QVERIFY(!repo.value()->totals(p.projectId,{"pump"},QDate(1970,1,1),QDate(1970,2,1)));
        QVERIFY(!repo.value()->totals(p.projectId,{"pump","pump"},{},{}));
        QStringList ids;for(int i=0;i<101;++i)ids.append("p"+QString::number(i));QVERIFY(!repo.value()->totals(p.projectId,ids,{},{}));
    }
    void completeBackupIncludesStatisticsOnlyInBackupMode(){
        auto capture=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(capture);QMap<QString,int> counts;
        auto result=capture.value()->captureInstance([&](QStringView id,QByteArrayView raw,QString *){
            if(!id.startsWith(u"statistics."))return true;
            ++counts[id.toString()];std::optional<QJsonObject> record;
            if(!project::StatisticsPackageCodec::decode(id.mid(11),raw,project::ProjectPackageImportMode::BackupRestore,&record)||!record)return false;
            return project::StatisticsPackageCodec::decode(id.mid(11),raw,project::ProjectPackageImportMode::Clone,&record)&&!record;
        });
        QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));
        for(const auto &kind:project::StatisticsPackageCodec::kinds())QVERIFY2(counts["statistics."+kind]>0,qPrintable(kind));
    }
    void cleanupTestCase(){sql.close();sql={};QSqlDatabase::removeDatabase("statistics-test");}
};
QTEST_GUILESS_MAIN(MySqlStatisticsTest)
#include "test_mysql_statistics.moc"
