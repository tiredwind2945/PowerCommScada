#pragma once
#include "powercommscada/history/RetentionTask.h"
#include "powercommscada/project/ProjectPackageCodec.h"
namespace powercommscada::project {
class RetentionTaskPackageCodec final {
public:
 static PackageParticipantDescriptor descriptor();
 static QByteArray encode(const history::RetentionTaskRecord &);
 static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<history::RetentionTaskRecord> *,QString *error=nullptr);
};
}
