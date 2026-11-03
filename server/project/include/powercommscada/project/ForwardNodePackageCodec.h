#pragma once
#include "ProjectPackageCodec.h"
#include <QJsonObject>
#include <optional>

namespace powercommscada::project {
// Node trust is external to a project. Full backups retain evidence, but a
// restored record must never become an enabled credential or grant by itself.
class ForwardNodePackageCodec {
public:
    static PackageParticipantDescriptor descriptor(QStringView kind);
    static bool decode(QStringView kind, QByteArrayView bytes, ProjectPackageImportMode mode,
                       std::optional<QJsonObject> *out);
};
}
