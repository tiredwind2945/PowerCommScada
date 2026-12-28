#include "powercommscada/project/PartitionCheckpointPackageCodec.h"
#include "powercommscada/project/ForwardNodePackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include <QJsonArray>
#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "../../server/persistence/adapters/mysql/src/infrastructure/HistoryRetentionPrivate.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/persistence/mysql/MySqlInstanceInstallation.h"
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/project/PlainInstanceRecords.h"
#include "powercommscada/project/RecoveryObservationPackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include "powercommscada/project/PackageJobPackageCodec.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QElapsedTimer>

#include <algorithm>

using namespace powercommscada;
using namespace persistence::mysql;

namespace {
QJsonObject sourceEvent(quint64 sequence)
{
    return {{"eventId", QStringLiteral("source-event-%1").arg(sequence)},
        {"eventKind", "pointTransition"}, {"pointId", "point-event"},
        {"bindingId", "binding-event"}, {"channelId", "channel-a"},
        {"sourceGeneration", "7"}, {"sequence", QString::number(sequence)},
        {"sourceEventId", QJsonValue::Null}, {"sourceSequence", QJsonValue::Null},
        {"effectiveConfigRevision", "revision-a"}, {"origin", "replay"},
        {"value", QJsonObject{{"kind", "singlePoint"}, {"value", sequence == 2}}},
        {"quality", QJsonObject{{"validity", "good"}, {"freshness", "fresh"},
            {"test", false}, {"substituted", false}, {"raw", QJsonValue::Null}}},
        {"sourceTime", QJsonValue::Null},
        {"receivedTime", QJsonObject{{"seconds", "1700000000"}, {"nanos", int(sequence * 123000000)}}}};
}
identity::audit::AuditEvent auditEvent(QString projectId, QString action)
{
    identity::audit::AuditEvent event;
    event.projectId = std::move(projectId); event.actorId = "global-user";
    event.moduleId = "identity"; event.action = std::move(action);
    event.subjectType = "human_user"; event.subjectId = "global-user";
    event.outcome = "success"; event.occurredAtUtc = QDateTime::currentDateTimeUtc();
    event.context.sourceId = "snapshot.fixture";
    return event;
}
}

class MySqlPackageSnapshotTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void nonemptyInstanceSnapshotSurvivesConcurrentCommit();
    void mixedObservationStorageExportsAndRestoresCanonicalBytes();
    void forwardNodeEvidenceIsCapturedDisabledOnRestore();
    void forwardNodeTrustUsesCasFenceAndAudit();
    void sinkFailureAndCapacityCloseTheSnapshot();
    void sourceBlobQuotaFailsBeforeSink();
    void orphanRevisionAndAuthorizationSubjectsAreRefused();
    void sinkTimeoutClosesCapture();
    void brokenRawStreamAndConsumerWatermarkAreRefused();
    void nonTransactionalTableIsRefused();
    void selectOnlyCaptureProtectsBothCleanupTransactionsAndReleasesOnDisconnect();
    void cleanupTestCase();
private:
    bool execute(const QString &sql, const QVariantList &values = {});
    MySqlProbeConfig m_config;
    QSqlDatabase m_writer;
    QString m_error;
    quint64 m_schemaVersion = 0;
    bool m_available = false;
};

bool MySqlPackageSnapshotTest::execute(const QString &sql, const QVariantList &values)
{
    QSqlQuery query(m_writer);
    query.prepare(sql);
    for (const auto &value : values) query.addBindValue(value);
    if (!query.exec()) { m_error = query.lastError().text(); return false; }
    return true;
}

void MySqlPackageSnapshotTest::forwardNodeTrustUsesCasFenceAndAudit()
{
    auto repository = MySqlForwardNodeTrustRepository::connect(m_config, {}); QVERIFY(repository);
    bool allowed = true;
    identity::ForwardNodeTrustService service(*repository.value(),
        [] { return std::static_pointer_cast<void>(std::make_shared<int>(1)); }, [&] { return allowed; });
    identity::ForwardNodeMutation m;
    m.actorId = QStringLiteral("global-user");
    m.desired.nodeId = QStringLiteral("trust-node");
    m.desired.machineIdentityId = QStringLiteral("trust-machine");
    m.desired.certificateSha256 = QString(64, u'b');
    m.desired.grants = {{QStringLiteral("snapshot-a"), true, 0}};
    auto created = service.replace(m); QVERIFY2(created, created ? "" : qPrintable(created.error().diagnosticCode));
    QCOMPARE(created.value().rowVersion, quint64(1)); QVERIFY(!created.value().enabled);
    m.expectedRowVersion = 1; m.desired.enabled = true; m.desired.managed = true;
    allowed = false; QVERIFY(!service.replace(m)); allowed = true;
    auto enabled = service.replace(m); QVERIFY2(enabled, enabled ? "" : qPrintable(enabled.error().diagnosticCode));
    QCOMPARE(enabled.value().authzVersion, quint64(2)); QVERIFY(enabled.value().enabled);
    auto stale = service.replace(m); QVERIFY(!stale); QCOMPARE(stale.error().code, persistence::DbErrorCode::Conflict);
    m.expectedRowVersion = 2; m.desired.certificateSha256 = QString(64, u'c');
    auto rotateEnabled = service.replace(m); QVERIFY(!rotateEnabled);
    m.desired.enabled = false; m.desired.certificateSha256 = QString(64, u'b');
    auto revoked = service.replace(m); QVERIFY2(revoked, revoked ? "" : qPrintable(revoked.error().diagnosticCode));
    QCOMPARE(revoked.value().authzVersion, quint64(3)); QVERIFY(!revoked.value().enabled);
    auto current = repository.value()->find(u"trust-node"); QVERIFY(current); QVERIFY(current.value());
    QCOMPARE(current.value()->rowVersion, quint64(3));
    m.expectedRowVersion = 3; m.auditContext.requestId = QStringLiteral("invalid request id!");
    auto invalidAudit = service.replace(m); QVERIFY(!invalidAudit);
    current = repository.value()->find(u"trust-node"); QVERIFY(current); QVERIFY(current.value());
    QCOMPARE(current.value()->rowVersion, quint64(3));
    QSqlQuery audits(m_writer);
    QVERIFY(audits.exec(QStringLiteral("SELECT COUNT(*) FROM iam_administration_audit WHERE action='forward_node_trust_replace' AND subject_id='trust-node'")));
    QVERIFY(audits.next()); QCOMPARE(audits.value(0).toInt(), 3);
    QVERIFY(execute("DELETE FROM forward_node_project_grants WHERE node_id='trust-node'"));
    QVERIFY(execute("DELETE FROM forward_node_credentials WHERE node_id='trust-node'"));
}

