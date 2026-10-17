#include "powercommscada/app/PointCheckpointService.h"

#include <QSemaphore>
#include <QTest>

#include <atomic>
#include <chrono>
#include <thread>

using namespace powercommscada;

namespace {
std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot(
    QString node, quint64 sequence)
{
    auto result = std::make_shared<realtime::PointPartitionSnapshot>();
    result->identity = {QStringLiteral("project-1"), std::move(node),
                        QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                        QStringLiteral("stream-1")};
    result->snapshotId = QStringLiteral("snapshot-1");
    result->sessionEpoch = 1;
    result->nextSequence = sequence;
    return result;
}
}

class TestPointCheckpointService : public QObject
{
    Q_OBJECT
private slots:
    void coalescesLatestWhileWorkerIsBusy();
    void pacesOnlySameStreamAndDrainsNewestSnapshotOnStop();
    void boundsPendingStreamsIncludingInFlight();
    void retriesFailedWriteWithoutClaimingSuccess();
    void drainsPendingViewsOnStop();
    void reportsDroppedViewsWhenStopWriteFails();
    void retriesPendingFailureOnceDuringStop();
    void boundsStopDrainTime();
};

void TestPointCheckpointService::coalescesLatestWhileWorkerIsBusy()
{
    QSemaphore entered;
    QSemaphore release;
    QList<quint64> written;
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &checkpoint) {
            entered.release();
            release.acquire();
            written.append(checkpoint.nextSequence);
            return persistence::DbResult<void>::success();
        });
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QVERIFY(entered.tryAcquire(1, 3000));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 2)));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 3)));
    QCOMPARE(service.coalescedCount(), quint64{1});
    release.release(2);
    QTRY_COMPARE_WITH_TIMEOUT(service.savedCount(), quint64{2}, 3000);
    QCOMPARE(written, (QList<quint64>{1, 3}));
}

void TestPointCheckpointService::pacesOnlySameStreamAndDrainsNewestSnapshotOnStop()
{
    QSemaphore entered;
    QList<QPair<QString, quint64>> written;
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &checkpoint) {
            written.append({checkpoint.nodeId, checkpoint.nextSequence});
            entered.release();
            return persistence::DbResult<void>::success();
        }, nullptr, std::chrono::seconds(10), std::chrono::milliseconds(500));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QVERIFY(entered.tryAcquire(1, 3000));
    QTRY_COMPARE(service.savedCount(), quint64{1});
    for (quint64 sequence = 2; sequence <= 100; ++sequence)
        QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), sequence)));
    QTest::qWait(100);
    QCOMPARE(service.savedCount(), quint64{1});
    QCOMPARE(service.coalescedCount(), quint64{98});
    // Another stream is ready immediately despite node-1's paced snapshot.
    QVERIFY(service.submit(snapshot(QStringLiteral("node-2"), 1)));
    QVERIFY(entered.tryAcquire(1, 200));
    QTRY_COMPARE(service.savedCount(), quint64{2});
    QCOMPARE(written.last(), qMakePair(QStringLiteral("node-2"), quint64{1}));
    QTRY_COMPARE_WITH_TIMEOUT(service.savedCount(), quint64{3}, 2000);
    QCOMPARE(written.last(), qMakePair(QStringLiteral("node-1"), quint64{100}));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 101)));
    service.stop();
    QCOMPARE(service.savedCount(), quint64{4});
    QCOMPARE(written.last(), qMakePair(QStringLiteral("node-1"), quint64{101}));
    QCOMPARE(service.pendingStreams(), qsizetype{0});
    QCOMPARE(service.droppedOnStopCount(), quint64{0});
}

void TestPointCheckpointService::boundsPendingStreamsIncludingInFlight()
{
    QSemaphore entered;
    QSemaphore release;
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &) {
            entered.release();
            release.acquire();
            return persistence::DbResult<void>::success();
        });
    QVERIFY(service.submit(snapshot(QStringLiteral("node-0"), 1)));
    QVERIFY(entered.tryAcquire(1, 3000));
    for (int i = 1; i < app::PointCheckpointService::MaximumPendingStreams; ++i)
        QVERIFY(service.submit(snapshot(QStringLiteral("node-%1").arg(i), 1)));
    QVERIFY(!service.submit(snapshot(QStringLiteral("node-extra"), 1)));
    QCOMPARE(service.rejectedCount(), quint64{1});
    QCOMPARE(service.pendingStreams(),
             app::PointCheckpointService::MaximumPendingStreams);
    release.release(app::PointCheckpointService::MaximumPendingStreams);
    QTRY_COMPARE_WITH_TIMEOUT(service.savedCount(), quint64{64}, 10000);
}

