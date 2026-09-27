#pragma once
#include "powercommscada/event/IEventConsumerRepository.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>
namespace powercommscada::project {
class EventConsumerCheckpointPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const event::EventConsumerCheckpoint &);
    // Backup restore preserves identity only: replay durable raw input from 1.
    static bool decode(QByteArrayView, ProjectPackageImportMode, std::optional<event::EventConsumerCheckpoint> *);
};
}
