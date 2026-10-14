#pragma once

#include "powercommscada/event/IEventInboxRepository.h"
#include "powercommscada/project/ProjectPackageCodec.h"

#include <optional>

namespace powercommscada::project {

// Archive the five-column raw-input stream watermark. Restoration still needs
// complete event.inputs coverage; decoding does not admit or resume a node.
class EventInputStreamPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static constexpr qsizetype MaximumRecordBytes = 2048;

    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const event::EventInputStreamCheckpoint &checkpoint);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<event::EventInputStreamCheckpoint> *checkpoint,
                       QString *error = nullptr);
    // A project reference may be rewritten when restoring an archive. Physical
    // node/stream/checkpoint identities remain original historical provenance.
    // Project import and clone validate then discard every runtime watermark.
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       std::optional<event::EventInputStreamCheckpoint> *checkpoint,
                       QString *error = nullptr);
};

} // namespace powercommscada::project
