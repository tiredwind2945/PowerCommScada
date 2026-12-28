#include "powercommscada/history/HistoryBatchQueue.h"

#include <QSemaphore>
#include <QMutexLocker>
#include <QElapsedTimer>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

using namespace powercommscada;

namespace {
realtime::PointPartitionBatch batch(quint64 sequence)
{
    realtime::PointPartitionBatch result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-1"),
        QStringLiteral("stream-1")};
    result.sessionEpoch = 1;
    realtime::PointState point;
    point.pointId = QStringLiteral("point-1");
    point.bindingId = QStringLiteral("binding-1");
    point.channelId = QStringLiteral("channel-1");
    point.value = sequence;
    point.receivedTime = {static_cast<qint64>(sequence), 0};
    result.updates.push_back({sequence, point});
    return result;
}
}

class TestHistoryBatchQueue : public QObject
{
    Q_OBJECT
private slots:
    void retriesWithoutCoalescingOrBlockingCaller();
    void rejectsAtBoundedCapacity();
    void reportsUncommittedBatchesAtStop();
    void batchesContiguousObservationsWithoutLosingTransitions();
    void groupedUpdatesRespectCapacityAndRetryInOrder();
    void sustainedProducerContinuesDuringSlowWriteAndDrainsAfterRecovery();
    void processorExceptionRetainsFrontAndRetriesInOrder();
};

void TestHistoryBatchQueue::retriesWithoutCoalescingOrBlockingCaller()
{
    std::atomic<int> attempts{0};
    QVector<quint64> committed;
    QMutex committedMutex;
    history::HistoryBatchQueue queue(
        [&](const realtime::PointPartitionBatch &input,
            const QHash<QString, history::HistoryRecordPolicy> &)
            -> persistence::DbResult<qsizetype> {
            if (++attempts == 1)
                return persistence::DbResult<qsizetype>::failure({
                    persistence::DbErrorCode::Unavailable, QStringLiteral("重试"),
                    QStringLiteral("TEST_RETRY"), true});
            QMutexLocker lock(&committedMutex);
            for (const auto &update : input.updates) committed.push_back(update.sequence);
            return persistence::DbResult<qsizetype>::success(input.updates.size());
        }, nullptr, std::chrono::milliseconds(10));
    QVERIFY(queue.submit(batch(1), {}));
    QVERIFY(queue.submit(batch(2), {}));
    QTRY_COMPARE_WITH_TIMEOUT(queue.committedBatches(), quint64{2}, 2000);
    QCOMPARE(queue.committedSamples(), quint64{2});
    QVERIFY(queue.failureCount() >= 1);
    QCOMPARE(queue.pendingBatches(), qsizetype{0});
    QMutexLocker lock(&committedMutex);
    QCOMPARE(committed, (QVector<quint64>{1, 2}));
    lock.unlock();
    queue.stop();
}

void TestHistoryBatchQueue::rejectsAtBoundedCapacity()
{
    QSemaphore entered;
    QSemaphore release;
    history::HistoryBatchQueue queue(
        [&](const realtime::PointPartitionBatch &,
            const QHash<QString, history::HistoryRecordPolicy> &)
            -> persistence::DbResult<qsizetype> {
            entered.release();
            release.acquire();
            return persistence::DbResult<qsizetype>::success(1);
        });
    QVERIFY(queue.submit(batch(1), {}));
    QVERIFY(entered.tryAcquire(1, 2000));
    for (int i = 2; i <= history::HistoryBatchQueue::MaximumPendingBatches; ++i) {
        QVERIFY(queue.submit(batch(i * 2), {}));
        QCOMPARE(queue.pointAckPressure(false), i >= 24);
        QCOMPARE(queue.pointAckPressure(true), i > 16);
    }
    QCOMPARE(queue.pendingBatches(), history::HistoryBatchQueue::MaximumPendingBatches);
    QVERIFY(!queue.submit(batch(33), {}));
    QCOMPARE(queue.rejectedCount(), quint64{1});
    release.release(history::HistoryBatchQueue::MaximumPendingBatches);
    QTRY_COMPARE_WITH_TIMEOUT(queue.committedBatches(), quint64{32}, 2000);
    queue.stop();
    QCOMPARE(queue.droppedOnStopCount(), quint64{0});
}

