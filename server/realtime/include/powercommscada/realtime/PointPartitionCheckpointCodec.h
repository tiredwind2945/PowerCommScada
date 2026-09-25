#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"

#include <QByteArray>
#include <QByteArrayView>

namespace powercommscada::realtime {

/// 仅用于 SCADA 内部持久映像的版本化、完整性校验编码。
/// 解码强制标记陈旧，不授予实时有效性；调用方仍须核对已发布配置，
/// 再调用 restoreStale。
class PointPartitionCheckpointCodec final
{
public:
    static constexpr qsizetype MaximumBytes = 64 * 1024 * 1024;
    static bool encode(const PointPartitionSnapshot &snapshot, QByteArray *bytes,
                       QString *error = nullptr);
    static bool decode(QByteArrayView bytes, PointPartitionSnapshot *snapshot,
                       QString *error = nullptr);
};

}  // namespace powercommscada::realtime