void MySqlPackageSnapshotTest::forwardNodeEvidenceIsCapturedDisabledOnRestore()
{
    QVERIFY2(execute("INSERT INTO forward_node_credentials(node_id,machine_identity_id,certificate_sha256,enabled,managed,row_version,authz_version,created_at,updated_at) VALUES('backup-node','backup-machine',?,1,1,7,11,'2026-11-03 12:00:00.123456','2026-11-03 12:00:01.654321')",{QString(64,'a')}),qPrintable(m_error));
    QVERIFY2(execute("INSERT INTO forward_node_project_grants(node_id,project_id,enabled,row_version,created_at,updated_at) VALUES('backup-node','snapshot-a',1,3,'2026-11-03 12:00:00.123456','2026-11-03 12:00:01.654321')"),qPrintable(m_error));
    auto capture=MySqlPackageSnapshotRepository::connect(m_config,{}); QVERIFY(capture);
    QMap<QString,int> counts;
    const auto result=capture.value()->captureInstance([&](QStringView id,QByteArrayView raw,QString *){
        if(!id.startsWith(u"forward."))return true;
        ++counts[id.toString()]; std::optional<QJsonObject> out;
        if(!project::ForwardNodePackageCodec::decode(id.mid(8),raw,project::ProjectPackageImportMode::BackupRestore,&out)||!out||out->value("enabled").toBool())return false;
        return out->value("createdAt").toString()==u"2026-11-03T12:00:00.123456Z";
    });
    QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));
    QCOMPARE(counts.value("forward.credentials"),1); QCOMPARE(counts.value("forward.projectGrants"),1);
    QVERIFY(execute("DELETE FROM forward_node_project_grants WHERE node_id='backup-node'"));
    QVERIFY(execute("DELETE FROM forward_node_credentials WHERE node_id='backup-node'"));
}

