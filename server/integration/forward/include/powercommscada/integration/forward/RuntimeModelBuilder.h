#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <QStringView>
#include <QVector>
#include <powercomm/forwardwire/RuntimeBundle.h>
#include "powercommscada/integration/forward/PointSnapshotStaging.h"

namespace powercommscada::integration::forward_ {

// Values crossing the project/integration boundary; no Framework types escape.
struct RuntimeIec104ChannelSource
{
    QString channelId;
    QString nodeId;
    QString name;
    QString protocolId;
    bool acquisitionRole = false;
    bool enabled = false;
    QString remoteAddress;
    quint16 port = 2404;
    QString localAddress;
    quint16 commonAddress = 1;
    QString stationTimeZone;
    bool autoReconnect = true;
    int reconnectIntervalMs = 5000;
    bool automaticGeneralInterrogation = true;
    bool configured = false;
    QString ied, accessPoint;
    QJsonArray reports;
    QByteArray sclXml;
};

enum class RuntimePointType { SinglePoint, DoublePoint, Analog, Counter, Unsupported };

struct RuntimeIec104InputSource
{
    QString bindingId;
    QString channelId;
    quint32 ioa = 0;
    quint8 typeId = 0;
    bool enabled = false;
};

// Frozen, domain-validated range expansion. Only a block's rows are serialized.
struct RuntimeRangeOutputSource {
    QString mappingId, destinationId;
    quint32 ioa = 0;
    quint8 typeId = 0;
    bool enabled = false;
};
struct RuntimePointSource
{
    QString pointId;
    QString name;
    QString unit;
    RuntimePointType type = RuntimePointType::Unsupported;
    QVector<RuntimeIec104InputSource> inputs;
    QVector<RuntimeRangeOutputSource> rangeOutputs;
    QJsonObject mmsInput;
};

struct RuntimeModelSource
{
    QVector<RuntimeIec104ChannelSource> channels;
    QVector<RuntimePointSource> points;
    // Canonical domain-value snapshot from the project adapter, described by
    // contracts/project/forwarding/v1. No protocol objects cross this boundary.
    QString projectId;
    QByteArray forwardingConfigurationJson;
    QByteArray calculationJson;
    // Local acquisition must continue when an individual channel fails.
    bool isolateChannelFailures = false;
    // Only for an already bounded, locally projected configuration.
    QJsonObject localForwardingConfiguration;
};

struct RuntimeModelBuildResult
{
    QByteArray modelJson;
    QString diagnosticCode;
    bool valid() const { return diagnosticCode.isEmpty() && !modelJson.isEmpty(); }
};

// Pure validated data, not proof of publication or authorization. Callers
// must obtain the bytes from a committed source and recheck that authority
// before installing the route.
struct ValidatedRuntimeBundleInputs {
    PowerComm::ForwardWire::RuntimePartitionPlan plan;
    QHash<QString, TrustedSnapshotBinding> bindings;
};

// The optional Framework/app package owns the wire model. Missing linkage
// fails closed, including in draft generation.
class FrameworkAppRuntimeModelBuilder final
{
public:
    std::optional<PowerComm::ForwardWire::RuntimePartitionPlan> validatedBundlePlan(
        const PowerComm::ForwardWire::RuntimeBundle &, QString *error = nullptr) const;
    std::optional<ValidatedRuntimeBundleInputs> validatedBundleInputs(
        const PowerComm::ForwardWire::RuntimeBundle &, QString *error = nullptr) const;
    // targetNodeId selects one node after validating source ownership across
    // the full revision. An empty target retains the single-node draft path.
    RuntimeModelBuildResult build(const RuntimeModelSource &source,
                                  QStringView targetNodeId = {}) const;
    std::optional<PowerComm::ForwardWire::RuntimeBundle> buildRealtimeBundle(
        const RuntimeModelSource &source, QStringView revisionId, quint64 sourceRowVersion,
        QStringView targetNodeId,
        const PowerComm::ForwardWire::RuntimePartitionPlan *previous = nullptr,
        QString *error = nullptr,
        qsizetype pointsPerPartition = PowerComm::ForwardWire::RuntimePartitionLimits::ExtendedPointsPerPartition,
        PowerComm::ForwardWire::RuntimePartitionPlan *validatedPlan = nullptr) const;
};

} // namespace powercommscada::integration::forward_
