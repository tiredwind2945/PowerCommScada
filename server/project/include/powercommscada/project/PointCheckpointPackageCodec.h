#pragma once

#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/realtime/PointCheckpoint.h"

#include <optional>

namespace powercommscada::project {

/// 仅参加完整备份；工程导入或克隆不得携带旧实时状态。
class PointCheckpointPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const realtime::PointCheckpoint &checkpoint);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<realtime::PointCheckpoint> *checkpoint,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