void TestPointCheckpointService::retriesFailedWriteWithoutClaimingSuccess()
{
    std::atomic<int> attempts{0};
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &) {
            if (++attempts == 1)
                return persistence::DbResult<void>::failure({
                    persistence::DbErrorCode::Unavailable,
                    QStringLiteral("暂时不可写"), QStringLiteral("TEST_UNAVAILABLE"), true});
            return persistence::DbResult<void>::success();
        });
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QTRY_COMPARE_WITH_TIMEOUT(service.failureCount(), quint64{1}, 3000);
    QCOMPARE(service.savedCount(), quint64{0});
    QCOMPARE(service.pendingStreams(), qsizetype{1});
    QTRY_COMPARE_WITH_TIMEOUT(service.savedCount(), quint64{1}, 7000);
    QCOMPARE(attempts.load(), 2);
}

void TestPointCheckpointService::drainsPendingViewsOnStop()
{
    QSemaphore entered;
    QSemaphore release;
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &) {
            entered.release();
            release.acquire();
            return persistence::DbResult<void>::success();
        });
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QVERIFY(entered.tryAcquire(1, 3000));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-2"), 1)));
    std::thread unblock([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        release.release(2);
    });
    service.stop();
    unblock.join();
    QCOMPARE(service.savedCount(), quint64{2});
    QCOMPARE(service.pendingStreams(), qsizetype{0});
    QCOMPARE(service.droppedOnStopCount(), quint64{0});
}

void TestPointCheckpointService::reportsDroppedViewsWhenStopWriteFails()
{
    QSemaphore entered;
    QSemaphore release;
    std::atomic<int> attempts{0};
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &) {
            ++attempts;
            entered.release();
            release.acquire();
            return persistence::DbResult<void>::failure({
                persistence::DbErrorCode::Unavailable,
                QStringLiteral("暂时不可写"), QStringLiteral("TEST_UNAVAILABLE"), true});
        });
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QVERIFY(entered.tryAcquire(1, 3000));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-2"), 1)));
    std::thread unblock([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        release.release();
    });
    service.stop();
    unblock.join();
    QCOMPARE(attempts.load(), 1);
    QCOMPARE(service.savedCount(), quint64{0});
    QCOMPARE(service.failureCount(), quint64{1});
    QCOMPARE(service.droppedOnStopCount(), quint64{2});
    QCOMPARE(service.pendingStreams(), qsizetype{0});
}

void TestPointCheckpointService::retriesPendingFailureOnceDuringStop()
{
    std::atomic<int> attempts{0};
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &) {
            if (++attempts == 1)
                return persistence::DbResult<void>::failure({
                    persistence::DbErrorCode::Unavailable,
                    QStringLiteral("暂时不可写"), QStringLiteral("TEST_UNAVAILABLE"), true});
            return persistence::DbResult<void>::success();
        });
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QTRY_COMPARE_WITH_TIMEOUT(service.failureCount(), quint64{1}, 3000);
    service.stop();
    QCOMPARE(attempts.load(), 2);
    QCOMPARE(service.savedCount(), quint64{1});
    QCOMPARE(service.droppedOnStopCount(), quint64{0});
}

void TestPointCheckpointService::boundsStopDrainTime()
{
    QSemaphore entered;
    QSemaphore release;
    app::PointCheckpointService service(
        [&](const realtime::PointCheckpoint &) {
            entered.release();
            release.acquire();
            return persistence::DbResult<void>::success();
        }, nullptr, std::chrono::milliseconds(1));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-1"), 1)));
    QVERIFY(entered.tryAcquire(1, 3000));
    QVERIFY(service.submit(snapshot(QStringLiteral("node-2"), 1)));
    std::thread unblock([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        release.release();
    });
    service.stop();
    unblock.join();
    QCOMPARE(service.savedCount(), quint64{1});
    QCOMPARE(service.droppedOnStopCount(), quint64{1});
    QCOMPARE(service.pendingStreams(), qsizetype{0});
}

QTEST_MAIN(TestPointCheckpointService)
#include "test_point_checkpoint_service.moc"
