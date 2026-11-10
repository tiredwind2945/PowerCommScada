#include <powercomm/forwardwire/RuntimePartitionPlan.h>

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace PowerComm::ForwardWire {
namespace {
bool fail(QStringView code, QString *error)
{
    if (error) *error = code.toString();
    return false;
}
bool id(QStringView value)
{
    static const QRegularExpression expression(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return expression.matchView(value).hasMatch();
}
bool keys(const QJsonObject &object, const QSet<QString> &expected)
{
    const auto names = object.keys();
    return QSet<QString>(names.begin(), names.end()) == expected;
}
QByteArray canonical(const RuntimePartitionPlan &plan)
{
    QJsonArray partitions;
    for (const auto &partition : plan.partitions) {
        QJsonArray points;
        for (const auto &point : partition.points)
            points.append(QJsonObject{{"pointId", point.pointId}, {"bindingId", point.bindingId}});
        partitions.append(QJsonObject{{"partitionId", partition.partitionId},
            {"channelId", partition.channelId}, {"points", points}});
    }
    return QJsonDocument(QJsonObject{{"schemaVersion", plan.schemaVersion}, {"mode", "realtimeOnly"},
        {"projectId", plan.projectId}, {"revisionId", plan.revisionId},
        {"nodeId", plan.nodeId}, {"sourceRowVersion", QString::number(plan.sourceRowVersion)},
        {"partitions", partitions}}).toJson(QJsonDocument::Compact);
}
}

bool validateRuntimePartitionPlan(const RuntimePartitionPlan &plan, QString *error)
{
    if (!id(plan.projectId) || !id(plan.revisionId) || !id(plan.nodeId)
        || plan.nodeId == u"unassigned" || !plan.sourceRowVersion
        || (plan.schemaVersion != 1 && plan.schemaVersion != 2)
        || plan.partitions.isEmpty() || plan.partitions.size() > RuntimePartitionLimits::Partitions)
        return fail(u"PARTITION_PLAN_INVALID", error);
    QSet<QString> pointIds, bindingIds, channels;
    QString lastPartition;
    for (const auto &partition : plan.partitions) {
        if (!id(partition.partitionId) || partition.partitionId <= lastPartition
            || !id(partition.channelId)
            || partition.points.size() > (plan.schemaVersion == 2 ? RuntimePartitionLimits::ExtendedPointsPerPartition : RuntimePartitionLimits::PointsPerPartition))
            return fail(u"PARTITION_DEFINITION_INVALID", error);
        lastPartition = partition.partitionId;
        channels.insert(partition.channelId);
        QString lastPoint;
        for (const auto &point : partition.points) {
            if (!id(point.pointId) || point.pointId <= lastPoint || !id(point.bindingId)
                || point.channelId != partition.channelId || pointIds.contains(point.pointId)
                || bindingIds.contains(point.bindingId))
                return fail(u"PARTITION_OWNERSHIP_INVALID", error);
            lastPoint = point.pointId;
            pointIds.insert(point.pointId);
            bindingIds.insert(point.bindingId);
            if (pointIds.size() > RuntimePartitionLimits::Points)
                return fail(u"PARTITION_POINT_LIMIT", error);
        }
        if (channels.size() > RuntimePartitionLimits::Channels)
            return fail(u"PARTITION_CHANNEL_LIMIT", error);
    }
    return !pointIds.isEmpty() || fail(u"PARTITION_PLAN_EMPTY", error);
}

QByteArray encodeRuntimePartitionPlan(const RuntimePartitionPlan &plan)
{
    if (!validateRuntimePartitionPlan(plan)) return {};
    auto bytes = canonical(plan);
    return bytes.size() <= RuntimePartitionLimits::PlanBytes ? bytes : QByteArray{};
}

std::optional<RuntimePartitionPlan> decodeRuntimePartitionPlan(QByteArrayView bytes, QString *error)
{
    const auto invalid = [&]() -> std::optional<RuntimePartitionPlan> {
        fail(u"PARTITION_PLAN_ENCODING_INVALID", error);
        return std::nullopt;
    };
    if (bytes.empty() || bytes.size() > RuntimePartitionLimits::PlanBytes) return invalid();
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(bytes.toByteArray(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) return invalid();
    const auto object = document.object();
    if (!keys(object, {"schemaVersion", "mode", "projectId", "revisionId", "nodeId",
                      "sourceRowVersion", "partitions"})
        || (object["schemaVersion"] != QJsonValue(1) && object["schemaVersion"] != QJsonValue(2)) || object["mode"] != QJsonValue("realtimeOnly")
        || !object["partitions"].isArray()) return invalid();
    RuntimePartitionPlan plan;
    plan.schemaVersion = object["schemaVersion"].toInt();
    plan.projectId = object["projectId"].toString();
    plan.revisionId = object["revisionId"].toString();
    plan.nodeId = object["nodeId"].toString();
    bool numeric = false;
    plan.sourceRowVersion = object["sourceRowVersion"].toString().toULongLong(&numeric);
    if (!numeric || QString::number(plan.sourceRowVersion) != object["sourceRowVersion"].toString())
        return invalid();
    const auto partitions = object["partitions"].toArray();
    if (partitions.size() > RuntimePartitionLimits::Partitions) return invalid();
    for (const auto &value : partitions) {
        const auto entry = value.toObject();
        if (!value.isObject() || !keys(entry, {"partitionId", "channelId", "points"})
            || !entry["points"].isArray()) return invalid();
        RuntimePartition partition;
        partition.partitionId = entry["partitionId"].toString();
        partition.channelId = entry["channelId"].toString();
        const auto points = entry["points"].toArray();
        if (points.size() > (plan.schemaVersion == 2 ? RuntimePartitionLimits::ExtendedPointsPerPartition : RuntimePartitionLimits::PointsPerPartition)) return invalid();
        for (const auto &pointValue : points) {
            const auto point = pointValue.toObject();
            if (!pointValue.isObject() || !keys(point, {"pointId", "bindingId"})) return invalid();
            partition.points.append({point["pointId"].toString(), point["bindingId"].toString(), partition.channelId});
        }
        plan.partitions.append(std::move(partition));
    }
    if (!validateRuntimePartitionPlan(plan, error)) return std::nullopt;
    if (canonical(plan) != bytes) return invalid();
    return plan;
}

QByteArray runtimePartitionPlanDigest(const RuntimePartitionPlan &plan)
{
    const auto bytes = encodeRuntimePartitionPlan(plan);
    return bytes.isEmpty() ? QByteArray{} : QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

std::optional<RuntimePartitionPlan> buildRuntimePartitionPlan(
    QString projectId, QString revisionId, QString nodeId, quint64 sourceRowVersion,
    QVector<RuntimePartitionInput> inputs, const RuntimePartitionPlan *previous, QString *error,
    qsizetype pointsPerPartition)
{
    const auto invalid = [&](QStringView code) -> std::optional<RuntimePartitionPlan> {
        fail(code, error);
        return std::nullopt;
    };
    if (inputs.isEmpty() || inputs.size() > RuntimePartitionLimits::Points)
        return invalid(u"PARTITION_POINT_LIMIT");
    if (pointsPerPartition < 1 || pointsPerPartition > RuntimePartitionLimits::ExtendedPointsPerPartition)
        return invalid(u"PARTITION_CAPACITY_INVALID");
    if (previous && (!validateRuntimePartitionPlan(*previous) || previous->projectId != projectId
        || previous->nodeId != nodeId)) return invalid(u"PARTITION_PREVIOUS_INVALID");
    std::sort(inputs.begin(), inputs.end(), [](const auto &a, const auto &b) { return a.pointId < b.pointId; });
    QHash<QString, RuntimePartitionInput> byPoint;
    QSet<QString> bindingIds, channels;
    for (const auto &point : inputs) {
        if (!id(point.pointId) || !id(point.bindingId) || !id(point.channelId)
            || byPoint.contains(point.pointId) || bindingIds.contains(point.bindingId))
            return invalid(u"PARTITION_INPUT_INVALID");
        byPoint.insert(point.pointId, point);
        bindingIds.insert(point.bindingId);
        channels.insert(point.channelId);
    }
    if (channels.size() > RuntimePartitionLimits::Channels) return invalid(u"PARTITION_CHANNEL_LIMIT");
    RuntimePartitionPlan plan{std::move(projectId), std::move(revisionId), std::move(nodeId), sourceRowVersion, {}};
    plan.schemaVersion = pointsPerPartition > RuntimePartitionLimits::PointsPerPartition ? 2 : 1;
    QSet<QString> assigned, partitionIds;
    QHash<QString, QVector<qsizetype>> byChannel;
    if (previous) for (const auto &old : previous->partitions) {
        // Removed channels need no live shard. Revision/plan identity fences
        // any earlier incarnation if a channel is added again later.
        if (!channels.contains(old.channelId)) continue;
        RuntimePartition partition{old.partitionId, old.channelId, {}};
        for (const auto &point : old.points) {
            const auto found = byPoint.constFind(point.pointId);
            if (found != byPoint.cend() && found->channelId == old.channelId) {
                partition.points.append(*found);
                assigned.insert(found->pointId);
            }
        }
        if (partition.points.size() > pointsPerPartition)
            return invalid(u"PARTITION_PREVIOUS_CAPACITY");
        byChannel[partition.channelId].append(plan.partitions.size());
        partitionIds.insert(partition.partitionId);
        plan.partitions.append(std::move(partition));
    }
    for (const auto &point : inputs) {
        if (assigned.contains(point.pointId)) continue;
        qsizetype selected = -1;
        for (const auto index : byChannel.value(point.channelId))
            if (plan.partitions[index].points.size() < pointsPerPartition) {
                selected = index;
                break;
            }
        if (selected < 0) {
            if (plan.partitions.size() >= RuntimePartitionLimits::Partitions)
                return invalid(u"PARTITION_COUNT_LIMIT");
            const auto prefix = QStringLiteral("part-") + QString::fromLatin1(
                QCryptographicHash::hash(point.channelId.toUtf8(), QCryptographicHash::Sha256).toHex().first(24)) + u'-';
            QString partitionId;
            int ordinal = 0;
            do { partitionId = prefix + QString::number(ordinal++); } while (partitionIds.contains(partitionId));
            partitionIds.insert(partitionId);
            selected = plan.partitions.size();
            byChannel[point.channelId].append(selected);
            plan.partitions.append({partitionId, point.channelId, {}});
        }
        plan.partitions[selected].points.append(point);
    }
    for (auto &partition : plan.partitions)
        std::sort(partition.points.begin(), partition.points.end(), [](const auto &a, const auto &b) { return a.pointId < b.pointId; });
    std::sort(plan.partitions.begin(), plan.partitions.end(), [](const auto &a, const auto &b) { return a.partitionId < b.partitionId; });
    if (!validateRuntimePartitionPlan(plan, error)) return std::nullopt;
    return plan;
}
} // namespace PowerComm::ForwardWire
