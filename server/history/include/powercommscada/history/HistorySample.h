#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"

#include <QByteArray>
#include <QByteArrayView>

namespace powercommscada::history {

/// 仅表示按策略选中的单条原始增量；不把快照或补发值伪造成历史事件。
struct HistorySample
{
    realtime::PointPartitionIdentity identity;
    quint64 sessionEpoch = 0;
    quint64 sequence = 0;
    realtime::PointState point;
};

class HistorySampleCodec final
{
public:
    static constexpr qsizetype MaximumBytes = 64 * 1024;
    static bool encode(const HistorySample &sample, QByteArray *bytes,
                       QString *error = nullptr);
    static bool decode(QByteArrayView bytes, HistorySample *sample,
                       QString *error = nullptr);
};

}  // namespace powercommscada::history
