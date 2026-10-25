#include "powercommscada/history/HistoryTrendReducer.h"

#include <QTest>

#include <limits>

using namespace powercommscada;

namespace {

history::HistorySample sample(qint64 second, realtime::TypedValue value)
{
    history::HistorySample result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-1"),
        QStringLiteral("stream-1")};
    result.sessionEpoch = 1;
    result.sequence = static_cast<quint64>(second + 1);
    result.point.pointId = QStringLiteral("point-1");
    result.point.bindingId = QStringLiteral("binding-1");
    result.point.channelId = QStringLiteral("channel-1");
    result.point.value = std::move(value);
    result.point.quality.validity = realtime::Validity::Good;
    result.point.quality.freshness = realtime::Freshness::Fresh;
    result.point.receivedTime = {second, 0};
    return result;
}

}

class TestHistoryTrendReducer : public QObject
{
    Q_OBJECT
private slots:
    void aggregatesExactIntegersDecimalsAndDiscontinuities();
    void aggregateRejectsExcessiveBoundariesWithoutPartialOutput();
    void aggregatePreservesRepresentativesAtMaximumInput();
    void aggregateDeduplicatesRepresentativesAndPreservesEmptyBuckets();
    void preservesExtremaAndQualityBreaks();
    void rejectsInsufficientBudgetWithoutPartialOutput();
    void preservesDiscreteTransitionsAndPrecision();
    void fillsSpareBudgetAcrossTheWindow();
    void preservesLocalPeaksInSeparateBuckets();
    void preservesSourceBoundary();
    void rejectsInvalidInput();
};

void TestHistoryTrendReducer::preservesExtremaAndQualityBreaks()
{
    QVector<history::HistorySample> samples;
    const double values[]{0, 1, 10, 2, 3, 4, 5, 6, 7, 8};
    for (qint64 i = 0; i < 10; ++i)
        samples.push_back(sample(i, values[i]));
    for (qsizetype i = 5; i < samples.size(); ++i)
        samples[i].point.quality.validity = realtime::Validity::Suspect;
    QVector<qsizetype> selected;
    QCOMPARE(history::HistoryTrendReducer::select(samples, 5, &selected),
             history::TrendReductionOutcome::Reduced);
    QCOMPARE(selected, (QVector<qsizetype>{0, 2, 4, 5, 9}));
    QCOMPARE(std::get<double>(samples.at(selected.at(1)).point.value), 10.0);
}

void TestHistoryTrendReducer::rejectsInsufficientBudgetWithoutPartialOutput()
{
    QVector<history::HistorySample> samples;
    for (qint64 i = 0; i < 8; ++i) {
        samples.push_back(sample(i, static_cast<double>(i)));
        samples.last().point.quality.validity =
            i % 2 ? realtime::Validity::Bad : realtime::Validity::Good;
    }
    QVector<qsizetype> selected{77};
    QCOMPARE(history::HistoryTrendReducer::select(samples, 4, &selected),
             history::TrendReductionOutcome::InsufficientBudget);
    QVERIFY(selected.isEmpty());
}

void TestHistoryTrendReducer::preservesDiscreteTransitionsAndPrecision()
{
    QVector<history::HistorySample> samples;
    for (qint64 i = 0; i < 5; ++i)
        samples.push_back(sample(i, quint64{9007199254740993ULL}
            + static_cast<quint64>(i / 2)));
    QVector<qsizetype> selected;
    QCOMPARE(history::HistoryTrendReducer::select(samples, 4, &selected),
             history::TrendReductionOutcome::InsufficientBudget);
    QCOMPARE(history::HistoryTrendReducer::select(samples, 5, &selected),
             history::TrendReductionOutcome::Reduced);
    QCOMPARE(selected, (QVector<qsizetype>{0, 1, 2, 3, 4}));
    QCOMPARE(std::get<quint64>(samples.at(0).point.value), quint64{9007199254740993ULL});
}

