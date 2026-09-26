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

QTEST_GUILESS_MAIN(TestHistoryTrendReducer)
#include "test_history_trend_reducer.moc"
