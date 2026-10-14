#include "powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"

#include <algorithm>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError rejected(const QString &code) {
    auto category = DbErrorCode::InvalidData;
    if (code == QStringLiteral("CAPTURE_TIMEOUT")) category = DbErrorCode::Timeout;
    else if (code.startsWith(QStringLiteral("CAPTURE_AUTHORIZATION"))) category = DbErrorCode::PermissionDenied;
    else if (code == QStringLiteral("CAPTURE_CANCELLED")) category = DbErrorCode::Conflict;
    else if (code.endsWith(QStringLiteral("_LIMIT")) || code.endsWith(QStringLiteral("_CAPACITY_EXCEEDED")))
        category = DbErrorCode::CapacityExceeded;
    return {category, QStringLiteral("无法完成恢复目标一致性目录捕获"), code, false};
}
}

class MySqlPackageRecoveryTargetRepository::Impl {
public:
    ThreadBoundResource owner;
    MySqlProbeConfig connection;
    QString password;
    project::PackageRecoveryTargetBinding binding;
};
MySqlPackageRecoveryTargetRepository::MySqlPackageRecoveryTargetRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
MySqlPackageRecoveryTargetRepository::~MySqlPackageRecoveryTargetRepository() = default;

DbResult<std::unique_ptr<MySqlPackageRecoveryTargetRepository>> MySqlPackageRecoveryTargetRepository::connect(
    const MySqlProbeConfig &connection, QStringView password,
    const project::PackageRecoveryTargetBinding &fixedBinding) {
    using R = DbResult<std::unique_ptr<MySqlPackageRecoveryTargetRepository>>;
    if (!project::validatePackageRecoveryTargetBinding(fixedBinding))
        return R::failure(rejected(QStringLiteral("RECOVERY_TARGET_BINDING_INVALID")));
    // Probe the same adapter without retaining a SQL handle beyond its owning
    // thread. Subsequent captures reconnect and validate the full schema.
    const auto probe = MySqlPackageSnapshotRepository::connect(connection, password);
    if (!probe) return R::failure(probe.error());
    auto impl = std::make_unique<Impl>();
    impl->connection = connection; impl->password = password.toString(); impl->binding = fixedBinding;
    return R::success(std::unique_ptr<MySqlPackageRecoveryTargetRepository>(
        new MySqlPackageRecoveryTargetRepository(std::move(impl))));
}

DbResult<project::PackageRecoveryTargetSnapshot> MySqlPackageRecoveryTargetRepository::capture(
    const project::PackageCaptureControl &control, const project::PackageRecoveryCatalogLimits &limits) {
    using R = DbResult<project::PackageRecoveryTargetSnapshot>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-package-recovery-target"));
    if (!access) return R::failure(access.error());
    if (!project::validatePackageRecoveryCatalogLimits(limits))
        return R::failure(rejected(QStringLiteral("RECOVERY_CATALOG_LIMITS_INVALID")));
    QString failure;
    const auto gated = [&] { failure.clear(); return control.check(&failure); };
    if (!gated()) return R::failure(rejected(failure));
    auto native = MySqlPackageSnapshotRepository::connect(m_impl->connection, m_impl->password);
    if (!native) return R::failure(native.error());
    if (!gated()) return R::failure(rejected(failure));
    project::PackageParticipantRegistry registry;
    if (!project::registerProductionPackageParticipants(&registry, &failure))
        return R::failure(rejected(failure));
    project::PackageRecoveryCatalogProjector projector(registry, limits);
    PackageSnapshotOptions options;
    const auto remaining = control.deadline.remainingTime();
    if (remaining == 0) return R::failure(rejected(QStringLiteral("CAPTURE_TIMEOUT")));
    if (remaining >= 0) options.timeoutMilliseconds = int(std::min<qint64>(remaining, 3600000));
    const auto captured = native.value()->captureInstance(
        [&](QStringView participant, QByteArrayView payload, QString *error) {
            if (!gated()
                || !projector.appendValidatedRecord(participant, payload, &failure)
                || !gated()) {
                if (error) *error = failure;
                return false;
            }
            return true;
        }, options);
    if (!captured) {
        if (!failure.isEmpty()) return R::failure(rejected(failure));
        return R::failure(captured.error());
    }
    if (!gated()) return R::failure(rejected(failure));
    project::PackageRecoveryTargetSnapshot snapshot;
    snapshot.binding = m_impl->binding;
    snapshot.capturedAtUtc = captured.value().boundaryUtc;
    if (captured.value().sourceSchemaVersion > std::numeric_limits<quint32>::max())
        return R::failure(rejected(QStringLiteral("RECOVERY_TARGET_SCHEMA_UNSUPPORTED")));
    if (!projector.finish(quint32(captured.value().sourceSchemaVersion), false, &snapshot.catalog, &failure))
        return R::failure(rejected(failure));
    if (!project::sealPackageRecoveryTargetSnapshot(&snapshot, &failure))
        return R::failure(rejected(failure));
    if (!gated()) return R::failure(rejected(failure));
    return R::success(std::move(snapshot));
}
} // namespace powercommscada::persistence::mysql