void MySqlPackageSnapshotTest::initTestCase()
{
    m_config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!m_config.databaseName.startsWith("powercommscada_package_snapshot_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable package-snapshot real MySQL database is required");
    m_config.host = "127.0.0.1"; m_config.username = "root";
    m_config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    m_config.connectOptions = "MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = m_config;
    options.actor = "package-snapshot-test"; options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    QCOMPARE(applied.value().versionAfter, quint64(migrations.value().last().logicalVersion));
    m_schemaVersion = applied.value().versionAfter;
    m_writer = QSqlDatabase::addDatabase("QMYSQL", "package-snapshot-independent-writer");
    m_writer.setHostName(m_config.host); m_writer.setPort(m_config.port);
    m_writer.setDatabaseName(m_config.databaseName); m_writer.setConnectOptions(m_config.connectOptions);
    QVERIFY(m_writer.open("root", {}));
    QVERIFY(execute("SET time_zone='+00:00'"));
    // Two independently active projects. Fixtures use domain codecs for payload
    // columns; they do not claim field publication or protocol acceptance.
    for (const auto suffix : {"a", "b"}) {
        const auto project = QStringLiteral("snapshot-%1").arg(suffix);
        const auto revision = QStringLiteral("revision-%1").arg(suffix);
        QVERIFY2(execute("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) VALUES(?,?,'pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",
            {project, QStringLiteral("Project %1 old").arg(suffix)}), qPrintable(m_error));
        QVERIFY2(execute("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES(?,?,NULL,1,'published','snapshot fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",
            {revision, project}), qPrintable(m_error));
        QVERIFY(execute("UPDATE projects SET project_status='active',active_revision_id=? WHERE project_id=?", {revision, project}));
    }
    const QJsonObject screenResult{{"schemaVersion",1},{"projectId","snapshot-a"},{"revisionId","revision-a"},{"operationId","screen-operation"},{"revisionRowVersion","1"},{"screens",QJsonArray{QJsonObject{{"screenId","archived-screen"},{"rowVersion","1"}}}}};
    QVERIFY(execute("INSERT INTO project_screen_operations(project_id,operation_id,revision_id,actor_user_id,request_sha256,result_json) VALUES('snapshot-a','screen-operation','revision-a','global-user',?,?)",{QString(64,'a'),QJsonDocument(screenResult).toJson(QJsonDocument::Compact)}));
    auto accounts = MySqlIdentityRepository::connect(m_config, {}); QVERIFY(accounts);
    for (const auto user : {"global-user", "user-a", "user-b"}) {
        identity::LoginIdentityRecord record; record.user.userId = user;
        record.user.username = user; record.user.normalizedUsername = user; record.user.displayName = "Old display";
        record.password.algorithm = identity::PasswordHasher::algorithmId();
        record.password.formatVersion = identity::PasswordHasher::formatVersion();
        record.password.iterations = 600000; record.password.salt = QByteArray(16, 's');
        record.password.derivedKey = QByteArray(32, 'h'); record.password.pepperRef = "fixture.pepper.v1";
        QVERIFY(accounts.value()->create(record));
    }
    for (const auto role : {"global-role", "shared-role"}) {
        QVERIFY(execute("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES(?,'Old role',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))", {role}));
        QVERIFY(execute("INSERT INTO iam_role_permissions(role_id,permission_key,created_at) VALUES(?,'point.read',UTC_TIMESTAMP(6))", {role}));
    }
    for (const auto suffix : {"a", "b"}) {
        const auto project = QStringLiteral("snapshot-%1").arg(suffix), user = QStringLiteral("user-%1").arg(suffix);
        QVERIFY(execute("INSERT INTO iam_project_users(project_id,user_id) VALUES(?,?)", {project, user}));
        QVERIFY(execute("INSERT INTO iam_project_roles(project_id,role_id) VALUES(?,'shared-role')", {project}));
        QVERIFY(execute("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,valid_from,valid_until,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES(?,'human_user',?,'shared-role',?,'project',?,NULL,NULL,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'exact_v1')",
            {QStringLiteral("binding-%1").arg(suffix), user, project, project}));
    }
    auto audit = MySqlAuditRepository::connect(m_config, {}); QVERIFY(audit);
    QVERIFY(audit.value()->append(auditEvent({}, "identity.global_fixture")));
    QVERIFY(audit.value()->append(auditEvent("snapshot-a", "identity.project_fixture")));
    QVERIFY(execute("INSERT INTO iam_sessions(session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,revoked_at,revoke_reason,row_version) VALUES('72ac6b3f-cd21-443d-b17f-010ea2861272','global-user',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 1 HOUR),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 8 HOUR),NULL,NULL,1)", {QByteArray(32, 'x')}));
    identity::SystemSubject system;
    system.systemId = "system-a"; system.projectId = "snapshot-a";
    system.displayName = "Disabled unverified upstream"; system.nodeId = "node-a"; system.channelId = "channel-a";
    system.peerIdentity = QStringLiteral(""); system.trustMode = "unverified"; system.enabled = false;
    system.createdAtUtc = system.updatedAtUtc = QDateTime::currentDateTimeUtc();
    QVERIFY(identity::validateSystemSubject(system));
    QVERIFY(execute("INSERT INTO iam_system_subjects(system_id,project_id,display_name,node_id,channel_id,peer_identity,trust_mode,enabled,authz_version,row_version,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
        {system.systemId, system.projectId, system.displayName, system.nodeId, system.channelId, system.peerIdentity,
         system.trustMode, system.enabled, QVariant::fromValue(system.authzVersion), QVariant::fromValue(system.rowVersion), system.createdAtUtc, system.updatedAtUtc}));

    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; settings.stationTimeZone = "UTC";
    QVERIFY(execute("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES('revision-a','channel-a','node-a','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)",
        {QString::fromUtf8(project::encodeIec104ClientSettings(settings))}));
    for (const auto kind : {"event", "realtime"}) {
        history::HistoryRecordPolicy policy; policy.onValueChange = true;
        policy.inputSource = QString(kind) == "event" ? history::HistoryInputSource::Events : history::HistoryInputSource::Realtime;
        const auto binding = QStringLiteral("binding-%1").arg(kind), point = QStringLiteral("point-%1").arg(kind);
        const auto bindings = project::encodeIec104InputBindings({{binding, "channel-a", quint32(QString(kind) == "event" ? 1 : 2), 30, true}});
        QVERIFY(execute("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs,history_policy) VALUES('revision-a',?,'single_point',?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?)",
            {point, point, QString::fromUtf8(bindings), QString::fromUtf8(project::encodeHistoryRecordPolicy(policy))}));
    }
    auto inbox = MySqlEventInboxRepository::connect(m_config, {}); QVERIFY(inbox);
    QVERIFY(inbox.value()->persist({"snapshot-a", "node-a", "event-stream-a", {sourceEvent(1), sourceEvent(2)}}));
    auto checkpoints = MySqlEventConsumerRepository::connect(m_config, {}); QVERIFY(checkpoints);
    auto eventHistory = MySqlEventHistorySampleRepository::connect(m_config, {}); QVERIFY(eventHistory);
    app::EventHistoryConsumer consumer(*checkpoints.value(), *eventHistory.value(),
        [](QStringView project, QStringView revision, QStringView node)
            -> std::optional<QHash<QString, history::HistoryRecordPolicy>> {
            if (project != u"snapshot-a" || revision != u"revision-a" || node != u"node-a") return std::nullopt;
            history::HistoryRecordPolicy policy; policy.onValueChange = true; policy.inputSource = history::HistoryInputSource::Events;
            return QHash<QString, history::HistoryRecordPolicy>{{"point-event", policy}};
        });
    const auto consumed = consumer.process({"snapshot-a", "node-a", "event-stream-a"}); QVERIFY(consumed);
    QCOMPARE(consumed.value().processed, qsizetype(2)); QCOMPARE(consumed.value().recorded, qsizetype(2));
    realtime::PointState point; point.pointId = "point-realtime"; point.bindingId = "binding-realtime";
    point.channelId = "channel-a"; point.sourceGeneration = 7; point.value = true;
    point.quality.validity = realtime::Validity::Good; point.quality.freshness = realtime::Freshness::Fresh;
    point.receivedTime = {1700000000, 987654321};
    realtime::PointPartitionSnapshot snapshot;
    snapshot.identity = {"snapshot-a", "node-a", "instance-a", "revision-a", "point-stream-a"};
    snapshot.snapshotId = "snapshot-boundary-a"; snapshot.sessionEpoch = 1; snapshot.nextSequence = 3;
    snapshot.points.insert(point.pointId, point); snapshot.sourceGenerations.insert(point.bindingId, 7);
    realtime::PointCheckpoint record; QVERIFY(realtime::makePointCheckpoint(snapshot, &record));
    auto pointCheckpoints = MySqlPointCheckpointRepository::connect(m_config, {}); QVERIFY(pointCheckpoints);
    QVERIFY(pointCheckpoints.value()->replace(record, std::nullopt));
    realtime::PartitionCheckpointRecord partition{{"partition-a",QByteArray(64,'a'),record},1};
    QVERIFY(pointCheckpoints.value()->replacePartition(partition,0));
    QVERIFY(!pointCheckpoints.value()->replacePartition(partition,0));
    auto restored=pointCheckpoints.value()->loadPartition(u"snapshot-a",u"revision-a",u"node-a",u"partition-a");
    QVERIFY(restored&&restored.value());QCOMPARE(restored.value()->rowVersion,quint64(1));
    partition.rowVersion=2;
    auto wrongPlan=partition;wrongPlan.value.planSha256=QByteArray(64,'b');
    QVERIFY(!pointCheckpoints.value()->replacePartition(wrongPlan,1));
    QVERIFY(pointCheckpoints.value()->replacePartition(partition,1));
    auto stale=partition;stale.rowVersion=2;QVERIFY(!pointCheckpoints.value()->replacePartition(stale,1));
    auto other=partition;other.value.partitionId="partition-b";other.rowVersion=1;
    QVERIFY(pointCheckpoints.value()->replacePartition(other,0));
    QVERIFY(execute("UPDATE realtime_partition_checkpoints SET record_sha256=? WHERE partition_id='partition-a'",{QByteArray(64,'0')}));
    QVERIFY(!pointCheckpoints.value()->loadPartition(u"snapshot-a",u"revision-a",u"node-a",u"partition-a"));
    QVERIFY(pointCheckpoints.value()->loadPartition(u"snapshot-a",u"revision-a",u"node-a",u"partition-b"));
    const auto hash=QCryptographicHash::hash(realtime::encodePartitionCheckpointRecord(partition),QCryptographicHash::Sha256).toHex();
    QVERIFY(execute("UPDATE realtime_partition_checkpoints SET record_sha256=? WHERE partition_id='partition-a'",{hash}));

    auto history = MySqlHistorySampleRepository::connect(m_config, {}); QVERIFY(history);
    QVERIFY(history.value()->appendBatch({{snapshot.identity, 1, 2, point}}));
    m_available = true;
}

