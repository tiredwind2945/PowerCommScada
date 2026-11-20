#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"
#include <QByteArrayView>

namespace powercommscada::integration::forward_ {
class PointEvidenceBatchCodec final {
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;
    static bool decode(QByteArrayView payload, realtime::PointEvidenceBatch *result,
                       QString *error = nullptr);
};
} // namespace powercommscada::integration::forward_
