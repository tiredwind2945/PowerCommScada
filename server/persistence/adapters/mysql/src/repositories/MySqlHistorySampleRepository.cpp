#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <utility>
#include <algorithm>
#include <tuple>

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
    if(sample.calculated)return id.projectId+QChar(31)+sample.point.pointId+QChar(31)+(*sample.calculated)["executionId"].toString()+QChar(31)+QString::number(sample.sequence);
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
        removeMySqlDatabase(connectionName);
    }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
    bool readSnapshot = false;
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
    impl->database = registerMySqlDatabase(name);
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

DbResult<void> MySqlHistorySampleRepository::beginReadSnapshot()
{
    using R = DbResult<void>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("history-snapshot"));
    if (!access) return R::failure(access.error());
    if (m_impl->readSnapshot) return R::failure(failure(DbErrorCode::Conflict, {}, QStringLiteral("HISTORY_SNAPSHOT_ACTIVE")));
    QSqlQuery query(m_impl->database);
    if (!query.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        || !query.exec(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY")))
        return R::failure(sqlFailure(QStringLiteral("无法建立历史一致快照"), query.lastError(), QStringLiteral("HISTORY_SNAPSHOT_FAILED")));
    m_impl->readSnapshot = true;
    return R::success();
}

DbResult<void> MySqlHistorySampleRepository::appendBatch(
    const QVector<history::HistorySample> &samples)
{
    using Result = DbResult<void>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-history-sample-repository"));
    if (!thread) return Result::failure(thread.error());
    if (m_impl->readSnapshot) return Result::failure(failure(DbErrorCode::Conflict, QStringLiteral("只读快照禁止写入"), QStringLiteral("HISTORY_SNAPSHOT_READ_ONLY")));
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
        if (!validId(id.projectId) || (!sample.calculated&&(!validId(id.nodeId)
            || !validId(id.instanceId) || !validId(id.streamId)))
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
    const auto retentionGuard = history_retention::lockGuard(m_impl->database);
    if (!retentionGuard) { m_impl->database.rollback(); return Result::failure(retentionGuard.error()); }
    // The instance guard above serializes retention-head changes for this
    // transaction. A head can therefore be checked once per (project, point):
    // if its earliest received time is retained, every later item is retained.
    // Keep this grouping local to the transaction, and preserve first-key order.
    // Never cache a head across appendBatch calls or skip validation of its bytes.
    QHash<QString, qsizetype> retentionPositions;
    QVector<qsizetype> earliestSamples;
    retentionPositions.reserve(samples.size());
    earliestSamples.reserve(samples.size());
    for (qsizetype index = 0; index < samples.size(); ++index) {
        const auto &sample = samples.at(index);
        const QString key = sample.identity.projectId + QChar(u'\x1f') + sample.point.pointId;
        const auto position = retentionPositions.constFind(key);
        if (position == retentionPositions.constEnd()) {
            retentionPositions.insert(key, earliestSamples.size());
            earliestSamples.push_back(index);
        } else if (before(sample.point.receivedTime,
                          samples.at(earliestSamples.at(*position)).point.receivedTime)) {
            earliestSamples[*position] = index;
        }
    }
    for (const auto index : earliestSamples) {
        const auto &sample = samples.at(index);
        const auto allowed = history_retention::allowAppend(m_impl->database,
            {sample.identity.projectId,sample.point.pointId,QStringLiteral("history")}, sample.point.receivedTime);
        if (!allowed) { m_impl->database.rollback(); return Result::failure(allowed.error()); }
    }
    QSqlQuery existing(m_impl->database);
    QSqlQuery insert(m_impl->database),calculatedExisting(m_impl->database),calculatedInsert(m_impl->database);
    const bool prepared = existing.prepare(QStringLiteral(
        "SELECT sample_bytes FROM history_samples WHERE project_id=:project AND node_id=:node "
        "AND instance_id=:instance AND stream_id=:stream AND session_epoch=:epoch "
        "AND sequence=:sequence FOR UPDATE"))
        && insert.prepare(QStringLiteral(
        "INSERT INTO history_samples (project_id,node_id,instance_id,stream_id,session_epoch,"
        "sequence,config_revision,point_id,received_seconds,received_nanos,sample_bytes) "
        "VALUES (:project,:node,:instance,:stream,:epoch,:sequence,:revision,:point,"
        ":seconds,:nanos,:bytes)"))
        &&calculatedExisting.prepare(QStringLiteral("SELECT sample_bytes FROM calculated_history_samples WHERE project_id=:project AND point_id=:point AND execution_id=:execution AND sequence=:sequence FOR UPDATE"))
        &&calculatedInsert.prepare(QStringLiteral("INSERT INTO calculated_history_samples(project_id,point_id,execution_id,sequence,config_revision,definition_sha256,calculated_seconds,calculated_nanos,sample_bytes) VALUES (:project,:point,:execution,:sequence,:revision,:definition,:seconds,:nanos,:bytes)"));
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
        QSqlQuery &find=sample.calculated?calculatedExisting:existing;
        QSqlQuery &save=sample.calculated?calculatedInsert:insert;
        for (QSqlQuery *query : {&find, &save}) {
            query->bindValue(QStringLiteral(":project"), id.projectId);
            if(sample.calculated){query->bindValue(":point",sample.point.pointId);query->bindValue(":execution",(*sample.calculated)["executionId"].toString());}
            else {
            query->bindValue(QStringLiteral(":node"), id.nodeId);
            query->bindValue(QStringLiteral(":instance"), id.instanceId);
            query->bindValue(QStringLiteral(":stream"), id.streamId);
            query->bindValue(QStringLiteral(":epoch"), QString::number(sample.sessionEpoch));
            }
            query->bindValue(QStringLiteral(":sequence"), QString::number(sample.sequence));
        }
        if (!find.exec()) {
            const DbError err = sqlFailure(QStringLiteral("无法检查历史样本重试"),
                find.lastError(), QStringLiteral("HISTORY_SELECT_FAILED"));
            m_impl->database.rollback();
            return Result::failure(err);
        }
        if (find.next()) {
            const bool same = find.value(0).toByteArray() == encoded.at(i);
            find.finish();
            if (!same) {
                m_impl->database.rollback();
                return Result::failure(failure(DbErrorCode::Conflict,
                    QStringLiteral("同一历史样本序号已有不同内容"),
                    QStringLiteral("HISTORY_SAMPLE_CONFLICT")));
            }
            continue;
        }
        find.finish();
        if(sample.calculated)save.bindValue(":definition",(*sample.calculated)["definitionSha256"].toString());
        save.bindValue(QStringLiteral(":revision"), id.configRevision);
        save.bindValue(QStringLiteral(":point"), sample.point.pointId);
        save.bindValue(QStringLiteral(":seconds"), sample.point.receivedTime.seconds);
        save.bindValue(QStringLiteral(":nanos"), sample.point.receivedTime.nanos);
        save.bindValue(QStringLiteral(":bytes"), encoded.at(i));
        if (!save.exec()) {
            const DbError err = sqlFailure(QStringLiteral("无法写入历史样本"),
                save.lastError(), QStringLiteral("HISTORY_INSERT_FAILED"));
            m_impl->database.rollback();
            return Result::failure(err);
        }
        save.finish();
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
    if (after && ((!after->sourceKind.isEmpty()&&after->sourceKind!=u"acquired"&&after->sourceKind!=u"calculated")||(after->sourceKind==u"calculated"&&!after->sequence)||!validInstant(after->receivedTime)
        || before(after->receivedTime, from)
        || !before(after->receivedTime, through)
        || (after->sourceKind==u"calculated"?!validId(after->executionId):!validId(after->nodeId)||!validId(after->instanceId)||!validId(after->streamId))))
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
    if (after&&after->sourceKind==u"calculated")statement+=QStringLiteral("AND (received_seconds,received_nanos) > (:afterSeconds,:afterNanos) ");
    else if (after)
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
        if(after->sourceKind!=u"calculated") {
        query.bindValue(QStringLiteral(":afterNode"), after->nodeId);
        query.bindValue(QStringLiteral(":afterInstance"), after->instanceId);
        query.bindValue(QStringLiteral(":afterStream"), after->streamId);
        query.bindValue(QStringLiteral(":afterEpoch"), QString::number(after->sessionEpoch));
        query.bindValue(QStringLiteral(":afterSequence"), QString::number(after->sequence));
        }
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
            || !history::HistorySampleCodec::decode(bytes, &sample) || sample.calculated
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
    QSqlQuery calculated(m_impl->database);
    QString sql=QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ execution_id,sequence,config_revision,definition_sha256,calculated_seconds,calculated_nanos,sample_bytes FROM calculated_history_samples WHERE project_id=? AND point_id=? AND (calculated_seconds,calculated_nanos)>=(?,?) AND (calculated_seconds,calculated_nanos)<(?,?) ");
    if(after&&after->sourceKind==u"calculated")sql+=QStringLiteral("AND (calculated_seconds,calculated_nanos,execution_id,sequence)>(?,?,?,?) ");
    sql+=QStringLiteral("ORDER BY calculated_seconds,calculated_nanos,execution_id,sequence LIMIT ?");
    if(!calculated.prepare(sql))return Result::failure(failure(DbErrorCode::Unavailable,{},QStringLiteral("CALCULATED_HISTORY_PREPARE_FAILED")));
    calculated.addBindValue(projectId.toString());calculated.addBindValue(pointId.toString());calculated.addBindValue(lower.seconds);calculated.addBindValue(lower.nanos);calculated.addBindValue(through.seconds);calculated.addBindValue(through.nanos);
    if(after&&after->sourceKind==u"calculated"){calculated.addBindValue(after->receivedTime.seconds);calculated.addBindValue(after->receivedTime.nanos);calculated.addBindValue(after->executionId);calculated.addBindValue(QString::number(after->sequence));}
    calculated.addBindValue(limit);if(!calculated.exec())return Result::failure(failure(DbErrorCode::Unavailable,{},QStringLiteral("CALCULATED_HISTORY_QUERY_FAILED")));
    while(calculated.next()) {history::HistorySample sample;
        if(!history::HistorySampleCodec::decode(calculated.value(6).toByteArray(),&sample)||!sample.calculated||sample.identity.projectId!=projectId||sample.point.pointId!=pointId
            ||(*sample.calculated)["executionId"]!=calculated.value(0).toString()||sample.sequence!=calculated.value(1).toULongLong()||sample.identity.configRevision!=calculated.value(2).toString()
            ||(*sample.calculated)["definitionSha256"]!=calculated.value(3).toString()||sample.point.receivedTime.seconds!=calculated.value(4).toLongLong()||sample.point.receivedTime.nanos!=calculated.value(5).toUInt())
            return Result::failure(failure(DbErrorCode::InvalidData,{},QStringLiteral("CALCULATED_HISTORY_STORED_INVALID")));
        result.append(std::move(sample));
    }
    std::sort(result.begin(),result.end(),[](const auto &a,const auto &b){
        const auto x=std::tuple(a.point.receivedTime.seconds,a.point.receivedTime.nanos,bool(a.calculated));const auto y=std::tuple(b.point.receivedTime.seconds,b.point.receivedTime.nanos,bool(b.calculated));
        if(x!=y)return x<y;if(a.calculated)return std::tuple((*a.calculated)["executionId"].toString(),a.sequence)<std::tuple((*b.calculated)["executionId"].toString(),b.sequence);
        return std::tie(a.identity.nodeId,a.identity.instanceId,a.identity.streamId,a.sessionEpoch,a.sequence)<std::tie(b.identity.nodeId,b.identity.instanceId,b.identity.streamId,b.sessionEpoch,b.sequence);
    });
    if(result.size()>limit)result.resize(limit);
    return Result::success(std::move(result));
}

}  // namespace powercommscada::persistence::mysql
