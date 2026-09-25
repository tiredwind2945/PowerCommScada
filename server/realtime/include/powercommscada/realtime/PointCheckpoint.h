#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"

#include <QByteArray>

namespace powercommscada::realtime {

/// 一份完整单流检查点记录。checkpointId 是编码映像的 SHA-256，
/// 仅用于完整性与幂等查证，不提供来源认证。
struct PointCheckpoint
{
    QString projectId;
    QString nodeId;
    QString configRevision;
    QString checkpointId;
    quint64 nextSequence = 0;
    QByteArray encodedSnapshot;
};

bool makePointCheckpoint(const PointPartitionSnapshot &snapshot,
                         PointCheckpoint *checkpoint, QString *error = nullptr);
bool validatePointCheckpoint(const PointCheckpoint &checkpoint,
                             PointPartitionSnapshot *restored = nullptr,
                             QString *error = nullptr);

}  // namespace powercommscada::realtime
