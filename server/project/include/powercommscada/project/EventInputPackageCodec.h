#pragma once
#include "powercommscada/event/IEventInboxRepository.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>
namespace powercommscada::project {
// Full backup pages retain stable identities. Project imports/clones drop runtime inputs.
// A restore feeds pages in sequence through the transactional inbox; it never
// imports a watermark ahead of recoverable input or replays consumer actions.
class EventInputPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const event::EventInputBatch &);
    static bool decode(QByteArrayView, ProjectPackageImportMode,
        std::optional<event::EventInputBatch> *);
};
}
