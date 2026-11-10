#include "powercommscada/realtime/PointPartitionStore.h"

#include <QReadLocker>
#include <QRegularExpression>
#include <QWriteLocker>

#include <cmath>
#include <limits>
#include <utility>
#include <algorithm>
#include <array>
#include <atomic>
#include <vector>

namespace powercommscada::realtime {
namespace {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.matchView(value).hasMatch();
}

bool validIdentity(const PointPartitionIdentity &value)
{
    return stableId(value.projectId) && stableId(value.nodeId)
        && stableId(value.instanceId) && stableId(value.configRevision)
        && stableId(value.streamId);
}

bool sameStream(const PointPartitionIdentity &a,
                const PointPartitionIdentity &b)
{
    return a.projectId == b.projectId && a.nodeId == b.nodeId
        && a.instanceId == b.instanceId && a.configRevision == b.configRevision
        && a.streamId == b.streamId;
}

bool validValue(const TypedValue &value)
{
    if (value.valueless_by_exception()) return false;
    if (const auto *number = std::get_if<double>(&value))
        return std::isfinite(*number);
    if (const auto *decimal = std::get_if<DecimalValue>(&value))
        return decimal->scale >= 0 && decimal->scale <= 18;
    if (const auto *enumeration = std::get_if<EnumerationValue>(&value))
        return !enumeration->code.isEmpty() && enumeration->code.size() <= 128;
    if (const auto *text = std::get_if<QString>(&value))
        return text->size() <= 4096;
    return true;
}

bool validSourceTime(const std::optional<SourceInstant> &sourceTime)
{
    if (!sourceTime) return true;
    const quint32 nanos = sourceTime->instant.nanos;
    if (nanos > 999999999) return false;
    switch (sourceTime->precision) {
    case TimePrecision::Second: return nanos == 0;
    case TimePrecision::Millisecond: return nanos % 1000000 == 0;
    case TimePrecision::Microsecond: return nanos % 1000 == 0;
    case TimePrecision::Nanosecond:
    case TimePrecision::Unknown: return true;
    }
    return false;
}

bool validPoint(const PointState &point)
{
    if (!stableId(point.pointId) || !stableId(point.bindingId)
        || !stableId(point.channelId) || !validValue(point.value)
        || point.receivedTime.nanos > 999999999
        || (point.quality.validity != Validity::Good
            && point.quality.validity != Validity::Suspect
            && point.quality.validity != Validity::Bad)
        || (point.quality.freshness != Freshness::Fresh
            && point.quality.freshness != Freshness::Stale
            && point.quality.freshness != Freshness::Unknown)
        || !validSourceTime(point.sourceTime))
        return false;
    return !point.quality.raw || stableId(point.quality.raw->protocol);
}

bool validSnapshot(const PointPartitionSnapshot &candidate)
{
    if (!validIdentity(candidate.identity) || !stableId(candidate.snapshotId)
        || candidate.sessionEpoch == 0
        || candidate.points.size() > PointPartitionStore::MaximumPoints
        || candidate.sourceGenerations.size()
               > PointPartitionStore::MaximumSourceBindings
        || (candidate.availability != PartitionAvailability::Current
            && candidate.availability != PartitionAvailability::Stale))
        return false;
    for (auto it = candidate.sourceGenerations.cbegin();
         it != candidate.sourceGenerations.cend(); ++it)
        if (!stableId(it.key())) return false;
    for (auto it = candidate.points.cbegin(); it != candidate.points.cend(); ++it) {
        const PointState &point = it.value();
        if (it.key() != point.pointId || !validPoint(point)
            || !candidate.sourceGenerations.contains(point.bindingId)
            || candidate.sourceGenerations.value(point.bindingId)
                   != point.sourceGeneration)
            return false;
    }
    return true;
}

}  // namespace