void TestHistoryBatchQueue::reportsUncommittedBatchesAtStop()
{
    history::HistoryBatchQueue queue(
        [](const realtime::PointPartitionBatch &,
           const QHash<QString, history::HistoryRecordPolicy> &)
            -> persistence::DbResult<qsizetype> {
            return persistence::DbResult<qsizetype>::failure({
                persistence::DbErrorCode::Unavailable, QStringLiteral("不可写"),
                QStringLiteral("TEST_UNAVAILABLE"), true});
        }, nullptr, std::chrono::seconds(5));
    QVERIFY(queue.submit(batch(1), {}));
    QVERIFY(queue.submit(batch(2), {}));
    QTRY_VERIFY_WITH_TIMEOUT(queue.failureCount() >= 1, 2000);
    queue.stop();
    QCOMPARE(queue.committedBatches(), quint64{0});
    QCOMPARE(queue.droppedOnStopCount(), quint64{2});
    QVERIFY(!queue.submit(batch(3), {}));
}


void TestHistoryBatchQueue::batchesContiguousObservationsWithoutLosingTransitions()
{
    QSemaphore entered, release;
    QVector<quint64> sequences;
    QVector<qsizetype> sizes;
    history::HistoryBatchQueue queue(
        [&](const realtime::PointPartitionBatch &input,
            const QHash<QString, history::HistoryRecordPolicy> &) {
            if (input.updates.first().sequence == 1) {entered.release();release.acquire();}
            sizes.push_back(input.updates.size());
            for (const auto &update : input.updates) sequences.push_back(update.sequence);
            return persistence::DbResult<qsizetype>::success(input.updates.size());
        });
    QVERIFY(queue.submit(batch(1), {}));
    QVERIFY(entered.tryAcquire(1, 2000));
    for (quint64 i = 2; i <= 1252; ++i) QVERIFY(queue.submit(batch(i), {}));
    QCOMPARE(queue.pendingUpdates(), qsizetype{1252});
    QCOMPARE(queue.pendingBatches(), qsizetype{3});
    // A new session, policy or sequence gap must start a separate transaction.
    auto next = batch(1253);next.sessionEpoch = 2;
    QVERIFY(queue.submit(next, {}));
    next = batch(1254);next.sessionEpoch = 2;
    QHash<QString, history::HistoryRecordPolicy> policies{{"point-1", {}}};
    QVERIFY(queue.submit(next, policies));
    next = batch(1256);next.sessionEpoch = 2;
    QVERIFY(queue.submit(next, policies));
    QCOMPARE(queue.pendingBatches(), qsizetype{6});
    release.release();
    queue.stop();
    QCOMPARE(queue.committedBatches(), quint64{1255});
    QCOMPARE(queue.committedSamples(), quint64{1255});
    QCOMPARE(queue.rejectedCount(), quint64{0});
    QCOMPARE(sizes, (QVector<qsizetype>{1, 1024, 227, 1, 1, 1}));
    for (int i = 0; i < 1254; ++i) QCOMPARE(sequences[i], quint64(i + 1));
    QCOMPARE(sequences.last(), quint64{1256});
}

void TestHistoryBatchQueue::groupedUpdatesRespectCapacityAndRetryInOrder()
{
    QSemaphore entered, release;
    std::atomic<bool> failed{false};
    QVector<quint64> committed;
    history::HistoryBatchQueue queue(
        [&](const realtime::PointPartitionBatch &input,
            const QHash<QString, history::HistoryRecordPolicy> &) {
            if (input.updates.first().sequence == 1) {entered.release();release.acquire();}
            if (input.updates.first().sequence == 2 && !failed.exchange(true))
                return persistence::DbResult<qsizetype>::failure({
                    persistence::DbErrorCode::Unavailable, "retry", "TEST_RETRY", true});
            for (const auto &update : input.updates) committed.push_back(update.sequence);
            return persistence::DbResult<qsizetype>::success(input.updates.size());
        }, nullptr, std::chrono::milliseconds(10));
    QVERIFY(queue.submit(batch(1), {}));
    QVERIFY(entered.tryAcquire(1, 2000));
    for (quint64 i = 2; i <= 8192; ++i) {
        QVERIFY(queue.submit(batch(i), {}));
        if (i == 4096 || i == 4097 || i == 6143 || i == 6144) {
            QCOMPARE(queue.pointAckPressure(false), i >= 6144);
            QCOMPARE(queue.pointAckPressure(true), i > 4096);
        }
    }
    QCOMPARE(queue.pendingUpdates(), qsizetype{8192});
    QVERIFY(!queue.submit(batch(8193), {}));
    QCOMPARE(queue.rejectedCount(), quint64{1});
    release.release();
    QTRY_COMPARE_WITH_TIMEOUT(queue.committedSamples(), quint64{8192}, 3000);
    QVERIFY(!queue.pointAckPressure(true));
    queue.stop();
    QCOMPARE(queue.failureCount(), quint64{1});
    QCOMPARE(committed.size(), qsizetype{8192});
    for (int i = 0; i < committed.size(); ++i) QCOMPARE(committed[i], quint64(i + 1));
}

