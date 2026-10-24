#pragma once

#include <QByteArray>
#include <QString>
#include <QStringView>
#include <QVector>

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

struct RuntimePointSource
{
    QString pointId;
    QString name;
    QString unit;
    RuntimePointType type = RuntimePointType::Unsupported;
    QVector<RuntimeIec104InputSource> inputs;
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
};

struct RuntimeModelBuildResult
{
    QByteArray modelJson;
    QString diagnosticCode;
    bool valid() const { return diagnosticCode.isEmpty() && !modelJson.isEmpty(); }
};

// The optional Framework/app package owns the wire model. Missing linkage
// fails closed, including in draft generation.
class FrameworkAppRuntimeModelBuilder final
{
public:
    // targetNodeId selects one node after validating source ownership across
    // the full revision. An empty target retains the single-node draft path.
    RuntimeModelBuildResult build(const RuntimeModelSource &source,
                                  QStringView targetNodeId = {}) const;
};

} // namespace powercommscada::integration::forward_