namespace detail {
struct PointPartitionBudget {
    std::atomic<quint64> roots{0}, pages{0}, copied{0}, lastCopied{0}, rejected{0}, materialized{0};
};
struct PointDirectoryEntry { QString pointId, bindingId, channelId; };
struct PointDirectory {
    QVector<PointDirectoryEntry> entries;
    QHash<QString, qsizetype> pointSlots;
    QHash<QString, QVector<qsizetype>> bindingSlots;
};
struct PointDynamicState {
    quint64 sourceGeneration = 0;
    TypedValue value;
    Quality quality;
    std::optional<SourceInstant> sourceTime;
    UtcInstant receivedTime;
};
struct PointPage {
    std::shared_ptr<PointPartitionBudget> budget;
    std::array<PointDynamicState, PointPartitionStore::SlotsPerPage> values;
    explicit PointPage(std::shared_ptr<PointPartitionBudget> b) : budget(std::move(b)) { ++budget->pages; }
    PointPage(const PointPage &other) : budget(other.budget), values(other.values) { ++budget->pages; ++budget->copied; }
    ~PointPage() { --budget->pages; }
};
struct PointPartitionState {
    std::shared_ptr<PointPartitionBudget> budget;
    PointPartitionIdentity identity;
    QString snapshotId;
    quint64 sessionEpoch = 0, nextSequence = 0;
    bool sequenceExhausted = false;
    PartitionAvailability availability = PartitionAvailability::Current;
    std::shared_ptr<const PointDirectory> directory;
    QHash<QString, quint64> sourceGenerations;
    std::vector<std::shared_ptr<const PointPage>> pages;
    explicit PointPartitionState(std::shared_ptr<PointPartitionBudget> b) : budget(std::move(b)) { ++budget->roots; }
    PointPartitionState(const PointPartitionState &other)
        : budget(other.budget), identity(other.identity), snapshotId(other.snapshotId),
          sessionEpoch(other.sessionEpoch), nextSequence(other.nextSequence),
          sequenceExhausted(other.sequenceExhausted), availability(other.availability),
          directory(other.directory), sourceGenerations(other.sourceGenerations), pages(other.pages) { ++budget->roots; }
    ~PointPartitionState() { --budget->roots; }
};
} // namespace detail

namespace {
PointState pointAt(const detail::PointPartitionState &state, qsizetype slot)
{
    const auto &entry = state.directory->entries[slot];
    const auto &value = state.pages[size_t(slot / PointPartitionStore::SlotsPerPage)]->values[size_t(slot % PointPartitionStore::SlotsPerPage)];
    return {entry.pointId, entry.bindingId, entry.channelId, value.sourceGeneration,
            value.value, value.quality, value.sourceTime, value.receivedTime};
}
bool hasCapacity(const std::shared_ptr<detail::PointPartitionBudget> &budget, qsizetype pages = 0)
{
    if (budget->roots.load() >= PointPartitionStore::MaximumResidentRoots
        || budget->pages.load() + quint64(pages) > PointPartitionStore::MaximumResidentPages) {
        ++budget->rejected;
        return false;
    }
    return true;
}
std::shared_ptr<detail::PointPartitionState> fromSnapshot(
    PointPartitionSnapshot snapshot, const std::shared_ptr<detail::PointPartitionBudget> &budget)
{
    auto state = std::make_shared<detail::PointPartitionState>(budget);
    state->identity = std::move(snapshot.identity); state->snapshotId = std::move(snapshot.snapshotId);
    state->sessionEpoch = snapshot.sessionEpoch; state->nextSequence = snapshot.nextSequence;
    state->sequenceExhausted = snapshot.sequenceExhausted; state->availability = snapshot.availability;
    state->sourceGenerations = std::move(snapshot.sourceGenerations);
    auto directory = std::make_shared<detail::PointDirectory>();
    auto ids = snapshot.points.keys(); std::sort(ids.begin(), ids.end());
    directory->entries.reserve(ids.size()); directory->pointSlots.reserve(ids.size());
    std::shared_ptr<detail::PointPage> page;
    for (const auto &id : ids) {
        const auto &point = snapshot.points.constFind(id).value();
        const auto slot = directory->entries.size();
        directory->pointSlots.insert(id, slot);
        directory->bindingSlots[point.bindingId].append(slot);
        directory->entries.append({point.pointId, point.bindingId, point.channelId});
        if (slot % PointPartitionStore::SlotsPerPage == 0) {
            page = std::make_shared<detail::PointPage>(budget); state->pages.push_back(page);
        }
        page->values[size_t(slot % PointPartitionStore::SlotsPerPage)] = {
            point.sourceGeneration, point.value, point.quality, point.sourceTime, point.receivedTime};
    }
    state->directory = std::move(directory);
    return state;
}
} // namespace

