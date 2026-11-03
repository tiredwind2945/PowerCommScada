#pragma once
#include "ProjectPackageCodec.h"
#include <QJsonObject>
#include <optional>
namespace powercommscada::project {
class ReportPackageCodec {
public:
 static PackageParticipantDescriptor descriptor(QStringView kind);
 static bool decode(QStringView kind,QByteArrayView,ProjectPackageImportMode,std::optional<QJsonObject> *,QString *error=nullptr);
};
}
