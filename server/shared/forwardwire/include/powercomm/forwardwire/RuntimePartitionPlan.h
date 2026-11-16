#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include <optional>

namespace PowerComm::ForwardWire {

struct RuntimePartitionLimits {
    static constexpr qsizetype Points = 200000;
    static constexpr qsizetype Channels = 100;
    static constexpr qsizetype Partitions = 128;
    static constexpr qsizetype PointsPerPartition = 4096;
    static constexpr qsizetype ExtendedPointsPerPartition = Points;
    static constexpr qsizetype ModelBlockPoints = 500;
    static constexpr qsizetype FrameBytes = 1024 * 1024;
    static constexpr qsizetype PlanBytes = 32 * 1024 * 1024;
};

struct RuntimePartitionInput {
    QString pointId;
    QString bindingId;
    QString channelId;
};

struct RuntimePartition {
    QString partitionId;
    QString channelId;
    QVector<RuntimePartitionInput> points;
};

struct RuntimePartitionPlan {
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 sourceRowVersion = 0;
    QVector<RuntimePartition> partitions;
    // Version 2 permits an extended single partition; callers must opt in
    // only after the matching snapshot transport has been negotiated.
    int schemaVersion = 1;
};

// Pure values shared by the center and Forward. No authorization is inferred
// from these values: publication/admission must supply the trusted plan.
bool validateRuntimePartitionPlan(const RuntimePartitionPlan &, QString *error = nullptr);
QByteArray encodeRuntimePartitionPlan(const RuntimePartitionPlan &);
std::optional<RuntimePartitionPlan> decodeRuntimePartitionPlan(
    QByteArrayView, QString *error = nullptr);
QByteArray runtimePartitionPlanDigest(const RuntimePartitionPlan &);

// Retains membership for unchanged point/channel pairs, including an explicit
// binding replacement. Existing empty shards reserve their IDs. Rejection
// returns no candidate and never changes the previous plan.
std::optional<RuntimePartitionPlan> buildRuntimePartitionPlan(
    QString projectId, QString revisionId, QString nodeId, quint64 sourceRowVersion,
    QVector<RuntimePartitionInput> inputs,
    const RuntimePartitionPlan *previous = nullptr, QString *error = nullptr,
    qsizetype pointsPerPartition = RuntimePartitionLimits::ExtendedPointsPerPartition);

} // namespace PowerComm::ForwardWire