PointPartitionView::PointPartitionView(std::shared_ptr<const PointPartitionSnapshot> snapshot)
    : m_compatibilitySnapshot(snapshot ? std::make_shared<const PointPartitionSnapshot>(*snapshot) : nullptr) {}
PointPartitionView::PointPartitionView(std::shared_ptr<PointPartitionSnapshot> snapshot)
    : m_compatibilitySnapshot(snapshot ? std::make_shared<const PointPartitionSnapshot>(*snapshot) : nullptr) {}
PointPartitionView::PointPartitionView(std::shared_ptr<const detail::PointPartitionState> state)
    : m_state(std::move(state)) {}
PointPartitionView::operator bool() const noexcept { return bool(m_state) || bool(m_compatibilitySnapshot); }
const PointPartitionIdentity &PointPartitionView::identity() const {
    static const PointPartitionIdentity empty;
    return m_state ? m_state->identity : m_compatibilitySnapshot ? m_compatibilitySnapshot->identity : empty;
}
const QString &PointPartitionView::snapshotId() const {
    static const QString empty;
    return m_state ? m_state->snapshotId : m_compatibilitySnapshot ? m_compatibilitySnapshot->snapshotId : empty;
}
quint64 PointPartitionView::sessionEpoch() const { return m_state ? m_state->sessionEpoch : m_compatibilitySnapshot ? m_compatibilitySnapshot->sessionEpoch : 0; }
quint64 PointPartitionView::nextSequence() const { return m_state ? m_state->nextSequence : m_compatibilitySnapshot ? m_compatibilitySnapshot->nextSequence : 0; }
bool PointPartitionView::sequenceExhausted() const { return m_state ? m_state->sequenceExhausted : m_compatibilitySnapshot && m_compatibilitySnapshot->sequenceExhausted; }
PartitionAvailability PointPartitionView::availability() const { return m_forcedStale ? PartitionAvailability::Stale : m_state ? m_state->availability : m_compatibilitySnapshot ? m_compatibilitySnapshot->availability : PartitionAvailability::Stale; }
PointPartitionView PointPartitionView::asStale() const { auto view = *this; view.m_forcedStale = true; return view; }
qsizetype PointPartitionView::pointCount() const { return m_state ? m_state->directory->entries.size() : m_compatibilitySnapshot ? m_compatibilitySnapshot->points.size() : 0; }
const QHash<QString, quint64> &PointPartitionView::sourceGenerations() const {
    static const QHash<QString, quint64> empty;
    return m_state ? m_state->sourceGenerations : m_compatibilitySnapshot ? m_compatibilitySnapshot->sourceGenerations : empty;
}
std::optional<PointState> PointPartitionView::point(QStringView pointId) const {
    if (m_state) {
        const auto slot = m_state->directory->pointSlots.constFind(pointId.toString());
        if (slot == m_state->directory->pointSlots.cend()) return {};
        return pointAt(*m_state, *slot);
    }
    if (m_compatibilitySnapshot) {
        const auto found = m_compatibilitySnapshot->points.constFind(pointId.toString());
        if (found != m_compatibilitySnapshot->points.cend()) return *found;
    }
    return {};
}
bool PointPartitionView::readPoints(const QVector<QString> &ids, QVector<PointState> *points) const {
    if (!points || !*this || ids.size() > PointPartitionStore::MaximumPoints) return false;
    QVector<PointState> result; result.reserve(ids.size());
    for (const auto &id : ids) { auto found = point(id); if (!found) return false; result.append(std::move(*found)); }
    *points = std::move(result); return true;
}
std::shared_ptr<const PointPartitionSnapshot> PointPartitionView::materializeSnapshot() const {
    if (!m_state) {
        if (!m_compatibilitySnapshot || !m_forcedStale || m_compatibilitySnapshot->availability == PartitionAvailability::Stale)
            return m_compatibilitySnapshot;
        auto copy = std::make_shared<PointPartitionSnapshot>(*m_compatibilitySnapshot);
        copy->availability = PartitionAvailability::Stale;
        return copy;
    }
    auto result = std::make_shared<PointPartitionSnapshot>();
    result->identity = identity(); result->snapshotId = snapshotId(); result->sessionEpoch = sessionEpoch();
    result->nextSequence = nextSequence(); result->sequenceExhausted = sequenceExhausted();
    result->availability = availability(); result->sourceGenerations = sourceGenerations();
    result->points.reserve(pointCount());
    for (qsizetype slot = 0; slot < pointCount(); ++slot) { auto p = pointAt(*m_state, slot); const auto id = p.pointId; result->points.insert(id, std::move(p)); }
    ++m_state->budget->materialized;
    return result;
}

