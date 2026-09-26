#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <utility>

namespace powercommscada::persistence::mysql {
namespace {
DbError failure(DbErrorCode code, QString message, QString diagnostic,
                bool retryable = false)
{
    return {code, std::move(message), std::move(diagnostic), retryable};
}

DbError sqlFailure(QString message, const QSqlError &source, QString diagnostic)
{
    bool numeric = false;
    const int code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062)
        return failure(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return failure(DbErrorCode::PermissionDenied, std::move(message),
                       QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return failure(DbErrorCode::Timeout, std::move(message),
                       QStringLiteral("QMYSQL:%1").arg(code), true);
    if (source.type() == QSqlError::ConnectionError)
        return failure(DbErrorCode::Unavailable, std::move(message),
                       QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()), true);
    return failure(DbErrorCode::Internal, std::move(message), std::move(diagnostic));
}

bool validId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.matchView(value).hasMatch();
}

bool validInstant(realtime::UtcInstant instant)
{
    return instant.nanos < 1000000000;
}

bool before(realtime::UtcInstant left, realtime::UtcInstant right)
{
    return left.seconds < right.seconds
        || (left.seconds == right.seconds && left.nanos < right.nanos);
}

QString keyOf(const history::HistorySample &sample)
{
    const auto &id = sample.identity;
    return id.projectId + QChar(u'\x1f') + id.nodeId + QChar(u'\x1f')
        + id.instanceId + QChar(u'\x1f') + id.streamId + QChar(u'\x1f')
        + QString::number(sample.sessionEpoch) + QChar(u'\x1f')
        + QString::number(sample.sequence);
}
}  // namespace

class MySqlHistorySampleRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        QSqlDatabase::removeDatabase(connectionName);
    }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlHistorySampleRepository::MySqlHistorySampleRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
MySqlHistorySampleRepository::~MySqlHistorySampleRepository() = default;

