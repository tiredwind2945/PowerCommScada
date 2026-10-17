#include "powercommscada/project/IPackageRecoveryTargetRepository.h"

#include <QRegularExpression>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>

namespace powercommscada::project {
namespace {
bool fail(QString *error, const char *code) {
    if (error) *error = QString::fromLatin1(code);
    return false;
}
bool stableId(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,127}\\z"));
    return pattern.match(value).hasMatch();
}
}

bool validatePackageRecoveryTargetBinding(const PackageRecoveryTargetBinding &binding) {
    return binding.instanceId.size() <= 64 && stableId(binding.instanceId) && stableId(binding.deploymentId)
        && stableId(binding.identityDomainId);
}

bool sealPackageRecoveryTargetSnapshot(PackageRecoveryTargetSnapshot *snapshot, QString *error) {
    if (!snapshot) return fail(error, "RECOVERY_TARGET_OUTPUT_REQUIRED");
    if (!validatePackageRecoveryTargetBinding(snapshot->binding))
        return fail(error, "RECOVERY_TARGET_BINDING_INVALID");
    if (!snapshot->capturedAtUtc.isValid()
        || snapshot->capturedAtUtc.timeZone() != QTimeZone::utc())
        return fail(error, "RECOVERY_TARGET_CAPTURE_TIME_INVALID");
    if (!validatePackageRecoveryCatalog(snapshot->catalog, error)) return false;
    if (snapshot->catalog.sourceSchemaVersion != 31 && snapshot->catalog.sourceSchemaVersion != 32 && snapshot->catalog.sourceSchemaVersion != 33&&snapshot->catalog.sourceSchemaVersion!=34)
        return fail(error, "RECOVERY_TARGET_SCHEMA_UNSUPPORTED");
    const QJsonObject boundInventory{{"schemaVersion", 1},
        {"instanceId", snapshot->binding.instanceId},
        {"deploymentId", snapshot->binding.deploymentId},
        {"identityDomainId", snapshot->binding.identityDomainId},
        {"catalogSha256", QString::fromLatin1(snapshot->catalog.catalogSha256)},
        {"sourceSchemaVersion", int(snapshot->catalog.sourceSchemaVersion)}};
    snapshot->inventorySha256 = QCryptographicHash::hash(
        QJsonDocument(boundInventory).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
    snapshot->configurationSha256 = snapshot->catalog.configurationSha256;
    snapshot->identitySha256 = snapshot->catalog.identitySha256;
    snapshot->authzVectorSha256 = snapshot->catalog.authzVectorSha256;
    return true;
}

bool validatePackageRecoveryTargetSnapshot(const PackageRecoveryTargetSnapshot &snapshot, QString *error) {
    PackageRecoveryTargetSnapshot sealed = snapshot;
    if (!sealPackageRecoveryTargetSnapshot(&sealed, error)) return false;
    if (snapshot.inventorySha256 != sealed.inventorySha256
        || snapshot.configurationSha256 != sealed.configurationSha256
        || snapshot.identitySha256 != sealed.identitySha256
        || snapshot.authzVectorSha256 != sealed.authzVectorSha256)
        return fail(error, "RECOVERY_TARGET_DIGEST_MISMATCH");
    return true;
}
} // namespace powercommscada::project
