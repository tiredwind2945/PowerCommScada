#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <utility>

namespace powercommscada::persistence::mysql {
namespace {

DbError error(DbErrorCode code, QString message, QString diagnostic,
              bool retryable = false)
{
    return {code, std::move(message), std::move(diagnostic), retryable};
}

DbError sqlError(QString message, const QSqlError &source, QString fallback)
{
    bool numeric = false;
    const int code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062)
        return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return error(DbErrorCode::PermissionDenied, std::move(message),
                     QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return error(DbErrorCode::Timeout, std::move(message),
                     QStringLiteral("QMYSQL:%1").arg(code), true);
    if (source.type() == QSqlError::ConnectionError)
        return error(DbErrorCode::Unavailable, std::move(message),
                     source.nativeErrorCode().isEmpty() ? std::move(fallback)
                        : QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()), true);
    return error(DbErrorCode::Internal, std::move(message),
                 source.nativeErrorCode().isEmpty() ? std::move(fallback)
                    : QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()));
}

bool validId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.matchView(value).hasMatch();
}

bool validCheckpointId(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return pattern.matchView(value).hasMatch();
}

}  // namespace

class MySqlPointCheckpointRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        removeMySqlDatabase(connectionName);
    }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlPointCheckpointRepository::MySqlPointCheckpointRepository(
    std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlPointCheckpointRepository::~MySqlPointCheckpointRepository() = default;

DbResult<std::unique_ptr<MySqlPointCheckpointRepository>>
MySqlPointCheckpointRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlPointCheckpointRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("MySQL 点值检查点连接参数不完整"),
            QStringLiteral("MYSQL_POINT_CHECKPOINT_CONFIG_INCOMPLETE")));
    const QString name = QStringLiteral("powercommscada-point-checkpoint-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 点值检查点仓储"),
            impl->database.lastError(), QStringLiteral("MYSQL_POINT_CHECKPOINT_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置检查点仓储 UTC 时区"),
            timezone.lastError(), QStringLiteral("MYSQL_POINT_CHECKPOINT_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlPointCheckpointRepository>(
        new MySqlPointCheckpointRepository(std::move(impl))));
}

DbResult<std::optional<realtime::PointCheckpoint>>
MySqlPointCheckpointRepository::load(QStringView projectId, QStringView nodeId)
{
    using Result = DbResult<std::optional<realtime::PointCheckpoint>>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-point-checkpoint-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(projectId) || !validId(nodeId))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("检查点工程或节点 ID 无效"),
            QStringLiteral("POINT_CHECKPOINT_KEY_INVALID")));
    QSqlQuery query(m_impl->database);
    if (!query.prepare(QStringLiteral(
            "SELECT config_revision, checkpoint_id, next_sequence, snapshot_bytes "
            "FROM realtime_point_checkpoints WHERE project_id=:project AND node_id=:node")))
        return Result::failure(sqlError(QStringLiteral("无法准备检查点查询"),
            query.lastError(), QStringLiteral("POINT_CHECKPOINT_SELECT_PREPARE_FAILED")));
    query.bindValue(QStringLiteral(":project"), projectId.toString());
    query.bindValue(QStringLiteral(":node"), nodeId.toString());
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取检查点"),
            query.lastError(), QStringLiteral("POINT_CHECKPOINT_SELECT_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    realtime::PointCheckpoint record;
    record.projectId = projectId.toString();
    record.nodeId = nodeId.toString();
    record.configRevision = query.value(0).toString();
    record.checkpointId = query.value(1).toString();
    bool numeric = false;
    record.nextSequence = query.value(2).toString().toULongLong(&numeric);
    record.encodedSnapshot = query.value(3).toByteArray();
    if (!numeric || !realtime::validatePointCheckpoint(record))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库检查点内容无效"),
            QStringLiteral("POINT_CHECKPOINT_STORED_INVALID")));
    return Result::success(std::optional{std::move(record)});
}

DbResult<void> MySqlPointCheckpointRepository::replace(
    const realtime::PointCheckpoint &checkpoint,
    const std::optional<QString> &expectedCheckpointId)
{
    using Result = DbResult<void>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-point-checkpoint-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!realtime::validatePointCheckpoint(checkpoint)
        || (expectedCheckpointId && !validCheckpointId(*expectedCheckpointId)))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("检查点内容或期望版本无效"),
            QStringLiteral("POINT_CHECKPOINT_WRITE_INVALID")));
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始检查点事务"),
            m_impl->database.lastError(), QStringLiteral("POINT_CHECKPOINT_BEGIN_FAILED")));
    QSqlQuery query(m_impl->database);
    const QString sql = expectedCheckpointId
        ? QStringLiteral(
            "UPDATE realtime_point_checkpoints SET config_revision=:revision, "
            "checkpoint_id=:checkpoint, next_sequence=:sequence, "
            "snapshot_bytes=:snapshot, updated_at=UTC_TIMESTAMP(6) "
            "WHERE project_id=:project AND node_id=:node AND checkpoint_id=:expected")
        : QStringLiteral(
            "INSERT INTO realtime_point_checkpoints (project_id, node_id, "
            "config_revision, checkpoint_id, next_sequence, snapshot_bytes, updated_at) "
            "VALUES (:project, :node, :revision, :checkpoint, :sequence, "
            ":snapshot, UTC_TIMESTAMP(6))");
    if (!query.prepare(sql)) {
        m_impl->database.rollback();
        return Result::failure(sqlError(QStringLiteral("无法准备检查点写入"),
            query.lastError(), QStringLiteral("POINT_CHECKPOINT_WRITE_PREPARE_FAILED")));
    }
    query.bindValue(QStringLiteral(":project"), checkpoint.projectId);
    query.bindValue(QStringLiteral(":node"), checkpoint.nodeId);
    query.bindValue(QStringLiteral(":revision"), checkpoint.configRevision);
    query.bindValue(QStringLiteral(":checkpoint"), checkpoint.checkpointId);
    query.bindValue(QStringLiteral(":sequence"), QString::number(checkpoint.nextSequence));
    query.bindValue(QStringLiteral(":snapshot"), checkpoint.encodedSnapshot);
    if (expectedCheckpointId)
        query.bindValue(QStringLiteral(":expected"), *expectedCheckpointId);
    if (!query.exec()) {
        const DbError failure = sqlError(QStringLiteral("无法写入检查点"),
            query.lastError(), QStringLiteral("POINT_CHECKPOINT_WRITE_FAILED"));
        m_impl->database.rollback();
        return Result::failure(failure);
    }
    if (query.numRowsAffected() != 1) {
        m_impl->database.rollback();
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("检查点期望版本不匹配"),
            QStringLiteral("POINT_CHECKPOINT_EXPECTED_MISMATCH")));
    }
    query.finish();
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        if (source.type() == QSqlError::ConnectionError)
            return Result::failure(error(DbErrorCode::CommitResultUnknown,
                QStringLiteral("检查点提交结果未知，须按检查点 ID 查证"),
                QStringLiteral("POINT_CHECKPOINT_COMMIT_UNKNOWN")));
        m_impl->database.rollback();
        return Result::failure(sqlError(QStringLiteral("检查点提交失败"),
            source, QStringLiteral("POINT_CHECKPOINT_COMMIT_FAILED")));
    }
    return Result::success();
}

}  // namespace powercommscada::persistence::mysql
