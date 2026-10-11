#include "infrastructure/storagepolicy.h"
#include "infrastructure/repositories/private/SqliteStoragePolicy.h"
#include "application/storageautomaintenance.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <memory>

using PowerCommForwarder::StoragePolicy;

class StoragePolicyTests : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> directory;
    QSqlDatabase db;
    QString connection;
    const QDateTime at = QDateTime::fromString("2026-10-04T12:00:00.000Z", Qt::ISODateWithMs);
    bool sql(const QString &text) { QSqlQuery q(db); return q.exec(text); }
    QVariant scalar(const QString &text) { QSqlQuery q(db); if (!q.exec(text) || !q.next()) return {}; return q.value(0); }
    bool prepare() {
        QString error;
        if (!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)) return false;
        return sql("INSERT INTO metadata(key,value) VALUES('draft','10')");
    }
    bool seed() {
        for (int i = 1; i <= 10; ++i) {
            QSqlQuery q(db); q.prepare("INSERT INTO revisions(id,project,sha256,status,created_at) VALUES(?,x'7b7d','unchanged','draft','2026-10-04T12:00:00.000Z')");
            q.addBindValue(i); if (!q.exec()) return false;
        }
        return sql("INSERT INTO metadata(key,value) VALUES('active','4'),('previous','3'),('validated','5')")
            && sql("INSERT INTO operations(id,revision,state,error,created_at) VALUES('run','1','running','','2020-01-01T00:00:00.000Z'),('unknown','2','paused','','2020-01-01T00:00:00.000Z'),('old1','7','succeeded','','2020-01-01T00:00:00.000Z'),('old2','8','failed','','2020-01-01T00:00:00.000Z'),('new1','8','succeeded','','2026-10-04T12:00:00.000Z'),('new2','8','failed','','2026-10-04T12:00:00.000Z')")
            && sql("INSERT INTO import_history(job_id,revision,provenance,created_at) VALUES('old',7,x'7b7d','2020-01-01T00:00:00.000Z'),('recent',6,x'7b7d','2026-10-04T12:00:00.000Z')")
            && sql("INSERT INTO audit(time,action,resource,result,trace_id) VALUES('2020-01-01T00:00:00.000Z','old','','ok','1'),('2026-10-04T12:00:00.000Z','a','','ok','2'),('2026-10-04T12:00:00.000Z','b','','ok','3'),('2026-10-04T12:00:00.000Z','c','','ok','4')")
            && sql("INSERT INTO runtime_logs(time,level,resource,message) VALUES('2020-01-01T00:00:00.000Z','info','','old'),('2026-10-04T12:00:00.000Z','info','','a'),('2026-10-04T12:00:00.000Z','info','','b'),('2026-10-04T12:00:00.000Z','info','','c')");
    }
    QJsonObject smallPolicy() const {
        auto policy = StoragePolicy::defaults();
        policy.insert("revisionCount", 2); policy.insert("operationsCount", 1);
        policy.insert("auditCount", 2); policy.insert("importHistoryCount", 1); policy.insert("logsCount", 1);
        return policy;
    }
    QByteArray read(const QString &name) { QFile file(directory->filePath(name)); if (!file.open(QIODevice::ReadOnly)) return {}; return file.readAll(); }