void TestHistoryBatchQueue::sustainedProducerContinuesDuringSlowWriteAndDrainsAfterRecovery()
{
    constexpr quint64 SampleCount = 1000;
    QSemaphore entered, release;
    QVector<quint64> committed;
    std::atomic<quint64> offered{0};
    std::atomic<quint64> rejected{0};
    std::chrono::steady_clock::duration longestSubmit{};
    history::HistoryBatchQueue queue(
        [&](const realtime::PointPartitionBatch &input,
            const QHash<QString, history::HistoryRecordPolicy> &) {
            if (input.updates.first().sequence == 1) {
                entered.release();
                release.acquire(); // Model a slow database transaction.
            }
            for (const auto &update : input.updates) committed.push_back(update.sequence);
            return persistence::DbResult<qsizetype>::success(input.updates.size());
        });

    std::thread producer([&] {
        const auto start = std::chrono::steady_clock::now();
        for (quint64 sequence = 1; sequence <= SampleCount; ++sequence) {
            std::this_thread::sleep_until(start + std::chrono::milliseconds(sequence - 1));
            const auto input = batch(sequence);
            const auto before = std::chrono::steady_clock::now();
            if (!queue.submit(input, {})) ++rejected;
            longestSubmit = std::max(longestSubmit, std::chrono::steady_clock::now() - before);
            offered.store(sequence);
        }
    });

    const bool writerEntered = entered.tryAcquire(1, 2000);
    QElapsedTimer deadline;
    deadline.start();
    while (offered.load() < 400 && deadline.elapsed() < 3000) QTest::qWait(10);
    const auto offeredWhileBlocked = offered.load();
    const auto pendingWhileBlocked = queue.pendingUpdates();
    release.release();
    producer.join();

    QVERIFY(writerEntered);
    QVERIFY(offeredWhileBlocked >= 400);
    QVERIFY(pendingWhileBlocked >= 400);
    QCOMPARE(rejected.load(), quint64{0});
    QVERIFY(longestSubmit < std::chrono::milliseconds(100));
    QTRY_COMPARE_WITH_TIMEOUT(queue.committedSamples(), SampleCount, 5000);
    queue.stop();
    QCOMPARE(queue.pendingUpdates(), qsizetype{0});
    QCOMPARE(queue.droppedOnStopCount(), quint64{0});
    QCOMPARE(committed.size(), qsizetype(SampleCount));
    for (int i = 0; i < committed.size(); ++i) QCOMPARE(committed[i], quint64(i + 1));
}

void TestHistoryBatchQueue::processorExceptionRetainsFrontAndRetriesInOrder()
{
    QSemaphore entered, release;
    QVector<quint64> attempts, committed;
    bool throwFirst = true;
    history::HistoryBatchQueue queue(
        [&](const realtime::PointPartitionBatch &input,
            const QHash<QString, history::HistoryRecordPolicy> &)
            -> persistence::DbResult<qsizetype> {
            attempts.push_back(input.updates.first().sequence);
            if (throwFirst) {
                throwFirst = false;
                entered.release();
                release.acquire();
                throw std::runtime_error("injected failure");
            }
            for (const auto &update : input.updates) committed.push_back(update.sequence);
            return persistence::DbResult<qsizetype>::success(input.updates.size());
        }, nullptr, std::chrono::milliseconds(10));
    QVERIFY(queue.submit(batch(1), {}));
    QVERIFY(entered.tryAcquire(1, 2000));
    QVERIFY(queue.submit(batch(2), {}));
    QVERIFY(queue.submit(batch(4), {}));
    release.release();
    QTRY_COMPARE_WITH_TIMEOUT(queue.committedBatches(), quint64{3}, 2000);
    queue.stop();
    QCOMPARE(queue.failureCount(), quint64{1});
    QCOMPARE(queue.droppedOnStopCount(), quint64{0});
    QCOMPARE(queue.pendingUpdates(), qsizetype{0});
    QCOMPARE(attempts, (QVector<quint64>{1, 1, 2, 4}));
    QCOMPARE(committed, (QVector<quint64>{1, 2, 4}));
}

QTEST_MAIN(TestHistoryBatchQueue)
#include "test_history_batch_queue.moc"
