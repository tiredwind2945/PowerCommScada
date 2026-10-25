#include "powercommscada/history/HistoryTrendReducer.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace powercommscada;

namespace {
using Reducer = history::HistoryTrendReducer;
using Outcome = history::TrendReductionOutcome;

struct Options {
    QString mode = QStringLiteral("aggregate"), kind = QStringLiteral("float");
    QString boundaryKind = QStringLiteral("quality");
    qsizetype samples = Reducer::MaximumAggregateInputSamples, buckets = 256;
    qsizetype boundaryEvery = 0, maximumOutput = Reducer::MaximumOutputSamples;
    int iterations = 30, warmup = 3;
    quint32 windowSeconds = 86400;
};

Options parse(const QStringList &args)
{
    Options result;
    for (qsizetype i = 1; i < args.size(); i += 2) {
        if (i + 1 == args.size()) throw std::runtime_error("each option requires a value");
        const auto &key = args[i], &value = args[i + 1];
        if (key == "--mode") result.mode = value;
        else if (key == "--kind") result.kind = value;
        else if (key == "--boundary-kind") result.boundaryKind = value;
        else {
            bool ok = false;
            const auto number = value.toLongLong(&ok);
            if (!ok || number < 0) throw std::runtime_error("invalid unsigned option value");
            if (key == "--samples" && number >= 1 && number <= Reducer::MaximumAggregateInputSamples) result.samples = number;
            else if (key == "--buckets" && number >= 1 && number <= Reducer::MaximumAggregateBuckets) result.buckets = number;
            else if (key == "--boundary-every" && number <= Reducer::MaximumAggregateInputSamples) result.boundaryEvery = number;
            else if (key == "--maximum-output" && number >= 1 && number <= Reducer::MaximumOutputSamples) result.maximumOutput = number;
            else if (key == "--iterations" && number >= 1 && number <= 1000) result.iterations = int(number);
            else if (key == "--warmup" && number <= 100) result.warmup = int(number);
            else if (key == "--window-seconds" && number >= 1 && number <= Reducer::MaximumAggregateWindowSeconds) result.windowSeconds = quint32(number);
            else throw std::runtime_error("unknown option or value outside bounds");
        }
    }
    if (result.mode != "aggregate" && result.mode != "select") throw std::runtime_error("mode must be aggregate or select");
    if (result.kind != "float" && result.kind != "uint64") throw std::runtime_error("kind must be float or uint64");
    if (result.boundaryKind != "quality" && result.boundaryKind != "source") throw std::runtime_error("boundary-kind must be quality or source");
    if (result.mode == "select" && result.samples > Reducer::MaximumInputSamples) throw std::runtime_error("select accepts at most 999 samples");
    const auto bucketSeconds = (quint64(result.windowSeconds) + result.buckets - 1) / result.buckets;
    if (result.mode == "aggregate" && bucketSeconds > Reducer::MaximumAggregateBucketSeconds) throw std::runtime_error("requested buckets exceed maximum bucket duration");
    return result;
}

QVector<history::HistorySample> load(const Options &o)
{
    QVector<history::HistorySample> result;
    result.reserve(o.samples);
    for (qsizetype i = 0; i < o.samples; ++i) {
        history::HistorySample row;
        row.identity = {QStringLiteral("project"), QStringLiteral("node"), QStringLiteral("instance"), QStringLiteral("revision"), QStringLiteral("stream")};
        row.sequence = quint64(i + 1);
        row.sessionEpoch = 1;
        row.point.pointId = QStringLiteral("point");
        row.point.bindingId = QStringLiteral("binding");
        row.point.channelId = QStringLiteral("channel");
        row.point.quality.validity = realtime::Validity::Good;
        row.point.quality.freshness = realtime::Freshness::Fresh;
        const auto run = o.boundaryEvery ? i / o.boundaryEvery : 0;
        if (o.boundaryKind == "source") row.point.sourceGeneration = quint64(run + 1);
        else if (run % 2) row.point.quality.validity = realtime::Validity::Suspect;
        if (o.kind == "uint64") row.point.value = quint64(9007199254740993ULL) + quint64((i * 37) % 101);
        else row.point.value = double((i * 37) % 101) - 50.0;
        const quint64 scaledSeconds = quint64(i) * quint64(o.windowSeconds);
        row.point.receivedTime = {qint64(scaledSeconds / quint64(o.samples)),
            quint32((scaledSeconds % quint64(o.samples)) * 1000000000ULL / quint64(o.samples))};
        result.append(std::move(row));
    }
    return result;
}

bool less(const history::HistorySample &a, const history::HistorySample &b, const Options &o)
{
    return o.kind == "uint64" ? std::get<quint64>(a.point.value) < std::get<quint64>(b.point.value)
                              : std::get<double>(a.point.value) < std::get<double>(b.point.value);
}

void require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

bool equal(const history::HistorySample &a, const history::HistorySample &b, const Options &o)
{
    return a.sequence == b.sequence && !less(a, b, o) && !less(b, a, o)
        && a.point.quality.validity == b.point.quality.validity
        && a.point.sourceGeneration == b.point.sourceGeneration;
}

struct ExpectedSegment { qsizetype first, last, minimum, maximum; quint64 count; };
using ExpectedBuckets = QVector<QVector<ExpectedSegment>>;

ExpectedBuckets expectedAggregate(const QVector<history::HistorySample> &rows, const Options &o, quint32 bucketSeconds)
{
    ExpectedBuckets expected((o.windowSeconds + quint64(bucketSeconds) - 1) / bucketSeconds);
    for (qsizetype i = 0; i < rows.size(); ++i) {
        auto &segments = expected[rows[i].point.receivedTime.seconds / bucketSeconds];
        if (segments.isEmpty() || (o.boundaryEvery && i % o.boundaryEvery == 0)) segments.append({i, i, i, i, 0});
        auto &segment = segments.last();
        segment.last = i;
        ++segment.count;
        if (less(rows[i], rows[segment.minimum], o)) segment.minimum = i;
        if (less(rows[segment.maximum], rows[i], o)) segment.maximum = i;
    }
    return expected;
}

QVector<qsizetype> mandatorySelect(const QVector<history::HistorySample> &rows, const Options &o)
{
    QVector<qsizetype> mandatory{0, rows.size() - 1};
    if (o.kind == "uint64") {
        // All adjacent exact integers differ in this fixture; each transition is mandatory.
        for (qsizetype i = 0; i < rows.size(); ++i) mandatory.append(i);
    } else {
        const qsizetype span = o.boundaryEvery ? o.boundaryEvery : rows.size();
        for (qsizetype begin = 0; begin < rows.size(); begin += span) {
            const auto end = std::min(begin + span, rows.size());
            qsizetype minimum = begin, maximum = begin;
            for (auto i = begin + 1; i < end; ++i) {
                if (less(rows[i], rows[minimum], o)) minimum = i;
                if (less(rows[maximum], rows[i], o)) maximum = i;
            }
            mandatory.append(begin); mandatory.append(end - 1);
            mandatory.append(minimum); mandatory.append(maximum);
        }
    }
    std::sort(mandatory.begin(), mandatory.end());
    mandatory.erase(std::unique(mandatory.begin(), mandatory.end()), mandatory.end());
    return mandatory;
}

QJsonObject distribution(QVector<qint64> times)
{
    std::sort(times.begin(), times.end());
    const auto percentile = [&](double p) { return double(times[qsizetype(std::ceil(p * times.size())) - 1]) / 1e6; };
    return {{"p50", percentile(.50)}, {"p95", percentile(.95)}, {"p99", percentile(.99)}};
}

QString outcomeName(Outcome outcome)
{
    return outcome == Outcome::Reduced ? QStringLiteral("reduced") : outcome == Outcome::InsufficientBudget ? QStringLiteral("insufficient_budget") : QStringLiteral("invalid_input");
}
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    try {
        const Options options = parse(application.arguments());
        const quint32 bucketSeconds = (quint64(options.windowSeconds) + options.buckets - 1) / options.buckets;
        QVector<qint64> loadTimes, reduceTimes;
        QCryptographicHash digest(QCryptographicHash::Sha256);
        Outcome lastOutcome = Outcome::InvalidInput;
        qsizetype outputItems = 0, outputSegments = 0;
        for (int iteration = -options.warmup; iteration < options.iterations; ++iteration) {
            QElapsedTimer timer; timer.start();
            const auto rows = load(options);
            const qint64 loadNs = timer.nsecsElapsed();
            const auto expected = options.mode == "aggregate" ? expectedAggregate(rows, options, bucketSeconds) : ExpectedBuckets{};
            const auto mandatory = options.mode == "select" ? mandatorySelect(rows, options) : QVector<qsizetype>{};
            qsizetype expectedSegments = 0;
            for (const auto &bucket : expected) expectedSegments += bucket.size();
            const bool refuse = options.mode == "aggregate" ? expectedSegments > Reducer::MaximumAggregateSegments : mandatory.size() > options.maximumOutput;
            QVector<history::HistoryAggregateBucket> buckets;
            QVector<qsizetype> indices;
            timer.restart();
            lastOutcome = options.mode == "aggregate"
                ? Reducer::aggregate(rows, {0, 0}, {options.windowSeconds, 0}, bucketSeconds, Reducer::MaximumAggregateWindowSeconds, &buckets)
                : Reducer::select(rows, options.maximumOutput, &indices);
            const qint64 reduceNs = timer.nsecsElapsed();
            require(lastOutcome == (refuse ? Outcome::InsufficientBudget : Outcome::Reduced), "unexpected reducer outcome");
            outputItems = 0; outputSegments = 0;
            if (refuse) require(buckets.isEmpty() && indices.isEmpty(), "budget rejection exposed partial output");
            else if (options.mode == "aggregate") {
                require(buckets.size() == expected.size(), "bucket count mismatch");
                quint64 count = 0;
                for (qsizetype i = 0; i < buckets.size(); ++i) {
                    const auto &actual = buckets[i];
                    require(actual.segments.size() == expected[i].size(), "segment boundary mismatch");
                    quint64 bucketCount = 0;
                    for (qsizetype j = 0; j < actual.segments.size(); ++j) {
                        const auto &segment = actual.segments[j]; const auto &gold = expected[i][j];
                        require(segment.numeric && segment.count == gold.count, "segment count or numeric semantics mismatch");
                        require(segment.minimum && segment.maximum && equal(*segment.minimum, rows[gold.minimum], options) && equal(*segment.maximum, rows[gold.maximum], options), "exact extrema mismatch");
                        QVector<qsizetype> representatives{gold.first, gold.last, gold.minimum, gold.maximum};
                        std::sort(representatives.begin(), representatives.end());
                        representatives.erase(std::unique(representatives.begin(), representatives.end()), representatives.end());
                        require(segment.representatives.size() == representatives.size(), "representative count mismatch");
                        for (qsizetype k = 0; k < representatives.size(); ++k) require(equal(segment.representatives[k], rows[representatives[k]], options), "first/extrema/last order mismatch");
                        outputItems += segment.representatives.size(); ++outputSegments;
                        bucketCount += segment.count;
                    }
                    require(actual.count == bucketCount, "bucket total mismatch"); count += bucketCount;
                }
                require(count == quint64(options.samples), "input count not conserved");
            } else {
                require(indices.size() <= options.maximumOutput && indices.first() == 0 && indices.last() == rows.size() - 1, "selection endpoints or budget mismatch");
                for (qsizetype i = 1; i < indices.size(); ++i) require(indices[i] > indices[i - 1] && indices[i] < rows.size(), "unordered selection");
                for (auto index : mandatory) require(std::binary_search(indices.begin(), indices.end(), index), "mandatory boundary or extrema missing");
                outputItems = indices.size();
            }
            if (iteration >= 0) { loadTimes.append(loadNs); reduceTimes.append(reduceNs); }
            if (iteration == 0) {
                for (const auto &bucket : buckets) for (const auto &segment : bucket.segments) {
                    digest.addData(QByteArray::number(segment.count)); digest.addData(":");
                    for (const auto &row : segment.representatives) { digest.addData(QByteArray::number(row.sequence)); digest.addData(","); }
                    digest.addData(";");
                }
                for (auto index : indices) { digest.addData(QByteArray::number(index)); digest.addData(","); }
            }
        }
        const QJsonObject output{{"schemaVersion", 1}, {"benchmark", "history_trend"}, {"mode", options.mode}, {"kind", options.kind},
            {"samples", options.samples}, {"requestedBuckets", options.buckets}, {"bucketSeconds", qint64(bucketSeconds)}, {"windowSeconds", qint64(options.windowSeconds)},
            {"boundaryEvery", options.boundaryEvery}, {"boundaryKind", options.boundaryKind}, {"maximumOutput", options.maximumOutput},
            {"iterations", options.iterations}, {"warmup", options.warmup}, {"outcome", outcomeName(lastOutcome)}, {"outputItems", outputItems}, {"outputSegments", outputSegments},
            {"validated", true}, {"complete", true}, {"semanticChecksPassed", true},
            {"reductionSucceeded", lastOutcome == Outcome::Reduced},
            {"expectedOutcome", outcomeName(lastOutcome)}, {"outputSha256", QString::fromLatin1(digest.result().toHex())},
            {"loadMs", distribution(loadTimes)}, {"reductionMs", distribution(reduceTimes)}};
        QTextStream(stdout) << QJsonDocument(output).toJson(QJsonDocument::Compact) << '\n';
        return 0;
    } catch (const std::exception &error) {
        QTextStream(stderr) << error.what() << '\n';
        return 2;
    }
}
