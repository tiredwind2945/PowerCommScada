#pragma once

#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/control/Control.h"

#include <QByteArrayView>
#include <QJsonObject>
#include <QVector>
#include <optional>

namespace powercommscada::project {

inline constexpr qsizetype MaximumForwardingConfigurationBytes = 128 * 1024 * 1024;
inline constexpr qsizetype MaximumForwardingDestinations = 100;
inline constexpr qsizetype MaximumForwardingMappings = 200000;
inline constexpr qsizetype MaximumForwardingMappingsPerDestination = 200000;
inline constexpr qsizetype MaximumForwardingIec104Ranges = 256;
inline constexpr qsizetype MaximumForwardingRangePoints = 200000;

enum class ForwardingProtocol { Iec104Server, ModbusTcpServer, UdpSender };
enum class ForwardingQualityLossPolicy { AllowWithDiagnostic, Reject };
enum class ForwardingSendMode { OnChange, EveryUpdate, Periodic, ChangeOrPeriodic };
enum class ForwardingOperation { Direct, ScaleOffset, BoolInvert };
enum class ForwardingModbusTable { Coil, DiscreteInput, InputRegister, HoldingRegister };
enum class ForwardingModbusEncoding { Boolean, UInt16, Int16, UInt32, Int32, Float64 };
enum class ForwardingWordOrder { MostSignificantFirst, LeastSignificantFirst };
enum class ForwardingByteOrder { BigEndian, LittleEndian };
enum class ForwardingUdpAckMode { None, Required };

struct ForwardingSendPolicy {
    ForwardingSendMode mode = ForwardingSendMode::OnChange;
    double deadband = 0.0;
    int intervalMs = 1000;
    bool durable = false; // first slice explicitly rejects true
};

struct ForwardingIec104ServerSettings {
    QString listenAddress = QStringLiteral("0.0.0.0");
    quint16 port = 2404;
    quint16 commonAddress = 1;
    int maximumConnections = 4;
    bool independentSessions = false;
    bool interrogationEnabled = true;
    bool clockSynchronizationEnabled = false;
    QString stationTimeZone = QStringLiteral("UTC");
    QStringList allowedClientAddresses; // Empty represents a legacy unrestricted target.
};

struct ForwardingModbusTcpServerSettings {
    QString listenAddress = QStringLiteral("0.0.0.0");
    quint16 port = 502;
    quint8 defaultUnitId = 1;
    int maximumConnections = 16;
    QString writePolicy = QStringLiteral("reject");
};

struct ForwardingUdpSenderSettings {
    QString remoteAddress;
    quint16 remotePort = 0;
    QString localAddress = QStringLiteral("0.0.0.0");
    quint16 localPort = 0;
    QString payloadProfileId = QStringLiteral("powercomm.point.v1");
    int maximumDatagramBytes = 1400;
    int batchWindowMs = 5;
    int maximumPointsPerBatch = 64;
    ForwardingUdpAckMode ackMode = ForwardingUdpAckMode::None;
    int ackTimeoutMs = 1000;
    int maximumRetries = 2;
    int maximumPendingBatches = 256;
    std::optional<quint16> stationId; // EV8000 point profile only
    QString timestampZone;
    QString missingSourceTime; // reject or sendTime
};

struct ForwardingDestination {
    QString destinationId;
    QString name;
    QString nodeId; // empty only while disabled/unassigned
    bool enabled = false;
    ForwardingProtocol protocol = ForwardingProtocol::Iec104Server;
    std::optional<ForwardingIec104ServerSettings> iec104Server;
    std::optional<ForwardingModbusTcpServerSettings> modbusTcpServer;
    std::optional<ForwardingUdpSenderSettings> udpSender;
    ForwardingQualityLossPolicy qualityLossPolicy = ForwardingQualityLossPolicy::Reject;
    ForwardingSendPolicy sendPolicy;
};

struct ForwardingIec104Address { quint32 ioa = 0; quint8 typeId = 30; };
struct ForwardingModbusAddress {
    quint8 unitId = 1;
    ForwardingModbusTable table = ForwardingModbusTable::HoldingRegister;
    quint16 offset = 0;
    ForwardingModbusEncoding valueEncoding = ForwardingModbusEncoding::UInt16;
    quint16 registerCount = 1;
    ForwardingWordOrder wordOrder = ForwardingWordOrder::MostSignificantFirst;
    ForwardingByteOrder byteOrder = ForwardingByteOrder::BigEndian;
};
struct ForwardingUdpAddress { QString key; std::optional<quint16> monitorIndex; };

struct ForwardingMapping {
    QString mappingId;
    QString destinationId;
    QString sourcePointId;
    LogicalPointType expectedPointType = LogicalPointType::SinglePoint;
    bool enabled = false;
    ForwardingOperation operation = ForwardingOperation::Direct;
    double scale = 1.0;
    double offset = 0.0;
    std::optional<ForwardingIec104Address> iec104Address;
    std::optional<ForwardingModbusAddress> modbusAddress;
    std::optional<ForwardingUdpAddress> udpAddress;
    QString sourceKind = QStringLiteral("acquired");
};

struct ForwardingIec104Range {
    QString rangeId, destinationId, sourceChannelId;
    quint8 sourceTypeId = 1;
    quint32 firstInputIoa = 1, lastInputIoa = 1, firstOutputIoa = 1;
    quint8 outputTypeId = 1;
    bool enabled = false;
};

// Engineering metadata only; deliberately never projected onto a Forward listener.
struct ForwardingControlMapping {
    QString destinationId, targetId, action;
    quint32 ioa = 0;
};

struct ForwardingConfiguration {
    QString projectId;
    QVector<ForwardingDestination> destinations;
    QVector<ForwardingMapping> mappings;
    QVector<ForwardingIec104Range> iec104Ranges;
    QVector<ForwardingControlMapping> controlMappings;
    QVector<control::ControlTarget> controlPoints;
    QJsonObject acquisitionControlModes; // Engineering metadata; never projected to a node.
};

// Larger configurations retain the same bounded pools and authorization checks,
// but need a wider per-operation deadline for complete reference validation.
inline bool forwardingLargeCapacityConfiguration(const ForwardingConfiguration &configuration)
{
    quint64 points = quint64(configuration.mappings.size());
    for (const auto &range : configuration.iec104Ranges) {
        if (range.lastInputIoa >= range.firstInputIoa)
            points += quint64(range.lastInputIoa) - range.firstInputIoa + 1;
        if (points > 40000) return true;
    }
    return points > 40000;
}
inline constexpr int NormalForwardingBudgetMillis = 20000;
inline constexpr int LargeForwardingBudgetMillis = 180000;
inline int forwardingBudgetMillis(const ForwardingConfiguration &configuration)
{ return forwardingLargeCapacityConfiguration(configuration) ? LargeForwardingBudgetMillis : NormalForwardingBudgetMillis; }

struct ForwardingConfigurationRecord {
    QString projectId;
    QString revisionId;
    quint64 rowVersion = 0; // absence is not a persisted zero-version entity
    QByteArray configurationJson;
    QByteArray sha256;
};

struct ForwardingSaveResult {
    QString projectId;
    QString revisionId;
    QString operationId;
    quint64 configurationRowVersion = 0;
    quint64 revisionRowVersion = 0;
    QByteArray contentSha256;
    bool replayed = false;
};

struct ForwardingOperationRecord {
    QString projectId;
    QString revisionId;
    QString operationId;
    QString actorUserId;
    QByteArray requestSha256;
    QByteArray contentSha256;
    quint64 configurationRowVersion = 0;
    quint64 revisionRowVersion = 0;
    QDateTime createdAtUtc;
};

struct ForwardingSourceReference {
    QString mappingId;
    QString destinationId;
    QString nodeId;
    QString sourcePointId;
    LogicalPointType expectedPointType = LogicalPointType::SinglePoint;
    bool active = false; // both mapping and destination enabled
    QString sourceKind = QStringLiteral("acquired");
};

bool isForwardingIdentifier(QStringView value);
QString forwardingProtocolName(ForwardingProtocol value);
QString forwardingQualityLossPolicyName(ForwardingQualityLossPolicy value);
QString forwardingSendModeName(ForwardingSendMode value);
QString forwardingOperationName(ForwardingOperation value);
QString forwardingModbusTableName(ForwardingModbusTable value);
QString forwardingModbusEncodingName(ForwardingModbusEncoding value);
QString forwardingWordOrderName(ForwardingWordOrder value);
QString forwardingByteOrderName(ForwardingByteOrder value);
QString forwardingUdpAckModeName(ForwardingUdpAckMode value);
QJsonObject forwardingConfigurationToJson(const ForwardingConfiguration &configuration);
QByteArray encodeForwardingConfiguration(const ForwardingConfiguration &configuration);
bool decodeForwardingConfiguration(QByteArrayView payload,
    ForwardingConfiguration *configuration, QString *error = nullptr);
bool validateForwardingConfiguration(const ForwardingConfiguration &configuration,
    QString *error = nullptr);
bool validateForwardingIec104Ranges(const ForwardingConfiguration &, QString *error = nullptr);
/// Expand one already-authorized source row. Caller validates the configuration
/// once and independently checks the source channel/node and global uniqueness.
bool expandForwardingRangesForPoint(const ForwardingConfiguration &, const LogicalPoint &,
    QVector<ForwardingMapping> *out, QString *error = nullptr);
bool validateForwardingConfigurationRecord(const ForwardingConfigurationRecord &record,
    QString *error = nullptr);
bool validateForwardingOperationRecord(const ForwardingOperationRecord &record,
    QString *error = nullptr);
QVector<ForwardingSourceReference> forwardingSourceReferences(
    const ForwardingConfiguration &configuration);
/// Domain semantics only. Repository separately locks/resolves one enabled input
/// and an enabled same-node acquisition channel for active references.
bool validateForwardingSourcePoint(const ForwardingMapping &mapping,
    const LogicalPoint &point, QString *error = nullptr);
/// Stable namespace projection; callers must check collisions with all native IDs.
QString forwardingRuntimeId(QStringView kind, QStringView projectId,
    QStringView destinationId, QStringView identity = {});

} // namespace powercommscada::project
