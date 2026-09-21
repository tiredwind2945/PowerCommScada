#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/persistence/MigrationPlan.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlDialect.h"

#include <QTest>
#include <QThread>

using powercommscada::persistence::CommitState;
using powercommscada::persistence::DbCapabilities;
using powercommscada::persistence::DbError;
using powercommscada::persistence::DbErrorCode;
using powercommscada::persistence::DbResult;
using powercommscada::persistence::AppliedMigration;
using powercommscada::persistence::MigrationDefinition;
using powercommscada::persistence::MigrationPhase;
using powercommscada::persistence::MigrationPlanner;
using powercommscada::persistence::ThreadBoundResource;
using powercommscada::persistence::mysql::MySqlDialect;

namespace {

class ThreadProbe final : public QThread
{
public:
    explicit ThreadProbe(const ThreadBoundResource *resource)
        : m_resource(resource)
    {
    }

    bool ownerThread = true;
    DbErrorCode errorCode = DbErrorCode::Internal;

protected:
    void run() override
    {
        ownerThread = m_resource->isOwnerThread();
        const DbResult<void> result = m_resource->verifyAccess(QStringLiteral("test-connection"));
        if (!result)
            errorCode = result.error().code;
    }

private:
    const ThreadBoundResource *m_resource;
};

}  // namespace

class TestPersistenceContracts : public QObject
{
    Q_OBJECT

private slots:
    void capabilitiesDefaultToUnsupported();
    void resultSeparatesValueAndSanitizedError();
    void threadBoundResourceRejectsCrossThreadAccess();
    void commitUnknownIsAFirstClassState();
    void mysqlDialectUsesBoundParametersAndQuotedMetadata();
    void migrationPlannerBuildsPendingSuffix();
    void migrationPlannerRejectsChangedAppliedScript();
    void migrationPlannerRejectsVersionGapAndDatabaseAhead();
};

void TestPersistenceContracts::capabilitiesDefaultToUnsupported()
{
    const DbCapabilities capabilities;
    QVERIFY(!capabilities.preparedStatements);
    QVERIFY(!capabilities.transactions);
    QVERIFY(!capabilities.transactionalDdl);
    QVERIFY(!capabilities.atomicDdl);
    QCOMPARE(capabilities.maximumBatchItems, qsizetype{0});
}

void TestPersistenceContracts::resultSeparatesValueAndSanitizedError()
{
    DbResult<QString> success = DbResult<QString>::success(QStringLiteral("domain-object"));
    QVERIFY(success);
    QCOMPARE(success.value(), QStringLiteral("domain-object"));

    DbResult<QString> failure = DbResult<QString>::failure(DbError{
        DbErrorCode::Timeout,
        QStringLiteral("数据库操作超时"),
        QStringLiteral("DRIVER_TIMEOUT"),
        true,
    });
    QVERIFY(!failure);
    QCOMPARE(failure.error().code, DbErrorCode::Timeout);
    QVERIFY(failure.error().retryable);
    QVERIFY(!failure.error().userMessage.contains(QStringLiteral("SELECT")));
}

void TestPersistenceContracts::threadBoundResourceRejectsCrossThreadAccess()
{
    ThreadBoundResource resource;
    QVERIFY(resource.isOwnerThread());
    QVERIFY(resource.verifyAccess(QStringLiteral("test-connection")));

    ThreadProbe probe(&resource);
    probe.start();
    QVERIFY(probe.wait(5000));
    QVERIFY(!probe.ownerThread);
    QCOMPARE(probe.errorCode, DbErrorCode::ThreadViolation);
}

void TestPersistenceContracts::commitUnknownIsAFirstClassState()
{
    const DbResult<CommitState> outcome = DbResult<CommitState>::success(CommitState::Unknown);
    QVERIFY(outcome);
    QCOMPARE(outcome.value(), CommitState::Unknown);
}

void TestPersistenceContracts::mysqlDialectUsesBoundParametersAndQuotedMetadata()
{
    const MySqlDialect dialect;
    QCOMPARE(dialect.id(), QStringLiteral("mysql8"));
    QCOMPARE(dialect.placeholder(1), QStringLiteral("?"));
    QCOMPARE(dialect.placeholder(2), QStringLiteral("?"));
    QVERIFY(dialect.placeholder(0).isEmpty());
    QCOMPARE(dialect.quoteWhitelistedIdentifier(QStringLiteral("user")),
             QStringLiteral("`user`"));
    QCOMPARE(dialect.quoteWhitelistedIdentifier(QStringLiteral("a`b")),
             QStringLiteral("`a``b`"));
}

void TestPersistenceContracts::migrationPlannerBuildsPendingSuffix()
{
    MigrationDefinition first{1,
                              QStringLiteral("bootstrap-project"),
                              MigrationPhase::Expand,
                              {QStringLiteral("CREATE TABLE project_stub(id BIGINT)")},
                              QStringLiteral("删除尚未承载业务数据的 project_stub"),
                              true};
    MigrationDefinition second{2,
                               QStringLiteral("validate-project"),
                               MigrationPhase::Validate,
                               {QStringLiteral("SELECT COUNT(*) FROM project_stub")},
                               QStringLiteral("修复校验失败的数据后重试"),
                               false};

    const AppliedMigration applied{1, first.migrationId, first.checksum()};
    const auto result = MigrationPlanner::build({second, first}, {applied});

    QVERIFY(result);
    QCOMPARE(result.value().currentVersion, quint64{1});
    QCOMPARE(result.value().targetVersion, quint64{2});
    QCOMPARE(result.value().pending.size(), qsizetype{1});
    QCOMPARE(result.value().pending.front().migrationId, second.migrationId);
}

void TestPersistenceContracts::migrationPlannerRejectsChangedAppliedScript()
{
    MigrationDefinition migration{1,
                                  QStringLiteral("bootstrap"),
                                  MigrationPhase::Expand,
                                  {QStringLiteral("CREATE TABLE original(id BIGINT)")},
                                  QStringLiteral("人工删除空表"),
                                  true};
    const AppliedMigration applied{1, migration.migrationId, migration.checksum()};
    migration.statements = {QStringLiteral("CREATE TABLE changed(id BIGINT)")};

    const auto result = MigrationPlanner::build({migration}, {applied});
    QVERIFY(!result);
    QCOMPARE(result.error().code, DbErrorCode::Conflict);
    QCOMPARE(result.error().diagnosticCode, QStringLiteral("MIGRATION_CHECKSUM_MISMATCH"));
}

void TestPersistenceContracts::migrationPlannerRejectsVersionGapAndDatabaseAhead()
{
    const MigrationDefinition versionTwo{2,
                                         QStringLiteral("gap"),
                                         MigrationPhase::Expand,
                                         {QStringLiteral("SELECT 1")},
                                         QStringLiteral("无需恢复"),
                                         false};
    const auto gap = MigrationPlanner::build({versionTwo}, {});
    QVERIFY(!gap);
    QCOMPARE(gap.error().diagnosticCode,
             QStringLiteral("MIGRATION_CATALOG_VERSION_GAP"));

    const AppliedMigration unknown{1, QStringLiteral("future"), QByteArray(64, '0')};
    const auto ahead = MigrationPlanner::build({}, {unknown});
    QVERIFY(!ahead);
    QCOMPARE(ahead.error().diagnosticCode, QStringLiteral("MIGRATION_DATABASE_AHEAD"));
}

QTEST_APPLESS_MAIN(TestPersistenceContracts)

#include "test_persistence_contracts.moc"
