#include "powercommscada/history/HistoryBatchProcessor.h"

#include <QTest>

using namespace powercommscada;

namespace {
class FakeRepository final : public history::IHistorySampleRepository
{
public:
    bool failNext = false;
    QVector<history::HistorySample> stored;
    persistence::DbResult<void> appendBatch(
        const QVector<history::HistorySample> &samples) override
    {
        if (failNext) {
            failNext = false;
            return persistence::DbResult<void>::failure({
                persistence::DbErrorCode::Unavailable, QStringLiteral("不可写"),
                QStringLiteral("TEST_UNAVAILABLE"), true});
        }
        stored += samples;
        return persistence::DbResult<void>::success();
    }
    persistence::DbResult<QVector<history::HistorySample>> query(
        QStringView, QStringView, realtime::UtcInstant,
        realtime::UtcInstant, qsizetype,
        std::optional<history::HistorySampleCursor>) override
    { return persistence::DbResult<QVector<history::HistorySample>>::success(stored); }
};

realtime::PointPartitionBatch batch(quint64 sequence, quint64 value)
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
    point.sourceGeneration = 1;
    point.value = value;
    point.receivedTime = {static_cast<qint64>(sequence), 0};
    result.updates.push_back({sequence, point});
    return result;
}
}

class TestHistoryBatchProcessor : public QObject
{
    Q_OBJECT
private slots:
    void advancesOnlyAfterRepositoryCommit();
    void skipsUnchangedInputAndRejectsInvalidBatch();
    void configuredCapacityPreservesAtomicRetry();
};

void TestHistoryBatchProcessor::configuredCapacityPreservesAtomicRetry()
{
    FakeRepository repository;
    history::HistoryBatchProcessor processor(&repository, 50000);
    QHash<QString, history::HistoryRecordPolicy> policies;
    quint64 sequence = 0;
    for (int start = 0; start < 50000; start += 500) {
        auto current = batch(1, 10);
        current.updates.clear();
        for (int i = start; i < start + 500; ++i) {
            auto sample = batch(1, 10).updates.first().point;
            sample.pointId = QStringLiteral("point-%1").arg(i);
            policies.insert(sample.pointId, {});
            current.updates.append({++sequence, sample});
        }
        if (start == 49000) {
            repository.failNext = true;
            QVERIFY(!processor.process(current, policies));
            QCOMPARE(processor.trackedPoints(), qsizetype(49000));
            QCOMPARE(repository.stored.size(), qsizetype(49000));
        }
        const auto result = processor.process(current, policies);
        QVERIFY(result);
        QCOMPARE(result.value(), qsizetype(500));
    }
    QCOMPARE(processor.trackedPoints(), qsizetype(50000));
    QCOMPARE(repository.stored.size(), qsizetype(50000));
    auto extra = batch(++sequence, 10);
    extra.updates.first().point.pointId = QStringLiteral("point-overflow");
    policies.insert(QStringLiteral("point-overflow"), {});
    const auto overflow = processor.process(extra, policies);
    QVERIFY(!overflow);
    QCOMPARE(overflow.error().code, persistence::DbErrorCode::CapacityExceeded);
    QCOMPARE(processor.trackedPoints(), qsizetype(50000));
    QCOMPARE(repository.stored.size(), qsizetype(50000));
}

void TestHistoryBatchProcessor::advancesOnlyAfterRepositoryCommit()
{
    FakeRepository repository;
    history::HistoryBatchProcessor processor(&repository);
    QHash<QString, history::HistoryRecordPolicy> policies;
    policies.insert(QStringLiteral("point-1"), {});
    repository.failNext = true;
    const auto failed = processor.process(batch(1, 10), policies);
    QVERIFY(!failed);
    QCOMPARE(processor.trackedPoints(), qsizetype{0});
    QCOMPARE(repository.stored.size(), qsizetype{0});
    const auto retry = processor.process(batch(1, 10), policies);
    QVERIFY(retry);
    QCOMPARE(retry.value(), qsizetype{1});
    QCOMPARE(processor.trackedPoints(), qsizetype{1});
    QCOMPARE(repository.stored.size(), qsizetype{1});
    QCOMPARE(repository.stored.first().sequence, quint64{1});
}

void TestHistoryBatchProcessor::skipsUnchangedInputAndRejectsInvalidBatch()
{
    FakeRepository repository;
    history::HistoryBatchProcessor processor(&repository);
    QHash<QString, history::HistoryRecordPolicy> policies;
    policies.insert(QStringLiteral("point-1"), {});
    QVERIFY(processor.process(batch(1, 10), policies));
    const auto skipped = processor.process(batch(2, 10), policies);
    QVERIFY(skipped);
    QCOMPARE(skipped.value(), qsizetype{0});
    QCOMPARE(repository.stored.size(), qsizetype{1});
    auto malformed = batch(3, 11);
    malformed.updates.first().point.pointId.clear();
    const auto rejected = processor.process(malformed, policies);
    QVERIFY(!rejected);
    QCOMPARE(repository.stored.size(), qsizetype{1});
    const auto next = processor.process(batch(3, 11), policies);
    QVERIFY(next);
    QCOMPARE(next.value(), qsizetype{1});
    QCOMPARE(repository.stored.size(), qsizetype{2});
}

QTEST_MAIN(TestHistoryBatchProcessor)
#include "test_history_batch_processor.moc"