void MySqlPackageSnapshotTest::nonemptyInstanceSnapshotSurvivesConcurrentCommit()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
    QMap<QString, QVector<QByteArray>> payloads;
    bool changed = false;
    const auto result = repository.value()->captureInstance([&](QStringView participant, QByteArrayView payload, QString *) {
        payloads[participant.toString()].append(payload.toByteArray());
        if (changed) return true;
        changed = true;
        if (!m_writer.transaction()) return false;
        const bool updated = execute("UPDATE iam_users SET display_name='New display',authz_version=2,row_version=2,updated_at=UTC_TIMESTAMP(6) WHERE user_id='global-user'")
            && execute("UPDATE projects SET name='Project a new',row_version=2,updated_at=UTC_TIMESTAMP(6) WHERE project_id='snapshot-a'")
            && execute("UPDATE iam_roles SET role_name='New role',row_version=2,updated_at=UTC_TIMESTAMP(6) WHERE role_id='global-role'")
            && execute("INSERT INTO iam_users(user_id,username,username_normalized,display_name,enabled,password_change_required,authz_version,row_version,created_at,updated_at) SELECT 'late-user','late-user','late-user','Late display',enabled,password_change_required,1,1,created_at,updated_at FROM iam_users WHERE user_id='user-a'")
            && execute("INSERT INTO iam_password_credentials(user_id,algorithm,format_version,iterations,salt,derived_key,pepper_ref,created_at,updated_at) SELECT 'late-user',algorithm,format_version,iterations,salt,derived_key,pepper_ref,created_at,updated_at FROM iam_password_credentials WHERE user_id='user-a'")
            && bool(appendAuditWithinTransaction(m_writer, auditEvent({}, "identity.after_snapshot")));
        if (!updated) { m_writer.rollback(); return false; }
        return m_writer.commit();
    });
    QVERIFY2(result, result ? "" : qPrintable(result.error().diagnosticCode));
    QVERIFY(changed); QCOMPARE(result.value().projects.size(), 2);
    QCOMPARE(result.value().identitySnapshot.accountCount, quint64(3));
    QCOMPARE(result.value().identitySnapshot.roleCount, quint64(2));
    QCOMPARE(result.value().identitySnapshot.bindingCount, quint64(2));
    QVERIFY(result.value().recordCount > 0); QVERIFY(result.value().totalBytes > 0);
    QCOMPARE(result.value().sourceSchemaVersion, m_schemaVersion);
    QCOMPARE(payloads["realtime.partitionCheckpoints"].size(),2);
    for(const auto &bytes:payloads["realtime.partitionCheckpoints"]) {
        std::optional<realtime::PartitionCheckpointRecord> restored;
        QVERIFY(project::PartitionCheckpointPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
        QCOMPARE(project::PartitionCheckpointPackageCodec::encode(*restored),bytes);
        QVERIFY(project::PartitionCheckpointPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    }
    QCOMPARE(payloads["screens.operations"].size(),1);
    std::optional<screens::ScreenBatchOperation> operation;QVERIFY(project::ScreenOperationPackageCodec::decode(payloads["screens.operations"].first(),project::ProjectPackageImportMode::BackupRestore,&operation));QVERIFY(operation);QCOMPARE(operation->result["operationId"].toString(),QString("screen-operation"));
    const auto packageJobs = payloads.value("project.packageJobs");
    for (const auto &payload : packageJobs) {
        std::optional<project::PackageJobArchive> archive;
        QVERIFY(project::PackageJobPackageCodec::decode(payload, project::ProjectPackageImportMode::BackupRestore, &archive));
        QVERIFY(archive); QVERIFY(!payload.contains("artifactId"));
    }
    QCOMPARE(payloads["identity.accounts"].size(), 3);
    bool globalAccount = false, globalRole = false;
    for (const auto &payload : payloads["identity.accounts"]) {
        project::IdentityPackageRecord record;
        QVERIFY(project::IdentityPackageCodec::decode(payload, project::IdentityPackageImportMode::SameIdentityDomainRestore, {}, &record));
        QVERIFY(record.user.userId != "late-user");
        if (record.user.userId == "global-user") {
            globalAccount = true; QCOMPARE(record.user.displayName, QStringLiteral("Old display"));
            QCOMPARE(record.user.authzVersion, quint64(1)); QVERIFY(record.password);
        }
    }
    for (const auto &payload : payloads["identity.authorization"]) {
        project::AuthorizationPackageRecord record;
        QVERIFY(project::AuthorizationPackageCodec::decode(payload, project::AuthorizationPackageImportMode::SameIdentityDomainRestore, {}, &record));
        if (record.roles.first().roleId == "global-role") {
            globalRole = true; QCOMPARE(record.roles.first().name, QStringLiteral("Old role")); QVERIFY(record.bindings.isEmpty());
        }
    }
    QVERIFY(globalAccount); QVERIFY(globalRole);
    QCOMPARE(payloads["identity.systemSubjects"].size(), 1);
    identity::SystemSubject system;
    QVERIFY(project::SystemSubjectPackageCodec::decode(payloads["identity.systemSubjects"].first(),
        project::SystemSubjectPackageImportMode::SameIdentityDomainBackupRestore, {}, &system));
    QCOMPARE(system.systemId, QStringLiteral("system-a")); QCOMPARE(system.projectId, QStringLiteral("snapshot-a"));
    QCOMPARE(system.trustMode, QStringLiteral("unverified")); QVERIFY(!system.enabled);
    QCOMPARE(payloads["identity.administrationAudit"].size(), 2);
    int globalAudit = 0;
    for (const auto &payload : payloads["identity.administrationAudit"]) {
        std::optional<project::IdentityAuditPackageRecord> record;
        QVERIFY(project::IdentityAuditPackageCodec::decode(payload, project::ProjectPackageImportMode::BackupRestore, &record));
        QVERIFY(record); QVERIFY(record->record.action != "identity.after_snapshot");
        if (record->record.projectId.isEmpty()) ++globalAudit;
    }
    QCOMPARE(globalAudit, 1);
    for (const auto &project : result.value().projects) {
        QCOMPARE(project.projectRowVersion, quint64(1)); QVERIFY(!project.configurationSha256.isEmpty());
        QCOMPARE(project.revisions.size(), 1);
    }
    for (const auto &participant : {"realtime.pointCheckpoints", "history.samples", "event.inputs",
                                   "event.inputStreamCheckpoints", "event.consumerCheckpoints", "history.eventSamples"})
        QVERIFY2(!payloads[participant].isEmpty(), participant);
    bool streamBoundary = false;
    for (const auto &watermark : result.value().watermarks) {
        if (watermark.participantId != "event.inputStreamCheckpoints") continue;
        streamBoundary = true; QCOMPARE(watermark.projectId, QStringLiteral("snapshot-a"));
        QCOMPARE(watermark.nodeId, QStringLiteral("node-a")); QCOMPARE(watermark.streamId, QStringLiteral("event-stream-a"));
        QCOMPARE(watermark.nextSequence, quint64(3)); QCOMPARE(watermark.recordCount, quint64(1));
        const auto framed = payloads["event.inputStreamCheckpoints"].first() + '\n';
        QCOMPARE(watermark.contentSha256, QCryptographicHash::hash(framed, QCryptographicHash::Sha256).toHex());
    }
    QVERIFY(streamBoundary);
    for (const auto &table : result.value().tableCounts) {
        if (table.tableName == "iam_sessions") { QCOMPARE(table.recordCount, quint64(1)); QVERIFY(!table.payloadIncluded); }
        if (table.tableName == "control_resource_guards") QVERIFY(!table.payloadIncluded);
        if (table.tableName == "control_recovery_records") QVERIFY(table.payloadIncluded);
        if (table.tableName == "iam_administration_audit") QCOMPARE(table.recordCount, quint64(2));
    }
    QVERIFY(!payloads.contains("identity.sessions"));
    auto fresh = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(fresh);
    const auto newer = fresh.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    QVERIFY2(newer, newer ? "" : qPrintable(newer.error().diagnosticCode));
    QCOMPARE(newer.value().identitySnapshot.accountCount, quint64(4));
    const auto projectA = std::find_if(newer.value().projects.cbegin(), newer.value().projects.cend(), [](const auto &p) { return p.projectId == "snapshot-a"; });
    QVERIFY(projectA != newer.value().projects.cend()); QCOMPARE(projectA->projectRowVersion, quint64(2));
    QVERIFY(newer.value().identitySnapshot.contentSha256 != result.value().identitySnapshot.contentSha256);
    QVERIFY(newer.value().identitySnapshot.authzVectorSha256 != result.value().identitySnapshot.authzVectorSha256);
}

void MySqlPackageSnapshotTest::mixedObservationStorageExportsAndRestoresCanonicalBytes()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    const QString stream = "snapshot-raw";
    const QJsonObject context{{"projectId","snapshot-a"},{"nodeId","node-a"},{"configRevision","revision-a"},
        {"captureId","snapshot-capture"},{"monotonicEpoch","snapshot-epoch"}};
    const QJsonObject gap{{"schemaVersion",1},{"streamId",stream},{"sequence","1"},{"context",context},
        {"kind","gap"},{"storeSequence","0"},{"monotonicNanos","0"},{"point",QJsonValue::Null},{"reason","captureStarted"}};
    const auto observation = [&](int number, const QJsonObject &value) {
        const auto sequence = QString::number(number);
        const QJsonObject point{{"pointId","point-realtime"},{"bindingId","binding-realtime"},
            {"channelId","channel-a"},{"sourceGeneration","7"},{"sequence",sequence},{"value",value},
            {"quality",sourceEvent(1).value("quality")},{"sourceTime",QJsonValue::Null},
            {"receivedTime",QJsonObject{{"seconds","1700000000"},{"nanos",number}}}};
        return QJsonObject{{"schemaVersion",1},{"streamId",stream},{"sequence",sequence},{"context",context},
            {"kind","observation"},{"storeSequence",sequence},{"monotonicNanos",sequence},{"point",point},{"reason",""}};
    };
    const QJsonArray inputs{gap,observation(2,{{"kind","singlePoint"},{"value",true}}),
        observation(3,{{"kind","text"},{"value",QStringLiteral("测量值\n")+QString(3000,'x')}})};
    // A second capture forces both exporters to switch stream dictionaries.
    const QString otherStream = "snapshot-raw-z";
    auto otherContext = context;
    otherContext["captureId"] = "snapshot-other-capture";
    otherContext["monotonicEpoch"] = "snapshot-other-epoch";
    QJsonArray otherInputs;
    for (const auto &input : inputs) {
        auto row = input.toObject();
        row["streamId"] = otherStream;
        row["context"] = otherContext;
        otherInputs.append(row);
    }
    QVector<QByteArray> original, envelopes;
    for (const auto &batch : {inputs,otherInputs}) for (const auto &input : batch) {
        original.append(QJsonDocument(input.toObject()).toJson(QJsonDocument::Compact));
        envelopes.append(project::RecoveryObservationPackageCodec::encode(input.toObject()));
    }
    auto source = MySqlRecoveryObservationRepository::connect(m_config, {}); QVERIFY(source);
    const auto accepted = source.value()->persist(stream, inputs);
    QVERIFY2(accepted, accepted ? "" : qPrintable(accepted.error().diagnosticCode));
    const auto removeFixture = qScopeGuard([&] {
        execute("DELETE FROM recovery_observation_inputs WHERE stream_id IN (?,?)", {stream,otherStream});
        execute("DELETE FROM recovery_observation_streams WHERE stream_id IN (?,?)", {stream,otherStream});
    });
    const auto nextCapture = source.value()->persist(otherStream, otherInputs);
    QVERIFY2(nextCapture, nextCapture ? "" : qPrintable(nextCapture.error().diagnosticCode));
    // A database upgraded in place can contain both storage formats.
    QVERIFY(execute("UPDATE recovery_observation_inputs SET record_bytes=?,payload_bytes=? WHERE stream_id=? AND sequence=2",
        {original[1],original[1].size(),stream}));
    QSqlQuery check(m_writer);
    QVERIFY(check.exec("SELECT record_bytes,payload_bytes FROM recovery_observation_inputs "
        "WHERE stream_id IN ('snapshot-raw','snapshot-raw-z') ORDER BY stream_id,sequence"));
    for (qsizetype i=0;i<original.size();++i) {
        QVERIFY(check.next());
        const auto stored = check.value(0).toByteArray();
        QCOMPARE(check.value(1).toLongLong(),qint64(stored.size()));
        if (i==0 || i==1 || i==3) QCOMPARE(stored,original[i]);
        else {
            QCOMPARE(stored.left(4).toHex(),QByteArray("89524f02"));
            QVERIFY(stored.size() < original[i].size());
        }
    }
    QVERIFY(!check.next()); QVERIFY(!check.lastError().isValid()); check.finish();
    auto limited = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(limited);
    PackageSnapshotOptions quota; quota.maximumRecordBytes = original[2].size()-1;
    bool called = false;
    const auto refused = limited.value()->captureInstance([&](QStringView, QByteArrayView, QString *) {
        called = true; return true;
    }, quota);
    QVERIFY(!refused); QVERIFY(!called);
    QCOMPARE(refused.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_SOURCE_BLOB_LIMIT"));

    QTemporaryDir directory; QVERIFY(directory.isValid());
    const auto records = directory.filePath("records");
    QString error;
    auto writer = project::PlainInstanceRecordsWriter::open(records, quint32(m_schemaVersion), &error);
    QVERIFY2(writer,qPrintable(error));
    PackageSnapshotOptions options; options.storageDirectory = directory.filePath("storage");
    auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
    QVector<QByteArray> captured;
    const auto snapshot = repository.value()->captureInstance([&](QStringView id,QByteArrayView bytes,QString *why) {
        if (id == u"alarm.recoveryObservations") captured.append(bytes.toByteArray());
        return writer->append(id,bytes,why);
    },options);
    QVERIFY2(snapshot,snapshot ? "" : qPrintable(snapshot.error().diagnosticCode));
    QCOMPARE(captured,envelopes);
    const auto &s = snapshot.value();
    QJsonArray tables;
    for (const auto &t : s.tableCounts)
        tables.append(QJsonObject{{"name",t.tableName},{"count",QString::number(t.recordCount)},{"payloadIncluded",t.payloadIncluded}});
    project::PackageManifest manifest;
    manifest.formatVersion=2; manifest.scope=project::PackageScope::Instance; manifest.packageType=project::PackageCoverage::FullBackup;
    manifest.projects=s.projects; manifest.identitySnapshot=s.identitySnapshot; manifest.watermarks=s.watermarks;
    const auto encoded=QJsonDocument::fromJson(project::PackageManifestCodec::encode(manifest)).object();
    const QJsonObject metadata{{"captureId",s.captureId},{"boundaryUtc",s.boundaryUtc.toUTC().toString(Qt::ISODateWithMs)},
        {"sourceDeploymentId","snapshot-deployment"},{"sourceIdentityDomainId","snapshot-domain"},
        {"projects",encoded.value("projects")},{"identitySnapshot",encoded.value("identitySnapshot")},
        {"watermarks",encoded.value("watermarks")},{"tableCounts",tables},
        {"externalSecretRefs",QJsonArray::fromStringList(s.externalSecretRefs)}};
    QVERIFY2(writer->finish(metadata,&error),qPrintable(error));
    const auto installed = MySqlInstanceInstallation::install(m_config,{},records,options.storageDirectory,
        directory.filePath("receipt.json"));
    QVERIFY2(installed,installed ? "" : qPrintable(installed.error().diagnosticCode));
    QCOMPARE(installed.value().recordCount,s.recordCount);
    // Re-read raw columns without the new decoder, exactly as a legacy reader
    // would. Installation also checks the image and participant manifests.
    const auto target = installed.value().databaseName;
    QVERIFY(target.startsWith("powercomm_restore_"));
    QVERIFY(check.exec("SELECT record_bytes,payload_bytes,record_sha256 FROM `"+target
        +"`.recovery_observation_inputs WHERE stream_id IN ('snapshot-raw','snapshot-raw-z') ORDER BY stream_id,sequence"));
    for (const auto &raw : original) {
        QVERIFY(check.next()); QCOMPARE(check.value(0).toByteArray(),raw);
        QCOMPARE(check.value(1).toLongLong(),qint64(raw.size()));
        QCOMPARE(check.value(2).toByteArray(),QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
    }
    QVERIFY(!check.next()); QVERIFY(!check.lastError().isValid()); check.finish();

    // A valid digest of the compressed bytes is not a valid observation digest.
    QVERIFY(execute("UPDATE recovery_observation_inputs SET record_sha256=SHA2(record_bytes,256) WHERE stream_id=? AND sequence=3",
        {stream}));
    auto damaged = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(damaged);
    captured.clear();
    const auto rejected = damaged.value()->captureInstance([&](QStringView id,QByteArrayView bytes,QString *) {
        if (id == u"alarm.recoveryObservations") captured.append(bytes.toByteArray());
        return true;
    });
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_ROW_INVALID"));
    QCOMPARE(captured,envelopes.mid(0,2));
}

void MySqlPackageSnapshotTest::sinkFailureAndCapacityCloseTheSnapshot()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
    const auto sinkFailure = repository.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return false; });
    QVERIFY(!sinkFailure); QCOMPARE(sinkFailure.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_SINK_FAILED"));
    const auto closed = repository.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    QVERIFY(!closed); QCOMPARE(closed.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_CONNECTION_CLOSED"));
    for (const auto limit : {0, 1, 2}) {
        auto limited = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(limited);
        PackageSnapshotOptions options;
        if (limit == 0) options.maximumRecords = 1;
        if (limit == 1) options.maximumRecordBytes = 32;
        if (limit == 2) { options.maximumRecordBytes = 4096; options.maximumTotalBytes = 4096; }
        const auto refused = limited.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; }, options);
        QVERIFY(!refused); QCOMPARE(refused.error().code, persistence::DbErrorCode::CapacityExceeded);
        QCOMPARE(refused.error().diagnosticCode, limit == 1
            ? QStringLiteral("PACKAGE_SNAPSHOT_SOURCE_BLOB_LIMIT")
            : QStringLiteral("PACKAGE_SNAPSHOT_CAPACITY_EXCEEDED"));
    }
}