void TestHistoryTrendReducer::fillsSpareBudgetAcrossTheWindow()
{
    QVector<history::HistorySample> samples;
    for (qint64 i = 0; i < 10; ++i)
        samples.push_back(sample(i, static_cast<double>(i)));
    QVector<qsizetype> selected;
    QCOMPARE(history::HistoryTrendReducer::select(samples, 4, &selected),
             history::TrendReductionOutcome::Reduced);
    QCOMPARE(selected, (QVector<qsizetype>{0, 3, 6, 9}));
}

void TestHistoryTrendReducer::preservesLocalPeaksInSeparateBuckets()
{
    QVector<history::HistorySample> samples;
    for (qint64 i = 0; i < 12; ++i)
        samples.push_back(sample(i, i == 4 ? 50.0 : i == 8 ? 40.0 : 0.0));
    QVector<qsizetype> selected;
    QCOMPARE(history::HistoryTrendReducer::select(samples, 8, &selected),
             history::TrendReductionOutcome::Reduced);
    QVERIFY(selected.contains(4));
    QVERIFY(selected.contains(8));
    QCOMPARE(selected.first(), qsizetype{0});
    QCOMPARE(selected.last(), qsizetype{11});
}

void TestHistoryTrendReducer::preservesSourceBoundary()
{
    QVector<history::HistorySample> samples;
    for (qint64 i = 0; i < 5; ++i) {
        samples.push_back(sample(i, static_cast<double>(i)));
        samples.last().point.sourceGeneration = i < 3 ? 1 : 2;
    }
    QVector<qsizetype> selected;
    QCOMPARE(history::HistoryTrendReducer::select(samples, 4, &selected),
             history::TrendReductionOutcome::Reduced);
    QCOMPARE(selected, (QVector<qsizetype>{0, 2, 3, 4}));
}

void TestHistoryTrendReducer::rejectsInvalidInput()
{
    QVector<history::HistorySample> samples{sample(1, 1.0), sample(0, 2.0)};
    QVector<qsizetype> selected;
    QCOMPARE(history::HistoryTrendReducer::select(samples, 2, &selected),
             history::TrendReductionOutcome::InvalidInput);
    samples[1] = sample(2, std::numeric_limits<double>::quiet_NaN());
    QCOMPARE(history::HistoryTrendReducer::select(samples, 2, &selected),
             history::TrendReductionOutcome::InvalidInput);
    samples[1] = sample(2, 2.0);
    samples[1].point.pointId = QStringLiteral("point-2");
    QCOMPARE(history::HistoryTrendReducer::select(samples, 2, &selected),
             history::TrendReductionOutcome::InvalidInput);
}

void TestHistoryTrendReducer::aggregatesExactIntegersDecimalsAndDiscontinuities()
{
    QVector<history::HistorySample> rows{sample(0,quint64{9007199254740995ULL}),sample(1,quint64{9007199254740993ULL}),
        sample(2,quint64{9007199254740997ULL}),sample(3,quint64{9007199254740994ULL}),
        sample(4,realtime::DecimalValue{101,2}),sample(5,realtime::DecimalValue{1009,3}),sample(6,realtime::DecimalValue{1011,3})};
    rows[3].point.quality.validity=realtime::Validity::Bad;
    QVector<history::HistoryAggregateBucket> buckets;
    QCOMPARE(history::HistoryTrendReducer::aggregate(rows,{0,0},{20,0},10,5,&buckets),history::TrendReductionOutcome::Reduced);
    QCOMPARE(buckets.size(),2);QCOMPARE(buckets[1].count,quint64{0});
    QCOMPARE(buckets[0].segments.size(),3);QCOMPARE(buckets[0].segments[0].count,quint64{3});
    const auto &integers=buckets[0].segments[0].representatives;
    QCOMPARE(std::get<quint64>(integers[1].point.value),quint64{9007199254740993ULL});
    const auto &decimals=buckets[0].segments[2].representatives;QCOMPARE(decimals.size(),3);
    QCOMPARE(std::get<realtime::DecimalValue>(decimals[1].point.value).coefficient,qint64{1009});
}
void TestHistoryTrendReducer::aggregateRejectsExcessiveBoundariesWithoutPartialOutput()
{
    QVector<history::HistorySample> rows;
    for(qint64 i=0;i<1025;++i)rows.append(sample(i,bool(i%2)));
    QVector<history::HistoryAggregateBucket> buckets;
    QCOMPARE(history::HistoryTrendReducer::aggregate(rows,{0,0},{2000,0},2000,10,&buckets),history::TrendReductionOutcome::InsufficientBudget);
    QVERIFY(buckets.isEmpty());
}

