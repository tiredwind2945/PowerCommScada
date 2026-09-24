#pragma once

#include "powercommscada/integration/forward/PointBatchSequenceGate.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QSet>

#include <optional>

namespace powercommscada::integration::forward_ {

struct ForwardWelcome;

enum class AckStreamKind { Point, Event };
enum class DataAckLevel { Received, LocallyPersisted, TargetCommitted };

struct DataAck
{
    PointStreamIdentity identity;
    AckStreamKind streamKind = AckStreamKind::Point;
    quint64 sessionEpoch = 0;
    quint64 nextSequence = 0;
    DataAckLevel level = DataAckLevel::Received;
    std::optional<QString> checkpointId;
    QSet<QString> committedConsumers;
};

class DataAckCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 4096;
    static constexpr qsizetype MaximumConsumers = 16;

    static bool decode(QByteArrayView payload, DataAck *ack,
                       QString *error = nullptr);
    static bool encode(const DataAck &ack, QByteArray *payload,
                       QString *error = nullptr);
};

/// 由发送缓冲拥有者提供的受信状态；各水位是 nextSequence（半开区间终点）。
/// requiredConsumers 是该事件/点值流配置的完整目标消费者集合。
struct SentStreamAckState
{
    PointStreamIdentity identity;
    AckStreamKind streamKind = AckStreamKind::Point;
    quint64 sessionEpoch = 0;
    quint64 nextSentSequence = 0;
    quint64 nextReceived = 0;
    quint64 nextPersisted = 0;
    quint64 nextTargetCommitted = 0;
    QSet<QString> requiredConsumers;
    bool sentContiguous = false;
};

enum class DataAckOutcome
{
    ReceivedClaim,
    PersistedClaim,
    TargetCommittedClaim,
    Unauthorized,
    InvalidState,
    AheadOfSent,
    MissingConsumers,
    Stale,
};

struct DataAckDecision
{
    DataAckOutcome outcome = DataAckOutcome::Unauthorized;
    SentStreamAckState updatedState;
};

/// 只验证已认证会话中的确认声明，并计算可持久化的下一状态。
/// 不独立证明接收端连续性或 SCADA 已提交数据，也不操作 Forward 缓冲或
/// 持久化检查点；真实发送端必须使用可信连接和自身持久水位调用。
class DataAckDecider
{
public:
    static DataAckDecision inspect(const DataAck &ack,
                                   const ForwardWelcome &welcome,
                                   const SentStreamAckState &trustedState);
};

}  // namespace powercommscada::integration::forward_