void MySqlPackageSnapshotTest::sourceBlobQuotaFailsBeforeSink()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    { QSqlQuery query(m_writer); QVERIFY(query.exec("SELECT OCTET_LENGTH(snapshot_bytes) FROM realtime_point_checkpoints"));
      QVERIFY(query.next()); QVERIFY(query.value(0).toULongLong() > 64); }
    auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
    PackageSnapshotOptions options; options.maximumRecordBytes = 64;
    bool sinkCalled = false;
    const auto refused = repository.value()->captureInstance([&](QStringView, QByteArrayView, QString *) { sinkCalled = true; return true; }, options);
    QVERIFY(!refused); QVERIFY(!sinkCalled);
    QCOMPARE(refused.error().code, persistence::DbErrorCode::CapacityExceeded);
    QCOMPARE(refused.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_SOURCE_BLOB_LIMIT"));
    auto fresh = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(fresh);
    const auto healthy = fresh.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    QVERIFY2(healthy, healthy ? "" : qPrintable(healthy.error().diagnosticCode));
}

void MySqlPackageSnapshotTest::orphanRevisionAndAuthorizationSubjectsAreRefused()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    const QVector<QPair<QString, QString>> mutations{
        {"UPDATE project_revisions SET based_on_revision_id='revision-b' WHERE revision_id='revision-a'",
         "UPDATE project_revisions SET based_on_revision_id=NULL WHERE revision_id='revision-a'"},
        {"UPDATE projects SET active_revision_id='missing-revision' WHERE project_id='snapshot-a'",
         "UPDATE projects SET active_revision_id='revision-a' WHERE project_id='snapshot-a'"},
        {"UPDATE iam_subject_role_scope_bindings SET subject_id='missing-human' WHERE binding_id='binding-a'",
         "UPDATE iam_subject_role_scope_bindings SET subject_id='user-a' WHERE binding_id='binding-a'"},
        {"UPDATE iam_subject_role_scope_bindings SET subject_type='system',subject_id='system-a',project_id='snapshot-b',scope_id='snapshot-b' WHERE binding_id='binding-a'",
         "UPDATE iam_subject_role_scope_bindings SET subject_type='human_user',subject_id='user-a',project_id='snapshot-a',scope_id='snapshot-a' WHERE binding_id='binding-a'"}};
    for (const auto &[mutate, undo] : mutations) {
        QVERIFY2(execute(mutate), qPrintable(m_error));
        auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
        const auto refused = repository.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
        const bool restored = execute(undo);
        QVERIFY2(restored, qPrintable(m_error)); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_REFERENCE_INCOMPLETE"));
        auto fresh = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(fresh);
        const auto healthy = fresh.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
        QVERIFY2(healthy, healthy ? "" : qPrintable(healthy.error().diagnosticCode));
    }
}

