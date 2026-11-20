#pragma once

#include "powercommscada/control/Control.h"
#include "powercommscada/control/ControlConfiguration.h"
#include "powercommscada/control/ControlRecovery.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {
class ControlTargetPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const control::ControlTargetSet &set,
        PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
        const ReferenceRewriteMap &rewrites, control::ControlTargetSet *set, QString *error = nullptr);
};
class ControlCommandPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const control::ControlCommand &command);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
        std::optional<control::ControlCommand> *command, QString *error = nullptr);
};
class ControlRecoveryPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const control::ControlRecoveryRecord &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,
        std::optional<control::ControlRecoveryRecord> *,QString *error = nullptr);
};
// Successful target-save receipts are historical evidence, not cloned operations.
struct ControlTargetOperationRecord {
    QString projectId, operationId, actorId;
    QByteArray requestSha256;
    control::ControlTargetSet result;
    QDateTime createdAtUtc;
    std::optional<control::ControlConfigurationReceipt> patchResult;
    QString revisionId() const;
    QJsonObject resultJson() const;
    bool decodeResult(QByteArrayView);
};
class ControlTargetOperationPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const ControlTargetOperationRecord &operation);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
        std::optional<ControlTargetOperationRecord> *operation, QString *error = nullptr);
};
} // namespace powercommscada::project
