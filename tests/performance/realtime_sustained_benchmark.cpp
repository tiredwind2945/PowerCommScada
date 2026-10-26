#include "powercommscada/realtime/PointPartitionStore.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef Q_OS_UNIX
#include <sys/resource.h>
#include <unistd.h>
#endif

using namespace powercommscada::realtime;
using Clock = std::chrono::steady_clock;
using Nanoseconds = std::chrono::nanoseconds;

namespace {
struct Options {
    int partitions = 4, points = 4000, batch = 256, writers = 1, readers = 1;
    qint64 durationMs = 1000, rate = 100000, peakRate = 0, peakStartMs = 0, peakDurationMs = 0;
    int backlog = 64, drainMs = 1000, latencyBudgetMs = 20;
    QString label = QStringLiteral("sustained");
};

void require(bool condition, const char *reason) { if (!condition) throw std::runtime_error(reason); }

Options parse(const QStringList &args)
{
    Options o;
    for (qsizetype i = 1; i < args.size(); i += 2) {
        require(i + 1 < args.size(), "each option needs a value");
        const auto &key = args[i], &value = args[i + 1];
        if (key == "--label") { require(!value.isEmpty() && value.size() <= 128, "invalid label"); o.label = value; continue; }
        bool ok = false; const qint64 n = value.toLongLong(&ok);
        require(ok && n >= 0, "invalid nonnegative option value");
        if (key == "--partitions" && n >= 1 && n <= 256) o.partitions = int(n);
        else if (key == "--points-per-partition" && n >= 1 && n <= PointPartitionStore::MaximumPoints) o.points = int(n);
        else if (key == "--updates-per-batch" && n >= 1 && n <= 1024) o.batch = int(n);
        else if (key == "--writers" && n >= 1 && n <= 8) o.writers = int(n);
        else if (key == "--readers" && n >= 1 && n <= 4) o.readers = int(n);
        else if (key == "--duration-ms" && n >= 200 && n <= 3600000) o.durationMs = n;
        else if (key == "--rate" && n >= 1 && n <= 4000000) o.rate = n;
        else if (key == "--peak-rate" && n <= 4000000) o.peakRate = n;
        else if (key == "--peak-start-ms" && n <= 3600000) o.peakStartMs = n;
        else if (key == "--peak-duration-ms" && n <= 3600000) o.peakDurationMs = n;
        else if (key == "--backlog-batches" && n >= 1 && n <= 8192) o.backlog = int(n);
        else if (key == "--drain-ms" && n <= 600000) o.drainMs = int(n);
        else if (key == "--latency-budget-ms" && n >= 1 && n <= 60000) o.latencyBudgetMs = int(n);
        else throw std::runtime_error("unknown option or value outside bounds");
    }
    require(o.writers <= o.partitions, "writers must not exceed partitions");
    require((o.peakRate == 0 && o.peakDurationMs == 0)
        || (o.peakRate > 0 && o.peakDurationMs > 0 && o.peakStartMs + o.peakDurationMs <= o.durationMs), "invalid peak interval");
    const quint64 offered = (quint64(o.rate) * quint64(o.durationMs - o.peakDurationMs)
        + quint64(o.peakRate) * quint64(o.peakDurationMs)) / 1000;
    require(offered >= 1 && offered <= 100000000, "planned point updates must be in 1..100000000");
    return o;
}

struct Plan {
    const Options &o;
    qint64 durationNs, peakStartNs, peakEndNs;
    quint64 total, batches;
    explicit Plan(const Options &options) : o(options), durationNs(o.durationMs * 1000000),
        peakStartNs(o.peakStartMs * 1000000), peakEndNs((o.peakStartMs + o.peakDurationMs) * 1000000)
    { total = updatesAt(durationNs); batches = (total + o.batch - 1) / o.batch; }
    quint64 updatesAt(qint64 elapsed) const {
        elapsed = std::clamp(elapsed, qint64(0), durationNs);
        const qint64 peak = o.peakRate ? std::max(qint64(0), std::min(elapsed, peakEndNs) - peakStartNs) : 0;
        return (quint64(elapsed - peak) * quint64(o.rate) + quint64(peak) * quint64(o.peakRate)) / 1000000000ULL;
    }
    quint64 batchesAt(qint64 elapsed) const { return elapsed >= durationNs ? batches : updatesAt(elapsed) / quint64(o.batch); }
    quint64 batchSize(quint64 ordinal) const { return std::min(quint64(o.batch), total - ordinal * quint64(o.batch)); }
    qint64 updateDueNs(quint64 token) const {
        quint64 wanted = token * 1000000000ULL;
        qint64 start = 0;
        const auto consume = [&](qint64 end, qint64 rate, quint64 &remaining, qint64 &begin) -> qint64 {
            const auto volume = quint64(end - begin) * quint64(rate);
            if (remaining <= volume) return begin + qint64((remaining + quint64(rate) - 1) / quint64(rate));
            remaining -= volume; begin = end; return -1;
        };
        if (o.peakRate) {
            auto time = consume(peakStartNs, o.rate, wanted, start); if (time >= 0) return time;
            time = consume(peakEndNs, o.peakRate, wanted, start); if (time >= 0) return time;
        }
        return consume(durationNs, o.rate, wanted, start);
    }
    qint64 dueNs(quint64 ordinal) const {
        if (ordinal + 1 == batches && total % quint64(o.batch)) return durationNs;
        return updateDueNs((ordinal + 1) * quint64(o.batch));
    }
    quint64 localCount(quint64 global, int writer) const { return global <= quint64(writer) ? 0 : (global - 1 - quint64(writer)) / quint64(o.writers) + 1; }
    quint64 localUpdates(quint64 first, quint64 count, int writer) const {
        quint64 result = count * quint64(o.batch);
        if (count && total % quint64(o.batch) && (batches - 1) % quint64(o.writers) == quint64(writer)) {
            const quint64 last = (batches - 1) / quint64(o.writers);
            if (last >= first && last - first < count) result -= quint64(o.batch) - total % quint64(o.batch);
        }
        return result;
    }
};

// Fixed-size logarithmic histogram, 32 sub-buckets per power of two.
// Quantiles report each selected bucket's upper bound, never a lower estimate.
struct Histogram {
    std::array<quint64, 2080> bins{};
    quint64 samples = 0, maximumNs = 0;
    void add(quint64 ns, quint64 weight = 1) {
        unsigned exponent = 0;
        for (auto n = ns; n > 1; n >>= 1) ++exponent;
        const quint64 base = quint64(1) << exponent;
        const size_t index = ns < 32 ? size_t(ns) : size_t(32 + exponent * 32 + (ns - base) * 32 / base);
        bins[index] += weight; samples += weight; maximumNs = std::max(maximumNs, ns);
    }
    void merge(const Histogram &other) { for (size_t i = 0; i < bins.size(); ++i) bins[i] += other.bins[i]; samples += other.samples; maximumNs = std::max(maximumNs, other.maximumNs); }
    double percentile(double p) const {
        if (!samples) return 0;
        quint64 count = 0, rank = quint64(std::ceil(p * double(samples)));
        for (size_t i = 0; i < bins.size(); ++i) {
            count += bins[i]; if (count < rank) continue;
            if (i < 32) return double(i) / 1000;
            const auto exponent = unsigned((i - 32) / 32), sub = unsigned((i - 32) % 32);
            const quint64 base = quint64(1) << exponent;
            return double(base + (quint64(sub + 1) * base + 31) / 32) / 1000;
        }
        return double(maximumNs) / 1000;
    }
    QJsonObject json() const { return {{"samples", qint64(samples)}, {"p50Microseconds", percentile(.5)}, {"p95Microseconds", percentile(.95)}, {"p99Microseconds", percentile(.99)}, {"maximumMicroseconds", double(maximumNs) / 1000}}; }
};

UtcInstant instant(qint64 ns) { return {1700000000 + ns / 1000000000, quint32(ns % 1000000000)}; }
bool sameInstant(UtcInstant a, UtcInstant b) { return a.seconds == b.seconds && a.nanos == b.nanos; }
QString pointId(int partition, int point) { return QStringLiteral("point-%1-%2").arg(partition).arg(point); }
QString bindingId(int partition, int point) { return QStringLiteral("binding-%1-%2").arg(partition).arg(point); }
TypedValue valueFor(int point, quint64 token) {
    switch (point % 4) {
    case 0: return bool(token % 2);
    case 1: return double(token) + .25;
    case 2: return -qint64(token);
    default: return quint64(9007199254740993ULL) + token;
    }
}
bool sameValue(const TypedValue &a, const TypedValue &b) {
    if (a.index() != b.index()) return false;
    switch (a.index()) {
    case 0: return std::get<bool>(a) == std::get<bool>(b);
    case 2: return std::get<qint64>(a) == std::get<qint64>(b);
    case 3: return std::get<quint64>(a) == std::get<quint64>(b);
    case 4: return std::get<double>(a) == std::get<double>(b);
    default: return false;
    }
}
bool sameState(const PointState &a, const PointState &b) {
    return a.pointId == b.pointId && a.bindingId == b.bindingId && a.channelId == b.channelId
        && a.sourceGeneration == b.sourceGeneration && sameValue(a.value, b.value)
        && a.quality.validity == b.quality.validity && a.quality.freshness == b.quality.freshness
        && a.quality.test == b.quality.test && a.quality.substituted == b.quality.substituted
        && a.quality.raw.has_value() == b.quality.raw.has_value()
        && (!a.quality.raw || (a.quality.raw->protocol == b.quality.raw->protocol && a.quality.raw->bits == b.quality.raw->bits))
        && sameInstant(a.receivedTime, b.receivedTime) && a.sourceTime.has_value() == b.sourceTime.has_value()
        && (!a.sourceTime || (sameInstant(a.sourceTime->instant, b.sourceTime->instant)
            && a.sourceTime->trusted == b.sourceTime->trusted && a.sourceTime->precision == b.sourceTime->precision));
}
PointState state(int partition, int point, quint64 token, qint64 scheduledNs) {
    PointState row;
    row.pointId = pointId(partition, point); row.bindingId = bindingId(partition, point);
    row.channelId = QStringLiteral("channel-%1-%2").arg(partition).arg(point % 8);
    row.sourceGeneration = 1; row.value = valueFor(point, token);
    row.quality.validity = Validity::Good; row.quality.freshness = Freshness::Fresh;
    row.quality.raw = RawQuality{QStringLiteral("IEC104"), 0};
    row.sourceTime = SourceInstant{instant(scheduledNs), TimePrecision::Nanosecond, true};
    row.receivedTime = instant(scheduledNs + 1000000); return row;
}
struct Expected { quint64 token = 0; qint64 scheduledNs = 0; };
struct Partition {
    PointPartitionStore store;
    PointPartitionIdentity identity;
    std::vector<Expected> expected;
    quint64 nextSequence = 1;
    int nextPoint = 0;
};
struct Window { quint64 applied = 0, rejected = 0, maximumPendingBatches = 0, maximumPendingLagNs = 0; };
struct WriterResult {
    quint64 applied = 0, rejected = 0, pending = 0, steadyApplied = 0, maxPending = 0;
    qint64 finishNs = 0;
    quint64 maximumPendingLagNs = 0;
    Histogram apply, scheduled, assembly;
    std::vector<Window> windows;
    QString error;
};
struct ReaderResult { quint64 checks = 0, retained = 0, overlap = 0; QString error; };

qint64 residentBytes() {
#ifdef Q_OS_LINUX
    QFile file(QStringLiteral("/proc/self/statm"));
    if (file.open(QIODevice::ReadOnly)) { bool ok = false; auto pages = file.readAll().simplified().split(' ').value(1).toLongLong(&ok); if (ok) return pages * sysconf(_SC_PAGESIZE); }
#endif
    return -1;
}
qint64 peakBytes() {
#ifdef Q_OS_UNIX
    rusage usage{}; if (getrusage(RUSAGE_SELF, &usage) == 0) {
#ifdef Q_OS_MACOS
        return usage.ru_maxrss;
#else
        return qint64(usage.ru_maxrss) * 1024;
#endif
    }
#endif
    return -1;
}
qint64 elapsedNs(Clock::time_point start) { return std::chrono::duration_cast<Nanoseconds>(Clock::now() - start).count(); }

void writeLoop(int writer, const Options &o, const Plan &plan, const std::vector<std::unique_ptr<Partition>> &partitions,
               Clock::time_point start, WriterResult &result)
{
    std::deque<quint64> pending;
    quint64 observed = 0, appliedBatches = 0;
    const int owned = (o.partitions - 1 - writer) / o.writers + 1;
    const qint64 deadline = plan.durationNs + qint64(o.drainMs) * 1000000;
    while (true) {
        const qint64 now = elapsedNs(start);
        if (now < 0) { std::this_thread::sleep_until(start); continue; }
        const auto due = plan.localCount(plan.batchesAt(now), writer);
        const auto arrivals = due - observed;
        const auto admit = std::min(arrivals, quint64(o.backlog - int(pending.size())));
        for (quint64 i = 0; i < admit; ++i) pending.push_back((observed + i) * quint64(o.writers) + quint64(writer));
        const auto rejected = plan.localUpdates(observed + admit, arrivals - admit, writer);
        result.rejected += rejected; observed = due;
        const auto window = std::min(size_t(now / 1000000000), result.windows.size() - 1);
        result.windows[window].rejected += rejected;
        result.windows[window].maximumPendingBatches = std::max(result.windows[window].maximumPendingBatches, quint64(pending.size()));
        result.maxPending = std::max(result.maxPending, quint64(pending.size()));
        if (!pending.empty()) {
            const auto lag = quint64(std::max(qint64(0), now - plan.dueNs(pending.front())));
            result.maximumPendingLagNs = std::max(result.maximumPendingLagNs, lag);
            result.windows[window].maximumPendingLagNs = std::max(result.windows[window].maximumPendingLagNs, lag);
        }
        if (now >= deadline || (now >= plan.durationNs && pending.empty())) break;
        if (pending.empty()) {
            const auto next = observed * quint64(o.writers) + quint64(writer);
            std::this_thread::sleep_until(start + Nanoseconds(next < plan.batches ? plan.dueNs(next) : plan.durationNs));
            continue;
        }
        const auto ordinal = pending.front(); pending.pop_front();
        const auto scheduled = plan.dueNs(ordinal);
        const int partitionIndex = writer + int(appliedBatches % quint64(owned)) * o.writers;
        auto &partition = *partitions[size_t(partitionIndex)];
        PointPartitionBatch batch; batch.identity = partition.identity; batch.sessionEpoch = 1;
        const auto count = plan.batchSize(ordinal); batch.updates.reserve(qsizetype(count));
        for (quint64 i = 0; i < count; ++i) {
            const int point = partition.nextPoint;
            const auto token = ordinal * quint64(o.batch) + i + 1;
            batch.updates.append({partition.nextSequence++, state(partitionIndex, point, token, scheduled)});
            partition.expected[size_t(point)] = {token, scheduled};
            partition.nextPoint = (point + 1) % o.points;
        }
        QString error;
        const auto before = Clock::now();
        const bool applied = partition.store.applyUpdates(std::move(batch), &error);
        const auto completed = Clock::now();
        if (!applied) { result.error = error; break; }
        const auto completionNs = std::chrono::duration_cast<Nanoseconds>(completed - start).count();
        result.apply.add(quint64(std::chrono::duration_cast<Nanoseconds>(completed - before).count()));
        result.scheduled.add(quint64(std::max(qint64(0), completionNs - scheduled)), count);
        // Report the oldest point's planned wait for this batch separately;
        // the 20ms gate is release-to-completion, not point-to-completion.
        result.assembly.add(quint64(scheduled - plan.updateDueNs(ordinal * quint64(o.batch) + 1)));
        result.applied += count; ++appliedBatches;
        if (completionNs <= plan.durationNs) result.steadyApplied += count;
        const auto completedWindow = std::min(size_t(completionNs / 1000000000), result.windows.size() - 1);
        result.windows[completedWindow].applied += count;
    }
    for (auto ordinal : pending) result.pending += plan.batchSize(ordinal);
    result.finishNs = elapsedNs(start);
}

void readLoop(int reader, const Options &o, const std::vector<std::unique_ptr<Partition>> &partitions,
              Clock::time_point start, const std::atomic<bool> &stop, ReaderResult &result)
{
    std::this_thread::sleep_until(start);
    quint64 turn = quint64(reader);
    while (!stop.load(std::memory_order_acquire)) {
        const int partitionIndex = int(turn % quint64(o.partitions));
        const auto snapshot = partitions[size_t(partitionIndex)]->store.readView();
        if (!snapshot || snapshot.pointCount() != o.points || snapshot.availability() != PartitionAvailability::Current) { result.error = QStringLiteral("reader snapshot invalid"); return; }
        const quint64 sequence = snapshot.nextSequence();
        QVector<PointState> observed;
        const int probeCount = std::min(o.points, 16); observed.reserve(probeCount);
        for (int i = 0; i < probeCount; ++i) {
            const int point = int((turn * 16 + quint64(i)) % quint64(o.points));
            const auto row = snapshot.point(pointId(partitionIndex, point));
            if (!row) { result.error = QStringLiteral("reader point missing"); return; }
            observed.append(*row); ++result.checks;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (snapshot.nextSequence() != sequence) { result.error = QStringLiteral("retained snapshot cursor mutated"); return; }
        for (const auto &old : observed) {
            const auto current = snapshot.point(old.pointId);
            if (!current || !sameState(old, *current)) { result.error = QStringLiteral("retained snapshot state mutated"); return; }
        }
        ++result.retained;
        const auto current = partitions[size_t(partitionIndex)]->store.readView();
        if (current.nextSequence() > sequence) ++result.overlap;
        ++turn;
    }
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (app.arguments().size() == 2 && app.arguments()[1] == "--help") {
        const QJsonObject help{{"schemaVersion", 1}, {"component", "PointPartitionStore"},
            {"scope", "component-sustained"}, {"systemAcceptance", false},
            {"complete", false}, {"validated", false}, {"capacityTargetMet", false},
            {"usage", "--partitions 1..256 --points-per-partition 1..4096 --updates-per-batch 1..1024 --writers 1..8 --readers 1..4 --duration-ms 200..3600000 --rate 1..4000000 --peak-rate 0..4000000 --peak-start-ms N --peak-duration-ms N --backlog-batches 1..8192 --drain-ms 0..600000 --latency-budget-ms 1..60000 --label text"},
            {"limits", "Writers <= partitions; <=1048576 unique points; <=100000000 planned point updates; <=8192 pending plan ordinals per writer; <=4201 one-second result windows; fixed histograms. No real ingress payload queue. Final partial batch released at duration end, so zero drain may leave a final batch pending."}};
        QTextStream(stdout) << QJsonDocument(help).toJson(QJsonDocument::Compact) << '\n';
        return 0;
    }
    try {
        const auto o = parse(app.arguments()); const Plan plan(o);
        const auto rssBefore = residentBytes(); QElapsedTimer loadTimer; loadTimer.start();
        std::vector<std::unique_ptr<Partition>> partitions;
        partitions.reserve(size_t(o.partitions));
        for (int p = 0; p < o.partitions; ++p) {
            auto partition = std::make_unique<Partition>(); partition->expected.resize(size_t(o.points));
            partition->identity = {QStringLiteral("project"), QStringLiteral("node-%1").arg(p), QStringLiteral("instance"), QStringLiteral("revision"), QStringLiteral("stream-%1").arg(p)};
            PointPartitionSnapshot snapshot; snapshot.identity = partition->identity; snapshot.snapshotId = QStringLiteral("initial"); snapshot.sessionEpoch = 1; snapshot.nextSequence = 1;
            snapshot.points.reserve(o.points); snapshot.sourceGenerations.reserve(o.points);
            for (int i = 0; i < o.points; ++i) { auto row = state(p, i, 0, 0); snapshot.sourceGenerations.insert(row.bindingId, 1); const auto id = row.pointId; snapshot.points.insert(id, std::move(row)); }
            QString error; require(partition->store.installSnapshot(std::move(snapshot), &error), "initial snapshot installation failed");
            partitions.push_back(std::move(partition));
        }
        const auto loadNs = loadTimer.nsecsElapsed(), rssLoaded = residentBytes();
        std::vector<WriterResult> writerResults(size_t(o.writers));
        const size_t windows = size_t((o.durationMs + o.drainMs + 999) / 1000 + 1);
        for (auto &writer : writerResults) writer.windows.resize(windows);
        std::vector<ReaderResult> readerResults(size_t(o.readers));
        std::vector<std::thread> readers, writers;
        std::atomic<bool> stopReaders{false};
        const auto start = Clock::now() + std::chrono::milliseconds(50);
        for (int i = 0; i < o.readers; ++i) readers.emplace_back([&, i] { readLoop(i, o, partitions, start, stopReaders, readerResults[size_t(i)]); });
        for (int i = 0; i < o.writers; ++i) writers.emplace_back([&, i] { writeLoop(i, o, plan, partitions, start, writerResults[size_t(i)]); });
        for (auto &thread : writers) thread.join();
        stopReaders.store(true, std::memory_order_release);
        for (auto &thread : readers) thread.join();
        const auto rssAfter = residentBytes(), rssPeak = peakBytes();
        PointPartitionMetrics storage;
        for (const auto &partition : partitions) {
            const auto metrics = partition->store.metrics();
            storage.residentRoots += metrics.residentRoots; storage.residentPages += metrics.residentPages;
            storage.copiedPages += metrics.copiedPages; storage.capacityRejections += metrics.capacityRejections;
            storage.materializations += metrics.materializations;
        }
        Histogram apply, scheduled, assembly;
        quint64 applied = 0, rejected = 0, pending = 0, steadyApplied = 0, maximumBacklog = 0, concurrentChecks = 0, retainedChecks = 0, overlaps = 0;
        qint64 finishNs = 0; quint64 maximumPendingLag = 0; bool validated = true; QString failure;
        for (const auto &r : writerResults) { applied += r.applied; rejected += r.rejected; pending += r.pending; steadyApplied += r.steadyApplied; maximumBacklog += r.maxPending; maximumPendingLag = std::max(maximumPendingLag, r.maximumPendingLagNs); finishNs = std::max(finishNs, r.finishNs); apply.merge(r.apply); scheduled.merge(r.scheduled); assembly.merge(r.assembly); if (!r.error.isEmpty()) { validated = false; failure = r.error; } }
        bool readersCovered = true; QJsonArray readersJson;
        for (const auto &r : readerResults) {
            concurrentChecks += r.checks; retainedChecks += r.retained; overlaps += r.overlap;
            readersCovered = readersCovered && r.checks > 0 && r.retained > 0 && r.overlap > 0;
            readersJson.append(QJsonObject{{"concurrentReadChecks", qint64(r.checks)}, {"retainedSnapshotsChecked", qint64(r.retained)}, {"heldViewsOverlappingWrites", qint64(r.overlap)}});
            if (!r.error.isEmpty()) { validated = false; failure = r.error; }
        }
        if (plan.total != applied + rejected + pending) { validated = false; failure = QStringLiteral("offered update conservation failed"); }
        QElapsedTimer validationTimer; validationTimer.start(); quint64 checked = 0;
        for (int p = 0; p < o.partitions; ++p) {
            const auto &partition = *partitions[size_t(p)]; const auto snapshot = partition.store.readSnapshot();
            if (!snapshot || snapshot->points.size() != o.points || snapshot->sourceGenerations.size() != o.points || snapshot->nextSequence != partition.nextSequence || snapshot->sessionEpoch != 1 || snapshot->identity.projectId != partition.identity.projectId || snapshot->identity.nodeId != partition.identity.nodeId || snapshot->identity.streamId != partition.identity.streamId || snapshot->identity.instanceId != partition.identity.instanceId || snapshot->identity.configRevision != partition.identity.configRevision || snapshot->availability != PartitionAvailability::Current) { validated = false; failure = QStringLiteral("final partition identity/count/cursor mismatch"); continue; }
            for (int i = 0; i < o.points; ++i) {
                const auto expected = partition.expected[size_t(i)]; const auto id = pointId(p, i); const auto found = snapshot->points.constFind(id);
                if (found == snapshot->points.cend() || !sameState(*found, state(p, i, expected.token, expected.scheduledNs)) || snapshot->sourceGenerations.value(bindingId(p, i)) != 1) { validated = false; failure = QStringLiteral("final point typed value/quality/time/source mismatch"); }
                ++checked;
            }
        }
        const auto validationNs = validationTimer.nsecsElapsed();
        const bool withinDrainBudget = finishNs <= plan.durationNs + qint64(o.drainMs) * 1000000;
        const bool target = validated && rejected == 0 && pending == 0 && readersCovered
            && withinDrainBudget && scheduled.percentile(.99) <= o.latencyBudgetMs * 1000.0;
        QJsonArray windowJson;
        for (size_t i = 0; i < windows; ++i) {
            if (qint64(i) * 1000000000 > finishNs) break;
            quint64 windowApplied = 0, windowRejected = 0, backlog = 0, lag = 0;
            for (const auto &writer : writerResults) { windowApplied += writer.windows[i].applied; windowRejected += writer.windows[i].rejected; backlog += writer.windows[i].maximumPendingBatches; lag = std::max(lag, writer.windows[i].maximumPendingLagNs); }
            const auto from = qint64(i) * 1000000000, through = from + 1000000000;
            const auto released = [&](qint64 at) { return at >= plan.durationNs ? plan.total : (plan.updatesAt(at) / quint64(o.batch)) * quint64(o.batch); };
            windowJson.append(QJsonObject{{"fromMs", qint64(i * 1000)}, {"throughMs", qint64((i + 1) * 1000)}, {"offered", qint64(released(through) - released(from))}, {"applied", qint64(windowApplied)}, {"rejected", qint64(windowRejected)}, {"sumWriterMaximumPendingBatches", qint64(backlog)}, {"maximumPendingLagMicroseconds", double(lag) / 1000}});
        }
        const QJsonObject parameters{{"partitions", o.partitions}, {"pointsPerPartition", o.points}, {"totalPoints", qint64(o.partitions) * o.points}, {"updatesPerBatch", o.batch}, {"writers", o.writers}, {"readers", o.readers}, {"durationMs", o.durationMs}, {"rate", o.rate}, {"peakRate", o.peakRate}, {"peakStartMs", o.peakStartMs}, {"peakDurationMs", o.peakDurationMs}, {"backlogBatches", o.backlog}, {"drainMs", o.drainMs}, {"latencyBudgetMs", o.latencyBudgetMs}, {"label", o.label}};
        const QJsonObject result{{"schemaVersion", 1}, {"component", "PointPartitionStore"}, {"scope", "component-sustained"}, {"systemAcceptance", false}, {"complete", true}, {"validated", validated}, {"capacityTargetMet", target}, {"parameters", parameters},
            {"storage", QJsonObject{{"readerApi", "PointPartitionView"}, {"slotsPerPage", int(PointPartitionStore::SlotsPerPage)},
                {"residentRoots", qint64(storage.residentRoots)}, {"residentPages", qint64(storage.residentPages)},
                {"copiedPages", qint64(storage.copiedPages)}, {"capacityRejections", qint64(storage.capacityRejections)},
                {"hotPathMaterializations", qint64(storage.materializations)}}},
            {"load", QJsonObject{{"milliseconds", double(loadNs) / 1e6}}},
            {"updates", QJsonObject{{"offered", qint64(plan.total)}, {"admitted", qint64(applied + pending)}, {"applied", qint64(applied)}, {"rejected", qint64(rejected)}, {"pending", qint64(pending)}, {"steadyApplied", qint64(steadyApplied)}, {"drainApplied", qint64(applied - steadyApplied)}, {"pendingAtSteadyEnd", qint64(applied + pending - steadyApplied)}, {"steadyDurationMs", o.durationMs}, {"actualDrainMs", double(std::max(qint64(0), finishNs - plan.durationNs)) / 1e6}, {"withinDrainBudget", withinDrainBudget}, {"steadyAppliedPerSecond", double(steadyApplied) * 1000 / o.durationMs}, {"sumWriterMaximumPendingBatches", qint64(maximumBacklog)}, {"maximumLagMicroseconds", double(std::max(scheduled.maximumNs, maximumPendingLag)) / 1000}, {"maximumPendingLagMicroseconds", double(maximumPendingLag) / 1000}}},
            {"latency", QJsonObject{{"applyBatch", apply.json()}, {"scheduledToApplied", scheduled.json()}, {"batchEarliestPointAssemblyWait", assembly.json()}, {"method", "Fixed 32 logarithmic sub-buckets per power of two; quantile upper bounds. Apply is batch weighted; scheduledToApplied is batch-release-to-completion weighted by point count, not per-point creation-to-completion. Batch released when its last planned update is due; partial final batch released at duration end. The separate assembly histogram measures each applied batch's earliest point wait before release; it is batch weighted and excluded from the 20ms release-to-completion gate."}}},
            {"validation", QJsonObject{{"pointsChecked", qint64(checked)}, {"uniquePointIds", qint64(checked)}, {"concurrentReadChecks", qint64(concurrentChecks)}, {"retainedSnapshotsChecked", qint64(retainedChecks)}, {"heldViewsOverlappingWrites", qint64(overlaps)}, {"readers", readersJson}, {"allReadersOverlappedWrites", readersCovered}, {"milliseconds", double(validationNs) / 1e6}, {"error", failure}, {"uniquenessProof", "Every pointId is point-{partitionIndex}-{pointIndex} in the same project; final validation checks every pair exactly once."}}},
            {"memory", QJsonObject{{"rssBeforeLoadBytes", rssBefore}, {"rssAfterLoadBytes", rssLoaded}, {"rssAfterUpdatesBytes", rssAfter}, {"peakRssBytes", rssPeak}}}, {"windows", windowJson},
            {"measurement", "Virtual open-loop plan with bounded batches of plan ordinals per writer; no real protocol ingress/payload queue. Arrivals are calculated from absolute monotonic time independently of processing speed. Excess arrivals are explicitly rejected. Writers own disjoint partition sets; readers start at plan start, hold one immutable view and verify 16 point states across a 1ms hold. Actual held-view/write overlaps are counted per reader. No TLS, authorization, event/history persistence, browser or mmap is measured. Windows report scheduled releases and actual completions; window counts need not balance. Input/state construction is outside apply latency but inside batch-release-to-completion; the first point's wait to fill a batch is excluded. Histogram, windows, snapshots and plan backlog are bounded; RSS includes harness overhead."}};
        QTextStream(stdout) << QJsonDocument(result).toJson(QJsonDocument::Compact) << '\n';
        return validated ? 0 : 1;
    } catch (const std::exception &error) {
        QTextStream(stdout) << QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"component", "PointPartitionStore"}, {"scope", "component-sustained"}, {"systemAcceptance", false}, {"complete", false}, {"validated", false}, {"capacityTargetMet", false}, {"error", QString::fromUtf8(error.what())}}).toJson(QJsonDocument::Compact) << '\n';
        return 2;
    }
}
