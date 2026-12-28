#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/identity/PermissionCatalog.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityMaintenance.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/project/ProjectRevision.h"

#include <QCryptographicHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTest>
#include <QUuid>
#include <QSignalSpy>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QSemaphore>
#include <atomic>
#include <future>
#include <thread>

using namespace powercommscada;
using namespace powercommscada::persistence::mysql;

namespace {
const QString bootstrapPassword = QStringLiteral("Bootstrap-Maintenance-Password!2026");
const QString originalPassword = QStringLiteral("Original-Maintenance-Password!2026");
const QString recoveryPassword = QStringLiteral("Recovery-Maintenance-Password!2026");
const QString finalPassword = QStringLiteral("Final-Maintenance-Password!2026");

class TestSecrets final : public app::ISecretProvider {
public:
    explicit TestSecrets(QString databasePassword) : m_databasePassword(std::move(databasePassword)) {}
    void blockNextPepperResolution() { m_pepperEntered=false;m_blockPepper=true; }
    bool pepperResolutionBlocked() const { return m_pepperEntered.load(); }
    void releasePepperResolution() const { m_releasePepper.release(); }
    app::SecretResolution resolve(QStringView ref) const override {
        if (ref == u"env:MAINTENANCE_TEST_BOOTSTRAP")
            return {app::SecretResolveError::None, app::SecretValue(bootstrapPassword.toUtf8()), {}};
        if (ref == u"env:MAINTENANCE_TEST_DATABASE")
            return {app::SecretResolveError::None, app::SecretValue(m_databasePassword.toUtf8()), {}};
        if (ref == u"env:MAINTENANCE_TEST_RECOVERY")
            return {app::SecretResolveError::None, app::SecretValue(recoveryPassword.toUtf8()), {}};
        if (ref == u"env:MAINTENANCE_TEST_PEPPER") {
            if(m_blockPepper.exchange(false)){m_pepperEntered=true;m_releasePepper.acquire();m_pepperEntered=false;}
            return {app::SecretResolveError::None, app::SecretValue(QByteArray(32, 'p')), {}};
        }
        return {app::SecretResolveError::Missing, std::nullopt, QStringLiteral("TEST_SECRET_MISSING")};
    }
private:
    QString m_databasePassword;
    mutable std::atomic_bool m_blockPepper{false},m_pepperEntered{false};
    mutable QSemaphore m_releasePepper;
};

class TestPeppers final : public identity::IPasswordPepperProvider {
public:
    std::optional<QByteArray> resolve(QStringView ref) const override {
        if (ref == u"identity.password.pepper.v1") return QByteArray(32, 'p');
        return std::nullopt;
    }
};

class SqlFixture final {
public:
    SqlFixture(const MySqlProbeConfig &config, const QString &password)
        : name(QUuid::createUuid().toString(QUuid::WithoutBraces)), db(QSqlDatabase::addDatabase("QMYSQL", name)) {
        db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(config.databaseName);
        db.open(config.username, password);
    }
    ~SqlFixture() { db.close(); db = {}; QSqlDatabase::removeDatabase(name); }
    QString name;
    QSqlDatabase db;
};

identity::AuthenticationResult login(identity::BoundedAuthenticationWorker &worker,
                                      const QString &password) {
    identity::AuthenticationRequest request;
    request.username = QStringLiteral("admin"); request.password = password;
    request.sourceKey = QStringLiteral("maintenance-test");
    QElapsedTimer elapsed;elapsed.start();const auto proof=worker.authorizationLeaseProof();const auto stamp=proof->stamp();
    auto submitted = worker.submit(std::move(request));
    identity::AuthenticationResult result;
    if(submitted.accepted()){submitted.result.waitForFinished();result=submitted.result.result();}
    qInfo().nospace()<<"IAM_TEST_LOGIN submitStatus="<<int(submitted.status)<<" elapsedMs="<<elapsed.elapsed()
        <<" outcome="<<int(result.outcome)<<" diagnostic="<<int(result.diagnostic)<<" workerRunning="<<worker.isRunning()
        <<" proofUsable="<<proof->usable()<<" proofStampBefore="<<qulonglong(stamp)<<" proofStampAfter="<<qulonglong(proof->stamp());
    return result;
}

identity::PasswordChangeResult changePassword(identity::BoundedAuthenticationWorker &worker,
    const QString &token, const QString &oldPassword, const QString &newPassword) {
    identity::PasswordChangeRequest request;
    request.rawToken = token; request.currentPassword = oldPassword; request.newPassword = newPassword;
    auto submitted = worker.submit(std::move(request));
    if (!submitted.accepted()) return {};
    submitted.result.waitForFinished(); return submitted.result.result();
}

identity::CurrentSessionResult current(identity::BoundedAuthenticationWorker &worker, const QString &token) {
    auto submitted = worker.submit(identity::CurrentSessionRequest{token, {}, false});
    if (!submitted.accepted()) return {};
    submitted.result.waitForFinished(); return submitted.result.result();
}

QSet<QString> collectStrings(QSqlQuery &query) {
    QSet<QString> values; while (query.next()) values.insert(query.value(0).toString()); return values;
}

// Safe structural state only. Credential material is checked with boolean equality
// or absence, so a failed assertion never prints salt, key or a password.
QVariantList structuralState(QSqlDatabase &db) {
    const QStringList statements = {
        "SELECT COUNT(*),COALESCE(SUM(row_version),0),COALESCE(SUM(authz_version),0),COALESCE(SUM(password_change_required),0) FROM iam_users",
        "SELECT COUNT(*),COALESCE(SUM(row_version),0) FROM iam_roles",
        "SELECT COUNT(*) FROM iam_role_permissions",
        "SELECT COUNT(*) FROM iam_role_delegable_permissions",
        "SELECT COUNT(*),COALESCE(SUM(enabled),0),COALESCE(SUM(row_version),0) FROM iam_subject_role_scope_bindings",
        "SELECT COUNT(*) FROM iam_project_users",
        "SELECT COUNT(*) FROM iam_project_roles",
        "SELECT COUNT(*),COALESCE(SUM(revoked_at IS NOT NULL),0),COALESCE(SUM(row_version),0) FROM iam_sessions",
        "SELECT COUNT(*) FROM iam_administration_audit"
    };
    QVariantList values;
    for (const auto &statement : statements) {
        QSqlQuery query(db);
        if (!query.exec(statement) || !query.next()) return {};
        for (int i = 0; i < query.record().count(); ++i) values.push_back(query.value(i));
    }
    return values;
}
}

class TestMySqlIdentityMaintenance final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void leaseCasRecoveryAndAuditRollback();
    void publicationTransitionAndInterruptedRecoveryAreAuditedAtomically();
    void emptyPublicationRecoveryIsAtomicAndReleasesGate();
    void unsettledPublicationBlocksOtherTasksAcrossConnections();
    void committedScopeGraphLoaderFailureNeverReopensOldView();
    void heldPasswordJobKeepsNativeSqlLeaseProofCurrent();
    void heldPasswordJobRejectsNativeLeaseLossWithoutRevival();
private:
    MySqlProbeConfig m_config;
    QString m_password;
    app::AppConfig::IdentitySettings m_settings;
    std::shared_ptr<TestSecrets> m_secrets;
};

