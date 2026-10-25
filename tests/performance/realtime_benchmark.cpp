#include "powercommscada/realtime/PointPartitionStore.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSysInfo>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <memory>
#include <vector>

#ifdef Q_OS_UNIX
#include <sys/resource.h>
#include <unistd.h>
#endif

using namespace powercommscada::realtime;

namespace {
struct Options
{
    int partitions = 4;
    int pointsPerPartition = 4096;
    int updatesPerBatch = 128;
    int batches = 1000;
    int warmupBatches = 100;
    int retainedSnapshots = 0;
    QString label = QStringLiteral("realtime");
};

QJsonObject parameters(const Options &options)
{
    return {{"partitions", options.partitions},
            {"pointsPerPartition", options.pointsPerPartition},
            {"totalPoints", qint64(options.partitions) * options.pointsPerPartition},
            {"updatesPerBatch", options.updatesPerBatch},
            {"batches", options.batches},
            {"warmupBatches", options.warmupBatches},
            {"retainedSnapshotsPerPartition", options.retainedSnapshots},
            {"valueKind", "int64"},
            {"sourceBindingsPerPartition", options.pointsPerPartition},
            {"channelsPerPartition", std::min(options.pointsPerPartition, 8)},
            {"sourceGeneration", 1},
            {"label", options.label}};
}

int output(QJsonObject result, int exitCode)
{
    const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Compact);
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    std::fputc('\n', stdout);
    return exitCode;
}

bool parseOptions(const QStringList &arguments, Options *options, QString *error)
{
    for (int index = 1; index < arguments.size(); index += 2) {
        const auto &key = arguments.at(index);
        if (index + 1 == arguments.size()) {
            *error = QStringLiteral("Missing value for %1").arg(key);
            return false;
        }
        const auto &value = arguments.at(index + 1);
        if (key == QStringLiteral("--label")) {
            if (value.isEmpty() || value.size() > 128) {
                *error = QStringLiteral("label must contain 1..128 characters");
                return false;
            }
            options->label = value;
            continue;
        }
        bool parsed = false;
        const int number = value.toInt(&parsed);
        int *target = nullptr;
        int minimum = 1;
        int maximum = 0;
        if (key == QStringLiteral("--partitions")) {
            target = &options->partitions;
            maximum = 256;
        } else if (key == QStringLiteral("--points-per-partition")) {
            target = &options->pointsPerPartition;
            maximum = int(PointPartitionStore::MaximumPoints);
        } else if (key == QStringLiteral("--updates-per-batch")) {
            target = &options->updatesPerBatch;
            maximum = 1024;
        } else if (key == QStringLiteral("--batches")) {
            target = &options->batches;
            maximum = 1000000;
        } else if (key == QStringLiteral("--warmup-batches")) {
            target = &options->warmupBatches;
            minimum = 0;
            maximum = 10000;
        } else if (key == QStringLiteral("--retained-snapshots")) {
            target = &options->retainedSnapshots;
            minimum = 0;
            maximum = 16;
        }
        if (!target || !parsed || number < minimum || number > maximum) {
            *error = QStringLiteral("Invalid option/range: %1 %2").arg(key, value);
            return false;
        }
        *target = number;
    }
    const qint64 points = qint64(options->partitions) * options->pointsPerPartition;
    const qint64 batches = qint64(options->batches) + options->warmupBatches;
    if (points * (options->retainedSnapshots + 1) > 4194304
        || batches * options->updatesPerBatch > 100000000) {
        *error = QStringLiteral("Budget exceeded: <=4194304 retained point versions and <=100000000 updates");
        return false;
    }
    return true;
}

qint64 residentBytes()
{
#ifdef Q_OS_LINUX
    QFile file(QStringLiteral("/proc/self/statm"));
    if (file.open(QIODevice::ReadOnly)) {
        const auto columns = file.readAll().simplified().split(' ');
        bool valid = false;
        const auto pages = columns.value(1).toLongLong(&valid);
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (valid && pageSize > 0) return pages * pageSize;
    }
#endif
    return -1;
}

qint64 peakResidentBytes()
{
#ifdef Q_OS_UNIX
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
#ifdef Q_OS_MACOS
        return usage.ru_maxrss;
#else
        return qint64(usage.ru_maxrss) * 1024;
#endif
    }
#endif
    return -1;
}

QJsonObject distribution(std::vector<qint64> samples)
{
    std::sort(samples.begin(), samples.end());
    const auto percentile = [&](double fraction) {
        if (samples.empty()) return 0.0;
        const auto index = size_t(std::ceil(fraction * double(samples.size()))) - 1;
        return double(samples.at(index)) / 1000.0;
    };
    return {{"samples", qint64(samples.size())},
            {"p50Microseconds", percentile(0.50)},
            {"p95Microseconds", percentile(0.95)},
            {"p99Microseconds", percentile(0.99)},
            {"maximumMicroseconds", samples.empty() ? 0.0 : double(samples.back()) / 1000.0}};
}

