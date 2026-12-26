#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QHash>
#include <QMap>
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
    // A competing insert can still win after the one internal retry.
    // Only a byte mismatch on a fresh read proves a permanent conflict.
    if (numeric && code == 1062)
        return failure(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"), true);
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return failure(DbErrorCode::PermissionDenied, std::move(message),
                       QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return failure(DbErrorCode::Timeout, std::move(message),
                       QStringLiteral("QMYSQL:%1").arg(code), true);
    // A lost QMYSQL session may surface as StatementError or TransactionError
    // on the next operation, especially when reusing an idle worker connection.
    if (source.type() == QSqlError::ConnectionError
        || (numeric && (code == 2006 || code == 2013 || code == 2055 || code == 4031)))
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

constexpr qsizetype MaximumStatementRows = 64;
constexpr qsizetype MaximumStatementBytes = 512 * 1024;
// Six ASCII identifiers of at most 64 bytes plus numeric fields, placeholders
// and binary protocol framing. The encoded sample is budgeted separately.
constexpr qsizetype RowOverheadBudget = 1024;

QString rowPlaceholders(int columns, qsizetype rows)
{
    const QString row = QStringLiteral("(") + QStringLiteral("?,").repeated(columns).chopped(1) + QStringLiteral("),");
    return row.repeated(rows).chopped(1);
}

DbResult<void> checkRetentionHeads(QSqlDatabase &database, const QVector<history::HistorySample> &samples)
{
    using Result = DbResult<void>;
    using PointKey = QPair<QString, QString>;
    QMap<PointKey, realtime::UtcInstant> earliest;
    for (const auto &sample : samples) {
        const PointKey key{sample.identity.projectId, sample.point.pointId};
        auto found = earliest.find(key);
        if (found == earliest.end()) earliest.insert(key, sample.point.receivedTime);
        else if (before(sample.point.receivedTime, found.value())) found.value() = sample.point.receivedTime;
    }
    const auto keys = earliest.keys();
    for (qsizetype start = 0; start < keys.size(); start += MaximumStatementRows) {
        const auto count = std::min(MaximumStatementRows, keys.size() - start);
        QSqlQuery query(database);
        query.setForwardOnly(true);
        const QString sql = QStringLiteral("SELECT project_id,point_id,record_bytes FROM history_retention_heads "
            "WHERE kind='history' AND (project_id,point_id) IN (") + rowPlaceholders(2,count) + QLatin1Char(')');
        if (!query.prepare(sql))
            return Result::failure(history_retention::error(DbErrorCode::Unavailable,"HISTORY_RETENTION_HEAD_UNAVAILABLE"));
        for (qsizetype i = start; i < start + count; ++i) {
            query.addBindValue(keys[i].first);
            query.addBindValue(keys[i].second);
        }
        if (!query.exec())
            return Result::failure(history_retention::error(DbErrorCode::Unavailable,"HISTORY_RETENTION_HEAD_UNAVAILABLE"));
        while (query.next()) {
            const PointKey key{query.value(0).toString(), query.value(1).toString()};
            const auto lower = earliest.constFind(key);
            if (lower == earliest.cend())
                return Result::failure(history_retention::error(DbErrorCode::InvalidData,"HISTORY_RETENTION_HEAD_INVALID"));
            const auto allowed = history_retention::checkAppendHead(query.value(2).toByteArray(),
                {key.first, key.second, QStringLiteral("history")}, lower.value());
            if (!allowed) return allowed;
        }
        if (query.lastError().isValid())
            return Result::failure(history_retention::error(DbErrorCode::Unavailable,"HISTORY_RETENTION_HEAD_UNAVAILABLE"));
    }
    return Result::success();
}

void bindHistoryKey(QSqlQuery &query, const history::HistorySample &sample)
{
    query.addBindValue(sample.identity.projectId);
    if (sample.calculated) {
        query.addBindValue(sample.point.pointId);
        query.addBindValue((*sample.calculated)["executionId"].toString());
    } else {
        query.addBindValue(sample.identity.nodeId);
        query.addBindValue(sample.identity.instanceId);
        query.addBindValue(sample.identity.streamId);
        query.addBindValue(QString::number(sample.sessionEpoch));
    }
    query.addBindValue(QString::number(sample.sequence));
}

DbResult<void> appendHistoryGroup(QSqlDatabase &database, const QVector<history::HistorySample> &samples,
    const QVector<QByteArray> &encoded, const QVector<qsizetype> &indices, qsizetype start, qsizetype end)
{
    using Result = DbResult<void>;
    const bool calculated = bool(samples[indices[start]].calculated);
    const QString table = calculated ? QStringLiteral("calculated_history_samples") : QStringLiteral("history_samples");
    const QString keys = calculated ? QStringLiteral("project_id,point_id,execution_id,sequence")
        : QStringLiteral("project_id,node_id,instance_id,stream_id,session_epoch,sequence");
    const int keyColumns = calculated ? 4 : 6;
    // Bind unsigned 64-bit identifiers as canonical decimal strings, including
    // values above INT64_MAX. Compare numerically without float coercion.
    const QString keyTuple = calculated ? QStringLiteral("(?,?,?,CAST(? AS UNSIGNED)),")
        : QStringLiteral("(?,?,?,?,CAST(? AS UNSIGNED),CAST(? AS UNSIGNED)),");
    const QString readKeys = calculated ? QStringLiteral("project_id,point_id,execution_id,CAST(sequence AS CHAR)")
        : QStringLiteral("project_id,node_id,instance_id,stream_id,CAST(session_epoch AS CHAR),CAST(sequence AS CHAR)");
    QSqlQuery existing(database);
    existing.setForwardOnly(true);
    // Invalid oversized stored bytes cannot match any accepted input. Keep
    // collision detection exact without buffering arbitrary external blobs.
    // A retained sample is immutable and the guard excludes cleanup. A
    // locking read of absent keys could give unrelated writers gap locks
    // that deadlock on insert. Let the primary key arbitrate racing inserts.
    const QString lookup = QStringLiteral("SELECT ") + readKeys +
        QStringLiteral(",CASE WHEN OCTET_LENGTH(sample_bytes)<=? THEN sample_bytes END FROM ") +
        table + QStringLiteral(" WHERE (") + keys + QStringLiteral(") IN (") +
        keyTuple.repeated(end-start).chopped(1) + QLatin1Char(')');
    if (!existing.prepare(lookup))
        return Result::failure(sqlFailure(QStringLiteral("无法准备历史样本查重"),existing.lastError(),QStringLiteral("HISTORY_PREPARE_FAILED")));
    qsizetype largest = 0;
    for (qsizetype i = start; i < end; ++i) largest = std::max(largest,encoded[indices[i]].size());
    existing.addBindValue(qlonglong(largest));
    QHash<QString,qsizetype> missing;
    for (qsizetype i = start; i < end; ++i) {
        const auto index = indices[i];
        bindHistoryKey(existing,samples[index]);
        missing.insert(keyOf(samples[index]),index);
    }
    if (!existing.exec())
        return Result::failure(sqlFailure(QStringLiteral("无法检查历史样本重试"),existing.lastError(),QStringLiteral("HISTORY_SELECT_FAILED")));
    while (existing.next()) {
        QStringList parts;
        for (int column = 0; column < keyColumns; ++column) parts.append(existing.value(column).toString());
        const auto found = missing.find(parts.join(QChar(31)));
        if (found == missing.end() || existing.value(keyColumns).toByteArray() != encoded[found.value()])
            return Result::failure(failure(DbErrorCode::Conflict,QStringLiteral("同一历史样本序号已有不同内容"),QStringLiteral("HISTORY_SAMPLE_CONFLICT")));
        missing.erase(found);
    }
    if (existing.lastError().isValid())
        return Result::failure(sqlFailure(QStringLiteral("无法读取历史样本重试结果"),existing.lastError(),QStringLiteral("HISTORY_SELECT_FAILED")));
    existing.finish();
    if (missing.isEmpty()) return Result::success();

    const QString columns = calculated
        ? QStringLiteral(",config_revision,definition_sha256,calculated_seconds,calculated_nanos,sample_bytes")
        : QStringLiteral(",config_revision,point_id,received_seconds,received_nanos,sample_bytes");
    QSqlQuery insert(database);
    const QString sql = QStringLiteral("INSERT INTO ") + table + QLatin1Char('(') + keys + columns +
        QStringLiteral(") VALUES ") + rowPlaceholders(keyColumns+5,missing.size());
    if (!insert.prepare(sql))
        return Result::failure(sqlFailure(QStringLiteral("无法准备历史样本写入"),insert.lastError(),QStringLiteral("HISTORY_PREPARE_FAILED")));
    for (qsizetype i = start; i < end; ++i) {
        const auto index = indices[i];
        const auto &sample = samples[index];
        if (!missing.contains(keyOf(sample))) continue;
        bindHistoryKey(insert,sample);
        insert.addBindValue(sample.identity.configRevision);
        insert.addBindValue(calculated ? (*sample.calculated)["definitionSha256"].toString() : sample.point.pointId);
        insert.addBindValue(sample.point.receivedTime.seconds);
        insert.addBindValue(sample.point.receivedTime.nanos);
        insert.addBindValue(encoded[index]);
    }
    if (!insert.exec())
        return Result::failure(sqlFailure(QStringLiteral("无法写入历史样本"),insert.lastError(),QStringLiteral("HISTORY_INSERT_FAILED")));
    return Result::success();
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
    bool appendGuardPrepared = false;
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
    impl->database.setConnectOptions(config.connectOptions + QStringLiteral(";MYSQL_OPT_RECONNECT=FALSE"));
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
    QVector<qsizetype> acquired, calculated;
    for (const auto &sample : samples) {
        const auto &id = sample.identity;
        QByteArray bytes;
        const auto key = keyOf(sample);
        if (!validId(id.projectId) || (!sample.calculated&&(!validId(id.nodeId)
            || !validId(id.instanceId) || !validId(id.streamId)))
            || !validId(id.configRevision) || !validId(sample.point.pointId)
            || !validInstant(sample.point.receivedTime)
            || !history::HistorySampleCodec::encode(sample, &bytes)
            || keys.contains(key))
            return Result::failure(failure(DbErrorCode::InvalidData,
                QStringLiteral("历史样本身份、内容或批内唯一性无效"),
                QStringLiteral("HISTORY_SAMPLE_INVALID")));
        keys.insert(key);
        (sample.calculated ? calculated : acquired).append(encoded.size());
        encoded.push_back(std::move(bytes));
    }
    if (!m_impl->appendGuardPrepared) {
        const auto prepared = history_retention::prepareAppendGuard(m_impl->database);
        if (!prepared) return Result::failure(prepared.error());
        m_impl->appendGuardPrepared = true;
    }
    const auto write = [&]() -> Result {
        if (!m_impl->database.transaction())
            return Result::failure(sqlFailure(QStringLiteral("无法开始历史样本事务"),
                m_impl->database.lastError(), QStringLiteral("HISTORY_BEGIN_FAILED")));
        auto rollback = [&](const DbError &error) {
            if (!m_impl->database.rollback()) m_impl->database.close();
            return Result::failure(error);
        };
        history_retention::AppendGuardTiming guardTiming("HISTORY_APPEND_TIMING");
        const auto retentionGuard = guardTiming.acquire(m_impl->database);
        if (!retentionGuard) return rollback(retentionGuard.error());
        // The instance guard stabilizes present and absent retention heads until
        // COMMIT, including while later statement groups are checked and written.
        const auto retained = checkRetentionHeads(m_impl->database,samples);
        if (!retained) return rollback(retained.error());
        for (const auto *indices : {&acquired, &calculated}) {
            qsizetype start = 0;
            while (start < indices->size()) {
                qsizetype end = start;
                qsizetype bytes = 0;
                while (end < indices->size() && end - start < MaximumStatementRows) {
                    const auto next = encoded[indices->at(end)].size() + RowOverheadBudget;
                    if (bytes + next > MaximumStatementBytes) break;
                    bytes += next;
                    ++end;
                }
                static_assert(history::HistorySampleCodec::MaximumBytes + RowOverheadBudget <= MaximumStatementBytes);
                const auto written = appendHistoryGroup(m_impl->database,samples,encoded,*indices,start,end);
                if (!written) return rollback(written.error());
                start = end;
            }
        }
        if (!m_impl->database.commit()) {
            // A failed COMMIT response is not evidence of rollback. Reconcile by
            // stream identity and sequence on a new authenticated connection.
            m_impl->database.close();
            return Result::failure(failure(DbErrorCode::CommitResultUnknown,
                QStringLiteral("历史样本提交结果未知，须按流序号查证"),
                QStringLiteral("HISTORY_COMMIT_UNKNOWN")));
        }
        return Result::success();
    };
    auto result = write();
    // Only retry a rolled-back insert race or deadlock, at most once. A new
    // snapshot must check all retention bounds and original bytes again.
    // A missing COMMIT acknowledgement always closes the connection above.
    if (!result && m_impl->database.isOpen()
        && (result.error().diagnosticCode == QStringLiteral("QMYSQL:1062")
            || result.error().diagnosticCode == QStringLiteral("QMYSQL:1213")))
        return write();
    return result;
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