void TestMySqlIdentityMaintenance::initTestCase() {
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_identity_maintenance_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable identity-maintenance MySQL database is required");
    m_config.host = QStringLiteral("127.0.0.1");
    m_config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    if (!m_config.port) m_config.port = 3306;
    m_config.databaseName = database;
    m_config.username = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME", "root");
    m_password = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = m_config;
    options.actor = QStringLiteral("identity-maintenance-test"); options.backupConfirmed = true;
    auto migrated = MySqlMigrationRunner::apply(options, m_password, migrations.value());
    QVERIFY2(migrated, migrated ? "" : qPrintable(migrated.error().diagnosticCode));
    QCOMPARE(migrated.value().versionAfter, migrations.value().constLast().logicalVersion);
    m_settings.enabled = true; m_settings.bootstrapDefaultAdministrator = true;
    m_settings.bootstrapInitialPasswordSecretRef = QStringLiteral("env:MAINTENANCE_TEST_BOOTSTRAP");
    m_settings.mysql.host = m_config.host; m_settings.mysql.port = m_config.port;
    m_settings.mysql.databaseName = database; m_settings.mysql.username = m_config.username;
    m_settings.mysql.allowEmptyPassword = m_password.isEmpty();
    m_settings.mysql.passwordSecretRef = QStringLiteral("env:MAINTENANCE_TEST_DATABASE");
    m_settings.passwordPepperSecretRefs.insert(QStringLiteral("identity.password.pepper.v1"),
        QStringLiteral("env:MAINTENANCE_TEST_PEPPER"));
    m_secrets = std::make_shared<TestSecrets>(m_password);
}

