#include "powercommscada/history/HistoryRecordSelector.h"

#include <QTest>

#include <limits>

using namespace powercommscada;

namespace {
realtime::PointPartitionIdentity identity()
{
    return {QStringLiteral("project-1"), QStringLiteral("node-1"),
            QStringLiteral("instance-1"), QStringLiteral("revision-1"),
            QStringLiteral("stream-1")};
}

realtime::PointState point()
{
    realtime::PointState result;
    result.pointId = QStringLiteral("point-1");
    result.bindingId = QStringLiteral("binding-1");
    result.channelId = QStringLiteral("channel-1");
    result.sourceGeneration = 1;
    result.value = 10.0;
    result.quality.validity = realtime::Validity::Good;
    result.quality.freshness = realtime::Freshness::Fresh;
    result.receivedTime = {100, 0};
    return result;
}
}

class TestHistoryRecordSelector : public QObject
{
    Q_OBJECT
private slots:
    void recordsValueQualityAndSourceChanges();
    void recordsBcrSequenceCarryAdjustmentAndInvalidChanges();
    void appliesFloatDeadbandWithoutRoundingIntegers();
    void recordsOnIncomingPeriodicAndMaximumGapBoundaries();
    void resetsAtNewTrustedStreamAndBoundsTrackedPoints();
    void acceptsExplicitBoundedCapacity();
    void rejectsInvalidInputsWithoutMovingWatermark();
    void selectsWholeBatchWithoutPartialAdvance();
};

void TestHistoryRecordSelector::acceptsExplicitBoundedCapacity()
{
    history::HistoryRecordSelector selector(10000);
    auto sample = point();
    const auto stream = identity();
    const history::HistoryRecordPolicy policy;
    for (int i = 0; i < 10000; ++i) {
        sample.pointId = QStringLiteral("point-%1").arg(i);
        QCOMPARE(selector.observe(stream, 0, sample, policy), history::HistoryRecordDecision::Record);
    }
    QCOMPARE(selector.trackedPoints(), qsizetype(10000));
    sample.pointId = QStringLiteral("overflow");
    QCOMPARE(selector.observe(stream, 0, sample, policy), history::HistoryRecordDecision::CapacityExceeded);
    history::HistoryRecordSelector invalid(10001);
    QCOMPARE(invalid.observe(stream, 0, sample, policy), history::HistoryRecordDecision::CapacityExceeded);

    history::HistoryRecordSelector expanded(5000);
    for (int i = 0; i < 4096; ++i) {
        sample.pointId = QStringLiteral("batch-point-%1").arg(i);
        QCOMPARE(expanded.observe(stream, 0, sample, policy), history::HistoryRecordDecision::Record);
    }
    sample.pointId = QStringLiteral("batch-point-4096");
    realtime::PointPartitionBatch batch;
    batch.identity = stream; batch.sessionEpoch = 1; batch.updates = {{1, sample}};
    QHash<QString, history::HistoryRecordPolicy> policies{{sample.pointId, policy}};
    history::HistoryRecordSelector prepared;
    QCOMPARE(expanded.prepareBatch(batch, policies, &prepared).decision, history::HistoryRecordDecision::Record);
    QCOMPARE(expanded.trackedPoints(), qsizetype(4096));
    QCOMPARE(prepared.trackedPoints(), qsizetype(4097));
    sample.pointId = QStringLiteral("batch-point-4097");
    QCOMPARE(prepared.observe(stream, 0, sample, policy), history::HistoryRecordDecision::Record);
}

