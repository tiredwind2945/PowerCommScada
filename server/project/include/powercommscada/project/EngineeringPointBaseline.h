#pragma once
#include "powercommscada/project/EngineeringSetupPackageCodec.h"

namespace powercommscada::project {
// Versioned source evidence within a revision, independent of staging tasks.
struct EngineeringPointBaseline {
    QString projectId, revisionId, pointId;
    quint64 rowVersion = 1;
    QJsonObject point, origin;
};
QByteArray engineeringBaselineSourceKey(const QJsonObject &origin);
bool validateEngineeringPointBaseline(const EngineeringPointBaseline &);
class EngineeringPointBaselinePackageCodec {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const EngineeringPointBaseline &);
    static bool decode(QByteArrayView, ProjectPackageImportMode, const ReferenceRewriteMap &,
                       EngineeringPointBaseline *, QString *error = nullptr);
};
}
