#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {
inline constexpr qsizetype MaximumEngineeringInspectionBytes=512*1024;
struct EngineeringInspectionTask {
    QString projectId,revisionId,taskId,actorUserId,inputSha256,state="pending";
    quint64 setupRowVersion=0,revisionRowVersion=0,rowVersion=1;
    int totalFiles=0;
    // Empty profile retains the exact legacy structural-only task semantics.
    QString validationProfile;
    bool semanticCompleted=false;
    QJsonArray reports;
    QDateTime createdAt,updatedAt;
};
QJsonObject engineeringInspectionJson(const EngineeringInspectionTask &);
bool decodeEngineeringInspection(QByteArrayView,EngineeringInspectionTask *,QString *error=nullptr);
std::optional<EngineeringInspectionTask> createEngineeringInspection(const EngineeringInputState &,QStringView taskId,QStringView actor);
bool engineeringInspectionMatches(const EngineeringInspectionTask &,const EngineeringInputState &);
std::optional<EngineeringInspectionTask> advanceEngineeringInspection(const EngineeringInspectionTask &,const EngineeringInputState &,const std::function<bool()> &cancelled={});
class EngineeringInspectionPackageCodec {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const EngineeringInspectionTask &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<EngineeringInspectionTask> *,QString *error=nullptr);
};
}