PointPartitionStore::PointPartitionStore() : m_budget(std::make_shared<detail::PointPartitionBudget>()) {}

bool PointPartitionStore::installSnapshot(PointPartitionSnapshot candidate, QString *error)
{
    return install(std::move(candidate), false, error);
}

bool PointPartitionStore::installResynchronizedSnapshot(PointPartitionSnapshot candidate, QString *error)
{
    return install(std::move(candidate), true, error);
}

bool PointPartitionStore::install(PointPartitionSnapshot candidate, bool partitionResync, QString *error)
{
    if (!validSnapshot(candidate) || candidate.sequenceExhausted
        || candidate.availability != PartitionAvailability::Current)
        return fail(u"实时分区快照身份或容量无效", error);
    QWriteLocker lock(&m_lock);
    if (m_state) {
        const bool same = sameStream(m_state->identity, candidate.identity);
        if (partitionResync && m_state->identity.streamId == candidate.identity.streamId)
            return fail(u"分区重同步必须使用新的点值流身份", error);
        if (m_state->identity.projectId != candidate.identity.projectId
            || m_state->identity.nodeId != candidate.identity.nodeId)
            return fail(u"不能将其他工程或节点的点值流覆盖本分区", error);
        if (candidate.sessionEpoch < m_state->sessionEpoch)
            return fail(u"旧会话不能覆盖实时分区", error);
        if (!same) {
            const bool sameSessionResync = partitionResync
                && candidate.sessionEpoch == m_state->sessionEpoch
                && candidate.identity.instanceId == m_state->identity.instanceId
                && candidate.identity.configRevision == m_state->identity.configRevision;
            if (m_state->availability != PartitionAvailability::Stale
                || (candidate.sessionEpoch <= m_state->sessionEpoch && !sameSessionResync)
                || m_state->identity.streamId == candidate.identity.streamId)
                return fail(u"新点值流只能在旧流失效后由新会话安装", error);
        } else if ((candidate.sessionEpoch > m_state->sessionEpoch
                    && m_state->availability != PartitionAvailability::Stale)
                   || m_state->sequenceExhausted || candidate.nextSequence < m_state->nextSequence) {
            return fail(u"同一点值流旧会话未失效、序号已耗尽或快照边界回退", error);
        }
    }
    if (!hasCapacity(m_budget, (candidate.points.size() + SlotsPerPage - 1) / SlotsPerPage))
        return fail(u"实时分区旧视图驻留已达到容量", error);
    m_state = fromSnapshot(std::move(candidate), m_budget); m_materialized.reset();
    if (error) error->clear(); return true;
}

bool PointPartitionStore::restoreStale(PointPartitionSnapshot candidate, QString *error)
{
    if (!validSnapshot(candidate)) return fail(u"恢复快照身份、点值或容量无效", error);
    candidate.availability = PartitionAvailability::Stale; candidate.sessionEpoch = 0;
    QWriteLocker lock(&m_lock);
    if (m_state) return fail(u"恢复快照只能装入空分区", error);
    if (!hasCapacity(m_budget, (candidate.points.size() + SlotsPerPage - 1) / SlotsPerPage))
        return fail(u"实时分区旧视图驻留已达到容量", error);
    m_state = fromSnapshot(std::move(candidate), m_budget); m_materialized.reset();
    if (error) error->clear(); return true;
}

