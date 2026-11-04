#include "powercommscada/project/ForwardingConfiguration.h"
#include <QHash>
#include <QSet>
#include <algorithm>

namespace powercommscada::project {
namespace {
bool fail(QString *error, const char *code)
{ if (error) *error = QString::fromLatin1(code); return false; }
bool single(quint8 type) { return type == 1 || type == 30; }
bool analog(quint8 type) { return type == 13 || type == 36; }
bool overlaps(quint32 a, quint32 b, quint32 c, quint32 d) { return a <= d && c <= b; }
}
bool validateForwardingIec104Ranges(const ForwardingConfiguration &c, QString *error)
{
    if (c.iec104Ranges.size() > MaximumForwardingIec104Ranges)
        return fail(error, "FORWARDING_RANGE_CAPACITY");
    QHash<QString, const ForwardingDestination *> destinations;
    for (const auto &d : c.destinations) destinations.insert(d.destinationId, &d);
    QSet<QString> ids;
    quint64 total = c.mappings.size();
    for (qsizetype i = 0; i < c.iec104Ranges.size(); ++i) {
        const auto &r = c.iec104Ranges[i];
        const auto *d = destinations.value(r.destinationId, nullptr);
        if (!isForwardingIdentifier(r.rangeId) || ids.contains(r.rangeId)
            || !isForwardingIdentifier(r.sourceChannelId) || !d
            || d->protocol != ForwardingProtocol::Iec104Server
            || !((single(r.sourceTypeId) && single(r.outputTypeId))
                 || (analog(r.sourceTypeId) && analog(r.outputTypeId)))
            || !r.firstInputIoa || r.lastInputIoa < r.firstInputIoa || r.lastInputIoa > 0xffffff
            || !r.firstOutputIoa || quint64(r.firstOutputIoa) + r.lastInputIoa - r.firstInputIoa > 0xffffff)
            return fail(error, "FORWARDING_RANGE_INVALID");
        ids.insert(r.rangeId);
        total += quint64(r.lastInputIoa) - r.firstInputIoa + 1;
        if (total > MaximumForwardingRangePoints) return fail(error, "FORWARDING_RANGE_POINT_CAPACITY");
        const auto end = r.firstOutputIoa + r.lastInputIoa - r.firstInputIoa;
        for (const auto &m : c.mappings)
            if (m.destinationId == r.destinationId && m.iec104Address
                && overlaps(r.firstOutputIoa, end, m.iec104Address->ioa, m.iec104Address->ioa))
                return fail(error, "FORWARDING_RANGE_OUTPUT_COLLISION");
        for (qsizetype j = 0; j < i; ++j) {
            const auto &other = c.iec104Ranges[j];
            if (other.destinationId != r.destinationId) continue;
            if (overlaps(r.firstOutputIoa, end, other.firstOutputIoa,
                         other.firstOutputIoa + other.lastInputIoa - other.firstInputIoa))
                return fail(error, "FORWARDING_RANGE_OUTPUT_COLLISION");
            if (other.sourceChannelId == r.sourceChannelId && other.sourceTypeId == r.sourceTypeId
                && overlaps(r.firstInputIoa, r.lastInputIoa, other.firstInputIoa, other.lastInputIoa))
                return fail(error, "FORWARDING_RANGE_SOURCE_COLLISION");
        }
    }
    return true;
}
bool expandForwardingRangesForPoint(const ForwardingConfiguration &c, const LogicalPoint &point,
                                   QVector<ForwardingMapping> *out, QString *error)
{
    if (!out || point.projectId != c.projectId) return fail(error, "FORWARDING_RANGE_POINT_IDENTITY");
    QVector<ForwardingMapping> expanded;
    for (const auto &r : c.iec104Ranges) {
        const Iec104InputBinding *selected = nullptr;
        int enabledCount = 0;
        for (const auto &input : point.iec104Inputs) {
            if (input.enabled) ++enabledCount;
            if (input.channelId == r.sourceChannelId && input.typeId == r.sourceTypeId
                && input.ioa >= r.firstInputIoa && input.ioa <= r.lastInputIoa) {
                if (selected) return fail(error, "FORWARDING_RANGE_AMBIGUOUS_INPUT");
                selected = &input;
            }
        }
        if (!selected) continue;
        ForwardingMapping m;
        m.mappingId = forwardingRuntimeId(u"range", c.projectId, r.destinationId, r.rangeId + '/' + point.pointId);
        m.destinationId = r.destinationId; m.sourcePointId = point.pointId;
        m.expectedPointType = single(r.sourceTypeId) ? LogicalPointType::SinglePoint : LogicalPointType::Analog;
        m.enabled = r.enabled;
        m.iec104Address = ForwardingIec104Address{r.firstOutputIoa + selected->ioa - r.firstInputIoa, r.outputTypeId};
        if (!validateForwardingSourcePoint(m, point, error)) return false;
        const auto d = std::find_if(c.destinations.cbegin(), c.destinations.cend(),
                                   [&](const auto &v) { return v.destinationId == r.destinationId; });
        if (d == c.destinations.cend()) return fail(error, "FORWARDING_RANGE_DESTINATION_MISSING");
        if (r.enabled && d->enabled && (!selected->enabled || enabledCount != 1))
            return fail(error, "FORWARDING_RANGE_AMBIGUOUS_INPUT");
        expanded.append(std::move(m));
    }
    *out = std::move(expanded);
    return true;
}
} // namespace powercommscada::project