DbResult<std::unique_ptr<MySqlHistorySampleRepository>>
MySqlHistorySampleRepository::connect(const MySqlProbeConfig &config,
                                      QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlHistorySampleRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(failure(DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return Result::failure(failure(DbErrorCode::InvalidData,
            QStringLiteral("MySQL 历史样本连接参数不完整"),
            QStringLiteral("MYSQL_HISTORY_CONFIG_INCOMPLETE")));
    const QString name = QStringLiteral("powercommscada-history-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlFailure(QStringLiteral("无法连接 MySQL 历史样本仓储"),
            impl->database.lastError(), QStringLiteral("MYSQL_HISTORY_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlFailure(QStringLiteral("无法设置历史仓储 UTC 时区"),
            timezone.lastError(), QStringLiteral("MYSQL_HISTORY_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlHistorySampleRepository>(
        new MySqlHistorySampleRepository(std::move(impl))));
}

DbResult<void> MySqlHistorySampleRepository::appendBatch(
    const QVector<history::HistorySample> &samples)
{
    using Result = DbResult<void>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-history-sample-repository"));
    if (!thread) return Result::failure(thread.error());
    if (samples.size() > 1024)
        return Result::failure(failure(DbErrorCode::InvalidData,
            QStringLiteral("历史样本批次超限"), QStringLiteral("HISTORY_BATCH_LIMIT")));
    if (samples.isEmpty()) return Result::success();
    QVector<QByteArray> encoded;
    encoded.reserve(samples.size());
    QSet<QString> keys;
    for (const auto &sample : samples) {
        const auto &id = sample.identity;
        QByteArray bytes;
        if (!validId(id.projectId) || !validId(id.nodeId)
            || !validId(id.instanceId) || !validId(id.streamId)
            || !validId(id.configRevision) || !validId(sample.point.pointId)
            || !validInstant(sample.point.receivedTime)
            || !history::HistorySampleCodec::encode(sample, &bytes)
            || keys.contains(keyOf(sample)))
            return Result::failure(failure(DbErrorCode::InvalidData,
                QStringLiteral("历史样本身份、内容或批内唯一性无效"),
                QStringLiteral("HISTORY_SAMPLE_INVALID")));
        keys.insert(keyOf(sample));
        encoded.push_back(std::move(bytes));
    }
    if (!m_impl->database.transaction())
        return Result::failure(sqlFailure(QStringLiteral("无法开始历史样本事务"),
            m_impl->database.lastError(), QStringLiteral("HISTORY_BEGIN_FAILED")));
    QSqlQuery existing(m_impl->database);
    QSqlQuery insert(m_impl->database);
    const bool prepared = existing.prepare(QStringLiteral(
        "SELECT sample_bytes FROM history_samples WHERE project_id=:project AND node_id=:node "
        "AND instance_id=:instance AND stream_id=:stream AND session_epoch=:epoch "
        "AND sequence=:sequence FOR UPDATE"))
        && insert.prepare(QStringLiteral(
        "INSERT INTO history_samples (project_id,node_id,instance_id,stream_id,session_epoch,"
        "sequence,config_revision,point_id,received_seconds,received_nanos,sample_bytes) "
        "VALUES (:project,:node,:instance,:stream,:epoch,:sequence,:revision,:point,"
        ":seconds,:nanos,:bytes)"));
    if (!prepared) {
        const DbError err = sqlFailure(QStringLiteral("无法准备历史样本语句"),
            existing.lastError().isValid() ? existing.lastError() : insert.lastError(),
            QStringLiteral("HISTORY_PREPARE_FAILED"));
        m_impl->database.rollback();
        return Result::failure(err);
    }
    for (qsizetype i = 0; i < samples.size(); ++i) {
        const auto &sample = samples.at(i);
        const auto &id = sample.identity;
        for (QSqlQuery *query : {&existing, &insert}) {
            query->bindValue(QStringLiteral(":project"), id.projectId);
            query->bindValue(QStringLiteral(":node"), id.nodeId);
            query->bindValue(QStringLiteral(":instance"), id.instanceId);
            query->bindValue(QStringLiteral(":stream"), id.streamId);
            query->bindValue(QStringLiteral(":epoch"), QString::number(sample.sessionEpoch));
            query->bindValue(QStringLiteral(":sequence"), QString::number(sample.sequence));
        }
        if (!existing.exec()) {
            const DbError err = sqlFailure(QStringLiteral("无法检查历史样本重试"),
                existing.lastError(), QStringLiteral("HISTORY_SELECT_FAILED"));
            m_impl->database.rollback();
            return Result::failure(err);
        }
        if (existing.next()) {
            const bool same = existing.value(0).toByteArray() == encoded.at(i);
            existing.finish();
            if (!same) {
                m_impl->database.rollback();
                return Result::failure(failure(DbErrorCode::Conflict,
                    QStringLiteral("同一历史样本序号已有不同内容"),
                    QStringLiteral("HISTORY_SAMPLE_CONFLICT")));
            }
            continue;
        }
        existing.finish();
        insert.bindValue(QStringLiteral(":revision"), id.configRevision);
        insert.bindValue(QStringLiteral(":point"), sample.point.pointId);
        insert.bindValue(QStringLiteral(":seconds"), sample.point.receivedTime.seconds);
        insert.bindValue(QStringLiteral(":nanos"), sample.point.receivedTime.nanos);
        insert.bindValue(QStringLiteral(":bytes"), encoded.at(i));
        if (!insert.exec()) {
            const DbError err = sqlFailure(QStringLiteral("无法写入历史样本"),
                insert.lastError(), QStringLiteral("HISTORY_INSERT_FAILED"));
            m_impl->database.rollback();
            return Result::failure(err);
        }
        insert.finish();
    }
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        if (source.type() == QSqlError::ConnectionError)
            return Result::failure(failure(DbErrorCode::CommitResultUnknown,
                QStringLiteral("历史样本提交结果未知，须按流序号查证"),
                QStringLiteral("HISTORY_COMMIT_UNKNOWN")));
        m_impl->database.rollback();
        return Result::failure(sqlFailure(QStringLiteral("历史样本提交失败"), source,
                                          QStringLiteral("HISTORY_COMMIT_FAILED")));
    }
    return Result::success();
}

DbResult<QVector<history::HistorySample>> MySqlHistorySampleRepository::query(
    QStringView projectId, QStringView pointId, realtime::UtcInstant from,
    realtime::UtcInstant through, qsizetype limit,
    std::optional<history::HistorySampleCursor> after)
{
    using Result = DbResult<QVector<history::HistorySample>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-history-sample-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(projectId) || !validId(pointId) || !validInstant(from)
        || !validInstant(through) || !before(from, through) || limit < 1 || limit > 1000)
        return Result::failure(failure(DbErrorCode::InvalidData,
            QStringLiteral("历史查询范围无效"), QStringLiteral("HISTORY_QUERY_INVALID")));
    if (after && (!validInstant(after->receivedTime)
        || before(after->receivedTime, from)
        || !before(after->receivedTime, through)
        || !validId(after->nodeId) || !validId(after->instanceId)
        || !validId(after->streamId)))
        return Result::failure(failure(DbErrorCode::InvalidData,
            QStringLiteral("历史续读位置无效"), QStringLiteral("HISTORY_CURSOR_INVALID")));
    QSqlQuery query(m_impl->database);
    QString statement = QStringLiteral(
        "SELECT /*+ MAX_EXECUTION_TIME(5000) */ node_id,instance_id,stream_id,session_epoch,sequence,config_revision,"
        "received_seconds,received_nanos,sample_bytes FROM history_samples "
        "WHERE project_id=:project AND point_id=:point "
        "AND (received_seconds > :fromSeconds OR "
        "(received_seconds = :fromSeconds AND received_nanos >= :fromNanos)) "
        "AND (received_seconds < :throughSeconds OR "
        "(received_seconds = :throughSeconds AND received_nanos < :throughNanos)) ");
    if (after)
        statement += QStringLiteral(
            "AND (received_seconds,received_nanos,node_id,instance_id,stream_id,"
            "session_epoch,sequence) > (:afterSeconds,:afterNanos,:afterNode,"
            ":afterInstance,:afterStream,:afterEpoch,:afterSequence) ");
    statement += QStringLiteral(
        "ORDER BY received_seconds,received_nanos,node_id,instance_id,stream_id,"
        "session_epoch,sequence LIMIT :limit");
    if (!query.prepare(statement))
        return Result::failure(sqlFailure(QStringLiteral("无法准备历史查询"),
            query.lastError(), QStringLiteral("HISTORY_QUERY_PREPARE_FAILED")));
    query.bindValue(QStringLiteral(":project"), projectId.toString());
    query.bindValue(QStringLiteral(":point"), pointId.toString());
    // 时间索引先从游标所在时标扫描，完整排序键再区分同一时标内的样本。
    const realtime::UtcInstant lower = after ? after->receivedTime : from;
    query.bindValue(QStringLiteral(":fromSeconds"), lower.seconds);
    query.bindValue(QStringLiteral(":fromNanos"), lower.nanos);
    query.bindValue(QStringLiteral(":throughSeconds"), through.seconds);
    query.bindValue(QStringLiteral(":throughNanos"), through.nanos);
    if (after) {
        query.bindValue(QStringLiteral(":afterSeconds"), after->receivedTime.seconds);
        query.bindValue(QStringLiteral(":afterNanos"), after->receivedTime.nanos);
        query.bindValue(QStringLiteral(":afterNode"), after->nodeId);
        query.bindValue(QStringLiteral(":afterInstance"), after->instanceId);
        query.bindValue(QStringLiteral(":afterStream"), after->streamId);
        query.bindValue(QStringLiteral(":afterEpoch"), QString::number(after->sessionEpoch));
        query.bindValue(QStringLiteral(":afterSequence"), QString::number(after->sequence));
    }
    query.bindValue(QStringLiteral(":limit"), limit);
    if (!query.exec())
        return Result::failure(sqlFailure(QStringLiteral("历史查询失败"),
            query.lastError(), QStringLiteral("HISTORY_QUERY_FAILED")));
    QVector<history::HistorySample> result;
    while (query.next()) {
        history::HistorySample sample;
        bool epochOk = false;
        bool sequenceOk = false;
        const quint64 epoch = query.value(3).toString().toULongLong(&epochOk);
        const quint64 sequence = query.value(4).toString().toULongLong(&sequenceOk);
        const QByteArray bytes = query.value(8).toByteArray();
        if (!epochOk || !sequenceOk
            || !history::HistorySampleCodec::decode(bytes, &sample)
            || sample.identity.projectId != projectId
            || sample.identity.nodeId != query.value(0).toString()
            || sample.identity.instanceId != query.value(1).toString()
            || sample.identity.streamId != query.value(2).toString()
            || sample.sessionEpoch != epoch || sample.sequence != sequence
            || sample.identity.configRevision != query.value(5).toString()
            || sample.point.pointId != pointId
            || sample.point.receivedTime.seconds != query.value(6).toLongLong()
            || sample.point.receivedTime.nanos != query.value(7).toUInt())
            return Result::failure(failure(DbErrorCode::InvalidData,
                QStringLiteral("数据库历史样本索引与载荷不一致"),
                QStringLiteral("HISTORY_STORED_INVALID")));
        result.push_back(std::move(sample));
    }
    return Result::success(std::move(result));
}

}  // namespace powercommscada::persistence::mysql
