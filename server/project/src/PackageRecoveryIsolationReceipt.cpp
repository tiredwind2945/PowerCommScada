#include "powercommscada/project/PackageRecoveryIsolation.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace powercommscada::project {
QByteArray encodePackageRecoveryIsolationReceipt(const PackageRecoveryIsolationReceipt &r) {
    const bool lifecycle = (r.generation.state == PackageRecoveryGenerationState::Writing && r.job.state == PackageJobState::Isolating)
        || (r.generation.state == PackageRecoveryGenerationState::Sealed && r.job.state == PackageJobState::Isolated)
        || (r.generation.state == PackageRecoveryGenerationState::Cancelled && r.job.state == PackageJobState::Cancelled)
        || (r.generation.state == PackageRecoveryGenerationState::Interrupted && r.job.state == PackageJobState::Interrupted);
    if (r.schemaVersion != 1 || !validatePackageRecoveryGeneration(r.generation)
        || !lifecycle
        || !validatePackageJob(r.job) || r.job.jobId != r.generation.jobId
        || r.job.actorId != r.generation.ownerActorId || r.pendingRegistrationComplete
        || r.liveDataInstalled || r.activationEligible || r.blockers != r.generation.blockers
        || r.isolatedDataPersisted != (r.generation.state == PackageRecoveryGenerationState::Sealed)) return {};
    const auto archive = QJsonDocument::fromJson(PackageRecoveryGenerationPackageCodec::encodeGeneration(r.generation));
    if (!archive.isObject()) return {};
    auto generation = archive.object().value(QStringLiteral("generation")).toObject();
    generation.remove(QStringLiteral("sourceManifest"));
    return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"scope", "instance"}, {"generation", generation},
        {"job", QJsonObject{{"jobId", r.job.jobId}, {"state", packageJobStateName(r.job.state)},
            {"rowVersion", QString::number(r.job.rowVersion)}}},
        {"blockers", QJsonArray::fromStringList(r.blockers)}, {"isolatedDataPersisted", r.isolatedDataPersisted},
        {"pendingRegistrationComplete", false}, {"liveDataInstalled", false}, {"activationEligible", false}})
        .toJson(QJsonDocument::Compact);
}
} // namespace powercommscada::project