bool PointPartitionStore::applyUpdates(PointPartitionBatch batch, QString *error)
{
    if (!validIdentity(batch.identity) || batch.sessionEpoch == 0
        || batch.updates.isEmpty() || batch.updates.size() > 1024)
        return fail(u"实时增量批次身份或容量无效", error);
    QWriteLocker lock(&m_lock);
    if (!m_state || m_state->availability != PartitionAvailability::Current
        || m_state->sequenceExhausted || !sameStream(m_state->identity, batch.identity)
        || m_state->sessionEpoch != batch.sessionEpoch)
        return fail(u"实时分区未就绪或会话/流不匹配", error);
    if (!hasCapacity(m_budget)) return fail(u"实时分区旧视图驻留已达到容量", error);
    auto candidate = std::make_shared<detail::PointPartitionState>(*m_state);
    // Mutable pages belong exclusively to this uncommitted candidate.
    // Size from the actual directory: the final page can be partially filled
    // and must remain addressable when the point count is not a multiple of 64.
    std::vector<std::shared_ptr<detail::PointPage>> changed(candidate->pages.size());
    quint64 copied = 0;
    auto writable = [&](qsizetype slot) -> detail::PointDynamicState * {
        const auto page = size_t(slot / SlotsPerPage);
        if (!changed[page]) {
            if (m_budget->pages.load() >= MaximumResidentPages) { ++m_budget->rejected; return nullptr; }
            changed[page] = std::make_shared<detail::PointPage>(*candidate->pages[page]);
            candidate->pages[page] = changed[page]; ++copied;
        }
        return &changed[page]->values[size_t(slot % SlotsPerPage)];
    };
    quint64 expected = candidate->nextSequence; bool exhausted = false;
    for (const auto &update : batch.updates) {
        const auto &input = update.point;
        if (exhausted || update.sequence != expected || !validPoint(input))
            return fail(u"实时增量序号或点值无效", error);
        const auto slot = candidate->directory->pointSlots.constFind(input.pointId);
        if (slot == candidate->directory->pointSlots.cend()) return fail(u"实时增量点位归属无效", error);
        const auto &entry = candidate->directory->entries[*slot];
        const auto generation = candidate->sourceGenerations.constFind(input.bindingId);
        if (entry.bindingId != input.bindingId || entry.channelId != input.channelId
            || generation == candidate->sourceGenerations.cend())
            return fail(u"实时增量点位归属无效", error);
        if (input.sourceGeneration < *generation) return fail(u"实时增量来源代次回退", error);
        if (input.sourceGeneration > *generation) {
            candidate->sourceGenerations.insert(input.bindingId, input.sourceGeneration);
            const auto binding = candidate->directory->bindingSlots.constFind(input.bindingId);
            for (const auto affected : *binding) {
                const auto &previous = candidate->pages[size_t(affected / SlotsPerPage)]->values[size_t(affected % SlotsPerPage)];
                if (previous.sourceGeneration < input.sourceGeneration) {
                    auto value = writable(affected); if (!value) return fail(u"实时分区旧页驻留已达到容量", error);
                    value->quality.freshness = Freshness::Stale;
                }
            }
        }
        auto value = writable(*slot); if (!value) return fail(u"实时分区旧页驻留已达到容量", error);
        *value = {input.sourceGeneration, input.value, input.quality, input.sourceTime, input.receivedTime};
        if (expected == std::numeric_limits<quint64>::max()) exhausted = true; else ++expected;
    }
    candidate->nextSequence = expected; candidate->sequenceExhausted = exhausted;
    m_state = std::move(candidate); m_materialized.reset(); m_budget->lastCopied = copied;
    if (error) error->clear(); return true;
}

PointPartitionView PointPartitionStore::readView() const { QReadLocker lock(&m_lock); return PointPartitionView(m_state); }
std::shared_ptr<const PointPartitionSnapshot> PointPartitionStore::readSnapshot() const {
    QWriteLocker lock(&m_lock);
    if (m_state && !m_materialized) m_materialized = PointPartitionView(m_state).materializeSnapshot();
    return m_materialized;
}
PointPartitionMetrics PointPartitionStore::metrics() const {
    return {m_budget->roots.load(), m_budget->pages.load(), m_budget->copied.load(),
            m_budget->lastCopied.load(), m_budget->rejected.load(), m_budget->materialized.load()};
}
void PointPartitionStore::markStale() {
    QWriteLocker lock(&m_lock);
    if (!m_state || m_state->availability == PartitionAvailability::Stale) return;
    auto stale = std::make_shared<detail::PointPartitionState>(*m_state);
    stale->availability = PartitionAvailability::Stale; m_state = std::move(stale); m_materialized.reset();
}
void PointPartitionStore::clear() { QWriteLocker lock(&m_lock); m_state.reset(); m_materialized.reset(); }

} // namespace powercommscada::realtime
