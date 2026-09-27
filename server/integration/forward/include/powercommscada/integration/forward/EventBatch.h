#pragma once

#include "powercommscada/integration/forward/PointUpdateBatch.h"

#include <QByteArrayView>
#include <QVector>
#include <QJsonObject>

#include <optional>

namespace powercommscada::integration::forward_ {

enum class ForwardEventKind { PointTransition, DeviceEvent, Communication };
enum class EventOrigin { Live, Replay };

struct ForwardEvent
{
    QString eventId;
    ForwardEventKind kind = ForwardEventKind::DeviceEvent;
    std::optional<QString> pointId;
    std::optional<QString> bindingId;
    QString channelId;
    quint64 sourceGeneration = 0;
    quint64 sequence = 0;
    std::optional<QString> sourceEventId;
    std::optional<quint64> sourceSequence;
    QString effectiveConfigRevision;
    EventOrigin origin = EventOrigin::Live;
    std::optional<TypedValue> value;
    Quality quality;
    std::optional<SourceInstant> sourceTime;
    UtcInstant receivedTime;
};

struct EventBatch
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
    QVector<ForwardEvent> events;
};

/// 仅解码线格式。认证、工程/绑定归属、事件 ID 持久去重、历史规则版本映射
/// 与补发阶段判定都必须在后续受信接收链路内完成。
class EventBatchCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;
    static constexpr qsizetype MaximumEvents = 1024;

    static bool decodeEvent(const QJsonObject &input, ForwardEvent *event);
    static bool decode(QByteArrayView payload, EventBatch *batch,
                       QString *error = nullptr);
};

}  // namespace powercommscada::integration::forward_
