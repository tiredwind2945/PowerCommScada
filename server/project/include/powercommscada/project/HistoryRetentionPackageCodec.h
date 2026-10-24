#pragma once
#include "powercommscada/history/HistoryRetention.h"
#include "powercommscada/project/ProjectPackageCodec.h"
namespace powercommscada::project {
class HistoryRetentionPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const history::HistoryRetentionRecord &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,
        std::optional<history::HistoryRetentionRecord> *,QString *error=nullptr);
};
}
