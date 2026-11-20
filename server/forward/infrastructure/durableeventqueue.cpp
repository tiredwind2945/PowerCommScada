#include "durableeventqueue.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <limits>
#include <vector>

namespace PowerCommForwarder {
namespace {
bool validId(const QString &value)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}
constexpr qint64 MaximumEventBytes = 16 * 1024;
}

class DurableEventQueue::Impl
{
public:
    explicit Impl(DurableEventQueue *queue) : owner(queue)
    {
        worker = new QObject;
        worker->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        thread.start();
    }
    ~Impl()
    {
        QMetaObject::invokeMethod(worker, [this] {
            const QString name = db.connectionName();
            db.close();
            db = {};
            if (!name.isEmpty()) QSqlDatabase::removeDatabase(name);
        }, Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
    }
    bool execute(const QString &sql)
    {
        QSqlQuery query(db);
        return query.exec(sql);
    }
    void publish()
    {
        {
            QMutexLocker lock(&owner->m_statusMutex);
            owner->m_status.insert(QStringLiteral("ready"), available);
            owner->m_status.insert(QStringLiteral("count"), count);
            owner->m_status.insert(QStringLiteral("bytes"), bytes);
            owner->m_status.insert(QStringLiteral("writeTransactions"), QString::number(writeTransactions));
            owner->m_status.insert(QStringLiteral("largestWriteBatch"), largestWriteBatch);
        }
        emit owner->changed();
    }
    void storageError(const QString &operation)
    {
        owner->fail(QStringLiteral("EVENT_QUEUE_STORAGE_FAILED"), operation);
    }
    bool refresh()
    {
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral("SELECT COUNT(*), COALESCE(SUM(payload_bytes),0) FROM events"))
            || !query.next()) return false;
        count = query.value(0).toLongLong();
        bytes = query.value(1).toLongLong();
        publish();
        return true;
    }
    void open(const QString &path)
    {
        const QFileInfo file(path);
        if (path.isEmpty() || file.isSymLink()
            || !QDir().mkpath(file.absolutePath())) {
            owner->fail(QStringLiteral("EVENT_QUEUE_PATH_INVALID"), QStringLiteral("事件队列路径不可用"));
            emit owner->ready(false);
            return;
        }
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
            QStringLiteral("forward-events-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        db.setDatabaseName(file.absoluteFilePath());
        // Keep the worst-case lock wait for 256 accepted writes below the
        // service stop deadline; callers receive an explicit storage failure.
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=50"));
        if (!db.open() || !QFile::setPermissions(file.absoluteFilePath(),
                QFileDevice::ReadOwner | QFileDevice::WriteOwner)
            || !execute(QStringLiteral("PRAGMA journal_mode=WAL"))
            || !execute(QStringLiteral("PRAGMA synchronous=FULL"))
            || !execute(QStringLiteral("PRAGMA foreign_keys=ON"))
            || !execute(QStringLiteral("PRAGMA max_page_count=%1")
                .arg(owner->m_limits.maximumBytes / 4096 + 8192))) {
            storageError(QStringLiteral("无法打开持久事件队列"));
            emit owner->ready(false);
            return;
        }
        QSqlQuery version(db);
        if (!version.exec(QStringLiteral("PRAGMA user_version")) || !version.next()
            || (version.value(0).toInt() != 0 && version.value(0).toInt() != 1)) {
            owner->fail(QStringLiteral("EVENT_QUEUE_SCHEMA_UNSUPPORTED"), QStringLiteral("事件队列版本不兼容"));
            emit owner->ready(false);
            return;
        }
        if (!db.transaction()
            || !execute(QStringLiteral("CREATE TABLE IF NOT EXISTS streams("
                "stream_id TEXT PRIMARY KEY, project_id TEXT NOT NULL, node_id TEXT NOT NULL, "
                "next_sequence INTEGER NOT NULL CHECK(next_sequence>0), "
                "ack_next_sequence INTEGER NOT NULL DEFAULT 1, checkpoint_id TEXT, "
                "UNIQUE(project_id,node_id))"))
            || !execute(QStringLiteral("CREATE TABLE IF NOT EXISTS events("
                "queue_id INTEGER PRIMARY KEY AUTOINCREMENT, stream_id TEXT NOT NULL REFERENCES streams(stream_id), "
                "sequence INTEGER NOT NULL, event_id TEXT NOT NULL UNIQUE, config_revision TEXT NOT NULL, "
                "payload TEXT NOT NULL, payload_bytes INTEGER NOT NULL, stored_at TEXT NOT NULL, "
                "UNIQUE(stream_id,sequence))"))
            || !execute(QStringLiteral("PRAGMA user_version=1")) || !db.commit()) {
            db.rollback();
            storageError(QStringLiteral("无法初始化事件队列"));
            emit owner->ready(false);
            return;
        }
        available = true;
        if (!refresh()) {
            available = false;
            publish();
            storageError(QStringLiteral("无法读取事件队列容量"));
        }
        emit owner->ready(available);
    }
    struct PendingEvent { QString projectId, nodeId; QJsonObject event; };
    struct Receipt { QString eventId, streamId; quint64 sequence; };
    static constexpr size_t MaximumBatchEvents = 32;
    std::vector<PendingEvent> pending;
    bool flushScheduled = false;

    void stage(const QString &projectId, const QString &nodeId, QJsonObject event)
    {
        pending.push_back({projectId, nodeId, std::move(event)});
        if (pending.size() == MaximumBatchEvents) flush();
        if (!flushScheduled && !pending.empty()) {
            flushScheduled = true;
            QMetaObject::invokeMethod(worker, [this] {
                flushScheduled = false;
                flush();
            }, Qt::QueuedConnection);
        }
    }
    void flush()
    {
        if (pending.empty()) return;
        auto batch = std::move(pending);
        pending.clear();
        appendBatch(batch);
        owner->m_pendingWrites.fetch_sub(int(batch.size()));
    }
    void appendBatch(const std::vector<PendingEvent> &batch)
    {
        if (!available) {
            owner->fail(QStringLiteral("EVENT_QUEUE_NOT_READY"), QStringLiteral("事件尚未持久化：队列未就绪"));
            return;
        }
        if (!db.transaction()) { storageError(QStringLiteral("无法开始事件写入事务")); return; }
        std::vector<Receipt> receipts;
        qint64 addedBytes = 0;
        bool capacityExceeded = false;
        for (const auto &item : batch) {
            QSqlQuery stream(db);
            stream.prepare(QStringLiteral("SELECT stream_id,next_sequence FROM streams WHERE project_id=? AND node_id=?"));
            stream.addBindValue(item.projectId);
            stream.addBindValue(item.nodeId);
            if (!stream.exec()) { db.rollback(); storageError(QStringLiteral("无法读取事件流")); return; }
            QString streamId;
            qint64 sequence = 1;
            if (stream.next()) {
                streamId = stream.value(0).toString();
                sequence = stream.value(1).toLongLong();
            }
            stream.finish();
            if (sequence == std::numeric_limits<qint64>::max()) {
                db.rollback();
                owner->fail(QStringLiteral("EVENT_SEQUENCE_EXHAUSTED"), QStringLiteral("事件序号已耗尽"));
                return;
            }
            const QString eventId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            auto event = item.event;
            event.insert(QStringLiteral("eventId"), eventId);
            event.insert(QStringLiteral("sequence"), QString::number(sequence));
            const QByteArray payload = QJsonDocument(event).toJson(QJsonDocument::Compact);
            if (count + qint64(receipts.size()) >= owner->m_limits.maximumEvents
                || bytes + addedBytes + payload.size() > owner->m_limits.maximumBytes) {
                // Preserve the fitting FIFO prefix, just as individual writes
                // did. Never evict old events or advance a rejected sequence.
                capacityExceeded = true;
                break;
            }
            if (streamId.isEmpty()) {
                streamId = QUuid::createUuid().toString(QUuid::WithoutBraces);
                QSqlQuery create(db);
                create.prepare(QStringLiteral("INSERT INTO streams(stream_id,project_id,node_id,next_sequence) VALUES(?,?,?,1)"));
                create.addBindValue(streamId);
                create.addBindValue(item.projectId);
                create.addBindValue(item.nodeId);
                if (!create.exec()) { db.rollback(); storageError(QStringLiteral("无法建立事件流")); return; }
            }
            QSqlQuery insert(db);
            insert.prepare(QStringLiteral("INSERT INTO events(stream_id,sequence,event_id,config_revision,payload,payload_bytes,stored_at) VALUES(?,?,?,?,?,?,?)"));
            insert.addBindValue(streamId);
            insert.addBindValue(sequence);
            insert.addBindValue(eventId);
            insert.addBindValue(event.value(QStringLiteral("effectiveConfigRevision")).toString());
            insert.addBindValue(QString::fromUtf8(payload));
            insert.addBindValue(payload.size());
            insert.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
            QSqlQuery advance(db);
            advance.prepare(QStringLiteral("UPDATE streams SET next_sequence=? WHERE stream_id=?"));
            advance.addBindValue(sequence + 1);
            advance.addBindValue(streamId);
            if (!insert.exec() || !advance.exec()) {
                db.rollback();
                storageError(QStringLiteral("事件批次写入失败，未确认持久化"));
                return;
            }
            receipts.push_back({eventId, streamId, quint64(sequence)});
            addedBytes += payload.size();
        }
        if (!db.commit()) {
            db.rollback();
            storageError(QStringLiteral("事件事务提交失败，未确认持久化"));
            return;
        }
        ++writeTransactions;
        largestWriteBatch = std::max(largestWriteBatch, int(receipts.size()));
        count += qint64(receipts.size());
        bytes += addedBytes;
        publish();
        for (const auto &receipt : receipts)
            emit owner->eventStored(receipt.eventId, receipt.streamId, receipt.sequence);
        if (capacityExceeded)
            owner->fail(QStringLiteral("EVENT_QUEUE_FULL"), QStringLiteral("事件队列已满；旧事件保留，新事件未持久化"));
    }
    void page(const QString &requestId, quint64 afterQueueId, int limit)
    {
        QJsonObject result;
        if (!available) {
            result.insert(QStringLiteral("errorCode"), QStringLiteral("EVENT_QUEUE_NOT_READY"));
            emit owner->pageReady(requestId, result);
            return;
        }
        if (afterQueueId > quint64(std::numeric_limits<qint64>::max()) || limit < 1 || limit > 100) {
            result.insert(QStringLiteral("errorCode"), QStringLiteral("EVENT_PAGE_INVALID"));
            emit owner->pageReady(requestId, result);
            return;
        }
        QSqlQuery query(db);
        query.prepare(QStringLiteral("SELECT e.queue_id,e.stream_id,s.project_id,s.node_id,e.config_revision,e.payload,e.stored_at "
            "FROM events e JOIN streams s ON s.stream_id=e.stream_id WHERE e.queue_id>? ORDER BY e.queue_id LIMIT ?"));
        query.addBindValue(qint64(afterQueueId));
        query.addBindValue(limit + 1);
        if (!query.exec()) {
            result.insert(QStringLiteral("errorCode"), QStringLiteral("EVENT_QUEUE_STORAGE_FAILED"));
            storageError(QStringLiteral("事件队列导出失败"));
            emit owner->pageReady(requestId, result);
            return;
        }
        QJsonArray items;
        quint64 next = afterQueueId;
        bool more = false;
        while (query.next()) {
            if (items.size() == limit) { more = true; break; }
            next = query.value(0).toULongLong();
            items.append(QJsonObject{
                {QStringLiteral("queueId"), QString::number(next)},
                {QStringLiteral("streamId"), query.value(1).toString()},
                {QStringLiteral("projectId"), query.value(2).toString()},
                {QStringLiteral("nodeId"), query.value(3).toString()},
                {QStringLiteral("configRevision"), query.value(4).toString()},
                {QStringLiteral("event"), QJsonDocument::fromJson(query.value(5).toString().toUtf8()).object()},
                {QStringLiteral("storedAt"), query.value(6).toString()}});
        }
        result.insert(QStringLiteral("items"), items);
        result.insert(QStringLiteral("nextAfterId"), QString::number(next));
        result.insert(QStringLiteral("hasMore"), more);
        emit owner->pageReady(requestId, result);
    }
    void recoveryCursor(const QString &requestId, const QString &projectId,
                        const QString &nodeId)
    {
        auto reject = [&](const QString &code) {
            if (db.isOpen()) db.rollback();
            owner->fail(code, QStringLiteral("事件恢复游标未持久确认"));
            emit owner->recoveryCursorReady(requestId,
                {{QStringLiteral("errorCode"), code}});
        };
        if (!available || !db.transaction()) {
            reject(QStringLiteral("EVENT_QUEUE_NOT_READY"));
            return;
        }
        QSqlQuery ensure(db);
        ensure.prepare(QStringLiteral("INSERT OR IGNORE INTO streams"
            "(stream_id,project_id,node_id,next_sequence,ack_next_sequence) VALUES(?,?,?,1,1)"));
        ensure.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
        ensure.addBindValue(projectId);
        ensure.addBindValue(nodeId);
        if (!ensure.exec()) { reject(QStringLiteral("EVENT_QUEUE_STORAGE_FAILED")); return; }
        QSqlQuery query(db);
        query.prepare(QStringLiteral("SELECT stream_id,ack_next_sequence,next_sequence FROM streams"
            " WHERE project_id=? AND node_id=?"));
        query.addBindValue(projectId);
        query.addBindValue(nodeId);
        if (!query.exec() || !query.next()) { reject(QStringLiteral("EVENT_QUEUE_STORAGE_FAILED")); return; }
        const QString stream = query.value(0).toString();
        const quint64 from = query.value(1).toULongLong();
        const quint64 next = query.value(2).toULongLong();
        query.finish();
        if (!validId(stream) || from < 1 || next < from || next - from > 10000) {
            reject(QStringLiteral("EVENT_RECOVERY_CURSOR_INVALID")); return;
        }
        QSqlQuery retained(db);
        retained.prepare(QStringLiteral("SELECT COUNT(*),MIN(sequence),MAX(sequence) FROM events"
            " WHERE stream_id=? AND sequence>=? AND sequence<?"));
        retained.addBindValue(stream);
        retained.addBindValue(qint64(from));
        retained.addBindValue(qint64(next));
        if (!retained.exec() || !retained.next()
            || retained.value(0).toULongLong() != next - from
            || (next != from && (retained.value(1).toULongLong() != from
                || retained.value(2).toULongLong() != next - 1))) {
            reject(QStringLiteral("EVENT_RECOVERY_CURSOR_INVALID")); return;
        }
        retained.finish();
        if (!db.commit()) { reject(QStringLiteral("EVENT_RECOVERY_CURSOR_INVALID")); return; }
        emit owner->recoveryCursorReady(requestId,
            {{QStringLiteral("streamId"), stream},
             {QStringLiteral("replayFrom"), QString::number(from)},
             {QStringLiteral("nextSequence"), QString::number(next)},
             {QStringLiteral("failureGeneration"),
                QString::number(owner->status().value(QStringLiteral("failedOperations")).toInteger())}});
    }
    void acknowledge(const QString &streamId, quint64 nextSequence, const QString &level,
                     const QString &checkpointId, const QStringList &consumers)
    {
        if ((level != QStringLiteral("locallyPersisted") && level != QStringLiteral("targetCommitted"))
            || !validId(checkpointId) || !validId(streamId)
            || (level == QStringLiteral("locallyPersisted") && !consumers.isEmpty())
            || (level == QStringLiteral("targetCommitted") && consumers.isEmpty())
            || consumers.size() > 16
            || std::any_of(consumers.cbegin(), consumers.cend(), [](const QString &id) { return !validId(id); })
            || nextSequence < 1 || nextSequence > quint64(std::numeric_limits<qint64>::max())) {
            owner->fail(QStringLiteral("EVENT_DURABLE_ACK_REQUIRED"), QStringLiteral("事件仅凭有效持久检查点确认清理；received 不清理"));
            return;
        }
        if (!available || !db.transaction()) { storageError(QStringLiteral("无法开始事件确认事务")); return; }
        QSqlQuery stream(db);
        stream.prepare(QStringLiteral("SELECT next_sequence,ack_next_sequence FROM streams WHERE stream_id=?"));
        stream.addBindValue(streamId);
        if (!stream.exec() || !stream.next()
            || nextSequence > stream.value(0).toULongLong()
            || nextSequence < stream.value(1).toULongLong()) {
            db.rollback();
            owner->fail(QStringLiteral("EVENT_ACK_OUT_OF_RANGE"), QStringLiteral("事件确认流或连续水位无效"));
            return;
        }
        QSqlQuery remove(db);
        remove.prepare(QStringLiteral("DELETE FROM events WHERE stream_id=? AND sequence<?"));
        remove.addBindValue(streamId);
        remove.addBindValue(qint64(nextSequence));
        QSqlQuery advance(db);
        advance.prepare(QStringLiteral("UPDATE streams SET ack_next_sequence=?,checkpoint_id=? WHERE stream_id=?"));
        advance.addBindValue(qint64(nextSequence));
        advance.addBindValue(checkpointId);
        advance.addBindValue(streamId);
        if (!remove.exec() || !advance.exec() || !db.commit()) {
            db.rollback();
            storageError(QStringLiteral("事件确认未提交，保留未确认事件"));
            return;
        }
        if (!refresh()) storageError(QStringLiteral("无法更新事件容量统计"));
        emit owner->acknowledged(streamId, nextSequence);
    }
    DurableEventQueue *owner;
    QThread thread;
    QObject *worker = nullptr;
    QSqlDatabase db;
    bool available = false;
    qint64 count = 0;
    qint64 bytes = 0;
    quint64 writeTransactions = 0;
    int largestWriteBatch = 0;
};

