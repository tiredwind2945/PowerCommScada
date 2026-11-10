#pragma once

#include "powercommscada/integration/forward/PointBatchSequenceGate.h"

#include <QByteArrayView>
#include <QHash>

namespace powercommscada::integration::forward_ {

/// 不可信线格式的结构化游标。只有纳管会话验证机器身份、工程/配置归属，
/// 且完整快照已装入后，调用方才可用它建立 PointBatchSequenceGate。
struct PointSnapshotCursor
{
    PointStreamIdentity identity;
    QString snapshotId;
    quint64 nextSequence = 0;
    QHash<QString, quint64> sourceGenerations;
    // Schema 2 derives the complete set from authenticated snapshot chunks.
    bool generationsFromSnapshot = false;
};

class PointSnapshotCursorCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;

    static bool decode(QByteArrayView payload, PointSnapshotCursor *cursor,
                       QString *error = nullptr);
};

}  // namespace powercommscada::integration::forward_