void TestHistoryTrendReducer::aggregatePreservesRepresentativesAtMaximumInput()
{
    QVector<history::HistorySample> rows;
    rows.reserve(history::HistoryTrendReducer::MaximumAggregateInputSamples);
    for (qsizetype i = 0; i < history::HistoryTrendReducer::MaximumAggregateInputSamples; ++i)
        rows.append(sample(i, quint64{9007199254740993ULL}));
    rows[100].point.value = quint64{9007199254740992ULL};
    rows[25000].point.value = quint64{9007199254740995ULL};
    QVector<history::HistoryAggregateBucket> buckets;
    QCOMPARE(history::HistoryTrendReducer::aggregate(rows, {0, 0}, {32000, 0}, 32000, 5, &buckets),
             history::TrendReductionOutcome::Reduced);
    QCOMPARE(buckets.size(), 1);
    QCOMPARE(buckets[0].count, quint64{32000});
    QCOMPARE(buckets[0].segments.size(), 1);
    const auto &segment = buckets[0].segments[0];
    QCOMPARE(segment.count, quint64{32000});
    QVERIFY(segment.numeric);
    QCOMPARE(std::get<quint64>(segment.minimum->point.value), quint64{9007199254740992ULL});
    QCOMPARE(std::get<quint64>(segment.maximum->point.value), quint64{9007199254740995ULL});
    QVector<quint64> sequences;
    for (const auto &row : segment.representatives) sequences.append(row.sequence);
    QCOMPARE(sequences, (QVector<quint64>{1, 101, 25001, 32000}));
}

void TestHistoryTrendReducer::aggregateDeduplicatesRepresentativesAndPreservesEmptyBuckets()
{
    const QVector<history::HistorySample> rows{sample(0, true), sample(1, true),
        sample(20, 7.0), sample(21, 7.0), sample(40, 2.0)};
    QVector<history::HistoryAggregateBucket> buckets;
    QCOMPARE(history::HistoryTrendReducer::aggregate(rows, {0, 0}, {50, 0}, 10, 5, &buckets),
             history::TrendReductionOutcome::Reduced);
    QCOMPARE(buckets.size(), 5);
    for (auto index : {1, 3}) {
        QCOMPARE(buckets[index].count, quint64{0});
        QVERIFY(buckets[index].segments.isEmpty());
    }
    const auto &discrete = buckets[0].segments[0];
    QCOMPARE(discrete.count, quint64{2});
    QVERIFY(!discrete.numeric);
    QVERIFY(!discrete.minimum && !discrete.maximum);
    QCOMPARE(discrete.representatives.size(), 2);
    QCOMPARE(discrete.representatives.first().sequence, quint64{1});
    QCOMPARE(discrete.representatives.last().sequence, quint64{2});
    const auto &constant = buckets[2].segments[0];
    QCOMPARE(constant.count, quint64{2});
    QCOMPARE(constant.representatives.size(), 2);
    QCOMPARE(constant.minimum->sequence, quint64{21});
    QCOMPARE(constant.maximum->sequence, quint64{21});
    QCOMPARE(constant.representatives.first().sequence, quint64{21});
    QCOMPARE(constant.representatives.last().sequence, quint64{22});
    QCOMPARE(buckets[4].segments[0].representatives.size(), 1);
    QCOMPARE(buckets[4].segments[0].count, quint64{1});
}

QTEST_GUILESS_MAIN(TestHistoryTrendReducer)
#include "test_history_trend_reducer.moc"