DurableEventQueue::DurableEventQueue(QObject *parent) : DurableEventQueue(Limits{}, parent) {}
DurableEventQueue::DurableEventQueue(Limits limits, QObject *parent)
    : QObject(parent), m_limits(limits)
{
    m_limits.maximumEvents = std::clamp(m_limits.maximumEvents, 1, 100000);
    m_limits.maximumBytes = std::clamp<qint64>(m_limits.maximumBytes, 1024, 1024LL * 1024 * 1024);
    m_limits.maximumPendingWrites = std::clamp(m_limits.maximumPendingWrites, 1, 256);
    m_status = {{QStringLiteral("ready"), false}, {QStringLiteral("count"), 0},
        {QStringLiteral("bytes"), 0}, {QStringLiteral("maximumEvents"), m_limits.maximumEvents},
        {QStringLiteral("maximumBytes"), m_limits.maximumBytes}, {QStringLiteral("lastError"), QJsonValue::Null},
        {QStringLiteral("failedOperations"), 0}, {QStringLiteral("transportEnabled"), false}};
    m_impl = std::make_unique<Impl>(this);
}
DurableEventQueue::~DurableEventQueue()
{
    // Drain accepted writes while queued callbacks can still access m_impl.
    QMetaObject::invokeMethod(m_impl->worker, [this] { m_impl->flush(); }, Qt::BlockingQueuedConnection);
    m_impl.reset();
}

