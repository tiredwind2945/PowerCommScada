#pragma once
#include "ProjectPackageCodec.h"
#include <QJsonObject>
#include <optional>
namespace powercommscada::project {
// Archival rows only. Decoding never creates a dispatchable batch or grants
// permission to resume an imported operation.
class PublicationBatchPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor(QStringView kind);
    static QByteArray encode(QStringView kind,const QJsonObject &record);
    static bool decode(QStringView kind,QByteArrayView,ProjectPackageImportMode,
        std::optional<QJsonObject> *,QString *error=nullptr);
};
}
