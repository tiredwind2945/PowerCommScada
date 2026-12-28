// Artificial writer stalls on a disposable Forward database. This does not
// inject filesystem latency or measure sustained acquisition throughput.
#include "durableobservationqueue.h"
#include <powercomm/forwardwire/RecoveryObservation.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

using Queue = PowerCommForwarder::DurableObservationQueue;
namespace R = PowerComm::ForwardWire::Recovery;

namespace {
constexpr int Rate = 4080;
constexpr int Batch = 128;

void require(bool ok, const char *message)
{
    if (!ok) throw std::runtime_error(message);
}

QJsonObject context()
{
    return {{"projectId","project-1"},{"nodeId","node-1"},{"configRevision","revision-1"},
            {"captureId","capture-1"},{"monotonicEpoch","epoch-1"}};
}

QJsonObject point(int index, bool large)
{
    const auto id = QString::number(1 + (index - 1) % Rate);
    const auto value = large ? QJsonObject{{"kind","text"},{"value",QString(4096,'x')}}
                             : QJsonObject{{"kind","uint64"},{"value",QString::number(index)}};
    return {{"pointId","point-" + id},{"bindingId","binding-" + id},{"channelId","channel-1"},
            {"sourceGeneration","1"},{"sequence",QString::number(index)},{"value",value},
            {"quality",QJsonObject{{"validity","suspect"},{"freshness","fresh"},{"test",true},
                {"substituted",false},{"raw",QJsonObject{{"protocol","iec104"},{"bits","255"}}}}},
            {"sourceTime",QJsonObject{{"seconds","1720000000"},{"nanos",123000000},
                {"precision","millisecond"},{"trust","untrusted"}}},
            {"receivedTime",QJsonObject{{"seconds","1720000001"},{"nanos",456000000}}}};
}

quint64 nanos(int index) { return quint64(index) * 1000000000ULL / Rate; }

struct Input {
    int accepted = 0, rejected = 0, acceptedBatches = 0;
    qint64 acceptedBytes = 0, rejectedBytes = 0, maxEnqueueMicros = 0;
    QByteArray digest;
    QJsonObject firstRejection;
};

Input produce(Queue &queue, int seconds)
{
    const bool large = seconds == 0;
    const int planned = large ? 16384 : seconds * Rate;
    Input input;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto start = std::chrono::steady_clock::now();
    while (input.accepted < planned) {
        const int count = qMin(Batch, planned - input.accepted);
        QVector<Queue::Observation> observations;
        observations.reserve(count);
        QByteArray payload;
        for (int i = 1; i <= count; ++i) {
            const int index = input.accepted + i;
            const auto p = point(index, large);
            payload += R::encode(p);
            payload += '\n';
            observations.append({p,quint64(index),nanos(index)});
        }
        // Each reservation charges the compact point plus 1024 bytes per row.
        const qint64 charge = payload.size() + qint64(count) * (1024 - 1);
        if (!large)
            std::this_thread::sleep_until(start + std::chrono::nanoseconds(nanos(input.accepted + count)));
        QElapsedTimer timer;
        timer.start();
        const bool accepted = queue.observeBatch(std::move(observations));
        input.maxEnqueueMicros = qMax(input.maxEnqueueMicros, timer.nsecsElapsed() / 1000);
        if (!accepted) {
            input.rejected = count;
            input.rejectedBytes = charge;
            input.firstRejection = queue.status()["firstPendingRejection"].toObject();
            break; // A real capture is invalidated by its first refusal.
        }
        input.accepted += count;
        input.acceptedBytes += charge;
        ++input.acceptedBatches;
        hash.addData(payload);
    }
    if (!large) std::this_thread::sleep_until(start + std::chrono::seconds(seconds));
    input.digest = hash.result().toHex();
    return input;
}

// The queue has been destroyed before this independent read-only inspection.
// Check both stream metadata and every stored byte, including the two gaps.
QJsonObject audit(const QString &path, const QString &stream, const Input &input, bool large)
{
    const auto name = QStringLiteral("pending-benchmark-audit");
    const auto remove = qScopeGuard([&]{QSqlDatabase::removeDatabase(name);});
    auto db = QSqlDatabase::addDatabase("QSQLITE", name);
    db.setDatabaseName(path);
    db.setConnectOptions("QSQLITE_OPEN_READONLY");
    require(db.open(), "cannot open audit database");
    QSqlQuery q(db);
    q.setForwardOnly(true);
    require(q.exec("SELECT stream_id,context_bytes,next_sequence,ack_next_sequence,last_store_sequence,"
                   "last_monotonic_nanos,unclean,record_schema_version FROM recovery_observation_streams")
        && q.next() && q.value(0).toString() == stream && q.value(1).toByteArray() == R::encode(context())
        && q.value(2).toInt() == input.accepted + 3 && q.value(3).toInt() == 1
        && q.value(4).toInt() == input.accepted && q.value(5).toULongLong() == nanos(input.accepted)
        && q.value(6).toInt() == 0 && q.value(7).toInt() == 1 && !q.next() && !q.lastError().isValid(),
        "invalid durable capture head");
    q.finish();
    require(q.exec("SELECT stream_id,sequence,record_bytes,record_sha256,payload_bytes "
                   "FROM recovery_observations ORDER BY stream_id,sequence"), "cannot read durable rows");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    int sequence = 0;
    qint64 committedBytes = 0;
    const auto tail = input.rejected ? QStringLiteral("capacityExceeded") : QStringLiteral("captureStopped");
    while (q.next()) {
        ++sequence;
        const bool first = sequence == 1, last = sequence == input.accepted + 2;
        const int store = last ? input.accepted : sequence - 1;
        const auto raw = q.value(2).toByteArray();
        const auto r = QJsonDocument::fromJson(raw).object();
        require(q.value(0).toString() == stream && sequence == q.value(1).toInt()
            && raw.size() == q.value(4).toInt() && R::record(r) && R::encode(r) == raw
            && QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex() == q.value(3).toByteArray()
            && r["schemaVersion"].toInt() == 1 && r["streamId"].toString() == stream
            && r["context"].toObject() == context() && r["sequence"].toString() == QString::number(sequence)
            && r["storeSequence"].toString() == QString::number(store)
            && r["monotonicNanos"].toString() == QString::number(nanos(store)), "record integrity or order failure");
        if (first || last) {
            require(r["kind"].toString() == "gap" && r["point"].isNull()
                && r["reason"].toString() == (first ? QStringLiteral("captureStarted") : tail), "invalid gap");
        } else {
            require(r["kind"].toString() == "observation" && r["point"].toObject() == point(store,large),
                    "unexpected durable point");
            hash.addData(R::encode(r["point"].toObject()) + '\n');
            committedBytes += raw.size();
        }
    }
    const auto digest = hash.result().toHex();
    require(!q.lastError().isValid() && sequence == input.accepted + 2 && digest == input.digest,
            "durable rows differ from accepted prefix");
    return {{"committedRows",sequence - 2},{"committedRecordBytes",committedBytes},
            {"durablePointsSha256",QString::fromLatin1(digest)},{"initialGap","captureStarted"},
            {"closingGap",tail},{"closingSequence",sequence}};
}

QJsonObject run(int seconds, const Queue::Limits &limits)
{
    QTemporaryDir dir(QDir::tempPath() + "/forward-observation-pending-XXXXXX");
    require(dir.isValid(), "temporary directory unavailable");
    const auto path = dir.filePath("observations.sqlite");
    const bool large = seconds == 0;
    const int planned = large ? 16384 : seconds * Rate;
    QJsonObject result{{"schemaVersion",1},{"scenario",large ? "bytes" : QString::number(seconds) + "s"},
        {"model","artificial post-commit writer pause"},{"pacedRowsPerSecond",large ? 0 : Rate},
        {"batchRows",Batch},{"plannedRows",planned},{"requestedPauseSeconds",seconds}};
    Input input;
    QString stream;
    QSemaphore ready, paused, resume;
    bool opened = false, timedOut = false, ordered = true;
    quint64 notified = 0;
    std::atomic_int refusals{0}, unexpected{0};
    {
        Queue queue(limits);
        QObject::connect(&queue,&Queue::ready,&queue,[&](bool ok){opened=ok;ready.release();},Qt::DirectConnection);
        QObject::connect(&queue,&Queue::failed,&queue,[&](const QString &code){
            if (code == "OBSERVATION_PENDING_LIMIT") ++refusals;
            else ++unexpected;
        },Qt::DirectConnection);
        QObject::connect(&queue,&Queue::stored,&queue,[&](const QString &id, quint64 sequence){
            if (++notified != sequence) ordered = false;
            if (sequence == 1) {
                // The durable initial gap holds no pending observation credit.
                stream = id;
                paused.release();
                timedOut = !resume.tryAcquire(1,30000);
            } else if (id != stream) ordered = false;
        },Qt::DirectConnection);
        auto unblock = qScopeGuard([&]{resume.release();});
        queue.open(path);
        require(ready.tryAcquire(1,5000) && opened, "queue did not open");
        require(queue.beginCapture(context()) && paused.tryAcquire(1,5000), "writer did not pause");
        QElapsedTimer timer;
        timer.start();
        input = produce(queue,seconds);
        const auto blocked = queue.status();
        if (!input.rejected) require(queue.finishCapture(), "cannot queue capture stop");
        result["pauseMicros"] = timer.nsecsElapsed() / 1000;
        timer.restart();
        resume.release();
        unblock.dismiss();
        const bool clean = queue.closeForMaintenance();
        result["drainMicros"] = timer.nsecsElapsed() / 1000;
        result["cleanMaintenanceClose"] = clean;
        result["pendingRows"] = blocked["pendingWrites"];
        result["pendingBytes"] = blocked["pendingBytes"];
        result["afterDrain"] = queue.status();
    }
    require(!timedOut && !unexpected.load() && refusals.load() == int(input.rejected != 0),
            "unexpected queue error or writer pause timeout");
    require(ordered && notified == quint64(input.accepted + 2), "incorrect stored notification prefix");
    const auto evidence = audit(path,stream,input,large);
    for (auto it=evidence.begin();it!=evidence.end();++it) result[it.key()]=it.value();
    result["offeredRows"] = input.accepted + input.rejected;
    result["notOfferedRows"] = planned - input.accepted - input.rejected;
    result["acceptedRows"] = input.accepted;
    result["acceptedBatches"] = input.acceptedBatches;
    result["acceptedChargeBytes"] = input.acceptedBytes;
    result["acceptedPointsSha256"] = QString::fromLatin1(input.digest);
    result["rejectedRows"] = input.rejected;
    result["rejectedChargeBytes"] = input.rejectedBytes;
    result["firstRejectedStoreSequence"] = input.rejected ? input.accepted + 1 : 0;
    result["firstPendingRejection"] = input.firstRejection;
    result["failureCode"] = input.rejected ? "OBSERVATION_PENDING_LIMIT" : "";
    result["maximumEnqueueMicros"] = input.maxEnqueueMicros;
    const auto root = dir.path();
    require(dir.remove() && !QFileInfo::exists(root), "discarding temporary database failed");
    result["temporaryDirectoryRemoved"] = true;
    return result;
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc,argv);
    try {
        const auto scenario = app.arguments().value(1);
        require(argc == 3 && (scenario == "3s" || scenario == "6s" || scenario == "bytes"),
                "expected 3s, 6s or bytes and the limit variant");
        const auto variant = app.arguments().value(2);
        require(variant == "baseline" || variant == "candidate", "unknown limit variant");
        Queue::Limits limits;
        if (variant == "baseline") {
            limits.maximumPendingWrites = 16384;
            limits.maximumPendingBytes = 32 * 1024 * 1024;
        }
        const auto result = run(scenario == "3s" ? 3 : scenario == "6s" ? 6 : 0, limits);
        std::puts(QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"Forward pending benchmark: %s\n",error.what());
        return 1;
    }
}
