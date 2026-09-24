#include "powercommscada/realtime/PointPartitionStore.h"

#include <QReadLocker>
#include <QRegularExpression>
#include <QWriteLocker>

#include <cmath>
#include <limits>
#include <utility>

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
        || !validSourceTime(point.sourceTime))
        return false;
    return !point.quality.raw || stableId(point.quality.raw->protocol);
}

}  // namespace

bool PointPartitionStore::installSnapshot(PointPartitionSnapshot candidate,
                                          QString *error)
{
    if (!validIdentity(candidate.identity) || !stableId(candidate.snapshotId)
        || candidate.sessionEpoch == 0 || candidate.sequenceExhausted
        || candidate.points.size() > MaximumPoints
        || candidate.sourceGenerations.size() > MaximumSourceBindings
        || candidate.availability != PartitionAvailability::Current)
        return fail(u"实时分区快照身份或容量无效", error);
    for (auto it = candidate.sourceGenerations.cbegin();
         it != candidate.sourceGenerations.cend(); ++it)
        if (!stableId(it.key()))
            return fail(u"实时分区来源绑定 ID 无效", error);
    for (auto it = candidate.points.cbegin(); it != candidate.points.cend(); ++it) {
        const PointState &point = it.value();
        if (it.key() != point.pointId || !validPoint(point)
            || !candidate.sourceGenerations.contains(point.bindingId)
            || candidate.sourceGenerations.value(point.bindingId)
                   != point.sourceGeneration)
            return fail(u"实时分区点位或来源代次无效", error);
    }
    auto replacement = std::make_shared<const PointPartitionSnapshot>(
        std::move(candidate));
    QWriteLocker lock(&m_lock);
    if (m_snapshot && !sameStream(m_snapshot->identity, replacement->identity))
        return fail(u"不能将其他点值流覆盖本分区", error);
    if (m_snapshot && m_snapshot->sequenceExhausted)
        return fail(u"序号耗尽后必须更换点值流", error);
    if (m_snapshot && replacement->nextSequence < m_snapshot->nextSequence)
        return fail(u"快照增量边界不能回退", error);
    m_snapshot = std::move(replacement);
    if (error) error->clear();
    return true;
}

bool PointPartitionStore::applyUpdates(PointPartitionBatch batch,
                                        QString *error)
{
    if (!validIdentity(batch.identity) || batch.sessionEpoch == 0
        || batch.updates.isEmpty() || batch.updates.size() > 1024)
        return fail(u"实时增量批次身份或容量无效", error);
    QWriteLocker lock(&m_lock);
    if (!m_snapshot || m_snapshot->availability != PartitionAvailability::Current
        || m_snapshot->sequenceExhausted
        || !sameStream(m_snapshot->identity, batch.identity)
        || m_snapshot->sessionEpoch != batch.sessionEpoch)
        return fail(u"实时分区未就绪或会话/流不匹配", error);

    PointPartitionSnapshot candidate = *m_snapshot;
    quint64 expected = candidate.nextSequence;
    bool exhausted = false;
    for (PointPartitionUpdate &update : batch.updates) {
        const PointState &input = update.point;
        if (exhausted || update.sequence != expected || !validPoint(input))
            return fail(u"实时增量序号或点值无效", error);
        const auto existing = candidate.points.constFind(input.pointId);
        if (existing == candidate.points.cend()
            || existing->bindingId != input.bindingId
            || existing->channelId != input.channelId
            || !candidate.sourceGenerations.contains(input.bindingId))
            return fail(u"实时增量点位归属无效", error);
        const quint64 currentGeneration = candidate.sourceGenerations.value(input.bindingId);
        if (input.sourceGeneration < currentGeneration)
            return fail(u"实时增量来源代次回退", error);
        if (input.sourceGeneration > currentGeneration) {
            candidate.sourceGenerations.insert(input.bindingId, input.sourceGeneration);
            for (auto it = candidate.points.begin(); it != candidate.points.end(); ++it)
                if (it->bindingId == input.bindingId
                    && it->sourceGeneration < input.sourceGeneration)
                    it->quality.freshness = Freshness::Stale;
        }
        const QString pointId = input.pointId;
        candidate.points.insert(pointId, std::move(update.point));
        if (expected == std::numeric_limits<quint64>::max())
            exhausted = true;
        else
            ++expected;
    }
    candidate.nextSequence = expected;
    candidate.sequenceExhausted = exhausted;
    m_snapshot = std::make_shared<const PointPartitionSnapshot>(std::move(candidate));
    if (error) error->clear();
    return true;
}

std::shared_ptr<const PointPartitionSnapshot> PointPartitionStore::readSnapshot() const
{
    QReadLocker lock(&m_lock);
    return m_snapshot;
}

void PointPartitionStore::markStale()
{
    QWriteLocker lock(&m_lock);
    if (!m_snapshot || m_snapshot->availability == PartitionAvailability::Stale)
        return;
    PointPartitionSnapshot stale = *m_snapshot;
    stale.availability = PartitionAvailability::Stale;
    m_snapshot = std::make_shared<const PointPartitionSnapshot>(std::move(stale));
}

void PointPartitionStore::clear()
{
    QWriteLocker lock(&m_lock);
    m_snapshot.reset();
}

}  // namespace powercommscada::realtime