void DurableEventQueue::probe(std::function<void()> completion)
{
    QMetaObject::invokeMethod(m_impl->worker, [this, completion = std::move(completion)] {
        m_impl->flush();
        QMetaObject::invokeMethod(this, completion, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

bool DurableEventQueue::open(const QString &path)
{
    if (m_openRequested.exchange(true)) return false;
    return QMetaObject::invokeMethod(m_impl->worker, [this, path] { m_impl->open(path); }, Qt::QueuedConnection);
}

bool DurableEventQueue::enqueue(const QString &projectId, const QString &nodeId, const QJsonObject &event)
{
    if (!validId(projectId) || !validId(nodeId)
        || !validId(event.value(QStringLiteral("effectiveConfigRevision")).toString())
        || event.value(QStringLiteral("eventKind")) != QStringLiteral("pointTransition")
        || QJsonDocument(event).toJson(QJsonDocument::Compact).size() > MaximumEventBytes) {
        fail(QStringLiteral("EVENT_INPUT_INVALID"), QStringLiteral("事件上下文或大小无效，未持久化"));
        return false;
    }
    if (m_pendingWrites.fetch_add(1) >= m_limits.maximumPendingWrites) {
        --m_pendingWrites;
        fail(QStringLiteral("EVENT_WRITER_BUSY"), QStringLiteral("事件待写队列已满，新事件未持久化"));
        return false;
    }
    const bool queued = QMetaObject::invokeMethod(m_impl->worker,
        [this, projectId, nodeId, event] {
            m_impl->stage(projectId, nodeId, event);
        }, Qt::QueuedConnection);
    if (!queued) --m_pendingWrites;
    return queued;
}

void DurableEventQueue::requestPage(const QString &requestId, quint64 afterQueueId, int limit)
{
    if (m_pendingRequests.fetch_add(1) >= MaximumPendingRequests) {
        --m_pendingRequests;
        emit pageReady(requestId, {{QStringLiteral("errorCode"), QStringLiteral("EVENT_QUEUE_BUSY")}});
        return;
    }
    const bool queued = QMetaObject::invokeMethod(m_impl->worker,
        [this, requestId, afterQueueId, limit] {
            m_impl->flush();
            m_impl->page(requestId, afterQueueId, limit);
            --m_pendingRequests;
        }, Qt::QueuedConnection);
    if (!queued) {
        --m_pendingRequests;
        emit pageReady(requestId, {{QStringLiteral("errorCode"), QStringLiteral("EVENT_QUEUE_UNAVAILABLE")}});
    }
}
bool DurableEventQueue::requestRecoveryCursor(const QString &requestId,
    const QString &projectId, const QString &nodeId)
{
    if (!validId(requestId) || !validId(projectId) || !validId(nodeId)) return false;
    if (m_pendingRequests.fetch_add(1) >= MaximumPendingRequests) {
        --m_pendingRequests;
        return false;
    }
    const bool queued = QMetaObject::invokeMethod(m_impl->worker,
        [this, requestId, projectId, nodeId] {
            m_impl->flush();
            m_impl->recoveryCursor(requestId, projectId, nodeId);
            --m_pendingRequests;
        }, Qt::QueuedConnection);
    if (!queued) --m_pendingRequests;
    return queued;
}
void DurableEventQueue::acknowledge(const QString &streamId, quint64 nextSequence,
    const QString &level, const QString &checkpointId, const QStringList &consumers)
{
    if (m_pendingRequests.fetch_add(1) >= MaximumPendingRequests) {
        --m_pendingRequests;
        fail(QStringLiteral("EVENT_QUEUE_BUSY"), QStringLiteral("事件查询与确认请求已达上限"));
        return;
    }
    const bool queued = QMetaObject::invokeMethod(m_impl->worker,
        [this, streamId, nextSequence, level, checkpointId, consumers] {
            m_impl->flush();
            m_impl->acknowledge(streamId, nextSequence, level, checkpointId, consumers);
            --m_pendingRequests;
        }, Qt::QueuedConnection);
    if (!queued) {
        --m_pendingRequests;
        fail(QStringLiteral("EVENT_QUEUE_UNAVAILABLE"), QStringLiteral("事件确认任务未受理"));
    }
}
bool DurableEventQueue::closeForMaintenance()
{
    bool ok=false;
    QMetaObject::invokeMethod(m_impl->worker,[&]{
        m_impl->flush();
        const auto state=status();
        ok=m_impl->available && !m_pendingWrites.load() && !m_pendingRequests.load()
            && state["failedOperations"].toInteger()==0;
        m_impl->available=false;
        m_impl->db.close();
    },Qt::BlockingQueuedConnection);
    return ok;
}

QJsonObject DurableEventQueue::status() const
{
    QMutexLocker lock(&m_statusMutex);
    QJsonObject result = m_status;
    result.insert(QStringLiteral("pendingWrites"), m_pendingWrites.load());
    result.insert(QStringLiteral("pendingRequests"), m_pendingRequests.load());
    result.insert(QStringLiteral("maximumPendingRequests"), MaximumPendingRequests);
    return result;
}
void DurableEventQueue::fail(const QString &code, const QString &message)
{
    {
        QMutexLocker lock(&m_statusMutex);
        m_status.insert(QStringLiteral("lastError"), code);
        m_status.insert(QStringLiteral("lastErrorMessage"), message);
        m_status.insert(QStringLiteral("failedOperations"),
            m_status.value(QStringLiteral("failedOperations")).toInteger() + 1);
    }
    emit operationFailed(code, message);
    emit changed();
}

} // namespace PowerCommForwarder
