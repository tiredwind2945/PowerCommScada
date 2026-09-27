#pragma once
#include "powercommscada/history/EventHistorySample.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>
namespace powercommscada::project {
class EventHistorySamplePackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const history::EventHistorySample &);
    static bool decode(QByteArrayView, ProjectPackageImportMode, std::optional<history::EventHistorySample> *);
};
}
