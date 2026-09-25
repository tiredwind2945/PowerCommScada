#include "powercommscada/history/HistoryBatchQueue.h"

#include <QSemaphore>
#include <QMutexLocker>
#include <QTest>

#include <atomic>
#include <chrono>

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
            committed.push_back(input.updates.first().sequence);
            return persistence::DbResult<qsizetype>::success(1);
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
    for (int i = 2; i <= history::HistoryBatchQueue::MaximumPendingBatches; ++i)
        QVERIFY(queue.submit(batch(i), {}));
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

QTEST_MAIN(TestHistoryBatchQueue)
#include "test_history_batch_queue.moc"