struct RetainedView
{
    std::shared_ptr<const PointPartitionSnapshot> snapshot;
    QString pointId;
    qint64 value = 0;
    quint64 nextSequence = 0;
};

struct Partition
{
    std::unique_ptr<PointPartitionStore> store = std::make_unique<PointPartitionStore>();
    std::vector<qint64> expectedValues;
    std::deque<RetainedView> retained;
    quint64 nextSequence = 1;
    int nextPoint = 0;
};

PointPartitionSnapshot makeSnapshot(int partitionIndex, const Options &options)
{
    PointPartitionSnapshot result;
    result.identity = {QStringLiteral("benchmark-project"),
                       QStringLiteral("node-%1").arg(partitionIndex),
                       QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                       QStringLiteral("stream-%1").arg(partitionIndex)};
    result.snapshotId = QStringLiteral("snapshot-1");
    result.sessionEpoch = 1;
    result.nextSequence = 1;
    result.points.reserve(options.pointsPerPartition);
    result.sourceGenerations.reserve(options.pointsPerPartition);
    for (int index = 0; index < options.pointsPerPartition; ++index) {
        PointState point;
        point.pointId = QStringLiteral("point-%1-%2").arg(partitionIndex).arg(index);
        point.bindingId = QStringLiteral("binding-%1-%2").arg(partitionIndex).arg(index);
        point.channelId = QStringLiteral("channel-%1").arg(index % 8);
        point.sourceGeneration = 1;
        point.value = qint64{0};
        point.quality = {Validity::Good, Freshness::Fresh, false, false,
                         RawQuality{QStringLiteral("IEC104"), 0}};
        point.sourceTime = SourceInstant{{1700000000, 0}, TimePrecision::Millisecond, true};
        point.receivedTime = {1700000001, 0};
        result.sourceGenerations.insert(point.bindingId, 1);
        const auto pointId = point.pointId;
        result.points.insert(pointId, std::move(point));
    }
    return result;
}

QJsonObject toolchain()
{
#ifdef __clang__
    const QString compiler = QStringLiteral("Clang ") + QStringLiteral(__clang_version__);
#elif defined(__GNUC__)
    const QString compiler = QStringLiteral("GCC ") + QStringLiteral(__VERSION__);
#elif defined(_MSC_VER)
    const QString compiler = QStringLiteral("MSVC %1").arg(_MSC_VER);
#else
    const QString compiler = QStringLiteral("unknown");
#endif
#ifdef NDEBUG
    constexpr bool assertionsDisabled = true;
#else
    constexpr bool assertionsDisabled = false;
#endif
#ifdef __OPTIMIZE__
    constexpr bool compilerOptimized = true;
#else
    constexpr bool compilerOptimized = false;
#endif
    return {{"compiler", compiler}, {"cxxStandard", qint64(__cplusplus)},
            {"qtCompileVersion", QStringLiteral(QT_VERSION_STR)},
            {"qtRuntimeVersion", QString::fromLatin1(qVersion())},
            {"qtHashSeed", qEnvironmentVariable("QT_HASH_SEED", QStringLiteral("random"))},
            {"architecture", QSysInfo::currentCpuArchitecture()},
            {"operatingSystem", QSysInfo::prettyProductName()},
            {"assertionsDisabled", assertionsDisabled},
            {"compilerOptimized", compilerOptimized}};
}

