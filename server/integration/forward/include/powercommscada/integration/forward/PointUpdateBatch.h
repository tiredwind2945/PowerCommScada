#pragma once

#include "powercommscada/realtime/PointValue.h"

#include <QByteArrayView>
#include <QVector>

namespace powercommscada::integration::forward_ {

using realtime::DoublePointState;
using realtime::Validity;
using realtime::Freshness;
using realtime::TimePrecision;
using realtime::DecimalValue;
using realtime::EnumerationValue;
using realtime::TypedValue;
using realtime::RawQuality;
using realtime::Quality;
using realtime::UtcInstant;
using realtime::SourceInstant;

struct PointUpdate
{
    QString pointId;
    QString bindingId;
    QString channelId;
    quint64 sourceGeneration = 0;
    quint64 sequence = 0;
    TypedValue value;
    Quality quality;
    std::optional<SourceInstant> sourceTime;
    UtcInstant receivedTime;
};

struct PointUpdateBatch
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
    QVector<PointUpdate> updates;
};

/// 对未认证的线格式仍先做严格解码；节点身份、工程归属、配置版本和
/// sourceGeneration/sequence 的最新值判断由纳管会话在接收前另行校验。
class PointUpdateBatchCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;
    static constexpr qsizetype MaximumUpdates = 1024;

    static bool decode(QByteArrayView payload, PointUpdateBatch *batch,
                       QString *error = nullptr);
};

}  // namespace powercommscada::integration::forward_