void TestMySqlIdentityMaintenance::leaseCasRecoveryAndAuditRollback() {
    auto worker = app::createMySqlAuthenticationWorker(m_settings, m_secrets);
    QVERIFY(worker); QString error; QVERIFY2(worker->start(&error), qPrintable(error));
    auto duplicateWorker=app::createMySqlAuthenticationWorker(m_settings,m_secrets);QVERIFY(duplicateWorker);
    QString duplicateError;QVERIFY(!duplicateWorker->start(&duplicateError));
    QVERIFY(!duplicateWorker->authorizationLeaseProof()->usable());QVERIFY(duplicateWorker->stop());
    auto bootstrap = login(*worker, bootstrapPassword); QVERIFY(bootstrap.succeeded());
    QVERIFY(!bootstrap.success->user.passwordChangeRequired);
    QCOMPARE(changePassword(*worker, bootstrap.success->issuedSession.rawToken,
        bootstrapPassword, originalPassword).outcome, identity::PasswordChangeOutcome::Success);
    auto original = login(*worker, originalPassword); QVERIFY(original.succeeded());
    const auto oldToken = original.success->issuedSession.rawToken;

    // These are the same acquire/inspect/recover paths used by the offline CLI.
    auto blocked = MySqlIdentityMaintenance::acquire(m_config, m_password);
    QVERIFY(!blocked); QCOMPARE(blocked.error().diagnosticCode, QStringLiteral("IAM_SERVICE_OR_RECOVERY_ALREADY_ACTIVE"));
    identity::UserAccount unavailable;
    QVERIFY(!app::inspectMySqlAdministrator(m_settings, *m_secrets, &unavailable, &error));
    QVERIFY(!app::recoverMySqlAdministrator(m_settings, *m_secrets,
        u"env:MAINTENANCE_TEST_RECOVERY", original.success->user.rowVersion, &error));
    QVERIFY(current(*worker, oldToken).succeeded());
    QVERIFY(worker->stop());

    SqlFixture fixture(m_config, m_password); QVERIFY(fixture.db.isOpen());
    QSqlQuery sql(fixture.db);
    {
        // Exercise the three disposable, thread-owned session readers with
        // the worker stopped. No connection is borrowed from the lease thread.
        const auto existing = QSqlDatabase::connectionNames();
        auto config = m_config;
        config.connectOptions += QStringLiteral(";MYSQL_OPT_RECONNECT=0");
        auto users = MySqlIdentityRepository::connect(config, m_password);
        auto roles = MySqlAuthorizationRepository::connect(config, m_password);
        auto sessions = MySqlSessionRepository::connect(config, m_password);
        QVERIFY(users && roles && sessions);
        int resolutions = 0;
        const auto resolve = [&]() -> std::optional<QString> { ++resolutions; return m_password; };
        QVERIFY(users.value()->enableConnectionRecovery(resolve));
        QVERIFY(roles.value()->enableConnectionRecovery(resolve));
        QVERIFY(sessions.value()->enableConnectionRecovery(resolve));
        identity::SessionService reader(*users.value(), *roles.value(), *sessions.value(), {});
        const auto check = [&] {
            return reader.currentSession({oldToken, QDateTime::currentDateTimeUtc(), false});
        };
        QHash<QString, int> readers;
        for (const auto &name : QSqlDatabase::connectionNames()) {
            if (existing.contains(name)) continue;
            auto db = QSqlDatabase::database(name, false);
            QVERIFY(db.isOpen());
            QCOMPARE(db.databaseName(), config.databaseName);
            QSqlQuery own(db);
            QVERIFY(own.exec("SHOW SESSION STATUS LIKE 'Com_select'"));
            QVERIFY(own.next());
            readers.insert(name, own.value(1).toInt());
        }
        QCOMPARE(readers.size(), 3);
        const auto before = check();
        QVERIFY(before.succeeded());
        QCOMPARE(resolutions, 0);
        for (auto it = readers.cbegin(); it != readers.cend(); ++it) {
            auto db = QSqlDatabase::database(it.key(), false);
            QSqlQuery own(db);
            QVERIFY(own.exec("SHOW SESSION STATUS LIKE 'Com_select'"));
            QVERIFY(own.next());
            // A preflight SELECT 1 would double the query count here.
            QCOMPARE(own.value(1).toInt() - it.value(), 1);
            own.finish();
            QVERIFY(own.exec("SELECT CONNECTION_ID()"));
            QVERIFY(own.next());
            const auto id = own.value(0).toULongLong();
            QVERIFY(id > 0);
            own.finish();
            QVERIFY(sql.exec(QStringLiteral("KILL CONNECTION %1").arg(id)));
        }
        const auto after = check();
        QVERIFY2(after.succeeded(), qPrintable(QString::number(int(after.diagnostic))));
        QCOMPARE(resolutions, 3);
        QCOMPARE(after.success->session.rowVersion, before.success->session.rowVersion);
        QCOMPARE(after.success->user.userId, before.success->user.userId);
        QCOMPARE(after.success->authorization.authzVersion, before.success->authorization.authzVersion);
        QVERIFY(check().succeeded());
        QCOMPARE(resolutions, 3);
    }
    // A removed project retains its historical binding, but is no longer a
    // current membership. Emergency recovery must never rejoin that project.
    QVERIFY(sql.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('removed-project','Removed project','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    QVERIFY(sql.exec("INSERT INTO iam_project_roles(project_id,role_id) VALUES('removed-project','builtin-administrator')"));
    QVERIFY(sql.exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES('removed-admin-history','human_user','builtin-admin','builtin-administrator','removed-project','project','removed-project',0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    auto leaseResult = MySqlIdentityMaintenance::acquire(m_config, m_password);
    QVERIFY2(leaseResult, leaseResult ? "" : qPrintable(leaseResult.error().diagnosticCode));
    auto lease = leaseResult.takeValue(); QVERIFY(lease->verifyLease());
    auto administrator = lease->inspectAdministrator(); QVERIFY(administrator);
    QCOMPARE(administrator.value().userId, QStringLiteral("builtin-admin"));
    QCOMPARE(administrator.value().rowVersion, original.success->user.rowVersion);
    const auto expected = administrator.value().rowVersion;
    TestPeppers peppers; auto hash = identity::PasswordHasher{}.create(recoveryPassword, peppers);
    QVERIFY(hash.succeeded());
    const auto beforeConflict = structuralState(fixture.db); QVERIFY(!beforeConflict.isEmpty());
    QVERIFY(sql.exec("SELECT derived_key FROM iam_password_credentials WHERE user_id='builtin-admin'")); QVERIFY(sql.next());
    const auto previousKey = sql.value(0).toByteArray(); sql.finish();
    auto conflict = lease->recoverAdministrator(expected - 1, *hash.record, QDateTime::currentDateTimeUtc());
    QVERIFY(!conflict); QCOMPARE(conflict.error().code, persistence::DbErrorCode::Conflict);
    QCOMPARE(structuralState(fixture.db), beforeConflict);
    QVERIFY(sql.exec("SELECT derived_key FROM iam_password_credentials WHERE user_id='builtin-admin'")); QVERIFY(sql.next());
    QVERIFY(sql.value(0).toByteArray() == previousKey); sql.finish();

    QVERIFY(sql.exec("DELETE FROM iam_password_credentials WHERE user_id='builtin-admin'"));
    auto withoutCredential = lease->inspectAdministrator(); QVERIFY(withoutCredential);
    QCOMPARE(withoutCredential.value().rowVersion, expected);
    const auto beforeRefusal = structuralState(fixture.db); QVERIFY(!beforeRefusal.isEmpty());
    QVERIFY(sql.exec("CREATE TRIGGER deny_maintenance_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
    auto refused = lease->recoverAdministrator(expected, *hash.record, QDateTime::currentDateTimeUtc());
    QVERIFY(!refused); QCOMPARE(structuralState(fixture.db), beforeRefusal);
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_password_credentials WHERE user_id='builtin-admin'")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(), 0); sql.finish();
    QVERIFY(sql.exec("DROP TRIGGER deny_maintenance_audit"));
    auto recovered = lease->recoverAdministrator(expected, *hash.record, QDateTime::currentDateTimeUtc());
    QVERIFY2(recovered, recovered ? "" : qPrintable(recovered.error().diagnosticCode));
    auto fresh = lease->inspectAdministrator(); QVERIFY(fresh);
    QCOMPARE(fresh.value().rowVersion, expected + 1);
    QCOMPARE(fresh.value().authzVersion, administrator.value().authzVersion + 1);
    QVERIFY(!fresh.value().passwordChangeRequired); QVERIFY(fresh.value().enabled);
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_sessions WHERE user_id='builtin-admin' AND revoked_at IS NULL")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(), 0); sql.finish();
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_project_users WHERE project_id='removed-project' AND user_id='builtin-admin'")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(), 0); sql.finish();
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_subject_role_scope_bindings WHERE project_id='removed-project' AND subject_id='builtin-admin' AND enabled=1")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(), 0); sql.finish();
    QVERIFY(sql.exec("SELECT role_id FROM iam_subject_role_scope_bindings WHERE subject_id='builtin-admin' AND enabled=1"));
    const auto activeRoles = collectStrings(sql); QCOMPARE(activeRoles.size(), 1); const auto recoveryRole = *activeRoles.cbegin();
    sql.prepare("SELECT permission_key FROM iam_role_permissions WHERE role_id=?"); sql.addBindValue(recoveryRole); QVERIFY(sql.exec());
    const auto execution = collectStrings(sql);
    const QSet<QString> identityOnly = {"workspace.engineering.enter", "workspace.diagnostics.enter", "project.read",
        "identity.password.change_self", "iam.user.read", "iam.user.manage", "iam.user.reset_password", "iam.member.manage",
        "iam.session.read", "iam.session.revoke", "iam.role.read", "iam.role.manage", "iam.system.read", "iam.system.manage", "audit.read", "audit.export"};
    QCOMPARE(execution, identityOnly);
    sql.prepare("SELECT permission_key FROM iam_role_delegable_permissions WHERE role_id=?"); sql.addBindValue(recoveryRole); QVERIFY(sql.exec());
    QCOMPARE(collectStrings(sql), identity::PermissionCatalog::knownPermissions());
    auto auditRepository = MySqlAuditRepository::connect(m_config, m_password); QVERIFY(auditRepository);
    auto audit = auditRepository.value()->readPage({"default-project", 0, 0, 1000}); QVERIFY(audit);
    int recoveries = 0;
    for (const auto &record : audit.value().records) {
        if (record.record.event.action != QStringLiteral("identity.recovery")) continue;
        ++recoveries; QVERIFY(identity::audit::AuditWriter::verify(record.record));
        QCOMPARE(record.record.event.context.reasonCode, QStringLiteral("EMERGENCY_ACCOUNT_RECOVERY"));
        QCOMPARE(record.record.event.context.sourceId, QStringLiteral("local-cli"));
        QVERIFY(record.record.event.context.sessionId.isEmpty());
        QCOMPARE(record.record.event.details.value("passwordChangeRequired"), QJsonValue(false));
    }
    QCOMPARE(recoveries, 1);
    lease.reset();

    m_settings.bootstrapDefaultAdministrator = false;
    worker = app::createMySqlAuthenticationWorker(m_settings, m_secrets);
    QVERIFY(worker); QVERIFY2(worker->start(&error), qPrintable(error));
    QCOMPARE(current(*worker, oldToken).outcome, identity::CurrentSessionOutcome::InvalidSession);
    QCOMPARE(login(*worker, originalPassword).outcome, identity::AuthenticationOutcome::InvalidCredentials);
    auto restricted = login(*worker, recoveryPassword);
    QVERIFY2(restricted.succeeded(),qPrintable(QStringLiteral("outcome=%1 diagnostic=%2 workerRunning=%3 proofUsable=%4")
        .arg(int(restricted.outcome)).arg(int(restricted.diagnostic)).arg(worker->isRunning()).arg(worker->authorizationLeaseProof()->usable())));
    QVERIFY(!restricted.success->user.passwordChangeRequired);
    int recoveryBindings = 0;
    for (const auto &binding : restricted.success->authorization.bindings) {
        if (!binding.enabled) continue;
        ++recoveryBindings;
        QCOMPARE(binding.roleId, recoveryRole);
        QCOMPARE(binding.projectId, QStringLiteral("default-project"));
        QCOMPARE(binding.permissions, identityOnly);
        QCOMPARE(binding.delegablePermissions, identity::PermissionCatalog::knownPermissions());
    }
    QCOMPARE(recoveryBindings, 1);
    QCOMPARE(changePassword(*worker, restricted.success->issuedSession.rawToken, recoveryPassword, finalPassword).outcome,
        identity::PasswordChangeOutcome::Success);
    QCOMPARE(current(*worker, restricted.success->issuedSession.rawToken).outcome, identity::CurrentSessionOutcome::InvalidSession);
    auto usable = login(*worker, finalPassword); QVERIFY(usable.succeeded()); QVERIFY(!usable.success->user.passwordChangeRequired);
    int effectiveBindings = 0; int disabledOriginalBindings = 0;
    for (const auto &binding : usable.success->authorization.bindings) {
        if (binding.roleId == QStringLiteral("builtin-administrator")) {
            QVERIFY(!binding.enabled); ++disabledOriginalBindings;
        }
        if (!binding.enabled) continue;
        ++effectiveBindings; QCOMPARE(binding.roleId, recoveryRole);
        QCOMPARE(binding.projectId, QStringLiteral("default-project"));
        QCOMPARE(binding.permissions, identityOnly);
        QCOMPARE(binding.delegablePermissions, identity::PermissionCatalog::knownPermissions());
    }
    QCOMPARE(effectiveBindings, 1); QVERIFY(disabledOriginalBindings > 0);
    // Kill only this fixture's instance-lock connection. The already-running
    // backend must fail closed even though its separate SQL connections remain.
    QVERIFY(sql.exec("SELECT IS_USED_LOCK(CONCAT('powercomm.iam.',LEFT(SHA2(CONCAT(@@server_uuid,':',DATABASE()),256),40))),CONNECTION_ID()"));
    QVERIFY(sql.next()); const auto leaseConnection = sql.value(0).toULongLong();
    QVERIFY(leaseConnection > 0); QVERIFY(leaseConnection != sql.value(1).toULongLong()); sql.finish();
    const auto leaseProof=worker->authorizationLeaseProof();const auto leaseEpoch=leaseProof->stamp();QVERIFY(leaseProof->usable(leaseEpoch));
    auto runtime=std::make_shared<app::ScopeRuntime>(m_settings,m_secrets);runtime->setAuthorizationLeaseProof(leaseProof);QVERIFY2(runtime->start(&error),qPrintable(error));runtime->allowStartup();
    auto preparedResponse=transport::HttpResponse::json({{"fixturePayload","generated-before-lease-loss"}});
    preparedResponse.outboundGuard=runtime->guard(runtime->generation());bool initiallyEnqueued=false;
    QVERIFY(preparedResponse.outboundGuard([&]{initiallyEnqueued=true;}));QVERIFY(initiallyEnqueued);
    std::atomic<int> leaseLossNotifications{0};worker->setAuthorizationLeaseLostHandler([&,runtime]{++leaseLossNotifications;runtime->invalidateLease();});
    QVERIFY(sql.exec(QStringLiteral("KILL CONNECTION %1").arg(leaseConnection)));
    // No request is submitted: the owner-thread heartbeat must notice the real
    // killed SQL lock connection, invalidate already-issued proof, and notify.
    QTRY_VERIFY_WITH_TIMEOUT(leaseLossNotifications.load()>0,2500);
    QVERIFY(!leaseProof->usable(leaseEpoch));QTRY_VERIFY_WITH_TIMEOUT(!worker->isRunning(),2500);
    bool obsoleteEnqueued=false;QVERIFY(!preparedResponse.outboundGuard([&]{obsoleteEnqueued=true;}));QVERIFY(!obsoleteEnqueued);
    QCOMPARE(current(*worker, usable.success->issuedSession.rawToken).outcome, identity::CurrentSessionOutcome::ServiceUnavailable);
    QElapsedTimer quarantine;quarantine.start();
    auto replacementLease = MySqlIdentityMaintenance::acquire(m_config, m_password); QVERIFY(replacementLease);
    QVERIFY(quarantine.elapsed()>=identity::AuthorizationLeaseProof::LifetimeMilliseconds);
    QVERIFY(replacementLease.value()->inspectAdministrator());
    runtime->stop();
    QVERIFY(worker->stop());
}

void TestMySqlIdentityMaintenance::heldPasswordJobKeepsNativeSqlLeaseProofCurrent() {
    // A separate restricted account keeps this slot independent of whether
    // the existing administrator recovery slot ran in this disposable DB.
    SqlFixture fixture(m_config,m_password);QVERIFY(fixture.db.isOpen());QSqlQuery sql(fixture.db);
    TestPeppers peppers;const auto hash=identity::PasswordHasher{}.create(recoveryPassword,peppers);QVERIFY(hash.succeeded());
    QVERIFY(sql.exec("INSERT INTO iam_users(user_id,username,username_normalized,display_name,enabled,password_change_required,authz_version,row_version,created_at,updated_at) VALUES('held-kdf-user','held-kdf-user','held-kdf-user','Held KDF fixture',1,1,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    sql.prepare("INSERT INTO iam_password_credentials(user_id,algorithm,format_version,iterations,salt,derived_key,pepper_ref,created_at,updated_at) VALUES('held-kdf-user',?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
    for(const auto &value:QVariantList{hash.record->algorithm,hash.record->formatVersion,hash.record->iterations,hash.record->salt,hash.record->derivedKey,hash.record->pepperRef})sql.addBindValue(value);
    QVERIFY(sql.exec());sql.finish();
    auto settings=m_settings;settings.bootstrapDefaultAdministrator=false;
    auto worker=app::createMySqlAuthenticationWorker(settings,m_secrets);QVERIFY(worker);QString error;QVERIFY2(worker->start(&error),qPrintable(error));
    const auto proof=worker->authorizationLeaseProof();const auto epoch=proof->stamp();QVERIFY(proof->usable(epoch));
    const QString leaseQuery="SELECT IS_USED_LOCK(CONCAT('powercomm.iam.',LEFT(SHA2(CONCAT(@@server_uuid,':',DATABASE()),256),40))),CONNECTION_ID()";
    QVERIFY(sql.exec(leaseQuery));QVERIFY(sql.next());const auto owner=sql.value(0).toULongLong();QVERIFY(owner>0);QVERIFY(owner!=sql.value(1).toULongLong());sql.finish();
    bool released=false;const auto release=qScopeGuard([&]{if(!released)m_secrets->releasePepperResolution();});
    m_secrets->blockNextPepperResolution();
    identity::AuthenticationRequest request;request.username="held-kdf-user";request.password=recoveryPassword;request.sourceKey="held-kdf-test";
    auto submitted=worker->submit(std::move(request));QVERIFY(submitted.accepted());
    QTRY_VERIFY_WITH_TIMEOUT(m_secrets->pepperResolutionBlocked(),3000);
    QElapsedTimer held;held.start();int nativeLeaseReads=0;
    while(held.elapsed()<1800){
        QTest::qWait(200);
        QVERIFY(sql.exec(leaseQuery));QVERIFY(sql.next());QCOMPARE(sql.value(0).toULongLong(),owner);sql.finish();++nativeLeaseReads;
        QVERIFY(!submitted.result.isFinished());
    }
    qInfo().nospace()<<"IAM_HELD_KDF elapsedMs="<<held.elapsed()<<" nativeLeaseReads="<<nativeLeaseReads
        <<" sqlOwnerUnchanged=true authenticationPending="<<!submitted.result.isFinished()
        <<" proofUsable="<<proof->usable(epoch)<<" sameProofEpoch="<<(proof->stamp()==epoch);
    // The unchanged real SQL owner must be observed during a bounded KDF wait.
    // An already expired proof must never be revived to make this assertion pass.
    QVERIFY(proof->usable(epoch));QCOMPARE(proof->stamp(),epoch);
    m_secrets->releasePepperResolution();released=true;
    QTRY_VERIFY_WITH_TIMEOUT(submitted.result.isFinished(),10000);const auto result=submitted.result.result();
    QVERIFY2(result.succeeded(),qPrintable(QStringLiteral("outcome=%1 diagnostic=%2").arg(int(result.outcome)).arg(int(result.diagnostic))));
    QVERIFY(result.success->user.passwordChangeRequired);QVERIFY(result.success->authorization.bindings.isEmpty());
    QVERIFY(proof->usable(epoch));QCOMPARE(proof->stamp(),epoch);QVERIFY(worker->stop());
}

void TestMySqlIdentityMaintenance::heldPasswordJobRejectsNativeLeaseLossWithoutRevival() {
    SqlFixture fixture(m_config,m_password);QVERIFY(fixture.db.isOpen());QSqlQuery sql(fixture.db);
    TestPeppers peppers;const auto hash=identity::PasswordHasher{}.create(recoveryPassword,peppers);QVERIFY(hash.succeeded());
    QVERIFY(sql.exec("INSERT INTO iam_users(user_id,username,username_normalized,display_name,enabled,password_change_required,authz_version,row_version,created_at,updated_at) VALUES('held-kdf-lost-user','held-kdf-lost-user','held-kdf-lost-user','Held KDF lease loss',1,1,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    sql.prepare("INSERT INTO iam_password_credentials(user_id,algorithm,format_version,iterations,salt,derived_key,pepper_ref,created_at,updated_at) VALUES('held-kdf-lost-user',?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
    for(const auto &value:QVariantList{hash.record->algorithm,hash.record->formatVersion,hash.record->iterations,hash.record->salt,hash.record->derivedKey,hash.record->pepperRef})sql.addBindValue(value);
    QVERIFY(sql.exec());sql.finish();
    auto settings=m_settings;settings.bootstrapDefaultAdministrator=false;
    std::atomic_int leaseLossNotifications{0};auto worker=app::createMySqlAuthenticationWorker(settings,m_secrets);QVERIFY(worker);
    worker->setAuthorizationLeaseLostHandler([&]{++leaseLossNotifications;});QString error;QVERIFY2(worker->start(&error),qPrintable(error));
    const auto proof=worker->authorizationLeaseProof();const auto epoch=proof->stamp();QVERIFY(proof->usable(epoch));
    const QString leaseQuery="SELECT IS_USED_LOCK(CONCAT('powercomm.iam.',LEFT(SHA2(CONCAT(@@server_uuid,':',DATABASE()),256),40))),CONNECTION_ID()";
    QVERIFY(sql.exec(leaseQuery));QVERIFY(sql.next());const auto owner=sql.value(0).toULongLong();QVERIFY(owner>0);QVERIFY(owner!=sql.value(1).toULongLong());sql.finish();
    bool released=false;const auto release=qScopeGuard([&]{if(!released)m_secrets->releasePepperResolution();});
    m_secrets->blockNextPepperResolution();
    identity::AuthenticationRequest request;request.username="held-kdf-lost-user";request.password=recoveryPassword;request.sourceKey="held-kdf-loss-test";
    auto submitted=worker->submit(std::move(request));QVERIFY(submitted.accepted());
    QTRY_VERIFY_WITH_TIMEOUT(m_secrets->pepperResolutionBlocked(),3000);QVERIFY(!submitted.result.isFinished());
    QElapsedTimer lost;lost.start();QVERIFY(sql.exec(QStringLiteral("KILL CONNECTION %1").arg(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(submitted.result.isFinished(),identity::AuthorizationLeaseProof::LifetimeMilliseconds);
    const auto result=submitted.result.result();QCOMPARE(result.outcome,identity::AuthenticationOutcome::ServiceUnavailable);QVERIFY(!result.success);
    // This result must be available before releasing the actual KDF job, so
    // a late password match cannot become a session after the lease is lost.
    QVERIFY(m_secrets->pepperResolutionBlocked());QVERIFY(leaseLossNotifications.load()>0);QVERIFY(!proof->usable(epoch));
    const auto invalidEpoch=proof->stamp();QVERIFY(invalidEpoch!=epoch);
    const auto activeSessions=[&]{QSqlQuery query(fixture.db);return query.exec("SELECT COUNT(*) FROM iam_sessions WHERE user_id='held-kdf-lost-user' AND revoked_at IS NULL")&&query.next()?query.value(0).toInt():-1;};
    QCOMPARE(activeSessions(),0);
    qInfo().nospace()<<"IAM_HELD_KDF_LEASE_LOSS elapsedMs="<<lost.elapsed()<<" authenticationUnavailable=true kdfStillBlocked=true activeSessions="<<activeSessions();
    m_secrets->releasePepperResolution();released=true;
    QTRY_VERIFY_WITH_TIMEOUT(!m_secrets->pepperResolutionBlocked(),3000);
    QTRY_VERIFY_WITH_TIMEOUT(!worker->isRunning(),identity::AuthorizationLeaseProof::LifetimeMilliseconds);
    QVERIFY(worker->stop()); // Joins the late KDF; no background result remains.
    QCOMPARE(activeSessions(),0);QVERIFY(!proof->usable(epoch));QVERIFY(!proof->usable());QCOMPARE(proof->stamp(),invalidEpoch);
    QCOMPARE(submitted.result.result().outcome,identity::AuthenticationOutcome::ServiceUnavailable);
    QCOMPARE(worker->submit(identity::AuthenticationRequest{}).status,identity::AuthenticationSubmitStatus::NotRunning);
}

void TestMySqlIdentityMaintenance::unsettledPublicationBlocksOtherTasksAcrossConnections() {
    using Status = project::PublicationTaskStatus;
    SqlFixture fixture(m_config, m_password); QVERIFY(fixture.db.isOpen()); QSqlQuery sql(fixture.db);
    const QByteArray model("{\"schemaVersion\":6,\"channels\":[]}");
    const auto digest = QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex();
    const auto seedProject = [&](const QString &projectId, const QString &revisionId) {
        sql.prepare("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES(?,?,'pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        sql.addBindValue(projectId); sql.addBindValue(projectId); if (!sql.exec()) return false;
        sql.prepare("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES(?,?,1,'draft','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        sql.addBindValue(revisionId); sql.addBindValue(projectId); if (!sql.exec()) return false;
        sql.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES(?,'gate-node',1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        sql.addBindValue(revisionId); sql.addBindValue(model); sql.addBindValue(digest); return sql.exec();
    };
    const auto seedTask = [&](const QString &id, const QString &projectId, const QString &revisionId, const QString &status) {
        sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES(?,?,?,'gate-node','gate-user','',1,1,?,1,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,'gate-node')");
        sql.addBindValue(id); sql.addBindValue(projectId); sql.addBindValue(revisionId); sql.addBindValue(digest); sql.addBindValue(status); sql.addBindValue(revisionId); return sql.exec();
    };
    QVERIFY(seedProject("gate-unknown-project", "gate-unknown-draft"));
    QVERIFY(seedTask("gate-unknown", "gate-unknown-project", "gate-unknown-draft", "actual_unknown"));
    QVERIFY(seedTask("gate-pending", "gate-unknown-project", "gate-unknown-draft", "pending_authorization"));
    auto first = MySqlPublicationTaskRepository::connect(m_config, m_password); QVERIFY(first);
    auto second = MySqlPublicationTaskRepository::connect(m_config, m_password); QVERIFY(second);
    project::PublicationTaskCreationRequest request;
    request.publicationId="gate-new"; request.projectId="gate-unknown-project"; request.revisionId="gate-unknown-draft";
    request.nodeId="gate-node"; request.sourceRowVersion=1; request.artifactRowVersion=1; request.activationRequired=true;
    const auto blockedCreate = second.value()->createPendingFromStored(request, u"gate-user");
    QVERIFY(!blockedCreate); QCOMPARE(blockedCreate.error().diagnosticCode, QString("PUBLICATION_UNSETTLED_TASK/gate-unknown"));
    QVERIFY(blockedCreate.error().userMessage.contains("gate-unknown"));
    const auto blockedDispatch = first.value()->transition(u"gate-pending", Status::PendingAuthorization, Status::Preparing, 1);
    QVERIFY(!blockedDispatch); QCOMPARE(blockedDispatch.error().diagnosticCode, QString("PUBLICATION_UNSETTLED_TASK/gate-unknown"));
    auto original = second.value()->find(u"gate-unknown"); QVERIFY(original && original.value());
    QCOMPARE(original.value()->status, Status::ActualUnknown);
    auto artifacts = MySqlNodeRuntimeArtifactRepository::connect(m_config, m_password); QVERIFY(artifacts);
    project::NodeDraftRuntimeModel replacement;
    replacement.projectId="gate-unknown-project"; replacement.revisionId="gate-unknown-draft";
    replacement.nodeId="gate-node"; replacement.sourceRowVersion=1;
    replacement.modelJson=model; replacement.modelSha256=digest;
    const auto refused = artifacts.value()->saveFromDraft(replacement, 1);
    QVERIFY(!refused); QCOMPARE(refused.error().diagnosticCode, QString("NODE_ARTIFACT_PUBLICATION_UNSETTLED/gate-unknown"));
    auto retained=artifacts.value()->find(u"gate-unknown-draft",u"gate-node"); QVERIFY(retained && retained.value());
    QCOMPARE(retained.value()->rowVersion,quint64(1)); QCOMPARE(retained.value()->modelSha256,digest);

    // Concurrent attempts in an unrelated project use separate database
    // connections. Exactly one may leave the inert pending state.
    QVERIFY(seedProject("gate-race-project", "gate-race-draft"));
    QVERIFY(seedTask("gate-race-a", "gate-race-project", "gate-race-draft", "pending_authorization"));
    QVERIFY(seedTask("gate-race-b", "gate-race-project", "gate-race-draft", "pending_authorization"));
    std::atomic_int ready{0};
    auto attempt = [&](const QString &id) {
        auto tasks = MySqlPublicationTaskRepository::connect(m_config, m_password);
        ++ready; while (ready.load() < 2) std::this_thread::yield();
        if (!tasks) return QStringLiteral("CONNECT_FAILED");
        const auto result = tasks.value()->transition(id, Status::PendingAuthorization, Status::Preparing, 1);
        return result ? QStringLiteral("OK") : result.error().diagnosticCode;
    };
    auto a=std::async(std::launch::async, attempt, QString("gate-race-a"));
    auto b=std::async(std::launch::async, attempt, QString("gate-race-b"));
    const auto ar=a.get(), br=b.get();
    QVERIFY2((ar=="OK" && br=="PUBLICATION_UNSETTLED_TASK/gate-race-a") ||
             (br=="OK" && ar=="PUBLICATION_UNSETTLED_TASK/gate-race-b"), qPrintable(ar+" / "+br));
}

void TestMySqlIdentityMaintenance::emptyPublicationRecoveryIsAtomicAndReleasesGate() {
    using Status=project::PublicationTaskStatus;
    SqlFixture fixture(m_config,m_password);QVERIFY(fixture.db.isOpen());QSqlQuery sql(fixture.db);
    QVERIFY(sql.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('empty-project','Empty recovery','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('empty-draft','empty-project',1,'draft','empty recovery',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    const QByteArray model("{\"schemaVersion\":6,\"channels\":[]}");const auto hash=QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex();
    sql.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('empty-draft','empty-node',1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");sql.addBindValue(model);sql.addBindValue(hash);QVERIFY(sql.exec());
    sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES('empty-task','empty-project','empty-draft','empty-node','test-actor','',1,1,?,1,'actual_unknown',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'empty-draft','empty-node')");sql.addBindValue(hash);QVERIFY(sql.exec());
    QVERIFY(fixture.db.transaction());auto head=MySqlEquipmentScopeRepository::lockHeadInTransaction(fixture.db,u"empty-project");QVERIFY(head);QVERIFY(fixture.db.commit());
    QVERIFY(sql.exec("UPDATE project_scope_security_heads SET pending_publication_id='empty-task' WHERE project_id='empty-project'"));QCOMPARE(sql.numRowsAffected(),1);
    auto tasks=MySqlPublicationTaskRepository::connect(m_config,m_password);QVERIFY(tasks);
    QVERIFY(!tasks.value()->reconcileObservedEmptyNode(u"empty-task",2,1));QVERIFY(!tasks.value()->reconcileObservedEmptyNode(u"empty-task",1,2));
    QVERIFY(sql.exec("CREATE TRIGGER deny_empty_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
    QVERIFY(!tasks.value()->reconcileObservedEmptyNode(u"empty-task",1,1));
    auto original=tasks.value()->find(u"empty-task");QVERIFY(original&&original.value());QCOMPARE(original.value()->status,Status::ActualUnknown);
    QVERIFY(sql.exec("SELECT pending_publication_id FROM project_scope_security_heads WHERE project_id='empty-project'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toString(),QString("empty-task"));sql.finish();
    QVERIFY(sql.exec("DROP TRIGGER deny_empty_audit"));
    const auto result=tasks.value()->reconcileObservedEmptyNode(u"empty-task",1,1);QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QCOMPARE(result.value().status,Status::Failed);
    QVERIFY(!tasks.value()->reconcileObservedEmptyNode(u"empty-task",1,1));
    QVERIFY(sql.exec("SELECT p.active_revision_id,p.project_status,h.pending_publication_id FROM projects p JOIN project_scope_security_heads h ON h.project_id=p.project_id WHERE p.project_id='empty-project'"));QVERIFY(sql.next());QVERIFY(sql.value(0).isNull());QCOMPARE(sql.value(1).toString(),QString("pending_activation"));QVERIFY(sql.value(2).isNull());sql.finish();
    auto audit=MySqlAuditRepository::connect(m_config,m_password);QVERIFY(audit);auto records=audit.value()->readPage({"empty-project",0,0,1000});QVERIFY(records);QCOMPARE(records.value().records.size(),1);QCOMPARE(records.value().records[0].record.event.context.reasonCode,QString("CONFIG_STATE_CONFIRMED_EMPTY_RUNTIME"));
    // Seed the next pending task as in the existing gate persistence fixture;
    // protocol artifact construction is covered by the runtime publication tests.
    QVERIFY(sql.exec("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) SELECT 'empty-retry',project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,'pending_authorization',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),revision_id,node_id FROM project_publication_tasks WHERE publication_id='empty-task'"));
    auto preparing=tasks.value()->transition(u"empty-retry",Status::PendingAuthorization,Status::Preparing,1);QVERIFY2(preparing,preparing?"":qPrintable(preparing.error().diagnosticCode));
}

void TestMySqlIdentityMaintenance::publicationTransitionAndInterruptedRecoveryAreAuditedAtomically() {
    using Status = project::PublicationTaskStatus;
    SqlFixture fixture(m_config, m_password); QVERIFY(fixture.db.isOpen()); QSqlQuery sql(fixture.db);
    QVERIFY(sql.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('maintenance-publication','Publication audit fixture','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('maintenance-draft','maintenance-publication',1,'draft','audit fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    const QByteArray runtimeModel("{\"schemaVersion\":6,\"channels\":[]}");
    const auto digest = QCryptographicHash::hash(runtimeModel, QCryptographicHash::Sha256).toHex();
    QVERIFY(project::validateForwardRuntimeModelArtifact(runtimeModel, digest));
    sql.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('maintenance-draft','maintenance-node',1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
    sql.addBindValue(runtimeModel); sql.addBindValue(digest); QVERIFY(sql.exec());
    // Stored task fixtures exercise persistence and restart reconciliation only;
    // no Forward node is contacted or configuration activated.
    for (const auto &entry : QList<QPair<QString, QString>>{{"maintenance-transition", "pending_authorization"}}) {
        sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES(?,'maintenance-publication','maintenance-draft','maintenance-node','original-initiator','',1,1,?,1,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'maintenance-draft','maintenance-node')");
        sql.addBindValue(entry.first); sql.addBindValue(digest); sql.addBindValue(entry.second); QVERIFY(sql.exec());
    }
    auto tasksResult = MySqlPublicationTaskRepository::connect(m_config, m_password); QVERIFY(tasksResult);
    auto tasks = tasksResult.takeValue();
    QVERIFY(sql.exec("CREATE TRIGGER deny_publication_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
    QVERIFY(!tasks->transition(u"maintenance-transition", Status::PendingAuthorization, Status::Preparing, 1));
    auto unchanged = tasks->find(u"maintenance-transition"); QVERIFY(unchanged); QVERIFY(unchanged.value());
    QCOMPARE(unchanged.value()->status, Status::PendingAuthorization); QCOMPARE(unchanged.value()->rowVersion, quint64(1));
    QVERIFY(sql.exec("DROP TRIGGER deny_publication_audit"));
    auto transitioned = tasks->transition(u"maintenance-transition", Status::PendingAuthorization, Status::Preparing, 1);
    QVERIFY(transitioned); QCOMPARE(transitioned.value().rowVersion, quint64(2));
    // Recovery must also handle overlapping states left by older versions.
    for (const auto &entry : QList<QPair<QString, QString>>{{"maintenance-before", "prepared"}, {"maintenance-after", "activating"}}) {
        sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES(?,'maintenance-publication','maintenance-draft','maintenance-node','original-initiator','',1,1,?,1,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'maintenance-draft','maintenance-node')");
        sql.addBindValue(entry.first); sql.addBindValue(digest); sql.addBindValue(entry.second); QVERIFY(sql.exec());
    }
    QVERIFY(sql.exec("CREATE TRIGGER deny_publication_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
    QVERIFY(!tasks->reconcileInterrupted());
    auto before = tasks->find(u"maintenance-before"); auto after = tasks->find(u"maintenance-after"); unchanged = tasks->find(u"maintenance-transition");
    QVERIFY(before && before.value()); QVERIFY(after && after.value()); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(before.value()->status, Status::Prepared); QCOMPARE(before.value()->rowVersion, quint64(1));
    QCOMPARE(after.value()->status, Status::Activating); QCOMPARE(after.value()->rowVersion, quint64(1));
    QCOMPARE(unchanged.value()->status, Status::Preparing); QCOMPARE(unchanged.value()->rowVersion, quint64(2));
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE project_id='maintenance-publication'")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(), 1); sql.finish();
    QVERIFY(sql.exec("DROP TRIGGER deny_publication_audit"));
    auto reconciled = tasks->reconcileInterrupted(); QVERIFY(reconciled);
    QCOMPARE(reconciled.value().failedBeforeActivation, quint64(2)); QCOMPARE(reconciled.value().actualUnknownAfterActivation, quint64(1));
    auto duplicate = tasks->reconcileInterrupted(); QVERIFY(duplicate);
    QCOMPARE(duplicate.value().failedBeforeActivation, quint64(0)); QCOMPARE(duplicate.value().actualUnknownAfterActivation, quint64(0));
    auto auditRepository = MySqlAuditRepository::connect(m_config, m_password); QVERIFY(auditRepository);
    auto audit = auditRepository.value()->readPage({"maintenance-publication", 0, 0, 1000}); QVERIFY(audit);
    QCOMPARE(audit.value().records.size(), 4);
    for (const auto &record : audit.value().records) {
        QVERIFY(identity::audit::AuditWriter::verify(record.record)); const auto &event = record.record.event;
        QCOMPARE(event.actorId, QStringLiteral("original-initiator")); QCOMPARE(event.moduleId, QStringLiteral("project"));
        QCOMPARE(event.context.sourceId, QStringLiteral("publication.repository")); QCOMPARE(event.context.configRevision, QStringLiteral("maintenance-draft"));
        QCOMPARE(event.context.taskId, event.subjectId); QVERIFY(event.context.sessionId.isEmpty());
        QCOMPARE(event.context.reasonCode, event.action == QStringLiteral("project.publication.recovery")
            ? QStringLiteral("INTERRUPTED_TASK_RECOVERY") : QStringLiteral("SYSTEM_TASK_TRANSITION"));
    }

    // A fresh ConfigState can prove the node still runs the previous immutable
    // baseline. Resolving actual_unknown to failed must retain that decision.
    QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('maintenance-baseline','maintenance-publication',2,'published','previous baseline',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    const QByteArray baselineModel("{\"schemaVersion\":6,\"channels\":[]}");
    const auto baselineDigest = QCryptographicHash::hash(baselineModel, QCryptographicHash::Sha256).toHex();
    QVERIFY(project::validateForwardRuntimeModelArtifact(baselineModel, baselineDigest));
    sql.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('maintenance-baseline','maintenance-node',1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
    sql.addBindValue(baselineModel); sql.addBindValue(baselineDigest); QVERIFY(sql.exec());
    QVERIFY(sql.exec("UPDATE projects SET project_status='active',active_revision_id='maintenance-baseline',row_version=2,updated_at=UTC_TIMESTAMP(6) WHERE project_id='maintenance-publication'"));
    // The legacy-baseline fixture must have the same persistent security
    // graph that startup creates for an already active project.
    auto scope = MySqlEquipmentScopeRepository::connect(m_config, m_password); QVERIFY(scope);
    const auto baselineGraphs = scope.value()->loadAllCurrent();
    QVERIFY2(baselineGraphs, baselineGraphs ? "" : qPrintable(baselineGraphs.error().diagnosticCode));
    sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES('maintenance-observed','maintenance-publication','maintenance-draft','maintenance-node','original-initiator','maintenance-baseline',1,1,?,0,'actual_unknown',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'maintenance-draft','maintenance-node')");
    sql.addBindValue(digest); QVERIFY(sql.exec());
    QVERIFY(sql.exec("CREATE TRIGGER deny_publication_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
    QVERIFY(!tasks->reconcileObservedSingleNode(u"maintenance-observed", 1, 2,
        u"maintenance-baseline", u"previous-publication", baselineDigest));
    auto observed = tasks->find(u"maintenance-observed"); QVERIFY(observed && observed.value());
    QCOMPARE(observed.value()->status, Status::ActualUnknown); QCOMPARE(observed.value()->rowVersion, quint64(1));
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE project_id='maintenance-publication'")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(), 4); sql.finish();
    QVERIFY(sql.exec("DROP TRIGGER deny_publication_audit"));
    auto confirmed = tasks->reconcileObservedSingleNode(u"maintenance-observed", 1, 2,
        u"maintenance-baseline", u"previous-publication", baselineDigest);
    QVERIFY2(confirmed, confirmed ? "" : qPrintable(confirmed.error().diagnosticCode));
    QCOMPARE(confirmed.value().status, Status::Failed); QCOMPARE(confirmed.value().rowVersion, quint64(2));
    QVERIFY(!tasks->reconcileObservedSingleNode(u"maintenance-observed", 1, 2,
        u"maintenance-baseline", u"previous-publication", baselineDigest));
    auto terminalAudit = auditRepository.value()->readPage({"maintenance-publication", 0, 0, 1000}); QVERIFY(terminalAudit);
    QCOMPARE(terminalAudit.value().records.size(), 5); int observedEvents = 0;
    for (const auto &record : terminalAudit.value().records) {
        const auto &event = record.record.event;
        if (event.subjectId != QStringLiteral("maintenance-observed")) continue;
        ++observedEvents; QVERIFY(identity::audit::AuditWriter::verify(record.record));
        QCOMPARE(event.action, QStringLiteral("project.publication.reconcile"));
        QCOMPARE(event.context.reasonCode, QStringLiteral("CONFIG_STATE_CONFIRMED_PREVIOUS_REVISION"));
        QCOMPARE(event.context.taskId, QStringLiteral("maintenance-observed"));
        QCOMPARE(event.details.value("fromState").toString(), QStringLiteral("actual_unknown"));
        QCOMPARE(event.details.value("taskState").toString(), QStringLiteral("failed"));
    }
    QCOMPARE(observedEvents, 1);
}

void TestMySqlIdentityMaintenance::committedScopeGraphLoaderFailureNeverReopensOldView()
{
    SqlFixture fixture(m_config,m_password);QVERIFY(fixture.db.isOpen());QSqlQuery sql(fixture.db);
    QVERIFY(sql.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('scope-loader-project','装载故障回归','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('scope-loader-revision','scope-loader-project',1,'published','loader fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    QVERIFY(sql.exec("UPDATE projects SET active_revision_id='scope-loader-revision',project_status='active' WHERE project_id='scope-loader-project'"));
    auto worker=app::createMySqlAuthenticationWorker(m_settings,m_secrets);QVERIFY(worker);QString error;QVERIFY2(worker->start(&error),qPrintable(error));
    const auto proof=worker->authorizationLeaseProof();
    auto runtime=std::make_shared<app::ScopeRuntime>(m_settings,m_secrets);runtime->setAuthorizationLeaseProof(proof);
    QVERIFY2(runtime->start(&error),qPrintable(error));runtime->allowStartup();QVERIFY(runtime->isOpen(u"scope-loader-project"));
    const auto committed=runtime->currentStamp(u"scope-loader-project");QVERIFY(committed);QCOMPARE(committed->graphVersion,quint64(1));
    auto revisionGuard=runtime->guardRevision(u"scope-loader-project",u"scope-loader-revision");QVERIFY(revisionGuard);
    QVERIFY(!runtime->guardRevision(u"scope-loader-project",u"wrong-revision"));
    bool revisionSent=false;QVERIFY(revisionGuard([&]{revisionSent=true;}));QVERIFY(revisionSent);
    auto oldGuard=runtime->guard(runtime->generation(),"scope-loader-project",true);bool sent=false;QVERIFY(oldGuard([&]{sent=true;}));QVERIFY(sent);

    // The pending marker is a real committed SQL record. A new runtime object
    // reads it after the old cache has been destroyed; no live node is faked.
    QVERIFY(sql.exec("UPDATE project_scope_security_heads SET pending_publication_id='scope-loader-publication' WHERE project_id='scope-loader-project'"));
    runtime->closeProject(u"scope-loader-project");revisionSent=false;
    QVERIFY(!revisionGuard([&]{revisionSent=true;}));QVERIFY(!revisionSent);
    QVERIFY(!runtime->guardPendingPublicationScopeForTests(*committed,u"scope-loader-publication"));
    QSignalSpy pendingLoaded(runtime.get(),&app::ScopeRuntime::refreshed);
    runtime->reload("scope-loader-project",false);QTRY_VERIFY_WITH_TIMEOUT(!pendingLoaded.isEmpty(),5000);
    QVERIFY(!runtime->isOpen(u"scope-loader-project"));
    QVERIFY(!runtime->resolve(u"scope-loader-project",identity::ScopeType::Project,u"scope-loader-project"));
    auto pendingGuard=runtime->guardPendingPublicationScopeForTests(*committed,u"scope-loader-publication");QVERIFY(pendingGuard);
    QVERIFY(!runtime->guardPendingPublicationScopeForTests(*committed,u"another-publication"));
    auto wrongStamp=*committed;++wrongStamp.iamVersion;
    QVERIFY(!runtime->guardPendingPublicationScopeForTests(wrongStamp,u"scope-loader-publication"));
    wrongStamp=*committed;wrongStamp.revisionId="other-revision";
    QVERIFY(!runtime->guardPendingPublicationScopeForTests(wrongStamp,u"scope-loader-publication"));
    bool pendingSent=false;QVERIFY(pendingGuard([&]{pendingSent=true;}));QVERIFY(pendingSent);
    pendingLoaded.clear();runtime->reload("scope-loader-project",false);pendingSent=false;
    QVERIFY(!pendingGuard([&]{pendingSent=true;}));QVERIFY(!pendingSent);
    QVERIFY(!runtime->guardPendingPublicationScopeForTests(*committed,u"scope-loader-publication"));
    QTRY_VERIFY_WITH_TIMEOUT(!pendingLoaded.isEmpty(),5000);
    pendingGuard=runtime->guardPendingPublicationScopeForTests(*committed,u"scope-loader-publication");QVERIFY(pendingGuard);
    auto mutation=runtime->authorizationMutation();QVERIFY(mutation);pendingSent=false;
    QVERIFY(!pendingGuard([&]{pendingSent=true;}));QVERIFY(!pendingSent);
    mutation.reset();pendingGuard={};
    runtime->stop();sent=false;QVERIFY(!oldGuard([&]{sent=true;}));QVERIFY(!sent);oldGuard={};revisionGuard={};runtime.reset();
    runtime=std::make_shared<app::ScopeRuntime>(m_settings,m_secrets);runtime->setAuthorizationLeaseProof(proof);
    QVERIFY2(runtime->start(&error),qPrintable(error));runtime->allowStartup();QVERIFY(!runtime->isOpen(u"scope-loader-project"));
    QCOMPARE(runtime->installation(u"scope-loader-project")["state"].toString(),QString("actual_unknown"));
    QVERIFY(!runtime->resolve(u"scope-loader-project",identity::ScopeType::Project,u"scope-loader-project"));
    QVERIFY(sql.exec("UPDATE project_scope_security_heads SET pending_publication_id=NULL WHERE project_id='scope-loader-project'"));
    runtime->reload("scope-loader-project",true,"scope-loader-revision");QTRY_VERIFY_WITH_TIMEOUT(runtime->isOpen(u"scope-loader-project"),5000);
    auto beforeFailure=runtime->guard(runtime->generation(),"scope-loader-project",true);QSignalSpy refreshed(runtime.get(),&app::ScopeRuntime::refreshed);
    // Corrupt committed evidence on the disposable database, then demand a real
    // SQL reload. A checksum mismatch must close the existing cache, not retain
    // an old trusted read view or revive it on restart.
    QVERIFY(sql.exec("UPDATE project_scope_security_heads SET content_sha256=REPEAT('0',64) WHERE project_id='scope-loader-project'"));
    runtime->reload("scope-loader-project",false);QTRY_VERIFY_WITH_TIMEOUT(!refreshed.isEmpty(),5000);
    QVERIFY(!refreshed.last().at(1).toBool());QVERIFY(!runtime->isOpen(u"scope-loader-project"));
    sent=false;QVERIFY(!beforeFailure([&]{sent=true;}));QVERIFY(!sent);
    runtime->stop();runtime.reset();
    auto restarted=std::make_shared<app::ScopeRuntime>(m_settings,m_secrets);restarted->setAuthorizationLeaseProof(proof);
    QVERIFY(!restarted->start(&error));QVERIFY(!restarted->isOpen(u"scope-loader-project"));restarted->stop();QVERIFY(worker->stop());
}

QTEST_GUILESS_MAIN(TestMySqlIdentityMaintenance)
#include "test_mysql_identity_maintenance.moc"