private slots:
    void init() {
        directory = std::make_unique<QTemporaryDir>(); QVERIFY(directory->isValid());
        connection = "storage-policy-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        db = QSqlDatabase::addDatabase("QSQLITE", connection); db.setDatabaseName(directory->filePath("forwarder.db"));
        QVERIFY(db.open()); QVERIFY(sql("PRAGMA journal_mode=WAL")); QVERIFY(sql("PRAGMA foreign_keys=ON"));
        QVERIFY(sql("PRAGMA synchronous=FULL")); QVERIFY(sql("PRAGMA max_page_count=65536"));
    }
    void cleanup() {
        db.close(); db = {}; QSqlDatabase::removeDatabase(connection); directory.reset();
    }
    void emptyAndOldV1MigrationsPreserveDataAndAdvanceExactlyOnce() {
        QVERIFY(prepare()); QCOMPARE(scalar("PRAGMA user_version").toInt(), 3);
        QCOMPARE(scalar("SELECT COUNT(*) FROM storage_policy").toInt(), 1);
        QVERIFY(sql("INSERT INTO revisions(id,project,sha256,status,created_at) VALUES(10,x'7b7d','keep','applied','2026-10-04T12:00:00.000Z')"));
        QVERIFY(sql("DROP TABLE storage_policy")); QVERIFY(sql("DROP TABLE import_history")); QVERIFY(sql("PRAGMA user_version=1"));
        QString error; QVERIFY2(PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error), qPrintable(error));
        QCOMPARE(scalar("PRAGMA user_version").toInt(), 3); QCOMPARE(scalar("SELECT sha256 FROM revisions WHERE id=10").toString(), QString("keep"));
        QCOMPARE(scalar("SELECT value FROM metadata WHERE key='draft'").toString(), QString("10"));
        const auto first = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at); QVERIFY(first.ok());
        QCOMPARE(first.data.value("policy").toObject(), StoragePolicy::defaults()); QCOMPARE(first.data.value("policyRevision").toString(), QString("1"));
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at).data.value("policyUpdatedAt"), first.data.value("policyUpdatedAt"));
    }
    void migrationFailureRollsBackVersionAndNewTablesWithoutReplacingLegacyData() {
        QVERIFY(prepare()); QVERIFY(sql("DROP TABLE storage_policy")); QVERIFY(sql("DROP TABLE import_history"));
        QVERIFY(sql("PRAGMA user_version=1")); QVERIFY(sql("CREATE TABLE storage_policy(legacy TEXT)")); QVERIFY(sql("INSERT INTO storage_policy VALUES('untouched')"));
        QString error; QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QVERIFY(!error.isEmpty());
        QCOMPARE(scalar("PRAGMA user_version").toInt(), 1); QCOMPARE(scalar("SELECT legacy FROM storage_policy").toString(), QString("untouched"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM sqlite_master WHERE name='import_history'").toInt(), 0);
        QCOMPARE(scalar("SELECT value FROM metadata WHERE key='draft'").toString(), QString("10"));
    }
    void malformedLegacyAndFutureVersionsAreRejected() {
        QVERIFY(sql("CREATE TABLE revisions(incompatible TEXT)"));
        QString error; QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QCOMPARE(scalar("PRAGMA user_version").toInt(), 0);
        QCOMPARE(scalar("SELECT COUNT(*) FROM sqlite_master WHERE name='metadata'").toInt(), 0);
        QVERIFY(sql("DROP TABLE revisions")); QVERIFY(prepare()); QVERIFY(sql("PRAGMA user_version=4"));
        QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QCOMPARE(scalar("PRAGMA user_version").toInt(), 4);
        QCOMPARE(scalar("SELECT revision FROM storage_policy").toInt(), 1);
        QVERIFY(sql("PRAGMA user_version=3")); QVERIFY(sql("UPDATE storage_policy SET policy=x'7b7d'"));
        QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QCOMPARE(scalar("SELECT hex(policy) FROM storage_policy").toString(), QString("7B7D"));
    }
    void sameNamedColumnsWithWrongTypeNullabilityOrPrimaryKeyAreRejected_data() {
        QTest::addColumn<QString>("definition");
        QTest::newRow("nullable-state") << QStringLiteral("id TEXT PRIMARY KEY,revision TEXT NOT NULL,state TEXT,error TEXT NOT NULL,created_at TEXT NOT NULL");
        QTest::newRow("wrong-state-type") << QStringLiteral("id TEXT PRIMARY KEY,revision TEXT NOT NULL,state INTEGER NOT NULL,error TEXT NOT NULL,created_at TEXT NOT NULL");
        QTest::newRow("missing-primary-key") << QStringLiteral("id TEXT,revision TEXT NOT NULL,state TEXT NOT NULL,error TEXT NOT NULL,created_at TEXT NOT NULL");
    }
    void sameNamedColumnsWithWrongTypeNullabilityOrPrimaryKeyAreRejected() {
        QFETCH(QString, definition);
        QVERIFY(prepare()); QVERIFY(seed());
        QVERIFY(sql("DROP TABLE storage_policy")); QVERIFY(sql("PRAGMA user_version=1"));
        QVERIFY(sql("ALTER TABLE operations RENAME TO malformed_legacy_operations"));
        QVERIFY(sql("CREATE TABLE operations(" + definition + ")"));
        QVERIFY(sql("INSERT INTO operations SELECT * FROM malformed_legacy_operations"));
        QVERIFY(sql("DROP TABLE malformed_legacy_operations"));
        QString error; QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QVERIFY(!error.isEmpty());
        QCOMPARE(scalar("PRAGMA user_version").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM operations").toInt(), 6);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 10);
        QCOMPARE(scalar("SELECT COUNT(*) FROM sqlite_master WHERE name='storage_policy'").toInt(), 0);
    }
    void nullOperationStateStillProtectsItsRevisionIfSchemaChangesAfterInitialization() {
        QVERIFY(prepare()); QVERIFY(seed());
        QVERIFY(sql("ALTER TABLE operations RENAME TO prior_operations"));
        QVERIFY(sql("CREATE TABLE operations(id TEXT PRIMARY KEY,revision TEXT NOT NULL,state TEXT,error TEXT NOT NULL,created_at TEXT NOT NULL)"));
        QVERIFY(sql("INSERT INTO operations SELECT * FROM prior_operations")); QVERIFY(sql("DROP TABLE prior_operations"));
        QVERIFY(sql("UPDATE operations SET state=NULL WHERE id='run'"));
        QString error; QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QCOMPARE(scalar("PRAGMA user_version").toInt(), 3);
        // Defensive retention remains conservative even if a live connection's schema is altered.
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "1", "policy", directory->path(), {}, at).ok());
        const auto before = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at); QVERIFY(before.ok());
        QCOMPARE(before.data.value("preview").toObject().value("nonterminalOperations").toInt(), 2);
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "2", "maintenance", directory->path(), {}, at).ok());
        QCOMPARE(scalar("SELECT COUNT(*) FROM operations WHERE id='run' AND state IS NULL").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions WHERE id=1").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 8);
    }
    void exactPolicyShapeAndIntegerBoundsAreRequired() {
        QString error; const auto valid = StoragePolicy::defaults(); QVERIFY(StoragePolicy::validate(valid, &error));
        for (const QJsonValue value : {QJsonValue(1), QJsonValue(1001), QJsonValue(2.5), QJsonValue(true), QJsonValue("2")}) {
            auto policy = valid; policy.insert("revisionCount", value); QVERIFY(!StoragePolicy::validate(policy, &error));
        }
        for (const auto &pair : {qMakePair(QString("logsCount"), 2001), qMakePair(QString("auditDays"), 0), qMakePair(QString("operationsDays"), 3651), qMakePair(QString("importHistoryCount"), 100001)}) {
            auto policy = valid; policy.insert(pair.first, pair.second); QVERIFY(!StoragePolicy::validate(policy, &error));
        }
        auto unknown = valid; unknown.insert("extra", 1); QVERIFY(!StoragePolicy::validate(unknown, &error));
        auto missing = valid; missing.remove("logsDays"); QVERIFY(!StoragePolicy::validate(missing, &error));
        auto boundaries = valid; boundaries.insert("revisionCount", 2); boundaries.insert("auditCount", 1000000); boundaries.insert("operationsDays", 3650);
        QVERIFY(StoragePolicy::validate(boundaries, &error));
    }
    void policyCasAuditsAnd64BitRevisionAreExact() {
        QVERIFY(prepare());
        auto failed = PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "9", "1", "wrong-draft", directory->path(), {}, at);
        QCOMPARE(failed.code, QString("REVISION_CONFLICT"));
        failed = PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "2", "wrong-policy", directory->path(), {}, at);
        QCOMPARE(failed.code, QString("POLICY_REVISION_CONFLICT")); QCOMPARE(scalar("SELECT COUNT(*) FROM audit").toInt(), 0);
        QVERIFY(sql("UPDATE storage_policy SET revision=9007199254740993"));
        const auto updated = PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "9007199254740993", "exact", directory->path(), {}, at);
        QVERIFY(updated.ok()); QCOMPARE(updated.data.value("policyRevision").toString(), QString("9007199254740994"));
        QCOMPARE(updated.data.value("policy").toObject(), smallPolicy()); QCOMPARE(scalar("SELECT trace_id FROM audit").toString(), QString("exact"));
        QVERIFY(sql("UPDATE storage_policy SET revision=9223372036854775807"));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "9223372036854775807", "overflow", directory->path(), {}, at).code, QString("POLICY_REVISION_EXHAUSTED"));
    }
    void previewDoesNotDeleteAndMaintenanceProtectsEveryLiveReferenceAndProvenance() {
        QVERIFY(prepare()); QVERIFY(seed());
        QVERIFY(sql("UPDATE import_history SET created_at='unparseable' WHERE job_id='recent'"));
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "1", "policy", directory->path(), {}, at).ok());
        const auto before = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at); QVERIFY(before.ok());
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 10);
        const auto plan = before.data.value("preview").toObject();
        QCOMPARE(plan.value("delete").toObject().value("revisions").toInt(), 2);
        QCOMPARE(plan.value("protectedRevisionCount").toInt(), 7);
        QCOMPARE(plan.value("nonterminalOperations").toInt(), 2);
        const auto maintained = PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "2", "maintenance", directory->path(), {}, at);
        QVERIFY2(maintained.ok(), qPrintable(maintained.message));
        QCOMPARE(maintained.data.value("lastMaintenance").toObject().value("removed").toObject(), plan.value("delete").toObject());
        QCOMPARE(scalar("SELECT group_concat(id,',') FROM (SELECT id FROM revisions ORDER BY id)").toString(), QString("1,2,3,4,5,6,9,10"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM operations WHERE state NOT IN ('succeeded','failed','cancelled')").toInt(), 2);
        QCOMPARE(scalar("SELECT COUNT(*) FROM import_history").toInt(), 1);
        QCOMPARE(scalar("SELECT revision FROM import_history").toInt(), 6);
        QCOMPARE(scalar("SELECT COUNT(*) FROM runtime_logs").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM audit WHERE action='storage.maintenance' AND trace_id='maintenance'").toInt(), 1);
        const auto checkpoint = maintained.data.value("lastMaintenance").toObject().value("checkpoint").toObject();
        QCOMPARE(checkpoint.value("mode").toString(), QString("PASSIVE")); QCOMPARE(checkpoint.value("stage").toString(), QString("beforeMaintenance"));
        QVERIFY(checkpoint.value("logFrames").toInt() >= checkpoint.value("checkpointedFrames").toInt());
    }
    void failedAuditsRollBackPolicyAndDeletionThenAllowSameCasRetry() {
        QVERIFY(prepare()); QVERIFY(seed());
        const QString trigger = "CREATE TRIGGER fail_storage BEFORE INSERT ON audit WHEN NEW.action LIKE 'storage.%' BEGIN SELECT RAISE(ABORT,'injected'); END";
        QVERIFY(sql(trigger));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "1", "policy-failure", directory->path(), {}, at).status, 503);
        QCOMPARE(scalar("SELECT revision FROM storage_policy").toInt(), 1);
        QVERIFY(sql("DROP TRIGGER fail_storage")); QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "1", "policy-retry", directory->path(), {}, at).ok());
        QVERIFY(sql(trigger));
        const auto count = scalar("SELECT COUNT(*) FROM revisions");
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "2", "maintenance-failure", directory->path(), {}, at).status, 503);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions"), count); QCOMPARE(scalar("SELECT COUNT(*) FROM import_history").toInt(), 2);
        QVERIFY(scalar("SELECT last_maintenance FROM storage_policy").isNull());
        QVERIFY(sql("DROP TRIGGER fail_storage"));
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "2", "maintenance-retry", directory->path(), {}, at).ok());
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 8);
    }
    void pendingOutboxSourceRevisionSurvivesRetention_data() {
        QTest::addColumn<bool>("automatic");
        QTest::newRow("manual") << false;
        QTest::newRow("automatic") << true;
    }
    void pendingOutboxSourceRevisionSurvivesRetention() {
        QFETCH(bool, automatic);
        QVERIFY(prepare()); QVERIFY(seed());
        auto policy = smallPolicy(); policy.insert("autoMaintenanceEnabled", automatic);
        const QStringList protectedIds{"7", "7", "9007199254740993"};
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, policy, "10", "1", "policy", directory->path(), {}, at, protectedIds).ok());
        const auto preview = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at, protectedIds);
        QVERIFY(preview.ok());
        QCOMPARE(preview.data.value("preview").toObject().value("delete").toObject().value("revisions").toInt(), 1);
        QCOMPARE(preview.data.value("preview").toObject().value("protectedRevisions").toObject().value("queueSourceRevisionCount").toInt(), 1);
        const auto result = automatic ? PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, "10", "2", "auto", directory->path(), {}, at, protectedIds)
                                      : PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "2", "manual", directory->path(), {}, at, protectedIds);
        QVERIFY2(result.ok(), qPrintable(result.message));
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions WHERE id=7").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions WHERE id=8").toInt(), 0);
        QCOMPARE(scalar("SELECT COUNT(*) FROM import_history WHERE revision=7").toInt(), 0);
        const auto unprotected = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at);
        QVERIFY(unprotected.ok()); QCOMPARE(unprotected.data.value("preview").toObject().value("delete").toObject().value("revisions").toInt(), 1);
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "2", "released", directory->path(), {}, at).ok());
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions WHERE id=7").toInt(), 0);
    }
    void invalidQueueProtectionIdsFailClosedBeforePolicyOrDeletionChanges() {
        QVERIFY(prepare()); QVERIFY(seed());
        for (const auto &id : {QString("0"), QString("01"), QString("7) OR 1=1--"), QString("9223372036854775808")}) {
            QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at, {id}).status, 503);
            QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "1", "invalid", directory->path(), {}, at, {id}).status, 503);
            QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "1", "invalid", directory->path(), {}, at, {id}).status, 503);
        }
        QCOMPARE(scalar("SELECT revision FROM storage_policy").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 10);
        QCOMPARE(scalar("SELECT COUNT(*) FROM audit WHERE action LIKE 'storage.%'").toInt(), 0);
    }
    void policyAndDraftChangesRejectMaintenanceWithoutDeletingRows() {
        QVERIFY(prepare()); QVERIFY(seed());
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, smallPolicy(), "10", "1", "policy", directory->path(), {}, at).ok());
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "1", "stale-policy", directory->path(), {}, at).code, QString("POLICY_REVISION_CONFLICT"));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "9", "2", "stale-draft", directory->path(), {}, at).code, QString("REVISION_CONFLICT"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 10); QVERIFY(scalar("SELECT last_maintenance FROM storage_policy").isNull());
    }
    void diagnosticsReportActualFilesAndNeverChangeUnconfirmedQueueBytes() {
        QVERIFY(prepare()); QVERIFY(seed());
        for (const auto &name : {"events-authority-1.db", "events-authority-1.db-wal", "forwarding-authority-1.db", "forwarding-authority-1.db-wal"}) {
            QFile file(directory->filePath(name)); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("unconfirmed-data"), qint64(16));
        }
        const QStringList queues{"events-authority-1.db", "forwarding-authority-1.db", "../outside.db"};
        const auto before = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), queues, at); QVERIFY(before.ok());
        const auto usage = before.data.value("usage").toObject(); QVERIFY(usage.value("queuesExcludedFromMaintenance").toBool());
        QCOMPARE(usage.value("queues").toArray().size(), 2);
        QCOMPARE(usage.value("queues").toArray().at(0).toObject().value("databaseBytes").toString(), QString("16"));
        QVERIFY(usage.value("database").toObject().value("walBytes").toString().toLongLong() > 0);
        QCOMPARE(usage.value("database").toObject().value("maximumPages").toString(), QString("65536"));
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::maintain(db, "10", "1", "maintenance", directory->path(), queues, at).ok());
        for (const auto &name : {"events-authority-1.db", "events-authority-1.db-wal", "forwarding-authority-1.db", "forwarding-authority-1.db-wal"})
            QCOMPARE(read(name), QByteArray("unconfirmed-data"));
    }
    void versionTwoMigrationPreservesPolicyRevisionDataAndMaintenanceRecord() {
        QVERIFY(prepare()); QVERIFY(seed());
        auto legacy = smallPolicy();
        for (const auto &key : {"autoMaintenanceEnabled", "autoMaintenanceIntervalMinutes", "autoMaintenanceBatchRows", "lowSpaceWarningMiB"}) legacy.remove(key);
        const auto encoded = QJsonDocument(legacy).toJson(QJsonDocument::Compact);
        QSqlQuery save(db); save.prepare("UPDATE storage_policy SET revision=9007199254740993,policy=?,updated_at=?,last_maintenance=? WHERE id=1");
        save.addBindValue(encoded); save.addBindValue(at.toString(Qt::ISODateWithMs)); save.addBindValue(QByteArray("{\"legacy\":true}")); QVERIFY(save.exec());
        QVERIFY(sql("PRAGMA user_version=2")); QString error; QVERIFY2(PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error), qPrintable(error));
        QCOMPARE(scalar("PRAGMA user_version").toInt(), 3);
        const auto current = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at); QVERIFY(current.ok());
        QCOMPARE(current.data.value("policyRevision").toString(), QString("9007199254740993"));
        QCOMPARE(current.data.value("policyUpdatedAt").toString(), at.toString(Qt::ISODateWithMs));
        QVERIFY(current.data.value("lastMaintenance").toObject().value("legacy").toBool());
        const auto policy = current.data.value("policy").toObject(); QCOMPARE(policy.size(), 13);
        QVERIFY(!policy.value("autoMaintenanceEnabled").toBool()); QCOMPARE(policy.value("autoMaintenanceIntervalMinutes").toInt(), 60);
        for (auto it = legacy.begin(); it != legacy.end(); ++it) QCOMPARE(policy.value(it.key()), it.value());
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions").toInt(), 10); QCOMPARE(scalar("SELECT COUNT(*) FROM import_history").toInt(), 2);
    }
    void failedVersionTwoUpgradeRetainsOldVersionAndExactPolicyBytes() {
        QVERIFY(prepare()); auto legacy = StoragePolicy::defaults();
        for (const auto &key : {"autoMaintenanceEnabled", "autoMaintenanceIntervalMinutes", "autoMaintenanceBatchRows", "lowSpaceWarningMiB"}) legacy.remove(key);
        const auto bytes = QJsonDocument(legacy).toJson(QJsonDocument::Compact);
        QSqlQuery q(db); q.prepare("UPDATE storage_policy SET policy=?"); q.addBindValue(bytes); QVERIFY(q.exec());
        QVERIFY(sql("PRAGMA user_version=2")); QVERIFY(sql("CREATE TRIGGER fail_v3 BEFORE UPDATE ON storage_policy BEGIN SELECT RAISE(ABORT,'injected'); END"));
        QString error; QVERIFY(!PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QCOMPARE(scalar("PRAGMA user_version").toInt(), 2);
        QCOMPARE(scalar("SELECT policy FROM storage_policy").toByteArray(), bytes); QCOMPARE(scalar("SELECT revision FROM storage_policy").toInt(), 1);
        QVERIFY(sql("DROP TRIGGER fail_v3")); QVERIFY(PowerCommForwarder::SqliteStoragePolicy::migrate(db, &error)); QCOMPARE(scalar("PRAGMA user_version").toInt(), 3);
    }
    void automaticPolicyBoundsWarningAndExplicitEnableAreValidated() {
        auto policy = StoragePolicy::defaults(); QString error; QVERIFY(StoragePolicy::validate(policy, &error));
        QCOMPARE(policy.size(), 13); QVERIFY(!policy.value("autoMaintenanceEnabled").toBool());
        for (const auto &pair : {qMakePair(QString("autoMaintenanceIntervalMinutes"), 4), qMakePair(QString("autoMaintenanceIntervalMinutes"), 1441),
            qMakePair(QString("autoMaintenanceBatchRows"), 9), qMakePair(QString("autoMaintenanceBatchRows"), 1001),
            qMakePair(QString("lowSpaceWarningMiB"), 63), qMakePair(QString("lowSpaceWarningMiB"), 8193)}) {
            auto invalid = policy; invalid.insert(pair.first, pair.second); QVERIFY(!StoragePolicy::validate(invalid, &error));
        }
        auto wrong = policy; wrong.insert("autoMaintenanceEnabled", 1); QVERIFY(!StoragePolicy::validate(wrong, &error));
        policy.insert("autoMaintenanceEnabled", true); policy.insert("lowSpaceWarningMiB", 8192); QVERIFY(StoragePolicy::validate(policy, &error));
        QVERIFY(prepare()); QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, policy, "10", "1", "warning", directory->path(), {}, at).ok());
        const auto status = PowerCommForwarder::SqliteStoragePolicy::inspect(db, directory->path(), {}, at); QVERIFY(status.ok());
        const auto usage = status.data.value("usage").toObject(); QCOMPARE(usage.value("warningFreeBytes").toString(), QString("8589934592"));
        QCOMPARE(usage.value("minimumFreeBytes").toString(), QString("67108864"));
        if (usage.value("availableDiskBytes").isString()) QCOMPARE(usage.value("warningDiskSpace").toBool(), usage.value("availableDiskBytes").toString().toLongLong() < 8589934592LL);
    }
    void automaticMaintenanceIsBoundedAuditedAndFailureCanRetry() {
        QVERIFY(prepare()); QVERIFY(seed());
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, "10", "1", "disabled", directory->path(), {}, at).code, QString("AUTO_MAINTENANCE_DISABLED"));
        auto policy = smallPolicy(); policy.insert("autoMaintenanceEnabled", true); policy.insert("autoMaintenanceBatchRows", 10);
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, policy, "10", "1", "enabled", directory->path(), {}, at).ok());
        for (int i = 0; i < 35; ++i) QVERIFY(sql(QString("INSERT INTO operations VALUES('extra%1','7','succeeded','','2020-01-01T00:00:00.000Z')").arg(i)));
        QFile outbox(directory->filePath("forwarding-authority-1.db")); QVERIFY(outbox.open(QIODevice::WriteOnly)); outbox.write("unconfirmed"); outbox.close();
        const auto before = scalar("SELECT COUNT(*) FROM operations");
        QVERIFY(sql("CREATE TRIGGER fail_auto BEFORE INSERT ON audit WHEN NEW.action='storage.auto-maintenance' BEGIN SELECT RAISE(ABORT,'injected'); END"));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, "10", "2", "failure", directory->path(), {}, at).status, 503);
        QCOMPARE(scalar("SELECT COUNT(*) FROM operations"), before); QVERIFY(scalar("SELECT last_maintenance FROM storage_policy").isNull());
        QVERIFY(sql("DROP TRIGGER fail_auto"));
        const auto result = PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, "10", "2", "retry", directory->path(), {}, at); QVERIFY2(result.ok(), qPrintable(result.message));
        const auto last = result.data.value("lastMaintenance").toObject(); QCOMPARE(last.value("mode").toString(), QString("automatic"));
        int deleted = 0; const auto removed = last.value("removed").toObject(); for (auto it = removed.begin(); it != removed.end(); ++it) deleted += it.value().toInt();
        QCOMPARE(deleted, 10); QVERIFY(last.value("limited").toBool()); QCOMPARE(last.value("batchRows").toInt(), 10);
        QCOMPARE(scalar("SELECT COUNT(*) FROM audit WHERE action='storage.auto-maintenance' AND trace_id='retry'").toInt(), 1);
        QCOMPARE(scalar("SELECT COUNT(*) FROM operations WHERE state='running' OR state='paused'").toInt(), 2);
        QCOMPARE(scalar("SELECT COUNT(*) FROM revisions WHERE id IN (1,2,3,4,5,6,9,10)").toInt(), 8);
        QCOMPARE(read("forwarding-authority-1.db"), QByteArray("unconfirmed"));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, "9", "2", "stale-draft", directory->path(), {}, at).code, QString("REVISION_CONFLICT"));
        QCOMPARE(PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, "10", "1", "stale-policy", directory->path(), {}, at).code, QString("POLICY_REVISION_CONFLICT"));
    }
    void schedulerUsesMonotonicTimeSkipsBusyAndPersistsOnlyActualRuns() {
        QVERIFY(prepare()); QVERIFY(seed()); qint64 now = 0; auto wall = at; bool busy = false; int runs = 0;
        PowerCommForwarder::StorageAutoMaintenance scheduler({
            [&] { return PowerCommForwarder::SqliteStoragePolicy::automaticConfiguration(db); }, [&] { return busy; },
            [&](const QString &draft, const QString &policy, const QString &trace, const QDateTime &time) {
                ++runs; return PowerCommForwarder::SqliteStoragePolicy::maintainAutomatic(db, draft, policy, trace, directory->path(), {}, time);
            }, {}, [&] { return wall; }, [&] { return now; }});
        scheduler.start(); QCOMPARE(scheduler.status().value("state").toString(), QString("disabled"));
        now = 1000000; scheduler.tick(); QCOMPARE(runs, 0);
        auto policy = smallPolicy(); policy.insert("autoMaintenanceEnabled", true); policy.insert("autoMaintenanceIntervalMinutes", 5);
        QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, policy, "10", "1", "enable", directory->path(), {}, wall).ok()); scheduler.tick();
        QCOMPARE(scheduler.status().value("state").toString(), QString("waiting"));
        wall = wall.addYears(1); now += 299999; scheduler.tick(); QCOMPARE(runs, 0);
        busy = true; ++now; scheduler.tick(); QCOMPARE(runs, 0); QCOMPARE(scheduler.status().value("state").toString(), QString("busy"));
        QCOMPARE(scheduler.status().value("skippedBusy").toString(), QString("1"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM audit WHERE action='storage.auto-maintenance'").toInt(), 0);
        busy = false; scheduler.tick(); QCOMPARE(runs, 1); QCOMPARE(scheduler.status().value("lastResult").toObject().value("status").toInt(), 200);
        scheduler.tick(); QCOMPARE(runs, 1);
        policy.insert("autoMaintenanceEnabled", false); QVERIFY(PowerCommForwarder::SqliteStoragePolicy::update(db, policy, "10", "2", "disable", directory->path(), {}, wall).ok());
        scheduler.tick(); now += 10000000; scheduler.tick(); QCOMPARE(runs, 1); QCOMPARE(scheduler.status().value("state").toString(), QString("disabled"));
        scheduler.stop(); QCOMPARE(scheduler.status().value("state").toString(), QString("stopped"));
    }
};

QTEST_GUILESS_MAIN(StoragePolicyTests)
#include "storagepolicy_tests.moc"
