#pragma once
#include "ProjectPackageCodec.h"
#include <QJsonObject>
#include <optional>
namespace powercommscada::project {
class StatisticsPackageCodec {
public:
    static QStringList kinds();
    static QStringList columns(QStringView kind);
    static PackageParticipantDescriptor descriptor(QStringView kind);
    // Runtime records are included only in complete backups. Configuration is
    // already carried, and slot references rewritten, by the equipment codec.
    static bool decode(QStringView kind, QByteArrayView, ProjectPackageImportMode,
        std::optional<QJsonObject> *, QString *error = nullptr);
};
}