void MySqlPackageSnapshotTest::sinkTimeoutClosesCapture()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
    // Leave a generous SQL setup margin; wait only 20 ms beyond the bounded
    // capture deadline so this exercises the post-sink timeout check.
    PackageSnapshotOptions options; options.timeoutMilliseconds = 1000;
    bool sinkCalled = false;
    const auto refused = repository.value()->captureInstance([&](QStringView, QByteArrayView, QString *) {
        sinkCalled = true; QTest::qSleep(options.timeoutMilliseconds + 20); return true;
    }, options);
    QVERIFY(sinkCalled); QVERIFY(!refused);
    QCOMPARE(refused.error().code, persistence::DbErrorCode::Timeout);
    QCOMPARE(refused.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_TIMEOUT"));
    const auto closed = repository.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    QVERIFY(!closed); QCOMPARE(closed.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_CONNECTION_CLOSED"));
}

void MySqlPackageSnapshotTest::brokenRawStreamAndConsumerWatermarkAreRefused()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    QVERIFY(execute("DELETE FROM event_inputs WHERE project_id='snapshot-a' AND node_id='node-a' AND stream_id='event-stream-a' AND sequence=1"));
    auto broken = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(broken);
    const auto gap = broken.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    const auto restored = execute("INSERT INTO event_inputs(project_id,node_id,stream_id,sequence,event_id,event_bytes,retention_received_at) VALUES('snapshot-a','node-a','event-stream-a',1,'source-event-1',?,UTC_TIMESTAMP(6))",
        {QJsonDocument(sourceEvent(1)).toJson(QJsonDocument::Compact)});
    QVERIFY2(restored, qPrintable(m_error)); QVERIFY(!gap);
    QCOMPARE(gap.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_EVENT_INPUT_INVALID"));
    QVERIFY(execute("UPDATE event_consumer_checkpoints SET next_sequence=4 WHERE project_id='snapshot-a' AND consumer_id='history-events-v1'"));
    auto consumer = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(consumer);
    const auto ahead = consumer.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    QVERIFY(execute("UPDATE event_consumer_checkpoints SET next_sequence=3 WHERE project_id='snapshot-a' AND consumer_id='history-events-v1'"));
    QVERIFY(!ahead); QCOMPARE(ahead.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_EVENT_CONSUMER_AHEAD"));
}

void MySqlPackageSnapshotTest::nonTransactionalTableIsRefused()
{
    if (!m_available) QSKIP("Disposable fixture unavailable");
    QVERIFY2(execute("ALTER TABLE powercommscada_schema_migration_runs ENGINE=MyISAM"), qPrintable(m_error));
    auto repository = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(repository);
    const auto refused = repository.value()->captureInstance([](QStringView, QByteArrayView, QString *) { return true; });
    const bool restored = execute("ALTER TABLE powercommscada_schema_migration_runs ENGINE=InnoDB");
    QVERIFY2(restored, qPrintable(m_error)); QVERIFY(!refused);
    QCOMPARE(refused.error().diagnosticCode, QStringLiteral("PACKAGE_SNAPSHOT_NON_TRANSACTIONAL_TABLE"));
}

void MySqlPackageSnapshotTest::selectOnlyCaptureProtectsBothCleanupTransactionsAndReleasesOnDisconnect()
{
    if(!m_available||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_CAPTURE_RETENTION_LEASE")!=1)
        QSKIP("Explicit disposable snapshot/retention lease regression required");
    const event::EventStreamId input{"snapshot-a","node-a","event-stream-a"};
    auto consumers=MySqlEventConsumerRepository::connect(m_config,{});auto alarms=MySqlAlarmRecoveryRepository::connect(m_config,{});
    auto legacy=MySqlHistoryRetentionRepository::connect(m_config,{});auto tasks=MySqlRetentionTaskRepository::connect(m_config,{});
    auto history=MySqlHistorySampleRepository::connect(m_config,{});QVERIFY(consumers&&alarms&&legacy&&tasks&&history);
    auto page=consumers.value()->loadPage(u"alarm-events-v1",input,100);QVERIFY(page);
    auto recovery=alarm::AlarmEventRecovery::prepare(page.value(),[](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(QVector<alarm::AlarmRule>{});},{1700000001,0});QVERIFY(recovery);QVERIFY(alarms.value()->commit(recovery.value()));
    const history::HistoryRetentionAuthorizer authorize=[]{return history::HistoryRetentionAuthorization{"global-user","10000000-0000-4000-8000-000000000048",1,true};};
    const history::HistoryRetentionKey legacyKey{"snapshot-a","point-event","soe"};
    QVERIFY(legacy.value()->configure(legacyKey,0,true,1,authorize));auto plan=legacy.value()->prepare(legacyKey,"capture-legacy-cleanup",1,authorize);QVERIFY(plan);
    QVERIFY(execute("UPDATE event_inputs SET retention_received_at=UTC_TIMESTAMP(6)-INTERVAL 2 DAY WHERE project_id='snapshot-a' AND stream_id='event-stream-a'"));
    const history::RetentionTarget target{"eventInputs","snapshot-a",{},"node-a","event-stream-a"};
    QVERIFY(tasks.value()->configure(target,1,true,1,1000,authorize,"capture-raw-policy"));QVERIFY(tasks.value()->create("capture-raw-task",target,2,authorize));
    auto running=tasks.value()->transition(u"snapshot-a",u"capture-raw-task",u"start",1,authorize,"capture-raw-start");QVERIFY(running);
    auto prepared=tasks.value()->prepareChunk(u"snapshot-a",u"capture-raw-task",running.value()["record"].toObject()["rowVersion"].toString().toULongLong(),authorize);QVERIFY(prepared);
    const auto chunk=prepared.value()["activeChunk"].toObject()["recordId"].toString();QVERIFY(!chunk.isEmpty());
    QVERIFY(execute("CREATE USER 'capture_lease_reader'@'127.0.0.1' IDENTIFIED BY ''"));
    QVERIFY(execute("GRANT SELECT ON `"+m_config.databaseName+"`.* TO 'capture_lease_reader'@'127.0.0.1'"));
    auto readerConfig=m_config;readerConfig.username="capture_lease_reader";
    {
        auto selected=QSqlDatabase::addDatabase("QMYSQL","capture-select-only-check");selected.setHostName(readerConfig.host);selected.setPort(readerConfig.port);selected.setDatabaseName(readerConfig.databaseName);QVERIFY(selected.open(readerConfig.username,{}));
        QSqlQuery denied(selected);QVERIFY(!denied.exec("UPDATE history_retention_heads SET row_version=row_version WHERE 1=0"));denied.finish();selected.close();
    }QSqlDatabase::removeDatabase("capture-select-only-check");
    const auto pins=[&](){QSqlQuery q(m_writer);return q.exec("SELECT COUNT(*) FROM history_retention_pins")&&q.next()?q.value(0).toLongLong():qint64(-1);};
    const auto before=pins();QVERIFY(before>=0);
    auto original=history.value()->query(u"snapshot-a",u"point-realtime",{0,0},{2000000000,0},1);QVERIFY(original&&!original.value().isEmpty());auto appended=original.value().first();appended.sequence=3;appended.point.receivedTime={QDateTime::currentSecsSinceEpoch(),0};
    auto repository=MySqlPackageSnapshotRepository::connect(readerConfig,{});QVERIFY(repository);
    bool exercised=false,blocked40=false,blocked45=false,inspected=false,appendContinued=false,concurrentBlocked=false;
    const auto captured=repository.value()->captureInstance([&](QStringView,QByteArrayView,QString*){
        if(exercised)return true;exercised=true;
        const auto old=legacy.value()->execute(u"snapshot-a",u"capture-legacy-cleanup",authorize);blocked40=!old&&old.error().diagnosticCode==u"RETENTION_CAPTURE_LOCK_BUSY";
        const auto raw=tasks.value()->commitChunk(u"snapshot-a",u"capture-raw-task",chunk,authorize);blocked45=!raw&&raw.error().diagnosticCode==u"RETENTION_CAPTURE_LOCK_BUSY";
        const auto state=tasks.value()->inspect(target);inspected=state&&state.value()["blockers"].toArray().contains("RETENTION_BACKUP_CAPTURE_ACTIVE");
        appendContinued=bool(history.value()->appendBatch({appended}));
        auto other=MySqlPackageSnapshotRepository::connect(readerConfig,{});if(other){const auto result=other.value()->captureInstance([](QStringView,QByteArrayView,QString*){return true;});concurrentBlocked=!result&&result.error().diagnosticCode==u"RETENTION_CAPTURE_LOCK_BUSY";}
        return blocked40&&blocked45&&inspected&&appendContinued&&concurrentBlocked;
    });
    QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QVERIFY(exercised&&blocked40&&blocked45&&inspected&&appendContinued&&concurrentBlocked);QCOMPARE(pins(),before);
    const auto noCapture=persistence::mysql::history_retention::backupCaptureActive(m_writer);QVERIFY(noCapture&&!noCapture.value());
    auto cleaned40=legacy.value()->execute(u"snapshot-a",u"capture-legacy-cleanup",authorize);QVERIFY2(cleaned40,cleaned40?"":qPrintable(cleaned40.error().diagnosticCode));QCOMPARE(cleaned40.value()["payload"].toObject()["deletedCount"],QJsonValue("2"));
    auto cleaned45=tasks.value()->commitChunk(u"snapshot-a",u"capture-raw-task",chunk,authorize);QVERIFY2(cleaned45,cleaned45?"":qPrintable(cleaned45.error().diagnosticCode));QCOMPARE(cleaned45.value()["record"].toObject()["payload"].toObject()["committedRows"],QJsonValue("2"));
    // Terminate only this disposable reader's SQL connection, proving the
    // server releases protection without an account that can delete pin rows.
    auto interrupted=MySqlPackageSnapshotRepository::connect(readerConfig,{});QVERIFY(interrupted);bool killed=false;QElapsedTimer elapsed;elapsed.start();
    const auto stopped=interrupted.value()->captureInstance([&](QStringView,QByteArrayView,QString*){
        if(killed)return true;auto names=persistence::mysql::history_retention::captureLockNames(m_writer);if(!names)return false;QSqlQuery q(m_writer);q.prepare("SELECT IS_USED_LOCK(?)");q.addBindValue(names.value()[1]);if(!q.exec()||!q.next()||q.value(0).isNull())return false;const auto id=q.value(0).toULongLong();q.finish();killed=execute(QStringLiteral("KILL CONNECTION %1").arg(id));return killed;
    });
    QVERIFY(killed);QVERIFY(!stopped);QVERIFY(elapsed.elapsed()<10000);QCOMPARE(pins(),before);
    const auto released=persistence::mysql::history_retention::backupCaptureActive(m_writer);QVERIFY(released&&!released.value());
    auto fresh=MySqlPackageSnapshotRepository::connect(readerConfig,{});QVERIFY(fresh);const auto restored=fresh.value()->captureInstance([](QStringView,QByteArrayView,QString*){return true;});QVERIFY2(restored,restored?"":qPrintable(restored.error().diagnosticCode));
    QVERIFY(execute("DROP USER 'capture_lease_reader'@'127.0.0.1'"));
}

void MySqlPackageSnapshotTest::cleanupTestCase()
{
    if (m_writer.isValid()) { m_writer.close(); m_writer = {}; QSqlDatabase::removeDatabase("package-snapshot-independent-writer"); }
}

QTEST_GUILESS_MAIN(MySqlPackageSnapshotTest)
#include "test_mysql_package_snapshot.moc"