void TestHistoryRecordSelector::recordsValueQualityAndSourceChanges()
{
    history::HistoryRecordSelector selector;
    history::HistoryRecordPolicy policy;
    auto sample = point();
    const auto stream = identity();
    QCOMPARE(selector.observe(stream, 1, sample, policy),
             history::HistoryRecordDecision::Record);
    QCOMPARE(selector.observe(stream, 1, sample, policy),
             history::HistoryRecordDecision::DuplicateOrOld);
    QCOMPARE(selector.observe(stream, 2, sample, policy),
             history::HistoryRecordDecision::Skip);
    sample.quality.validity = realtime::Validity::Bad;
    QCOMPARE(selector.observe(stream, 3, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.sourceGeneration = 2;
    QCOMPARE(selector.observe(stream, 4, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.value = 11.0;
    QCOMPARE(selector.observe(stream, 5, sample, policy),
             history::HistoryRecordDecision::Record);
}

void TestHistoryRecordSelector::recordsBcrSequenceCarryAdjustmentAndInvalidChanges()
{
    history::HistoryRecordSelector selector;history::HistoryRecordPolicy policy;
    auto current=point();current.value=qint64(16777217);quint64 sequence=1;
    for (int bits:{0,1,31,63,127,255,0}) {
        current.quality.raw=realtime::RawQuality{"iec104-bcr",quint64(bits)};
        current.quality.validity=bits&128?realtime::Validity::Bad:realtime::Validity::Good;
        QCOMPARE(selector.observe(identity(),sequence++,current,policy),history::HistoryRecordDecision::Record);
        QCOMPARE(selector.observe(identity(),sequence++,current,policy),history::HistoryRecordDecision::Skip);
    }
    current.value=qint64(16777218);
    QCOMPARE(selector.observe(identity(),sequence++,current,policy),history::HistoryRecordDecision::Record);
}

void TestHistoryRecordSelector::appliesFloatDeadbandWithoutRoundingIntegers()
{
    history::HistoryRecordSelector selector;
    history::HistoryRecordPolicy policy;
    policy.floatDeadband = 0.5;
    auto sample = point();
    const auto stream = identity();
    QCOMPARE(selector.observe(stream, 1, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.value = 10.4;
    QCOMPARE(selector.observe(stream, 2, sample, policy),
             history::HistoryRecordDecision::Skip);
    sample.value = 10.5;
    QCOMPARE(selector.observe(stream, 3, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.value = quint64{9007199254740993ULL};
    QCOMPARE(selector.observe(stream, 4, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.value = quint64{9007199254740994ULL};
    QCOMPARE(selector.observe(stream, 5, sample, policy),
             history::HistoryRecordDecision::Record);
}

void TestHistoryRecordSelector::recordsOnIncomingPeriodicAndMaximumGapBoundaries()
{
    history::HistoryRecordSelector selector;
    history::HistoryRecordPolicy policy;
    policy.onValueChange = false;
    policy.onQualityChange = false;
    policy.periodicMillis = 1000;
    auto sample = point();
    const auto stream = identity();
    QCOMPARE(selector.observe(stream, 1, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.receivedTime = {100, 999000000};
    QCOMPARE(selector.observe(stream, 2, sample, policy),
             history::HistoryRecordDecision::Skip);
    sample.receivedTime = {101, 0};
    QCOMPARE(selector.observe(stream, 3, sample, policy),
             history::HistoryRecordDecision::Record);

    history::HistoryRecordSelector gapSelector;
    policy.periodicMillis.reset();
    policy.maximumGapMillis = 2000;
    sample.receivedTime = {100, 0};
    QCOMPARE(gapSelector.observe(stream, 1, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.receivedTime = {102, 0};
    QCOMPARE(gapSelector.observe(stream, 2, sample, policy),
             history::HistoryRecordDecision::Record);
}

void TestHistoryRecordSelector::resetsAtNewTrustedStreamAndBoundsTrackedPoints()
{
    history::HistoryRecordSelector selector;
    const history::HistoryRecordPolicy policy;
    auto sample = point();
    auto stream = identity();
    QCOMPARE(selector.observe(stream, 20, sample, policy),
             history::HistoryRecordDecision::Record);
    stream.streamId = QStringLiteral("stream-2");
    QCOMPARE(selector.observe(stream, 0, sample, policy),
             history::HistoryRecordDecision::Record);
    for (int i = 2; i <= history::HistoryRecordSelector::MaximumTrackedPoints; ++i) {
        sample.pointId = QStringLiteral("point-%1").arg(i);
        QCOMPARE(selector.observe(stream, 0, sample, policy),
                 history::HistoryRecordDecision::Record);
    }
    QCOMPARE(selector.trackedPoints(), history::HistoryRecordSelector::MaximumTrackedPoints);
    sample.pointId = QStringLiteral("point-overflow");
    QCOMPARE(selector.observe(stream, 0, sample, policy),
             history::HistoryRecordDecision::CapacityExceeded);
}

void TestHistoryRecordSelector::rejectsInvalidInputsWithoutMovingWatermark()
{
    history::HistoryRecordSelector selector;
    history::HistoryRecordPolicy policy;
    auto sample = point();
    const auto stream = identity();
    QCOMPARE(selector.observe(stream, 1, sample, policy),
             history::HistoryRecordDecision::Record);
    sample.value = std::numeric_limits<double>::infinity();
    QCOMPARE(selector.observe(stream, 2, sample, policy),
             history::HistoryRecordDecision::Invalid);
    sample.value = 11.0;
    QCOMPARE(selector.observe(stream, 2, sample, policy),
             history::HistoryRecordDecision::Record);
    policy.floatDeadband = -1.0;
    QCOMPARE(selector.observe(stream, 3, sample, policy),
             history::HistoryRecordDecision::Invalid);
    QCOMPARE(selector.observe(stream, 3, sample, {}),
             history::HistoryRecordDecision::Skip);
}

void TestHistoryRecordSelector::selectsWholeBatchWithoutPartialAdvance()
{
    history::HistoryRecordSelector selector;
    realtime::PointPartitionBatch batch;
    batch.identity = identity();
    batch.sessionEpoch = 1;
    auto first = point();
    auto second = point();
    second.pointId = QStringLiteral("point-2");
    second.bindingId = QStringLiteral("binding-2");
    second.channelId = QStringLiteral("channel-2");
    second.receivedTime.nanos = 1000000000;
    batch.updates = {{1, first}, {2, second}};
    QHash<QString, history::HistoryRecordPolicy> policies;
    policies.insert(first.pointId, {});
    policies.insert(second.pointId, {});
    history::HistoryRecordSelector prepared;
    const auto invalid = selector.prepareBatch(batch, policies, &prepared);
    QCOMPARE(invalid.decision, history::HistoryRecordDecision::Invalid);
    QVERIFY(invalid.recordIndices.isEmpty());
    QCOMPARE(selector.trackedPoints(), qsizetype{0});

    batch.updates[1].point.receivedTime.nanos = 0;
    const auto accepted = selector.prepareBatch(batch, policies, &prepared);
    QCOMPARE(accepted.decision, history::HistoryRecordDecision::Record);
    QCOMPARE(accepted.recordIndices, (QVector<qsizetype>{0, 1}));
    QCOMPARE(selector.trackedPoints(), qsizetype{0});
    QCOMPARE(prepared.trackedPoints(), qsizetype{2});
    selector = prepared; // 模拟历史事务提交后的状态安装。
    QCOMPARE(selector.trackedPoints(), qsizetype{2});

    batch.updates = {{3, first}, {5, second}};
    const auto gap = selector.prepareBatch(batch, policies, &prepared);
    QCOMPARE(gap.decision, history::HistoryRecordDecision::Invalid);
    QVERIFY(gap.recordIndices.isEmpty());
    QCOMPARE(prepared.trackedPoints(), qsizetype{0});

    batch.updates = {{3, first}};
    policies.clear();
    const auto notConfigured = selector.prepareBatch(batch, policies, &prepared);
    QCOMPARE(notConfigured.decision, history::HistoryRecordDecision::Skip);
    QCOMPARE(selector.trackedPoints(), qsizetype{2});
}

QTEST_MAIN(TestHistoryRecordSelector)
#include "test_history_record_selector.moc"