bool verify(const std::vector<Partition> &partitions, const Options &options,
            QString *error, qint64 *retainedChecked, qint64 *uniquePointIds)
{
    for (int index = 0; index < options.partitions; ++index) {
        const auto &partition = partitions.at(size_t(index));
        const auto current = partition.store->readSnapshot();
        if (!current || current->availability != PartitionAvailability::Current
            || current->points.size() != options.pointsPerPartition
            || current->sourceGenerations.size() != options.pointsPerPartition
            || current->identity.projectId != QStringLiteral("benchmark-project")
            || current->identity.nodeId != QStringLiteral("node-%1").arg(index)
            || current->nextSequence != partition.nextSequence || current->sessionEpoch != 1) {
            *error = QStringLiteral("Current partition identity/count/cursor validation failed");
            return false;
        }
        for (int pointIndex = 0; pointIndex < options.pointsPerPartition; ++pointIndex) {
            const auto pointId = QStringLiteral("point-%1-%2").arg(index).arg(pointIndex);
            const auto point = current->points.constFind(pointId);
            const auto expected = partition.expectedValues.at(size_t(pointIndex));
            const qint64 seconds = expected == 0 ? 1700000000
                : 1700000000 + (expected - 1) / options.updatesPerBatch;
            if (point == current->points.cend() || !std::holds_alternative<qint64>(point->value)
                || std::get<qint64>(point->value) != expected
                || point->pointId != pointId || point->sourceGeneration != 1
                || current->sourceGenerations.value(point->bindingId) != 1
                || point->bindingId != QStringLiteral("binding-%1-%2").arg(index).arg(pointIndex)
                || point->channelId != QStringLiteral("channel-%1").arg(pointIndex % 8)
                || point->quality.validity != Validity::Good
                || point->quality.freshness != Freshness::Fresh || point->quality.test
                || point->quality.substituted || !point->quality.raw
                || point->quality.raw->protocol != QStringLiteral("IEC104")
                || point->quality.raw->bits != 0 || !point->sourceTime
                || point->sourceTime->instant.seconds != seconds
                || point->sourceTime->instant.nanos != 0 || !point->sourceTime->trusted
                || point->sourceTime->precision != TimePrecision::Millisecond
                || point->receivedTime.seconds != seconds + 1 || point->receivedTime.nanos != 0) {
                *error = QStringLiteral("Current point value/quality/time validation failed");
                return false;
            }
            // Every actual ID must equal the injective partition/index name.
            // Together with the exact per-partition size, this proves global
            // uniqueness in this one project without a second million-ID index.
            ++*uniquePointIds;
        }
        for (const auto &old : partition.retained) {
            const auto probe = old.snapshot->points.constFind(old.pointId);
            if (old.snapshot->nextSequence != old.nextSequence
                || old.snapshot->availability != PartitionAvailability::Current
                || old.snapshot->points.size() != options.pointsPerPartition
                || probe == old.snapshot->points.cend()
                || !std::holds_alternative<qint64>(probe->value)
                || std::get<qint64>(probe->value) != old.value) {
                *error = QStringLiteral("Retained immutable snapshot validation failed");
                return false;
            }
            ++*retainedChecked;
        }
    }
    if (*uniquePointIds != qint64(options.partitions) * options.pointsPerPartition) {
        *error = QStringLiteral("Unique logical point count does not match totalPoints");
        return false;
    }
    return true;
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    Options options;
    QString error;
    if (application.arguments() == QStringList{application.arguments().front(), QStringLiteral("--help")}) {
        return output({{"schemaVersion", 1},
                       {"usage", "--partitions 1..256 --points-per-partition 1..4096 --updates-per-batch 1..1024 --batches 1..1000000 --warmup-batches 0..10000 --retained-snapshots 0..16 --label text"},
                       {"defaults", parameters(options)},
                       {"budgets", "<=4194304 retained point versions; <=100000000 total updates"}}, 0);
    }
    if (!parseOptions(application.arguments(), &options, &error))
        return output({{"schemaVersion", 1}, {"validated", false}, {"complete", false}, {"error", error}}, 2);

    QJsonObject result{{"schemaVersion", 1}, {"component", "PointPartitionStore"},
                       {"parameters", parameters(options)}, {"toolchain", toolchain()},
                       {"validated", false}, {"complete", false},
                       {"scope", "Component benchmark only; one sequential writer updates in-process stores round-robin, no Forward/TLS/SQL/Web path. Retained readers are held immutable snapshots, not concurrent threads."}};
    const auto fail = [&] { result.insert("error", error); return output(result, 1); };
    const qint64 beforeLoadRss = residentBytes();
    QElapsedTimer loadTimer;
    loadTimer.start();
    std::vector<Partition> partitions(size_t(options.partitions));
    std::vector<qint64> loadSamples;
    qint64 buildNanos = 0;
    qint64 installNanos = 0;
    for (int index = 0; index < options.partitions; ++index) {
        auto &partition = partitions.at(size_t(index));
        partition.expectedValues.resize(size_t(options.pointsPerPartition), 0);
        QElapsedTimer timer;
        timer.start();
        auto snapshot = makeSnapshot(index, options);
        const auto build = timer.nsecsElapsed();
        buildNanos += build;
        timer.restart();
        if (!partition.store->installSnapshot(std::move(snapshot), &error)) return fail();
        const auto install = timer.nsecsElapsed();
        installNanos += install;
        loadSamples.push_back(build + install);
    }
    const auto loadNanos = loadTimer.nsecsElapsed();
    const auto afterLoadRss = residentBytes();
    std::vector<qint64> updateSamples;
    updateSamples.reserve(size_t(options.batches));
    qint64 applyNanos = 0;
    QElapsedTimer phaseTimer;
    const int totalBatches = options.warmupBatches + options.batches;
    for (int batchIndex = 0; batchIndex < totalBatches; ++batchIndex) {
        if (batchIndex == options.warmupBatches) phaseTimer.start();
        const int partitionIndex = batchIndex % options.partitions;
        auto &partition = partitions.at(size_t(partitionIndex));
        PointPartitionBatch batch;
        batch.updates.reserve(options.updatesPerBatch);
        {
            auto current = partition.store->readSnapshot();
            batch.identity = current->identity;
            batch.sessionEpoch = current->sessionEpoch;
            if (options.retainedSnapshots > 0) {
                const auto pointId = QStringLiteral("point-%1-%2").arg(partitionIndex).arg(partition.nextPoint);
                partition.retained.push_back({current, pointId,
                    partition.expectedValues.at(size_t(partition.nextPoint)), current->nextSequence});
                while (partition.retained.size() > size_t(options.retainedSnapshots))
                    partition.retained.pop_front();
            }
            for (int updateIndex = 0; updateIndex < options.updatesPerBatch; ++updateIndex) {
                const int pointIndex = partition.nextPoint;
                const auto pointId = QStringLiteral("point-%1-%2").arg(partitionIndex).arg(pointIndex);
                auto point = current->points.value(pointId);
                const qint64 value = qint64(batchIndex) * options.updatesPerBatch + updateIndex + 1;
                point.value = value;
                point.sourceTime->instant.seconds = 1700000000 + batchIndex;
                point.receivedTime.seconds = 1700000001 + batchIndex;
                batch.updates.push_back({partition.nextSequence++, std::move(point)});
                partition.expectedValues.at(size_t(pointIndex)) = value;
                partition.nextPoint = (pointIndex + 1) % options.pointsPerPartition;
            }
        }
        QElapsedTimer timer;
        timer.start();
        if (!partition.store->applyUpdates(std::move(batch), &error)) return fail();
        const auto nanos = timer.nsecsElapsed();
        if (batchIndex >= options.warmupBatches) {
            applyNanos += nanos;
            updateSamples.push_back(nanos);
        }
    }
    const auto phaseNanos = phaseTimer.nsecsElapsed();
    const auto afterUpdateRss = residentBytes();
    const auto peakRss = peakResidentBytes();
    qint64 retainedChecked = 0;
    qint64 uniquePointIds = 0;
    QElapsedTimer validationTimer;
    validationTimer.start();
    if (!verify(partitions, options, &error, &retainedChecked, &uniquePointIds)) return fail();
    const auto validationNanos = validationTimer.nsecsElapsed();
    const qint64 updates = qint64(options.batches) * options.updatesPerBatch;
    result.insert("load", QJsonObject{{"wallMilliseconds", double(loadNanos) / 1000000.0},
        {"snapshotBuildMilliseconds", double(buildNanos) / 1000000.0},
        {"installMilliseconds", double(installNanos) / 1000000.0},
        {"partitionLatency", distribution(std::move(loadSamples))}});
    result.insert("updates", QJsonObject{{"batches", options.batches}, {"updates", updates},
        {"wallMilliseconds", double(phaseNanos) / 1000000.0},
        {"applyMilliseconds", double(applyNanos) / 1000000.0},
        {"updatesPerSecond", phaseNanos > 0 ? double(updates) * 1e9 / double(phaseNanos) : 0.0},
        {"applyUpdatesPerSecond", applyNanos > 0 ? double(updates) * 1e9 / double(applyNanos) : 0.0},
        {"batchApplyLatency", distribution(std::move(updateSamples))},
        {"timingScope", "Wall throughput includes batch preparation and retained-view bookkeeping; apply latency excludes those. Warmup and final validation are excluded from both."}});
    result.insert("memory", QJsonObject{{"rssBeforeLoadBytes", beforeLoadRss},
        {"rssAfterLoadBytes", afterLoadRss}, {"rssAfterUpdatesBytes", afterUpdateRss},
        {"peakRssBytes", peakRss},
        {"scope", "Process RSS includes benchmark expected-value arrays, allocator and Qt overhead; not exact per-point storage cost. -1 means unavailable."}});
    result.insert("validation", QJsonObject{{"pointsChecked", qint64(options.partitions) * options.pointsPerPartition},
        {"uniquePointIds", uniquePointIds},
        {"uniquePointIdsEqualTotalPoints", uniquePointIds == qint64(options.partitions) * options.pointsPerPartition},
        {"uniquenessProof", "Every actual pointId matches point-{partitionIndex}-{pointIndex} in the same project; all partition/point pairs are checked exactly once with exact partition sizes."},
        {"retainedSnapshotsChecked", retainedChecked},
        {"milliseconds", double(validationNanos) / 1000000.0}});
    result.insert("validated", true);
    result.insert("complete", true);
    return output(result, 0);
}
